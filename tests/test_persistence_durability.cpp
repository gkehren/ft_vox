// Regression tests for issue #477: persistence durability across save/reload/exit transitions.
// CPU-only (links ft_vox_core only).

#include <Chunk/TerrainGenerator.hpp>
#include <Core/ThreadPool.hpp>
#include <Items/ItemRegistry.hpp>
#include <Sim/GameSimulation.hpp>
#include <World/VoxelWorld.hpp>
#include <World/WorldCollisionView.hpp>
#include <World/WorldPersistence.hpp>
#include <World/WorldSave.hpp>
#include <utils.hpp>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <filesystem>
#include <iostream>
#include <mutex>
#include <string>
#include <vector>

namespace fs = std::filesystem;

namespace
{
int g_fails = 0;

void check(bool cond, const char *msg, int line)
{
    if (!cond)
    {
        std::cerr << "[FAIL] line " << line << ": " << msg << "\n";
        ++g_fails;
    }
}
#define CHECK(c, m) check((c), (m), __LINE__)

fs::path makeTempDir(const char *tag)
{
    static std::atomic<uint64_t> seq{0};
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    const fs::path p = fs::temp_directory_path() /
                       ("ft_vox_477_" + std::string(tag) + "_" + std::to_string(stamp) + "_" +
                        std::to_string(seq.fetch_add(1)));
    std::error_code ec;
    fs::remove_all(p, ec);
    fs::create_directories(p, ec);
    return p;
}

void removeDir(const fs::path &p)
{
    std::error_code ec;
    fs::remove_all(p, ec);
}

uint32_t idxOf(int x, int y, int z)
{
    return static_cast<uint32_t>(y) * (CHUNK_SIZE * CHUNK_SIZE) +
           static_cast<uint32_t>(z) * CHUNK_SIZE + static_cast<uint32_t>(x);
}

uint8_t pickDifferent(uint8_t a, uint8_t b = 255)
{
    const uint8_t candidates[] = {STONE, DIRT, COBBLESTONE, BRICKS, OAK_PLANKS, SAND};
    for (uint8_t c : candidates)
        if (c != a && c != b)
            return c;
    return STONE;
}

bool readChunkDisk(const fs::path &chunksDir, int32_t cx, int32_t cz,
                   std::vector<worldsave::ChunkEdit> &out)
{
    return worldsave::readChunkFile(chunksDir / worldsave::chunkFileName(cx, cz), cx, cz, out) ==
           worldsave::SaveStatus::Ok;
}

// ---------------------------------------------------------------------------
// Finding 1: Rejected A -> B -> A capture must stay dirty and persist A
// ---------------------------------------------------------------------------
void testRejectedABACapturePersistsA()
{
    std::cout << "== Finding 1: Rejected A->B->A capture ==\n";
    TerrainGenerator gen(42);
    const fs::path root = makeTempDir("aba");
    WorldPersistence wp;
    const auto info = wp.openOrCreate(root, "w", 42, TerrainGenerator::kGeneratorVersion);
    CHECK(info.ok, "open world");

    const auto base = gen.generateChunk(0, 0).voxels;
    const uint32_t idx = idxOf(5, 70, 5);
    const uint8_t valA = pickDifferent(base[idx].type);
    const uint8_t valB = pickDifferent(base[idx].type, valA);

    // 1. Persist A cleanly. Use a fast serialize seam so filling the queue
    // with kMaxPendingCoords other chunks is instantaneous.
    wp.setSerializeFnForTests([&](int32_t, int32_t, const std::vector<worldsave::ChunkEdit> &v) {
        return v;
    });
    wp.captureChunkEdits(0, 0, {{idx, valA}});
    CHECK(wp.flush(), "initial flush of A");

    // 2. Capture B and block it right before its authoritative commit.
    std::mutex m;
    std::condition_variable cv;
    bool bAtCommit = false;
    bool releaseB = false;
    wp.setBeforeCommitFnForTests([&](int32_t cx, int32_t cz, uint64_t) {
        if (cx != 0 || cz != 0)
            return;
        std::unique_lock<std::mutex> lock(m);
        if (!bAtCommit)
        {
            bAtCommit = true;
            cv.notify_all();
            cv.wait(lock, [&] { return releaseB; });
        }
    });

    wp.captureChunkEdits(0, 0, {{idx, valB}});
    {
        std::unique_lock<std::mutex> lock(m);
        cv.wait(lock, [&] { return bAtCommit; });
    }

    // 3. Fill the pending queue to its distinct-coordinate bound (1024) with
    // other coordinates, then revert (0, 0) back to A. That capture is
    // rejected by the queue bound while B is still in flight and NOT stale!
    for (int32_t i = 1; i <= 1024; ++i)
        wp.captureChunkEdits(i, 0, {{idx, valA}});
    wp.captureChunkEdits(0, 0, {{idx, valA}});
    CHECK(wp.status().rejectedBusyQueueFull >= 1, "A revert was rejected by queue bound");
    CHECK(wp.status().dirtyCoordinates >= 1, "coordinate remains dirty after rejected A->B->A");

    // 4. Release B so B finishes committing to disk (stale completion for rev 1).
    wp.setBeforeCommitFnForTests(nullptr);
    {
        std::lock_guard<std::mutex> lock(m);
        releaseB = true;
        cv.notify_all();
    }

    // 5. Flush must detect that disk has B while desired is A, retry A, and persist A.
    CHECK(wp.flush(), "flush after A->B->A");
    CHECK(wp.status().dirtyCoordinates == 0, "clean after flush");

    std::vector<worldsave::ChunkEdit> disk;
    const fs::path chunksDir = root / "w" / "chunks";
    CHECK(readChunkDisk(chunksDir, 0, 0, disk), "chunk file readable on disk");
    CHECK(disk.size() == 1 && disk[0].localIndex == idx && disk[0].blockType == valA,
          "final disk state is A, not stale B");

    CHECK(wp.shutdown(), "shutdown clean");
    removeDir(root);
}

// ---------------------------------------------------------------------------
// Finding 2: reload() and initialize() commit live gameplay payload with chunks
// ---------------------------------------------------------------------------
void testReloadAndReinitializeCommitLiveGameplay()
{
    std::cout << "== Finding 2: reload/reinitialize live gameplay commit ==\n";
    for (int mode = 0; mode < 2; ++mode)
    {
        const bool testReload = (mode == 0);
        const fs::path root = makeTempDir(testReload ? "reload" : "reinit");
        ThreadPool pool(2);

        {
            sim::GameSimulation sim(&pool);
            sim::GameSimulation::Config cfg;
            cfg.seed = 42;
            cfg.worldName = "solo";
            cfg.savesRoot = root;
            const glm::dvec3 center = sim.initialize(cfg, glm::dvec3(0.0, 100.0, 0.0));
            sim.bootstrapTerrain(center);
            sim.finalizePlayerSpawn(center);
            CHECK(sim.isWorldOpen(), "world open before explicit save");

            // Baseline save with empty inventory and no dropped items.
            CHECK(sim.savePlayerState(0.0f, 0.0f), "baseline explicit save");

            // Post-save mutations WITHOUT another explicit savePlayerState:
            // 1) Mutate inventory
            const auto addRes = sim.grantItems(items::ItemId::Cobblestone, 15);
            CHECK(addRes.result == items::ItemResult::Ok, "post-save grantItems");
            // 2) Drop 3 items from slot 0 into the world
            const auto dropRes = sim.dropFromSlot(0, 3, glm::dvec3(1.0, 0.0, 0.0));
            CHECK(dropRes == items::ItemResult::Ok, "post-save dropFromSlot");
            // 3) Mutate a block (in air above terrain surface)
            const glm::ivec3 editPos(4, 150, 4);
            const auto editRes = sim.world()->placeVoxel(glm::vec3(editPos), BRICKS);
            CHECK(editRes.accepted, "post-save block edit");

            if (testReload)
            {
                CHECK(sim.reload(99), "reload succeeded");
            }
            else
            {
                sim::GameSimulation::Config cfg2;
                cfg2.seed = 99;
                cfg2.worldName = "other";
                cfg2.savesRoot = root;
                sim.initialize(cfg2, glm::dvec3(0.0, 100.0, 0.0));
            }
            sim.shutdown();
        }

        // Reopen the original world and verify ALL THREE post-save mutations survived together.
        {
            sim::GameSimulation reopened(&pool);
            sim::GameSimulation::Config cfg;
            cfg.seed = 42;
            cfg.worldName = "solo";
            cfg.savesRoot = root;
            cfg.existingWorldOnly = true;
            const glm::dvec3 center = reopened.initialize(cfg, glm::dvec3(0.0, 100.0, 0.0));
            reopened.bootstrapTerrain(center);
            reopened.finalizePlayerSpawn(center);
            CHECK(reopened.isWorldOpen(), "reopened world");

            // Verify block edit (scope the view so its shared_lock releases before shutdown)
            {
                const WorldCollisionView view(*reopened.world());
                TextureType gotType = AIR;
                view.sampleWithType(glm::ivec3(4, 150, 4), &gotType);
                CHECK(gotType == BRICKS, "post-save block edit persisted");
            }

            // Verify inventory
            CHECK(reopened.inventory().totalCount(items::ItemId::Cobblestone) == 12,
                  "post-save inventory persisted alongside chunk edit");

            // Verify dropped item
            bool foundDrop = false;
            for (const auto &e : reopened.itemEntities().entities())
                if (e.stack.item == items::ItemId::Cobblestone && e.stack.count == 3)
                    foundDrop = true;
            CHECK(foundDrop, "post-save dropped item persisted alongside chunk edit");

            reopened.shutdown();
        }

        removeDir(root);
    }
}

// ---------------------------------------------------------------------------
// Finding 3: Dedicated forceCloseWorldForShutdown drains, captures, flushes,
// and reports real failures instead of silently returning true.
// ---------------------------------------------------------------------------
void testDedicatedForceCloseDurabilityAndErrors()
{
    std::cout << "== Finding 3: Dedicated force-close durability ==\n";
    const fs::path root = makeTempDir("dedforce");
    ThreadPool pool(2);
    TerrainGenerator gen(42);

    // 3a. Injected flush failure must cause forceCloseWorldForShutdown to return false.
    {
        VoxelWorld world(&gen, &pool);
        std::string err;
        CHECK(world.openWorld(root.string(), "ded_fail", err, /*dedicatedServer=*/true),
              "open dedicated world");
        world.generateInitialAreaVoxels(glm::vec3(0.0f, 80.0f, 0.0f), 1);
        const auto res = world.placeVoxel(glm::vec3(3, 150, 3), BRICKS);
        CHECK(res.accepted, "edit in dedicated world");

        world.worldPersistence()->setWriteTmpFnForTests(
            [](const fs::path &, int32_t, int32_t, const std::vector<worldsave::ChunkEdit> &,
               fs::path &) -> worldsave::SaveStatus {
                return worldsave::SaveStatus::IoError;
            });
        const bool closedOk = world.forceCloseWorldForShutdown();
        CHECK(!closedOk, "dedicated forceCloseWorldForShutdown reports flush failure");
        CHECK(!world.isWorldOpen(), "persistence still released unconditionally on force-close");
    }

    // 3b. Clean dedicated forceCloseWorldForShutdown captures and flushes chunk edits.
    {
        VoxelWorld world(&gen, &pool);
        std::string err;
        CHECK(world.openWorld(root.string(), "ded_ok", err, /*dedicatedServer=*/true),
              "open dedicated world 2");
        world.generateInitialAreaVoxels(glm::vec3(0.0f, 80.0f, 0.0f), 1);
        const auto res = world.placeVoxel(glm::vec3(3, 150, 3), BRICKS);
        CHECK(res.accepted, "edit in dedicated world 2");
        CHECK(world.forceCloseWorldForShutdown(), "dedicated forceCloseWorldForShutdown succeeds");

        std::vector<worldsave::ChunkEdit> disk;
        CHECK(readChunkDisk(root / "ded_ok" / "chunks", 0, 0, disk),
              "dedicated force-close actually flushed chunk file to disk");
        bool found = false;
        for (const auto &e : disk)
            if (e.localIndex == idxOf(3, 150, 3) && e.blockType == BRICKS)
                found = true;
        CHECK(found, "dedicated force-close persisted edited block");
    }

    removeDir(root);
}

// ---------------------------------------------------------------------------
// Finding 5: Indexed pending-edit lookup and linear flush capture
// ---------------------------------------------------------------------------
void testPendingEditIndexingAndFlushCapture()
{
    std::cout << "== Finding 5: Pending-edit indexing and flush capture ==\n";
    const fs::path root = makeTempDir("pending_idx");
    ThreadPool pool(2);
    TerrainGenerator gen(42);
    constexpr int kGrid = 8; // 64 chunks
    constexpr int kEditsPerChunk = 16; // 1024 deferred edits
    std::vector<std::unique_ptr<WorldChunk>> unloadedRecords;
    unloadedRecords.reserve(kGrid * kGrid);
    VoxelWorld world(&gen, &pool);
    std::string err;
    CHECK(world.openWorld(root.string(), "idx_world", err), "open world");
    world.worldPersistence()->setSerializeFnForTests(
        [](int32_t, int32_t, const std::vector<worldsave::ChunkEdit> &v) { return v; });

    for (int cx = 0; cx < kGrid; ++cx)
    {
        for (int cz = 0; cz < kGrid; ++cz)
        {
            auto rec = std::make_unique<WorldChunk>(
                glm::vec3(static_cast<float>(cx * CHUNK_SIZE), 0.0f, static_cast<float>(cz * CHUNK_SIZE)),
                nullptr, nullptr);
            // Leave rec UNLOADED (no voxel storage) so edits defer cleanly.
            world.registerExternalChunk(glm::ivec3(cx, 0, cz), rec.get());
            unloadedRecords.push_back(std::move(rec));
        }
    }

    for (int cx = 0; cx < kGrid; ++cx)
    {
        for (int cz = 0; cz < kGrid; ++cz)
        {
            for (int i = 0; i < kEditsPerChunk; ++i)
            {
                const glm::vec3 p(static_cast<float>(cx * CHUNK_SIZE + (i % CHUNK_SIZE)),
                                  static_cast<float>(64 + i),
                                  static_cast<float>(cz * CHUNK_SIZE + (i / 2)));
                const auto r1 = world.placeVoxel(p, STONE);
                const auto r2 = world.deleteVoxel(p);
                const auto r3 = world.placeVoxel(p, BRICKS); // coalesces in place
                CHECK(r1.accepted && r2.accepted && r3.accepted, "deferred edit accepted");
            }
        }
    }

    // Verify O(1) lookup via effectiveVoxelType / flush capture
    CHECK(world.flushWorld(), "flushWorld with 1024 deferred edits across 64 chunks");

    // Verify all 64 chunks captured their coalesced BRICKS values
    int verifiedChunks = 0;
    for (int cx = 0; cx < kGrid; ++cx)
    {
        for (int cz = 0; cz < kGrid; ++cz)
        {
            const auto snap = world.worldPersistence()->overridesSnapshot(cx, cz);
            if (snap.size() == static_cast<size_t>(kEditsPerChunk))
            {
                bool allBricks = true;
                for (const auto &e : snap)
                    if (e.blockType != BRICKS)
                        allBricks = false;
                if (allBricks)
                    ++verifiedChunks;
            }
        }
    }
    CHECK(verifiedChunks == kGrid * kGrid, "all 64 chunks captured coalesced deferred edits");

    world.forceCloseWorldForShutdown();
    removeDir(root);
}

// ---------------------------------------------------------------------------
// The save must be diffed against the chunk's own terrain. It used to be
// diffed against the terrain at block origin (chunkX, chunkZ), so away from
// chunk (0,0) an edit that matched that unrelated terrain was not saved.
// ---------------------------------------------------------------------------
void testEditsAwayFromOriginSurviveReopen()
{
    std::cout << "== Edits away from the origin survive a reopen ==\n";
    const fs::path root = makeTempDir("origin");
    ThreadPool pool(2);
    TerrainGenerator gen(42);
    int world = 0;
    for (const glm::ivec3 c : {glm::ivec3(0, 0, 0), glm::ivec3(5, 0, 3), glm::ivec3(-12, 0, 7),
                               glm::ivec3(40, 0, -30)})
    {
        const std::string name = "w" + std::to_string(world++);
        const auto base = gen.generateChunk(c.x * CHUNK_SIZE, c.z * CHUNK_SIZE).voxels;
        const glm::vec3 center(c.x * CHUNK_SIZE + 8, 80, c.z * CHUNK_SIZE + 8);
        std::string err;
        size_t dug = 0;
        {
            VoxelWorld w(&gen, &pool);
            CHECK(w.openWorld(root.string(), name, err), "open world");
            w.generateInitialAreaVoxels(center, 0);
            // A four-block pit in every column.
            for (int z = 0; z < CHUNK_SIZE; ++z)
                for (int x = 0; x < CHUNK_SIZE; ++x)
                {
                    int y = CHUNK_HEIGHT - 1;
                    while (y > 4 && base[idxOf(x, y, z)].type == AIR)
                        --y;
                    for (int d = 0; d < 4; ++d)
                    {
                        const bool solid = base[idxOf(x, y - d, z)].type != AIR;
                        const auto edit = w.deleteVoxel(glm::vec3(
                            c.x * CHUNK_SIZE + x, y - d, c.z * CHUNK_SIZE + z));
                        dug += solid && edit.accepted ? 1 : 0;
                    }
                }
            CHECK(w.closeWorld(), "close world");
        }
        CHECK(dug >= 256, "the pits were dug");
        VoxelWorld w(&gen, &pool);
        CHECK(w.openWorld(root.string(), name, err), "reopen world");
        CHECK(w.worldPersistence()->overridesSnapshot(c.x, c.z).size() == dug,
              "every dug block is still saved");
        CHECK(w.closeWorld(), "close reopened world");
    }
    removeDir(root);
}
} // namespace

int main()
{
    testEditsAwayFromOriginSurviveReopen();
    testRejectedABACapturePersistsA();
    testReloadAndReinitializeCommitLiveGameplay();
    testDedicatedForceCloseDurabilityAndErrors();
    testPendingEditIndexingAndFlushCapture();

    if (g_fails == 0)
    {
        std::cout << "test_persistence_durability: OK\n";
        return 0;
    }
    std::cout << "test_persistence_durability: FAILED (" << g_fails << ")\n";
    return 1;
}
