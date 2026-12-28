#include <Network/ServerTransport.hpp>
#include <Network/UdpLink.hpp>

#include <Chunk/TerrainGenerator.hpp>

#include <functional>
#include <iostream>
#include <map>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

namespace
{
using namespace net;
using namespace std::chrono_literals;
using udp::Clock;
using udp::Time;
using Milliseconds = std::chrono::milliseconds;
const auto loopback = udp::parseAddress("127.0.0.1", 0);
constexpr wire::SessionScope scope{1, 1};

void require(bool condition, const std::string &message)
{
	if (!condition)
		throw std::runtime_error(message);
}

wire::ChunkFragment fragment(uint64_t transfer, uint8_t index)
{
	wire::ChunkFragment part;
	part.baseline = {transfer, {0, 0}, {1, 0}, 1, 0, 0};
	part.index = index;
	return part;
}

// A sending link with its budgets. The kernel swallows the datagrams, and
// tests carry frames over a virtual path instead.
struct Source
{
	udp::Sender sender() { return {socket, sink.address(), wire::Endpoint::Server, rate, global}; }

	udp::Socket socket{loopback}, sink{loopback};
	udp::Rate rate{.pipelined = true, .traffic = {}, .families = {}};
	udp::Traffic global;
	udp::Link link{scope, Time{}};
};

struct PathResult
{
	std::vector<uint64_t> delivered;
	unsigned sends{}, resends{};
	Clock::duration elapsed{};
};

// The receiver pumps once per 16 ms frame and coalesces its ACKs, like the
// graphical client. transit gives the arrival delays of each transmission.
PathResult transfer(unsigned frames, Milliseconds oneWay, bool holdsGaps,
	const std::function<std::vector<Milliseconds>(unsigned)> &transit,
	const std::function<bool(unsigned)> &dropAck = [](unsigned) { return false; })
{
	Source source;
	auto &link = source.link;
	wire::ReceiveWindow incoming(scope);
	udp::ReorderBuffer reordered;
	udp::Rate receiveRate{.pipelined = true, .headroom = udp::kReceiveHeadroom, .traffic = {}, .families = {}};
	std::multimap<Time, wire::Datagram> down;
	std::multimap<Time, uint64_t> up;
	PathResult result;
	unsigned queued = 0, acks = 0;
	for (Time now{}; now < Time{} + 300s; now += 1ms)
	{
		while (!up.empty() && up.begin()->first <= now)
		{
			if (link.acknowledge(up.begin()->second, now))
				link.lastReceived = now;
			up.erase(up.begin());
		}
		require(!link.expired(now), "transfer stopped progressing");
		if (queued == frames && link.window.empty())
		{
			result.elapsed = now - Time{};
			std::cout << "PATH frames=" << frames << " one_way_ms=" << oneWay.count() << " holds_gaps=" << holdsGaps
				<< " ms=" << result.elapsed / 1ms << " sends=" << result.sends << " resends=" << result.resends << '\n';
			return result;
		}
		link.checkTimeout(now);
		for (;;)
		{
			if (queued < frames && link.canQueue(true))
			{
				link.queue(wire::Endpoint::Server, fragment(queued / 60 + 1, static_cast<uint8_t>(queued % 60)), now);
				++queued;
			}
			const bool resend = link.inFlight < link.sent;
			if (link.sendNext(source.sender(), now) != udp::Link::Send::Sent)
				break;
			result.resends += resend;
			for (const auto delay : transit(result.sends++))
				down.emplace(now + oneWay + delay, link.window[link.inFlight - 1].datagram);
		}
		if ((now - Time{}) % 16ms != 0ms)
			continue;
		bool ack = false;
		while (!down.empty() && down.begin()->first <= now)
		{
			const auto bytes = down.begin()->second.view();
			wire::Packet packet;
			require(wire::decode(wire::Endpoint::Server, bytes, packet) == wire::CodecStatus::Ok, "decode fragment");
			require(receiveRate.takeTraffic(now, bytes.size()) && receiveRate.takeKind(now, wire::Kind::ChunkFragment),
				"receiver policed a paced sender");
			down.erase(down.begin());
			const auto status = incoming.admit(packet);
			ack = true;
			if (status == wire::ReceiveStatus::Accepted)
				result.delivered.push_back(packet.sequence);
			else if (status == wire::ReceiveStatus::Gap && holdsGaps)
				reordered.hold(packet, incoming.reliableThrough());
			while (auto next = reordered.take(incoming.reliableThrough() + 1))
			{
				require(incoming.admit(*next) == wire::ReceiveStatus::Accepted, "held frame lost its turn");
				result.delivered.push_back(next->sequence);
			}
		}
		if (ack && incoming.reliableThrough() != 0 && !dropAck(acks++))
			up.emplace(now + oneWay, incoming.reliableThrough());
	}
	throw std::runtime_error("transfer did not finish");
}

void requireExactOrder(const PathResult &result, unsigned frames, const char *path)
{
	require(result.delivered.size() == frames, std::string(path) + ": wrong delivery count");
	for (unsigned i = 0; i < frames; ++i)
		require(result.delivered[i] == i + 1, std::string(path) + ": frames were lost, repeated or reordered");
}

void testCleanPaths()
{
	const auto direct = [](unsigned) { return std::vector{0ms}; };
	for (const auto oneWay : {0ms, 15ms, 75ms, 300ms})
		for (const bool holdsGaps : {false, true})
		{
			const auto result = transfer(160, oneWay, holdsGaps, direct);
			requireExactOrder(result, 160, "clean path");
			require(result.resends == 0, "spurious retransmit on a clean path");
			const auto rounds = result.elapsed / (2 * oneWay + 16ms);
			require(rounds <= 12, "delivery still costs a round trip per frame");
			if (oneWay == 75ms)
				require(result.elapsed <= 1500ms, "150 ms path missed its pipelined budget");
		}
}

void testImpairedPaths()
{
	const auto impaired = [](unsigned send) -> std::vector<Milliseconds> {
		if (send % 10 == 3)
			return {};                    // lost
		if (send % 7 == 2)
			return {0ms, 40ms};           // duplicated
		if (send % 11 == 5)
			return {30ms};                // overtaken by its successors
		return {0ms};
	};
	for (const auto oneWay : {0ms, 75ms})
		for (const bool holdsGaps : {false, true})
		{
			const auto result = transfer(600, oneWay, holdsGaps, impaired, [](unsigned ack) { return ack % 10 == 4; });
			requireExactOrder(result, 600, "impaired path");
			require(result.resends > 0, "losses did not cause a retransmit");
			// One frame per round trip plus 150 ms for each of the 60 losses.
			// A receiver that drops gaps repeats whole runs under this load
			// and only has to finish.
			const auto stopAndWait = 600 * (2 * oneWay + 16ms) + 60 * 150ms;
			require(!holdsGaps || result.elapsed < stopAndWait / 2,
				"pipelining lost its advantage on an impaired path");
		}
	// One loss in a full window. A receiver that keeps later frames needs only
	// the missing one, and duplicate ACKs beat the retransmission timer.
	const auto single = [](unsigned send) { return send == 100 ? std::vector<Milliseconds>{} : std::vector{0ms}; };
	const auto held = transfer(400, 75ms, true, single);
	const auto dropped = transfer(400, 75ms, false, single);
	requireExactOrder(held, 400, "single loss");
	requireExactOrder(dropped, 400, "single loss without reordering");
	require(held.resends <= 2 && held.resends < dropped.resends, "held frames were sent again");
}

void testWindowBounds()
{
	Source source;
	auto &link = source.link;
	const Time now{};
	const auto fill = [&](bool bulk) {
		size_t count = 0;
		while (link.canQueue(bulk))
		{
			bulk ? link.queue(wire::Endpoint::Server, fragment(1, 0), now)
			     : link.queue(wire::Endpoint::Server, wire::ActionResult{1, 0, 1, 0, wire::ActionKind::Select,
			           wire::ActionCode::Accepted}, now);
			++count;
			source.rate = {.pipelined = true, .traffic = {}, .families = {}};
			require(link.sendNext(source.sender(), now) == udp::Link::Send::Sent, "budgeted frame was not sent");
		}
		return count;
	};
	require(fill(true) == static_cast<size_t>(udp::Link::kInitialCongestion), "unprobed path got a full window");
	require(link.sendNext(source.sender(), now) == udp::Link::Send::Idle, "sent beyond the congestion window");
	require(!link.acknowledge(17, now) && !link.acknowledge(wire::kMaxSequence, now) && link.window.size() == 16,
		"ACK for unsent data was accepted");
	require(link.acknowledge(16, now) && !link.acknowledge(3, now) && link.window.empty(), "cumulative ACK failed");
	link.congestion = static_cast<double>(wire::kReliableWindow);
	require(fill(true) == udp::Link::kBulkWindow && !link.canQueue(true), "chunk fragments took the control slots");
	require(fill(false) == wire::kReliableWindow - udp::Link::kBulkWindow, "controls could not use their slots");
	bool refused = false;
	try
	{
		link.queue(wire::Endpoint::Server, fragment(1, 0), now);
	}
	catch (const std::logic_error &)
	{
		refused = true;
	}
	require(refused && link.window.size() == wire::kReliableWindow, "reliable window is not bounded");

	// The last usable sequence closes the lane instead of wrapping.
	Source last;
	last.link.acknowledged = wire::kMaxSequence - 2;
	for (int i = 0; i < 2; ++i)
	{
		require(last.link.canQueue(), "final sequences were refused");
		last.link.queue(wire::Endpoint::Server, fragment(1, 0), now);
		require(last.link.sendNext(last.sender(), now) == udp::Link::Send::Sent, "send final sequence");
	}
	require(!last.link.canQueue() && last.link.acknowledge(wire::kMaxSequence, now) && last.link.expired(now),
		"exhausted sequence space did not retire the link");

	// Buffer slots are reused modulo the window and never return stale frames.
	udp::ReorderBuffer buffer;
	const auto packet = [](uint64_t sequence) { return wire::Packet{scope, sequence, fragment(sequence, 0)}; };
	for (uint64_t through = 0; through < 1000; through += 3)
	{
		buffer.hold(packet(through + 3), through);
		buffer.hold(packet(through + 2), through);
		buffer.hold(packet(through + wire::kReliableWindow + 1), through); // beyond the window
		buffer.hold(packet(through), through);                              // already delivered
		require(!buffer.take(through + 1) && buffer.take(through + 2) == packet(through + 2) &&
			buffer.take(through + 3) == packet(through + 3) && !buffer.take(through + 3) && !buffer.take(through),
			"reorder buffer mixed up reused slots");
	}
}

void testTrafficBudgets()
{
	// A refusal by either bucket must leave the other one untouched.
	constexpr udp::TrafficLimits limits{{1, 2}, {1, 100}};
	const Time now{};
	udp::Traffic traffic;
	for (int i = 0; i < 5; ++i)
		require(!traffic.take(now, 101, limits), "oversized frame passed the bandwidth budget");
	require(traffic.take(now, 40, limits) && traffic.take(now, 40, limits),
		"frames refused for bandwidth used up the frame budget");
	require(!traffic.take(now, 20, limits), "frame budget is not bounded");
	require(traffic.bandwidth.take(now, 20, limits.bandwidth), "frame refused by count used up bandwidth");
}

void testRetryTimer()
{
	Source source;
	auto &link = source.link;
	std::vector<Milliseconds> sends;
	link.retry.sample(100ms); // 300 ms with an initial variation of half the sample
	link.queue(wire::Endpoint::Server, fragment(1, 0), Time{});
	Time now{};
	for (; !link.expired(now); now += 1ms)
	{
		link.checkTimeout(now);
		if (link.sendNext(source.sender(), now) == udp::Link::Send::Sent)
			sends.push_back(std::chrono::duration_cast<Milliseconds>(now - Time{}));
	}
	require(sends == std::vector<Milliseconds>{0ms, 300ms, 900ms, 1900ms, 2900ms, 3900ms, 4900ms} && now == Time{} + 5s,
		"unanswered frame did not follow the bounded backoff");

	// Karn's rule: an ACK for a retransmitted frame is ambiguous. It took up
	// to 5 s here, which leaves the backoff in place.
	require(link.acknowledge(1, now) && link.retry.timeout() == udp::kMaxBackoff, "ambiguous ACK reset the timer");
	link.queue(wire::Endpoint::Server, fragment(1, 0), now);
	require(link.sendNext(source.sender(), now) == udp::Link::Send::Sent, "send after recovery");
	require(link.acknowledge(2, now + 100ms) && link.retry.timeout() == 250ms, "clean ACK did not restore the estimate");

	// A path that slows down from 20 ms to 600 ms retransmits early at first.
	// The time since the first transmission bounds the timeout from below, so
	// the next frame is measured instead of being repeated forever.
	udp::RetryTimer slowed;
	slowed.sample(20ms);
	slowed.backOff();
	slowed.backOff();
	slowed.backOff();
	slowed.limitBackoff(600ms);
	require(slowed.timeout() == 650ms, "backoff did not settle just above the observed delay");
	slowed.limitBackoff(10ms);
	require(slowed.timeout() == udp::kMinRetry, "early ACK kept an exaggerated backoff");

	udp::RetryTimer timer;
	for (int i = 0; i < 100; ++i)
		timer.sample(150ms);
	require(timer.timeout() >= 200ms && timer.timeout() < 210ms, "stable 150 ms path has no safety margin");
	for (int i = 0; i < 100; ++i)
		timer.sample(0ms);
	require(timer.timeout() == udp::kMinRetry, "loopback estimate fell below the frame-paced floor");
	timer.sample(1min);
	require(timer.timeout() == udp::kMaxRetry, "retry timer is not bounded");
}

struct ChunkOwner : udp::SessionOwner
{
	udp::SessionAdmission joinRemote(const wire::PlayerKey &) override { return {sim::PlayerId{nextPlayer++}, tick, 1}; }
	bool activateRemote(sim::PlayerId) override { return true; }
	void leaveRemote(sim::PlayerId) override {}
	std::optional<wire::ActionResult> receiveRemote(sim::PlayerId, const udp::SessionIntents &) override
	{
		return std::nullopt;
	}
	wire::PlayerSnapshot snapshotRemote(sim::PlayerId player) const override
	{
		wire::PlayerSnapshot snapshot{.tick = tick, .count = 1};
		snapshot.players[0].player = player;
		return snapshot;
	}
	std::optional<udp::WorldUpdate> nextWorldUpdate(sim::PlayerId, bool allowBaseline) override
	{
		if (!allowBaseline || !streaming)
			return std::nullopt;
		auto transfer = std::make_unique<udp::ChunkTransfer>();
		transfer->payload.fill(0);
		transfer->baseline = {++transfers, {0, 0}, {1, 0}, 1, 0, 0}; // raw, 60 fragments
		return udp::WorldUpdate{std::move(transfer)};
	}

	uint32_t nextPlayer{2};
	uint64_t tick{}, transfers{};
	bool streaming{};
};

struct RawPeer
{
	udp::Socket socket{loopback};
	std::optional<wire::SessionScope> session;
	std::optional<wire::ReceiveWindow> incoming;
	uint64_t heartbeats{};
	unsigned fragments{}, snapshots{};
	bool silent{};
};

// Every peer streams raw chunks at once and overruns the process budget.
void testFairSharing()
{
	constexpr size_t peerCount = 8, stalled = 6, legacy = 7;
	ChunkOwner owner;
	udp::ServerTransport server(loopback, peerCount, {42, TerrainGenerator::kGeneratorVersion});
	std::vector<std::unique_ptr<RawPeer>> peers;
	Time now{};
	uint64_t clientSent = 0, clientReceived = 0;
	const auto send = [&](RawPeer &peer, const wire::Packet &packet) {
		wire::Datagram bytes;
		require(wire::encode(wire::Endpoint::Client, packet, bytes) == wire::CodecStatus::Ok &&
			peer.socket.send(server.address(), bytes.view()), "send raw client packet");
		clientSent += bytes.view().size();
	};
	const auto patience = Clock::now() + 45s;
	const auto step = [&](Clock::duration elapsed) {
		now += elapsed;
		do // macOS delivers loopback datagrams asynchronously.
		{
			server.poll(now);
			require(Clock::now() < patience, "server did not receive the client datagrams");
		}
		while (server.tryMonitor()->receivedBytes < clientSent);
		++owner.tick;
		server.serviceOwner(owner, owner.tick);
		server.poll(now);
		const auto sent = server.tryMonitor()->sentBytes;
		for (bool first = true; first || clientReceived < sent; first = false)
		{
			require(Clock::now() < patience, "clients did not receive the server datagrams");
			for (const auto &peer : peers)
			{
				udp::Received frame;
				bool ack = false;
				while (peer->socket.receive(frame))
				{
					clientReceived += frame.size;
					wire::Packet packet;
					require(wire::decode(wire::Endpoint::Server, std::span(frame.bytes).first(frame.size), packet) ==
						wire::CodecStatus::Ok, "decode server packet");
					if (std::holds_alternative<wire::Welcome>(packet.payload))
					{
						peer->session = packet.scope;
						peer->incoming.emplace(packet.scope);
						send(*peer, {packet.scope, ++peer->heartbeats, wire::Heartbeat{}});
					}
					peer->snapshots += std::holds_alternative<wire::PlayerSnapshot>(packet.payload);
					if (!std::holds_alternative<wire::ChunkFragment>(packet.payload))
						continue;
					peer->fragments += peer->incoming->admit(packet) == wire::ReceiveStatus::Accepted;
					ack = !peer->silent;
				}
				if (ack)
					send(*peer, {*peer->session, 0, wire::Ack{peer->incoming->reliableThrough()}});
			}
		}
	};
	for (size_t i = 0; i < peerCount; ++i)
	{
		auto &peer = *peers.emplace_back(std::make_unique<RawPeer>());
		peer.silent = i == stalled;
		const uint16_t newest = i == legacy ? wire::kVersion : wire::kPipelinedVersion;
		wire::PlayerKey key{};
		key[0] = static_cast<uint8_t>(i + 1);
		send(peer, {{}, 0, wire::Hello{i + 1, wire::kVersion, newest, wire::localCompatibility(), key}});
		step(500ms); // Peers share one discovery budget on 127.0.0.1.
		require(peer.session.has_value(), "raw peer did not join");
	}
	step(0ms);
	for (const auto &peer : peers)
		peer->snapshots = peer->fragments = 0;
	owner.streaming = true;
	const auto start = now;
	size_t peakTransfers = 0;
	while (now - start < 3s)
	{
		step(std::chrono::microseconds(16667));
		peakTransfers = std::max(peakTransfers, server.worldSendQueue().baselines);
	}
	unsigned least = UINT32_MAX, most = 0;
	for (size_t i = 0; i < stalled; ++i)
	{
		least = std::min(least, peers[i]->fragments);
		most = std::max(most, peers[i]->fragments);
	}
	std::cout << "FAIRNESS least=" << least << " most=" << most << " stalled=" << peers[stalled]->fragments
		<< " legacy=" << peers[legacy]->fragments << " snapshots=" << peers[0]->snapshots
		<< " peak_transfers=" << peakTransfers << '\n';
	require(least >= 1000 && least * 10 >= most * 9, "a peer was starved of its share of the process budget");
	require(peers[stalled]->fragments <= wire::kReliableWindow, "a silent peer received more than one window");
	require(peers[legacy]->fragments >= 120 && peers[legacy]->fragments <= 3 * 60 + 16,
		"a client without pipelined budgets was overrun or starved");
	for (const auto &peer : peers)
		require(peer->snapshots >= 58, "chunk streaming displaced gameplay snapshots");
	require(peakTransfers <= udp::kMaxConcurrentChunkTransfers, "transfer buffers are not bounded");
	server.stop(owner);
}

void testWakeups()
{
	udp::Waker waker;
	udp::Socket socket(loopback), other(loopback);
	const auto timed = [](auto &&action) {
		const auto start = Clock::now();
		action();
		return Clock::now() - start;
	};
	require(timed([&] { waker.wait(&socket, 30ms); }) >= 25ms, "idle wait returned early");
	const std::array<uint8_t, 1> byte{};
	require(other.send(socket.address(), byte), "send readiness datagram");
	require(timed([&] { waker.wait(&socket, 5s); }) < 2s, "readable socket did not end the wait");
	require(timed([&] { waker.wait(nullptr, 30ms); }) >= 25ms, "ignored socket ended the wait");
	for (int i = 0; i < 20; ++i)
	{
		std::jthread notifier([&] {
			std::this_thread::sleep_for(1ms);
			waker.notify();
			waker.notify();
		});
		udp::Received frame;
		while (socket.receive(frame)) {}
		require(timed([&] { waker.wait(&socket, 5s); }) < 2s, "notification was lost");
	}
	ChunkOwner owner;
	udp::ServerTransport server(loopback, 1, {42, TerrainGenerator::kGeneratorVersion});
	server.start();
	std::this_thread::sleep_for(20ms);
	require(timed([&] { server.stop(owner); }) < 2s, "stop did not wake the idle worker");
	server.rethrowIoError();
}
} // namespace

int main()
{
	try
	{
		testCleanPaths();
		testImpairedPaths();
		testWindowBounds();
		testTrafficBudgets();
		testRetryTimer();
		testFairSharing();
		testWakeups();
	}
	catch (const std::exception &error)
	{
		std::cerr << error.what() << '\n';
		return 1;
	}
}
