// Issue #476 regression tests: numeric input validation at simulation
// boundaries. Every check below pins a specific UB class fixed by the
// issue: float->int conversions of NaN/inf/out-of-range values, signed
// loop-counter overflow, negative-size allocations, and the double->uint64
// clamp that rounds to exactly 2^64 (review finding 1). CPU-only: links
// ONLY ft_vox_core (no SDL / Vulkan / ImGui / renderer).

#include <Sim/GameSimulation.hpp>
#include <Physics/VoxelCollision.hpp>
#include <Physics/PlayerController.hpp>
#include <World/VoxelWorld.hpp>
#include <World/WorldSave.hpp>
#include <Items/ItemEntitySystem.hpp>
#include <Items/ItemStack.hpp>
#include <Entities/MobSystem.hpp>
#include <Headless/SimDigest.hpp>
#include <Chunk/StreamHelpers.hpp>
#include <utils.hpp>

#include <cmath>
#include <cstring>
#include <limits>
#include <optional>
#include <string>
#include <vector>

#include "TestMain.hpp"

namespace
{

constexpr double kNaN = std::numeric_limits<double>::quiet_NaN();
constexpr double kInf = std::numeric_limits<double>::infinity();
constexpr float kNaNF = std::numeric_limits<float>::quiet_NaN();
constexpr float kInfF = std::numeric_limits<float>::infinity();

// 2^64 exactly: the first double outside uint64_t range. The largest double
// BELOW it is 0x1.fffffffffffffp63 = 2^64 - 2048 (double spacing at 2^63 is
// 2^11). static_cast<double>(UINT64_MAX) rounds UP to exactly 2^64, which is
// why a naive clamp-to-double(max) is UB (review finding 1).
constexpr double kTwoTo64 = 0x1p64;
constexpr double kLargestDoubleBelow2To64 = 0x1.fffffffffffffp63;

// ---------------------------------------------------------------------------
// Shared helpers in utils.hpp
// ---------------------------------------------------------------------------
void testSharedHelpers()
{
	int out = -1;
	// checkedFloorToInt: rejects NaN, inf, out-of-range
	CHECK(!checkedFloorToInt(kNaN, -100, 100, out), "floor(NaN) rejected");
	CHECK(!checkedFloorToInt(kInf, -100, 100, out), "floor(+inf) rejected");
	CHECK(!checkedFloorToInt(-kInf, -100, 100, out), "floor(-inf) rejected");
	CHECK(!checkedFloorToInt(1e30, -100, 100, out), "floor(1e30) out of range rejected");
	CHECK(checkedFloorToInt(42.7, -100, 100, out) && out == 42, "floor(42.7) == 42");
	CHECK(checkedFloorToInt(-42.7, -100, 100, out) && out == -43, "floor(-42.7) == -43");

	// checkedCeilToInt
	CHECK(!checkedCeilToInt(kNaN, -100, 100, out), "ceil(NaN) rejected");
	CHECK(checkedCeilToInt(42.2, -100, 100, out) && out == 43, "ceil(42.2) == 43");

	// checkedTruncToInt
	CHECK(!checkedTruncToInt(kNaN, -100, 100, out), "trunc(NaN) rejected");
	CHECK(checkedTruncToInt(42.9, -100, 100, out) && out == 42, "trunc(42.9) == 42");
	CHECK(checkedTruncToInt(-42.9, -100, 100, out) && out == -42, "trunc(-42.9) == -42");

	// isFiniteVec3 / isWithinWorldEnvelope (float overload, used by canPlaceVoxel)
	CHECK(!isFiniteVec3(glm::dvec3(kNaN, 0, 0)), "dvec3 NaN not finite");
	CHECK(isFiniteVec3(glm::dvec3(1, 2, 3)), "dvec3(1,2,3) finite");
	CHECK(isWithinWorldEnvelope(glm::vec3(0.f, 64.f, 0.f), 0.f, 256.f), "origin in envelope");
	CHECK(!isWithinWorldEnvelope(glm::vec3(kInfF, 64.f, 0.f), 0.f, 256.f), "inf X outside envelope");
	CHECK(!isWithinWorldEnvelope(glm::vec3(1e30f, 64.f, 0.f), 0.f, 256.f), "huge X outside envelope");
	CHECK(!isWithinWorldEnvelope(glm::vec3(kNaNF, 64.f, 0.f), 0.f, 256.f), "NaN X outside envelope");
	CHECK(!isWithinWorldEnvelope(glm::vec3(0.f, -1.f, 0.f), 0.f, 256.f), "negative Y outside envelope");
	CHECK(!isWithinWorldEnvelope(glm::vec3(0.f, 256.f, 0.f), 0.f, 256.f), "Y at max outside envelope");
}

// ---------------------------------------------------------------------------
// Review finding 1: double->uint64 conversions at the top of range.
// static_cast<double>(UINT64_MAX) == 2^64 exactly, so clamping to it before
// the cast still yields 2^64 -> UB. These pin the exact-boundary behavior.
// ---------------------------------------------------------------------------
void testUint64BoundaryConversions()
{
	uint64_t uout = 0;
	const uint64_t kU64Max = std::numeric_limits<uint64_t>::max();

	// checkedDoubleToUint64 with max == UINT64_MAX (the review's regression case)
	CHECK(!checkedDoubleToUint64(kTwoTo64, kU64Max, uout),
		  "checked u64(2^64) with max=UINT64_MAX rejected (was UB)");
	CHECK(!checkedDoubleToUint64(1e30, kU64Max, uout),
		  "checked u64(1e30) with max=UINT64_MAX rejected");
	CHECK(checkedDoubleToUint64(kLargestDoubleBelow2To64, kU64Max, uout) &&
		  uout == static_cast<uint64_t>(kLargestDoubleBelow2To64),
		  "checked u64(largest double < 2^64) with max=UINT64_MAX accepted");
	CHECK(!checkedDoubleToUint64(kNaN, kU64Max, uout), "checked u64(NaN) rejected");
	CHECK(!checkedDoubleToUint64(-1.0, kU64Max, uout), "checked u64(-1) rejected");
	CHECK(checkedDoubleToUint64(42.0, 1000, uout) && uout == 42, "checked u64(42) == 42");
	CHECK(!checkedDoubleToUint64(1001.0, 1000, uout), "checked u64(1001) > max 1000 rejected");

	// clampDoubleToUint64: saturates instead of rejecting, never UB
	CHECK(clampDoubleToUint64(kTwoTo64, kU64Max) == kU64Max,
		  "clamp u64(2^64) saturates to UINT64_MAX (was UB)");
	CHECK(clampDoubleToUint64(1e30, kU64Max) == kU64Max,
		  "clamp u64(1e30) saturates to UINT64_MAX");
	CHECK(clampDoubleToUint64(kInf, kU64Max) == kU64Max,
		  "clamp u64(+inf) saturates to UINT64_MAX");
	CHECK(clampDoubleToUint64(kLargestDoubleBelow2To64, kU64Max) ==
		  static_cast<uint64_t>(kLargestDoubleBelow2To64),
		  "clamp u64(largest double < 2^64) exact");
	CHECK(clampDoubleToUint64(42.9, kU64Max) == 42, "clamp u64(42.9) == 42 (truncates)");
	CHECK(clampDoubleToUint64(kNaN, kU64Max) == 0, "clamp u64(NaN) == 0");
	CHECK(clampDoubleToUint64(-5.0, kU64Max) == 0, "clamp u64(-5) == 0");
	CHECK(clampDoubleToUint64(0.0, kU64Max) == 0, "clamp u64(0) == 0");
	CHECK(clampDoubleToUint64(5000.0, 1000) == 1000, "clamp u64(5000) with max 1000 == 1000");
	CHECK(clampDoubleToUint64(999.9, 1000) == 999, "clamp u64(999.9) with max 1000 == 999");
}

// ---------------------------------------------------------------------------
// worldToChunkCoord with invalid input
// ---------------------------------------------------------------------------
void testWorldToChunkCoord()
{
	// NaN/inf/huge inputs must not UB; they map to chunk (0,0,0)
	const glm::ivec3 nanResult = worldToChunkCoord(glm::vec3(kNaNF, 0, kNaNF));
	CHECK(nanResult.x == 0 && nanResult.z == 0, "worldToChunkCoord(NaN) -> (0,0)");
	const glm::ivec3 infResult = worldToChunkCoord(glm::vec3(kInfF, 0, -kInfF));
	CHECK(infResult.x == 0 && infResult.z == 0, "worldToChunkCoord(inf) -> (0,0)");
	const glm::ivec3 hugeResult = worldToChunkCoord(glm::vec3(1e30f, 0, -1e30f));
	CHECK(hugeResult.x == 0 && hugeResult.z == 0, "worldToChunkCoord(1e30) -> (0,0)");
	// Normal values still work
	const glm::ivec3 normal = worldToChunkCoord(glm::vec3(35.5f, 0, -20.3f));
	CHECK(normal.x == 2 && normal.z == -2, "worldToChunkCoord(35.5, -20.3) -> (2,-2)");
	const glm::ivec3 negative = worldToChunkCoord(glm::vec3(-1.0f, 0, -17.0f));
	CHECK(negative.x == -1 && negative.z == -2, "worldToChunkCoord(-1, -17) -> (-1,-2)");
}

// ---------------------------------------------------------------------------
// Vertex::packPosition with invalid input
// ---------------------------------------------------------------------------
void testPackPosition()
{
	// NaN/inf inputs must not UB in lround; they clamp to 0
	const uint32_t nanPacked = Vertex::packPosition(glm::vec3(kNaNF, kNaNF, kNaNF));
	CHECK(nanPacked == 0, "packPosition(NaN) -> 0");
	const uint32_t infPacked = Vertex::packPosition(glm::vec3(kInfF, -kInfF, kInfF));
	CHECK(infPacked == 0, "packPosition(inf) -> 0");
	// Normal values still work
	const uint32_t normal = Vertex::packPosition(glm::vec3(1.0f, 2.0f, 3.0f));
	const glm::vec3 unpacked = Vertex::unpackPosition(normal);
	CHECK(std::abs(unpacked.x - 1.0f) < 0.01f &&
		  std::abs(unpacked.y - 2.0f) < 0.01f &&
		  std::abs(unpacked.z - 3.0f) < 0.01f,
		  "packPosition/unpackPosition round-trip");
}

// ---------------------------------------------------------------------------
// Collision entry points with invalid AABBs
// ---------------------------------------------------------------------------
class EmptyWorld final : public physics::VoxelCollisionWorld
{
public:
	physics::Cell sample(glm::ivec3) const override { return {true, false}; }
};

void testCollisionInvalidAabb()
{
	EmptyWorld world;
	physics::QueryStats stats;

	// NaN AABB
	physics::Aabb nanBox{glm::dvec3(kNaN, kNaN, kNaN), glm::dvec3(kNaN, kNaN, kNaN)};
	CHECK(!physics::isValidAabb(nanBox), "NaN AABB is invalid");
	CHECK(!physics::clear(world, nanBox, stats), "clear(NaN box) == false");
	CHECK(!physics::clearAndDry(world, nanBox, stats), "clearAndDry(NaN box) == false");
	const auto nanImmersion = physics::immersion(world, nanBox, stats);
	CHECK(nanImmersion.water == 0.0 && nanImmersion.lava == 0.0, "immersion(NaN box) == 0");
	const auto nanHit = physics::sweep(world, nanBox, {1, 0, 0}, stats);
	CHECK(!nanHit.hit, "sweep(NaN box) -> no hit");

	// Inf AABB
	physics::Aabb infBox{glm::dvec3(kInf, 0, 0), glm::dvec3(kInf, 1, 1)};
	CHECK(!physics::isValidAabb(infBox), "inf AABB is invalid");
	CHECK(!physics::clear(world, infBox, stats), "clear(inf box) == false");

	// Out-of-int-range AABB
	physics::Aabb hugeBox{glm::dvec3(1e30, 0, 0), glm::dvec3(1e30, 1, 1)};
	CHECK(!physics::isValidAabb(hugeBox), "huge AABB is invalid");

	// Valid AABB still works
	physics::Aabb validBox{glm::dvec3(0, 0, 0), glm::dvec3(1, 1, 1)};
	CHECK(physics::isValidAabb(validBox), "valid AABB is valid");
	CHECK(physics::clear(world, validBox, stats), "clear(valid box) == true");

	// recover() with NaN body position
	physics::Body body;
	body.position = glm::dvec3(kNaN, 0, 0);
	CHECK(!physics::recover(world, body, stats), "recover(NaN position) == false");

	// move() with NaN delta does not move the body
	physics::Body body2;
	body2.position = glm::dvec3(0, 64, 0);
	physics::move(world, body2, glm::dvec3(kNaN, 0, 0), stats);
	CHECK(body2.position == glm::dvec3(0, 64, 0), "move(NaN delta) does not move");

	// sweep() with NaN delta
	const auto nanDeltaHit = physics::sweep(world, validBox, glm::dvec3(kNaN, 0, 0), stats);
	CHECK(!nanDeltaHit.hit, "sweep(NaN delta) -> no hit");
}

// ---------------------------------------------------------------------------
// ItemEntitySystem with invalid spawn transforms and huge dt.
// 1e30 / (1/60) ~ 6e31 > 2^64: exercises the review-finding-1 clamp path.
// ---------------------------------------------------------------------------
void testItemEntitySystemValidation()
{
	items::ItemEntitySystem itemSys;
	EmptyWorld world;
	items::Inventory inventory;

	const items::ItemStack stack = items::makeStack(items::ItemId::Bedrock, 1);

	// Spawn with NaN position is refused
	const auto id = itemSys.spawn(stack, glm::dvec3(kNaN, 0, 0), glm::dvec3(0), 0);
	CHECK(id == 0, "spawn(NaN position) refused");

	// Spawn with inf velocity is refused
	const auto id2 = itemSys.spawn(stack, glm::dvec3(0, 64, 0), glm::dvec3(kInf, 0, 0), 0);
	CHECK(id2 == 0, "spawn(inf velocity) refused");

	// Spawn with valid transform succeeds
	const auto id3 = itemSys.spawn(stack, glm::dvec3(0, 64, 0), glm::dvec3(0), 0);
	CHECK(id3 != 0, "spawn(valid) accepted");

	// update() with huge finite dt: dropped-step quotient exceeds 2^64.
	// The old clamp (min with static_cast<double>(UINT64_MAX) == 2^64) was UB.
	itemSys.update(1e30, world, glm::dvec3(0, 64, 0), inventory, false);
	CHECK(true, "update(1e30 dt) did not crash (quotient > 2^64)");

	// update() with NaN dt is sanitized to 0
	itemSys.update(kNaN, world, glm::dvec3(0, 64, 0), inventory, false);
	CHECK(true, "update(NaN dt) did not crash");

	// update() with invalid settings (fixedStep <= 0) bails out in Release
	// (was assert-only before issue #476)
	itemSys.settings.fixedStep = 0.0;
	itemSys.update(0.016, world, glm::dvec3(0, 64, 0), inventory, false);
	CHECK(true, "update with fixedStep=0 did not crash (Release)");
	itemSys.settings.fixedStep = 1.0 / 60.0;
}

// ---------------------------------------------------------------------------
// MobSystem: invalid settings, huge dt, huge populate radius (review
// findings 7+8: the populate scan loop is (2r+1)^2; an unclamped radius
// would hang for ~2^61 iterations).
// ---------------------------------------------------------------------------
class TestMobWorld final : public entities::MobWorld
{
public:
	physics::Cell sample(glm::ivec3) const override { return {true, false}; }
	std::optional<glm::dvec3> surface(int, int) const override { return std::nullopt; }
};

void testMobSystemValidation()
{
	TestMobWorld world;

	// add() with NaN/inf feet is refused
	{
		entities::MobSystem mobs;
		mobs.reset(42);
		CHECK(!mobs.add(entities::MobSpecies::Cow, glm::dvec3(kNaN, 0, 0), 1, 0, world),
			  "mob add(NaN feet) refused");
		CHECK(!mobs.add(entities::MobSpecies::Cow, glm::dvec3(kInf, 64, 0), 2, 0, world),
			  "mob add(inf feet) refused");
	}

	// update() with invalid settings (fixedStep <= 0) bails out in Release
	{
		entities::MobSystem mobs;
		mobs.reset(42);
		mobs.settings.fixedStep = 0.0;
		mobs.update(0.016, world, glm::dvec3(0, 64, 0), 100.0, false);
		CHECK(true, "mob update with fixedStep=0 did not crash (Release)");
	}

	// update() with huge finite dt: dropped-step quotient exceeds 2^64
	{
		entities::MobSystem mobs;
		mobs.reset(42);
		mobs.update(1e30, world, glm::dvec3(0, 64, 0), 100.0, false);
		CHECK(true, "mob update(1e30 dt) did not crash (quotient > 2^64)");
	}

	// update() with finite-huge spawn radius: populate() must reject the
	// scan instead of running (2r+1)^2 ~ 2^61 iterations (review finding 8).
	// This test would HANG without the tight radius cap.
	{
		entities::MobSystem mobs;
		mobs.reset(42);
		mobs.settings.spawnMax = 1e30;
		mobs.settings.retireDistance = 1e30;
		mobs.update(0.016, world, glm::dvec3(0, 64, 0), 1e30, false);
		CHECK(true, "mob update with 1e30 spawn radius returned promptly");
	}

	// populate() with non-finite observer is refused (review finding 7)
	{
		entities::MobSystem mobs;
		mobs.reset(42);
		mobs.settings.spawnMax = 1e30;
		mobs.settings.retireDistance = 1e30;
		mobs.update(0.016, world, glm::dvec3(kNaN, 64, 0), 1e30, false);
		CHECK(true, "mob update with NaN observer did not crash");
	}
}

// ---------------------------------------------------------------------------
// PlayerController: huge dt is clamped before the accumulator; the
// dropped-step conversion must still be UB-free (review finding 1 site).
// ---------------------------------------------------------------------------
void testPlayerControllerValidation()
{
	EmptyWorld world;
	physics::PlayerController controller;
	controller.reset(glm::dvec3(0, 64, 0));

	// Huge finite dt: advanceWithPolicy clamps dt to 60s before accumulating,
	// so the dropped-step quotient stays bounded; verify no crash either way.
	controller.advance(1e30, physics::PlayerInput{}, world);
	CHECK(true, "player advance(1e30 dt) did not crash");

	// NaN/negative dt are rejected up front
	controller.advance(kNaN, physics::PlayerInput{}, world);
	controller.advance(-1.0, physics::PlayerInput{}, world);
	CHECK(true, "player advance(NaN/negative dt) did not crash");

	// Non-finite input move vector must not poison the body
	physics::PlayerInput badInput;
	badInput.move = glm::dvec2(kNaN, kNaN);
	controller.advance(0.016, badInput, world);
	CHECK(std::isfinite(controller.body.position.x) &&
		  std::isfinite(controller.body.position.y) &&
		  std::isfinite(controller.body.position.z),
		  "player body stays finite after NaN input");
}

// ---------------------------------------------------------------------------
// WorldSave decodePlayerState with out-of-envelope X/Z and out-of-range Y
// ---------------------------------------------------------------------------
void testWorldSaveEnvelope()
{
	worldsave::PlayerPersistState state;
	state.x = 0.0;
	state.y = 64.0;
	state.z = 0.0;
	state.yaw = 0.0f;
	state.pitch = 0.0f;
	state.flight = false;
	state.selectedBlock = 0;

	const std::vector<uint8_t> encoded = worldsave::encodePlayerState(state);
	CHECK(encoded.size() == worldsave::kPlayerStateBytes, "encodePlayerState size");

	// Round-trip: valid state decodes
	worldsave::PlayerPersistState decoded;
	CHECK(worldsave::decodePlayerState(encoded.data(), encoded.size(), decoded) == worldsave::SaveStatus::Ok,
		  "valid state decodes");

	// Corrupt X to 1e30 (finite but out of envelope). Layout:
	// magic[4] version[4] x[8] y[8] z[8] yaw[4] pitch[4] flight[1] sel[4]
	std::vector<uint8_t> corrupt = encoded;
	const double hugeX = 1e30;
	std::memcpy(corrupt.data() + 8, &hugeX, sizeof(double));
	CHECK(worldsave::decodePlayerState(corrupt.data(), corrupt.size(), decoded) == worldsave::SaveStatus::Corrupt,
		  "out-of-envelope X rejected");

	// Corrupt X to NaN
	std::vector<uint8_t> corruptNan = encoded;
	std::memcpy(corruptNan.data() + 8, &kNaN, sizeof(double));
	CHECK(worldsave::decodePlayerState(corruptNan.data(), corruptNan.size(), decoded) == worldsave::SaveStatus::Corrupt,
		  "NaN X rejected");

	// Corrupt Z to -1e30 (offset 24)
	std::vector<uint8_t> corruptZ = encoded;
	const double hugeZ = -1e30;
	std::memcpy(corruptZ.data() + 24, &hugeZ, sizeof(double));
	CHECK(worldsave::decodePlayerState(corruptZ.data(), corruptZ.size(), decoded) == worldsave::SaveStatus::Corrupt,
		  "out-of-envelope Z rejected");

	// Corrupt Y to 1e30 (offset 16): finite but outside the player Y envelope
	// (review finding 3: Y needs a range check, not just finiteness)
	std::vector<uint8_t> corruptY = encoded;
	const double hugeY = 1e30;
	std::memcpy(corruptY.data() + 16, &hugeY, sizeof(double));
	CHECK(worldsave::decodePlayerState(corruptY.data(), corruptY.size(), decoded) == worldsave::SaveStatus::Corrupt,
		  "out-of-range Y rejected");
}

// ---------------------------------------------------------------------------
// canPlaceVoxel validates BEFORE the non-solid early-out
// ---------------------------------------------------------------------------
void testCanPlaceVoxelValidation()
{
	sim::GameSimulation sim(nullptr);
	sim.initialize({.seed = 42, .worldName = {}}, glm::dvec3(8.0, 100.0, 8.0));

	// Non-solid (WATER) with NaN coordinates must be refused (issue #476)
	CHECK(!sim.canPlaceVoxel({kNaNF, kNaNF, kNaNF}, WATER),
		  "non-solid NaN coords refused");
	CHECK(!sim.canPlaceVoxel({kInfF, 64.f, 0.f}, WATER),
		  "non-solid +inf X refused");
	CHECK(!sim.canPlaceVoxel({1e9f, 64.f, 0.f}, WATER),
		  "non-solid out-of-envelope X refused");
	CHECK(!sim.canPlaceVoxel({0.f, -1.f, 0.f}, WATER),
		  "non-solid negative Y refused");

	// Non-solid with valid coordinates is accepted
	CHECK(sim.canPlaceVoxel({0.f, 64.f, 0.f}, WATER),
		  "non-solid valid coords accepted");

	// Solid with NaN coordinates is refused
	CHECK(!sim.canPlaceVoxel({kNaNF, 64.f, 0.f}, STONE),
		  "solid NaN coords refused");

	sim.shutdown();
}

// ---------------------------------------------------------------------------
// VoxelWorld::placeVoxel and isVoxelActive with invalid coordinates
// (review finding 4: isVoxelActive only Y-checked before)
// ---------------------------------------------------------------------------
void testVoxelWorldQueryValidation()
{
	sim::GameSimulation sim(nullptr);
	sim.initialize({.seed = 42, .worldName = {}}, glm::dvec3(8.0, 100.0, 8.0));

	const auto r1 = sim.placeVoxel({kNaNF, 64.f, 0.f}, STONE);
	CHECK(!r1.accepted, "placeVoxel(NaN) rejected");

	const auto r2 = sim.placeVoxel({kInfF, 64.f, 0.f}, STONE);
	CHECK(!r2.accepted, "placeVoxel(+inf) rejected");

	const auto r3 = sim.placeVoxel({1e9f, 64.f, 0.f}, STONE);
	CHECK(!r3.accepted, "placeVoxel(out-of-envelope) rejected");

	const auto r4 = sim.placeVoxel({0.f, -1.f, 0.f}, STONE);
	CHECK(!r4.accepted, "placeVoxel(negative Y) rejected");

	// isVoxelActive: NaN Y used to pass the Y-only range check (NaN
	// comparisons are false) and reach the unguarded X/Z floor->int casts.
	CHECK(!sim.isVoxelActive({0.f, kNaNF, 0.f}), "isVoxelActive(NaN Y) == false");
	CHECK(!sim.isVoxelActive({kNaNF, 64.f, 0.f}), "isVoxelActive(NaN X) == false");
	CHECK(!sim.isVoxelActive({kInfF, 64.f, 0.f}), "isVoxelActive(inf X) == false");
	CHECK(!sim.isVoxelActive({1e9f, 64.f, 0.f}), "isVoxelActive(out-of-envelope X) == false");
	CHECK(!sim.isVoxelActive({0.f, 64.f, kInfF}), "isVoxelActive(inf Z) == false");

	sim.shutdown();
}

// ---------------------------------------------------------------------------
// restorePlayerState with out-of-envelope X/Z and out-of-range Y
// (review finding 3: Y range check added)
// ---------------------------------------------------------------------------
void testRestorePlayerStateValidation()
{
	sim::GameSimulation sim(nullptr);
	sim.initialize({.seed = 42, .worldName = {}}, glm::dvec3(8.0, 100.0, 8.0));

	worldsave::PlayerPersistState saved;
	saved.x = 1e30; // finite but out of envelope
	saved.y = 64.0;
	saved.z = 0.0;
	saved.yaw = 0.0f;
	saved.pitch = 0.0f;
	saved.flight = false;
	saved.selectedBlock = 0;

	CHECK(!sim.restorePlayerState(saved), "restore(out-of-envelope X) refused");

	saved.x = kNaN;
	CHECK(!sim.restorePlayerState(saved), "restore(NaN X) refused");

	saved.x = 0.0;
	saved.z = kInf;
	CHECK(!sim.restorePlayerState(saved), "restore(inf Z) refused");

	// Out-of-range Y (finite, inside X/Z envelope) must also be refused
	saved.z = 0.0;
	saved.y = 1e30;
	CHECK(!sim.restorePlayerState(saved), "restore(out-of-range Y) refused");
	saved.y = -1e30;
	CHECK(!sim.restorePlayerState(saved), "restore(negative-huge Y) refused");

	sim.shutdown();
}

// ---------------------------------------------------------------------------
// Review finding 2: spawnPlayerOnSurface with finite-huge input.
// The solo flight fallback used to cast floor(1e30) to int BEFORE clamping
// (UB). Now clamps in double before the cast.
// ---------------------------------------------------------------------------
void testSpawnPlayerOnSurfaceHugeInput()
{
	sim::GameSimulation sim(nullptr);
	sim.initialize({.seed = 42, .worldName = {}}, glm::dvec3(8.0, 100.0, 8.0));

	// Finite-huge X/Z/Y: must not UB in the floor->int casts. The spawn
	// falls back to a clamped column and returns a finite eye position.
	const glm::dvec3 eye = sim.spawnPlayerOnSurface(sim.localPlayerId(), glm::dvec3(1e30, 1e30, 1e30));
	CHECK(std::isfinite(eye.x) && std::isfinite(eye.y) && std::isfinite(eye.z),
		  "spawn(1e30) returns finite eye");

	const glm::dvec3 eye2 = sim.spawnPlayerOnSurface(sim.localPlayerId(), glm::dvec3(-1e30, -1e30, -1e30));
	CHECK(std::isfinite(eye2.x) && std::isfinite(eye2.y) && std::isfinite(eye2.z),
		  "spawn(-1e30) returns finite eye");

	// NaN input: falls back to safe defaults, still finite
	const glm::dvec3 eye3 = sim.spawnPlayerOnSurface(sim.localPlayerId(), glm::dvec3(kNaN, kNaN, kNaN));
	CHECK(std::isfinite(eye3.x) && std::isfinite(eye3.y) && std::isfinite(eye3.z),
		  "spawn(NaN) returns finite eye");

	sim.shutdown();
}

// ---------------------------------------------------------------------------
// StreamHelpers: negative maxRenderDistance and NaN frontBias
// (review finding 5: glm::clamp propagates NaN -> UB int cast)
// ---------------------------------------------------------------------------
void testStreamHelpersValidation()
{
	const glm::ivec3 camChunk{0, 0, 0};
	const glm::vec3 camPos{0, 64, 0};
	const glm::vec2 camForward{0, 1};

	// Negative maxRenderDistance must not produce a huge size_t allocation
	const auto fp = computeDesiredFootprintFull(camChunk, camPos, camForward, 0.0f, -16);
	CHECK(fp.spans.size() <= 1024, "negative maxRenderDistance -> bounded footprint");
	CHECK(fp.minZ <= fp.maxZ, "negative maxRenderDistance -> minZ <= maxZ");

	const auto fp2 = computeDesiredFootprintFull(camChunk, camPos, camForward, 0.0f, 0);
	CHECK(fp2.spans.size() <= 1024, "zero maxRenderDistance -> bounded footprint");

	// Normal positive value still works
	const auto fp3 = computeDesiredFootprintFull(camChunk, camPos, camForward, 0.0f, 128);
	CHECK(fp3.spans.size() > 0 && fp3.spans.size() < 10000, "positive maxRenderDistance -> reasonable footprint");

	// NaN frontBias: normalizedStreamFrontBias must sanitize to 0 instead of
	// propagating NaN into sqrt -> reachBlocks -> UB int cast (finding 5)
	CHECK(normalizedStreamFrontBias(kNaNF) == 0.0f, "NaN frontBias sanitized to 0");
	CHECK(normalizedStreamFrontBias(kInfF) == 0.0f, "+inf frontBias sanitized to 0");
	CHECK(normalizedStreamFrontBias(-kInfF) == 0.0f, "-inf frontBias sanitized to 0");

	const auto fpNaN = computeDesiredFootprintFull(camChunk, camPos, camForward, kNaNF, 128);
	CHECK(fpNaN.spans.size() > 0 && fpNaN.spans.size() < 10000,
		  "NaN frontBias -> bounded footprint (no UB)");

	const auto fpInf = computeDesiredFootprintIncremental(fp3, camChunk, camPos, camForward, kInfF, 128);
	CHECK(fpInf.spans.size() > 0 && fpInf.spans.size() < 10000,
		  "inf frontBias incremental -> bounded footprint (no UB)");

	// Brute-force reference sees the same clamps
	const auto brute = computeDesiredChunkSetBruteForce(camChunk, camPos, camForward, kNaNF, -16);
	CHECK(brute.size() < 10000, "brute force with NaN bias + negative distance bounded");
}

// ---------------------------------------------------------------------------
// validateDigestArea rejects INT_MAX endpoints
// ---------------------------------------------------------------------------
void testDigestAreaValidation()
{
	std::string error;

	// Normal area is valid
	headless::DigestArea valid;
	valid.min = glm::ivec3(0, 0, 0);
	valid.max = glm::ivec3(15, 255, 15);
	CHECK(headless::validateDigestArea(valid, error), "normal digest area valid");

	// INT_MAX endpoint is rejected (issue #476)
	headless::DigestArea intMaxArea;
	intMaxArea.min = glm::ivec3(0, 0, 0);
	intMaxArea.max = glm::ivec3(std::numeric_limits<int>::max(), 255, 15);
	CHECK(!headless::validateDigestArea(intMaxArea, error), "INT_MAX X endpoint rejected");

	intMaxArea.max = glm::ivec3(15, 255, std::numeric_limits<int>::max());
	CHECK(!headless::validateDigestArea(intMaxArea, error), "INT_MAX Z endpoint rejected");

	// Inverted bounds still rejected
	headless::DigestArea inverted;
	inverted.min = glm::ivec3(10, 0, 0);
	inverted.max = glm::ivec3(5, 255, 15);
	CHECK(!headless::validateDigestArea(inverted, error), "inverted bounds rejected");

	// Y out of range still rejected
	headless::DigestArea badY;
	badY.min = glm::ivec3(0, -1, 0);
	badY.max = glm::ivec3(15, 255, 15);
	CHECK(!headless::validateDigestArea(badY, error), "negative Y rejected");
}

} // namespace

int main()
{
	testSharedHelpers();
	testUint64BoundaryConversions();
	testWorldToChunkCoord();
	testPackPosition();
	testCollisionInvalidAabb();
	testItemEntitySystemValidation();
	testMobSystemValidation();
	testPlayerControllerValidation();
	testWorldSaveEnvelope();
	testCanPlaceVoxelValidation();
	testVoxelWorldQueryValidation();
	testRestorePlayerStateValidation();
	testSpawnPlayerOnSurfaceHugeInput();
	testStreamHelpersValidation();
	testDigestAreaValidation();
	return testmain::exitCode();
}
