// Phase D streaming helpers + terrain occupancy — drives shipped free functions.
#include <Chunk/StreamHelpers.hpp>
#include <Chunk/TerrainGenerator.hpp>
#include <Engine/EngineDefs.hpp>
#include <Renderer/DeferredReleaseQueue.hpp>

#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <cassert>
#include <cmath>
#include <iostream>
#include <vector>
#include <set>
#include <unordered_set>


#include "TestMain.hpp"

static void testLoadPriorityNearestFirst()
{
	// Pop order is the total order (distance, z, x) whatever the input layout.
	const std::vector<LoadCandidate> sorted = {
		{{1, 0, 0}, 4.f}, {{2, 0, -1}, 50.f}, {{-3, 0, 1}, 50.f}, {{3, 0, 1}, 50.f}, {{5, 0, 0}, 100.f}};
	std::vector<size_t> layout = {0, 1, 2, 3, 4};
	do
	{
		std::vector<LoadCandidate> queue;
		for (size_t i : layout)
			queue.push_back(sorted[i]);
		heapifyLoadQueue(queue);
		for (const LoadCandidate &expected : sorted)
			CHECK(popNearestLoadCandidate(queue) == expected.pos, "nearest first, ties by z then x");
		CHECK(queue.empty(), "every candidate popped once");
	} while (std::next_permutation(layout.begin(), layout.end()));

	std::vector<LoadCandidate> queue = sorted;
	heapifyLoadQueue(queue);
	pushLoadCandidate(queue, {{9, 0, 9}, 0.f});
	CHECK(popNearestLoadCandidate(queue) == glm::ivec3(9, 0, 9), "a retry at distance 0 pops first");
	CHECK(popNearestLoadCandidate(queue) == sorted[0].pos, "then the previous nearest");
}

static void testPruneFarLoads()
{
	std::vector<LoadCandidate> c = {
		{{0, 0, 0}, 0.f},
		{{20, 0, 0}, 0.f}, // world center ~ 20*16+8 = 328
	};
	const glm::vec3 cam(8.f, 0.f, 8.f); // near chunk (0,0)
	const float maxDistSq = 64.f * 64.f; // 64 blocks
	pruneLoadCandidatesByDistance(c, cam, maxDistSq);
	CHECK(c.size() == 1, "far load pruned");
	CHECK(c[0].pos.x == 0, "near load kept");
}

static void testFrontBiasedLoadDistance()
{
	const glm::vec3 cam(0.f, 0.f, 0.f);
	const glm::vec2 fwd(1.f, 0.f); // looking +X
	const float bias = 0.30f;

	// Front chunk counts as closer, behind chunk as farther, side unchanged.
	const float front = biasedLoadDistSq(cam, glm::vec3(100.f, 0.f, 0.f), fwd, bias);
	const float behind = biasedLoadDistSq(cam, glm::vec3(-100.f, 0.f, 0.f), fwd, bias);
	const float side = biasedLoadDistSq(cam, glm::vec3(0.f, 0.f, 100.f), fwd, bias);
	CHECK(front < 100.f * 100.f, "front chunk biased closer");
	CHECK(behind > 100.f * 100.f, "behind chunk biased farther");
	CHECK(std::abs(side - 100.f * 100.f) < 1.f, "side chunk ~unbiased");

	// Ahead reach extension: a chunk beyond maxRd in front can stay inside the
	// biased budget while the same distance behind is pruned.
	std::vector<LoadCandidate> c = {
		{{6, 0, 0}, 0.f},	// center ~104 ahead  → 104² × 0.7 < 100²  (kept)
		{{-6, 0, 0}, 0.f},	// center ~88 behind  →  88² × 1.3 > 100²  (pruned)
	};
	const float maxDistSq = 100.f * 100.f;
	pruneLoadCandidatesByDistance(c, cam, maxDistSq, fwd, bias);
	CHECK(c.size() == 1, "biased prune keeps only front chunk");
	CHECK(!c.empty() && c[0].pos.x == 6, "front chunk survives biased prune");

	// Zero bias reproduces the plain radial behavior (back-compat).
	const float plain = biasedLoadDistSq(cam, glm::vec3(100.f, 0.f, 0.f), fwd, 0.f);
	CHECK(std::abs(plain - 100.f * 100.f) < 1.f, "zero bias = plain distance");
}

static void testCaveYRangeBounds()
{
	int yMin = -1, ySize = -1;
	computeCaveYRange(80, yMin, ySize, 16);
	CHECK(yMin == 0, "cave yMin is 0");
	CHECK(ySize == 80 + 16 + 1, "cave ySize = surface+margin+1");
	CHECK(ySize < CHUNK_HEIGHT, "cave range smaller than full height for mid surface");

	computeCaveYRange(250, yMin, ySize, 16);
	CHECK(yMin + ySize <= CHUNK_HEIGHT, "clamped to CHUNK_HEIGHT");
}

static void testSurfaceNoiseBand()
{
	SurfaceNoiseBand mixed;
	mixed.include(8, 0.f);
	CHECK(mixed.size() == 0, "inactive strip skips surface noise");
	mixed.include(80, 1.f);
	mixed.include(95, 4.f);
	CHECK(mixed.yMin == 69 && mixed.yEnd == 103, "active columns define the union");

	bool exact = true;
	for (int height = 0; height < CHUNK_HEIGHT; ++height)
	{
		SurfaceNoiseBand band;
		band.include(height, 1.f);
		for (int y = 0; y < CHUNK_HEIGHT; ++y)
		{
			const int density = height - y;
			const bool sampled = y >= band.yMin && y < band.yMin + band.size();
			exact &= sampled == (density > -8 && density < 12);
		}
	}
	CHECK(exact, "bounded noise covers exactly the original integer density window at every height");
}

static void testRemainingBudget()
{
	CHECK(remainingCountBudget(10, 1.0, 4.0) == 10, "under budget keeps count");
	CHECK(remainingCountBudget(10, 4.0, 4.0) == 0, "at budget returns 0");
	CHECK(remainingCountBudget(10, 5.0, 4.0) == 0, "over budget returns 0");
	CHECK(remainingCountBudget(10, 99.0, 0.0) == 10, "maxStreamMs=0 disables cap");
}

static void testTerrainBoundedGeneration()
{
	// Generate a real chunk via shipped TerrainGenerator; solids must not appear
	// above the cave Y range derived from max surface (+margin).
	TerrainGenerator gen(424242);
	ChunkData data = gen.generateChunk(0, 0);

	int solidMax = 0;
	int solidCount = 0;
	for (int y = 0; y < CHUNK_HEIGHT; ++y)
		for (int z = 0; z < CHUNK_SIZE; ++z)
			for (int x = 0; x < CHUNK_SIZE; ++x)
			{
				const size_t idx = static_cast<size_t>(y * CHUNK_SIZE * CHUNK_SIZE + z * CHUNK_SIZE + x);
				if (data.voxels[idx].type != static_cast<uint8_t>(AIR))
				{
					solidMax = std::max(solidMax, y);
					++solidCount;
				}
			}
	CHECK(solidCount > 0, "generated chunk has non-air voxels");

	// Trees may extend a bit; high sky should stay air.
	if (solidMax + 48 < CHUNK_HEIGHT)
	{
		const int highY = solidMax + 48;
		for (int z = 0; z < CHUNK_SIZE; ++z)
			for (int x = 0; x < CHUNK_SIZE; ++x)
			{
				const size_t idx = static_cast<size_t>(highY * CHUNK_SIZE * CHUNK_SIZE + z * CHUNK_SIZE + x);
				CHECK(data.voxels[idx].type == static_cast<uint8_t>(AIR),
					  "high sky remains AIR (bounded generation)");
			}
	}
}

static void testChunkYFillBoundsCoversSeaLevel()
{
	// Exact production helper: when chunk max surface is deep, noise ends at/before
	// SEA_LEVEL and fill must extend past noise (otherwise SEA_LEVEL is never written).
	const int sea = TerrainGenerator::SEA_LEVEL;
	const int margin = 16;
	const int maxSurface = 47; // deep seafloor
	const ChunkYFillBounds b = computeChunkYFillBounds(maxSurface, sea, margin, CHUNK_HEIGHT);
	CHECK(b.yNoiseEnd == maxSurface + margin + 1, "yNoiseEnd = surface+margin+1");
	CHECK(b.yNoiseEnd <= sea, "deep surface: noise ends at or before SEA_LEVEL");
	CHECK(b.yFillEnd == sea + 1, "fill exclusive end is SEA_LEVEL+1");
	CHECK(b.yFillEnd > b.yNoiseEnd, "fill must exceed noise (yFillEnd is required)");
}

/// Regression against clipping ocean fill to yNoiseEnd.
///
/// TerrainGenerator uses **chunk-wide** maxSurfaceHeight for computeChunkYFillBounds.
/// The reworked continentalness moved coastlines, so the chunk is located
/// dynamically instead of pinning seed coordinates that drift on every
/// calibration: the scan demands a chunk whose columns are all deep ocean,
/// i.e. maxSolid stays on the seafloor so yNoiseEnd <= SEA_LEVEL and
/// SEA_LEVEL is only filled when yFillEnd = computeColumnFillEnd(...)
/// extends past yNoiseEnd. Setting yFillEnd = yNoiseEnd alone leaves AIR at
/// y=64 → this test fails.
static void testOceanWaterNotClippedByCaveYBound()
{
	const int sea = TerrainGenerator::SEA_LEVEL;
	const int margin = 16;
	constexpr int kSeed = 1337;
	constexpr int kScanRadius = 96;

	TerrainGenerator gen(kSeed);
	int kCx = 0;
	int kCz = 0;
	bool found = false;
	for (int cz = -kScanRadius; cz <= kScanRadius && !found; ++cz)
	{
		for (int cx = -kScanRadius; cx <= kScanRadius && !found; ++cx)
		{
			const int wx = cx * CHUNK_SIZE, wz = cz * CHUNK_SIZE;
			const auto centre = gen.getTerrainSample(wx + 8, wz + 8);
			if (centre.biome != BIOME_OCEAN || centre.postErosionHeight > sea - 26)
				continue;
			bool deepOcean = true;
			for (int z = 0; z < CHUNK_SIZE && deepOcean; z += 5)
				for (int x = 0; x < CHUNK_SIZE && deepOcean; x += 5)
				{
					const auto s = gen.getTerrainSample(wx + x, wz + z);
					deepOcean = s.biome == BIOME_OCEAN && s.postErosionHeight <= sea - 26; // below kelp and cave margin
				}
			if (deepOcean)
			{
				kCx = wx;
				kCz = wz;
				found = true;
			}
		}
	}
	CHECK(found, "deep open-ocean chunk reachable within the scan radius");

	ChunkData data = gen.generateChunk(kCx, kCz);

	// Chunk-wide max solid (non-air, non-water) — same class of input as maxSurfaceHeight.
	int maxSolid = 0;
	for (int y = 0; y < CHUNK_HEIGHT; ++y)
	{
		for (int z = 0; z < CHUNK_SIZE; ++z)
		{
			for (int x = 0; x < CHUNK_SIZE; ++x)
			{
				const size_t idx = static_cast<size_t>(y * CHUNK_SIZE * CHUNK_SIZE + z * CHUNK_SIZE + x);
				const uint8_t t = data.voxels[idx].type;
				if (t != static_cast<uint8_t>(AIR) && t != static_cast<uint8_t>(WATER) &&
					t != static_cast<uint8_t>(GLASS))
					maxSolid = std::max(maxSolid, y);
			}
		}
	}

	const ChunkYFillBounds bounds = computeChunkYFillBounds(maxSolid, sea, margin, CHUNK_HEIGHT);
	std::cout << "  pin seed=" << kSeed << " cx=" << kCx << " cz=" << kCz
			  << " maxSolid=" << maxSolid << " yNoiseEnd=" << bounds.yNoiseEnd
			  << " yFillEnd=" << bounds.yFillEnd << "\n";

	CHECK(maxSolid > 0, "pinned pure-deep ocean chunk has solids");
	CHECK(bounds.yNoiseEnd <= sea,
		  "pinned chunk: chunk-wide yNoiseEnd must be <= SEA_LEVEL (else fill==noise still covers sea)");
	CHECK(bounds.yFillEnd > bounds.yNoiseEnd,
		  "pinned chunk: production yFillEnd must exceed yNoiseEnd");

	int oceanCols = 0;
	int oceanOk = 0;
	int oceanMissing = 0;
	for (int z = 0; z < CHUNK_SIZE; ++z)
	{
		for (int x = 0; x < CHUNK_SIZE; ++x)
		{
			const BiomeType colBiome = data.biomes[static_cast<size_t>(z * CHUNK_SIZE + x)];
			if (colBiome != BIOME_OCEAN && colBiome != BIOME_FROZEN_OCEAN)
				continue;
			++oceanCols;
			const size_t seaIdx =
				static_cast<size_t>(sea * CHUNK_SIZE * CHUNK_SIZE + z * CHUNK_SIZE + x);
			const uint8_t seaT = data.voxels[seaIdx].type;
			// WATER, or GLASS ice on frozen ocean surface.
			if (seaT == static_cast<uint8_t>(WATER) || seaT == static_cast<uint8_t>(GLASS))
				++oceanOk;
			else
				++oceanMissing;
		}
	}

	CHECK(oceanCols > 0, "pinned chunk has ocean biome columns");
	CHECK(oceanMissing == 0,
		  "ocean columns must have WATER/ice at SEA_LEVEL (fails if yFillEnd=yNoiseEnd)");
	CHECK(oceanOk == oceanCols, "all ocean columns filled at sea level");
	std::cout << "  ocean columns: " << oceanCols << " water/ice at SEA_LEVEL: " << oceanOk << "\n";
}

static void testPoolCapacityEstimate()
{
	const size_t c128 = estimateChunkPoolCapacity(128);
	const size_t c256 = estimateChunkPoolCapacity(256);
	const size_t c512 = estimateChunkPoolCapacity(512);
	CHECK(c128 >= 64, "min capacity floor");
	CHECK(c256 > c128, "higher view distance needs more pool");
	CHECK(c512 > c256, "512 blocks needs more than 256");
	// Unload disk ~1.5×512/16 → r≈49 → πr² > 7000 before headroom; clamp at kMaxChunkPoolCapacity.
	CHECK(c512 > 4000, "512-block view needs several thousand slots");
	const size_t c1024 = estimateChunkPoolCapacity(1024);
	CHECK(c1024 > c512, "1024 blocks needs more than 512");

	// Estimator and the real hard cap must stay synchronized: absurd view
	// distances clamp exactly to the shared kMaxChunkPoolCapacity constant.
	CHECK(c512 <= kMaxChunkPoolCapacity, "512-block estimate within cap");
	CHECK(c1024 <= kMaxChunkPoolCapacity, "1024 blocks capacity within cap");
	CHECK(estimateChunkPoolCapacity(1 << 20) == kMaxChunkPoolCapacity,
		  "estimator clamps to the shared hard cap");

	// Memory guardrail: full-residency voxel backing is capacity × 64 KiB
	// (one CHUNK_VOLUME-byte VoxelStorage per slot). At the shipped 1024-block
	// maximum the estimate stays in the low GiB, not "a slider can ask for
	// unbounded RAM".
	static_assert(kChunkVoxelBackingBytes == size_t(CHUNK_VOLUME), "voxel backing per slot is CHUNK_VOLUME bytes");
	CHECK(estimateChunkPoolVoxelBackingBytes(c1024) == c1024 * size_t(CHUNK_VOLUME),
		  "voxel backing estimate is capacity × CHUNK_VOLUME");
	CHECK(estimateChunkPoolVoxelBackingBytes(kMaxChunkPoolCapacity) <= size_t(5) << 30,
		  "hard cap bounds worst-case voxel backing (~4 GiB)");
}

/// Incremental pool growth contract (chunkPoolGrowStep, pure): a 512 → 1024
/// target must NOT be reached in one massive allocation; capacity moves in
/// bounded, monotone steps, never crosses the hard cap, and converges.
static void testChunkPoolGrowStep()
{
	const size_t start = estimateChunkPoolCapacity(512);
	const size_t target = estimateChunkPoolCapacity(1024);
	CHECK(target > start, "test setup: 1024 target exceeds 512 steady state");

	size_t capacity = start;
	size_t steps = 0;
	size_t lastStep = 0;
	while (capacity < target && steps < 1000)
	{
		const size_t add = chunkPoolGrowStep(capacity, target, kChunkPoolMaxGrowPerCall);
		CHECK(add > 0, "growth step is positive while below target");
		CHECK(add <= kChunkPoolMaxGrowPerCall, "one call never adds more than the per-call cap");
		CHECK(capacity + add >= capacity, "growth is monotone (no overflow)");
		lastStep = add;
		capacity += add;
		++steps;
	}
	CHECK(capacity >= target, "incremental growth converges to the target");
	CHECK(capacity <= target + kChunkPoolMaxGrowPerCall + kChunkPoolGrowSlabMin,
		  "convergence does not overshoot the target by more than one step");
	CHECK(steps > 1 && lastStep <= kChunkPoolMaxGrowPerCall,
		  "512 -> 1024 is spread over multiple bounded steps (no single massive growth)");

	// Edge cases: no growth at/above target, and the hard cap is never crossed
	// even for absurd requests.
	CHECK(chunkPoolGrowStep(target, target, kChunkPoolMaxGrowPerCall) == 0, "at target: no growth");
	CHECK(chunkPoolGrowStep(target + 10, target, kChunkPoolMaxGrowPerCall) == 0, "above target: no growth");
	CHECK(chunkPoolGrowStep(0, 0, kChunkPoolMaxGrowPerCall) == 0, "zero target: no growth");
	CHECK(chunkPoolGrowStep(kMaxChunkPoolCapacity, kMaxChunkPoolCapacity * 2, kChunkPoolMaxGrowPerCall) == 0,
		  "at hard cap: no growth");
	CHECK(chunkPoolGrowStep(kMaxChunkPoolCapacity - 5, kMaxChunkPoolCapacity * 2, 0) == 5,
		  "unlimited request still stops exactly at the hard cap");
	CHECK(chunkPoolGrowStep(0, kMaxChunkPoolCapacity * 4, 64) == 64,
		  "per-call cap is honored even for huge targets");
	CHECK(chunkPoolGrowStep(0, 10, 0) >= 10, "tiny requests amortize up to the slab minimum");
	CHECK(chunkPoolGrowStep(0, 10, kChunkPoolMaxGrowPerCall) >= 10,
		  "default incremental path also amortizes tiny requests");
}

/// Ice spikes use treeDensity=0 and hasCacti=false; generateVegetation must still run
/// placeIceSpike (not skip the whole biome on the density gate).
/// The chunk is located dynamically: the continental rework invalidated the
/// old seed-1337 pin, and future calibrations must not break the regression.
static void testIceSpikeVegetationReachable()
{
	constexpr int kSeed = 1337;
	constexpr int kScanRadius = 96;
	constexpr int kMaxAttempts = 24;

	const BiomeConfig &cfg = TerrainGenerator::getBiomeConfig(BIOME_ICE_SPIKES);
	CHECK(cfg.treeDensity == 0.0f, "ice spikes config treeDensity is 0 (regression: density gate)");
	CHECK(!cfg.hasCacti, "ice spikes config hasCacti is false (regression: density gate)");

	TerrainGenerator gen(kSeed);
	int spikeBlocks = 0;
	int iceBiomeColsInChunk = 0;
	int attempts = 0;
	for (int cz = -kScanRadius; cz <= kScanRadius && spikeBlocks == 0 && attempts < kMaxAttempts; ++cz)
	{
		for (int cx = -kScanRadius; cx <= kScanRadius && spikeBlocks == 0 && attempts < kMaxAttempts; ++cx)
		{
			const int kOriginX = cx * CHUNK_SIZE;
			const int kOriginZ = -4448 + cz * CHUNK_SIZE; // v7 cold province
			if (gen.getBiomeAt(kOriginX + 8, kOriginZ + 8) != BIOME_ICE_SPIKES)
				continue;
			++attempts;

			int iceCols = 0;
			for (int z = 0; z < CHUNK_SIZE; ++z)
				for (int x = 0; x < CHUNK_SIZE; ++x)
					if (gen.getBiomeAt(kOriginX + x, kOriginZ + z) == BIOME_ICE_SPIKES)
						++iceCols;
			if (iceCols == 0)
				continue;

			ChunkData data = gen.generateChunk(kOriginX, kOriginZ);
			for (int z = 0; z < CHUNK_SIZE; ++z)
			{
				for (int x = 0; x < CHUNK_SIZE; ++x)
				{
					const size_t col = static_cast<size_t>(z * CHUNK_SIZE + x);
					if (data.biomes[col] != BIOME_ICE_SPIKES)
						continue;
					++iceBiomeColsInChunk;
					const int h = data.heightMap[col];
					for (int y = h + 1; y < CHUNK_HEIGHT && y <= h + 30; ++y)
					{
						const size_t idx =
							static_cast<size_t>(y * CHUNK_SIZE * CHUNK_SIZE + z * CHUNK_SIZE + x);
						const uint8_t t = data.voxels[idx].type;
						if (t == static_cast<uint8_t>(PACKED_ICE) || t == static_cast<uint8_t>(BLUE_ICE))
							++spikeBlocks;
					}
				}
			}
			if (spikeBlocks > 0)
				std::cout << "  located ice-spike chunk cx=" << kOriginX << " cz=" << kOriginZ << "\n";
		}
	}
	CHECK(iceBiomeColsInChunk > 0, "generated chunk records ice-spike biomes");
	CHECK(spikeBlocks > 0,
		  "placeIceSpike must deposit PACKED_ICE/BLUE_ICE above surface (unreachable if density gate skips ice spikes)");
	std::cout << "  ice-spike columns: " << iceBiomeColsInChunk << " spike blocks above surface: "
			  << spikeBlocks << "\n";
}

struct IVec3Compare
{
	bool operator()(const glm::ivec3 &a, const glm::ivec3 &b) const
	{
		if (a.x != b.x) return a.x < b.x;
		if (a.y != b.y) return a.y < b.y;
		return a.z < b.z;
	}
};

static std::set<glm::ivec3, IVec3Compare> toCoordSet(const std::vector<glm::ivec3> &vec)
{
	return std::set<glm::ivec3, IVec3Compare>(vec.begin(), vec.end());
}

static void testDeterministicIncrementalFootprintAgainstBruteForce()
{
	int viewDist = 256;
	float bias = 0.35f;
	glm::vec3 camPos(8.f, 64.f, 8.f);
	glm::ivec3 camChunk(0, 0, 0);
	glm::vec2 fwd(1.f, 0.f);

	// 1. Initial full footprint
	ChunkDesiredFootprint fp = computeDesiredFootprintFull(camChunk, camPos, fwd, bias, viewDist);
	std::vector<glm::ivec3> bruteList = computeDesiredChunkSetBruteForce(camChunk, camPos, fwd, bias, viewDist);
	auto runningSet = toCoordSet(footprintToCoordList(fp));
	auto bruteSet = toCoordSet(bruteList);
	CHECK(runningSet == bruteSet, "Initial full footprint matches brute-force reference");
	CHECK(!runningSet.empty(), "Initial desired set is non-empty");

	// 2. Many frames inside one chunk (sub-chunk movements)
	for (int frame = 0; frame < 30; ++frame)
	{
		camPos += glm::vec3(0.2f, 0.f, 0.15f);
		glm::ivec3 chunkAtPos(
			static_cast<int>(std::floor(camPos.x / static_cast<float>(CHUNK_SIZE))),
			0,
			static_cast<int>(std::floor(camPos.z / static_cast<float>(CHUNK_SIZE))));
		CHECK(chunkAtPos == camChunk, "Still inside chunk (0,0)");

		ChunkDesiredFootprint fpSub = computeDesiredFootprintIncremental(fp, camChunk, camPos, fwd, bias, viewDist);
		FootprintDiff diff = computeFootprintDiff(fp, fpSub);
		for (const auto &p : diff.exiting) runningSet.erase(p);
		for (const auto &p : diff.entering) runningSet.insert(p);
		fp = std::move(fpSub);

		auto expected = toCoordSet(computeDesiredChunkSetBruteForce(camChunk, camPos, fwd, bias, viewDist));
		CHECK(runningSet == expected, "Sub-chunk movement preserves exact match with brute force");
	}

	// 3. One-chunk cardinal steps
	const std::vector<glm::ivec3> steps = {
		{1, 0, 0}, {1, 0, 0}, {0, 0, 1}, {0, 0, 1},
		{-1, 0, 0}, {-1, 0, 0}, {0, 0, -1}, {0, 0, -1}
	};
	for (const auto &d : steps)
	{
		camChunk += d;
		camPos += glm::vec3(static_cast<float>(d.x * CHUNK_SIZE), 0.f, static_cast<float>(d.z * CHUNK_SIZE));

		ChunkDesiredFootprint fpStep = computeDesiredFootprintIncremental(fp, camChunk, camPos, fwd, bias, viewDist);
		FootprintDiff diff = computeFootprintDiff(fp, fpStep);
		CHECK(!diff.entering.empty() || !diff.exiting.empty(), "1-chunk step produces non-trivial diff");

		for (const auto &p : diff.exiting) runningSet.erase(p);
		for (const auto &p : diff.entering) runningSet.insert(p);
		fp = std::move(fpStep);

		auto expected = toCoordSet(computeDesiredChunkSetBruteForce(camChunk, camPos, fwd, bias, viewDist));
		CHECK(runningSet == expected, "1-chunk step incremental diff exactly matches brute force");
	}

	// 4. Diagonal steps
	const std::vector<glm::ivec3> diagSteps = {
		{1, 0, 1}, {-1, 0, 1}, {-1, 0, -1}, {1, 0, -1}
	};
	for (const auto &d : diagSteps)
	{
		camChunk += d;
		camPos += glm::vec3(static_cast<float>(d.x * CHUNK_SIZE), 0.f, static_cast<float>(d.z * CHUNK_SIZE));

		ChunkDesiredFootprint fpStep = computeDesiredFootprintIncremental(fp, camChunk, camPos, fwd, bias, viewDist);
		FootprintDiff diff = computeFootprintDiff(fp, fpStep);
		for (const auto &p : diff.exiting) runningSet.erase(p);
		for (const auto &p : diff.entering) runningSet.insert(p);
		fp = std::move(fpStep);

		auto expected = toCoordSet(computeDesiredChunkSetBruteForce(camChunk, camPos, fwd, bias, viewDist));
		CHECK(runningSet == expected, "Diagonal step incremental diff exactly matches brute force");
	}

	// 5. Rapid 180° heading changes
	const std::vector<glm::vec2> headings = {
		{-1.f, 0.f}, {0.f, 1.f}, {0.f, -1.f}, {1.f, 0.f}
	};
	for (const auto &newFwd : headings)
	{
		fwd = newFwd;
		ChunkDesiredFootprint fpTurn = computeDesiredFootprintFull(camChunk, camPos, fwd, bias, viewDist);
		FootprintDiff diff = computeFootprintDiff(fp, fpTurn);
		for (const auto &p : diff.exiting) runningSet.erase(p);
		for (const auto &p : diff.entering) runningSet.insert(p);
		fp = std::move(fpTurn);

		auto expected = toCoordSet(computeDesiredChunkSetBruteForce(camChunk, camPos, fwd, bias, viewDist));
		CHECK(runningSet == expected, "Heading change diff exactly matches brute force");
	}

	// 6. Teleport
	camChunk = glm::ivec3(50, 0, -30);
	camPos = glm::vec3(50 * 16 + 8, 64, -30 * 16 + 8);
	fp = computeDesiredFootprintFull(camChunk, camPos, fwd, bias, viewDist);
	runningSet = toCoordSet(footprintToCoordList(fp));
	auto expectedTeleport = toCoordSet(computeDesiredChunkSetBruteForce(camChunk, camPos, fwd, bias, viewDist));
	CHECK(runningSet == expectedTeleport, "Teleport full rebuild matches brute force");

	// 7. Render-distance shrink/grow
	viewDist = 128; // shrink
	fp = computeDesiredFootprintFull(camChunk, camPos, fwd, bias, viewDist);
	runningSet = toCoordSet(footprintToCoordList(fp));
	auto expectedShrink = toCoordSet(computeDesiredChunkSetBruteForce(camChunk, camPos, fwd, bias, viewDist));
	CHECK(runningSet == expectedShrink, "Render distance shrink matches brute force");

	viewDist = 384; // grow
	fp = computeDesiredFootprintFull(camChunk, camPos, fwd, bias, viewDist);
	runningSet = toCoordSet(footprintToCoordList(fp));
	auto expectedGrow = toCoordSet(computeDesiredChunkSetBruteForce(camChunk, camPos, fwd, bias, viewDist));
	CHECK(runningSet == expectedGrow, "Render distance grow matches brute force");
}

static ChunkDesiredFootprint makeSingleRowFootprint(int z, int minX, int maxX)
{
	ChunkDesiredFootprint fp;
	if (minX > maxX)
		return fp; // empty
	fp.minZ = z;
	fp.maxZ = z;
	fp.spans.push_back({minX, maxX});
	return fp;
}

static void testFootprintDiffUnits()
{
	// empty -> empty
	auto d0 = computeFootprintDiff(makeSingleRowFootprint(5, 1, 0), makeSingleRowFootprint(5, 1, 0));
	CHECK(d0.entering.empty() && d0.exiting.empty(), "empty -> empty produces no diff");

	// empty -> populated / populated -> empty
	auto d1 = computeFootprintDiff(ChunkDesiredFootprint{}, makeSingleRowFootprint(2, 3, 5));
	CHECK(d1.exiting.empty() && d1.entering.size() == 3, "empty -> populated enters all cells");
	auto d2 = computeFootprintDiff(makeSingleRowFootprint(2, 3, 5), ChunkDesiredFootprint{});
	CHECK(d2.entering.empty() && d2.exiting.size() == 3, "populated -> empty exits all cells");

	// disjoint spans swap entirely
	auto d3 = computeFootprintDiff(makeSingleRowFootprint(0, 0, 5), makeSingleRowFootprint(0, 10, 15));
	CHECK(d3.exiting.size() == 6 && d3.entering.size() == 6, "disjoint spans exit old and enter new entirely");

	// left extension / shrink
	auto d4 = computeFootprintDiff(makeSingleRowFootprint(0, 5, 10), makeSingleRowFootprint(0, 3, 10));
	CHECK(d4.entering.size() == 2 && d4.entering[0].x == 3 && d4.entering[1].x == 4 && d4.exiting.empty(),
		  "left extension enters only the new cells");
	auto d5 = computeFootprintDiff(makeSingleRowFootprint(0, 5, 10), makeSingleRowFootprint(0, 7, 10));
	CHECK(d5.exiting.size() == 2 && d5.exiting[0].x == 5 && d5.exiting[1].x == 6 && d5.entering.empty(),
		  "left shrink exits only the dropped cells");

	// right extension / shrink
	auto d6 = computeFootprintDiff(makeSingleRowFootprint(0, 5, 10), makeSingleRowFootprint(0, 5, 12));
	CHECK(d6.entering.size() == 2 && d6.entering[0].x == 11 && d6.entering[1].x == 12,
		  "right extension enters only the new cells");
	auto d7 = computeFootprintDiff(makeSingleRowFootprint(0, 5, 10), makeSingleRowFootprint(0, 5, 8));
	CHECK(d7.exiting.size() == 2 && d7.exiting[0].x == 9 && d7.exiting[1].x == 10,
		  "right shrink exits only the dropped cells");

	// both sides at once
	auto d8 = computeFootprintDiff(makeSingleRowFootprint(0, 5, 10), makeSingleRowFootprint(0, 3, 12));
	CHECK(d8.entering.size() == 4 && d8.exiting.empty(), "both-side extension enters the 4 new cells");
	auto d9 = computeFootprintDiff(makeSingleRowFootprint(0, 5, 10), makeSingleRowFootprint(0, 7, 8));
	CHECK(d9.exiting.size() == 4 && d9.entering.empty(), "both-side shrink exits the 4 dropped cells");
}

static void testAnchorAndBiasHelpers()
{
	// Floor quantization across zero and negative coordinates.
	CHECK(streamingMovementAnchor(glm::vec3(0.f, 0.f, 0.f)) == glm::ivec2(0, 0), "anchor at origin");
	CHECK(streamingMovementAnchor(glm::vec3(3.9f, 0.f, -0.1f)) == glm::ivec2(0, -1), "anchor floors across zero");
	CHECK(streamingMovementAnchor(glm::vec3(-0.1f, 0.f, -4.1f)) == glm::ivec2(-1, -2),
		  "negative anchors floor symmetrically");
	CHECK(streamingMovementAnchor(glm::vec3(15.9f, 0.f, 16.1f)) == glm::ivec2(3, 4), "anchor cells are 4 blocks");

	// Bias normalization + epsilon comparison (no float-equality on the cap).
	CHECK(std::abs(normalizedStreamFrontBias(0.95f) - kSafeMaxStreamFrontBias) < 1e-6f,
		  "bias clamps to the unload-safe maximum");
	CHECK(std::abs(normalizedStreamFrontBias(0.9f) - kSafeMaxStreamFrontBias) < 1e-6f,
		  "legacy 0.9 cap clamps to the unload-safe maximum");
	CHECK(normalizedStreamFrontBias(-0.5f) == 0.f, "negative bias clamps to 0");
	CHECK(!streamFrontBiasChanged(0.3f, 0.30005f), "bias float noise below epsilon is ignored");
	CHECK(streamFrontBiasChanged(0.3f, 0.301f), "real bias change is detected");
	CHECK(!streamFrontBiasChanged(0.95f, 0.99f), "clamped bias values compare canonically");
}

static void testFrontBiasFitsUnloadRadius()
{
	// Architectural invariant: desired load footprint ⊆ unload hysteresis.
	// Ahead reach = viewDist / sqrt(1 - bias) must stay <= viewDist * 1.5.
	const float reachFactor = 1.0f / std::sqrt(1.0f - normalizedStreamFrontBias(kSafeMaxStreamFrontBias));
	CHECK(reachFactor <= kChunkUnloadDistanceFactor,
		  "max stream bias stays inside unload radius");
	static_assert(kSafeMaxStreamFrontBias < 1.0f - 1.0f / (kChunkUnloadDistanceFactor * kChunkUnloadDistanceFactor) + 1e-6f,
				  "safe bias cap respects the closed-form bound");

	const float rawBiases[] = {0.f, 0.30f, 0.55f, 0.6f, 0.9f, 0.99f};
	for (float raw : rawBiases)
	{
		const float norm = normalizedStreamFrontBias(raw);
		CHECK(norm >= 0.f && norm <= kSafeMaxStreamFrontBias + 1e-6f, "normalized bias within safe range");
		const float factor = 1.0f / std::sqrt(1.0f - norm);
		CHECK(factor <= kChunkUnloadDistanceFactor + 1e-4f, "every normalized bias keeps the reach inside unload");
	}
}

static void testSubtractStreamingStats()
{
	StreamingMaintenanceStats start;
	start.zeroWork = 100;
	start.incrementalUpdates = 20;
	start.headingRebuilds = 2;
	start.fullRebuilds = 1;
	start.queueSorts = 12;
	start.footprintRowsVisited = 500;
	start.enteringCandidates = 300;
	start.exitingCandidates = 280;
	start.unloadScans = 5;

	StreamingMaintenanceStats end;
	end.zeroWork = 180;
	end.incrementalUpdates = 35;
	end.headingRebuilds = 2;
	end.fullRebuilds = 3;
	end.queueSorts = 20;
	end.footprintRowsVisited = 900;
	end.enteringCandidates = 360;
	end.exitingCandidates = 355;
	end.unloadScans = 7;

	const auto d = subtractStreamingStats(end, start);
	CHECK(d.zeroWork == 80 && d.incrementalUpdates == 15, "delta: dispatch counters subtract");
	CHECK(d.headingRebuilds == 0 && d.fullRebuilds == 2, "delta: rebuild counters subtract");
	CHECK(d.queueSorts == 8, "delta: sorts subtract");
	CHECK(d.footprintRowsVisited == 400, "delta: rows subtract");
	CHECK(d.enteringCandidates == 60 && d.exitingCandidates == 75, "delta: candidate churn subtract");
	CHECK(d.unloadScans == 2, "delta: unload scans subtract");
	CHECK(d.maintenanceCalls() == 97, "delta: maintenance calls = zero+incr+heading+full");
}

static void testMinimalRenderDistanceFootprints()
{
	const glm::ivec3 chunk(3, 0, -2);
	for (int view : {16, 32})
	{
		const glm::vec3 pos(chunk.x * 16 + 5.f, 64.f, chunk.z * 16 + 9.f);
		const glm::vec2 fwd(1.f, 0.f);
		const auto fp = computeDesiredFootprintFull(chunk, pos, fwd, 0.35f, view);
		const auto expected = toCoordSet(computeDesiredChunkSetBruteForce(chunk, pos, fwd, 0.35f, view));
		CHECK(!expected.empty(), "minimal view desired set is non-empty");
		CHECK(toCoordSet(footprintToCoordList(fp)) == expected, "minimal view footprint matches brute force");
	}
}

static bool streamingPresetValuesEqual(const StreamingPresetValues &a, const StreamingPresetValues &b)
{
	return a.maxRenderDistance == b.maxRenderDistance && a.minRenderDistance == b.minRenderDistance &&
		   a.streamFrontBias == b.streamFrontBias && a.loadPerSec == b.loadPerSec &&
		   a.genPerSec == b.genPerSec && a.meshPerSec == b.meshPerSec &&
		   a.lightCachePerSec == b.lightCachePerSec && a.uploadPerSec == b.uploadPerSec &&
		   a.maxStreamMs == b.maxStreamMs;
}

static void testStreamingPresets()
{
	// Load-bearing invariant (issue #186): Balanced is EXACTLY the
	// RenderSettings default member initializers, field by field. If a
	// RenderSettings default changes, the Balanced literals must follow.
	{
		const RenderSettings def{};
		const StreamingPresetValues b = streamingPresetValues(StreamingQualityPreset::Balanced);
		CHECK(def.maxRenderDistance == b.maxRenderDistance, "Balanced maxRenderDistance == default");
		CHECK(def.minRenderDistance == b.minRenderDistance, "Balanced minRenderDistance == default");
		CHECK(def.streamFrontBias == b.streamFrontBias, "Balanced streamFrontBias == default");
		CHECK(def.loadPerSec == b.loadPerSec, "Balanced loadPerSec == default");
		CHECK(def.genPerSec == b.genPerSec, "Balanced genPerSec == default");
		CHECK(def.meshPerSec == b.meshPerSec, "Balanced meshPerSec == default");
		CHECK(def.lightCachePerSec == b.lightCachePerSec, "Balanced lightCachePerSec == default");
		CHECK(def.uploadPerSec == b.uploadPerSec, "Balanced uploadPerSec == default");
		CHECK(def.maxStreamMs == b.maxStreamMs, "Balanced maxStreamMs == default");
	}

	// The three presets must be pairwise distinct.
	const StreamingPresetValues con = streamingPresetValues(StreamingQualityPreset::Conservative);
	const StreamingPresetValues bal = streamingPresetValues(StreamingQualityPreset::Balanced);
	const StreamingPresetValues agg = streamingPresetValues(StreamingQualityPreset::Aggressive);
	CHECK(!streamingPresetValuesEqual(con, bal), "Conservative != Balanced");
	CHECK(!streamingPresetValuesEqual(con, agg), "Conservative != Aggressive");
	CHECK(!streamingPresetValuesEqual(bal, agg), "Balanced != Aggressive");

	const StreamingQualityPreset presets[] = {
		StreamingQualityPreset::Conservative,
		StreamingQualityPreset::Balanced,
		StreamingQualityPreset::Aggressive,
	};

	// Apply + truthful Custom detection: after apply the preset matches; a
	// single-field hand edit must break the match (exact ==, no epsilon).
	for (const StreamingQualityPreset p : presets)
	{
		RenderSettings rs{};
		applyStreamingPreset(rs, p);
		CHECK(matchesStreamingPreset(rs, p), "freshly applied preset matches itself");

		rs.maxRenderDistance += 1;
		CHECK(!matchesStreamingPreset(rs, p), "hand-edited maxRenderDistance trips Custom");
		applyStreamingPreset(rs, p);

		rs.minRenderDistance += 1;
		CHECK(!matchesStreamingPreset(rs, p), "hand-edited minRenderDistance trips Custom");
		applyStreamingPreset(rs, p);

		rs.streamFrontBias += 0.01f;
		CHECK(!matchesStreamingPreset(rs, p), "hand-edited streamFrontBias trips Custom");
		applyStreamingPreset(rs, p);

		rs.loadPerSec += 1;
		CHECK(!matchesStreamingPreset(rs, p), "hand-edited loadPerSec trips Custom");
		applyStreamingPreset(rs, p);

		rs.genPerSec += 1;
		CHECK(!matchesStreamingPreset(rs, p), "hand-edited genPerSec trips Custom");
		applyStreamingPreset(rs, p);

		rs.meshPerSec += 1;
		CHECK(!matchesStreamingPreset(rs, p), "hand-edited meshPerSec trips Custom");
		applyStreamingPreset(rs, p);

		rs.lightCachePerSec += 1;
		CHECK(!matchesStreamingPreset(rs, p), "hand-edited lightCachePerSec trips Custom");
		applyStreamingPreset(rs, p);

		rs.uploadPerSec += 1;
		CHECK(!matchesStreamingPreset(rs, p), "hand-edited uploadPerSec trips Custom");
		applyStreamingPreset(rs, p);

		rs.maxStreamMs += 0.01f;
		CHECK(!matchesStreamingPreset(rs, p), "hand-edited maxStreamMs trips Custom");
		applyStreamingPreset(rs, p);

		CHECK(matchesStreamingPreset(rs, p), "re-applying restores the exact preset");
	}

	// Every preset value must sit inside the documented UI slider ranges;
	// a preset outside its range would be un-representable in the UI.
	for (const StreamingQualityPreset p : presets)
	{
		const StreamingPresetValues v = streamingPresetValues(p);
		CHECK(v.maxRenderDistance >= 64 && v.maxRenderDistance <= 1024, "view distance within slider 64..1024");
		CHECK(v.minRenderDistance >= 32 && v.minRenderDistance <= 1024, "near range within slider 32..1024");
		CHECK(v.streamFrontBias >= 0.0f && v.streamFrontBias <= 0.55f, "front bias within slider 0..0.55");
		CHECK(v.loadPerSec >= 10 && v.loadPerSec <= 1000, "loadPerSec within slider 10..1000");
		CHECK(v.genPerSec >= 5 && v.genPerSec <= 800, "genPerSec within slider 5..800");
		CHECK(v.meshPerSec >= 5 && v.meshPerSec <= 600, "meshPerSec within slider 5..600");
		CHECK(v.lightCachePerSec >= 0 && v.lightCachePerSec <= 256, "lightCachePerSec within slider 0..256");
		CHECK(v.uploadPerSec >= 5 && v.uploadPerSec <= 800, "uploadPerSec within slider 5..800");
		CHECK(v.maxStreamMs >= 0.0f && v.maxStreamMs <= 16.0f, "maxStreamMs within slider 0..16");
	}
}

static void testClampedNearRenderDistance()
{
	CHECK(clampedNearRenderDistance(192, 512) == 192, "min <= max passes through");
	CHECK(clampedNearRenderDistance(600, 512) == 512, "min > max clamps to max");
	CHECK(clampedNearRenderDistance(512, 512) == 512, "min == max passes through");
	CHECK(clampedNearRenderDistance(32, 640) == 32, "small near range passes through");
	CHECK(clampedNearRenderDistance(-5, 100) == -5, "no extra floors: only min>max clamps");
}

static void testComputeCameraFarPlane()
{
	// Absolute floor: every view distance the UI supports (64..1024) resolves
	// below it, and degenerate inputs (0, negative) land on it too.
	for (const int d : {-100, -1, 0, 16, 64, 256, 512, 640, 1024})
		CHECK(computeCameraFarPlane(d) >= 4000.0f, "far plane keeps a >= 4000 floor for supported/degenerate distances");

	// Streaming invariant: the far plane must cover the unload reach plus the
	// chunk AABB diagonal plus the safety margin — terrain straight ahead is
	// never clipped before its chunk would unload, from any viewing angle.
	const float diag = std::sqrt(static_cast<float>(
		CHUNK_SIZE * CHUNK_SIZE + CHUNK_HEIGHT * CHUNK_HEIGHT + CHUNK_SIZE * CHUNK_SIZE));
	for (const int d : {64, 256, 512, 640, 1024, 2048, 4096, 8192})
	{
		const float reach = static_cast<float>(d) * kChunkUnloadDistanceFactor;
		CHECK(computeCameraFarPlane(d) > reach, "far plane exceeds the unload reach");
		if (computeCameraFarPlane(d) > 4000.0f)
			CHECK(computeCameraFarPlane(d) >= reach + diag + 127.9f,
				  "far plane above the floor covers unload reach + chunk AABB diagonal + safety");
	}

	// Monotone in the view distance; handles abnormal inputs cleanly (finite).
	float prev = -1.0f;
	for (int d = 0; d <= 8192; d = d == 0 ? 64 : d * 2)
	{
		const float fp = computeCameraFarPlane(d);
		CHECK(std::isfinite(fp), "far plane is finite");
		CHECK(fp >= prev, "far plane is monotonic in the view distance");
		prev = fp;
	}
}

/// Non-regression for the original far-plane clipping bug: a chunk sitting
/// between the OLD per-caller estimate (maxRenderDistance * 1.25) and the
/// unload reach must survive the projection that uses computeCameraFarPlane.
/// The projection below mirrors Camera::getProjectionMatrix's perspective
/// branch (glm::perspective, 80° FOV, near 0.1, GLM_FORCE_DEPTH_ZERO_TO_ONE).
static void testFarPlaneCoversBeyondLegacyEstimate()
{
	const int viewDistance = 512;
	const float legacyFar = static_cast<float>(viewDistance) * 1.25f; // 640 — the old ad-hoc estimate
	const float unifiedFar = computeCameraFarPlane(viewDistance);
	CHECK(unifiedFar > legacyFar, "unified far plane exceeds the old per-caller estimate");

	// Chunk straight ahead on the view axis, past the legacy estimate but
	// comfortably inside the streaming/unload reach (1.5 × 512 = 768) — the
	// exact geometry of the original bug (forward terrain vanishing before
	// peripheral terrain).
	const float chunkDist = 700.0f;
	CHECK(chunkDist > legacyFar && chunkDist < static_cast<float>(viewDistance) * kChunkUnloadDistanceFactor,
		  "test setup: chunk sits between the legacy far plane and the unload reach");

	const glm::vec3 eye(0.0f, 128.0f, 0.0f);
	const glm::mat4 view = glm::lookAt(eye, glm::vec3(0.0f, 128.0f, -1.0f), glm::vec3(0.0f, 1.0f, 0.0f));
	const float aspect = 16.0f / 9.0f;
	const glm::vec4 world(0.0f, 128.0f, -chunkDist, 1.0f); // straight ahead at eye height

	// OLD behavior: clipped by the far plane (NDC z past the depth range).
	{
		const glm::mat4 proj = glm::perspective(glm::radians(80.0f), aspect, 0.1f, legacyFar);
		const glm::vec4 clip = proj * view * world;
		CHECK(clip.w > 0.0f, "legacy probe stays in front of the camera");
		CHECK(clip.z / clip.w > 1.0f, "legacy estimate would clip the chunk (regression target)");
	}
	// NEW behavior: fully inside the frustum.
	{
		const glm::mat4 proj = glm::perspective(glm::radians(80.0f), aspect, 0.1f, unifiedFar);
		const glm::vec3 ndc = glm::vec3(proj * view * world) / (proj * view * world).w;
		CHECK(ndc.z >= 0.0f && ndc.z <= 1.0f, "chunk survives the unified far plane (ZERO_TO_ONE depth)");
		CHECK(std::abs(ndc.x) <= 1.0f && std::abs(ndc.y) <= 1.0f, "chunk is inside the side frustum planes");
	}
}

// matchingStreamingPreset (issue #191 review): the UI badge helper must
// report the exact matched preset, and nullopt for hand-edited settings.
static void testMatchingStreamingPreset()
{
	RenderSettings rs{};
	const auto balanced = matchingStreamingPreset(rs);
	CHECK(balanced.has_value() && *balanced == StreamingQualityPreset::Balanced,
		  "default settings match the Balanced preset");

	applyStreamingPreset(rs, StreamingQualityPreset::Aggressive);
	const auto aggressive = matchingStreamingPreset(rs);
	CHECK(aggressive.has_value() && *aggressive == StreamingQualityPreset::Aggressive,
		  "applied preset is detected");

	rs.meshPerSec += 1;
	CHECK(!matchingStreamingPreset(rs).has_value(), "single hand edit yields Custom (nullopt)");

	applyStreamingPreset(rs, StreamingQualityPreset::Conservative);
	const auto conservative = matchingStreamingPreset(rs);
	CHECK(conservative.has_value() && *conservative == StreamingQualityPreset::Conservative,
		  "restored preset is detected again");
}

// Issue #603: one shared age, reset by every unload, starved the whole queue.
static void testDeferredReleaseQueue()
{
	// Every entry waits exactly the full delay, whatever is pushed after it.
	for (const int perTick : {1, 5, 200})
	{
		DeferredReleaseQueue<int> queue;
		std::vector<int> pushedAt;
		size_t peak = 0, released = 0;
		bool early = false, ordered = true;
		int now = 0;
		const auto tick = [&] {
			++now;
			queue.tick([&](int id) {
				early |= now - pushedAt[static_cast<size_t>(id)] < static_cast<int>(kDeferredReleaseFrames);
				ordered &= static_cast<size_t>(id) == released;
				++released;
			});
		};
		for (int frame = 0; frame < 400; ++frame)
		{
			tick();
			for (int i = 0; i < perTick; ++i)
			{
				queue.push(static_cast<int>(pushedAt.size()));
				pushedAt.push_back(now);
			}
			peak = std::max(peak, queue.size());
		}
		CHECK(!early, "603: no entry is released before its own delay");
		CHECK(ordered, "603: entries are released once each, oldest first");
		const size_t rate = static_cast<size_t>(perTick);
		const size_t bound = rate <= kDeferredReleaseMinBatch
								 ? kDeferredReleaseFrames * rate
								 : (kDeferredReleaseBacklogDivisor + kDeferredReleaseFrames + 1) * rate;
		CHECK(peak <= bound, "603: sustained pushes keep the queue bounded");
		for (int i = 0; i < 100; ++i)
			tick();
		CHECK(queue.size() == 0 && released == pushedAt.size(), "603: the queue drains completely");
	}

	// A mass unload matures together but is released over several ticks.
	DeferredReleaseQueue<int> burst;
	for (int i = 0; i < 4000; ++i)
		burst.push(i);
	const auto ignore = [](int) {};
	CHECK(burst.tick(ignore) == 0 && burst.tick(ignore) == 0, "603: burst waits the full delay");
	CHECK(burst.tick(ignore) == 4000 / kDeferredReleaseBacklogDivisor, "603: burst batch is limited");
	int ticks = 1;
	while (burst.size() > 0 && ticks < 100)
	{
		burst.tick(ignore);
		++ticks;
	}
	CHECK(burst.size() == 0 && ticks <= 30, "603: burst backlog drains quickly");

	burst.push(1);
	size_t drained = 0;
	burst.drainAll([&](int) { ++drained; });
	CHECK(drained == 1 && burst.size() == 0, "603: teardown ignores the delay");
}

int main()
{
	testDeferredReleaseQueue();
	testLoadPriorityNearestFirst();
	testPruneFarLoads();
	testFrontBiasedLoadDistance();
	testCaveYRangeBounds();
	testSurfaceNoiseBand();
	testChunkYFillBoundsCoversSeaLevel();
	testRemainingBudget();
	testTerrainBoundedGeneration();
	testOceanWaterNotClippedByCaveYBound();
	testIceSpikeVegetationReachable();
	testDeterministicIncrementalFootprintAgainstBruteForce();
	testFootprintDiffUnits();
	testAnchorAndBiasHelpers();
	testFrontBiasFitsUnloadRadius();
	testSubtractStreamingStats();
	testMinimalRenderDistanceFootprints();
	testStreamingPresets();
	testMatchingStreamingPreset();
	testClampedNearRenderDistance();
	testPoolCapacityEstimate();
	testChunkPoolGrowStep();
	testComputeCameraFarPlane();
	testFarPlaneCoversBeyondLegacyEstimate();

	if (testmain::fails != 0)
	{
		std::cerr << testmain::fails << " check(s) failed\n";
		return 1;
	}
	std::cout << "PASS: stream optimization helpers + bounded terrain gen + ocean water + pool estimate/growth + ice spikes + incremental footprint vs brute force\n";
	return 0;
}
