#pragma once

#include <Sim/GameSimulation.hpp>
#include <Network/ServerTransport.hpp>
#include <Server/WorldRoles.hpp>

#include <cstdint>
#include <deque>
#include <map>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace server
{

inline constexpr int kTickRate = net::wire::kTickRate;
inline constexpr double kTickDt = 1.0 / kTickRate;

struct HostConfig
{
	sim::GameSimulation::Config world;
	unsigned workers{2}; // zero uses synchronous generation
	int interestRadiusChunks{3};
	PlayerStreamingBudget streaming;
	std::optional<localcontrol::Bootstrap> ownerBootstrap;
};

enum class TerrainTiming { Background, QuiescePerTick };

struct HostMetrics
{
	uint64_t ticks{0};
	uint64_t worldEpoch{0};
	uint64_t nextEditId{0};
	uint64_t checkpointGeneration{0};
	size_t chunks{0};
	size_t players{0};
	size_t mobs{0};
	size_t items{0};
	size_t pendingGeneration{0};
	size_t waitingForRecord{0};
	size_t waitingForGeneration{0};
	int seed{0};
};

/// One world, driven exclusively by its caller thread. Workers compute terrain
/// and write persistence payloads; the owner publishes results and mutates
/// gameplay state. The executable runs this host on its main thread.
class ServerHost : public net::udp::SessionOwner
{
public:
	explicit ServerHost(HostConfig config);

	[[nodiscard]] bool start(std::string &error);
	[[nodiscard]] bool step(TerrainTiming terrainTiming, std::string &error);
	[[nodiscard]] bool stop(std::string &error);
	HostMetrics metrics() const;
	void fillStatus(monitoring::Status &sample) const;
	uint64_t ticks() const { return m_ticks; }
	bool restoredPlayer() const { return m_restoredPlayer; }
	net::udp::SessionWorld sessionWorld() const;
	Role role(sim::PlayerId player) const { return m_roles ? m_roles->role(player) : Role::Player; }
	bool adminHealthy() const { return m_roles->healthy(); }
	localcontrol::Reply adminStatus(uint64_t epoch) const;
	localcontrol::Reply administer(const localcontrol::Request &request, uint64_t epoch, uint64_t &sequence,
		net::udp::ServerTransport &transport);
	net::udp::SessionAdmission joinRemote(const net::wire::PlayerKey &key = net::udp::randomPlayerKey()) override;
	bool activateRemote(sim::PlayerId player) override;
	void leaveRemote(sim::PlayerId player) override;
	std::optional<net::wire::ActionResult> receiveRemote(
		sim::PlayerId player, const net::udp::SessionIntents &intents) override;
	net::wire::PlayerSnapshot snapshotRemote(sim::PlayerId player) const override;
	std::optional<net::wire::Inventory> inventoryRemote(sim::PlayerId player) override;
	std::optional<net::udp::EntitySnapshots> entitySnapshotsRemote(sim::PlayerId player) const override;
	std::optional<net::udp::WorldUpdate> nextWorldUpdate(sim::PlayerId player, bool allowBaseline) override;
	void suspendPlayerInput();

private:
	friend struct ServerHostProbe;

	bool start(std::string &error, void (*beforeInitialCheckpointForTests)(), void (*beforeRoleAuthorityForTests)() = nullptr);
	bool quiesce(std::string &error);
	bool save(std::string &error);
	bool reserveItemIds(std::string &error);
	void advancePlayers();
	void distributeWorldEdits();
	void invalidateSnapshotCache() const;
	void ensurePlayerSnapshotCache() const;
	void ensureEntitySnapshotCache() const;
	net::wire::ActionResult applyAction(sim::PlayerId player, const net::wire::Action &action);

	struct CachedPlayer
	{
		sim::PlayerId id{};
		net::wire::ChunkCoord coord{};
		net::wire::PlayerState state{};
		physics::PlayerController::Timers timers{};
	};
	struct CachedItem
	{
		uint64_t id{};
		net::wire::ChunkCoord coord{};
		glm::dvec3 position{};
		net::wire::ItemState record{};
	};
	struct CachedMob
	{
		uint64_t id{};
		net::wire::ChunkCoord coord{};
		glm::dvec3 position{};
		net::wire::MobState record{};
	};
	struct TickSnapshotCache
	{
		bool playersValid{false};
		bool entitiesValid{false};
		uint64_t playersTick{0};
		uint64_t entitiesTick{0};
		uint64_t itemIdHighWater{0};
		std::vector<CachedPlayer> players;
		std::unordered_map<uint64_t, std::vector<size_t>> playerBuckets;
		std::vector<CachedItem> items;
		std::unordered_map<uint64_t, std::vector<size_t>> itemBuckets;
		std::vector<CachedMob> mobs;
		std::unordered_map<uint64_t, std::vector<size_t>> mobBuckets;
	};

	struct RemotePlayer
	{
		enum class WorldSyncState : uint8_t { Dirty, RemovalsSynced, FullySynced };

		net::udp::InputQueue inputs{};
		bool heldCrouch{}; // stance kept for ticks without an input
		uint64_t lastQueuedSequence{}, lastQueuedTick{}, lastProcessedInput{};
		uint64_t nextActionId{1};
		net::wire::Inventory inventory;
		std::map<net::wire::ChunkCoord, net::wire::ChunkVersion> chunks;
		std::deque<net::wire::WorldEdit> edits;
		uint64_t nextTransferId{1};
		bool worldGap{};
		bool preferBaselineNext{};
		// Steady-state nextWorldUpdate() cache (issue #607): when center and
		// VoxelWorld::residencyEpoch() match and remote.edits is empty, skip
		// scanning remote.chunks / the interest disk in O(1).
		glm::ivec2 syncedCenter{0, 0};
		uint64_t syncedEpoch{0};
		WorldSyncState worldSync{WorldSyncState::Dirty};
		std::optional<net::wire::PlayerKey> pendingKey;
	};

	HostConfig m_config;
	std::unique_ptr<WorldIdentities> m_identities;
	std::unique_ptr<WorldRoles> m_roles;
	// Destruction is reversed: drain and destroy the world before its pool.
	std::unique_ptr<ThreadPool> m_workers;
	std::unique_ptr<sim::GameSimulation> m_sim;
	std::map<sim::PlayerId, RemotePlayer> m_remotePlayers;
	std::map<sim::PlayerId, worldsave::RemotePlayerState> m_savedPlayers;
	uint64_t m_itemIdLimit{1};
	glm::dvec3 m_spawnCenter{};
	std::vector<WorldEvent> m_worldEvents;
	std::vector<LogicalVoxelEdit> m_logicalEdits;
	std::vector<items::ItemEntityEvent> m_itemEvents;
	HostMetrics m_finalMetrics;
	uint64_t m_ticks{0};
	float m_yaw{0.f};
	float m_pitch{0.f};
	bool m_restoredPlayer{false};
	mutable TickSnapshotCache m_snapshotCache;
};

} // namespace server
