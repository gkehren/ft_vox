#include <Network/ClientTransport.hpp>
#include <Network/ServerTransport.hpp>
#include <Network/UdpLink.hpp>

#include <Chunk/TerrainGenerator.hpp>

#include <iostream>
#include <map>
#include <stdexcept>
#include <thread>
#include <vector>

namespace
{
using namespace net;
using namespace std::chrono_literals;
using Clock = udp::ServerTransport::Clock;
const auto loopback = udp::parseAddress("127.0.0.1", 0);
constexpr udp::SessionWorld world{42, TerrainGenerator::kGeneratorVersion};

void require(bool condition, const char *message)
{
	if (!condition)
		throw std::runtime_error(message);
}

struct Owner : udp::SessionOwner
{
	udp::SessionAdmission joinRemote(const wire::PlayerKey &) override
	{
		const sim::PlayerId player{nextPlayer++};
		players.emplace(player, 0);
		return {player, ticks, 1};
	}

	void leaveRemote(sim::PlayerId player) override
	{
		require(players.erase(player) == 1, "removed wrong player");
	}

	bool activateRemote(sim::PlayerId player) override { return players.contains(player); }

	wire::PlayerSnapshot snapshotRemote(sim::PlayerId player) const override
	{
		wire::PlayerSnapshot snapshot{.tick = ticks, .count = 1};
		snapshot.players[0].player = player;
		return snapshot;
	}

	std::optional<wire::ActionResult> receiveRemote(sim::PlayerId player, const udp::SessionIntents &work) override
	{
		auto &count = players.at(player);
		lastInputs = work.inputs;
		for (const auto &sample : work.inputs)
			inputSequence = std::max(inputSequence, sample.sequence);
		if (!work.action)
			return std::nullopt;
		++count;
		return wire::ActionResult{work.action->actionId, ticks, 1, 0,
			work.action->operation, wire::ActionCode::Unavailable};
	}

	std::map<sim::PlayerId, unsigned> players;
	udp::InputQueue lastInputs{};
	uint32_t nextPlayer{2};
	uint64_t inputSequence{}, ticks{};
};

struct Loop
{
	explicit Loop(size_t cap) : server(loopback, cap, world) {}

	void step(Clock::duration elapsed = 0ms)
	{
		now += elapsed;
		server.poll(now);
		owner.ticks++;
		server.serviceOwner(owner, owner.ticks);
		server.poll(now);
	}

	Owner owner;
	udp::ServerTransport server;
	Clock::time_point now{};
};

void send(udp::Socket &client, udp::Address address, const wire::Packet &packet)
{
	wire::Datagram bytes;
	require(wire::encode(wire::Endpoint::Client, packet, bytes) == wire::CodecStatus::Ok,
		"could not encode test packet");
	require(client.send(address, bytes.view()), "could not send test packet");
}

std::optional<wire::Packet> receive(udp::Socket &client, wire::Kind kind)
{
	udp::Received frame;
	while (client.receive(frame))
	{
		wire::Packet packet;
		require(wire::decode(wire::Endpoint::Server, {frame.bytes.data(), frame.size}, packet) ==
			wire::CodecStatus::Ok, "malformed server response");
		if (std::visit([](const auto &msg) { return msg.kind; }, packet.payload) == kind)
			return packet;
	}
	return std::nullopt;
}

void testLifecycle()
{
	Loop loop(2);
	const auto address = loop.server.address();
	require(address.port != 0, "port zero did not produce a bound port");
	udp::ClientTransport first(address), second(address), excess(address);
	first.connect(loop.now);
	second.connect(loop.now);
	first.poll(loop.now);
	second.poll(loop.now);
	loop.step();
	first.poll(loop.now);
	second.poll(loop.now);
	require(first.status() == udp::ClientStatus::Connected && second.status() == udp::ClientStatus::Connected,
		"two-client join failed");
	const auto welcome = *first.welcome();
	const auto firstScope = *first.scope();
	const auto secondPlayer = second.welcome()->player;
	require(welcome.seed == world.seed && welcome.generatorVersion == world.generatorVersion &&
		welcome.content == wire::localCompatibility() && welcome.nextEditId == 1 && welcome.worldId != 0,
		"incomplete welcome");
	require(welcome.player != secondPlayer && firstScope.sessionId != second.scope()->sessionId &&
		firstScope.epoch == second.scope()->epoch && welcome.worldId == second.welcome()->worldId,
		"session and world identities have incorrect scopes");
	loop.step(1s);
	first.poll(loop.now);
	second.poll(loop.now);
	require(first.heartbeatsReceived() && second.heartbeatsReceived(), "heartbeat exchange failed");

	excess.connect(loop.now);
	excess.poll(loop.now);
	loop.step();
	excess.poll(loop.now);
	require(excess.status() == udp::ClientStatus::Rejected && excess.rejection() == wire::RejectReason::Full &&
		loop.owner.players.size() == 2, "cap exceeded");

	first.disconnect(loop.now);
	first.poll(loop.now);
	loop.step();
	first.poll(loop.now);
	require(first.status() == udp::ClientStatus::Disconnected && !first.scope() &&
		loop.owner.players.size() == 1 && !loop.owner.players.contains(welcome.player), "explicit leave leaked a player");

	// Skip polls for the second client. Advance both ends using injected
	// time so expiry and rejoin need no real-time sleep.
	loop.step(11s);
	loop.step();
	for (unsigned i = 0; i < 8; ++i)
		second.poll(loop.now);
	require(second.status() == udp::ClientStatus::TimedOut && loop.owner.players.empty(),
		"idle timeout leaked a player");

	first.connect(loop.now);
	second.connect(loop.now);
	first.poll(loop.now);
	second.poll(loop.now);
	loop.step();
	first.poll(loop.now);
	second.poll(loop.now);
	require(first.status() == udp::ClientStatus::Connected && second.status() == udp::ClientStatus::Connected &&
		welcome.player < first.welcome()->player && secondPlayer < second.welcome()->player &&
		first.scope()->sessionId != firstScope.sessionId && first.scope()->epoch == firstScope.epoch,
		"rejoin must establish fresh sessions in the same world");
	loop.server.stop(loop.owner);
	require(loop.owner.players.empty(), "shutdown leaked players");
}

void testMonitorRoster()
{
	Loop loop(12);
	std::vector<std::unique_ptr<udp::Socket>> clients;
	std::vector<wire::SessionScope> scopes;
	const auto address = loop.server.address();
	for (uint8_t i = 1; i <= 12; ++i)
	{
		auto client = std::make_unique<udp::Socket>(loopback);
		send(*client, address, {{}, 0, wire::Hello{i, wire::kVersion, wire::kVersion, wire::localCompatibility(), {i}}});
		loop.step(500ms);
		const auto welcome = receive(*client, wire::Kind::Welcome);
		require(welcome.has_value(), "monitor fixture did not admit a player");
		const auto syncing = *loop.server.tryMonitor();
		require(syncing.count == i && syncing.capacity == 12 &&
			syncing.roster().back().state == monitoring::SessionState::Syncing, "unconfirmed admission was not syncing");
		send(*client, address, {welcome->scope, 1, wire::Heartbeat{}});
		loop.step();
		require(loop.server.tryMonitor()->roster().back().state == monitoring::SessionState::Connected,
			"confirmed active player was not connected");
		scopes.push_back(welcome->scope);
		clients.push_back(std::move(client));
	}
	const auto full = *loop.server.tryMonitor();
	require(full.count == 12 && full.receivedBytes && full.sentBytes &&
		std::ranges::is_sorted(full.roster(), {}, [](const auto &player) { return player.id.value; }),
		"monitor has no bounded, sorted full roster or transport counters");
	const auto personal = receive(*clients.front(), wire::Kind::PlayerSnapshot);
	require(personal && std::get<wire::PlayerSnapshot>(personal->payload).count == 1 &&
		std::get<wire::PlayerSnapshot>(personal->payload).players[0].player == full.roster().front().id,
		"host monitoring changed the interest-scoped guest snapshot");

	send(*clients.front(), address, {{}, 0, wire::Hello{1, wire::kVersion, wire::kVersion, wire::localCompatibility(), {1}}});
	loop.server.poll(loop.now);
	require(loop.server.tryMonitor()->count == 12, "duplicate Hello added a roster row");
	send(*clients.front(), address, {scopes.front(), 1, wire::Disconnect{wire::DisconnectReason::Leaving}});
	loop.server.poll(loop.now);
	require(loop.server.tryMonitor()->roster().front().state == monitoring::SessionState::Disconnecting,
		"closing session was not distinguishable before retirement");
	loop.step();
	require(loop.server.tryMonitor()->count == 11, "explicit departure remained in the roster");
	loop.step(11s);
	require(loop.server.tryMonitor()->count == 0 && loop.owner.players.empty(), "timed-out players remained online");
	loop.server.stop(loop.owner);
}

void testProfileSwitchOnFullEndpoint()
{
	Loop loop(1);
	const auto address = loop.server.address();
	udp::ClientTransport first(address), replacement(address);
	first.connect(loop.now);
	first.poll(loop.now);
	loop.step();
	first.poll(loop.now);
	require(first.scope() && first.welcome(), "initial profile did not join");
	const auto oldScope = first.scope();
	const auto oldPlayer = first.welcome()->player;

	first.disconnect(loop.now);
	first.poll(loop.now);
	loop.server.poll(loop.now); // Acknowledge leaving before the tick owner can release the slot.
	first.poll(loop.now);
	require(first.status() == udp::ClientStatus::Disconnected && loop.owner.players.size() == 1,
		"fixture did not hold the closing slot");
	replacement.reuseDepartedSocket(first);
	replacement.connect(loop.now);
	replacement.poll(loop.now);
	loop.server.poll(loop.now);
	replacement.poll(loop.now);
	require(replacement.status() == udp::ClientStatus::Connecting && !replacement.scope(),
		"switch was refused while the old transport slot was closing");

	loop.step();
	loop.step(500ms);
	replacement.poll(loop.now);
	loop.step();
	replacement.poll(loop.now);
	require(replacement.status() == udp::ClientStatus::Connected && replacement.scope() != oldScope &&
		replacement.welcome()->player != oldPlayer && loop.owner.players.size() == 1,
		"replacement did not establish a fresh scope after the old owner left");
	loop.server.stop(loop.owner);
}

void testAdmission()
{
	Loop loop(2);
	const auto address = loop.server.address();
	udp::Socket client(loopback), foreign(loopback);
	const wire::Packet hello{{}, 0, wire::Hello{1, wire::kVersion, wire::kVersion, wire::localCompatibility(), {1}}};
	send(client, address, hello);
	loop.step();
	const auto joined = receive(client, wire::Kind::Welcome);
	require(joined.has_value(), "raw welcome missing");
	const auto scope = joined->scope;
	const auto player = std::get<wire::Welcome>(joined->payload).player;
	send(client, address, hello); // Model a lost Welcome.
	loop.step();
	require(receive(client, wire::Kind::Welcome) == joined && loop.owner.players.size() == 1,
		"duplicate Hello allocated a new player");

	const auto action = wire::Action{.actionId = 1, .operation = wire::ActionKind::Select};
	send(foreign, address, {scope, 1, action});
	send(client, address, {{scope.sessionId == 1 ? 2u : 1u, scope.epoch}, 1, action});
	send(client, address, {{scope.sessionId, scope.epoch == 1 ? 2u : 1u}, 1, action});
	send(client, address, {scope, 2, action}); // reliable gap
	const wire::Input input{1, 0, 0, 0};
	wire::Datagram valid;
	require(wire::encode(wire::Endpoint::Client, {scope, 1, action}, valid) == wire::CodecStatus::Ok,
		"encode forged action prefix");
	std::array<uint8_t, 84> forged{};
	std::ranges::copy(valid.view(), forged.begin());
	forged[9] += 4; // Widen the advertised payload and append a claimed player ID.
	forged.back() = static_cast<uint8_t>(player.value);
	require(client.send(address, forged), "send action with forged identity");
	require(wire::encode(wire::Endpoint::Client, {scope, 900, input}, valid) == wire::CodecStatus::Ok,
		"encode oversize prefix");
	std::array<uint8_t, 4000> oversized{};
	std::ranges::copy(valid.view(), oversized.begin());
	require(client.send(address, oversized), "send oversized frame");
	require(client.send(address, valid.view().first(valid.view().size() - 1)), "send truncated frame");
	loop.step();
	require(loop.owner.players.at(player) == 0 && loop.owner.inputSequence == 0,
		"invalid frame reached simulation owner");

	send(client, address, {scope, 1, wire::Heartbeat{}});
	for (uint64_t sequence = 2; sequence < 102; ++sequence)
		send(client, address, {scope, sequence, wire::Input{loop.owner.ticks + 2, 0, 0, 0}});
	loop.step();
	require(loop.owner.inputSequence == 9, "input burst exceeded per-family budget or failed to coalesce");
	loop.step(1s);
	send(client, address, {scope, 4, wire::Input{loop.owner.ticks + 2, 0, 0, 0}});
	send(client, address, {scope, 1, action});
	send(client, address, {scope, 1, action});
	auto secondAction = action;
	secondAction.actionId = 2;
	send(client, address, {scope, 2, secondAction}); // one pending action/result per peer
	loop.step();
	const auto result = receive(client, wire::Kind::ActionResult);
	require(result && result->sequence == 1 && result->scope == scope &&
		std::get<wire::ActionResult>(result->payload).code == wire::ActionCode::Unavailable &&
		loop.owner.players.at(player) == 1 && loop.owner.inputSequence == 9, "replay, gap or backpressure failure");
	loop.step(udp::kInitialRetry); // The repeated Welcome gave no RTT sample.
	require(receive(client, wire::Kind::ActionResult) == result, "unacknowledged result must retry unchanged");
	send(client, address, {scope, 0, wire::Ack{2}}); // acknowledges unsent data
	send(client, address, {scope, 2, secondAction});
	loop.step();
	require(loop.owner.players.at(player) == 1, "unsent ACK released backpressure");
	send(client, address, {scope, 0, wire::Ack{1}});
	send(client, address, {scope, 2, action}); // reused action ID with a fresh sequence
	send(client, address, {scope, 2, secondAction});
	loop.step();
	require(loop.owner.players.at(player) == 2, "valid retry failed after ACK freed the only result slot");

	// Leave the second action result unacknowledged. A different client
	// continues to join and exchange heartbeats while the slow peer expires.
	udp::ClientTransport other(address);
	other.connect(loop.now);
	other.poll(loop.now);
	loop.step();
	other.poll(loop.now);
	require(other.status() == udp::ClientStatus::Connected, "slow peer blocked another join");
	const auto before = loop.owner.ticks;
	for (int i = 0; i < 6; ++i)
	{
		loop.step(1s);
		other.poll(loop.now);
	}
	require(loop.owner.ticks == before + 6 && other.heartbeatsReceived() >= 3 &&
		loop.owner.players.size() == 1 && !loop.owner.players.contains(player),
		"stalled reliable send blocked ticks or another client");

	// Reuse the same UDP endpoint, then try an authenticated message from
	// the former generation. It must leave the new player untouched.
	send(client, address, {{}, 0, wire::Hello{2, wire::kVersion, wire::kVersion, wire::localCompatibility(), {2}}});
	loop.step();
	const auto rejoined = receive(client, wire::Kind::Welcome);
	require(rejoined && rejoined->scope.sessionId != scope.sessionId, "same-endpoint rejoin failed");
	send(client, address, hello); // delayed Hello from the former generation
	send(client, address, {scope, 3, wire::Disconnect{wire::DisconnectReason::Leaving}});
	loop.step();
	require(loop.owner.players.size() == 2 && !receive(client, wire::Kind::Welcome),
		"stale generation replaced or closed the new session");
	loop.step(5s); // no scoped packet ever confirmed the replacement
	require(loop.owner.players.size() == 1, "unconfirmed join survived its deadline");
	loop.server.stop(loop.owner);
}

void testThreadedShutdown()
{
	Owner owner;
	udp::ServerTransport server(loopback, 1, world);
	udp::ClientTransport client(server.address());
	server.start();
	auto now = Clock::now();
	client.connect(now);
	const auto deadline = now + 3s;
	bool sentInput = false;
	while ((!client.latestPlayerSnapshot() || !owner.inputSequence) && now < deadline)
	{
		server.rethrowIoError();
		server.serviceOwner(owner, owner.ticks);
		client.poll(now);
		if (!sentInput && client.status() == udp::ClientStatus::Connected)
			sentInput = client.sendInput({owner.ticks + 3, 1, 0, 0}, now);
		std::this_thread::sleep_for(1ms);
		now = Clock::now();
	}
	require(client.latestPlayerSnapshot() && owner.inputSequence != 0 && owner.players.size() == 1,
		"threaded input/snapshot handoff timed out");
	server.stop(owner);
	server.rethrowIoError();
	client.poll(Clock::now());
	require(owner.players.empty() && client.status() == udp::ClientStatus::Disconnected && client.serverShutDown(),
		"threaded shutdown failed to send final control or retire players");
	client.connect(Clock::now());
	require(!client.serverShutDown(), "shutdown reason survived the next join");
}

void testMovementAdmission()
{
	Loop loop(1);
	const auto address = loop.server.address();
	udp::Socket client(loopback);
	const auto hello = [](uint64_t nonce) {
		return wire::Packet{{}, 0, wire::Hello{nonce, wire::kVersion, wire::kVersion, wire::localCompatibility(), {1}}};
	};
	send(client, address, hello(11));
	loop.step();
	const auto joined = receive(client, wire::Kind::Welcome);
	require(joined.has_value(), "movement test welcome missing");
	const auto scope = joined->scope;
	const uint64_t tick = loop.owner.ticks + 2;

	wire::Datagram valid;
	require(wire::encode(wire::Endpoint::Client, {scope, 900, wire::Input{tick, 0, 0, 0}}, valid) ==
		wire::CodecStatus::Ok, "could not encode malformed-input fixture");
	std::array<uint8_t, 53> invalid;
	std::ranges::copy(valid.view(), invalid.begin());
	invalid.back() = 0x40; // No flight or admin flag.
	require(client.send(address, invalid), "send invalid flag");
	invalid.back() = 0;
	invalid[wire::kHeaderBytes + 8] = 0x7f;
	invalid[wire::kHeaderBytes + 9] = 0x80; // +Inf
	require(client.send(address, invalid), "send infinity");
	invalid[wire::kHeaderBytes + 9] = 0xc0; // NaN
	require(client.send(address, invalid), "send NaN");
	invalid[wire::kHeaderBytes + 8] = 0x40; // 2.0
	invalid[wire::kHeaderBytes + 9] = 0;
	require(client.send(address, invalid), "send unbounded axis");
	std::array<uint8_t, 65> coordinates{};
	std::ranges::copy(valid.view(), coordinates.begin());
	coordinates[9] += 12; // Extra client-supplied coordinates have no wire field.
	require(client.send(address, coordinates), "send appended position");
	std::ranges::copy(valid.view(), invalid.begin());
	invalid[6] = static_cast<uint8_t>(wire::Kind::PlayerSnapshot);
	require(client.send(address, invalid), "send client-authored snapshot");

	send(client, address, {{scope.sessionId, scope.epoch == 1 ? 2u : 1u}, 900, wire::Input{tick, 1, 0, 0}});
	send(client, address, {scope, 900, wire::Input{loop.owner.ticks, 1, 0, 0}});
	send(client, address, {scope, 900, wire::Input{loop.owner.ticks + 1, 1, 0, 0}}); // inbox closed
	send(client, address, {scope, 900, wire::Input{UINT64_MAX, 1, 0, 0}});
	loop.step();
	require(loop.owner.inputSequence == 0, "invalid motion reached the owner");

	const uint64_t next = loop.owner.ticks + 2;
	loop.now += 200ms; // Refill the input bucket after the timing refusals.
	send(client, address, {scope, 1, wire::Input{next, 1, 0, 0}});
	send(client, address, {scope, 3, wire::Input{next + 1, 0, 1, 0}});
	send(client, address, {scope, 2, wire::Input{next + 1, -1, 0, 0}}); // reordered
	send(client, address, {scope, 999, wire::Input{next, -1, 0, 0}}); // regresses intended tick
	send(client, address, {scope, 3, wire::Input{next + 1, -1, 0, 0}}); // duplicate
	loop.step();
	const auto &early = loop.owner.lastInputs[next % udp::kInputLeadTicks];
	const auto &late = loop.owner.lastInputs[(next + 1) % udp::kInputLeadTicks];
	require(early.sequence == 1 && early.input.moveX == 1 &&
		late.sequence == 3 && late.input.moveZ == 1 && loop.owner.inputSequence == 3,
		"distinct input ticks or replay ordering were lost");

	send(client, address, {scope, 1, wire::Disconnect{wire::DisconnectReason::Leaving}});
	loop.step(600ms);
	send(client, address, hello(12));
	loop.step();
	const auto rejoined = receive(client, wire::Kind::Welcome);
	require(rejoined && rejoined->scope != scope, "movement rejoin missing");
	const uint64_t target = loop.owner.ticks + 2;
	send(client, address, {scope, 999, wire::Input{target, 1, 0, 0}}); // old capability
	send(client, address, {rejoined->scope, 1, wire::Input{target, -1, 0, 0}});
	loop.step();
	const auto &fresh = loop.owner.lastInputs[target % udp::kInputLeadTicks];
	require(fresh.sequence == 1 && fresh.input.moveX == -1 && loop.owner.inputSequence == 3,
		"old generation drove the replacement session");
	loop.server.stop(loop.owner);
}
void testOwnerNulloptSynthesizesActionResult()
{
	struct NulloptOwner : Owner
	{
		unsigned actionCalls{};
		std::optional<wire::ActionResult> receiveRemote(sim::PlayerId /*player*/, const udp::SessionIntents &work) override
		{
			if (!work.action)
				return std::nullopt;
			++actionCalls;
			if (actionCalls == 1)
				return std::nullopt; // must synthesize Unavailable instead of wedging
			return wire::ActionResult{work.action->actionId, ticks, 2, 1,
				work.action->operation, wire::ActionCode::Accepted};
		}
	};

	NulloptOwner owner;
	udp::ServerTransport server(loopback, 1, world);
	Clock::time_point now{};
	auto step = [&](Clock::duration elapsed = 0ms) {
		now += elapsed;
		server.poll(now);
		owner.ticks++;
		server.serviceOwner(owner, owner.ticks);
		server.poll(now);
	};

	udp::ClientTransport client(server.address());
	client.connect(now);
	client.poll(now);
	step();
	client.poll(now);
	require(client.status() == udp::ClientStatus::Connected, "nullopt test client failed to connect");

	const wire::Action action1{.operation = wire::ActionKind::Break, .target = {0, 0, 10}, .expected = {1, 0}};
	const auto id1 = client.sendAction(action1, now);
	require(id1.has_value(), "first action was not sent");
	client.poll(now);
	step();
	client.poll(now);
	const auto res1 = client.takeActionResult();
	require(res1 && res1->actionId == *id1 && res1->code == wire::ActionCode::Unavailable,
		"owner nullopt did not synthesize Unavailable ActionResult");

	const wire::Action action2{.operation = wire::ActionKind::Break, .target = {0, 0, 11}, .expected = {1, 0}};
	const auto id2 = client.sendAction(action2, now);
	require(id2.has_value(), "second action wedged after owner nullopt");
	client.poll(now);
	step();
	client.poll(now);
	const auto res2 = client.takeActionResult();
	require(res2 && res2->actionId == *id2 && res2->code == wire::ActionCode::Accepted,
		"second action did not complete after synthesized result");
	server.stop(owner);
}

void testStaleBaseline()
{
	udp::Socket fakeServer(loopback);
	udp::ClientTransport client(fakeServer.address());
	Clock::time_point now{};
	client.connect(now);
	client.poll(now);

	udp::Received frame;
	require(fakeServer.receive(frame), "missing Hello");
	wire::Packet helloPkt;
	require(wire::decode(wire::Endpoint::Client, {frame.bytes.data(), frame.size}, helloPkt) ==
		wire::CodecStatus::Ok, "bad Hello");
	const auto &hello = std::get<wire::Hello>(helloPkt.payload);
	const wire::SessionScope scope{77, 1};
	auto sendFromServer = [&](const wire::Packet &pkt) {
		wire::Datagram bytes;
		require(wire::encode(wire::Endpoint::Server, pkt, bytes) == wire::CodecStatus::Ok,
			"encode server pkt failed");
		require(fakeServer.send(frame.from, bytes.view()), "send server pkt failed");
	};
	const wire::Welcome welcome{hello.nonce, 1, {2}, 42, TerrainGenerator::kGeneratorVersion,
		wire::localCompatibility(), 10, 10};
	sendFromServer({scope, 0, welcome});
	client.poll(now);
	require(client.status() == udp::ClientStatus::Connected, "client did not accept Welcome");

	auto sendChunk = [&](uint64_t transferId, wire::ChunkCoord coord,
	                     wire::ChunkVersion ver, uint64_t nextEditId, uint64_t &seq) {
		std::array<uint8_t, wire::kChunkBytes> materials{};
		std::array<uint8_t, wire::kChunkBytes> payload{};
		const uint16_t encodedSize = wire::packChunk(materials, payload);
		const wire::ChunkBaseline baseline{transferId, coord, ver, nextEditId,
			wire::chunkChecksum(materials), encodedSize};
		const size_t count = wire::fragmentCount(encodedSize);
		for (size_t i = 0; i < count; ++i)
		{
			wire::ChunkFragment part{baseline, static_cast<uint8_t>(i), {}};
			const size_t n = wire::fragmentSize(part.index, encodedSize);
			std::copy_n(payload.begin() + i * wire::kFragmentBytes, n, part.data.begin());
			sendFromServer({scope, seq++, part});
		}
	};

	uint64_t seq = 1;
	sendChunk(1, {0, 0}, {1, 0}, 10, seq);
	client.poll(now);
	require(client.chunks().contains({0, 0}), "initial baseline missing");

	// Apply an edit advancing global lastEditId to 12.
	wire::WorldEdit edit{12, {0, 0, 10}, {1, 0}, 1};
	sendFromServer({scope, seq++, edit});
	client.poll(now);
	require(client.status() == udp::ClientStatus::Connected, "valid edit unexpectedly resynced");

	// Fresh transfer on a NEW coordinate with nextEditId <= lastEditId (12) must resync!
	sendChunk(2, {1, 0}, {1, 0}, 11, seq);
	client.poll(now);
	require(client.status() == udp::ClientStatus::Resyncing,
		"stale baseline on new coordinate did not trigger resync");
}

void testTransactionalRateAndHeartbeat()
{
	udp::Socket senderSock(loopback), sink(loopback);
	const auto target = sink.address();
	const auto now = Clock::time_point{} + 10s;
	const wire::SessionScope scope{1, 1};
	const wire::Packet heartbeat{scope, 1, wire::Heartbeat{}};

	// 1. Transactional rate rollback: when global bucket denies send, peer
	//    family and traffic buckets must remain completely intact.
	udp::Rate peer;
	udp::Traffic exhaustedGlobal, freshGlobal;
	for (double i = 0; i < udp::kGlobalOutbound.frames.burst; ++i)
		require(exhaustedGlobal.take(now, 0, udp::kGlobalOutbound), "global frame bucket drain");
	udp::Sender blocked{senderSock, target, wire::Endpoint::Server, peer, exhaustedGlobal, nullptr};
	require(!blocked.send(now, heartbeat), "send must fail when global bucket is exhausted");

	udp::Sender open{senderSock, target, wire::Endpoint::Server, peer, freshGlobal, nullptr};
	// Heartbeat burst is 2; both must succeed if the denied send rolled back.
	require(open.send(now, heartbeat), "first heartbeat after rollback failed");
	require(open.send(now, {scope, 2, wire::Heartbeat{}}), "second heartbeat after rollback failed");
	require(!open.send(now, {scope, 3, wire::Heartbeat{}}), "third heartbeat should hit peer burst=2");

	// 2. ACK-only flush advances nextHeartbeat so flush() at deadline does not
	//    immediately emit a redundant Heartbeat.
	udp::Link ackLink(scope, now);
	const wire::Packet incomingRel{scope, 1, wire::Disconnect{wire::DisconnectReason::Leaving}};
	require(ackLink.incoming.admit(incomingRel) == wire::ReceiveStatus::Accepted, "admit reliable packet");
	ackLink.ack = true;
	ackLink.nextHeartbeat = now;
	udp::Rate ackPeer;
	udp::Traffic ackGlobal;
	udp::Sender ackSender{senderSock, target, wire::Endpoint::Server, ackPeer, ackGlobal, nullptr};
	require(!ackLink.flush(ackSender, now), "ACK-only flush should not report reliable send");
	require(!ackLink.ack, "ACK should have been flushed");
	require(ackLink.freshSent == 0, "ACK-only flush must not emit immediate heartbeat");
	require(ackLink.nextHeartbeat == now + udp::kHeartbeatInterval,
		"ACK-only flush must advance nextHeartbeat by kHeartbeatInterval");

	// 3. A reliable send without budget stays queued and goes out as soon as
	//    budget returns. A failed heartbeat backs off.
	udp::Link retryLink(scope, now);
	retryLink.queue(wire::Endpoint::Server, wire::Resync{wire::ResyncReason::Baseline}, now);
	retryLink.nextHeartbeat = now;
	udp::Rate retryPeer;
	udp::Sender failSender{senderSock, target, wire::Endpoint::Server, retryPeer, exhaustedGlobal, nullptr};
	require(!retryLink.flush(failSender, now), "flush must fail when global bucket is exhausted");
	require(retryLink.window.size() == 1 && retryLink.sent == 0, "failed reliable send must stay unsent");
	require(retryLink.nextHeartbeat == now + udp::kHeartbeatRetry,
		"failed heartbeat send must back off by kHeartbeatRetry");
	udp::Sender retrySender{senderSock, target, wire::Endpoint::Server, retryPeer, freshGlobal, nullptr};
	require(retryLink.flush(retrySender, now) && retryLink.sent == 1, "budgeted reliable send was delayed");
}

} // namespace

int main()
{
	try
	{
		testLifecycle();
		testMonitorRoster();
		testProfileSwitchOnFullEndpoint();
		testAdmission();
		testMovementAdmission();
		testThreadedShutdown();
		testOwnerNulloptSynthesizesActionResult();
		testStaleBaseline();
		testTransactionalRateAndHeartbeat();
	}
	catch (const std::exception &error)
	{
		std::cerr << error.what() << '\n';
		return 1;
	}
}
