#include "ServerTransport.hpp"
#include "UdpLink.hpp"

#include <atomic>
#include <deque>
#include <exception>
#include <mutex>
#include <stdexcept>
#include <stop_token>
#include <thread>
#include <vector>

namespace net::udp
{
namespace
{
// Longest waits of the IO worker without a datagram or an owner wakeup. The
// owner publishes every tick, so these only bound timers and paced retries.
constexpr auto kPacedWait = 4ms;
constexpr auto kSessionWait = 10ms;
constexpr auto kIdleWait = 100ms;

bool worldKind(wire::Kind kind)
{
	return kind == wire::Kind::ChunkFragment || kind == wire::Kind::ChunkRemove ||
		kind == wire::Kind::WorldEdit || kind == wire::Kind::Resync;
}

struct Mailbox
{
	uint64_t generation{};
	bool closing{}, confirmed{}, active{}, spawnFailed{}, moderated{};
	uint64_t inputClosedThrough{};
	std::optional<SessionAdmission> admission;
	wire::PlayerKey playerKey{};
	SessionIntents intents;
	std::optional<wire::ActionResult> result;
	std::optional<wire::Inventory> inventory;
	uint64_t stagedInventoryRevision{}, queuedInventoryRevision{}, resultInventoryRevision{};
	std::optional<wire::PlayerSnapshot> snapshot;
	std::optional<uint64_t> lastSnapshotTick;
	std::optional<EntitySnapshots> entities;
	std::optional<uint64_t> lastEntityTick;
	std::deque<WorldUpdate> worldUpdates; // ordered, at most kMaxStagedWorldUpdates
	size_t baselines{};                   // staged or being split into fragments
	bool worldInFlight{}, worldClosed{};  // closed by a staged Resync
	WorldTraffic worldTraffic;

	bool worldBusy() const { return worldInFlight || !worldUpdates.empty(); }

	void stageInventory(const std::optional<wire::Inventory> &update)
	{
		if (update && update->revision > stagedInventoryRevision)
		{
			inventory = update;
			stagedInventoryRevision = update->revision;
		}
	}
};

struct Peer
{
	Address address;
	uint64_t nonce{};
	Time joinDeadline{};
	Time nextSnapshot{};
	Time nextEntitySnapshot{}, nextInventory{};
	std::optional<Link> link;
	std::optional<wire::Welcome> welcome;
	Rate inbound, outbound;
	uint64_t nextAction{1}, lastInputTick{};
	std::unique_ptr<ChunkTransfer> transfer;
	uint8_t nextFragment{};
	std::optional<Time> welcomeSentAt;
	bool welcomeRetransmitted{};
	std::optional<Time> resyncDeadline;
	std::optional<Time> moderationDeadline;
	bool confirmed{}, closing{}, waitingForResult{};
};

struct OwnerInbox
{
	size_t slot{};
	std::optional<SessionAdmission> admission;
	wire::PlayerKey playerKey{};
	SessionIntents intents;
	bool closing{}, confirmed{}, active{}, spawnFailed{};
};

struct Discovery
{
	Rate inbound, outbound;
};

size_t checkedCap(size_t cap)
{
	if (cap > monitoring::kMaxPlayers)
		throw std::invalid_argument("remote session cap exceeds 255");
	return cap;
}
} // namespace

struct ServerTransport::Impl
{
	Impl(Address bind, size_t cap, SessionWorld world)
		: socket(bind), world(world), worldId(world.id ? world.id : randomId()),
		  peers(checkedCap(cap)), mailboxes(peers.size())
	{
		ownerInbox.reserve(peers.size());
		ready.reserve(peers.size());
		worldReady.reserve(peers.size());
	}

	Sender sender(Peer &peer)
	{
		return {socket, peer.address, wire::Endpoint::Server, peer.outbound, globalOut, &sentBytes};
	}

	void markClosing(Peer &peer, Mailbox &box)
	{
		peer.closing = box.closing = true;
		box.intents = {};
		box.result.reset();
		box.inventory.reset();
		box.snapshot.reset();
		box.entities.reset();
		box.worldUpdates.clear();
		box.worldInFlight = false;
		peer.transfer.reset();
		activeBaselines -= std::exchange(box.baselines, 0);
	}

	void close(size_t slot)
	{
		std::lock_guard lock(mutex);
		markClosing(peers[slot], mailboxes[slot]);
	}

	void sendWelcome(Peer &peer, Time now)
	{
		if (peer.welcome && sender(peer).send(now, {peer.link->scope, 0, *peer.welcome}))
		{
			peer.welcomeRetransmitted = peer.welcomeSentAt.has_value();
			peer.welcomeSentAt = now;
		}
	}

	Discovery &discovery(Address address)
	{
		// Fixed hash buckets prevent per-source allocation under address churn.
		// Colliding IPv4 sources share the same conservative discovery budget.
		const uint32_t hash = address.ipv4 * 0x9e3779b9u;
		return discoveryRates[hash >> 24];
	}

	void hello(Address from, Peer *existing, const wire::Hello &msg, Time now)
	{
		auto &rates = discovery(from);
		if (!rates.inbound.takeKind(now, wire::Kind::Hello))
			return;
		const auto reject = [&](wire::RejectReason reason) {
			Sender{socket, from, wire::Endpoint::Server, rates.outbound, globalOut, &sentBytes}.send(now,
				{{}, 0, wire::Reject{msg.nonce, reason, wire::kVersion, wire::kVersion}});
		};
		if (const auto reason = wire::rejectHello(msg, compatibility))
			return reject(*reason);
		if (existing)
		{
			if (!existing->closing && existing->nonce == msg.nonce)
				sendWelcome(*existing, now);
			// A different nonce alone cannot displace a scoped session.
			return;
		}
		const auto available = std::find_if(peers.begin(), peers.end(), [](const Peer &p) { return !p.link; });
		if (available == peers.end())
			return reject(wire::RejectReason::Full);

		if (generation == UINT64_MAX)
			throw std::runtime_error("UDP session generation exhausted");
		uint64_t capability;
		do
		{
			capability = randomId();
		}
		while (std::any_of(peers.begin(), peers.end(), [capability](const Peer &p) {
			return p.link && p.link->scope.sessionId == capability;
		}));
		available->address = from;
		available->nonce = msg.nonce;
		available->joinDeadline = now + kJoinTimeout;
		available->link.emplace(wire::SessionScope{capability, epoch}, now);
		available->outbound.pipelined = msg.maxVersion >= wire::kPipelinedVersion;
		const auto slot = static_cast<size_t>(available - peers.begin());
		std::lock_guard lock(mutex);
		mailboxes[slot].generation = ++generation;
		mailboxes[slot].playerKey = msg.playerKey;
	}

	void receive(const Received &frame, Time now)
	{
		if (!globalIn.take(now, frame.size, kGlobalInbound))
		{
			flooded = true;
			return;
		}
		if (frame.from.port == 0)
			return;
		auto it = std::find_if(peers.begin(), peers.end(), [&](const Peer &p) {
			return p.link && p.address == frame.from;
		});
		auto &rate = it == peers.end() ? discovery(frame.from).inbound : it->inbound;
		if (!rate.takeTraffic(now, frame.size) || frame.size > wire::kDatagramBytes)
			return;
		wire::Packet packet;
		if (wire::decode(wire::Endpoint::Client, {frame.bytes.data(), frame.size}, packet) != wire::CodecStatus::Ok)
			return;
		if (const auto *msg = std::get_if<wire::Hello>(&packet.payload))
			return hello(frame.from, it == peers.end() ? nullptr : &*it, *msg, now);
		if (it == peers.end() || !it->welcome || it->link->scope != packet.scope)
			return;
		const auto kind = kindOf(packet);
		if (!rate.takeKind(now, kind))
			return;

		const size_t slot = static_cast<size_t>(it - peers.begin());
		auto &peer = *it;
		auto &link = *peer.link;
		if (peer.closing)
		{
			if (const auto *ack = std::get_if<wire::Ack>(&packet.payload); peer.moderationDeadline && ack)
				link.acknowledge(ack->through, now);
			return;
		}
		if (const auto *ack = std::get_if<wire::Ack>(&packet.payload))
		{
			if (link.acknowledge(ack->through, now))
				link.lastReceived = now;
			return;
		}
		const auto *action = std::get_if<wire::Action>(&packet.payload);
		const bool departing = kind == wire::Kind::Disconnect || kind == wire::Kind::Resync;
		if (action && (peer.waitingForResult || action->actionId != peer.nextAction ||
		              link.holds([](wire::Kind held) { return held == wire::Kind::ActionResult; })))
		{
			// Capacity/content refusal cannot advance the receive cursor. An
			// earlier admission can still be acknowledged if its ACK was lost.
			link.ack = true;
			return;
		}
		{
			std::lock_guard lock(mutex);
			auto &box = mailboxes[slot];
			if (box.moderated)
				return;
			const auto *input = std::get_if<wire::Input>(&packet.payload);
			if (input && (!withinInputWindow(input->intendedTick, ownerTick) ||
			              input->intendedTick <= box.inputClosedThrough ||
			              input->intendedTick < peer.lastInputTick))
				return;
			const auto status = link.incoming.admit(packet);
			if (wire::policy(kind)->lane == wire::Lane::Reliable)
				link.ack = true;
			if (status != wire::ReceiveStatus::Accepted)
				return;
			link.lastReceived = now;
			if (!peer.confirmed && peer.welcomeSentAt && !peer.welcomeRetransmitted)
				link.retry.sample(now - *peer.welcomeSentAt);
			if (departing)
			{
				if (kind == wire::Kind::Resync && !peer.resyncDeadline)
				{
					++worldTraffic.resyncs;
					++box.worldTraffic.resyncs;
				}
				markClosing(peer, box);
			}
			else
				peer.confirmed = box.confirmed = true;

			if (input)
			{
				// Within the six-tick window different ticks cannot collide.
				// A newer sequence for the same tick replaces the sample.
				box.intents.inputs[input->intendedTick % kInputLeadTicks] = {packet.sequence, *input};
				peer.lastInputTick = input->intendedTick;
			}
			if (action)
			{
				box.intents.action = *action;
				peer.waitingForResult = true;
				++peer.nextAction;
			}
		}
		if (departing)
			link.flushAck(sender(peer), now);
	}

	void sendClosing(Peer &peer, Time now, wire::DisconnectReason reason)
	{
		if (const auto sequence = peer.link->closingSequence(); sequence <= wire::kMaxSequence)
			sender(peer).send(now, {peer.link->scope, sequence, wire::Disconnect{reason}});
	}

	void notifyModeration(Peer &peer, Time now)
	{
		// Wait briefly for the ACK of the frames in flight. The disconnect
		// follows them in the reliable order and is not retransmitted.
		if (peer.link->sent != 0 && now < *peer.moderationDeadline)
			return;
		sendClosing(peer, now, wire::DisconnectReason::Leaving);
		peer.moderationDeadline.reset();
	}

	void refresh(size_t slot, Time now)
	{
		auto &peer = peers[slot];
		if (!peer.link)
			return;
		if (peer.moderationDeadline)
			return notifyModeration(peer, now);
		if (peer.closing)
		{
			std::lock_guard lock(mutex);
			if (mailboxes[slot].generation == 0)
				peer = {};
			return;
		}
		if ((!peer.confirmed && now >= peer.joinDeadline) || peer.link->expired(now) ||
		    (peer.resyncDeadline && now >= *peer.resyncDeadline))
			return close(slot);

		std::optional<SessionAdmission> admission;
		bool spawnFailed, moderated;
		{
			std::lock_guard lock(mutex);
			admission = mailboxes[slot].admission;
			spawnFailed = mailboxes[slot].spawnFailed;
			moderated = mailboxes[slot].moderated;
		}
		if (moderated)
		{
			close(slot);
			if (peer.welcome)
			{
				peer.moderationDeadline = now + 250ms;
				notifyModeration(peer, now);
			}
			return;
		}
		if (spawnFailed)
		{
			sendClosing(peer, now, wire::DisconnectReason::Resync);
			return close(slot);
		}
		if (!peer.welcome && admission)
		{
			if (!admission->player.valid())
			{
				sender(peer).send(now, {{}, 0, wire::Reject{
					peer.nonce, admission->refusal, wire::kVersion, wire::kVersion}});
				return close(slot);
			}
			peer.welcome = wire::Welcome{peer.nonce, worldId, admission->player, world.seed,
				world.generatorVersion, compatibility, admission->tick, admission->nextEditId};
			sendWelcome(peer, now);
		}
	}

	// Encode the next payload only once it can be sent, so that a result or an
	// inventory overtakes chunk fragments that are still waiting.
	void queueReliable(size_t slot, Time now)
	{
		auto &peer = peers[slot];
		auto &link = *peer.link;
		if (!link.canQueue() || peer.resyncDeadline)
			return;
		const bool bulk = link.canQueue(true);
		std::optional<wire::ActionResult> result;
		std::optional<wire::Inventory> inventory;
		std::optional<WorldUpdate> update;
		{
			std::lock_guard lock(mutex);
			auto &box = mailboxes[slot];
			// The reliable order puts the required inventory ahead of the
			// action result. Unrelated inventory changes cannot starve it.
			if (box.result && box.resultInventoryRevision <= box.queuedInventoryRevision)
				result = std::exchange(box.result, std::nullopt);
			else if (box.inventory && now >= peer.nextInventory)
			{
				inventory = std::exchange(box.inventory, std::nullopt);
				box.queuedInventoryRevision = inventory->revision;
			}
			else if (bulk && !peer.transfer && !box.worldUpdates.empty())
			{
				update = std::move(box.worldUpdates.front());
				box.worldUpdates.pop_front();
				box.worldInFlight = true;
			}
		}
		if (result)
		{
			link.queue(wire::Endpoint::Server, *result, now);
			peer.waitingForResult = false;
			return;
		}
		if (inventory)
		{
			link.queue(wire::Endpoint::Server, *inventory, now);
			peer.nextInventory = now + 100ms;
			return;
		}
		if (update)
		{
			std::visit([&](auto &value) {
				if constexpr (std::is_same_v<std::decay_t<decltype(value)>, std::unique_ptr<ChunkTransfer>>)
				{
					peer.transfer = std::move(value);
					peer.nextFragment = 0;
				}
				else
				{
					if constexpr (std::is_same_v<std::decay_t<decltype(value)>, wire::Resync>)
					{
						std::lock_guard lock(mutex);
						++worldTraffic.resyncs;
						++mailboxes[slot].worldTraffic.resyncs;
						peer.resyncDeadline = now + kReliableTimeout;
					}
					link.queue(wire::Endpoint::Server, value, now);
				}
			}, *update);
		}
		if (peer.transfer && bulk)
		{
			wire::ChunkFragment fragment;
			fragment.baseline = peer.transfer->baseline;
			fragment.index = peer.nextFragment++;
			std::copy_n(peer.transfer->payload.begin() + fragment.index * wire::kFragmentBytes,
				wire::fragmentSize(fragment.index, fragment.baseline.encodedSize), fragment.data.begin());
			link.queue(wire::Endpoint::Server, fragment, now);
			if (peer.nextFragment == wire::fragmentCount(fragment.baseline.encodedSize))
			{
				// The window holds its own copies, so the payload buffer
				// can serve another transfer before the last ACK.
				peer.transfer.reset();
				std::lock_guard lock(mutex);
				--mailboxes[slot].baselines;
				--activeBaselines;
			}
		}
	}

	Link::Send sendReliable(size_t slot, Time now)
	{
		queueReliable(slot, now);
		auto &peer = peers[slot];
		auto &link = *peer.link;
		const bool retransmit = link.inFlight < link.sent;
		const auto status = link.sendNext(sender(peer), now);
		if (status != Link::Send::Sent)
			return status;
		const auto &frame = link.window[link.inFlight - 1];
		if (worldKind(frame.kind))
		{
			std::lock_guard lock(mutex);
			for (auto *traffic : {&worldTraffic, &mailboxes[slot].worldTraffic})
			{
				++traffic->frames;
				traffic->bytes += frame.datagram.view().size();
				traffic->retransmits += retransmit;
			}
		}
		return status;
	}

	// One frame per peer and round. The next pump resumes behind the last
	// peer served, so an exhausted process budget is shared evenly.
	void flushReliable(Time now)
	{
		ready.clear();
		for (size_t i = 0; i < peers.size(); ++i)
		{
			const auto slot = (nextReliable + i) % peers.size();
			if (peers[slot].confirmed && !peers[slot].closing)
				ready.push_back(slot);
		}
		while (!ready.empty())
		{
			size_t kept = 0;
			for (const auto slot : ready)
			{
				const auto status = sendReliable(slot, now);
				paced |= status == Link::Send::Blocked;
				if (status != Link::Send::Sent)
					continue;
				ready[kept++] = slot;
				nextReliable = (slot + 1) % peers.size();
			}
			ready.resize(kept);
		}
	}

	void flushEntities(size_t slot, Time now)
	{
		auto &peer = peers[slot];
		if (now < peer.nextEntitySnapshot)
		{
			paced = true;
			return;
		}
		std::optional<EntitySnapshots> entities;
		{
			std::lock_guard lock(mutex);
			entities = std::exchange(mailboxes[slot].entities, std::nullopt);
		}
		if (!entities)
			return;
		// Each family has its own budget, leaving global headroom for
		// player snapshots, terrain and reliable controls under load.
		if (itemCapacity.take(now, 1, {256, 24}))
			peer.link->sendFresh(sender(peer), now, entities->items);
		if (mobCapacity.take(now, 1, {256, 24}))
			peer.link->sendFresh(sender(peer), now, entities->mobs);
		peer.nextEntitySnapshot = now + 100ms;
	}

	void flushSnapshot(size_t slot, Time now)
	{
		auto &peer = peers[slot];
		if (now < peer.nextSnapshot)
		{
			paced = true;
			return;
		}
		std::optional<wire::PlayerSnapshot> snapshot;
		{
			std::lock_guard lock(mutex);
			snapshot = std::exchange(mailboxes[slot].snapshot, std::nullopt);
		}
		if (snapshot)
		{
			// Preserve aggregate headroom for ordered world data and controls
			// when more peers are active than can sustain 20 snapshots/s.
			if (snapshotCapacity.take(now, 1, {768, 64}))
				peer.link->sendFresh(sender(peer), now, *snapshot);
			peer.nextSnapshot = now + 50ms;
		}
	}

	template<class Action>
	void forActivePeers(Action action)
	{
		for (size_t i = 0; i < peers.size(); ++i)
		{
			const auto slot = (firstPeer + i) % peers.size();
			if (peers[slot].confirmed && !peers[slot].closing)
				action(slot);
		}
	}

	void poll(Time now)
	{
		paced = flooded = false;
		for (size_t i = 0; i < peers.size(); ++i)
			refresh((firstPeer + i) % peers.size(), now);
		Received frame;
		for (unsigned i = 0; i < kReadBatch && socket.receive(frame); ++i)
		{
			if (frame.size <= wire::kDatagramBytes)
				receivedBytes += frame.size;
			receive(frame, now);
		}
		// ACKs and fresh snapshots go ahead of the reliable stream, whose
		// chunk fragments take whatever budget is left.
		forActivePeers([&](size_t slot) {
			peers[slot].link->flushAck(sender(peers[slot]), now);
			peers[slot].link->checkTimeout(now);
		});
		forActivePeers([&](size_t slot) { flushSnapshot(slot, now); });
		forActivePeers([&](size_t slot) { flushEntities(slot, now); });
		flushReliable(now);
		forActivePeers([&](size_t slot) {
			auto &peer = peers[slot];
			peer.link->flushHeartbeat(sender(peer), now);
			const bool worldInFlight = peer.transfer || peer.link->holds(worldKind);
			std::lock_guard lock(mutex);
			mailboxes[slot].worldInFlight = worldInFlight;
		});
		if (!peers.empty())
			firstPeer = (firstPeer + 1) % peers.size();
		publishedReceived.store(receivedBytes, std::memory_order_relaxed);
		publishedSent.store(sentBytes, std::memory_order_relaxed);
	}

	void run(std::stop_token token)
	{
		const std::stop_callback wake(token, [this] { waker.notify(); });
		while (!token.stop_requested())
		{
			poll(Clock::now());
			const bool idle = std::ranges::none_of(peers, [](const Peer &peer) { return peer.link.has_value(); });
			// Once the process ingress budget drops traffic, stop reacting to
			// every datagram and let the kernel queue absorb the excess.
			waker.wait(flooded ? nullptr : &socket,
				paced || flooded ? kPacedWait : idle ? kIdleWait : kSessionWait);
		}
		shutdownIo();
	}

	void shutdownIo()
	{
		const auto now = Clock::now();
		for (auto &peer : peers)
			if (peer.confirmed && !peer.closing)
				sendClosing(peer, now, wire::DisconnectReason::Shutdown);
	}

	void serviceOwner(SessionOwner &owner, uint64_t completedTick, bool discardInputs)
	{
		ownerInbox.clear();
		bool sessions = false;
		{
			std::lock_guard lock(mutex);
			ownerTick = completedTick;
			for (size_t slot = 0; slot < mailboxes.size(); ++slot)
			{
				auto &box = mailboxes[slot];
				sessions |= box.generation != 0;
				if (!box.generation || (box.moderated && !box.closing))
					continue;
				if (discardInputs)
					box.intents.inputs = {};
				ownerInbox.push_back({slot, box.admission, std::exchange(box.playerKey, {}),
					std::exchange(box.intents, {}),
					box.closing, box.confirmed, box.active, box.spawnFailed});
				box.inputClosedThrough = completedTick + 1;
			}
		}
		// Freeze one tick's inbox before resolving joins, departures and
		// actions. Slot reuse must not decide which actor wins a conflict.
		for (const auto &work : ownerInbox)
		{
			if (!work.closing)
				continue;
			if (work.admission && work.admission->player.valid())
				owner.leaveRemote(work.admission->player);
			std::lock_guard lock(mutex);
			mailboxes[work.slot] = {};
		}
		for (auto &[slot, admission, playerKey, intents, closing, confirmed, active, spawnFailed] : ownerInbox)
		{
			if (closing)
				continue;
			auto &box = mailboxes[slot];
			if (!admission)
			{
				const auto joined = owner.joinRemote(playerKey);
				{
					std::lock_guard lock(mutex);
					if (!box.closing)
					{
						box.admission = joined;
						continue;
					}
				}
				if (joined.player.valid())
					owner.leaveRemote(joined.player);
				continue;
			}
			if (!confirmed || spawnFailed)
				continue;
			const auto player = admission->player;
			if (!active)
			{
				active = owner.activateRemote(player);
				std::lock_guard lock(mutex);
				box.active = active;
				box.spawnFailed = !active;
			}
		}
		std::erase_if(ownerInbox, [](const auto &work) {
			return work.closing || !work.active ||
				(!work.intents.action && std::ranges::none_of(work.intents.inputs, &InputSample::sequence));
		});
		std::ranges::sort(ownerInbox, {}, [](const auto &work) { return work.admission->player.value; });
		for (const auto &work : ownerInbox)
		{
			auto result = owner.receiveRemote(work.admission->player, work.intents);
			const bool hasAction = work.intents.action.has_value();
			if (!result && hasAction)
			{
				result = wire::ActionResult{work.intents.action->actionId, completedTick,
					std::max<uint64_t>(work.admission->nextEditId, 1), 0,
					work.intents.action->operation, wire::ActionCode::Unavailable};
			}
			if (result)
			{
				const auto inventory = owner.inventoryRemote(work.admission->player);
				std::lock_guard lock(mutex);
				auto &box = mailboxes[work.slot];
				if (!box.closing)
				{
					box.result = result;
					box.stageInventory(inventory);
					box.resultInventoryRevision = inventory ? inventory->revision : 0;
				}
			}
		}
		// Capture after all activations and retirements at this boundary.
		// The IO worker cannot reuse a slot before the owner retires it.
		worldReady.clear();
		for (size_t i = 0; i < mailboxes.size(); ++i)
		{
			const auto slot = (firstWorldPeer + i) % mailboxes.size();
			auto &box = mailboxes[slot];
			sim::PlayerId player;
			bool snapshotDue, entitiesDue;
			{
				std::lock_guard lock(mutex);
				if (!box.active || box.closing || box.moderated)
					continue;
				player = box.admission->player;
				snapshotDue = completedTick % kSnapshotIntervalTicks == 0 && box.lastSnapshotTick != completedTick;
				entitiesDue = completedTick % kEntitySnapshotIntervalTicks == 0 && box.lastEntityTick != completedTick;
			}
			worldReady.push_back(slot);
			std::optional<wire::PlayerSnapshot> snapshot;
			if (snapshotDue)
				snapshot = owner.snapshotRemote(player);
			const auto inventory = owner.inventoryRemote(player);
			auto entities = entitiesDue ? owner.entitySnapshotsRemote(player) : std::nullopt;
			if (!snapshot && !inventory && !entities)
				continue;
			std::lock_guard lock(mutex);
			if (box.closing)
				continue;
			box.stageInventory(inventory);
			if (entities)
			{
				box.entities = std::move(entities);
				box.lastEntityTick = completedTick;
			}
			if (snapshot)
			{
				box.snapshot = std::move(snapshot);
				box.lastSnapshotTick = completedTick;
			}
		}
		// One world update per peer and round until the queues are full or the
		// owner has nothing left for this tick.
		while (!worldReady.empty())
		{
			size_t kept = 0;
			for (const auto slot : worldReady)
				if (stageWorldUpdate(owner, slot))
					worldReady[kept++] = slot;
			worldReady.resize(kept);
		}
		if (sessions)
			waker.notify();
	}

	bool stageWorldUpdate(SessionOwner &owner, size_t slot)
	{
		auto &box = mailboxes[slot];
		sim::PlayerId player;
		bool allowBaseline;
		{
			std::lock_guard lock(mutex);
			if (box.closing || box.moderated || box.worldClosed || box.worldUpdates.size() >= kMaxStagedWorldUpdates)
				return false;
			player = box.admission->player;
			// A peer that already holds a buffer gets another only while fewer
			// than half are in use server-wide. The rest stay available to
			// peers that hold none.
			allowBaseline = activeBaselines <
				(box.baselines == 0 ? kMaxConcurrentChunkTransfers : kMaxConcurrentChunkTransfers / 2);
		}
		auto update = owner.nextWorldUpdate(player, allowBaseline);
		if (!update)
			return false;
		std::lock_guard lock(mutex);
		if (box.closing)
			return false;
		if (std::holds_alternative<std::unique_ptr<ChunkTransfer>>(*update))
		{
			if (!allowBaseline)
				throw std::logic_error("chunk baseline produced without a transfer slot");
			++box.baselines;
			++activeBaselines;
			++baselinesQueued;
			firstWorldPeer = (slot + 1) % mailboxes.size();
		}
		box.worldClosed = std::holds_alternative<wire::Resync>(*update);
		box.worldUpdates.push_back(std::move(*update));
		return true;
	}

	Socket socket;
	Waker waker;
	SessionWorld world;
	const uint64_t worldId, epoch{randomId()};
	const wire::Compatibility compatibility{wire::localCompatibility()};
	std::vector<Peer> peers;
	std::vector<Mailbox> mailboxes;
	std::vector<OwnerInbox> ownerInbox;
	std::array<Discovery, 256> discoveryRates;
	Traffic globalIn, globalOut;
	Bucket snapshotCapacity, itemCapacity, mobCapacity;
	uint64_t generation{};
	uint64_t ownerTick{}; // published and read under mutex
	size_t firstPeer{}, nextReliable{}; // IO thread only
	std::vector<size_t> ready;          // IO thread only
	bool paced{}, flooded{};            // outcome of the last pump
	size_t firstWorldPeer{};            // owner only, with worldReady
	std::vector<size_t> worldReady;
	size_t activeBaselines{}; // shared under mutex
	uint64_t baselinesQueued{}; // shared under mutex
	std::mutex mutex;
	WorldTraffic worldTraffic; // lifetime totals, shared under mutex
	uint64_t receivedBytes{}, sentBytes{}; // IO thread only
	std::atomic<uint64_t> publishedReceived{}, publishedSent{};
	std::exception_ptr error;
	std::jthread worker; // joins before releasing any socket/IO state
};

ServerTransport::ServerTransport(Address bind, size_t remoteCap, SessionWorld world)
	: m_impl(std::make_unique<Impl>(bind, remoteCap, world)) {}

ServerTransport::~ServerTransport() = default;

void ServerTransport::disconnectPlayer(sim::PlayerId player)
{
	std::lock_guard lock(m_impl->mutex);
	for (auto &box : m_impl->mailboxes)
		if (box.admission && box.admission->player == player)
			box.moderated = true;
	m_impl->waker.notify();
}

Address ServerTransport::address() const { return m_impl->socket.address(); }

WorldTraffic ServerTransport::worldTraffic() const
{
	std::lock_guard lock(m_impl->mutex);
	return m_impl->worldTraffic;
}

std::optional<WorldTraffic> ServerTransport::worldTraffic(sim::PlayerId player) const
{
	std::lock_guard lock(m_impl->mutex);
	const auto found = std::ranges::find_if(m_impl->mailboxes, [player](const Mailbox &box) {
		return box.active && !box.closing && box.admission->player == player;
	});
	return found == m_impl->mailboxes.end() ? std::nullopt : std::optional{found->worldTraffic};
}

WorldSendQueue ServerTransport::worldSendQueue() const
{
	std::lock_guard lock(m_impl->mutex);
	const auto pending = std::ranges::count_if(m_impl->mailboxes, [](const Mailbox &box) {
		return !box.closing && box.worldBusy();
	});
	return {static_cast<size_t>(pending), m_impl->activeBaselines, m_impl->baselinesQueued};
}

std::optional<monitoring::TransportSample> ServerTransport::tryMonitor() const
{
	monitoring::TransportSample sample;
	{
		std::unique_lock lock(m_impl->mutex, std::try_to_lock);
		if (!lock)
			return std::nullopt;
		sample.capacity = static_cast<uint16_t>(m_impl->mailboxes.size());
		for (const auto &box : m_impl->mailboxes)
		{
			if (!box.admission || !box.admission->player.valid())
				continue;
			const auto phase = box.closing ? monitoring::SessionState::Disconnecting :
				box.active ? monitoring::SessionState::Connected : monitoring::SessionState::Syncing;
			sample.players[sample.count++] = {box.admission->player, phase};
			if (!box.closing && box.worldBusy())
				++sample.worldSends;
		}
		sample.baselines = static_cast<uint16_t>(m_impl->activeBaselines);
		sample.worldBytes = m_impl->worldTraffic.bytes;
		sample.retransmits = m_impl->worldTraffic.retransmits;
		sample.resyncs = m_impl->worldTraffic.resyncs;
	}
	sample.receivedBytes = m_impl->publishedReceived.load(std::memory_order_relaxed);
	sample.sentBytes = m_impl->publishedSent.load(std::memory_order_relaxed);
	std::ranges::sort(std::span{sample.players}.first(sample.count), {}, [](const auto &player) {
		return player.id.value;
	});
	return sample;
}

void ServerTransport::start()
{
	if (m_impl->worker.joinable())
		throw std::logic_error("UDP worker already started");
	m_impl->worker = std::jthread([impl = m_impl.get()](std::stop_token token) {
		try
		{
			impl->run(token);
		}
		catch (...)
		{
			std::lock_guard lock(impl->mutex);
			impl->error = std::current_exception();
		}
	});
}

void ServerTransport::poll(Clock::time_point now)
{
	if (m_impl->worker.joinable())
		throw std::logic_error("cannot pump UDP while its worker is running");
	m_impl->poll(now);
}

void ServerTransport::rethrowIoError()
{
	std::exception_ptr error;
	{
		std::lock_guard lock(m_impl->mutex);
		error = m_impl->error;
	}
	if (error)
		std::rethrow_exception(error);
}

void ServerTransport::serviceOwner(SessionOwner &owner, uint64_t completedTick, bool discardInputs)
{
	m_impl->serviceOwner(owner, completedTick, discardInputs);
}

void ServerTransport::stop(SessionOwner &owner)
{
	if (m_impl->worker.joinable())
	{
		m_impl->worker.request_stop();
		m_impl->worker.join();
	}
	for (size_t slot = 0; slot < m_impl->peers.size(); ++slot)
	{
		if (m_impl->peers[slot].link && !m_impl->peers[slot].closing)
			m_impl->close(slot);
	}
	serviceOwner(owner, m_impl->ownerTick);
}

} // namespace net::udp
