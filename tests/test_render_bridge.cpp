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
#include <Chunk/Chunk.hpp>
#include <Chunk/ChunkPool.hpp>
#include <Chunk/ChunkMeshResult.hpp>
#include <Chunk/TerrainGenerator.hpp>
#include <World/VoxelWorld.hpp>
#include <World/WorldCollisionView.hpp>
#include <Camera/Camera.hpp>
#include <Engine/Profiler.hpp>
#include <Core/ThreadPool.hpp>

#include <chrono>
#include <cstdio>
#include <iostream>
#include <algorithm>
#include <memory>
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

int main()
{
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
		record->biomeTypes.fill(BIOME_FROZEN_OCEAN);
		record->drainageSamples.fill({127, 0, true});
		CHECK(bridge.sampleWaterGrid(eye) == RenderWorldBridge::WaterGrid{} &&
			  glm::length(bridge.sampleEnvironment(eye) - neutral) < 0.0001f,
			  "absent heights suppress stale ocean, ice, flow and basin metadata");
		record->heightMap.fill(64);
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
			westChunk->drainageSamples[1] = {-127, 0, false};
			westChunk->biomeTypes[8] = BIOME_FROZEN_RIVER;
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
			westChunk->drainageSamples[1] = {0, 0, true};
			westChunk->biomeTypes[8] = BIOME_SWAMP;
			CHECK(bridge.sampleWaterGrid({-8, 64, 0})[144] == glm::vec4(0, 0, -1, -1),
				  "basin and marsh weights");
			westChunk->drainageSamples[1] = {};
			westChunk->biomeTypes[8] = BIOME_PLAINS;
			CHECK(bridge.sampleWaterGrid({-8, 64, 0})[144] == glm::vec4(0.f), "legacy water");
		}
		// Put a sharp climate boundary on the negative/positive chunk seam.
		// All generation workers have drained and no mesh jobs are running.
		for (int z = -2; z <= 2; ++z)
			for (int x = -2; x <= 2; ++x)
				if (auto *chunk = world.getChunk({x, 0, z}))
					chunk->biomeTypes.fill(x < 0 ? BIOME_GLACIER : BIOME_DESERT);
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

	if (testmain::fails != 0)
	{
		std::cerr << testmain::fails << " check(s) failed (" << testmain::checks << " run)\n";
		return 1;
	}
	std::cout << "PASS: render bridge boundary (" << testmain::checks << " checks)" << std::endl;
	return 0;
}
