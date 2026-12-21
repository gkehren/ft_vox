// Issue #476 regression tests: numeric input validation at simulation
// boundaries. Every check below pins a specific UB class fixed by the
// issue: float->int conversions of NaN/inf/out-of-range values, signed
// loop-counter overflow, and negative-size allocations. CPU-only: links
// ONLY ft_vox_core (no SDL / Vulkan / ImGui / renderer).

#include <Sim/GameSimulation.hpp>
#include <Physics/VoxelCollision.hpp>
#include <World/VoxelWorld.hpp>
#include <World/WorldSave.hpp>
#include <Items/ItemEntitySystem.hpp>
#include <Items/ItemStack.hpp>
#include <Headless/SimDigest.hpp>
#include <Chunk/StreamHelpers.hpp>
#include <utils.hpp>

#include <cmath>
#include <cstring>
#include <limits>
#include <string>
#include <vector>

#include "TestMain.hpp"

namespace
{

constexpr double kNaN = std::numeric_limits<double>::quiet_NaN();
constexpr double kInf = std::numeric_limits<double>::infinity();
constexpr float kNaNF = std::numeric_limits<float>::quiet_NaN();
constexpr float kInfF = std::numeric_limits<float>::infinity();

// ---------------------------------------------------------------------------
// Finding 7: shared helpers in utils.hpp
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

	// checkedDoubleToUint64
	uint64_t uout = 0;
	CHECK(!checkedDoubleToUint64(kNaN, 1000, uout), "u64(NaN) rejected");
	CHECK(!checkedDoubleToUint64(-1.0, 1000, uout), "u64(-1) rejected");
	CHECK(!checkedDoubleToUint64(1e30, 1000, uout), "u64(1e30) exceeds max rejected");
	CHECK(checkedDoubleToUint64(42.0, 1000, uout) && uout == 42, "u64(42) == 42");

	// isFiniteVec3 / isWithinWorldEnvelope
	CHECK(!isFiniteVec3(glm::dvec3(kNaN, 0, 0)), "dvec3 NaN not finite");
	CHECK(isFiniteVec3(glm::dvec3(1, 2, 3)), "dvec3(1,2,3) finite");
	CHECK(isWithinWorldEnvelope(glm::dvec3(0, 64, 0), -64.0, 320.0), "origin in envelope");
	CHECK(!isWithinWorldEnvelope(glm::dvec3(kInf, 64, 0), -64.0, 320.0), "inf X outside envelope");
	CHECK(!isWithinWorldEnvelope(glm::dvec3(1e30, 64, 0), -64.0, 320.0), "huge X outside envelope");

	// sanitizeNonNegativeDouble
	CHECK(sanitizeNonNegativeDouble(kNaN, 100.0) == 0.0, "sanitize(NaN) == 0");
	CHECK(sanitizeNonNegativeDouble(-5.0, 100.0) == 0.0, "sanitize(-5) == 0");
	CHECK(sanitizeNonNegativeDouble(1e30, 100.0) == 100.0, "sanitize(1e30) clamped to max");
	CHECK(sanitizeNonNegativeDouble(42.0, 100.0) == 42.0, "sanitize(42) == 42");
}

// ---------------------------------------------------------------------------
// Finding 7: worldToChunkCoord with invalid input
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
// Finding 7: Vertex::packPosition with invalid input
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
// Finding 1: collision entry points with invalid AABBs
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
// Finding 2: ItemEntitySystem with invalid spawn transforms and huge dt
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

	// update() with huge finite dt must not UB in the dropped-step conversion
	itemSys.update(1e30, world, glm::dvec3(0, 64, 0), inventory, false);
	CHECK(true, "update(1e30 dt) did not crash");

	// update() with NaN dt is sanitized to 0
	itemSys.update(kNaN, world, glm::dvec3(0, 64, 0), inventory, false);
	CHECK(true, "update(NaN dt) did not crash");
}

// ---------------------------------------------------------------------------
// Finding 3: WorldSave decodePlayerState with out-of-envelope X/Z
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
}

// ---------------------------------------------------------------------------
// Finding 4: canPlaceVoxel validates BEFORE the non-solid early-out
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
// Finding 3: VoxelWorld::placeVoxel with invalid coordinates
// ---------------------------------------------------------------------------
void testVoxelWorldPlaceVoxelValidation()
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

	sim.shutdown();
}

// ---------------------------------------------------------------------------
// Finding 3: restorePlayerState with out-of-envelope saved position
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

	sim.shutdown();
}

// ---------------------------------------------------------------------------
// Finding 6: StreamHelpers with negative maxRenderDistance
// ---------------------------------------------------------------------------
void testStreamHelpersNegativeDistance()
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
}

// ---------------------------------------------------------------------------
// Finding 9: validateDigestArea rejects INT_MAX endpoints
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
	testWorldToChunkCoord();
	testPackPosition();
	testCollisionInvalidAabb();
	testItemEntitySystemValidation();
	testWorldSaveEnvelope();
	testCanPlaceVoxelValidation();
	testVoxelWorldPlaceVoxelValidation();
	testRestorePlayerStateValidation();
	testStreamHelpersNegativeDistance();
	testDigestAreaValidation();
	return testmain::exitCode();
}
