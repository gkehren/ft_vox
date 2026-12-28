// RenderWorldBridge acceptance (issue #207, Epic #204 Phase C).
//
// Proves the simulation/render ownership boundary the phase introduces:
//   * the CPU world runs with NO render bridge registered (headless);
//   * the bridge is a DERIVED projection that references the host-owned world
//     — a single source of authoritative voxel truth, never a duplicate;
//   * the world outlives the bridge (detach) and a fresh bridge re-attaches to
//     the live world, projecting its current residency;
//   * mesh publication validates sim::ChunkIdentity (stale results discarded);
//   * border edits register atomic geometric commit groups (PR #178 contract).
//
// CPU-only: no Vulkan device is created. Mesh BUILD + PUBLISH is CPU work; the
// GPU upload stage is deliberately never driven here (it is covered by
// test_mesh_upload and the visual harness against a real device).
#include <Renderer/RenderWorldBridge.hpp>
#include <Renderer/BiomeFog.hpp>
#include <Renderer/Lighting.hpp>
#include <Chunk/Chunk.hpp>
#include <Chunk/ChunkPool.hpp>
#include <Chunk/ChunkMeshResult.hpp>
#include <Chunk/TerrainGenerator.hpp>
#include <World/VoxelWorld.hpp>
#include <World/WorldCollisionView.hpp>
#include <Camera/Camera.hpp>
#include <Engine/Profiler.hpp>
#include <Core/ThreadPool.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <deque>
#include <iostream>
#include <limits>
#include <memory>
#include <mutex>
#include <span>
#include <thread>
#include <vector>


#include "TestMain.hpp"

// Friend probe declared in RenderWorldBridge.hpp / VoxelWorld.hpp / Chunk.hpp:
// exposes the commit-group set, the completed-job injection seam, the render
// handle count and the pending mesh's section mask without public API.
struct RenderBridgeProbe
{
	static size_t commitGroups(const RenderWorldBridge &b) { return b.m_commitGroups.size(); }
	static void injectCompletedMeshJob(RenderWorldBridge &b, Chunk *c, MeshBuildResult *r)
	{
		std::lock_guard<std::mutex> lk(b.m_completedJobsMutex);
		b.m_completedMeshJobs.push_back({c, r});
	}
	// The bridge's OWN handle map size (chunkCount() forwards to the world, so
	// comparing it to world.chunkCount() would be vacuous).
	static size_t renderHandleCount(const RenderWorldBridge &b) { return b.m_chunks.size(); }
	// Sections the pending mesh payload actually rebuilt (0 = no geometry).
	static uint16_t pendingSectionsBuilt(const Chunk *c)
	{
		return c->m_pendingResult ? c->m_pendingResult->sectionsBuilt : 0;
	}
	// Re-run the shared bind helper for an already-bound coord (idempotency).
	static Chunk *rebindRecord(RenderWorldBridge &b, const glm::ivec3 &coord)
	{
		return b.bindRecord(coord, b.world().getChunk(coord));
	}
	static void failNextSubmit(RenderWorldBridge &b) { b.m_failNextSubmitForTest = true; }
	static void dispatchUnloadedEvent(RenderWorldBridge &b, const WorldEvent &e)
	{
		std::lock_guard<std::shared_mutex> lk(b.m_mutex);
		b.onWorldUnloaded(e);
	}
	static void dispatchGeneratedEvent(RenderWorldBridge &b, const WorldEvent &e)
	{
		std::lock_guard<std::shared_mutex> lk(b.m_mutex);
		b.onWorldGenerated(e);
	}
	static size_t unloadOne(RenderWorldBridge &b, const glm::ivec3 &coord)
	{
		return b.world().retireChunks(std::span<const glm::ivec3>(&coord, 1));
	}
	static size_t activeHaloCount(const RenderWorldBridge &b)
	{
		return b.m_lightHaloPool.activeCount();
	}
	static size_t haloCapacity(const RenderWorldBridge &b) { return b.m_lightHaloPool.capacity(); }
	static LightHaloSnapshot captureLightHalo(RenderWorldBridge &b, const glm::ivec3 &coord)
	{
		return b.captureLightHalo(coord);
	}
	static const MeshBuildResult *pendingResult(const Chunk *c) { return c->m_pendingResult; }
	static size_t retire(VoxelWorld &w, const glm::ivec3 &coord) { return w.retireChunks(std::span{&coord, 1}); }
};

// Drain async gen/mesh/light jobs to completion, mirroring the engine's
// per-frame publish pass.
static void drainBridge(RenderWorldBridge &b)
{
	int spins = 0;
	while ((b.pendingGenJobs() > 0 || b.pendingMeshJobs() > 0 || b.pendingLightJobs() > 0) &&
		   spins++ < 30000)
	{
		std::this_thread::sleep_for(std::chrono::milliseconds(1));
		b.processFinishedJobs();
	}
	b.processFinishedJobs();
}

static RenderSettings streamSettings()
{
	RenderSettings s;
	s.minRenderDistance = 32;
	s.maxRenderDistance = 64;
	return s;
}

// Stream + load + async-generate the footprint around center (no GPU).
static void populate(RenderWorldBridge &b, const glm::vec3 &center)
{
	Camera cam(center);
	const RenderSettings s = streamSettings();
	for (int tick = 0; tick < 8; ++tick)
	{
		b.updateStreaming(cam, s);
		b.processChunkLoading(64);
		b.generatePendingVoxels(cam, s, 64);
		b.processFinishedJobs();
	}
	drainBridge(b);
}

// Dispatch + publish CPU meshes for every GENERATED chunk (no GPU upload).
static void meshAll(RenderWorldBridge &b, const glm::vec3 &center)
{
	Camera cam(center);
	const RenderSettings s = streamSettings();
	for (int tick = 0; tick < 8; ++tick)
	{
		b.meshPendingChunks(cam, s, 64);
		b.processFinishedJobs();
	}
	drainBridge(b);
}

// Independent oracle for the light halo: the per-cell definition of the ring
// (issue #141), read through getVoxel() on the calling thread. Same region,
// y, row, column order as the production fill, so the emissive list must
// match element for element.
static void referenceHalo(VoxelWorld &world, const glm::ivec3 &center, ChunkLightHalo &out)
{
	constexpr int R = ChunkLightHalo::kRadius, S = CHUNK_SIZE;
	constexpr int regions[8][2] = {{-1, 0}, {1, 0}, {0, -1}, {0, 1}, {-1, -1}, {1, -1}, {-1, 1}, {1, 1}};
	out.voxels.fill(static_cast<uint8_t>(AIR));
	out.emissives.clear();
	for (const auto &r : regions)
	{
		const WorldChunk *record = world.getChunk(center + glm::ivec3(r[0], 0, r[1]));
		if (!record || !record->isVoxelBackingReadable())
			continue;
		const int x0 = r[0] < 0 ? -R : (r[0] > 0 ? S : 0), x1 = r[0] < 0 ? 0 : (r[0] > 0 ? S + R : S);
		const int z0 = r[1] < 0 ? -R : (r[1] > 0 ? S : 0), z1 = r[1] < 0 ? 0 : (r[1] > 0 ? S + R : S);
		for (int y = 0; y < CHUNK_HEIGHT; ++y)
			for (int z = z0; z < z1; ++z)
				for (int x = x0; x < x1; ++x)
				{
					const uint8_t t = record->getVoxel(x - r[0] * S, y, z - r[1] * S).type;
					const size_t h = ChunkLightHalo::hidx(x, y, z);
					out.voxels[h] = t;
					if (lighting::isBlockLightSource(t))
						out.emissives.push_back({static_cast<uint32_t>(h), lighting::blockLightEmissionRGB4(t)});
				}
	}
}

// Ring bytes + emissive list; center cells are unspecified by contract.
static bool sameHalo(const ChunkLightHalo &a, const ChunkLightHalo &b)
{
	constexpr int R = ChunkLightHalo::kRadius, S = CHUNK_SIZE;
	for (int z = -R; z < S + R; ++z)
		for (int y = 0; y < CHUNK_HEIGHT; ++y)
			for (int x = -R; x < S + R; ++x)
				if (a.voxelAt(x, y, z) != b.voxelAt(x, y, z))
					return false;
	return std::ranges::equal(a.emissives, b.emissives, [](const auto &l, const auto &r)
							  { return l.hidx == r.hidx && l.emRGB4 == r.emRGB4; });
}

// Blocks every worker of a pool until opened, so main-thread mutations are
// guaranteed to land between a dispatch and the start of its job.
struct WorkerGate
{
	std::atomic<bool> open{false};
	std::atomic<size_t> held{0};
	explicit WorkerGate(ThreadPool &pool)
	{
		for (size_t i = 0; i < pool.workerCount(); ++i)
			pool.submit(TaskPriority::High, [this]
			{
				held.fetch_add(1);
				open.wait(false);
				held.fetch_sub(1);
			});
		while (held.load() < pool.workerCount())
			std::this_thread::yield();
	}
	void release()
	{
		open.store(true);
		open.notify_all();
	}
	~WorkerGate()
	{
		release();
		while (held.load() > 0)
			std::this_thread::yield();
	}
};

// Worker-side halo fill (issue #599).
static void testWorkerLightHalo()
{
	const glm::vec3 center(0.f, 100.f, 0.f);
	auto actual = std::make_unique<ChunkLightHalo>();
	auto expected = std::make_unique<ChunkLightHalo>();

	// (a) A capture fills the exact ring the per-cell definition gives, and
	// stays frozen while its neighbors are edited, unloaded and recycled.
	{
		TerrainGenerator gen(599);
		ThreadPool tp(2);
		ChunkPool pool(256);
		VoxelWorld world(&gen, &tp);
		RenderWorldBridge bridge(&world, &tp, &pool);
		populate(bridge, center);
		for (int i = 0; i < 40; ++i)
			world.placeVoxel({float(-15 + (i * 7) % 46) + 0.5f, float(20 + (i * 37) % 220) + 0.5f,
							  float(-15 + (i * 13) % 46) + 0.5f}, i % 2 ? LAVA : MAGMA);
		bridge.processFinishedJobs();
		referenceHalo(world, {0, 0, 0}, *expected);
		CHECK(expected->emissives.size() > 4, "599: scene has ring emitters");

		LightHaloSnapshot frozen = RenderBridgeProbe::captureLightHalo(bridge, {0, 0, 0});
		const WorldChunk *west = world.getChunk({-1, 0, 0});
		const VoxelStorage *before = west->voxelStorage();
		const uint64_t revision = west->revision();
		CHECK(world.placeVoxel({-3.5f, 250.5f, 4.5f}, STONE).accepted, "599: edit accepted while captured");
		CHECK(west->revision() == revision + 1, "599: copy-on-write keeps one revision bump per edit");
		CHECK(west->voxelStorage() != before, "599: editing a captured chunk writes a private copy");
		CHECK(world.isVoxelActive({-3.5f, 250.5f, 4.5f}), "599: the edit is visible to the world");
		const VoxelStorage *owned = west->voxelStorage();
		world.placeVoxel({-3.5f, 249.5f, 4.5f}, STONE);
		CHECK(west->voxelStorage() == owned, "599: an unshared chunk is edited in place");
		CHECK(RenderBridgeProbe::retire(world, {1, 0, 1}) == 1 && RenderBridgeProbe::retire(world, {0, 0, 1}) == 1,
			  "599: captured neighbors unload");
		bridge.processFinishedJobs();
		// Reload other coordinates and the same ones into recycled records.
		populate(bridge, {400.f, 100.f, 400.f});
		populate(bridge, center);
		fillLightHalo(*actual, frozen);
		CHECK(sameHalo(*actual, *expected), "599: a capture is immune to edits, unloads and recycling");
		frozen = {};

		referenceHalo(world, {0, 0, 0}, *expected);
		fillLightHalo(*actual, RenderBridgeProbe::captureLightHalo(bridge, {0, 0, 0}));
		CHECK(sameHalo(*actual, *expected), "599: a new capture sees current content");
	}

	// (b) A generation worker sets GENERATED before it applies saved
	// overrides: its record must not be captured until it is published.
	{
		TerrainGenerator gen(599);
		ThreadPool tp(1);
		ChunkPool pool(256);
		VoxelWorld world(&gen, &tp);
		RenderWorldBridge bridge(&world, &tp, &pool);
		bridge.updateStreaming(Camera(center), streamSettings());
		bridge.processChunkLoading(64);
		WorldChunk *west = world.getChunk({-1, 0, 0});
		CHECK(west && west->prepareVoxelStorageForGeneration(), "599: neighbor prepared");
		if (west)
		{
			west->setInTransit(true);
			west->generateTerrain(gen);
			CHECK(!RenderBridgeProbe::captureLightHalo(bridge, {0, 0, 0}).neighbors[0],
				  "599: an unpublished generation is not captured");
			west->setInTransit(false);
			CHECK(bool(RenderBridgeProbe::captureLightHalo(bridge, {0, 0, 0}).neighbors[0]),
				  "599: a readable neighbor is captured");
		}
	}

	// (c) Scheduler: mutations between dispatch and job start neither leak
	// into the published mesh nor lose the re-arm, and queued jobs hold no
	// halo memory.
	{
		TerrainGenerator gen(599);
		ThreadPool tp(2);
		ChunkPool pool(256);
		VoxelWorld world(&gen, &tp);
		RenderWorldBridge bridge(&world, &tp, &pool);
		populate(bridge, center);
		for (const int x : {-2, 17})
			world.placeVoxel({float(x) + 0.5f, 210.5f, 8.5f}, MAGMA);
		world.placeVoxel({1.5f, 209.5f, 8.5f}, STONE);
		bridge.processFinishedJobs();
		Chunk *chunk = bridge.getChunk({0, 0, 0});
		CHECK(chunk != nullptr, "599: center bound");
		if (!chunk)
			return;
		world.ensureShellPopulated(chunk->mutableWorldChunk());
		referenceHalo(world, {0, 0, 0}, *expected);
		MeshResultPool references;
		MeshBuildResult *reference = references.acquire();
		chunk->setLightHalo(expected.get());
		chunk->buildMesh(*reference, chunk->meshGeneration(), chunk->meshRevision());
		chunk->setLightHalo(nullptr);
		references.finishBuild(reference);
		{
			WorkerGate gate(tp);
			bridge.meshPendingChunks(Camera(center), streamSettings(), 64);
			CHECK(bridge.pendingMeshJobs() > 8, "599: a full batch is queued");
			CHECK(RenderBridgeProbe::haloCapacity(bridge) == 0, "599: queued jobs hold no halo block");
			CHECK(chunk->isInTransit(), "599: center dispatched");
			// In-transit neighbors defer edits; write the records directly, the
			// way an edit lands on a neighbor whose own job already finished.
			world.getChunk({-1, 0, 0})->setVoxel(14, 210, 8, AIR);
			world.getChunk({1, 0, 0})->setVoxel(1, 210, 8, STONE);
			world.placeVoxel({-3.5f, 230.5f, 8.5f}, MAGMA);
		}
		drainBridge(bridge);
		const MeshBuildResult *published = RenderBridgeProbe::pendingResult(chunk);
		CHECK(published && published->sections == reference->sections,
			  "599: the published mesh is byte-identical to a dispatch-time halo build");
		CHECK(chunk->dirtySections() != 0 && chunk->getState() == ChunkState::GENERATED,
			  "599: a neighbor light edit after dispatch still re-arms the chunk");
		references.release(reference);
		CHECK(RenderBridgeProbe::activeHaloCount(bridge) == 0 &&
			  RenderBridgeProbe::haloCapacity(bridge) <= tp.workerCount(),
			  "599: halo memory is bounded by the worker count");
	}

	// (d) Workers fill from captures while the owner thread edits, retires,
	// recycles and overwrites the same records (run under FT_VOX_TSAN).
	{
		TerrainGenerator gen(599);
		VoxelPool voxels;
		BorderPool borders;
		constexpr int kRecords = 3, kWorkers = 3, kRounds = 240;
		std::vector<std::unique_ptr<WorldChunk>> records;
		for (int i = 0; i < kRecords; ++i)
			records.push_back(std::make_unique<WorldChunk>(glm::vec3(i * 16.f, 0.f, 0.f), &voxels, &borders));
		struct Job
		{
			LightHaloSnapshot snapshot;
			uint64_t expected;
		};
		std::mutex mutex;
		std::condition_variable ready;
		std::deque<Job> jobs;
		bool done = false;
		std::atomic<int> mismatches{0}, filled{0};
		auto digest = [](const VoxelSnapshot &s)
		{
			uint64_t h = 1469598103934665603ull;
			for (int i = 0; s && i < CHUNK_VOLUME; ++i)
				h = (h ^ s.data()[i].type) * 1099511628211ull;
			return h;
		};
		std::vector<std::thread> workers;
		for (int w = 0; w < kWorkers; ++w)
			workers.emplace_back([&]
			{
				auto halo = std::make_unique<ChunkLightHalo>();
				for (;;)
				{
					std::unique_lock lock(mutex);
					ready.wait(lock, [&] { return done || !jobs.empty(); });
					if (jobs.empty())
						return;
					Job job = std::move(jobs.front());
					jobs.pop_front();
					lock.unlock();
					fillLightHalo(*halo, job.snapshot);
					uint64_t h = 0;
					for (const VoxelSnapshot &s : job.snapshot.neighbors)
						h = h * 31 + digest(s);
					mismatches += h != job.expected;
					++filled;
				}
			});
		for (int round = 0; round < kRounds; ++round)
		{
			WorldChunk &record = *records[round % kRecords];
			switch (round % 8)
			{
			case 0: // recycle in place: retained storage is overwritten by generation
			case 1:
			case 2:
				record.reset(record.getPosition(), round % 16 < 8 ? WorldChunk::ResetMode::ForGeneration
																  : WorldChunk::ResetMode::Full);
				CHECK(record.prepareVoxelStorageForGeneration(), "599: stress prepare");
				record.generateTerrain(gen);
				break;
			case 3: // replica image replacement
				std::ranges::fill(record.voxelStorageForOverwrite()->voxels, Voxel{uint8_t(round % 5)});
				record.recountOccupancy();
				break;
			default:
				for (int i = 0; i < 16; ++i)
					record.setVoxel((round + i) & 15, (round * 7 + i) & 255, i, i & 1 ? LAVA : AIR);
			}
			Job job;
			job.expected = 0;
			for (size_t i = 0; i < job.snapshot.neighbors.size(); ++i)
			{
				job.snapshot.neighbors[i] = records[i % kRecords]->snapshotVoxels();
				job.expected = job.expected * 31 + digest(job.snapshot.neighbors[i]);
			}
			{
				std::lock_guard lock(mutex);
				jobs.push_back(std::move(job));
			}
			ready.notify_one();
		}
		{
			std::lock_guard lock(mutex);
			done = true;
		}
		ready.notify_all();
		for (auto &w : workers)
			w.join();
		CHECK(filled.load() == kRounds && mismatches.load() == 0,
			  "599: concurrent edits and recycling never reach a captured voxel");
		records.clear();
		CHECK(voxels.activeCount() == 0 && voxels.freeCount() == voxels.capacity(),
			  "599: every pinned block returned to the pool");
	}

	// (e) A burst beyond the retention cap returns its memory.
	{
		LightHaloPool pool(2);
		std::vector<ChunkLightHalo *> burst;
		for (int i = 0; i < 6; ++i)
			burst.push_back(pool.acquire());
		CHECK(pool.capacity() == 6 && pool.activeCount() == 6, "599: burst allocates on demand");
		for (ChunkLightHalo *halo : burst)
			pool.release(halo);
		CHECK(pool.capacity() == 2 && pool.activeCount() == 0, "599: idle halo blocks are capped");
	}
}

int main()
{
	testWorkerLightHalo();

	// --- 1. Headless world, NO bridge registered -----------------------------
	{
		TerrainGenerator gen(42);
		ThreadPool tp(2);
		VoxelWorld world(&gen, &tp);
		WorldStreamSettings ws;
		ws.minRenderDistance = 32;
		ws.maxRenderDistance = 64;
		world.updateStreaming({0.f, 100.f, 0.f}, {0.f, 1.f}, ws);
		world.processChunkLoading(64);
		world.generatePendingVoxels({0.f, 100.f, 0.f}, 64.f * 64.f, 64);
		int spins = 0;
		while (world.asyncBusy() && spins++ < 30000)
		{
			std::this_thread::sleep_for(std::chrono::milliseconds(1));
			world.pump();
		}
		world.pump();
		CHECK(world.chunkCount() > 0, "headless world loads chunks with no bridge");
		const bool accepted = world.placeVoxel({8.5f, 200.5f, 8.5f}, STONE).accepted;
		world.pump();
		CHECK(accepted, "headless edit accepted with no bridge");
		CHECK(world.isVoxelActive({8.5f, 200.5f, 8.5f}), "headless edit applied with no bridge");
		CHECK(!world.hasPendingLogicalEdits(), "no stranded edits in headless world");

		// Late attach (issue #602): the headless world kept no border shells,
		// so mesh dispatch must rebuild them, edge edits included.
		CHECK(world.placeVoxel({0.5f, 200.5f, 8.5f}, STONE).accepted, "headless edge edit accepted");
		CHECK(world.borderPool().activeCount() == 0, "headless world retains no border shell");
		{
			ChunkPool pool(256);
			RenderWorldBridge bridge(&world, &tp, &pool);
			CHECK(world.hasRenderConsumer(), "an attached bridge is the render consumer");
			meshAll(bridge, {0.f, 100.f, 0.f});
			const WorldChunk *center = world.getChunk({0, 0, 0});
			const WorldChunk *west = world.getChunk({-1, 0, 0});
			const Chunk *handle = bridge.getChunk({-1, 0, 0});
			CHECK(center && west && handle && handle->hasPendingMeshResult(), "late attach meshes the resident area");
			bool matches = west && west->hasBorderStorage();
			for (int y = 0; matches && y < CHUNK_HEIGHT; ++y)
				for (int z = 0; z < CHUNK_SIZE; ++z)
					matches &= west->sampleForMeshing(CHUNK_SIZE, y, z) ==
							   static_cast<TextureType>(center->getVoxel(0, y, z).type);
			CHECK(matches && west->sampleForMeshing(CHUNK_SIZE, 200, 8) == STONE,
				  "late attach meshes against the neighbor's current face");
		}
		CHECK(!world.hasRenderConsumer(), "detaching ends border retention");
	}

	// A submerged mouth overwrites a previous reach, not neighboring samples.
	{
		DrainageSamples samples{};
		publishDrainageLatticeSample(&samples, 8, 0, {34, -72, false});
		publishDrainageLatticeSample(&samples, 8, 8, {0, 0, true});
		publishDrainageLatticeSample(&samples, 6, 0, {});
		CHECK(samples[1].x == 34 && samples[1].z == -72, "off-grid mouth cannot erase lattice flow");
		publishDrainageLatticeSample(&samples, 8, 0, {});
		CHECK(samples[1].x == 0 && samples[1].z == 0 && !samples[1].basin &&
			  samples[3].basin, "ocean-stage mouth neutralizes overlapping inland flow only");
	}

	// A material-only replica has no local drainage authority.
	{
		ThreadPool tp(1);
		ChunkPool pool(4);
		VoxelWorld replica;
		RenderWorldBridge bridge(&replica, &tp, &pool);
		std::array<uint8_t, CHUNK_VOLUME> water;
		water.fill(uint8_t(WATER));
		CHECK(replica.publishReplicaChunk({-1, 0, 0}, water), "publish replica water");
		drainBridge(bridge);
		CHECK(bridge.getChunk({-1, 0, 0}) != nullptr, "replica water attached");
		const glm::vec3 eye{-8, 64, 0};
		const auto neutral = atmosphere::environment(BIOME_PLAINS, 64);
		CHECK(bridge.sampleWaterGrid(eye) == RenderWorldBridge::WaterGrid{}, "neutral multiplayer water");
		CHECK(glm::length(bridge.sampleEnvironment(eye) - neutral) < 0.0001f,
			  "material-only replica and missing neighbors use neutral air");

		// A legacy column can contain a valid-looking biome ordinal and
		// drainage bytes. Height zero must gate both consumers together.
		auto *record = replica.getChunk({-1, 0, 0});
		ColumnStorage *cols = record->ensureColumnStorage();
		cols->biomeTypes.fill(BIOME_FROZEN_OCEAN);
		cols->drainageSamples.fill({127, 0, true});
		CHECK(bridge.sampleWaterGrid(eye) == RenderWorldBridge::WaterGrid{} &&
			  glm::length(bridge.sampleEnvironment(eye) - neutral) < 0.0001f,
			  "absent heights suppress stale ocean, ice, flow and basin metadata");
		cols->heightMap.fill(64);
		CHECK(bridge.sampleWaterGrid(eye)[144] == glm::vec4(1, 0, -1, 1) &&
			  glm::length(bridge.sampleEnvironment(eye) - atmosphere::environment(BIOME_FROZEN_OCEAN, 64)) < 0.0001f,
			  "valid height activates both samples at the same negative coordinate");
	}

	// --- 2. Bridge attach: derived projection, single source of truth --------
	{
		TerrainGenerator gen(42);
		ThreadPool tp(2);
		ChunkPool pool(256);
		VoxelWorld world(&gen, &tp);
		RenderWorldBridge bridge(&world, &tp, &pool);
		CHECK(&bridge.world() == &world, "bridge references the host world (no duplicate truth)");
		CHECK(bridge.worldGenerationId() == 0, "standalone bridge defaults to epoch 0 (issue #209)");
		CHECK(bridge.sampleEnvironment({0.f, 100.f, 0.f}) == atmosphere::environment(BIOME_PLAINS, 64),
			  "empty residency uses neutral fog");
		CHECK(bridge.sampleWaterGrid({0, 100, 0})[144] == glm::vec4(0.f), "empty water grid");
		populate(bridge, {0.f, 100.f, 0.f});
		{
			auto *westChunk = world.getChunk({-1, 0, 0});
			CHECK(westChunk, "negative water chunk loaded");
			ColumnStorage *westCols = westChunk->ensureColumnStorage();
			westCols->drainageSamples[1] = {-127, 0, false};
			westCols->biomeTypes[8] = BIOME_FROZEN_RIVER;
			const auto left = bridge.sampleWaterGrid({-0.01f, 64.f, 0.f});
			const auto right = bridge.sampleWaterGrid({0.01f, 64.f, 0.f});
			CHECK(left[144] == glm::vec4(-1, 0, 0, 1) && left[144] == right[143],
				  "negative cell and overlapping samples survive grid recenter");
			auto *handle = bridge.getChunk({-1, 0, 0});
			MeshBuildResult lod;
			const auto identity = handle->chunkIdentity();
			handle->buildLODMesh(lod, identity.generation, identity.revision);
			CHECK(lod.isLOD && bridge.sampleWaterGrid({-8, 64, 0})[144] == left[144],
				  "surface-only mesh keeps published flow");
			westCols->drainageSamples[1] = {0, 0, true};
			westCols->biomeTypes[8] = BIOME_SWAMP;
			CHECK(bridge.sampleWaterGrid({-8, 64, 0})[144] == glm::vec4(0, 0, -1, -1),
				  "basin and marsh weights");
			westCols->drainageSamples[1] = {};
			westCols->biomeTypes[8] = BIOME_PLAINS;
			CHECK(bridge.sampleWaterGrid({-8, 64, 0})[144] == glm::vec4(0.f), "legacy water");
		}
		// Put a sharp climate boundary on the negative/positive chunk seam.
		// All generation workers have drained and no mesh jobs are running.
		for (int z = -2; z <= 2; ++z)
			for (int x = -2; x <= 2; ++x)
				if (auto *chunk = world.getChunk({x, 0, z}))
					chunk->ensureColumnStorage()->biomeTypes.fill(x < 0 ? BIOME_GLACIER : BIOME_DESERT);
		const auto west = bridge.sampleEnvironment({-0.01f, 100.f, 0.f});
		const auto east = bridge.sampleEnvironment({0.01f, 100.f, 0.f});
		CHECK(west.x < east.x && glm::length(glm::vec2(east - west)) < 0.005f && std::abs(east.z - west.z) < 0.1f,
			  "crossing a chunk seam blends fog continuously");
		CHECK(bridge.sampleEnvironment({-16.f, 100.f, 0.f}).x < -0.5f &&
			  bridge.sampleEnvironment({16.f, 100.f, 0.f}).x > 0.5f,
			  "nearby biomes dominate distant ones on both sides of zero");
		CHECK(RenderBridgeProbe::renderHandleCount(bridge) == world.chunkCount(), "render handles mirror world residency");
		CHECK(bridge.getChunk({0, 0, 0}) != nullptr, "render handle bound at origin");
		// Idempotent bind (issue #207 review): re-binding an already-bound coord
		// returns the same handle and never orphans a second one in the active list.
		{
			const size_t handlesBefore = RenderBridgeProbe::renderHandleCount(bridge);
			Chunk *orig = bridge.getChunk({0, 0, 0});
			Chunk *again = RenderBridgeProbe::rebindRecord(bridge, {0, 0, 0});
			CHECK(again == orig, "bindRecord returns the existing handle on re-bind");
			CHECK(RenderBridgeProbe::renderHandleCount(bridge) == handlesBefore, "re-bind does not orphan a handle");
		}
		const bool ok = bridge.placeVoxel({8.5f, 200.5f, 8.5f}, STONE);
		bridge.processFinishedJobs();
		CHECK(ok, "bridge edit accepted");
		CHECK(world.isVoxelActive({8.5f, 200.5f, 8.5f}), "bridge edit is authoritative in the world");
		meshAll(bridge, {0.f, 100.f, 0.f});
		Chunk *c = bridge.getChunk({0, 0, 0});
		CHECK(c && c->getState() == ChunkState::MESHED, "bridge CPU mesh published");
		CHECK(c && c->hasPendingMeshResult(), "mesh result parked awaiting GPU upload");
	}

	// --- 3. Mesh publish validates sim::ChunkIdentity (stale discarded) ------
	{
		TerrainGenerator gen(7);
		ThreadPool tp(2);
		ChunkPool pool(128);
		VoxelWorld world(&gen, &tp);
		RenderWorldBridge bridge(&world, &tp, &pool);
		populate(bridge, {0.f, 100.f, 0.f});
		meshAll(bridge, {0.f, 100.f, 0.f});
		Chunk *c = bridge.getChunk({0, 0, 0});
		CHECK(c && c->getState() == ChunkState::MESHED, "mesh published before stale injection");
		if (c)
		{
			const size_t activeBefore = c->getMeshResultPool()->activeCount();
			MeshBuildResult *stale = c->getMeshResultPool()->acquire();
			// Wrong incarnation: a recycled-generation stamp must be refused.
			stale->beginBuild(c, c->meshGeneration() + 999, c->meshRevision());
			RenderBridgeProbe::injectCompletedMeshJob(bridge, c, stale);
			bridge.processFinishedJobs();
			CHECK(c->getMeshResultPool()->activeCount() == activeBefore, "stale result returned to its pool");
			CHECK(c->hasPendingMeshResult(), "committed pending mesh intact after stale rejection");
			CHECK(c->getState() == ChunkState::MESHED, "stale publish leaves chunk MESHED");
		}
	}

	// --- 4. Border edit registers an atomic geometric commit group -----------
	{
		TerrainGenerator gen(42);
		ThreadPool tp(2);
		ChunkPool pool(256);
		VoxelWorld world(&gen, &tp);
		RenderWorldBridge bridge(&world, &tp, &pool);
		populate(bridge, {0.f, 100.f, 0.f});
		meshAll(bridge, {0.f, 100.f, 0.f});
		const size_t groupsBefore = RenderBridgeProbe::commitGroups(bridge);
		// x = CHUNK_SIZE-1 mirrors into the +x neighbor: geometry couples.
		const bool ok = bridge.placeVoxel({15.5f, 200.5f, 8.5f}, STONE);
		CHECK(ok, "border edit accepted");
		CHECK(RenderBridgeProbe::commitGroups(bridge) == groupsBefore + 1,
			  "border edit registers an atomic commit group");
	}

	// --- 5. Detach: world outlives bridge; re-attach projects the live world -
	{
		TerrainGenerator gen(42);
		ThreadPool tp(2);
		ChunkPool pool(256);
		VoxelWorld world(&gen, &tp);
		{
			RenderWorldBridge bridge(&world, &tp, &pool, 7);
			CHECK(bridge.worldGenerationId() == 7, "bridge carries the host's world epoch (issue #209)");
			populate(bridge, {0.f, 100.f, 0.f});
			meshAll(bridge, {0.f, 100.f, 0.f});
			CHECK(world.chunkCount() > 0, "world populated before detach");
			// A chunk two chunks out is MESHED before detach and is NOT touched
			// by any edit below (the edits' light halo only reaches immediate
			// neighbors of {0,0,0}), so it isolates the attach re-arm path.
			Chunk *farChunk = bridge.getChunk({2, 0, 0});
			CHECK(farChunk && farChunk->getState() == ChunkState::MESHED, "non-edited chunk meshed before detach");
		} // ~RenderWorldBridge: releases handles + their GPU geometry, never owns the world.
		CHECK(world.chunkCount() > 0, "world residency survives bridge destruction");
		const bool ok = world.placeVoxel({8.5f, 200.5f, 8.5f}, STONE).accepted;
		world.pump();
		CHECK(ok && world.isVoxelActive({8.5f, 200.5f, 8.5f}), "world edits after bridge detach");

		RenderWorldBridge bridge2(&world, &tp, &pool, 8);
		CHECK(bridge2.worldGenerationId() == 8, "reattached bridge carries the new world epoch (issue #209)");
		CHECK(RenderBridgeProbe::renderHandleCount(bridge2) == world.chunkCount(), "reattached bridge binds existing residents");
		CHECK(bridge2.getChunk({0, 0, 0}) != nullptr, "reattached handle at origin");
		CHECK(bridge2.placeVoxel({8.5f, 201.5f, 8.5f}, STONE), "reattached edit accepted");
		meshAll(bridge2, {0.f, 100.f, 0.f});
		Chunk *c = bridge2.getChunk({0, 0, 0});
		CHECK(c && c->getState() == ChunkState::MESHED && c->hasPendingMeshResult(),
			  "reattached bridge rebuilds the derived mesh");
		// Regression (issue #207 review): a previously-MESHED chunk that is NOT
		// edited must still be re-armed on attach and remeshed — the fresh handle
		// has no geometry, so a stale MESHED claim would leave it invisible.
		// Assert sectionsBuilt != 0 (real geometry), not merely that a result was
		// published: the re-arm leaves dirtySections()==0 and relies on the
		// sectionMask==0 full-rebuild fallback in meshPendingChunks.
		Chunk *farChunk = bridge2.getChunk({2, 0, 0});
		CHECK(farChunk && farChunk->getState() == ChunkState::MESHED && farChunk->hasPendingMeshResult(),
			  "reattached bridge remeshes a non-edited previously-MESHED chunk");
		CHECK(farChunk && RenderBridgeProbe::pendingSectionsBuilt(farChunk) != 0,
			  "reattached remesh carries geometry (sectionsBuilt != 0)");
	}

	// --- 6. Issue #486 regressions: delayed-worker teardown, throwing submit,
	//        event-overflow rebuild, and stale lifecycle event validation -------
	{
		// 6a. Delayed-worker teardown quiescence: bridge destructor must wait
		// for in-flight mesh workers to finish before releasing handles/state.
		{
			TerrainGenerator gen(486);
			ThreadPool tp(1);
			ChunkPool pool(256);
			VoxelWorld world(&gen, &tp);
			std::atomic<bool> blockerStarted{false};
			std::atomic<bool> releaseBlocker{false};
			std::atomic<bool> blockerFinished{false};
			std::thread releaser;
			{
				RenderWorldBridge bridge(&world, &tp, &pool);
				populate(bridge, {0.f, 100.f, 0.f});
				// Occupy the sole worker, queue a mesh job behind it and destroy
				// the bridge while the worker is busy. The pool pops the newest
				// task first, so the blocker must be running before the mesh job
				// is queued. It is released 60ms after that job is counted.
				tp.submit(TaskPriority::High, [&]() {
					blockerStarted.store(true, std::memory_order_release);
					while (!releaseBlocker.load(std::memory_order_acquire))
						std::this_thread::sleep_for(std::chrono::milliseconds(1));
					blockerFinished.store(true, std::memory_order_release);
				});
				while (!blockerStarted.load(std::memory_order_acquire))
					std::this_thread::yield();
				Camera cam({0.f, 100.f, 0.f});
				bridge.meshPendingChunks(cam, streamSettings(), 1);
				CHECK(bridge.pendingMeshJobs() == 1,
					  "486 teardown: mesh job queued behind delayed worker");
				releaser = std::thread([&releaseBlocker] {
					std::this_thread::sleep_for(std::chrono::milliseconds(60));
					releaseBlocker.store(true, std::memory_order_release);
				});
			} // ~RenderWorldBridge must block until worker finishes & releases chunks.
			releaser.join();
			CHECK(blockerFinished.load(std::memory_order_acquire),
				  "486 teardown: bridge waited for delayed worker before destroying state");
			CHECK(pool.acquiredCount() == 0,
				  "486 teardown: all chunk handles cleanly returned to pool after quiesce");
		}

		// 6b. Throwing submit rollback: restores in-transit lease, dirty sections,
		// borrowed light halo, and pending counter on both mesh and light dispatch.
		{
			TerrainGenerator gen(486);
			ThreadPool tp(2);
			ChunkPool pool(256);
			VoxelWorld world(&gen, &tp);
			RenderWorldBridge bridge(&world, &tp, &pool);
			populate(bridge, {0.f, 100.f, 0.f});
			Chunk *origin = bridge.getChunk({0, 0, 0});
			CHECK(origin != nullptr, "486 submit-rollback: origin bound");
			if (origin)
			{
				const size_t halosBefore = RenderBridgeProbe::activeHaloCount(bridge);
				RenderBridgeProbe::failNextSubmit(bridge);
				Camera cam({0.f, 100.f, 0.f});
				bridge.meshPendingChunks(cam, streamSettings(), 1);
				CHECK(bridge.pendingMeshJobs() == 0,
					  "486 submit-rollback: pendingMeshJobs rolled back to 0");
				CHECK(!origin->isInTransit(),
					  "486 submit-rollback: chunk inTransit lease released");
				CHECK(origin->lightHalo() == nullptr,
					  "486 submit-rollback: chunk lightHalo detached");
				CHECK(RenderBridgeProbe::activeHaloCount(bridge) == halosBefore,
					  "486 submit-rollback: borrowed halo returned to pool");
				CHECK(origin->dirtySections() != 0,
					  "486 submit-rollback: dirty section mask restored");

				// Subsequent normal mesh succeeds cleanly on the rolled-back chunk.
				meshAll(bridge, {0.f, 100.f, 0.f});
				CHECK(origin->getState() == ChunkState::MESHED,
					  "486 submit-rollback: chunk meshes normally after rollback");

				// Light-cache dispatch submit rollback.
				origin->releaseLightStorage();
				origin->setLocalLightCacheWanted(true);
				RenderBridgeProbe::failNextSubmit(bridge);
				bridge.updateEntityLightCaches(cam, streamSettings(), 1);
				CHECK(bridge.pendingLightJobs() == 0,
					  "486 light-rollback: pendingLightJobs rolled back to 0");
				CHECK(!origin->isInTransit(),
					  "486 light-rollback: chunk inTransit lease released");
				CHECK(origin->lightHalo() == nullptr,
					  "486 light-rollback: chunk lightHalo detached");
				CHECK(RenderBridgeProbe::activeHaloCount(bridge) == halosBefore,
					  "486 light-rollback: borrowed halo returned to pool");
			}
		}

		// 6c. Stale Generated / Unloaded lifecycle events are ignored by generation guard.
		{
			TerrainGenerator gen(486);
			ThreadPool tp(2);
			ChunkPool pool(256);
			VoxelWorld world(&gen, &tp);
			RenderWorldBridge bridge(&world, &tp, &pool);
			populate(bridge, {0.f, 100.f, 0.f});
			meshAll(bridge, {0.f, 100.f, 0.f});
			Chunk *origin = bridge.getChunk({0, 0, 0});
			CHECK(origin != nullptr && origin->getState() == ChunkState::MESHED,
				  "486 stale-events: origin meshed");
			if (origin)
			{
				const uint64_t staleGen = origin->boundGeneration() + 999u;
				WorldEvent staleUnloaded{};
				staleUnloaded.kind = WorldEventKind::Unloaded;
				staleUnloaded.coord = {0, 0, 0};
				staleUnloaded.generation = staleGen;
				RenderBridgeProbe::dispatchUnloadedEvent(bridge, staleUnloaded);
				CHECK(bridge.getChunk({0, 0, 0}) == origin,
					  "486 stale-events: stale Unloaded does not evict newer incarnation");

				origin->takeDirtySections();
				WorldEvent staleGenEvent{};
				staleGenEvent.kind = WorldEventKind::Generated;
				staleGenEvent.coord = {0, 0, 0};
				staleGenEvent.generation = staleGen;
				RenderBridgeProbe::dispatchGeneratedEvent(bridge, staleGenEvent);
				CHECK(origin->dirtySections() == 0,
					  "486 stale-events: stale Generated does not dirty newer incarnation");
			}
		}

		// 6d. Event-queue overflow (>16,384 events) with unload/recycle/reload
		// triggers projection rebuild from authoritative VoxelWorld snapshot.
		{
			TerrainGenerator gen(486);
			ThreadPool tp(2);
			ChunkPool pool(256);
			VoxelWorld world(&gen, &tp);
			RenderWorldBridge bridge(&world, &tp, &pool);
			populate(bridge, {0.f, 100.f, 0.f});
			CHECK(bridge.projectionRebuildCount() == 0,
				  "486 overflow: zero rebuilds before overflow");

			// Retire/unload and reload a chunk directly on the world, then
			// overflow the 16,384-event buffer so the Unloaded/Loaded events
			// are dropped before the bridge ever drains them.
			WorldChunk *origRec = world.getChunk({0, 0, 0});
			const uint64_t origGen = origRec ? origRec->generation() : 0;
			WorldStreamSettings farWs;
			farWs.minRenderDistance = 32;
			farWs.maxRenderDistance = 64;
			// Move far away so {0,0,0} unloads, then return so it reloads with a new generation.
			for (int step = 0; step < 65; ++step)
				world.updateStreaming({1024.f, 100.f, 1024.f}, {0.f, 1.f}, farWs);
			world.processChunkLoading(64);
			for (int step = 0; step < 65; ++step)
				world.updateStreaming({0.f, 100.f, 0.f}, {0.f, 1.f}, farWs);
			world.processChunkLoading(64);
			world.generatePendingVoxels({0.f, 100.f, 0.f}, 64.f * 64.f, 64);
			while (world.pendingGenJobs() > 0)
			{
				std::this_thread::sleep_for(std::chrono::milliseconds(1));
				world.pump();
			}
			world.pump();
			const glm::vec3 editPos(8.5f, 200.5f, 8.5f);
			for (int i = 0; i < 17000; ++i)
			{
				if ((i & 1) == 0)
					world.placeVoxel(editPos, STONE);
				else
					world.deleteVoxel(editPos);
			}
			CHECK(world.droppedEventCount() > 0,
				  "486 overflow: world event buffer overflowed and recorded drops");

			// Draining on the bridge must detect the drop and rebuild projection.
			bridge.publishReplicaChanges();
			CHECK(bridge.projectionRebuildCount() == 1,
				  "486 overflow: bridge rebuilt projection from authoritative snapshot");
			CHECK(RenderBridgeProbe::renderHandleCount(bridge) == world.chunkCount(),
				  "486 overflow: rebuilt handle count matches authoritative world");
			Chunk *origin = bridge.getChunk({0, 0, 0});
			WorldChunk *rec = world.getChunk({0, 0, 0});
			CHECK(origin != nullptr && rec != nullptr &&
				      origin->worldChunk() == rec &&
				      origin->boundGeneration() == rec->generation() &&
				      rec->generation() != origGen,
				  "486 overflow: rebuilt handle matches recycled record and new generation");
		}
	}

	// --- 7. Issue #489: bridge sampling rejects NaN/Inf/out-of-envelope coords -
	{
		TerrainGenerator gen(489);
		ThreadPool tp(1);
		ChunkPool pool(64);
		VoxelWorld world(&gen, &tp);
		RenderWorldBridge bridge(&world, &tp, &pool);

		const float nan = std::numeric_limits<float>::quiet_NaN();
		const float pinf = std::numeric_limits<float>::infinity();
		const float ninf = -std::numeric_limits<float>::infinity();
		const float huge = 1e20f;
		const glm::vec3 badPositions[] = {
			{nan, 64.f, 0.f}, {0.f, nan, 0.f}, {0.f, 64.f, pinf},
			{ninf, 64.f, 0.f}, {huge, 64.f, -huge}, {0.f, huge, 0.f}};
		const glm::vec4 envFallback = atmosphere::environment(BIOME_PLAINS, 64);
		for (const glm::vec3 &p : badPositions)
		{
			const auto l = bridge.sampleSmoothedLight(p);
			CHECK(l.skylight == 1.0f && l.blockRgb == glm::vec3(0.0f),
				  "489 sampleSmoothedLight returns neutral fallback on invalid pos");
			const auto wg = bridge.sampleWaterGrid(p);
			CHECK(wg[0] == glm::vec4(0.0f) && wg[144] == glm::vec4(0.0f),
				  "489 sampleWaterGrid returns zero grid on invalid pos");
			const auto env = bridge.sampleEnvironment(p);
			CHECK(env == envFallback,
				  "489 sampleEnvironment returns neutral fallback on invalid pos");
		}
	}

	// --- 8. Issue #603: continuous unloading keeps reclaiming render handles --
	{
		TerrainGenerator gen(603);
		ThreadPool tp(2);
		ChunkPool pool(256);
		VoxelWorld world(&gen, &tp);
		RenderWorldBridge bridge(&world, &tp, &pool);
		populate(bridge, {0.f, 100.f, 0.f});
		std::vector<glm::ivec3> coords;
		for (const WorldChunk *record : world.activeChunksSnapshot())
			coords.push_back(record->coord());
		constexpr size_t kFrames = 24;
		CHECK(coords.size() > kFrames, "603: enough chunks to unload one per frame");
		coords.resize(std::min(coords.size(), kFrames));

		const size_t acquiredBefore = pool.acquiredCount();
		size_t peak = 0;
		for (size_t frame = 0; frame < coords.size(); ++frame)
		{
			// Same order as Engine::tickStreaming: release pass, then unload.
			bridge.processDeferredReleases();
			CHECK(RenderBridgeProbe::unloadOne(bridge, coords[frame]) == 1, "603: chunk unloaded");
			bridge.publishReplicaChanges(); // drains the world events
			peak = std::max(peak, bridge.deferredReleaseCount());
			if (frame < kDeferredReleaseFrames)
				CHECK(pool.acquiredCount() == acquiredBefore, "603: no handle recycled before its delay");
		}
		CHECK(peak == kDeferredReleaseFrames, "603: deferred count bounded by delay * unload rate");
		CHECK(pool.acquiredCount() == acquiredBefore - coords.size() + kDeferredReleaseFrames,
			  "603: handles return to the pool while unloading continues");
		for (uint64_t i = 0; i < kDeferredReleaseFrames; ++i)
			bridge.processDeferredReleases();
		CHECK(bridge.deferredReleaseCount() == 0, "603: queue drains once unloading stops");
	}

	// --- LOD meshes settle: a chunk generated beyond the LOD distance is built
	//     once, then leaves the mesh queue. Rebuilding it forever would keep the
	//     dispatch budget from every farther chunk.
	{
		TerrainGenerator gen(612);
		ThreadPool tp(2);
		ChunkPool pool(256);
		VoxelWorld world(&gen, &tp);
		RenderWorldBridge bridge(&world, &tp, &pool);
		const glm::vec3 center(0.f, 100.f, 0.f);
		populate(bridge, center);
		const Camera cam(center);
		RenderSettings lodSettings = streamSettings();
		lodSettings.minRenderDistance = 16; // LOD beyond 32 blocks

		const auto records = world.activeChunksSnapshot();
		// A small budget, as in the game: chunks that never settle would use it up.
		constexpr int kBudget = 4;
		for (size_t frame = 0; frame < records.size() / kBudget + 2; ++frame)
		{
			bridge.meshPendingChunks(cam, lodSettings, kBudget);
			drainBridge(bridge);
		}
		size_t meshed = 0, lod = 0;
		for (const WorldChunk *record : records)
		{
			Chunk *chunk = bridge.getChunk(record->coord());
			if (!chunk || chunk->getState() != ChunkState::MESHED)
				continue;
			++meshed;
			lod += chunk->isLODMesh();
		}
		CHECK(lod > size_t(kBudget) && lod < records.size(), "lod settle: near and LOD chunks are both present");
		CHECK(meshed == records.size(), "lod settle: every resident chunk is meshed");

		const uint64_t dispatched = bridge.meshJobsDispatched();
		bridge.meshPendingChunks(cam, lodSettings, 64);
		drainBridge(bridge);
		CHECK(bridge.meshJobsDispatched() == dispatched, "lod settle: a still camera dispatches no more mesh jobs");

		// Once inside the LOD distance, here by raising it to 64 blocks, the
		// whole chunk is rebuilt at full quality.
		Chunk *promoted = bridge.getChunk({3, 0, 0});
		CHECK(promoted && promoted->isLODMesh(), "lod settle: chunk starts as LOD");
		meshAll(bridge, center);
		CHECK(promoted && promoted->getState() == ChunkState::MESHED && !promoted->isLODMesh() &&
				  RenderBridgeProbe::pendingSectionsBuilt(promoted) == kAllSectionMask,
			  "lod settle: promotion rebuilds every section");
	}

	// --- LOD in-flight invalidation survives publication: a light mark that
	//     lands while a LOD build owns the chunk must still re-arm it at
	//     completion (the mask survives an in-flight build), never be wiped
	//     at publish. Regression for the PR #630 review P2.
	{
		TerrainGenerator gen(613);
		ThreadPool tp(2);
		ChunkPool pool(256);
		VoxelWorld world(&gen, &tp);
		RenderWorldBridge bridge(&world, &tp, &pool);
		const glm::vec3 center(0.f, 100.f, 0.f);
		populate(bridge, center);
		const Camera cam(center);
		RenderSettings lodSettings = streamSettings();
		lodSettings.minRenderDistance = 16; // LOD beyond 32 blocks

		// Settle every resident chunk first: all MESHED, far ones LOD, every
		// dirty mask consumed at dispatch.
		const auto records = world.activeChunksSnapshot();
		for (size_t frame = 0; frame < records.size() / 64 + 4; ++frame)
		{
			bridge.meshPendingChunks(cam, lodSettings, 64);
			drainBridge(bridge);
		}
		Chunk *far = bridge.getChunk({3, 0, 0});
		CHECK(far && far->getState() == ChunkState::MESHED && far->isLODMesh() &&
				  far->dirtySections() == 0,
			  "lod inflight: far chunk settled as a clean LOD mesh");
		CHECK(bridge.getChunk({2, 0, 0}) != nullptr,
			  "lod inflight: west neighbor resident");

		// Re-queue the far chunk (any prior invalidation does this through
		// markLightSectionsDirty; poked directly here to keep the test
		// focused) and dispatch its LOD rebuild.
		far->markSectionsDirty(kAllSectionMask);
		far->setState(ChunkState::GENERATED);
		const uint64_t dispatched = bridge.meshJobsDispatched();
		bridge.meshPendingChunks(cam, lodSettings, 64);
		CHECK(bridge.meshJobsDispatched() == dispatched + 1,
			  "lod inflight: exactly the re-queued chunk dispatches");
		CHECK(far->isInTransit() && far->dirtySections() == 0,
			  "lod inflight: LOD dispatch consumed the dirty mask");

		// The P2 scenario: a neighbor unload lands while the LOD build is in
		// flight. onWorldUnloaded marks every resident neighbor
		// kAllSectionMask, and markLightSectionsDirty only marks the mask of
		// an in-transit chunk (no state change). publishReplicaChanges drains
		// the Unloaded event without running processFinishedJobs, so the mark
		// deterministically lands before publication.
		CHECK(RenderBridgeProbe::unloadOne(bridge, {2, 0, 0}) == 1,
			  "lod inflight: neighbor unloaded");
		bridge.publishReplicaChanges();
		CHECK(far->isInTransit() && far->dirtySections() == kAllSectionMask,
			  "lod inflight: in-flight invalidation marked the mask");

		// Publication must not wipe the mark: the completion re-arm puts the
		// chunk back in the mesh queue.
		drainBridge(bridge);
		CHECK(far->getState() == ChunkState::GENERATED &&
				  far->dirtySections() == kAllSectionMask,
			  "lod inflight: completion re-armed the invalidated chunk");

		// The re-armed chunk (and the other neighbors the unload invalidated)
		// rebuild once and settle: no requeue loop, no budget famine.
		for (size_t frame = 0; frame < records.size() + 4; ++frame)
		{
			const uint64_t before = bridge.meshJobsDispatched();
			bridge.meshPendingChunks(cam, lodSettings, 64);
			drainBridge(bridge);
			if (bridge.meshJobsDispatched() == before)
				break;
		}
		CHECK(far->getState() == ChunkState::MESHED && far->dirtySections() == 0,
			  "lod inflight: re-armed chunk rebuilt and settled");
		const uint64_t settled = bridge.meshJobsDispatched();
		bridge.meshPendingChunks(cam, lodSettings, 64);
		drainBridge(bridge);
		CHECK(bridge.meshJobsDispatched() == settled,
			  "lod inflight: a still camera dispatches no more mesh jobs");
	}

	if (testmain::fails != 0)
	{
		std::cerr << testmain::fails << " check(s) failed (" << testmain::checks << " run)\n";
		return 1;
	}
	std::cout << "PASS: render bridge boundary (" << testmain::checks << " checks)" << std::endl;
	return 0;
}
