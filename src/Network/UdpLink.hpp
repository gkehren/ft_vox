#pragma once

#include "UdpSocket.hpp"

#include <deque>
#include <memory>
#include <stdexcept>
#include <type_traits>
#include <utility>

namespace net::udp
{

using Clock = std::chrono::steady_clock;
using Time = Clock::time_point;
using namespace std::chrono_literals;

inline constexpr auto kJoinTimeout = 5s;
inline constexpr auto kIdleTimeout = 10s;
inline constexpr auto kHeartbeatInterval = 1s;
inline constexpr auto kHelloInterval = 500ms;
inline constexpr auto kHeartbeatRetry = 150ms;
// Retransmission timeout bounds. The floor also covers a peer that only pumps
// its socket once per rendered frame.
inline constexpr Clock::duration kInitialRetry = 1s;
inline constexpr Clock::duration kMinRetry = 150ms;
inline constexpr Clock::duration kMaxRetry = 2s;
inline constexpr Clock::duration kMaxBackoff = 1s;
inline constexpr Clock::duration kRetryMargin = 50ms;
inline constexpr auto kReliableTimeout = 5s;
inline constexpr unsigned kReadBatch = 128;

inline wire::Kind kindOf(const wire::Packet &packet)
{
	return std::visit([](const auto &value) { return std::decay_t<decltype(value)>::kind; }, packet.payload);
}

struct Budget
{
	double rate, burst;
};

struct Bucket
{
	// Leave at least reserve tokens for other users of the bucket.
	bool take(Time now, double amount, Budget budget, double reserve = 0)
	{
		if (!m_started)
		{
			m_tokens = budget.burst;
			m_started = true;
			m_last = now;
		}
		if (now > m_last)
		{
			m_tokens = std::min(budget.burst,
				m_tokens + budget.rate * std::chrono::duration<double>(now - m_last).count());
			m_last = now;
		}
		if (m_tokens < amount + reserve)
			return false;
		m_tokens -= amount;
		return true;
	}

private:
	Time m_last{};
	double m_tokens{};
	bool m_started{};
};

struct TrafficLimits
{
	Budget frames, bandwidth;
};

// Client to server, discovery, and clients that predate pipelined delivery.
inline constexpr TrafficLimits kBaseTraffic{{128, 64}, {131072, 65536}};
inline constexpr Budget kBaseFragments{60, 16};
// Server to a client that advertised wire::kPipelinedVersion.
inline constexpr TrafficLimits kPipelinedTraffic{{1280, 128}, {1572864, 196608}};
inline constexpr TrafficLimits kGlobalInbound{{2048, 256}, {2097152, 262144}};
inline constexpr TrafficLimits kGlobalOutbound{{4096, 512}, {4194304, 524288}};
// A receiver sees everything sent since its last pump at one instant. A full
// reliable window on top of the sender's own burst must still fit.
inline constexpr double kReceiveHeadroom = 2;
// Share of the aggregate bursts that chunk fragments leave for snapshots,
// controls and ACKs.
inline constexpr double kBulkReserve = 0.25;

struct Traffic
{
	// Charges both buckets or neither.
	bool take(Time now, size_t bytes, const TrafficLimits &limits, double reserve = 0)
	{
		const Bucket savedFrames = frames;
		if (!frames.take(now, 1, limits.frames, reserve * limits.frames.burst))
			return false;
		if (bandwidth.take(now, static_cast<double>(bytes), limits.bandwidth, reserve * limits.bandwidth.burst))
			return true;
		frames = savedFrames;
		return false;
	}

	Bucket frames, bandwidth;
};

struct Rate
{
	bool takeKind(Time now, wire::Kind kind)
	{
		const auto &policy = *wire::policy(kind);
		Budget budget{static_cast<double>(policy.messagesPerSecond), static_cast<double>(policy.burst)};
		if (kind == wire::Kind::ChunkFragment)
		{
			if (!pipelined)
				budget = kBaseFragments;
			budget.burst *= headroom;
		}
		return families[static_cast<size_t>(kind) - 1].take(now, 1, budget);
	}

	bool takeTraffic(Time now, size_t bytes, double reserve = 0)
	{
		auto limits = pipelined ? kPipelinedTraffic : kBaseTraffic;
		limits.frames.burst *= headroom;
		limits.bandwidth.burst *= headroom;
		return traffic.take(now, bytes, limits, reserve);
	}

	bool pipelined{};
	double headroom{1};
	Traffic traffic;
	std::array<Bucket, std::variant_size_v<wire::Payload>> families;
};

struct Sender
{
	Socket &socket;
	Address target;
	wire::Endpoint endpoint;
	Rate &peer;
	Traffic &global;
	uint64_t *sentBytes{};

	bool send(Time now, wire::Kind kind, const wire::Datagram &frame)
	{
		const auto bytes = frame.view();
		auto &family = peer.families[static_cast<size_t>(kind) - 1];
		const Bucket savedFamily = family;
		const Traffic savedPeer = peer.traffic;
		const Traffic savedGlobal = global;
		const double reserve = kind == wire::Kind::ChunkFragment ? kBulkReserve : 0;
		if (!peer.takeKind(now, kind) || !peer.takeTraffic(now, bytes.size(), reserve) ||
		    !global.take(now, bytes.size(), kGlobalOutbound, reserve) || !socket.send(target, bytes))
		{
			family = savedFamily;
			peer.traffic = savedPeer;
			global = savedGlobal;
			return false;
		}
		if (sentBytes)
			*sentBytes += bytes.size();
		return true;
	}

	bool send(Time now, const wire::Packet &packet)
	{
		wire::Datagram frame;
		if (wire::encode(endpoint, packet, frame) != wire::CodecStatus::Ok)
			throw std::logic_error("invalid outbound UDP packet");
		return send(now, kindOf(packet), frame);
	}
};

// RFC 6298 estimator. The caller applies Karn's rule by sampling only frames
// that were sent once.
class RetryTimer
{
public:
	void sample(Clock::duration rtt)
	{
		rtt = std::max(rtt, Clock::duration::zero());
		if (!m_measured)
		{
			m_smoothed = rtt;
			m_variation = rtt / 2;
			m_measured = true;
		}
		else
		{
			const auto error = m_smoothed > rtt ? m_smoothed - rtt : rtt - m_smoothed;
			m_variation += (error - m_variation) / 4;
			m_smoothed += (rtt - m_smoothed) / 8;
		}
		m_base = std::clamp(m_smoothed + std::max(4 * m_variation, kRetryMargin), kMinRetry, kMaxRetry);
		m_timeout = m_base;
	}

	// An ACK of a retransmitted frame cannot feed the estimate, but the path
	// is no slower than the time since the first transmission. That bound is
	// safe to end an exaggerated backoff early.
	void limitBackoff(Clock::duration sinceFirst)
	{
		m_timeout = std::min(m_timeout, std::max(m_base, sinceFirst + kRetryMargin));
	}
	void backOff() { m_timeout = std::min(2 * m_timeout, std::max(m_base, kMaxBackoff)); }
	Clock::duration timeout() const { return m_timeout; }

private:
	Clock::duration m_smoothed{}, m_variation{}, m_base{kInitialRetry}, m_timeout{kInitialRetry};
	bool m_measured{};
};

// Sliding reliable window with cumulative ACKs. A loss rewinds to the oldest
// unacknowledged frame, which suits receivers that drop gaps as well as those
// that hold later frames and jump ahead in one ACK. The congestion window
// bounds the frames in flight on a path slower than the pacing budgets.
struct Link
{
	enum class Send : uint8_t { Idle, Sent, Blocked };

	// Chunk fragments leave slots for results, inventories and controls.
	static constexpr size_t kBulkWindow = 48;
	static constexpr double kInitialCongestion = 16, kMinThreshold = 8;
	static constexpr unsigned kDuplicateAcks = 3;

	struct Frame
	{
		wire::Datagram datagram;
		wire::Kind kind;
		Time firstSentAt{}, sentAt{};
		bool resent{};
	};

	Link(wire::SessionScope scope, Time now)
		: scope(scope), incoming(scope), lastReceived(now), nextHeartbeat(now) {}

	// False while an earlier frame waits to be sent, so that new controls can
	// always go ahead of data that has not been queued yet. This includes a
	// recovery, and costs controls no time there: the lane is ordered, so a
	// control queued sooner would still follow every frame of the rewound
	// window. Waiting lets a newer inventory replace an unsent one.
	bool canQueue(bool bulk = false) const
	{
		return inFlight == window.size() && window.size() < (bulk ? kBulkWindow : wire::kReliableWindow) &&
			static_cast<double>(window.size()) < congestion && acknowledged + window.size() < wire::kMaxSequence;
	}

	void queue(wire::Endpoint endpoint, wire::Payload payload, Time now)
	{
		const wire::Packet packet{scope, acknowledged + window.size() + 1, std::move(payload)};
		Frame frame{.datagram = {}, .kind = kindOf(packet)};
		if (window.size() == wire::kReliableWindow ||
		    wire::encode(endpoint, packet, frame.datagram) != wire::CodecStatus::Ok)
			throw std::logic_error("invalid reliable enqueue");
		if (window.empty())
			progressAt = now;
		window.push_back(frame);
	}

	// True when the ACK retired at least one frame.
	bool acknowledge(uint64_t through, Time now)
	{
		if (through == acknowledged && inFlight != 0)
		{
			if (++duplicateAcks == kDuplicateAcks && acknowledged >= recoverThrough)
				rewind();
			return false;
		}
		if (through <= acknowledged || through > acknowledged + sent)
			return false;
		const auto count = static_cast<size_t>(through - acknowledged);
		const auto end = window.begin() + static_cast<std::ptrdiff_t>(count);
		if (std::none_of(window.begin(), end, [](const Frame &frame) { return frame.resent; }))
			retry.sample(now - std::prev(end)->sentAt);
		else
			retry.limitBackoff(now - window.front().firstSentAt);
		window.erase(window.begin(), end);
		sent -= count;
		inFlight -= std::min(inFlight, count);
		const bool recovering = acknowledged < recoverThrough;
		acknowledged = through;
		duplicateAcks = 0;
		progressAt = now;
		retryAt = now + retry.timeout();
		congestion += congestion < threshold ? static_cast<double>(count) : static_cast<double>(count) / congestion;
		if (recovering && acknowledged >= recoverThrough)
			congestion = std::max(congestion, threshold);
		congestion = std::min(congestion, static_cast<double>(wire::kReliableWindow));
		return true;
	}

	void checkTimeout(Time now)
	{
		if (inFlight == 0 || now < retryAt)
			return;
		rewind();
		retry.backOff();
	}

	// Transmit the next due frame. The caller loops, which lets a server
	// alternate between peers.
	Send sendNext(Sender sender, Time now)
	{
		if (inFlight == window.size() || static_cast<double>(inFlight + 1) > congestion)
			return Send::Idle;
		auto &frame = window[inFlight];
		if (!sender.send(now, frame.kind, frame.datagram))
			return Send::Blocked;
		frame.sentAt = now;
		if (inFlight++ == 0)
			retryAt = now + retry.timeout();
		if (inFlight > sent)
		{
			sent = inFlight;
			frame.firstSentAt = now;
		}
		else
			frame.resent = true;
		nextHeartbeat = now + kHeartbeatInterval;
		return Send::Sent;
	}

	void flushAck(Sender sender, Time now)
	{
		if (ack && incoming.reliableThrough() != 0 &&
		    sender.send(now, {scope, 0, wire::Ack{incoming.reliableThrough()}}))
		{
			ack = false;
			nextHeartbeat = now + kHeartbeatInterval;
		}
	}

	bool sendFresh(Sender sender, Time now, wire::Payload payload)
	{
		if (freshSent == wire::kMaxSequence || !sender.send(now, {scope, freshSent + 1, std::move(payload)}))
			return false;
		++freshSent;
		nextHeartbeat = now + kHeartbeatInterval;
		return true;
	}

	void flushHeartbeat(Sender sender, Time now)
	{
		if (now >= nextHeartbeat && !sendFresh(sender, now, wire::Heartbeat{}))
			nextHeartbeat = now + kHeartbeatRetry;
	}

	bool flush(Sender sender, Time now)
	{
		flushAck(sender, now);
		checkTimeout(now);
		bool any = false;
		while (sendNext(sender, now) == Send::Sent)
			any = true;
		flushHeartbeat(sender, now);
		return any;
	}

	bool expired(Time now) const
	{
		return now - lastReceived >= kIdleTimeout || (!window.empty() && now - progressAt >= kReliableTimeout) ||
			freshSent == wire::kMaxSequence || acknowledged == wire::kMaxSequence;
	}

	// Sequence for a one-shot closing control. Frames that were queued but
	// never sent are abandoned with the session.
	uint64_t closingSequence() const { return acknowledged + sent + 1; }

	template<class Predicate>
	bool holds(Predicate predicate) const
	{
		return std::any_of(window.begin(), window.end(), [&](const Frame &frame) { return predicate(frame.kind); });
	}

	wire::SessionScope scope;
	wire::ReceiveWindow incoming;
	Time lastReceived, nextHeartbeat;
	RetryTimer retry;
	std::deque<Frame> window; // sequences acknowledged + 1 onwards
	size_t inFlight{};        // prefix sent since the last rewind
	size_t sent{};            // prefix sent at least once
	uint64_t freshSent{}, acknowledged{};
	double congestion{kInitialCongestion}, threshold{static_cast<double>(wire::kReliableWindow)};
	Time retryAt{}, progressAt{};
	bool ack{};

private:
	void rewind()
	{
		// Repeated timeouts within one recovery describe the same loss.
		if (acknowledged >= recoverThrough)
			threshold = std::max(static_cast<double>(inFlight) / 2, kMinThreshold);
		recoverThrough = acknowledged + sent;
		inFlight = 0;
		congestion = 1;
		duplicateAcks = 0;
	}

	uint64_t recoverThrough{};
	unsigned duplicateAcks{};
};

// Decoded reliable frames that arrived ahead of a gap, at most one window.
class ReorderBuffer
{
public:
	void hold(const wire::Packet &packet, uint64_t through)
	{
		if (packet.sequence > through && packet.sequence - through <= wire::kReliableWindow)
			(*m_slots)[packet.sequence % wire::kReliableWindow] = packet;
	}

	std::optional<wire::Packet> take(uint64_t sequence)
	{
		auto &slot = (*m_slots)[sequence % wire::kReliableWindow];
		return slot && slot->sequence == sequence ? std::exchange(slot, std::nullopt) : std::nullopt;
	}

	void clear() { m_slots->fill(std::nullopt); }

private:
	using Slots = std::array<std::optional<wire::Packet>, wire::kReliableWindow>;
	std::unique_ptr<Slots> m_slots{std::make_unique<Slots>()};
};

} // namespace net::udp
