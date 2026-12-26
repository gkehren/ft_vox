// Release-mode regression tests for issue #480:
// runtime validation at public seams (items, mobs, blocks, status, telemetry).
// CPU-only (links ft_vox_core only).

#include <Core/ServerStatus.hpp>
#include <Core/WorkloadTelemetry.hpp>
#include <Entities/MobSystem.hpp>
#include <Items/ItemEntitySystem.hpp>
#include <Items/ItemRegistry.hpp>
#include <Physics/BlockPhysics.hpp>

#include <array>
#include <atomic>
#include <cmath>
#include <iostream>
#include <limits>
#include <thread>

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

struct DummyWorld : physics::VoxelCollisionWorld
{
    physics::Cell sample(glm::ivec3) const override { return {true, false, physics::Medium::Air}; }
};

void testItemEntitySeams()
{
    std::cout << "== Finding 1: ItemEntitySystem spawn & reserveIds ==\n";
    items::ItemEntitySystem sys;

    // Invalid reserveIds calls must fail without mutating state.
    CHECK(!sys.reserveIds(0, 1), "reserveIds(0, 1) rejected");
    CHECK(sys.idHighWater() == 0, "failed reserveIds(0, 1) did not mutate allocator");
    CHECK(sys.reserveIds(10, 100), "valid reserveIds(10, 100) accepted");
    CHECK(!sys.reserveIds(5, 100), "rewound reserveIds(5, 100) rejected");
    CHECK(!sys.reserveIds(50, 20), "inverted reserveIds(50, 20) rejected");
    CHECK(!sys.reserveIds(10, items::kMaxNextEntityId + 1),
          "limit above kMaxNextEntityId rejected");

    // Reset to a fresh system for spawn validation.
    sys.reset();
    const glm::dvec3 pos(0.0, 10.0, 0.0);
    const glm::dvec3 vel(0.0, 0.0, 0.0);

    // Unknown item, None, over-maxStack, and non-finite transforms must be rejected.
    CHECK(sys.spawn({static_cast<items::ItemId>(9999), 1}, pos, vel, 0) == 0,
          "unknown ItemId rejected");
    CHECK(sys.spawn({items::ItemId::None, 1}, pos, vel, 0) == 0,
          "ItemId::None with non-zero count rejected");
    const uint16_t stoneMax = items::maxStackOf(items::ItemId::Stone);
    CHECK(sys.spawn({items::ItemId::Stone, static_cast<uint16_t>(stoneMax + 1)}, pos, vel, 0) == 0,
          "count > maxStackOf rejected");
    const double nan = std::numeric_limits<double>::quiet_NaN();
    const double inf = std::numeric_limits<double>::infinity();
    CHECK(sys.spawn({items::ItemId::Stone, 1}, {nan, 0.0, 0.0}, vel, 0) == 0,
          "NaN position rejected");
    CHECK(sys.spawn({items::ItemId::Stone, 1}, pos, {0.0, inf, 0.0}, 0) == 0,
          "Inf velocity rejected");
    CHECK(sys.entities().empty(), "no invalid entities entered storage");

    // Fill to capacity and verify an invalid spawn does NOT despawn the oldest entity.
    const items::EntityId firstId = sys.spawn({items::ItemId::Stone, 1}, pos, vel, 0);
    CHECK(firstId == 1, "first valid entity id is 1");
    for (size_t i = 1; i < items::ItemEntitySettings::capacity; ++i)
        CHECK(sys.spawn({items::ItemId::Stone, 1}, pos, vel, 0) != 0, "fill to capacity");
    CHECK(sys.entities().size() == items::ItemEntitySettings::capacity, "at capacity");
    CHECK(sys.spawn({static_cast<items::ItemId>(9999), 1}, pos, vel, 0) == 0,
          "invalid spawn at full capacity rejected");
    CHECK(sys.entities().size() == items::ItemEntitySettings::capacity &&
              sys.entities().front().id == firstId,
          "oldest entity preserved when invalid spawn is rejected at capacity");
}

void testServerStatusRoster()
{
    std::cout << "== Finding 2: ServerStatus roster count ==\n";
    monitoring::TransportSample sample{};
    sample.count = 3;
    CHECK(sample.rosterCountValid(), "count=3 is valid");
    CHECK(sample.roster().size() == 3, "count=3 roster size is 3");

    sample.count = 256;
    CHECK(!sample.rosterCountValid(), "count=256 flagged invalid");
    CHECK(sample.roster().size() == monitoring::kMaxPlayers,
          "count=256 clamped defensively to kMaxPlayers");

    sample.count = 65535;
    CHECK(!sample.rosterCountValid(), "count=65535 flagged invalid");
    CHECK(sample.roster().size() == monitoring::kMaxPlayers,
          "count=65535 clamped defensively to kMaxPlayers");
}

void testWorkloadTelemetrySeams()
{
    std::cout << "== Findings 3 & 4: WorkloadTelemetry epoch & gauges ==\n";
    telemetry::Registry reg;
    if (!reg.enabled)
    {
        std::cout << "(telemetry disabled via env; skipping active checks)\n";
        return;
    }

    // Finding 3: epoch-safe event capture boundaries
    reg.beginCapture();
    const uint64_t epoch1 = reg.captureEpoch();
    reg.addForEpoch(epoch1, telemetry::UploadVertexBytes, 100);
    reg.beginCapture();
    const uint64_t epoch2 = reg.captureEpoch();
    CHECK(epoch2 > epoch1, "capture epoch advances on beginCapture");
    reg.addForEpoch(epoch1, telemetry::UploadVertexBytes, 999); // stale epoch must be dropped
    reg.addForEpoch(epoch2, telemetry::UploadVertexBytes, 42);
    {
        const auto live = reg.sampleLive();
        CHECK(live.events[telemetry::UploadVertexBytes] == 42,
              "stale-epoch event dropped, current-epoch event recorded");
    }

    // Concurrent add() + beginCapture() stress
    std::atomic<bool> stop{false};
    std::thread producer([&] {
        while (!stop.load(std::memory_order_relaxed))
            reg.add(telemetry::UploadChunks, 1);
    });
    for (int i = 0; i < 200; ++i)
        reg.beginCapture();
    stop.store(true, std::memory_order_relaxed);
    producer.join();

    // Finding 4: underflow clamp & GpuLiveBytes derived recomputation
    reg.beginCapture();
    reg.set(telemetry::GpuOpaqueVertex, 100);
    reg.set(telemetry::GpuWaterIndex, 50);
    CHECK(reg.sampleLive().current[telemetry::GpuLiveBytes] == 150,
          "set() recomputes derived GpuLiveBytes");

    reg.setBatch({{telemetry::GpuOpaqueVertex, 200}, {telemetry::GpuOpaqueIndex, 300}});
    CHECK(reg.sampleLive().current[telemetry::GpuLiveBytes] == 550,
          "setBatch() recomputes derived GpuLiveBytes");

    // Underflow in replace() must clamp to 0 + after, never wrap to UINT64_MAX.
    reg.replace(telemetry::GpuOpaqueVertex, 10000, 25);
    {
        const auto live = reg.sampleLive();
        CHECK(live.current[telemetry::GpuOpaqueVertex] == 25,
              "replace() clamps underflow instead of wrapping");
        CHECK(live.current[telemetry::GpuLiveBytes] == 375,
              "replace() recomputes GpuLiveBytes after clamped underflow");
    }

    // Underflow in replaceCpu() must clamp instead of wrapping.
    reg.set(telemetry::VoxelBytes, 10);
    const std::array<uint64_t, 1> before{9999};
    const std::array<uint64_t, 1> after{7};
    reg.replaceCpu(before, after);
    CHECK(reg.sampleLive().current[0] == 7,
          "replaceCpu() clamps underflow instead of wrapping");
}

void testBlockPhysicsInvalidIds()
{
    std::cout << "== Finding 5: BlockPhysics invalid block IDs ==\n";
    const auto neg = physics::blockCell(static_cast<TextureType>(-1));
    CHECK(!neg.available && !neg.solid, "negative TextureType is unavailable & non-solid");

    const auto cnt = physics::blockCell(TextureType::COUNT);
    CHECK(!cnt.available && !cnt.solid, "TextureType::COUNT is unavailable & non-solid");

    const auto pastAir = physics::blockCell(static_cast<TextureType>(static_cast<int>(AIR) + 1));
    CHECK(!pastAir.available && !pastAir.solid, "AIR + 1 is unavailable & non-solid");

    const auto u8max = physics::blockCell(static_cast<TextureType>(255));
    CHECK(!u8max.available && !u8max.solid, "255 is unavailable & non-solid");

    const auto stone = physics::blockCell(STONE);
    CHECK(stone.available && stone.solid && stone.medium == physics::Medium::Air,
          "STONE stays available solid");
    const auto air = physics::blockCell(AIR);
    CHECK(air.available && !air.solid && air.medium == physics::Medium::Air,
          "AIR stays available non-solid");
    const auto water = physics::blockCell(WATER);
    CHECK(water.available && !water.solid && water.medium == physics::Medium::Water,
          "WATER stays available Water medium");
}

void testMobTickValidation()
{
    std::cout << "== Finding 6: tickMob species & body validation ==\n";
    DummyWorld world;
    physics::QueryStats queries{};

    entities::Mob badSpecies{};
    badSpecies.species = static_cast<entities::MobSpecies>(255);
    badSpecies.body.position = {0.0, 10.0, 0.0};
    badSpecies.body.size = {0.9, 1.4, 0.9};
    badSpecies.walking = true;
    entities::tickMob(badSpecies, world, 1.0 / 60.0, {}, queries);
    CHECK(queries.cells == 0, "invalid species 255 rejected before any voxel query or OOB read");
    CHECK(badSpecies.age == 0.0, "invalid species 255 did not advance mob state");

    entities::Mob badBody{};
    badBody.species = entities::MobSpecies::Cow;
    badBody.body.position = {std::numeric_limits<double>::quiet_NaN(), 10.0, 0.0};
    badBody.body.size = {0.9, 1.4, 0.9};
    entities::tickMob(badBody, world, 1.0 / 60.0, {}, queries);
    CHECK(queries.cells == 0, "NaN mob position rejected before any voxel query");
}
} // namespace

int main()
{
    testItemEntitySeams();
    testServerStatusRoster();
    testWorkloadTelemetrySeams();
    testBlockPhysicsInvalidIds();
    testMobTickValidation();

    if (g_fails == 0)
    {
        std::cout << "test_public_seam_validation: OK\n";
        return 0;
    }
    std::cout << "test_public_seam_validation: FAILED (" << g_fails << ")\n";
    return 1;
}
