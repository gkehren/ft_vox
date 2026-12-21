// Terrain generation: determinism, cross-chunk border consistency, world invariants.
// Also provides an opt-in biome histogram calibration tool:
//   ./test_terrain --histogram [size] [step]   (default 2048 blocks, step 4)
#include <Chunk/TerrainGenerator.hpp>
#include "TerrainAtlas.hpp"
#include "Pass4Occupancy.hpp"
#include "WorldgenAnalyzer.hpp"
#include <Chunk/ChunkBorders.hpp>
#include <Renderer/MinecraftTextures.hpp>

#include <algorithm>
#include <atomic>
#include <barrier>
#include <array>
#include <bit>
#include <chrono>
#include <fstream>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstdio>
#include <cstring>
#include <future>
#include <iostream>
#include <limits>
#include <map>
#include <queue>
#include <set>
#include <string>
#include <thread>
#include <vector>


#include "TestMain.hpp"

// ---------------------------------------------------------------------------
// Helpers
// ---------------------------------------------------------------------------

static int borderIndex(int lx, int y, int lz)
{
	return (y + 1) * 18 * 18 + (lz + 1) * 18 + (lx + 1);
}

static int voxelIndex(int x, int y, int z)
{
	return y * CHUNK_SIZE * CHUNK_SIZE + z * CHUNK_SIZE + x;
}

/// Core-only underground writes omitted from the 1-thick neighbor shell.
/// Since Phase I (#347), ores are no longer generated from chunk-local
/// candidates: they replay deterministic world-space source cells across
/// chunk boundaries, and only their voxel writes (along with cave decorations
/// such as dripstone, moss, and magma) remain restricted to the chunk core.
/// This exception preserves the meshing tolerance for those core-only writes
/// without masking carving or fluid divergences.
static bool isChunkLocalFeature(uint8_t raw)
{
	switch (static_cast<TextureType>(raw))
	{
	case COAL_ORE:
	case COPPER_ORE:
	case DIAMOND_ORE:
	case EMERALD_ORE:
	case GOLD_ORE:
	case IRON_ORE:
	case LAPIS_ORE:
	case REDSTONE_ORE:
	case DEEPSLATE_COAL_ORE:
	case DEEPSLATE_COPPER_ORE:
	case DEEPSLATE_DIAMOND_ORE:
	case DEEPSLATE_EMERALD_ORE:
	case DEEPSLATE_GOLD_ORE:
	case DEEPSLATE_IRON_ORE:
	case DEEPSLATE_LAPIS_ORE:
	case DEEPSLATE_REDSTONE_ORE:
	case DRIPSTONE_BLOCK:
	case MAGMA:
	case MOSS_BLOCK:
		return true;
	default:
		return false;
	}
}

static bool isCompatibleCoreOnlyShellOverwrite(uint8_t expectedShell, uint8_t actualCore)
{
	if (!isChunkLocalFeature(actualCore))
		return false;
	const TextureType shell = static_cast<TextureType>(expectedShell);
	if (shell == WATER || shell == LAVA)
		return false;
	if (static_cast<TextureType>(actualCore) == DRIPSTONE_BLOCK)
		return shell == AIR;
	return shell != AIR;
}

// ---------------------------------------------------------------------------
// Biome config initialization (issue #81)
// ---------------------------------------------------------------------------

/// Sanity net for a config read from getBiomeConfig(): a torn or partially
/// applied initialization would surface as out-of-range fields. It is NOT a
/// proof of race-free initialization on its own — that guarantee comes from
/// std::call_once plus the ThreadSanitizer run in the cpu-boundary workflow's
/// `tsan` job (review §4.12; TSan is unavailable under MSVC, hence Linux).
/// The standalone TerrainGeneration fixture is excluded from that job (its
/// TSan slowdown exceeds the test timeout — expected, not a race); the
/// call_once path is exercised there via the multithreaded HeadlessRunner.
static bool isValidBiomeConfig(const BiomeConfig &cfg)
{
	return cfg.subsurfaceDepth >= 0 && cfg.subsurfaceDepth <= 16 &&
		   cfg.treeDensity >= 0.0f && cfg.treeDensity <= 1.0f &&
		   cfg.bushDensity >= 0.0f && cfg.bushDensity <= 1.0f &&
		   cfg.rockDensity >= 0.0f && cfg.rockDensity <= 1.0f &&
		   cfg.fallenLogDensity >= 0.0f && cfg.fallenLogDensity <= 1.0f &&
		   cfg.surfacePerturbAmp >= 0.0f && cfg.surfacePerturbAmp <= 16.0f &&
		   cfg.surfaceBlock >= TextureType::BEDROCK &&
		   cfg.surfaceBlock < TextureType::COUNT &&
		   cfg.subsurfaceBlock >= TextureType::BEDROCK &&
		   cfg.subsurfaceBlock < TextureType::COUNT &&
		   cfg.underwaterBlock >= TextureType::BEDROCK &&
		   cfg.underwaterBlock < TextureType::COUNT &&
		   std::isfinite(cfg.grassColor.x) && std::isfinite(cfg.grassColor.y) &&
		   std::isfinite(cfg.grassColor.z) &&
		   std::isfinite(cfg.foliageColor.x) && std::isfinite(cfg.foliageColor.y) &&
		   std::isfinite(cfg.foliageColor.z);
}

/// Member-wise equality of two biome configs. Configs are built from
/// deterministic literals, so exact float comparison is correct (no
/// epsilon). Member-wise rather than memcmp to stay independent of any
/// padding bytes in the struct.
static bool sameBiomeConfig(const BiomeConfig &a, const BiomeConfig &b)
{
	return a.surfaceBlock == b.surfaceBlock &&
		   a.subsurfaceBlock == b.subsurfaceBlock &&
		   a.underwaterBlock == b.underwaterBlock &&
		   a.subsurfaceDepth == b.subsurfaceDepth &&
		   a.treeDensity == b.treeDensity &&
		   a.bushDensity == b.bushDensity &&
		   a.rockDensity == b.rockDensity &&
		   a.fallenLogDensity == b.fallenLogDensity &&
		   a.grassColor == b.grassColor &&
		   a.foliageColor == b.foliageColor &&
		   a.hasSnow == b.hasSnow &&
		   a.hasCacti == b.hasCacti &&
		   a.surfacePerturbAmp == b.surfacePerturbAmp;
}

/// First access to getBiomeConfig() from many threads at once must be
/// race-free: std::call_once is the only synchronization and there is no
/// separate initialized flag. A std::barrier releases all workers at the
/// same logical instant (no sleep/yield timing games), and every thread's
/// very first lookup targets the same biome so the single call_once really
/// is contended. This must run before anything else constructs a
/// TerrainGenerator so initialization is genuinely first triggered
/// concurrently, not by a prior single-threaded call.
static void testBiomeConfigConcurrentInit()
{
	constexpr int kThreads = 8;
	constexpr int kSweeps = 64;

	// Wave 1: barrier-synchronized concurrent first access.
	std::atomic<int> invalid{0};
	{
		std::barrier start{kThreads};
		std::vector<std::thread> threads;
		threads.reserve(kThreads);
		for (int t = 0; t < kThreads; ++t)
		{
			threads.emplace_back([&start, &invalid]() {
				start.arrive_and_wait();

				// Real concurrent first access: all threads hit the same
				// getBiomeConfig() / std::call_once at the same instant.
				if (!isValidBiomeConfig(
						TerrainGenerator::getBiomeConfig(BIOME_PLAINS)))
					++invalid;

				for (int sweep = 0; sweep < kSweeps; ++sweep)
				{
					for (int b = 0; b < BIOME_COUNT; ++b)
					{
						const BiomeConfig &cfg = TerrainGenerator::getBiomeConfig(
							static_cast<BiomeType>(b));
						if (!isValidBiomeConfig(cfg))
							++invalid;
					}
				}
			});
		}
		for (auto &thread : threads)
			thread.join();
	}
	CHECK(invalid.load() == 0, "concurrent first access returned invalid biome configs");

	// Wave 2: after initialization, every thread must observe member-wise
	// identical configs for all biomes — identical and complete, as before
	// the change.
	std::vector<BiomeConfig> reference;
	reference.reserve(BIOME_COUNT);
	for (int b = 0; b < BIOME_COUNT; ++b)
		reference.push_back(TerrainGenerator::getBiomeConfig(static_cast<BiomeType>(b)));

	std::atomic<int> mismatches{0};
	{
		std::vector<std::thread> threads;
		threads.reserve(kThreads);
		for (int t = 0; t < kThreads; ++t)
		{
			threads.emplace_back([&reference, &mismatches]() {
				for (int b = 0; b < BIOME_COUNT; ++b)
				{
					const BiomeConfig &cfg = TerrainGenerator::getBiomeConfig(
						static_cast<BiomeType>(b));
					if (!sameBiomeConfig(cfg, reference[b]))
						++mismatches;
				}
			});
		}
		for (auto &thread : threads)
			thread.join();
	}
	CHECK(mismatches.load() == 0, "biome configs differ between threads after init");

	std::cout << "biome configs: " << kThreads
			  << " barrier-synchronized threads hit the same first lookup, "
			  << kSweeps << " sweeps of all " << BIOME_COUNT
			  << " biomes, member-wise identical across threads afterwards\n";
}

// ---------------------------------------------------------------------------
// Determinism
// ---------------------------------------------------------------------------

static void expectChunkDataEqual(const ChunkData &a, const ChunkData &b, const char *label)
{
	CHECK(a.voxels.size() == b.voxels.size(), label);
	CHECK(std::memcmp(a.voxels.data(), b.voxels.data(),
					  a.voxels.size() * sizeof(Voxel)) == 0,
		  "voxels differ");
	CHECK(std::memcmp(a.borderVoxels.data(), b.borderVoxels.data(),
					  a.borderVoxels.size() * sizeof(uint8_t)) == 0,
		  "border voxels differ");
	CHECK(std::memcmp(a.biomes.data(), b.biomes.data(),
					  a.biomes.size() * sizeof(BiomeType)) == 0,
		  "biomes differ");
	CHECK(std::memcmp(a.heightMap.data(), b.heightMap.data(),
					  a.heightMap.size() * sizeof(int)) == 0,
		  "heightMap differs");
	CHECK(std::memcmp(a.grassColors.data(), b.grassColors.data(),
					  a.grassColors.size() * sizeof(uint32_t)) == 0,
		  "grassColors differ");
	CHECK(std::memcmp(a.foliageColors.data(), b.foliageColors.data(),
					  a.foliageColors.size() * sizeof(uint32_t)) == 0,
		  "foliageColors differ");
}

static void testDeterminismSameSeed()
{
	constexpr int kSeed = 4242;
	// Two independent generator instances must produce byte-identical chunks.
	TerrainGenerator genA(kSeed);
	TerrainGenerator genB(kSeed);

	const int coords[][2] = {
		{0, 0},
		{160, -80},
		{-320, 4000},
		{1024, 1024},
	};
	for (const auto &c : coords)
	{
		ChunkData a = genA.generateChunk(c[0], c[1]);
		ChunkData b = genB.generateChunk(c[0], c[1]);
		expectChunkDataEqual(a, b, "same-seed determinism");
	}

	// Order independence: regenerating a chunk after others must give the same
	// result (guards against thread-local scratch buffer aliasing).
	ChunkData first = genA.generateChunk(0, 0);
	genA.generateChunk(160, -80);
	genA.generateChunk(-320, 4000);
	ChunkData second = genA.generateChunk(0, 0);
	expectChunkDataEqual(first, second, "generation order independence");

	std::cout << "determinism: same seed -> identical ChunkData on 4 chunks\n";
}

static void testDifferentSeedsDiffer()
{
	TerrainGenerator genA(1);
	TerrainGenerator genB(2);
	ChunkData a = genA.generateChunk(0, 0);
	ChunkData b = genB.generateChunk(0, 0);
	CHECK(std::memcmp(a.voxels.data(), b.voxels.data(),
					  a.voxels.size() * sizeof(Voxel)) != 0,
		  "different seeds should produce different terrain");
}

// ---------------------------------------------------------------------------
// Border consistency (deterministic terrain shells across chunk edges)
// ---------------------------------------------------------------------------

struct EdgeStats
{
	int compared = 0;
	int skips = 0;
};

/// Compare one owner shell edge against the matching neighbor column/row.
/// varyZ: edge runs along Z (E/W faces) when true, along X (S/N faces) otherwise.
static EdgeStats checkEdge(const ChunkData &owner, int shellLx, int shellLz,
						   const ChunkData &nbr, int nx, int nz,
						   bool varyZ, const char *label)
{
	EdgeStats stats;
	int reported = 0;
	for (int y = 0; y < CHUNK_HEIGHT; ++y)
	{
		for (int i = 0; i < CHUNK_SIZE; ++i)
		{
			const int lx = varyZ ? shellLx : i;
			const int lz = varyZ ? i : shellLz;
			const uint8_t expected = owner.borderVoxels[borderIndex(lx, y, lz)];
			const uint8_t actual = varyZ ? nbr.voxels[voxelIndex(nx, y, i)].type
										 : nbr.voxels[voxelIndex(i, y, nz)].type;
			++stats.compared;
			if (expected == actual)
				continue;
			if (isCompatibleCoreOnlyShellOverwrite(expected, actual))
			{
				++stats.skips; // core-only ore or cave decoration overwrote matching host/air
				continue;
			}
			if (reported < 5)
			{
				std::cerr << "FAIL: " << label << " mismatch at y=" << y << " i=" << i
						  << " shell=" << static_cast<int>(expected)
						  << " neighbor=" << static_cast<int>(actual) << "\n";
				++reported;
			}
			++testmain::fails;
		}
	}
	return stats;
}

// ---------------------------------------------------------------------------
// Generation into caller-owned storage (issue #78)
// ---------------------------------------------------------------------------

struct TargetBuffers
{
	std::vector<Voxel> voxels;
	ChunkNeighborBorders borders;
	std::array<BiomeType, CHUNK_SIZE * CHUNK_SIZE> biomes{};
	std::array<int, CHUNK_SIZE * CHUNK_SIZE> heightMap{};
	std::array<uint32_t, CHUNK_SIZE * CHUNK_SIZE> grass{};
	std::array<uint32_t, CHUNK_SIZE * CHUNK_SIZE> foliage{};

	TargetBuffers() : voxels(CHUNK_VOLUME) {}

	ChunkGenerationTarget target()
	{
		return ChunkGenerationTarget{
			.voxels = std::span<Voxel, CHUNK_VOLUME>(voxels),
			.borders = &borders,
			.biomes = biomes, .heightMap = heightMap,
			.grassColors = grass, .foliageColors = foliage};
	}

	void poison()
	{
		std::fill(voxels.begin(), voxels.end(), Voxel{static_cast<uint8_t>(0xAA)});
		borders.west.fill(static_cast<uint8_t>(0xFF));
		borders.east.fill(static_cast<uint8_t>(0xFF));
		borders.south.fill(static_cast<uint8_t>(0xFF));
		borders.north.fill(static_cast<uint8_t>(0xFF));
		borders.cornerSW.fill(static_cast<uint8_t>(0xFF));
		borders.cornerSE.fill(static_cast<uint8_t>(0xFF));
		borders.cornerNW.fill(static_cast<uint8_t>(0xFF));
		borders.cornerNE.fill(static_cast<uint8_t>(0xFF));
		// Byte-level poison (CI UBSan fix): filling with static_cast<BiomeType>
		// (0x7F) loads an out-of-range enum value, which -fsanitize=enum flags.
		// memset writes the same distinctive 0x7F sentinel pattern without
		// constructing an invalid BiomeType; generation must overwrite it all.
		std::memset(biomes.data(), 0x7F, biomes.size() * sizeof(BiomeType));
		heightMap.fill(-123456);
		grass.fill(0xDEADBEEFu);
		foliage.fill(0xDEADBEEFu);
	}
};

/// Byte-compare the raw buffers (voxels/shell are byte-oriented: Voxel is a
/// single uint8_t) and semantically compare the typed arrays via
/// std::equal - portable and independent of representation.
static bool chunkDataMatchesTarget(const ChunkData &reference, const TargetBuffers &buffers)
{
	// Compact borders vs the dense owning-path shell: walk every padded
	// coordinate (faces + corners; vertical padding rows are AIR in both).
	bool bordersMatch = true;
	for (int y = -1; bordersMatch && y <= static_cast<int>(CHUNK_HEIGHT); ++y)
		for (int z = -1; z <= static_cast<int>(CHUNK_SIZE) && bordersMatch; ++z)
			for (int x = -1; x <= static_cast<int>(CHUNK_SIZE); ++x)
			{
				const uint8_t dense = reference.borderVoxels[
					(y + 1) * 18 * 18 + (z + 1) * 18 + (x + 1)];
				{
				if (x >= 0 && x < static_cast<int>(CHUNK_SIZE) &&
					z >= 0 && z < static_cast<int>(CHUNK_SIZE))
					continue; // in-chunk coordinate: not border data
				if (buffers.borders.at(x, y, z) != dense)
				{
					bordersMatch = false;
					break;
				}
			}
			}
	return bordersMatch &&
		   std::memcmp(reference.voxels.data(), buffers.voxels.data(),
					   CHUNK_VOLUME * sizeof(Voxel)) == 0 &&
		   std::equal(reference.biomes.begin(), reference.biomes.end(),
					  buffers.biomes.begin()) &&
		   std::equal(reference.heightMap.begin(), reference.heightMap.end(),
					  buffers.heightMap.begin()) &&
		   std::equal(reference.grassColors.begin(), reference.grassColors.end(),
					  buffers.grass.begin()) &&
		   std::equal(reference.foliageColors.begin(), reference.foliageColors.end(),
					  buffers.foliage.begin());
}

/// generateChunkInto (the streaming hot path) must reproduce the owning
/// generateChunk byte-for-byte, fully reset reused storage (no data may leak
/// from a previously generated chunk), and stay deterministic when driven
/// concurrently from per-thread generators.
static void testGenerateChunkIntoTarget()
{
	constexpr int kSeed = 777;
	TerrainGenerator gen(kSeed);
	const int coords[][2] = {
		{0, 0}, {CHUNK_SIZE, -CHUNK_SIZE}, {-5 * CHUNK_SIZE, 3 * CHUNK_SIZE}, {160, -80}};

	// 1) Fresh-buffer equivalence with the owning path.
	for (const auto &coord : coords)
	{
		const ChunkData reference = gen.generateChunk(coord[0], coord[1]);
		TargetBuffers buffers;
		gen.generateChunkInto(coord[0], coord[1], buffers.target());
		CHECK(chunkDataMatchesTarget(reference, buffers),
			  "generateChunkInto matches owning generateChunk");
	}

	// 2) Pool-like reuse: poisoned storage from a previous generation must
	// be fully overwritten - every field, every voxel - and successive
	// generations into the SAME buffers through very different terrain
	// (far-apart coords) must each match the owning path exactly. Buffer
	// capacity must never change: generateChunkInto() may not reallocate.
	TargetBuffers reused;
	reused.poison();
	const size_t voxelCapacity = reused.voxels.capacity();

	const int reuseCoords[][2] = {
		{64, 96}, {4096, -4096}, {-8192, 8192}};
	for (const auto &coord : reuseCoords)
	{
		gen.generateChunkInto(coord[0], coord[1], reused.target());
		const ChunkData reference = gen.generateChunk(coord[0], coord[1]);
		CHECK(chunkDataMatchesTarget(reference, reused),
			  "poisoned reuse leaves no leaked data");
	}
	CHECK(reused.voxels.capacity() == voxelCapacity,
		  "reused voxel capacity stable across generations");
	CHECK(ChunkNeighborBorders{}.west.size() == CHUNK_HEIGHT * CHUNK_SIZE,
		  "compact border block carries all face samples");

	// 3) Concurrent generation into per-thread buffers (thread-local
	// generators) must match the sequential owning path.
	const std::pair<int, int> threaded[] = {
		{0, 0}, {CHUNK_SIZE, -CHUNK_SIZE}, {-160, 96}, {512, 512}};
	std::vector<ChunkData> references;
	references.reserve(std::size(threaded));
	for (const auto &coord : threaded)
		references.push_back(gen.generateChunk(coord.first, coord.second));

	std::vector<std::future<bool>> futures;
	futures.reserve(std::size(threaded));
	for (size_t reverse = std::size(threaded); reverse-- > 0;)
	{
		futures.push_back(std::async(std::launch::async,
			[&references, &threaded, reverse]() {
				TargetBuffers local;
				TerrainGenerator::getThreadLocal(kSeed).generateChunkInto(
					threaded[reverse].first, threaded[reverse].second,
					local.target());
				return chunkDataMatchesTarget(references[reverse], local);
			}));
	}
	bool concurrentOk = true;
	for (auto &future : futures)
		concurrentOk = future.get() && concurrentOk;
	CHECK(concurrentOk, "concurrent generateChunkInto matches owning path");

	std::cout << "generateChunkInto: byte-identical on " << std::size(coords)
			  << " chunks, poisoned reuse fully reset across "
			  << std::size(reuseCoords) << " sequential coords, capacities stable, "
			  << std::size(threaded) << " concurrent chunks match\n";
}

static void testSteepDivide()
{
	// A five-block step straddles the east shell below the 200-block summit.
	TerrainGenerator gen(1337);
	const auto east = gen.generateChunk(-2304, -1648);
	const auto west = gen.generateChunk(-2320, -1648);
	checkEdge(west, CHUNK_SIZE, 0, east, 0, 0, true, "divide east");
	checkEdge(east, -1, 0, west, CHUNK_SIZE - 1, 0, true, "divide west");
	const auto left = gen.getTerrainSample(-2305, -1637);
	const auto right = gen.getTerrainSample(-2304, -1637);
	CHECK(left.postErosionHeight - right.postErosionHeight >= 4, "steep seam remains steep");
	CHECK(left.biome == west.biomes[11 * CHUNK_SIZE + 15] &&
		  right.biome == east.biomes[11 * CHUNK_SIZE], "steep seam query parity");
	TerrainGenerator::resetDiagnosticCaches();
	const auto replay = gen.generateChunk(-2304, -1648);
	expectChunkDataEqual(east, replay, "steep divide order");
}

static void testBorderConsistency()
{
	constexpr int kSeed = 777;
	TerrainGenerator gen(kSeed);

	// 2x2 neighborhood (block-space origins)
	ChunkData A = gen.generateChunk(0, 0);
	ChunkData B = gen.generateChunk(CHUNK_SIZE, 0);	 // East of A
	ChunkData C = gen.generateChunk(0, CHUNK_SIZE);	 // North of A
	ChunkData D = gen.generateChunk(CHUNK_SIZE, CHUNK_SIZE); // NE diagonal

	int totalSkips = 0;
	int totalCompared = 0;
	auto acc = [&](EdgeStats s) {
		totalCompared += s.compared;
		totalSkips += s.skips;
	};

	// A.east (lx=16) vs B column x=0 ; B.west (lx=-1) vs A column x=15
	acc(checkEdge(A, CHUNK_SIZE, 0, B, 0, 0, true, "A.east==B.x0"));
	acc(checkEdge(B, -1, 0, A, CHUNK_SIZE - 1, 0, true, "B.west==A.x15"));
	// A.north (lz=16) vs C row z=0 ; C.south (lz=-1) vs A row z=15
	acc(checkEdge(A, 0, CHUNK_SIZE, C, 0, 0, false, "A.north==C.z0"));
	acc(checkEdge(C, 0, -1, A, 0, CHUNK_SIZE - 1, false, "C.south==A.z15"));
	// B.north vs D row z=0 ; C.east vs D column x=0
	acc(checkEdge(B, 0, CHUNK_SIZE, D, 0, 0, false, "B.north==D.z0"));
	acc(checkEdge(C, CHUNK_SIZE, 0, D, 0, 0, true, "C.east==D.x0"));
	// Corner: A NE corner shell cell (lx=16, lz=16) vs D column (x=0, z=0)
	{
		EdgeStats s;
		for (int y = 0; y < CHUNK_HEIGHT; ++y)
		{
			const uint8_t expected = A.borderVoxels[borderIndex(CHUNK_SIZE, y, CHUNK_SIZE)];
			const uint8_t actual = D.voxels[voxelIndex(0, y, 0)].type;
			++s.compared;
			if (expected == actual)
				continue;
			if (isCompatibleCoreOnlyShellOverwrite(expected, actual))
			{
				++s.skips;
				continue;
			}
			CHECK(false, "A.cornerNE==D.(0,0) mismatch");
		}
		acc(s);
	}

	// Vegetation/ore skips must stay rare; everything else matched exactly.
	CHECK(totalSkips < totalCompared / 20,
		  "too many vegetation/ore overwrites on shared edges (<5% expected)");
	std::cout << "borders: " << totalCompared << " cells compared, " << totalSkips
			  << " vegetation/ore skips\n";
}

// ---------------------------------------------------------------------------
// Cross-chunk vegetation: trunks may root in border columns (previously
// impossible — placers refused any trunk within canopyMargin of the edge,
// leaving tree-free bands along every chunk border).
// ---------------------------------------------------------------------------

static bool isLogType(uint8_t raw)
{
	switch (static_cast<TextureType>(raw))
	{
	case OAK_LOG:
	case BIRCH_LOG:
	case SPRUCE_LOG:
	case JUNGLE_LOG:
	case ACACIA_LOG:
	case DARK_OAK_LOG:
	case CHERRY_LOG:
	case MANGROVE_LOG:
		return true;
	default:
		return false;
	}
}

struct WalkabilitySummary
{
	int spatialComponents{0};
	int spatialLargest{0};
	int walkablePositions{0};
	int walkableComponents{0};
	int walkableLargest{0};
	double walkableLargestShare{0.0};
	int walkableMaxHorizSpanSq{0};
	std::vector<int> spatialLabels;
	std::vector<int> walkableLabels;
};

static WalkabilitySummary analyzeWalkabilityGrid(const std::vector<TextureType> &grid,
												 int w, int h, int d,
												 int yMin = 1, int yMax = -1)
{
	if (yMax < 0)
		yMax = h - 1;
	auto idx = [w, d](int x, int y, int z) {
		return (y * d + z) * w + x;
	};
	auto isDryAir = [](TextureType t) { return t == AIR; };
	auto isSolid = [](TextureType t) { return t != AIR && t != WATER && t != LAVA; };

	const int total = w * h * d;
	WalkabilitySummary out{};
	out.spatialLabels.assign(static_cast<size_t>(total), 0);
	out.walkableLabels.assign(static_cast<size_t>(total), 0);

	// 1. Spatial 6-connected 2-high dry clearance (preserving existing connectivity definition).
	std::vector<uint8_t> clear2(static_cast<size_t>(total), 0);
	for (int y = yMin; y < yMax; ++y)
		for (int z = 0; z < d; ++z)
			for (int x = 0; x < w; ++x)
				if (isDryAir(grid[idx(x, y, z)]) && isDryAir(grid[idx(x, y + 1, z)]))
					clear2[idx(x, y, z)] = 1;

	std::queue<int> q;
	for (int y = yMin; y < yMax; ++y)
		for (int z = 0; z < d; ++z)
			for (int x = 0; x < w; ++x)
			{
				const int s = idx(x, y, z);
				if (!clear2[s] || out.spatialLabels[s] != 0)
					continue;
				++out.spatialComponents;
				const int comp = out.spatialComponents;
				out.spatialLabels[s] = comp;
				q.push(s);
				int size = 0;
				while (!q.empty())
				{
					const int cur = q.front();
					q.pop();
					++size;
					const int cy = cur / (w * d);
					const int rem = cur % (w * d);
					const int cz = rem / w;
					const int cx = rem % w;
					const int nbs[6][3] = {
						{cx - 1, cy, cz}, {cx + 1, cy, cz},
						{cx, cy, cz - 1}, {cx, cy, cz + 1},
						{cx, cy - 1, cz}, {cx, cy + 1, cz},
					};
					for (const auto &nb : nbs)
					{
						if (nb[0] < 0 || nb[0] >= w || nb[2] < 0 || nb[2] >= d ||
							nb[1] < yMin || nb[1] >= yMax)
							continue;
						const int ni = idx(nb[0], nb[1], nb[2]);
						if (clear2[ni] && out.spatialLabels[ni] == 0)
						{
							out.spatialLabels[ni] = comp;
							q.push(ni);
						}
					}
				}
				out.spatialLargest = std::max(out.spatialLargest, size);
			}

	// 2. Walkable connectivity: 2-block dry air + solid floor underneath,
	// 4-neighbor horizontal moves with |dy| <= 1 and jump headroom (y + 2 dry air).
	std::vector<uint8_t> walk(static_cast<size_t>(total), 0);
	for (int y = yMin; y < yMax; ++y)
		for (int z = 0; z < d; ++z)
			for (int x = 0; x < w; ++x)
				if (clear2[idx(x, y, z)] && isSolid(grid[idx(x, y - 1, z)]))
				{
					walk[idx(x, y, z)] = 1;
					++out.walkablePositions;
				}

	for (int y = yMin; y < yMax; ++y)
		for (int z = 0; z < d; ++z)
			for (int x = 0; x < w; ++x)
			{
				const int s = idx(x, y, z);
				if (!walk[s] || out.walkableLabels[s] != 0)
					continue;
				++out.walkableComponents;
				const int comp = out.walkableComponents;
				out.walkableLabels[s] = comp;
				q.push(s);
				int size = 0;
				int minX = x, maxX = x, minZ = z, maxZ = z;
				while (!q.empty())
				{
					const int cur = q.front();
					q.pop();
					++size;
					const int cy = cur / (w * d);
					const int rem = cur % (w * d);
					const int cz = rem / w;
					const int cx = rem % w;
					minX = std::min(minX, cx);
					maxX = std::max(maxX, cx);
					minZ = std::min(minZ, cz);
					maxZ = std::max(maxZ, cz);

					const int dirs[4][2] = {{-1, 0}, {1, 0}, {0, -1}, {0, 1}};
					for (const auto &dir : dirs)
					{
						const int nx = cx + dir[0];
						const int nz = cz + dir[1];
						if (nx < 0 || nx >= w || nz < 0 || nz >= d)
							continue;
						for (int dy : {-1, 0, 1})
						{
							const int ny = cy + dy;
							if (ny < yMin || ny >= yMax)
								continue;
							const int ni = idx(nx, ny, nz);
							if (!walk[ni] || out.walkableLabels[ni] != 0)
								continue;
							// Jumping up 1 block requires headroom at source (cy + 2).
							if (dy == 1 && (cy + 2 >= h || !isDryAir(grid[idx(cx, cy + 2, cz)])))
								continue;
							// Symmetric step-down requires headroom at target (cy + 1).
							if (dy == -1 && (cy + 1 >= h || !isDryAir(grid[idx(nx, cy + 1, nz)])))
								continue;
							out.walkableLabels[ni] = comp;
							q.push(ni);
						}
					}
				}
				if (size > out.walkableLargest)
				{
					out.walkableLargest = size;
					const int dx = maxX - minX;
					const int dz = maxZ - minZ;
					out.walkableMaxHorizSpanSq = dx * dx + dz * dz;
				}
			}

	out.walkableLargestShare = out.walkablePositions > 0
		? static_cast<double>(out.walkableLargest) / static_cast<double>(out.walkablePositions)
		: 0.0;
	return out;
}

static void testWalkabilityFixtures()
{
	constexpr int W = 12, H = 12, D = 5;
	auto idx = [](int x, int y, int z) { return (y * D + z) * W + x; };
	auto makeSolid = [&]() { return std::vector<TextureType>(static_cast<size_t>(W * H * D), STONE); };

	// 1. Horizontal gallery with solid support -> walkable
	{
		auto g = makeSolid();
		for (int x = 1; x <= 10; ++x)
			for (int y = 2; y <= 3; ++y)
				g[idx(x, y, 2)] = AIR;
		const auto s = analyzeWalkabilityGrid(g, W, H, D, 1, H - 1);
		CHECK(s.spatialComponents == 1 && s.walkableComponents == 1 &&
				  s.walkableLabels[idx(1, 2, 2)] == s.walkableLabels[idx(10, 2, 2)] &&
				  s.walkableLabels[idx(1, 2, 2)] != 0,
			  "fixture 1: horizontal gallery with support is walkable");
	}

	// 2. Gallery with climbable 1-block steps and headroom -> walkable
	{
		auto g = makeSolid();
		for (int x = 1; x <= 10; ++x)
		{
			const int floorY = 2 + std::max(0, (x - 3) / 2);
			for (int y = floorY; y <= floorY + 2; ++y)
				g[idx(x, y, 2)] = AIR;
		}
		const auto s = analyzeWalkabilityGrid(g, W, H, D, 1, H - 1);
		CHECK(s.walkableComponents == 1 &&
				  s.walkableLabels[idx(1, 2, 2)] == s.walkableLabels[idx(10, 5, 2)] &&
				  s.walkableLabels[idx(1, 2, 2)] != 0,
			  "fixture 2: stepped gallery with 1-block rises and headroom is walkable");
	}

	// 3. Vertical shaft without intermediate ledges -> spatially connected, NOT walkable
	{
		auto g = makeSolid();
		for (int x = 1; x <= 4; ++x)
			for (int y = 2; y <= 3; ++y)
				g[idx(x, y, 2)] = AIR;
		for (int y = 2; y <= 8; ++y)
			g[idx(5, y, 2)] = AIR;
		for (int x = 6; x <= 10; ++x)
			for (int y = 7; y <= 8; ++y)
				g[idx(x, y, 2)] = AIR;
		const auto s = analyzeWalkabilityGrid(g, W, H, D, 1, H - 1);
		CHECK(s.spatialComponents == 1 &&
				  s.spatialLabels[idx(1, 2, 2)] == s.spatialLabels[idx(10, 7, 2)] &&
				  s.walkableLabels[idx(1, 2, 2)] != 0 &&
				  s.walkableLabels[idx(10, 7, 2)] != 0 &&
				  s.walkableLabels[idx(1, 2, 2)] != s.walkableLabels[idx(10, 7, 2)],
			  "fixture 3: vertical shaft is spatially connected but not round-trip walkable");
	}

	// 4. Passage with insufficient headroom (1-block squeeze) -> NOT walkable
	{
		auto g = makeSolid();
		for (int x = 1; x <= 4; ++x)
			for (int y = 2; y <= 3; ++y)
				g[idx(x, y, 2)] = AIR;
		g[idx(5, 2, 2)] = AIR; // 1 block high only
		for (int x = 6; x <= 10; ++x)
			for (int y = 2; y <= 3; ++y)
				g[idx(x, y, 2)] = AIR;
		const auto s = analyzeWalkabilityGrid(g, W, H, D, 1, H - 1);
		CHECK(s.walkableLabels[idx(1, 2, 2)] != 0 &&
				  s.walkableLabels[idx(10, 2, 2)] != 0 &&
				  s.walkableLabels[idx(1, 2, 2)] != s.walkableLabels[idx(10, 2, 2)],
			  "fixture 4: 1-block-high crawlspace is not walkable");
	}

	// 5. Passage interrupted by lava -> NOT dry-walkable
	{
		auto g = makeSolid();
		for (int x = 1; x <= 10; ++x)
			for (int y = 2; y <= 3; ++y)
				g[idx(x, y, 2)] = AIR;
		g[idx(5, 1, 2)] = LAVA;
		g[idx(5, 2, 2)] = LAVA;
		const auto s = analyzeWalkabilityGrid(g, W, H, D, 1, H - 1);
		CHECK(s.walkableLabels[idx(1, 2, 2)] != 0 &&
				  s.walkableLabels[idx(10, 2, 2)] != 0 &&
				  s.walkableLabels[idx(1, 2, 2)] != s.walkableLabels[idx(10, 2, 2)],
			  "fixture 5: lava-interrupted passage is not dry-walkable");
	}

	// 6. Two galleries separated by a solid wall -> NOT connected
	{
		auto g = makeSolid();
		for (int x = 1; x <= 4; ++x)
			for (int y = 2; y <= 3; ++y)
				g[idx(x, y, 2)] = AIR;
		for (int x = 6; x <= 10; ++x)
			for (int y = 2; y <= 3; ++y)
				g[idx(x, y, 2)] = AIR;
		const auto s = analyzeWalkabilityGrid(g, W, H, D, 1, H - 1);
		CHECK(s.spatialComponents == 2 && s.walkableComponents == 2 &&
				  s.spatialLabels[idx(1, 2, 2)] != s.spatialLabels[idx(10, 2, 2)] &&
				  s.walkableLabels[idx(1, 2, 2)] != s.walkableLabels[idx(10, 2, 2)],
			  "fixture 6: wall-separated galleries are disconnected");
	}
}

static void testUndergroundNetwork()
{
	TerrainGenerator gen(1337);
	// Redstone source cell (-6,-5), candidate 6. The fourth move
	// crosses east at negative X. Check the whole unique walk footprint.
	const auto east = gen.generateChunk(-80, -64);
	const auto west = gen.generateChunk(-96, -64);
	for (auto p : {glm::ivec3(-82,14,-58), glm::ivec3(-81,14,-58),
				   glm::ivec3(-81,14,-59), glm::ivec3(-81,13,-59),
				   glm::ivec3(-80,13,-59), glm::ivec3(-80,13,-58)})
	{
		const auto &chunk = p.x < -80 ? west : east;
		const auto t = chunk.voxels[voxelIndex(p.x & 15, p.y, p.z & 15)].type;
		CHECK(t == REDSTONE_ORE || t == DEEPSLATE_REDSTONE_ORE, "continuous cross-border redstone");
	}

	// Six-connected two-block clearance, with a closed sentinel rim.
	// Restrict the search to a 48-wide swath around one gallery edge.
	constexpr int width = 130, plane = width * 50;
	auto index = [](int x, int y, int z) { return x + 81 + (z - 31) * width + (y - 23) * plane; };
	std::vector<uint8_t> open(plane * 33);
	for (int cz = 32; cz < 80; cz += 16)
		for (int cx = -80; cx < 48; cx += 16)
		{
			const auto chunk = gen.generateChunk(cx, cz);
			for (int z = 0; z < 16; ++z)
				for (int x = 0; x < 16; ++x)
					for (int y = 24; y < 55; ++y)
						open[index(cx + x, y, cz + z)] =
							chunk.voxels[voxelIndex(x, y, z)].type == AIR &&
							chunk.voxels[voxelIndex(x, y + 1, z)].type == AIR;
		}
	std::queue<int> work;
	const int start = index(-71, 37, 49);
	CHECK(open[start], "western junction is dry");
	open[start] = 2;
	work.push(start);
	int volume = 0;
	while (!work.empty())
	{
		const int i = work.front();
		work.pop();
		++volume;
		for (int d : {-1, 1, -width, width, -plane, plane})
			if (open[i + d] == 1)
			{
				open[i + d] = 2;
				work.push(i + d);
			}
	}
	CHECK(volume > 20000 && open[index(31, 29, 71)] == 2 && open[index(-71, 53, 49)] == 2,
		  "gallery links two chambers over 100 blocks and reaches a vertical shaft");

	// Walkability check on the exact same multi-chunk swath (down to Y=12 above lava table).
	constexpr int wYMin = 12, wYMax = 57;
	constexpr int wW = 128, wH = wYMax - wYMin + 1, wD = 48; // cx in [-80..47], cz in [32..79]
	std::vector<TextureType> walkGrid(static_cast<size_t>(wW * wH * wD), STONE);
	auto wIdx = [wYMin](int wx, int wy, int wz) {
		return ((wy - wYMin) * wD + (wz - 32)) * wW + (wx + 80);
	};
	for (int cz = 32; cz < 80; cz += 16)
		for (int cx = -80; cx < 48; cx += 16)
		{
			const auto chunk = gen.generateChunk(cx, cz);
			for (int z = 0; z < 16; ++z)
				for (int x = 0; x < 16; ++x)
					for (int y = wYMin; y <= wYMax; ++y)
						walkGrid[wIdx(cx + x, y, cz + z)] =
							static_cast<TextureType>(chunk.voxels[voxelIndex(x, y, z)].type);
		}
	const auto walkSummary = analyzeWalkabilityGrid(walkGrid, wW, wH, wD, 1, wH - 2);
	auto findFloorY = [&](int wx, int wz, int maxY) -> int {
		for (int y = maxY; y >= wYMin + 1; --y)
			if (walkSummary.walkableLabels[wIdx(wx, y, wz)] != 0)
				return y;
		return -1;
	};
	const int westFloorY = findFloorY(-71, 49, 37);
	const int eastFloorY = findFloorY(31, 71, 29);
	CHECK(westFloorY >= wYMin + 1 && eastFloorY >= wYMin + 1,
		  "walkable floors exist in both western and eastern chambers");
	CHECK(walkSummary.walkableLabels[wIdx(-71, 53, 49)] == 0,
		  "mid-air shaft position is spatially connected but not walkable on foot");
	CHECK(walkSummary.walkableMaxHorizSpanSq >= 80 * 80,
		  "largest walkable component in swath spans >= 80 blocks horizontally");

	// Verify a genuinely round-trip dry-walkable route spanning >100 blocks across multiple chunks
	// in seed 1337 (cx in [-96..-32), cz in [-80..32)).
	constexpr int rW = 64, rD = 112;
	std::vector<TextureType> routeGrid(static_cast<size_t>(rW * wH * rD), STONE);
	auto rIdx = [wYMin](int wx, int wy, int wz) {
		return ((wy - wYMin) * rD + (wz + 80)) * rW + (wx + 96);
	};
	for (int cz = -80; cz < 32; cz += 16)
		for (int cx = -96; cx < -32; cx += 16)
		{
			const auto chunk = gen.generateChunk(cx, cz);
			for (int z = 0; z < 16; ++z)
				for (int x = 0; x < 16; ++x)
					for (int y = wYMin; y <= wYMax; ++y)
						routeGrid[rIdx(cx + x, y, cz + z)] =
							static_cast<TextureType>(chunk.voxels[voxelIndex(x, y, z)].type);
		}
	const auto routeSummary = analyzeWalkabilityGrid(routeGrid, rW, wH, rD, 1, wH - 2);
	CHECK(routeSummary.walkableLargest >= 1000 && routeSummary.walkableMaxHorizSpanSq >= 100 * 100,
		  "multi-chunk underground route is round-trip walkable over >= 100 blocks");
}

struct TerrainUndergroundTestAccess
{
	using OreWalkTrace = TerrainGenerator::OreWalkTrace;
	using UndergroundDebugInfo = TerrainGenerator::UndergroundDebugInfo;
	static constexpr int kCoarseStep = 2;
	static constexpr int kCoarseBorder = 2;
	static constexpr int kCoarseXZ = (CHUNK_SIZE + 2 * kCoarseBorder) / kCoarseStep + 1;
	static constexpr int kCoarseY = 96 / kCoarseStep + 1;
	static constexpr int kCoarseMaxY = 96;

	static float sampleCoarse(const float *values, int localX, int worldY, int localZ)
	{
		return TerrainGenerator::sampleCoarseUndergroundForTest(values, localX, worldY, localZ);
	}
	static void fillSpaghettiA(const TerrainGenerator &gen, int chunkX, int chunkZ, std::vector<float> &out)
	{
		gen.fillCoarseSpaghettiAForTest(chunkX, chunkZ, out);
	}
	static size_t oreCount(const TerrainGenerator &gen) { return gen.m_ores.size(); }
	static int oreClustersPerChunk(const TerrainGenerator &gen, size_t idx)
	{
		return gen.m_ores[idx].clustersPerChunk;
	}
	static int oreTotalCandidates(const TerrainGenerator &gen, size_t idx)
	{
		return gen.m_ores[idx].clustersPerChunk + gen.m_ores[idx].badlandsBonusClusters;
	}
	static int oreClusterSize(const TerrainGenerator &gen, size_t idx)
	{
		return gen.m_ores[idx].clusterSize;
	}
	static TerrainGenerator::OreWalkTrace traceOre(const TerrainGenerator &gen, size_t oreIndex,
												   int cellX, int cellZ, int candidateIndex)
	{
		return gen.traceOreCandidateForTest(oreIndex, cellX, cellZ, candidateIndex);
	}
	static TerrainGenerator::UndergroundDebugInfo undergroundInfo(const TerrainGenerator &gen, int wx, int wz)
	{
		return gen.undergroundInfoForTest(wx, wz);
	}
	static void validateOreConfig(int clusterSize, int minHeight, int maxHeight)
	{
		TerrainGenerator::validateOreConfigForTest(clusterSize, minHeight, maxHeight);
	}
	static std::pair<int, int> oreCellYRange(const TerrainGenerator &gen, size_t idx)
	{
		return {gen.m_ores[idx].minHeight, gen.m_ores[idx].maxHeight};
	}
	static int oreSeedOffset(const TerrainGenerator &gen, size_t idx)
	{
		return gen.m_ores[idx].seedOffset;
	}
	static int computeStartY(const TerrainGenerator &gen, size_t idx, uint32_t h1, uint32_t h2, int minY, int maxY)
	{
		return TerrainGenerator::computeOreStartY(gen.m_ores[idx], h1, h2, minY, maxY);
	}
	static void stepWalk(int &wx, int &wy, int &wz, int salt, int step, int minY, int maxY)
	{
		TerrainGenerator::stepOreWalk(wx, wy, wz, salt, step, minY, maxY);
	}
	static TextureType voxelTypeAt(const TerrainGenerator &gen, int worldX, int worldY, int worldZ,
								   int terrainHeight, BiomeType biome, float temperature,
								   float humidity, float slope, float density,
								   BiomeType materialBiome, bool sediment, int waterLevel,
								   const worldgen::GeologySample &geology)
	{
		return gen.getVoxelTypeAt(worldX, worldY, worldZ, terrainHeight, biome, temperature,
								  humidity, slope, density,
								  TerrainGenerator::SurfaceMaterial{materialBiome, sediment},
								  waterLevel, geology);
	}
};

static void testOreReachValidation()
{
	auto expectReject = [](int clusterSize, int minH, int maxH, const char *label) {
		bool threw = false;
		try
		{
			TerrainUndergroundTestAccess::validateOreConfig(clusterSize, minH, maxH);
		}
		catch (const std::logic_error &)
		{
			threw = true;
		}
		CHECK(threw, label);
	};
	expectReject(0, 4, 32, "ore validation rejects zero clusterSize");
	expectReject(-3, 4, 32, "ore validation rejects negative clusterSize");
	expectReject(20, 4, 32, "ore validation rejects reach 19 > EXT_CORE_OFFSET - 2 (18)");
	expectReject(8, 32, 32, "ore validation rejects empty Y range");
	expectReject(8, -1, 32, "ore validation rejects negative minHeight");

	bool acceptedMax = true;
	try
	{
		TerrainUndergroundTestAccess::validateOreConfig(19, 4, 32);
		TerrainUndergroundTestAccess::validateOreConfig(17, 32, 192);
	}
	catch (const std::exception &)
	{
		acceptedMax = false;
	}
	CHECK(acceptedMax, "ore validation accepts boundary reach 18 (clusterSize 19) and Coal 17");
}

static void testTrilinearReconstruction()
{
	constexpr int row = TerrainUndergroundTestAccess::kCoarseXZ;
	constexpr int plane = row * TerrainUndergroundTestAccess::kCoarseY;
	std::vector<float> grid(static_cast<size_t>(plane * row), 0.0f);

	auto linearFn = [](int lx, int y, int lz) {
		return 0.03f * static_cast<float>(lx) + 0.07f * static_cast<float>(y) -
			   0.05f * static_cast<float>(lz) + 1.25f;
	};
	for (int iz = 0; iz < row; ++iz)
	{
		const int lz = -TerrainUndergroundTestAccess::kCoarseBorder +
					   iz * TerrainUndergroundTestAccess::kCoarseStep;
		for (int iy = 0; iy < TerrainUndergroundTestAccess::kCoarseY; ++iy)
		{
			const int wy = iy * TerrainUndergroundTestAccess::kCoarseStep;
			for (int ix = 0; ix < row; ++ix)
			{
				const int lx = -TerrainUndergroundTestAccess::kCoarseBorder +
							   ix * TerrainUndergroundTestAccess::kCoarseStep;
				grid[static_cast<size_t>(iz * plane + iy * row + ix)] = linearFn(lx, wy, lz);
			}
		}
	}

	struct SampleCase { int lx, wy, lz; const char *label; };
	const SampleCase cases[] = {
		{0, 0, 0, "all-even origin"},
		{4, 16, 8, "all-even interior"},
		{14, 94, 12, "all-even upper"},
		{1, 0, 0, "odd X only"},
		{15, 24, 6, "odd X interior"},
		{0, 1, 0, "odd Y only"},
		{6, 47, 10, "odd Y interior"},
		{0, 0, 1, "odd Z only"},
		{8, 32, 15, "odd Z interior"},
		{1, 1, 1, "simultaneous 3-axis odd"},
		{7, 33, 13, "simultaneous 3-axis odd interior"},
		{15, 95, 15, "simultaneous 3-axis odd upper"},
		{-2, 10, 4, "halo west even limit"},
		{-1, 11, 5, "halo west odd"},
		{16, 20, 16, "halo east/north even"},
		{17, 21, 17, "halo east/north odd"},
		{18, 22, 18, "halo outer even limit (no out-of-bounds read)"},
		{4, 0, 4, "vertical bottom extremity Y=0"},
		{4, 1, 4, "vertical bottom odd Y=1"},
		{4, 95, 4, "vertical top odd Y=95"},
		{4, 96, 4, "vertical top extremity Y=96 (no out-of-bounds read)"},
	};
	for (const auto &c : cases)
	{
		const float got = TerrainUndergroundTestAccess::sampleCoarse(grid.data(), c.lx, c.wy, c.lz);
		const float expected = linearFn(c.lx, c.wy, c.lz);
		CHECK(std::abs(got - expected) < 1e-4f,
			  "trilinear linear reproduction: " << c.label << " got=" << got << " expected=" << expected);
	}

	// Non-linear unit impulse at node (ix=2, iy=5, iz=3) -> localX=2, worldY=10, localZ=4.
	std::fill(grid.begin(), grid.end(), 0.0f);
	grid[static_cast<size_t>(3 * plane + 5 * row + 2)] = 1.0f;
	CHECK(std::abs(TerrainUndergroundTestAccess::sampleCoarse(grid.data(), 2, 10, 4) - 1.0f) < 1e-6f,
		  "unit impulse center weight = 1.0");
	CHECK(std::abs(TerrainUndergroundTestAccess::sampleCoarse(grid.data(), 3, 10, 4) - 0.5f) < 1e-6f,
		  "unit impulse 1-axis midpoint weight = 0.5");
	CHECK(std::abs(TerrainUndergroundTestAccess::sampleCoarse(grid.data(), 2, 11, 4) - 0.5f) < 1e-6f,
		  "unit impulse Y midpoint weight = 0.5");
	CHECK(std::abs(TerrainUndergroundTestAccess::sampleCoarse(grid.data(), 2, 10, 5) - 0.5f) < 1e-6f,
		  "unit impulse Z midpoint weight = 0.5");
	CHECK(std::abs(TerrainUndergroundTestAccess::sampleCoarse(grid.data(), 3, 11, 4) - 0.25f) < 1e-6f,
		  "unit impulse 2-axis midpoint weight = 0.25");
	CHECK(std::abs(TerrainUndergroundTestAccess::sampleCoarse(grid.data(), 3, 11, 5) - 0.125f) < 1e-6f,
		  "unit impulse 3-axis midpoint weight = 0.125");
	CHECK(std::abs(TerrainUndergroundTestAccess::sampleCoarse(grid.data(), 1, 9, 3) - 0.125f) < 1e-6f,
		  "unit impulse negative-side 3-axis midpoint weight = 0.125");
	CHECK(std::abs(TerrainUndergroundTestAccess::sampleCoarse(grid.data(), 4, 10, 4)) < 1e-6f,
		  "unit impulse adjacent node weight = 0.0");

	// Neighbor chunk correspondence at positive and negative / zero-crossing coords.
	TerrainGenerator gen(1337);
	std::vector<float> a, bx, bz, neg, posX, posZ;
	TerrainUndergroundTestAccess::fillSpaghettiA(gen, 0, 0, a);
	TerrainUndergroundTestAccess::fillSpaghettiA(gen, 16, 0, bx);
	TerrainUndergroundTestAccess::fillSpaghettiA(gen, 0, 16, bz);
	TerrainUndergroundTestAccess::fillSpaghettiA(gen, -16, -16, neg);
	TerrainUndergroundTestAccess::fillSpaghettiA(gen, 0, -16, posX);
	TerrainUndergroundTestAccess::fillSpaghettiA(gen, -16, 0, posZ);

	for (int y = 0; y <= TerrainUndergroundTestAccess::kCoarseMaxY; ++y)
	{
		for (int lz = -1; lz <= CHUNK_SIZE; ++lz)
		{
			for (int dx = -1; dx <= 1; ++dx)
			{
				const float vA = TerrainUndergroundTestAccess::sampleCoarse(a.data(), 16 + dx, y, lz);
				const float vB = TerrainUndergroundTestAccess::sampleCoarse(bx.data(), dx, y, lz);
				CHECK(std::abs(vA - vB) < 1e-6f, "positive X neighbor trilinear correspondence");

				const float vNeg = TerrainUndergroundTestAccess::sampleCoarse(neg.data(), 16 + dx, y, lz);
				const float vPos = TerrainUndergroundTestAccess::sampleCoarse(posX.data(), dx, y, lz);
				CHECK(std::abs(vNeg - vPos) < 1e-6f, "negative/zero-crossing X neighbor trilinear correspondence");
			}
		}
		for (int lx = -1; lx <= CHUNK_SIZE; ++lx)
		{
			for (int dz = -1; dz <= 1; ++dz)
			{
				const float vA = TerrainUndergroundTestAccess::sampleCoarse(a.data(), lx, y, 16 + dz);
				const float vB = TerrainUndergroundTestAccess::sampleCoarse(bz.data(), lx, y, dz);
				CHECK(std::abs(vA - vB) < 1e-6f, "positive Z neighbor trilinear correspondence");

				const float vNeg = TerrainUndergroundTestAccess::sampleCoarse(neg.data(), lx, y, 16 + dz);
				const float vPos = TerrainUndergroundTestAccess::sampleCoarse(posZ.data(), lx, y, dz);
				CHECK(std::abs(vNeg - vPos) < 1e-6f, "negative/zero-crossing Z neighbor trilinear correspondence");
			}
		}
	}
}

static bool blockIsAnyOre(TextureType type)
{
	return (type >= COAL_ORE && type <= REDSTONE_ORE) ||
		   (type >= DEEPSLATE_COAL_ORE && type <= DEEPSLATE_REDSTONE_ORE);
}

static void testMultiChunkOreVeins()
{
	TerrainGenerator gen(1337);
	auto chunkOrigin = [](int w) {
		return (w / 16 - int(w % 16 < 0)) * 16;
	};
	struct PairKey
	{
		int x, z;
		bool operator<(const PairKey &o) const { return x != o.x ? x < o.x : z < o.z; }
	};
	struct VoxelKey
	{
		int x, y, z;
		bool operator<(const VoxelKey &o) const
		{
			if (x != o.x) return x < o.x;
			if (y != o.y) return y < o.y;
			return z < o.z;
		}
	};

	std::map<PairKey, ChunkData> cache;
	auto getChunk = [&](TerrainGenerator &g, int cx, int cz) -> const ChunkData & {
		const PairKey k{cx, cz};
		auto it = cache.find(k);
		if (it == cache.end())
			it = cache.emplace(k, g.generateChunk(cx, cz)).first;
		return it->second;
	};
	auto voxelAt = [&](TerrainGenerator &g, glm::ivec3 p) -> TextureType {
		const int cx = chunkOrigin(p.x);
		const int cz = chunkOrigin(p.z);
		const auto &cd = getChunk(g, cx, cz);
		return static_cast<TextureType>(cd.voxels[voxelIndex(p.x - cx, p.y, p.z - cz)].type);
	};
	auto matchesTraceOre = [](const TerrainUndergroundTestAccess::OreWalkTrace &tr, TextureType t) {
		return t == tr.type || t == tr.deepType;
	};

	const size_t nOres = TerrainUndergroundTestAccess::oreCount(gen);
	struct LocatedWalk
	{
		size_t oreIdx;
		int cellX, cellZ, candIdx;
		TerrainUndergroundTestAccess::OreWalkTrace trace;
	};
	// One candidate claiming a voxel, with the step index that reaches it.
	struct OwnerRef
	{
		size_t id;
		int step;
	};
	std::vector<LocatedWalk> accepted;
	std::map<VoxelKey, std::vector<OwnerRef>> voxelOwners;

	bool foundPosX = false, foundZ = false, foundDiag = false, foundNegZero = false, foundNearMax = false;
	TerrainUndergroundTestAccess::OreWalkTrace posXTrace{}, zTrace{}, diagTrace{}, negZeroTrace{}, nearMaxTrace{};

	for (size_t oreIdx = 0; oreIdx < nOres; ++oreIdx)
	{
		const int bonus = (TerrainUndergroundTestAccess::oreClustersPerChunk(gen, oreIdx) + 3) / 4;
		const int total = TerrainUndergroundTestAccess::oreTotalCandidates(gen, oreIdx);
		for (int cz = -5; cz <= 4; ++cz)
		{
			for (int cx = -5; cx <= 4; ++cx)
			{
				for (int i = -bonus; i < total; ++i)
				{
					auto tr = TerrainUndergroundTestAccess::traceOre(gen, oreIdx, cx, cz, i);
					if (!tr.accepted || tr.steps.empty())
						continue;
					const size_t idx = accepted.size();
					accepted.push_back({oreIdx, cx, cz, i, tr});
					for (int step = 0; step < static_cast<int>(tr.steps.size()); ++step)
					{
						const glm::ivec3 &p = tr.steps[static_cast<size_t>(step)];
						voxelOwners[{p.x, p.y, p.z}].push_back({idx, step});
					}

					const int scx = chunkOrigin(tr.startX);
					const int scz = chunkOrigin(tr.startZ);
					for (const auto &p : tr.steps)
					{
						const int pcx = chunkOrigin(p.x);
						const int pcz = chunkOrigin(p.z);
						if (!foundPosX && tr.startX >= 0 && p.x >= 0 && pcx != scx &&
							matchesTraceOre(tr, voxelAt(gen, tr.steps.front())) &&
							matchesTraceOre(tr, voxelAt(gen, p)))
						{
							foundPosX = true;
							posXTrace = tr;
						}
						if (!foundZ && pcz != scz &&
							matchesTraceOre(tr, voxelAt(gen, tr.steps.front())) &&
							matchesTraceOre(tr, voxelAt(gen, p)))
						{
							foundZ = true;
							zTrace = tr;
						}
						if (!foundDiag && pcx != scx && pcz != scz &&
							matchesTraceOre(tr, voxelAt(gen, p)))
						{
							foundDiag = true;
							diagTrace = tr;
						}
						if (!foundNegZero &&
							((tr.startX < 0 && p.x >= 0) || (tr.startX >= 0 && p.x < 0) ||
							 (tr.startZ < 0 && p.z >= 0) || (tr.startZ >= 0 && p.z < 0)) &&
							matchesTraceOre(tr, voxelAt(gen, p)))
						{
							foundNegZero = true;
							negZeroTrace = tr;
						}
						if (!foundNearMax)
						{
							const int reach = tr.clusterSize - 1;
							const int manhattan = std::max({pcx - tr.startX, tr.startX - (pcx + 15), 0}) +
												  std::max({pcz - tr.startZ, tr.startZ - (pcz + 15), 0});
							if (reach >= 6 && manhattan >= reach - 1 && matchesTraceOre(tr, voxelAt(gen, p)))
							{
								foundNearMax = true;
								nearMaxTrace = tr;
							}
						}
					}
				}
			}
		}
	}

	// Canonical priority: ore catalog order, then source Z, source X and the
	// candidate index, which is the generator's own loop nesting. Owner lists are
	// deduplicated per candidate so a random walk revisiting a voxel can never
	// look like a second candidate competing for it.
	auto canonicalLess = [&accepted](size_t lhs, size_t rhs) {
		const LocatedWalk &a = accepted[lhs];
		const LocatedWalk &b = accepted[rhs];
		if (a.oreIdx != b.oreIdx)
			return a.oreIdx < b.oreIdx;
		if (a.cellZ != b.cellZ)
			return a.cellZ < b.cellZ;
		if (a.cellX != b.cellX)
			return a.cellX < b.cellX;
		return a.candIdx < b.candIdx;
	};
	auto sameCandidate = [&accepted](size_t lhs, size_t rhs) {
		const LocatedWalk &a = accepted[lhs];
		const LocatedWalk &b = accepted[rhs];
		return a.oreIdx == b.oreIdx && a.cellX == b.cellX && a.cellZ == b.cellZ &&
			   a.candIdx == b.candIdx;
	};
	for (auto &[vk, owners] : voxelOwners)
	{
		std::sort(owners.begin(), owners.end(), [&](const OwnerRef &lhs, const OwnerRef &rhs) {
			if (lhs.id != rhs.id)
				return canonicalLess(lhs.id, rhs.id);
			return lhs.step < rhs.step;
		});
		owners.erase(std::unique(owners.begin(), owners.end(),
								 [](const OwnerRef &lhs, const OwnerRef &rhs) { return lhs.id == rhs.id; }),
					 owners.end());
	}

	// Steps the generator really executes in one chunk: the walk stops as soon as
	// the remaining moves cannot reach [0, CHUNK_SIZE - 1]^2. Placement is always
	// evaluated on that prefix, so a truncated walk is never mistaken for a loss.
	auto writePrefix = [](const TerrainUndergroundTestAccess::OreWalkTrace &tr, int chunkX, int chunkZ) {
		const int reach = tr.clusterSize - 1;
		const int steps = static_cast<int>(tr.steps.size());
		for (int step = 0; step + 1 < steps; ++step)
		{
			const glm::ivec3 &p = tr.steps[static_cast<size_t>(step)];
			const int lx = p.x - chunkX;
			const int lz = p.z - chunkZ;
			const int distToCore = std::max({-lx, lx - (CHUNK_SIZE - 1), 0}) +
								   std::max({-lz, lz - (CHUNK_SIZE - 1), 0});
			if (distToCore > reach - step)
				return step + 1;
		}
		return steps;
	};
	// Owners are already in canonical order, so the first one that reaches the
	// chunk in that walk is the candidate allowed to write the voxel.
	auto canonicalWriter = [&](const std::vector<OwnerRef> &owners, int chunkX,
							   int chunkZ) -> const OwnerRef * {
		for (const auto &owner : owners)
			if (owner.step < writePrefix(accepted[owner.id].trace, chunkX, chunkZ))
				return &owner;
		return nullptr;
	};

	// If the 10x10 window didn't happen to roll a walk at reach - 1 .. reach,
	// pre-filter pure integer walks across [-25..25] before touching terrain.
	if (!foundNearMax)
	{
		for (size_t oreIdx = 0; oreIdx < nOres && !foundNearMax; ++oreIdx)
		{
			const int clusterSize = TerrainUndergroundTestAccess::oreClusterSize(gen, oreIdx);
			const int reach = clusterSize - 1;
			if (reach < 6)
				continue;
			const int bonus = (TerrainUndergroundTestAccess::oreClustersPerChunk(gen, oreIdx) + 3) / 4;
			const int total = TerrainUndergroundTestAccess::oreTotalCandidates(gen, oreIdx);
			const auto [minY, maxY] = TerrainUndergroundTestAccess::oreCellYRange(gen, oreIdx);
			const int seedOffset = TerrainUndergroundTestAccess::oreSeedOffset(gen, oreIdx);
			for (int cz = -25; cz <= 25 && !foundNearMax; ++cz)
			{
				for (int cx = -25; cx <= 25 && !foundNearMax; ++cx)
				{
					for (int i = -bonus; i < total && !foundNearMax; ++i)
					{
						const int salt = int(uint32_t(gen.getSeed()) + seedOffset + i);
						const uint32_t uh1 = worldgen::featureHash(cx, cz, salt);
						const int sx = cx * 16 + 7 + int(uh1 & 15u);
						const int sz = cz * 16 + 7 + int((uh1 >> 8) & 15u);
						const uint32_t uh2 = worldgen::featureHash(cx, cz, salt ^ 0x37ae8);
						const int sy = TerrainUndergroundTestAccess::computeStartY(gen, oreIdx, uh1, uh2, minY, maxY);
						if (sy > 58)
							continue;
						int wx = sx, wy = sy, wz = sz;
						bool farStep = false;
						for (int step = 0; step < clusterSize; ++step)
						{
							const int pcx = chunkOrigin(wx);
							const int pcz = chunkOrigin(wz);
							const int manhattan = std::max({pcx - sx, sx - (pcx + 15), 0}) +
												  std::max({pcz - sz, sz - (pcz + 15), 0});
							if (manhattan >= reach - 1)
							{
								farStep = true;
								break;
							}
							TerrainUndergroundTestAccess::stepWalk(wx, wy, wz, salt, step, minY, maxY);
						}
						if (!farStep)
							continue;
						auto tr = TerrainUndergroundTestAccess::traceOre(gen, oreIdx, cx, cz, i);
						if (!tr.accepted || tr.steps.empty())
							continue;
						for (const auto &p : tr.steps)
						{
							const int pcx = chunkOrigin(p.x);
							const int pcz = chunkOrigin(p.z);
							const int manhattan = std::max({pcx - tr.startX, tr.startX - (pcx + 15), 0}) +
												  std::max({pcz - tr.startZ, tr.startZ - (pcz + 15), 0});
							if (manhattan >= reach - 1 && matchesTraceOre(tr, voxelAt(gen, p)))
							{
								foundNearMax = true;
								nearMaxTrace = tr;
								break;
							}
						}
					}
				}
			}
		}
	}

	CHECK(foundPosX, "located deterministic positive-X cross-border ore walk");
	CHECK(foundZ, "located deterministic Z cross-border ore walk");
	CHECK(foundDiag, "located deterministic diagonal-chunk ore walk");
	CHECK(foundNegZero, "located deterministic negative/zero-crossing ore walk");
	CHECK(foundNearMax, "located deterministic near-max-reach (manhattan >= reach - 1) ore walk");

	// Exact replay over the structurally complete region. Every source cell that
	// can reach these 96x96 columns is enumerated above (max reach 18 blocks is
	// less than three source cells), so the placed material follows from the
	// canonical order alone and nothing is skipped because a chunk already
	// agrees: an ore host proves the winning candidate never wrote, and an ore
	// that is not the winner's proves a later candidate overwrote it.
	constexpr int kReplayMinCell = -2, kReplayMaxCell = 3;
	const int replayMin = kReplayMinCell * CHUNK_SIZE;
	const int replayMax = (kReplayMaxCell + 1) * CHUNK_SIZE;
	int replayedVoxels = 0;
	for (const auto &[vk, owners] : voxelOwners)
	{
		if (vk.x < replayMin || vk.x >= replayMax || vk.z < replayMin || vk.z >= replayMax)
			continue;
		const OwnerRef *writer = canonicalWriter(owners, chunkOrigin(vk.x), chunkOrigin(vk.z));
		if (writer == nullptr)
			continue;
		const auto &winner = accepted[writer->id];
		if (winner.trace.mountainOnly)
			continue; // EMERALD_ORE is gated on the column biome, which this replay does not mirror.
		const TextureType actual = voxelAt(gen, glm::ivec3(vk.x, vk.y, vk.z));
		++replayedVoxels;
		CHECK(!blockIsOreHost(actual),
			  "canonical ore writer replaced every eligible host at ("
				  << vk.x << "," << vk.y << "," << vk.z << "), found " << textureTypeString[static_cast<size_t>(actual)]);
		CHECK(!blockIsAnyOre(actual) || matchesTraceOre(winner.trace, actual),
			  "only the canonical first candidate may own (" << vk.x << "," << vk.y << "," << vk.z
															 << "), found " << textureTypeString[static_cast<size_t>(actual)]
															 << " for " << textureTypeString[static_cast<size_t>(winner.trace.type)]);
	}
	CHECK(replayedVoxels > 1000, "exact ore replay covered the structurally complete region ("
									 << replayedVoxels << " claimed voxels)");

	// Overlap fixtures are chosen from walk geometry plus one neutral question:
	// did any candidate actually write this voxel? Which candidate won is never
	// part of the selection, so a regression cannot hide behind a voxel that was
	// claimed but never placed (a cave crossed by both walks).
	bool foundSameOverlap = false, foundCrossOverlap = false;
	size_t sameA = 0, sameB = 0, crossWinner = 0, crossLoser = 0;
	glm::ivec3 sameShared{}, crossShared{}, crossOtherStep{};
	for (const auto &[vk, owners] : voxelOwners)
	{
		if (owners.size() < 2)
			continue;
		if (vk.x < replayMin || vk.x >= replayMax || vk.z < replayMin || vk.z >= replayMax)
			continue; // outside the region where every candidate is enumerated
		const glm::ivec3 p(vk.x, vk.y, vk.z);
		if (!blockIsAnyOre(voxelAt(gen, p)))
			continue;
		const int pcx = chunkOrigin(vk.x);
		const int pcz = chunkOrigin(vk.z);
		for (size_t k = 1; k < owners.size() && (!foundSameOverlap || !foundCrossOverlap); ++k)
		{
			CHECK(!sameCandidate(owners.front().id, owners[k].id),
				  "overlap owners are distinct candidates, never one walk recorded twice");
			if (owners.front().step >= writePrefix(accepted[owners.front().id].trace, pcx, pcz) ||
				owners[k].step >= writePrefix(accepted[owners[k].id].trace, pcx, pcz))
				continue; // one of the two never reaches this chunk in that walk
			const LocatedWalk &first = accepted[owners.front().id];
			const LocatedWalk &other = accepted[owners[k].id];
			if (!foundSameOverlap && first.oreIdx == other.oreIdx)
			{
				foundSameOverlap = true;
				sameA = owners.front().id;
				sameB = owners[k].id;
				sameShared = p;
			}
			if (!foundCrossOverlap && first.oreIdx != other.oreIdx && !first.trace.mountainOnly)
			{
				// A step of the loser that no earlier candidate claims proves the
				// loser still writes its own tail after losing the shared voxel.
				bool haveOtherStep = false;
				for (const auto &q : other.trace.steps)
				{
					if (q == p)
						continue;
					if (q.x < replayMin || q.x >= replayMax || q.z < replayMin || q.z >= replayMax)
						continue;
					const auto it = voxelOwners.find(VoxelKey{q.x, q.y, q.z});
					if (it == voxelOwners.end())
						continue;
					const OwnerRef *qWriter =
						canonicalWriter(it->second, chunkOrigin(q.x), chunkOrigin(q.z));
					if (qWriter != nullptr && qWriter->id == owners[k].id &&
						blockIsAnyOre(voxelAt(gen, q)))
					{
						crossOtherStep = q;
						haveOtherStep = true;
						break;
					}
				}
				if (haveOtherStep)
				{
					foundCrossOverlap = true;
					crossWinner = owners.front().id;
					crossLoser = owners[k].id;
					crossShared = p;
				}
			}
		}
		if (foundSameOverlap && foundCrossOverlap)
			break;
	}

	CHECK(foundSameOverlap, "located overlapping candidates of the same ore");
	CHECK(foundCrossOverlap, "located overlapping candidates of different ore types obeying canonical priority");

	std::set<PairKey> touchedChunks;
	auto recordWalkChunks = [&](const TerrainUndergroundTestAccess::OreWalkTrace &tr) {
		for (const auto &p : tr.steps)
			touchedChunks.insert({chunkOrigin(p.x), chunkOrigin(p.z)});
	};
	for (const auto *tr : {&posXTrace, &zTrace, &diagTrace, &negZeroTrace, &nearMaxTrace})
		recordWalkChunks(*tr);
	if (foundSameOverlap)
	{
		recordWalkChunks(accepted[sameA].trace);
		recordWalkChunks(accepted[sameB].trace);
	}
	if (foundCrossOverlap)
	{
		recordWalkChunks(accepted[crossWinner].trace);
		recordWalkChunks(accepted[crossLoser].trace);
	}
	for (int cz = kReplayMinCell; cz <= kReplayMaxCell; ++cz)
		for (int cx = kReplayMinCell; cx <= kReplayMaxCell; ++cx)
			touchedChunks.insert({cx * CHUNK_SIZE, cz * CHUNK_SIZE});

	std::vector<PairKey> order(touchedChunks.begin(), touchedChunks.end());
	TerrainGenerator::resetDiagnosticCaches();
	TerrainGenerator revGen(1337);
	for (auto it = order.rbegin(); it != order.rend(); ++it)
	{
		const ChunkData rev = revGen.generateChunk(it->x, it->z);
		const ChunkData &fwd = getChunk(gen, it->x, it->z);
		expectChunkDataEqual(fwd, rev, "ore walk reverse-order independence");
	}

	auto verifyWalkFootprint = [&](const TerrainUndergroundTestAccess::OreWalkTrace &tr, const char *label) {
		int matched = 0;
		for (const auto &p : tr.steps)
		{
			const TextureType actual = voxelAt(gen, p);
			if (matchesTraceOre(tr, actual))
			{
				++matched;
				continue;
			}
			CHECK(!blockIsOreHost(actual),
				  label << ": unreplaced ore host rock at (" << p.x << "," << p.y << "," << p.z << ")");
		}
		CHECK(matched > 0, label << ": placed at least one ore block");
	};
	verifyWalkFootprint(posXTrace, "posX walk");
	verifyWalkFootprint(zTrace, "Z walk");
	verifyWalkFootprint(diagTrace, "diagonal walk");
	verifyWalkFootprint(negZeroTrace, "neg/zero-crossing walk");
	verifyWalkFootprint(nearMaxTrace, "near-max-reach walk");
	if (foundSameOverlap)
	{
		CHECK(!sameCandidate(sameA, sameB), "same-ore overlap joins two distinct candidates");
		CHECK(accepted[sameA].oreIdx == accepted[sameB].oreIdx, "same-ore overlap uses one ore type");
		const TextureType shared = voxelAt(gen, sameShared);
		CHECK(matchesTraceOre(accepted[sameA].trace, shared) && matchesTraceOre(accepted[sameB].trace, shared),
			  "same-ore overlap fills the shared voxel with that ore");
		CHECK(!blockIsOreHost(shared), "same-ore overlap replaces the host rock of the shared voxel");
	}
	if (foundCrossOverlap)
	{
		// The two ore types are distinct, so the observed material names the winner
		// unambiguously. An inverted catalog priority writes the loser's ore into the
		// shared voxel and fails the first check below.
		CHECK(accepted[crossWinner].trace.type != accepted[crossLoser].trace.type &&
				  accepted[crossWinner].trace.deepType != accepted[crossLoser].trace.type,
			  "cross-ore overlap pits two distinguishable ore types");
		const TextureType shared = voxelAt(gen, crossShared);
		CHECK(matchesTraceOre(accepted[crossWinner].trace, shared),
			  "cross-ore overlap keeps the shared voxel on the earlier canonical ore");
		CHECK(!matchesTraceOre(accepted[crossLoser].trace, shared),
			  "cross-ore overlap: the later ore never rewrites the shared voxel");
		const TextureType other = voxelAt(gen, crossOtherStep);
		CHECK(matchesTraceOre(accepted[crossLoser].trace, other) && !blockIsOreHost(other),
			  "cross-ore overlap loser still places the steps no earlier candidate claims");
	}
}

static void testGalleryCellBoundaries()
{
	TerrainGenerator gen(1337);

	auto verifyCoreShellPair = [&](int ax, int az, int bx, int bz, const char *label) {
		const ChunkData ca = gen.generateChunk(ax, az);
		const ChunkData cb = gen.generateChunk(bx, bz);
		TerrainGenerator::resetDiagnosticCaches();
		TerrainGenerator genRev(1337);
		const ChunkData cbRev = genRev.generateChunk(bx, bz);
		const ChunkData caRev = genRev.generateChunk(ax, az);
		expectChunkDataEqual(ca, caRev, label);
		expectChunkDataEqual(cb, cbRev, label);

		const bool alongZ = (ax != bx);
		const int shellLx = alongZ ? (bx > ax ? CHUNK_SIZE : -1) : 0;
		const int shellLz = alongZ ? 0 : (bz > az ? CHUNK_SIZE : -1);
		const int coreX = alongZ ? (bx > ax ? 0 : CHUNK_SIZE - 1) : 0;
		const int coreZ = alongZ ? 0 : (bz > az ? 0 : CHUNK_SIZE - 1);
		for (int y = 0; y < CHUNK_HEIGHT; ++y)
		{
			for (int i = 0; i < CHUNK_SIZE; ++i)
			{
				const int lx = alongZ ? shellLx : i;
				const int lz = alongZ ? i : shellLz;
				const int cx = alongZ ? coreX : i;
				const int cz = alongZ ? i : coreZ;
				const uint8_t shell = ca.borderVoxels[borderIndex(lx, y, lz)];
				const uint8_t core = cb.voxels[voxelIndex(cx, y, cz)].type;
				if (shell == core)
					continue;
				CHECK(isCompatibleCoreOnlyShellOverwrite(shell, core),
					  label << ": gallery boundary core/shell divergence at y=" << y);
			}
		}
	};

	for (int b : {-96, 0, 96})
	{
		verifyCoreShellPair(b - 16, 32, b, 32, "96-grid X boundary core/shell");
		verifyCoreShellPair(32, b - 16, 32, b, "96-grid Z boundary core/shell");
	}

	bool foundBoundaryJunction = false;
	bool foundProvinceEdge = false;
	for (int cz = -4; cz <= 4 && (!foundBoundaryJunction || !foundProvinceEdge); ++cz)
	{
		for (int cx = -4; cx <= 4 && (!foundBoundaryJunction || !foundProvinceEdge); ++cx)
		{
			const int baseX = cx * 96;
			const int baseZ = cz * 96;
			const auto info = TerrainUndergroundTestAccess::undergroundInfo(gen, baseX + 48, baseZ + 48);
			const int rx = static_cast<int>(info.siteX) - baseX;
			const int rz = static_cast<int>(info.siteZ) - baseZ;
			if (!foundBoundaryJunction && (rx <= 25 || rx >= 71 || rz <= 25 || rz >= 71))
			{
				foundBoundaryJunction = true;
				const int jcx = (static_cast<int>(info.siteX) / 16 - int(static_cast<int>(info.siteX) % 16 < 0)) * 16;
				const int jcz = (static_cast<int>(info.siteZ) / 16 - int(static_cast<int>(info.siteZ) % 16 < 0)) * 16;
				verifyCoreShellPair(jcx, jcz, jcx + 16, jcz, "domain-limit junction X shell");
				verifyCoreShellPair(jcx, jcz, jcx, jcz + 16, "domain-limit junction Z shell");
			}
			const auto nbrInfo = TerrainUndergroundTestAccess::undergroundInfo(gen, baseX + 144, baseZ + 48);
			if (!foundProvinceEdge && info.dominant != nbrInfo.dominant)
			{
				foundProvinceEdge = true;
				const int seamX = baseX + 96;
				const int seamZ = static_cast<int>(std::round((info.siteZ + nbrInfo.siteZ) * 0.5f));
				const int scz = (seamZ / 16 - int(seamZ % 16 < 0)) * 16;
				verifyCoreShellPair(seamX - 16, scz, seamX, scz, "province-transition gallery X seam");
			}
		}
	}
	CHECK(foundBoundaryJunction, "located junction near [24,72] allowed domain limit");
	CHECK(foundProvinceEdge, "located 96-block gallery edge across geological province change");

	auto checkBoundaryLink = [&](int minX, int maxX, int minZ, int maxZ,
								 int seamCoord, bool alongX, const char *label) {
		const int w = maxX - minX;
		const int d = maxZ - minZ;
		const int plane = w * d;
		std::vector<uint8_t> open(static_cast<size_t>(plane * 56), 0);
		auto idx = [&](int wx, int y, int wz) {
			return (y - 12) * plane + (wz - minZ) * w + (wx - minX);
		};
		for (int cz = minZ; cz < maxZ; cz += 16)
		{
			for (int cx = minX; cx < maxX; cx += 16)
			{
				const auto chunk = gen.generateChunk(cx, cz);
				for (int lz = 0; lz < 16; ++lz)
					for (int lx = 0; lx < 16; ++lx)
					{
						if (cx + lx == minX || cx + lx == maxX - 1 ||
							cz + lz == minZ || cz + lz == maxZ - 1)
							continue;
						for (int y = 13; y < 66; ++y)
						{
							const auto b0 = chunk.voxels[voxelIndex(lx, y, lz)].type;
							const auto b1 = chunk.voxels[voxelIndex(lx, y + 1, lz)].type;
							if (b0 == AIR && b1 == AIR)
								open[idx(cx + lx, y, cz + lz)] = 1;
						}
					}
			}
		}
		int seedVoxel = -1;
		for (int t = (alongX ? minZ : minX) + 1; t < (alongX ? maxZ : maxX) - 1 && seedVoxel < 0; ++t)
		{
			for (int y = 16; y < 56; ++y)
			{
				const int wx = alongX ? seamCoord - 1 : t;
				const int wz = alongX ? t : seamCoord - 1;
				if (wx <= minX || wx >= maxX - 1 || wz <= minZ || wz >= maxZ - 1)
					continue;
				if (open[idx(wx, y, wz)] == 1 &&
					open[idx(alongX ? seamCoord : wx, y, alongX ? wz : seamCoord)] == 1)
				{
					seedVoxel = idx(wx, y, wz);
					break;
				}
			}
		}
		CHECK(seedVoxel >= 0, label << ": found open seam voxel");
		if (seedVoxel < 0)
			return;
		std::queue<int> q;
		open[seedVoxel] = 2;
		q.push(seedVoxel);
		bool crossedBothSides = false;
		int count = 0;
		while (!q.empty())
		{
			const int cur = q.front();
			q.pop();
			++count;
			const int rem = cur % plane;
			const int wx = minX + (rem % w);
			const int wz = minZ + (rem / w);
			if ((alongX && wx >= seamCoord + 8) || (!alongX && wz >= seamCoord + 8))
				crossedBothSides = true;
			for (int delta : {-1, 1, -w, w, -plane, plane})
				if (open[cur + delta] == 1)
				{
					open[cur + delta] = 2;
					q.push(cur + delta);
				}
		}
		CHECK(crossedBothSides && count > 200, label << ": gallery traverses 96-block cell boundary");
	};

	checkBoundaryLink(-32, 32, 32, 80, 0, true, "X=0 negative-to-positive boundary");
	bool foundDryZBoundary = false;
	for (int cz = -8; cz <= 8 && !foundDryZBoundary; ++cz)
	{
		for (int cx = -8; cx <= 8 && !foundDryZBoundary; ++cx)
		{
			const auto infoS = TerrainUndergroundTestAccess::undergroundInfo(gen, cx * 96 + 48, cz * 96 + 48);
			const auto infoN = TerrainUndergroundTestAccess::undergroundInfo(gen, cx * 96 + 48, (cz + 1) * 96 + 48);
			const int seamZ = (cz + 1) * 96;
			const int midX = static_cast<int>(std::round((infoS.siteX + infoN.siteX) * 0.5f));
			const auto sS = gen.getTerrainSample(midX, seamZ - 12);
			const auto sM = gen.getTerrainSample(midX, seamZ);
			const auto sN = gen.getTerrainSample(midX, seamZ + 12);
			if (sS.postErosionHeight >= 68 && sM.postErosionHeight >= 68 && sN.postErosionHeight >= 68 &&
				sS.waterLevel <= TerrainGenerator::SEA_LEVEL &&
				sM.waterLevel <= TerrainGenerator::SEA_LEVEL &&
				sN.waterLevel <= TerrainGenerator::SEA_LEVEL)
			{
				const int x0 = ((midX - 24) / 16 - int((midX - 24) % 16 < 0)) * 16;
				const int x1 = x0 + 48;
				checkBoundaryLink(x0, x1, seamZ - 32, seamZ + 32, seamZ, false, "dry Z cell boundary");
				foundDryZBoundary = true;
			}
		}
	}
	CHECK(foundDryZBoundary, "located dry Z 96-block cell boundary");
}

static void testConcurrentAndMultiSeedDeterminism()
{
	constexpr int kSeeds[] = {1, 1337, 9001};
	constexpr int kCoords[][2] = {
		{0, 0}, {16, 0}, {-16, 32}, {512, -768}, {-96, -64}, {-80, -64},
		{-2048, 1024}, {4096, 4096}, {-8192, -256}, {128, 2048},
	};

	for (int seed : kSeeds)
	{
		TerrainGenerator sequential(seed);
		std::vector<ChunkData> expected;
		expected.reserve(std::size(kCoords));
		for (const auto &coord : kCoords)
			expected.push_back(sequential.generateChunk(coord[0], coord[1]));

		std::vector<std::future<ChunkData>> futures;
		futures.reserve(std::size(kCoords));
		for (size_t reverse = std::size(kCoords); reverse-- > 0;)
		{
			const int x = kCoords[reverse][0];
			const int z = kCoords[reverse][1];
			futures.push_back(std::async(std::launch::async, [seed, x, z]() {
				return TerrainGenerator::getThreadLocal(seed).generateChunk(x, z);
			}));
		}

		for (size_t reverse = std::size(kCoords); reverse-- > 0;)
		{
			ChunkData actual =
				futures[std::size(kCoords) - 1 - reverse].get();
			expectChunkDataEqual(expected[reverse], actual,
							 "multi-thread generation determinism");
		}
	}
	std::cout << "concurrency: " << std::size(kSeeds) * std::size(kCoords)
			  << " chunks match across seeds, reverse order, and worker threads\n";
}

static void testTerrainProfilingDoesNotChangeOutput()
{
	TerrainGenerator normal(2026);
	TerrainGenerator profiled(2026);
	TerrainGenerationProfile profile;
	const ChunkData expected = normal.generateChunk(128, -256);
	const ChunkData actual =
		profiled.generateChunkProfiled(128, -256, profile);
	expectChunkDataEqual(expected, actual, "profiled generation determinism");
	CHECK(profile.chunks == 1, "terrain profile counts generated chunks");
	CHECK(profile.totalMs > 0.0 && profile.noise2DMs > 0.0 &&
			  profile.base3DNoiseMs > 0.0 && profile.spaghettiNoiseMs > 0.0 &&
			  profile.cavernNoiseMs > 0.0 && profile.voxelFillMs > 0.0 &&
			  profile.oreMs > 0.0 && profile.decorationMs > 0.0 &&
			  profile.vegetationMs > 0.0 && profile.borderMs > 0.0,
		  "terrain profile records every requested generation stage");
}

static glm::ivec2 locateBiome(TerrainGenerator &gen, BiomeType biome)
{
    std::vector<BiomeType> region;
    constexpr int size = 256, step = 32;
    gen.getBiomeRegion(0.f, 0.f, float(step), size, size, region);
    for (int z = 0; z < size; ++z)
        for (int x = 0; x < size; ++x)
            if (region[z * size + x] == biome)
                return {(x - size / 2) * step, (z - size / 2) * step};
    CHECK(false, "requested biome is reachable in the calibration region");
    return {};
}

static void testBorderTrunks()
{
	// Locate a forest instead of pinning an obsolete seed origin; scan 8x8
	// chunks and look for trunks rooted in border columns (x = 0 or 15) —
	// a vertical run of >= 4 logs.
	int trunkColumns = 0;
	TerrainGenerator gen(7);
    const auto center = locateBiome(gen, BIOME_FOREST);
	for (int cx = 0; cx < 8 && trunkColumns < 4; ++cx)
	{
		for (int cz = 0; cz < 8 && trunkColumns < 4; ++cz)
		{
			ChunkData data = gen.generateChunk(center.x + cx * CHUNK_SIZE, center.y + cz * CHUNK_SIZE);
			for (int z = 0; z < CHUNK_SIZE && trunkColumns < 4; ++z)
			{
				for (int x : {0, CHUNK_SIZE - 1})
				{
					int run = 0;
					for (int y = 0; y < CHUNK_HEIGHT; ++y)
					{
						run = isLogType(data.voxels[voxelIndex(x, y, z)].type) ? run + 1 : 0;
						if (run >= 4)
						{
							++trunkColumns;
							break;
						}
					}
				}
			}
		}
	}
	CHECK(trunkColumns >= 4, "trees can root in border columns (cross-chunk canopies)");
	std::cout << "cross-chunk vegetation: " << trunkColumns << " border trunk columns found\n";
}

struct ReachColumn
{
	int top{};
	int bottom{};
	bool ice{};
	float erosion{};
};

struct ReachTraceStats
{
	int frozen{};
	int thaw{};
	int falls{};
};

template <typename ColumnFn>
static bool traceReachArm(const worldgen::DrainageNode &from, const worldgen::DrainageNode &to,
						  int sea, int arm, ColumnFn &&column, ReachTraceStats &stats)
{
	using Point = std::pair<int, int>;
	const auto corridor = worldgen::ReachCorridor::from(from, to, sea);
	std::map<Point, ReachColumn> visited;
	std::queue<Point> queue;
	queue.emplace(from.x, from.z);
	visited[queue.front()] = column(from.x, from.z);
	while (!queue.empty())
	{
		const auto [x, z] = queue.front();
		queue.pop();
		if (x == to.x && z == to.z)
			return true;
		const auto current = visited.at({x, z});
		stats.frozen += current.ice;
		for (auto delta : {glm::ivec2(1, 0), glm::ivec2(-1, 0), glm::ivec2(0, 1), glm::ivec2(0, -1)})
		{
			const int u = x + delta.x, v = z + delta.y;
			if (u < std::min(from.x, to.x) - 52 || u > std::max(from.x, to.x) + 52 ||
				v < std::min(from.z, to.z) - 52 || v > std::max(from.z, to.z) + 52 ||
				visited.contains({u, v}))
				continue;
			const auto next = column(u, v);
			if (next.top < to.level || next.top > current.top || current.bottom > next.top)
				continue;
			if (corridor.split)
			{
				const float along = float(u - from.x) * corridor.ux + float(v - from.z) * corridor.uz;
				if (along < -corridor.width - 2.f || along > corridor.span + corridor.width + 2.f)
					continue;
				const float t = std::clamp(along / corridor.span, 0.f, 1.f);
				const float cross = float(v - from.z) * corridor.ux - float(u - from.x) * corridor.uz;
				const float fan = corridor.estuaryFan(t);
				const float side = cross - corridor.centerOffset(t) - corridor.estuaryDrift(fan, t, next.erosion);
				if (corridor.armsSeparated(fan) && float(arm) * side <= 0.f)
					continue;
				if (fan > 0.f)
				{
					const float armCenter = float(arm) * fan * (corridor.width + 3.f);
					const float r = corridor.armRadius(fan, arm > 0);
					if (std::abs(side - armCenter) > r + 2.5f)
						continue;
				}
			}
			stats.thaw += current.ice != next.ice;
			stats.falls += current.top - next.top >= 8;
			visited.emplace(Point{u, v}, next);
			queue.emplace(u, v);
		}
	}
	return false;
}

static void testEstuaryConnectivityRules()
{
	constexpr int sea = TerrainGenerator::SEA_LEVEL;
	worldgen::DrainageNode from{};
	from.x = 0;
	from.z = 0;
	from.elevation = 69;
	from.level = 66;
	from.rank = 69 * 8;
	from.dx = 1;
	from.dz = 0;
	from.flow = 20;
	from.discharge = 20; // order 4 -> split estuary
	from.hash = 0x12345679u; // odd -> positive side wider (0.14), negative side narrower (0.46)
	from.bend = 8.f;
	from.midGrade = 0.5f;
	from.lastGrade = 0.8f;

	worldgen::DrainageNode to{};
	to.x = 360;
	to.z = 0;
	to.elevation = 60;
	to.level = sea;
	to.rank = 60 * 8;

	const auto corridor = worldgen::ReachCorridor::from(from, to, sea);
	const auto buildGrid = [&](float gapTLo, float gapTHi, int gapArm, bool floodOuterOcean, bool asymmetricErosion) {
		return [&, gapTLo, gapTHi, gapArm, floodOuterOcean, asymmetricErosion](int x, int z) -> ReachColumn {
			const float along = float(x - from.x) * corridor.ux + float(z - from.z) * corridor.uz;
			const float t = std::clamp(along / corridor.span, 0.f, 1.f);
			const float cross = float(z - from.z) * corridor.ux - float(x - from.x) * corridor.uz;
			const float erosion = asymmetricErosion ? 0.65f * std::sin(0.04f * float(x) + 0.03f * float(z)) : 0.f;
			const float fan = corridor.estuaryFan(t);
			const float side = cross - corridor.centerOffset(t) - corridor.estuaryDrift(fan, t, erosion);
			const float lateral = std::abs(side) - fan * (corridor.width + 3.f);
			const float end = along - t * corridor.span;
			const float dist = std::hypot(lateral, end);
			const float r = corridor.armRadius(fan, side > 0.f);
			const int sideArm = side >= 0.f ? 1 : -1;
			const bool inGap = (gapArm == 0 || sideArm == gapArm) && (t >= gapTLo && t <= gapTHi);
			if (!inGap && dist <= r)
				return {t < 0.5f ? from.level : to.level, to.level - 2, false, erosion};
			if (floodOuterOcean && std::abs(side) > fan * (corridor.width + 3.f) + r + 3.f && t >= 0.35f)
				return {sea, sea - 4, false, erosion};
			return {0, 0, false, erosion};
		};
	};

	ReachTraceStats stats{};
	// 1. Both continuous arms pass (even with asymmetric widths & erosion drift).
	auto bothOk = buildGrid(2.f, 1.f, 0, false, true);
	CHECK(traceReachArm(from, to, sea, -1, bothOk, stats) &&
			  traceReachArm(from, to, sea, 1, bothOk, stats),
		  "synthetic estuary: both continuous asymmetric arms pass");

	// 2. Left arm interrupted -> left fails, right passes.
	auto leftCut = buildGrid(0.70f, 0.74f, -1, false, true);
	CHECK(!traceReachArm(from, to, sea, -1, leftCut, stats) &&
			  traceReachArm(from, to, sea, 1, leftCut, stats),
		  "synthetic estuary: interrupted left arm fails without blocking right");

	// 3. Right arm interrupted -> right fails, left passes.
	auto rightCut = buildGrid(0.70f, 0.74f, 1, false, true);
	CHECK(traceReachArm(from, to, sea, -1, rightCut, stats) &&
			  !traceReachArm(from, to, sea, 1, rightCut, stats),
		  "synthetic estuary: interrupted right arm fails without blocking left");

	// 4. Bypass via sibling arm outside the old [0.68, 0.77] band -> must fail.
	auto earlyCut = buildGrid(0.62f, 0.65f, -1, false, true);
	auto lateCut = buildGrid(0.82f, 0.85f, 1, false, true);
	CHECK(!traceReachArm(from, to, sea, -1, earlyCut, stats) &&
			  !traceReachArm(from, to, sea, 1, lateCut, stats),
		  "synthetic estuary: interruption near split/rejoin cannot bypass via sibling arm");

	// 5. Bypass via outer ocean -> must fail.
	auto oceanBypass = buildGrid(0.70f, 0.74f, -1, true, true);
	CHECK(!traceReachArm(from, to, sea, -1, oceanBypass, stats),
		  "synthetic estuary: interrupted arm cannot bypass via outer ocean");

	// 6. Vertical discontinuity (level drop without vertical voxel overlap) -> must fail.
	worldgen::DrainageNode steepFrom = from;
	steepFrom.level = 72;
	steepFrom.discharge = 4; // single-channel non-split reach
	worldgen::DrainageNode steepTo{120, 0, 67, 64, 67 * 8, 0, 0, 0, 0};
	auto brokenStep = [&](int x, int z) -> ReachColumn {
		if (std::abs(z) > 2 || x < -2 || x > 122) return {0, 0, false, 0.f};
		if (x < 60) return {72, 70, false, 0.f}; // bottom=70 > next.top=64 -> vertical gap!
		return {64, 61, false, 0.f};
	};
	CHECK(!traceReachArm(steepFrom, steepTo, sea, 0, brokenStep, stats),
		  "synthetic reach: elevation drop without vertical water continuity fails");
	auto connectedStep = [&](int x, int z) -> ReachColumn {
		if (std::abs(z) > 2 || x < -2 || x > 122) return {0, 0, false, 0.f};
		if (x == 59) return {72, 64, false, 0.f}; // plunging face reaches lower stage
		if (x < 59) return {72, 70, false, 0.f};
		return {64, 61, false, 0.f};
	};
	CHECK(traceReachArm(steepFrom, steepTo, sea, 0, connectedStep, stats),
		  "synthetic reach: plunging step with vertical continuity passes");
}

// ---------------------------------------------------------------------------
// Follow actual fluid intervals, including frozen surfaces. A step is
// traversable only if the upper column extends into the lower pool.
// Retain compact intervals instead of whole chunks along a watershed.
static void testReachConnectivity()
{
	testEstuaryConnectivityRules();
	constexpr int sea = TerrainGenerator::SEA_LEVEL;
	using Point = std::pair<int, int>;
	std::set<std::array<int,3>> unique;
	int splitArms = 0;
	ReachTraceStats traceStats{};
	int reaches = 0, high = 0, falls = 0, mouths = 0, basins = 0;
	std::vector<std::array<int, 3>> sources{
		{202607,-3,8}, {202607,-2,8}, {202607,-2,9}, {202607,-1,9},
		{202607,0,15}, {-54321,0,2}, {-54321,0,1}, {-54321,-1,1},
		{42,1,-1}, {42,1,0}, {987654,4,-22}};
	// Exercise all incoming branches of a mixed-order junction, with
	// overlapping bank stencils at different incoming stages.
	TerrainGenerator survey(987654);
	bool mixed = false;
	for (int z = -12; z <= 12 && !mixed; ++z)
	for (int x = -12; x <= 12 && !mixed; ++x)
	{
		const auto sink = survey.drainageNode(x,z);
		if (!sink.active(sea) || sink.terminal()) continue;
		std::vector<std::array<int,3>> incoming;
		std::set<int> orders, stages;
		for (int dz = -1; dz <= 1; ++dz)
		for (int dx = -1; dx <= 1; ++dx)
		{
			const auto a = survey.drainageNode(x+dx,z+dz);
			if (!a.active(sea) || a.dx != -dx || a.dz != -dz) continue;
			incoming.push_back({987654,x+dx,z+dz});
			orders.insert(a.order());
			stages.insert(a.level);
		}
		mixed = orders.size() >= 2 && stages.size() >= 2;
		if (mixed) sources.insert(sources.end(), incoming.begin(), incoming.end());
	}
	CHECK(mixed, "asymmetric confluence fixture");
	int tarns = 0;
	for (const auto &[seed, sx, sz] : sources)
	{
		TerrainGenerator gen(seed);
		std::map<Point, std::array<ReachColumn, CHUNK_SIZE * CHUNK_SIZE>> chunks;
		auto column = [&](int x, int z, bool needErosion) {
			const int u = int(uint32_t(x) % CHUNK_SIZE), v = int(uint32_t(z) % CHUNK_SIZE);
			auto [it, inserted] = chunks.try_emplace(Point{x-u, z-v});
			if (inserted)
			{
				const auto data = gen.generateChunk(x-u, z-v);
				for (int j = 0; j < CHUNK_SIZE; ++j)
				for (int i = 0; i < CHUNK_SIZE; ++i)
				{
					auto at = [&](int y) { return TextureType(data.voxels[voxelIndex(i,y,j)].type); };
					auto &c = it->second[j * CHUNK_SIZE + i];
					for (int y = CHUNK_HEIGHT - 1; y >= sea; --y)
					{
						if (!blockContainsWater(at(y)) && at(y) != ICE) continue;
						c = {y,y,at(y) == ICE,0.f};
						while (c.bottom > 1 && blockContainsWater(at(c.bottom-1))) --c.bottom;
						CHECK(at(c.bottom-1) != AIR && at(c.bottom-1) != LAVA,
							  "generated surface water has a sealed bed");
						break;
					}
				}
			}
			auto c = it->second[v * CHUNK_SIZE + u];
			if (needErosion)
				c.erosion = gen.getTerrainSample(x, z).erosion;
			return c;
		};
		int cx = sx, cz = sz;
		auto from = gen.drainageNode(cx, cz);
		CHECK(from.active(sea) && !from.terminal(), "active headwater fixture");
		high += from.level > 124;
		tarns += from.tarn();
		while (!from.terminal())
		{
			unique.insert({seed,cx,cz});
			cx += from.dx;
			cz += from.dz;
			const auto to = gen.drainageNode(cx, cz);
			// Run two independent searches through opposite sides of the
			// bar. Neither can use its sibling or the outer ocean to cross.
			const bool split = to.elevation <= sea && from.order() >= 2;
			CHECK(column(from.x,from.z,split).top == from.level && column(to.x,to.z,split).top == to.level,
				  "voxel stages agree with both graph junctions");
			auto splitCol = [&](int x, int z) { return column(x, z, split); };
			for (int arm = split ? -1 : 0; arm <= int(split); arm += 2)
			{
				const bool reached = traceReachArm(from, to, sea, arm, splitCol, traceStats);
				CHECK(reached, "four-connected descending fluid reaches downstream node");
				if (split) ++splitArms;
			}
			++reaches;
			from = to;
		}
		if (from.elevation <= sea) { ++mouths; continue; }
		++basins;
		// Traverse the actual shoreline, including seams. A closed
		// basin can meet a higher inflow but has no lower outlet.
		int area = 0, depth = 0, shore = 0;
		std::set<Point> seen;
		std::queue<Point> shoreline;
		shoreline.emplace(from.x,from.z);
		while (!shoreline.empty())
		{
			const auto [x,z] = shoreline.front();
			shoreline.pop();
			if (!seen.emplace(x,z).second || std::abs(x-from.x)>77 || std::abs(z-from.z)>77) continue;
			const auto c = column(x,z,false);
			++area;
			depth = std::max(depth, c.top - c.bottom + 1);
			for (auto delta : {glm::ivec2(1,0), glm::ivec2(-1,0), glm::ivec2(0,1), glm::ivec2(0,-1)})
			{
				const int u = x + delta.x, v = z + delta.y;
				const auto neighbor = column(u,v,false);
				if (neighbor.top == from.level) { shoreline.emplace(u,v); continue; }
				CHECK(neighbor.top >= from.level || gen.getTerrainSample(u,v).postErosionHeight >= from.level,
					  "terminal lake shore is supported up to stage");
				++shore;
			}
		}
		CHECK(area > 2000 && depth >= 10 && shore > 100, "regional lake has depth and sealed perimeter");
		std::cout << "basin " << seed << " " << from.x << "," << from.z
				  << " stage footprint=" << area << " depth=" << depth << " shore=" << shore << "\n";

	}
	falls = traceStats.falls;
	CHECK(unique.size() > 12 && splitArms >= 2 && traceStats.thaw && tarns && high && traceStats.frozen && falls && mouths && basins,
		  "complete voxel routes include falls, ice, high sources, mouths and lakes");
	std::cout << "connected voxel routes: " << reaches << " reaches, " << mouths
			  << " mouths, " << unique.size() << " unique links, " << splitArms << " arms, " << basins << " basin arrivals\n";
}

// Drainage links and the corresponding generated fluid volumes.
static void testRiverChannels()
{
	constexpr int sea = TerrainGenerator::SEA_LEVEL;
	int inland = 0, outlets = 0, lakes = 0, junctions = 0, falls = 0, seams = 0;
	std::array<int, 4> orders{};
	int dry = 0, wet = 0, through = 0;
	for (int seed : {1337, 4217, 863251})
	{
		TerrainGenerator gen(seed);
		int checked = 0;
		for (int cz = -12; cz <= 12; ++cz)
		for (int cx = -12; cx <= 12; ++cx)
		{
			const auto n = gen.drainageNode(cx, cz);
			CHECK(worldgen::drainageCell(n.x) == cx && worldgen::drainageCell(n.z) == cz,
				  "junction belongs to its world cell");
			if (n.terminal())
			{
				lakes += n.active(sea);
				continue;
			}
			const auto d = gen.drainageNode(cx + n.dx, cz + n.dz);
			CHECK(n.rank > d.rank && n.level >= d.level, "strict drainage rank and downhill water");
			CHECK(d.flow >= std::min(n.flow + 1, worldgen::catchmentCap), "downstream discharge includes upstream catchment");
			if (n.active(sea)) ++orders[n.order() - 1];
			if (n.flow == 1 && n.runoff == 1) { ++dry; CHECK(!n.active(sea), "dry headwater"); }
			if (n.flow == 1 && n.runoff >= 4) { ++wet; CHECK(n.active(sea), "wet headwater"); }
			through += n.active(sea) && n.runoff == 1;
			CHECK(!n.active(sea) || d.elevation <= sea || d.active(sea), "no lost tributary");
			CHECK(n.firstGrade <= n.midGrade && n.midGrade <= n.lastGrade, "monotone reach");
			CHECK(d.discharge >= std::min(n.discharge + d.runoff, worldgen::dischargeCap),
				  "through-flow survives dry regions");
			outlets += d.elevation <= sea;
			junctions += n.flow >= 4;
			if (!n.active(sea) || n.level <= sea || checked >= 36) continue;
			++checked;
			// Alternate between junctions and mid-reach chunks so that the
			// sample covers both flat tributary pools and steep drops.
			const int px = checked % 2 ? n.x : (n.x + d.x) / 2;
			const int pz = checked % 2 ? n.z : (n.z + d.z) / 2;
			const int x0 = px - int(uint32_t(px) % CHUNK_SIZE);
			const int z0 = pz - int(uint32_t(pz) % CHUNK_SIZE);
			const auto data = gen.generateChunk(x0, z0);
			const auto at = [&](int x, int y, int z) {
				if (x < 0 || z < 0 || x >= CHUNK_SIZE || z >= CHUNK_SIZE)
					return TextureType(data.borderVoxels[borderIndex(x, y, z)]);
				return TextureType(data.voxels[voxelIndex(x, y, z)].type);
			};
			CHECK(gen.getTerrainSample(n.x, n.z).waterLevel == n.level, "upstream junction stage matches map");
			for (int z = 0; z < CHUNK_SIZE; ++z)
			for (int x = 0; x < CHUNK_SIZE; ++x)
			{
				const int i = z * CHUNK_SIZE + x;
				if (data.biomes[i] != BIOME_RIVER && data.biomes[i] != BIOME_FROZEN_RIVER) continue;
				const auto sample = gen.getTerrainSample(x0 + x, z0 + z);
				const int y = sample.waterLevel;
				// The height map includes solid ice. The terrain query gives
				// the bed before the water column and ice crust are added.
				const int highest = at(x,y,z) == ICE ? y : sample.postErosionHeight;
				CHECK(y >= sea && data.heightMap[i] == highest &&
					  sample.postErosionHeight <= y - 2, "channel bed and point query agree");
				CHECK(blockContainsWater(at(x,y-1,z)), "water below local surface");
				CHECK(at(x,y,z) == WATER || at(x,y,z) == ICE, "local surface is water or ice");
				inland += y > sea;
				for (auto delta : {glm::ivec2(1,0), glm::ivec2(-1,0), glm::ivec2(0,1), glm::ivec2(0,-1)})
				{
					const int u = x + delta.x, v = z + delta.y;
					if (u < 0 || v < 0 || u >= CHUNK_SIZE || v >= CHUNK_SIZE) ++seams;
					if (at(u,y,v) != AIR) continue;
					const auto downstream = gen.getTerrainSample(x0 + u, z0 + v);
					const int lower = downstream.waterLevel;
					CHECK(lower >= sea && lower < y, "exposed water only at a descending step");
					if (lower >= sea && lower < y)
					{
						for (int h = lower; h < y; ++h)
							CHECK(blockContainsWater(at(x,h,z)), "unbroken vertical waterfall volume");
						CHECK(blockContainsWater(at(x,lower,z)) &&
							  (blockContainsWater(at(u,lower,v)) || at(u,lower,v) == ICE),
							  "waterfall connects to its plunge pool");
						++falls;
					}
				}
			}
			// A through-channel cannot contain a water component wholly
			// enclosed in this chunk. Flood from all four edges, allowing
			// steps only where the actual fluid intervals overlap.
			if (d.level <= sea || d.terminal()) continue;
			std::array<int, CHUNK_SIZE * CHUNK_SIZE> stages{};
			std::array<bool, CHUNK_SIZE * CHUNK_SIZE> seen{};
			std::queue<glm::ivec2> pending;
			for (int z = 0; z < CHUNK_SIZE; ++z)
			for (int x = 0; x < CHUNK_SIZE; ++x)
			{
				const int i = z * CHUNK_SIZE + x;
				if (data.biomes[i] != BIOME_RIVER && data.biomes[i] != BIOME_FROZEN_RIVER) continue;
				stages[i] = gen.getTerrainSample(x0+x,z0+z).waterLevel;
				if (!x || !z || x == CHUNK_SIZE-1 || z == CHUNK_SIZE-1)
				{
					seen[i] = true;
					pending.emplace(x,z);
				}
			}
			while (!pending.empty())
			{
				const auto p = pending.front();
				pending.pop();
				for (auto delta : {glm::ivec2(1,0), glm::ivec2(-1,0), glm::ivec2(0,1), glm::ivec2(0,-1)})
				{
					const auto q = p + delta;
					if (q.x < 0 || q.y < 0 || q.x >= CHUNK_SIZE || q.y >= CHUNK_SIZE) continue;
					const int j = q.y * CHUNK_SIZE + q.x;
					if (!stages[j] || seen[j]) continue;
					const int y = std::min(stages[j], stages[p.y * CHUNK_SIZE + p.x]);
					const auto wetAt = [&](glm::ivec2 c) {
						const auto type = at(c.x,y,c.y);
						return blockContainsWater(type) || type == ICE;
					};
					if (!wetAt(p) || !wetAt(q)) continue;
					seen[j] = true;
					pending.push(q);
				}
			}
			for (size_t i = 0; i < stages.size(); ++i)
				CHECK(!stages[i] || seen[i], "no isolated in-chunk water pocket on a through-channel");
		}
	}
	CHECK(dry && wet && through && orders[0] > orders[1] && orders[1] > orders[2] &&
		  orders[2] > orders[3] && orders[3] > 0, "climate contrast and progressively rarer large rivers");
	CHECK(inland > 100 && seams && falls && lakes && junctions && outlets,
		  "river coverage includes uplands, seams, falls, basins, tributaries and mouths");
	std::cout << "river columns above sea=" << inland << " fall faces=" << falls
			  << " seam faces=" << seams << " mouths=" << outlets << '\n';
}

static void testSealedBedsAndCaveLakes()
{
	int beds = 0, dry = 0, wet = 0, lower = 0, upper = 0, seams = 0;
	for (int seed : {863251, 4217, 1337})
	{
		TerrainGenerator gen(seed);
		// Include the known open seabed at (-3472,42,-1488) and the
		// perturbed pond bank at (-2473,64,-2472). Sample both signs.
		for (int cz = -7; cz <= 7; cz += 2)
		for (int cx = -7; cx <= 7; cx += 2)
		{
			const auto d = gen.generateChunk(cx * 496, cz * 496);
			auto at = [&](int x, int y, int z) {
				if (x < 0 || z < 0 || x >= CHUNK_SIZE || z >= CHUNK_SIZE)
					return TextureType(d.borderVoxels[borderIndex(x, y, z)]);
				return TextureType(d.voxels[voxelIndex(x, y, z)].type);
			};
			for (int z = 0; z < CHUNK_SIZE; ++z)
			for (int x = 0; x < CHUNK_SIZE; ++x)
			{
				const int height = d.heightMap[z * CHUNK_SIZE + x];
				for (int y = TerrainGenerator::SEA_LEVEL; y >= 12; --y)
				{
					const auto type = at(x, y, z);
					if (y <= 36 && y <= height - 8)
					{
						dry += type == AIR;
						wet += type == WATER;
						lower += type == WATER && y <= 22;
						upper += type == WATER && y >= 26;
					}
					if (!blockContainsWater(type)) continue;
					const auto below = at(x, y - 1, z);
					CHECK(below != AIR && below != LAVA, "water has a supported bed");
					beds += !blockContainsWater(below) && y > 36;
					seams += x == 0 || z == 0 || x == CHUNK_SIZE - 1 || z == CHUNK_SIZE - 1;
					for (auto neighbor : {at(x-1,y,z), at(x+1,y,z), at(x,y,z-1), at(x,y,z+1)})
						CHECK(neighbor != AIR && neighbor != LAVA, "no exposed fluid wall, including chunk seams");
				}
			}
		}
	}
	CHECK(beds > 1000 && seams > 1000, "sample includes extensive water surfaces and seams");
	CHECK(lower > 0 && upper > 0 && dry > wet * 4, "both lake strata exist and deep caves remain explorable");
	std::cout << "sealed beds=" << beds << " lower lake voxels=" << lower
			  << " upper=" << upper << " dry=" << dry << '\n';
}

static void testBiomeRegistry()
{
	for (int i = 0; i < BIOME_COUNT; ++i)
	{
		const auto biome = static_cast<BiomeType>(i);
		const BiomeConfig &config = TerrainGenerator::getBiomeConfig(biome);
		CHECK(biomeTypeString[i] != nullptr && biomeTypeString[i][0] != '\0',
			  "every biome has a display name");
		CHECK(config.surfaceBlock >= BEDROCK && config.surfaceBlock < COUNT,
			  "biome surface block is a valid texture");
		CHECK(config.subsurfaceBlock >= BEDROCK && config.subsurfaceBlock < COUNT,
			  "biome subsurface block is a valid texture");
		CHECK(config.underwaterBlock >= BEDROCK && config.underwaterBlock < COUNT,
			  "biome underwater block is a valid texture");
		CHECK(config.subsurfaceDepth > 0, "biome subsurface depth is positive");
		CHECK(config.treeDensity >= 0.0f && config.treeDensity <= 1.0f,
			  "biome tree density is normalized");
		CHECK(config.bushDensity >= 0.0f && config.bushDensity <= 1.0f,
			  "biome bush density is normalized");
		CHECK(config.rockDensity >= 0.0f && config.rockDensity <= 1.0f,
			  "biome rock density is normalized");
		CHECK(config.fallenLogDensity >= 0.0f && config.fallenLogDensity <= 1.0f,
			  "biome fallen-log density is normalized");
		CHECK(config.surfacePerturbAmp >= 0.0f,
			  "biome surface perturbation is non-negative");
	}
	std::cout << "biome registry: " << BIOME_COUNT
			  << " append-only entries have valid configs\n";
}

static void testPhase3BiomePresence()
{
	std::array<long long, BIOME_COUNT> counts{};
	constexpr int kRegionSize = 512;
	constexpr float kStep = 16.0f;
	constexpr int kSeeds[] = {1337, 4242, 9001};
	std::vector<BiomeType> region;

	for (int seed : kSeeds)
	{
		TerrainGenerator gen(seed);
		gen.getBiomeRegion(0.0f, 0.0f, kStep, kRegionSize, kRegionSize, region);
		for (BiomeType biome : region)
		{
			const int index = static_cast<int>(biome);
			if (index >= 0 && index < BIOME_COUNT)
				++counts[static_cast<size_t>(index)];
		}
	}

	constexpr BiomeType kPhase3Biomes[] = {
		BIOME_FLOWER_MEADOW,  BIOME_CHERRY_GROVE,   BIOME_AUTUMN_FOREST,
		BIOME_REDWOOD_FOREST, BIOME_MANGROVE_SWAMP, BIOME_BAMBOO_JUNGLE,
		BIOME_MOOR,           BIOME_GLACIER,         BIOME_FROZEN_RIVER,
		BIOME_VOLCANIC,       BIOME_OASIS,           BIOME_MUSHROOM_FIELDS,
		BIOME_CORAL_REEF,
	};
	for (BiomeType biome : kPhase3Biomes)
	{
		CHECK(counts[static_cast<size_t>(biome)] > 0,
			  "every Phase 3 biome is reachable across calibration seeds");
	}

	constexpr BiomeType kOrdinaryPhase3Biomes[] = {
		BIOME_FLOWER_MEADOW, BIOME_CHERRY_GROVE, BIOME_AUTUMN_FOREST,
		BIOME_REDWOOD_FOREST, BIOME_MANGROVE_SWAMP, BIOME_BAMBOO_JUNGLE,
		BIOME_MOOR, BIOME_FROZEN_RIVER,
	};
	constexpr long long kTotalSamples =
		static_cast<long long>(kRegionSize) * kRegionSize * std::size(kSeeds);
	constexpr long long kMinimumOrdinarySamples =
		static_cast<long long>(static_cast<double>(kTotalSamples) * 0.0045);
	for (BiomeType biome : kOrdinaryPhase3Biomes)
	{
		CHECK(counts[static_cast<size_t>(biome)] >= kMinimumOrdinarySamples,
			  "ordinary Phase 3 biome has a meaningful calibration sample");
	}

	constexpr BiomeType kBalancedLegacyBiomes[] = {
		BIOME_SNOWY_TUNDRA, BIOME_SNOWY_TAIGA, BIOME_BEACH,
		BIOME_PLAINS, BIOME_FOREST, BIOME_BIRCH_FOREST,
		BIOME_DARK_FOREST, BIOME_SWAMP, BIOME_RIVER,
		BIOME_DESERT, BIOME_SAVANNA, BIOME_JUNGLE,
		BIOME_BADLANDS, BIOME_MOUNTAINS, BIOME_SNOWY_MOUNTAINS,
	};
	constexpr long long kMinimumBalancedSamples =
		static_cast<long long>(static_cast<double>(kTotalSamples) * 0.0048);
	for (BiomeType biome : kBalancedLegacyBiomes)
	{
		CHECK(counts[static_cast<size_t>(biome)] >= kMinimumBalancedSamples,
			  std::string("ordinary legacy biome meets ~0.5% target: ") + biomeTypeString[biome]);
	}
	for (BiomeType biome : kOrdinaryPhase3Biomes)
		CHECK(counts[static_cast<size_t>(biome)] >= kMinimumBalancedSamples,
			  std::string("ordinary Phase 3 biome meets ~0.5% target: ") + biomeTypeString[biome]);

	constexpr long long kMaximumGenericSamples =
		static_cast<long long>(static_cast<double>(kTotalSamples) * 0.25);
	for (long long count : counts)
		CHECK(count <= kMaximumGenericSamples,
			  "no biome exceeds the final 25% generic-biome ceiling");

	const long long oceanSamples =
		counts[BIOME_OCEAN] + counts[BIOME_FROZEN_OCEAN] +
		counts[BIOME_CORAL_REEF];
	CHECK(oceanSamples >= kTotalSamples / 10 &&
			  oceanSamples <= kTotalSamples * 3 / 10,
		  "ocean coverage stays within the explicit 10-30% target");

	std::cout << "phase 3 biome selection: all 13 additions reachable across "
			  << std::size(kSeeds) << " seeds\n";
}

static void testPhase3FeatureBlocks()
{
	struct FeatureExpectation
	{
		BiomeType biome;
		const char *label;
		std::array<TextureType, 5> blocks;
	};

	constexpr FeatureExpectation kExpectations[] = {
		{BIOME_CHERRY_GROVE, "cherry trees",
		 {CHERRY_LOG, CHERRY_LEAVES, COUNT, COUNT, COUNT}},
		{BIOME_REDWOOD_FOREST, "redwoods",
		 {SPRUCE_LOG, SPRUCE_LEAVES, COUNT, COUNT, COUNT}},
		{BIOME_MANGROVE_SWAMP, "mangroves",
		 {MANGROVE_LOG, MANGROVE_ROOTS, MANGROVE_LEAVES, COUNT, COUNT}},
		{BIOME_BAMBOO_JUNGLE, "bamboo",
		 {BAMBOO_STALK, BAMBOO_BLOCK, COUNT, COUNT, COUNT}},
		{BIOME_OASIS, "palms",
		 {JUNGLE_LOG, JUNGLE_LEAVES, COUNT, COUNT, COUNT}},
		{BIOME_MUSHROOM_FIELDS, "giant mushrooms",
		 {MUSHROOM_STEM, RED_MUSHROOM_BLOCK, BROWN_MUSHROOM_BLOCK, COUNT, COUNT}},
		{BIOME_CORAL_REEF, "coral heads",
		 {TUBE_CORAL_BLOCK, BRAIN_CORAL_BLOCK, BUBBLE_CORAL_BLOCK,
		  FIRE_CORAL_BLOCK, HORN_CORAL_BLOCK}},
		{BIOME_VOLCANIC, "volcanic surface",
		 {BASALT, BLACKSTONE, MAGMA, COUNT, COUNT}},
	};

	constexpr int kRegionSize = 512;
	constexpr int kHalfRegion = kRegionSize / 2;
	constexpr int kStep = CHUNK_SIZE;
	TerrainGenerator gen(1337);
	std::vector<BiomeType> region;
	gen.getBiomeRegion(0.0f, 0.0f, static_cast<float>(kStep),
					   kRegionSize, kRegionSize, region);

	for (const FeatureExpectation &expectation : kExpectations)
	{
		bool found = false;
		int generatedChunks = 0;
		for (int z = 0; z < kRegionSize && !found && generatedChunks < 64; ++z)
		{
			for (int x = 0; x < kRegionSize && !found && generatedChunks < 64; ++x)
			{
				if (region[static_cast<size_t>(z) * kRegionSize + x] != expectation.biome)
					continue;

				const int worldX = (x - kHalfRegion) * kStep;
				const int worldZ = (z - kHalfRegion) * kStep;
				ChunkData data = gen.generateChunk(worldX, worldZ);
				++generatedChunks;
				for (const Voxel &voxel : data.voxels)
				{
					const TextureType type = static_cast<TextureType>(voxel.type);
					for (TextureType expected : expectation.blocks)
					{
						if (expected != COUNT && type == expected)
						{
							if (expectation.biome == BIOME_CORAL_REEF)
							{
								const auto index = &voxel - data.voxels.data();
								const int y = int(index / (CHUNK_SIZE * CHUNK_SIZE));
								const int column = int(index % (CHUNK_SIZE * CHUNK_SIZE));
								int support = y - 1;
								while (support > 0)
								{
									const auto below = data.voxels[support * CHUNK_SIZE * CHUNK_SIZE + column].type;
									if (below < TUBE_CORAL_BLOCK || below > HORN_CORAL_BLOCK) break;
									--support;
								}
								const int depth = TerrainGenerator::SEA_LEVEL - support;
								CHECK(data.biomes[column] == BIOME_CORAL_REEF && depth >= 4 &&
									  depth <= 16 && y < TerrainGenerator::SEA_LEVEL,
									  "coral stays in warm shallow reef columns");
							}
							found = true;
							break;
						}
					}
					if (found && expectation.biome != BIOME_CORAL_REEF)
						break;
				}
			}
		}
		CHECK(found, expectation.label);
	}

	std::cout << "phase 3 features: dedicated trees, bamboo, mushrooms, coral, "
				 "and volcanic blocks generated\n";
}

static void testOasisPonds()
{
	constexpr int kRegionSize = 512;
	constexpr int kHalfRegion = kRegionSize / 2;
	TerrainGenerator gen(1337);
	std::vector<BiomeType> region;
	gen.getBiomeRegion(0.0f, 0.0f, static_cast<float>(CHUNK_SIZE),
					   kRegionSize, kRegionSize, region);

	bool foundPond = false;
	int generatedChunks = 0;
	for (int z = 0; z < kRegionSize && !foundPond && generatedChunks < 64; ++z)
	{
		for (int x = 0; x < kRegionSize && !foundPond && generatedChunks < 64; ++x)
		{
			if (region[static_cast<size_t>(z) * kRegionSize + x] != BIOME_OASIS)
				continue;
			// Spend the chunk budget on pond cores, not the dry palm belt.
			const auto pond = gen.getTerrainSample((x - kHalfRegion) * CHUNK_SIZE,
												  (z - kHalfRegion) * CHUNK_SIZE);
			if (pond.waterLevel != TerrainGenerator::SEA_LEVEL) continue;
			ChunkData data = gen.generateChunk((x - kHalfRegion) * CHUNK_SIZE,
											  (z - kHalfRegion) * CHUNK_SIZE);
			++generatedChunks;
			for (int localZ = 0; localZ < CHUNK_SIZE && !foundPond; ++localZ)
			{
				for (int localX = 0; localX < CHUNK_SIZE; ++localX)
				{
					const int column = localZ * CHUNK_SIZE + localX;
					if (data.biomes[column] != BIOME_OASIS)
						continue;
					const TextureType surface = static_cast<TextureType>(
						data.voxels[voxelIndex(localX, TerrainGenerator::SEA_LEVEL,
											 localZ)]
							.type);
					if (surface == WATER &&
						data.heightMap[column] <= TerrainGenerator::SEA_LEVEL - 2)
					{
						foundPond = true;
						break;
					}
				}
			}
		}
	}

	CHECK(foundPond, "oasis has a shallow water core surrounded by palm terrain");
	std::cout << "oasis: deterministic shallow pond core validated\n";
}

static void testPhase5AquaticPolish()
{
	TerrainGenerator gen(1337);
    const auto oceanCenter = locateBiome(gen, BIOME_OCEAN);
    const auto forestCenter = locateBiome(gen, BIOME_FOREST);
	long long seagrass = 0;
	long long kelpBlocks = 0;
	long long kelpColumns = 0;
	long long oceanSand = 0;
	long long oceanGravel = 0;
	long long oceanClay = 0;
	long long checkedTreeRoots = 0;

	for (int cz = -12; cz < 12; ++cz)
	{
		for (int cx = -12; cx < 12; ++cx)
		{
			ChunkData data =
				gen.generateChunk((cx < 0 ? oceanCenter.x : forestCenter.x) + cx * CHUNK_SIZE,
                                  (cx < 0 ? oceanCenter.y : forestCenter.y) + cz * CHUNK_SIZE);
			for (int z = 0; z < CHUNK_SIZE; ++z)
			{
				for (int x = 0; x < CHUNK_SIZE; ++x)
				{
					const int column = z * CHUNK_SIZE + x;
					const int surfaceY = data.heightMap[column];
					if (data.biomes[column] == BIOME_OCEAN &&
						surfaceY < TerrainGenerator::SEA_LEVEL)
					{
						const TextureType surface = static_cast<TextureType>(
							data.voxels[voxelIndex(x, surfaceY, z)].type);
						oceanSand += surface == SAND;
						oceanGravel += surface == GRAVEL;
						oceanClay += surface == CLAY;
					}

					bool columnHasKelp = false;
					for (int y = TerrainGenerator::BEDROCK_LEVEL + 1;
						 y <= TerrainGenerator::SEA_LEVEL; ++y)
					{
						const TextureType type = static_cast<TextureType>(
							data.voxels[voxelIndex(x, y, z)].type);
						if (type == SEAGRASS || type == KELP || type == KELP_TOP)
						{
							const auto sample = gen.getTerrainSample(
								(cx < 0 ? oceanCenter.x : forestCenter.x) + cx * CHUNK_SIZE + x,
								(cx < 0 ? oceanCenter.y : forestCenter.y) + cz * CHUNK_SIZE + z);
							const int depth = sample.waterLevel - surfaceY;
							if (type == SEAGRASS)
							{
								++seagrass;
								CHECK(depth >= 1 && depth <= 12 && y == surfaceY+1 &&
									  sample.biome != BIOME_FROZEN_RIVER && sample.biome != BIOME_FROZEN_OCEAN,
									  "shallow supported seagrass");
							}
							else CHECK(depth >= 5 && depth <= 24 && y < sample.waterLevel, "kelp support depth");
						}
						if (type == KELP || type == KELP_TOP)
						{
							CHECK(data.biomes[column] == BIOME_OCEAN,
								  "kelp is restricted to temperate ocean columns");
							CHECK(y < TerrainGenerator::SEA_LEVEL && y > TerrainGenerator::SEA_LEVEL - 24,
								  "kelp remains submerged in the photic zone");
							++kelpBlocks;
							columnHasKelp = true;
						}
					}
					kelpColumns += columnHasKelp;

					// A trunk beginning immediately above the recorded terrain
					// surface must have a non-fluid support. Looking only at
					// this base avoids misclassifying vertical jungle/acacia
					// branches as independent tree roots.
					const int rootY = surfaceY + 1;
					if (rootY + 3 < CHUNK_HEIGHT &&
						isLogType(data.voxels[voxelIndex(x, rootY, z)].type))
					{
						bool trunk = true;
						for (int dy = 1; dy < 4; ++dy)
						{
							trunk = trunk &&
									isLogType(data.voxels[voxelIndex(x, rootY + dy, z)].type);
						}
						if (trunk)
						{
							const TextureType below = static_cast<TextureType>(
								data.voxels[voxelIndex(x, surfaceY, z)].type);
							CHECK(below != AIR && below != WATER && below != LAVA,
								  "tree trunks do not float over cave or fluid openings");
							++checkedTreeRoots;
						}
					}
				}
			}
		}
	}

	CHECK(kelpColumns >= 16 && kelpBlocks > kelpColumns,
		  "temperate oceans contain sparse multi-block kelp columns");
	CHECK(seagrass > 0, "survey includes seagrass");
	CHECK(oceanSand > 0 && oceanGravel > 0 && oceanClay > 0,
		  "ocean floors contain sand, gravel, and clay patches");
	CHECK(checkedTreeRoots >= 16,
		  "floating-tree check sampled representative trunks");
	std::cout << "phase 5 aquatic: kelp=" << kelpBlocks << " in "
			  << kelpColumns << " columns, seabed sand/gravel/clay="
			  << oceanSand << '/' << oceanGravel << '/' << oceanClay
			  << ", grounded trees=" << checkedTreeRoots << '\n';
}

// ---------------------------------------------------------------------------
// Phase 4 underground generation
// ---------------------------------------------------------------------------

static bool isMountainBiomeForTest(BiomeType biome)
{
	return biome == BIOME_MOUNTAINS || biome == BIOME_SNOWY_MOUNTAINS ||
		   biome == BIOME_GLACIER;
}

static bool isGold(TextureType type)
{
	return type == GOLD_ORE || type == DEEPSLATE_GOLD_ORE;
}

static void testPhase4Underground()
{
	constexpr int kSeed = 1337;
	TerrainGenerator gen(kSeed);
	long long undergroundCells = 0;
	long long caveAir = 0;
	long long caveWater = 0;
	long long caveLava = 0;
	long long deepCaveCells = 0;
	long long deepslate = 0;
	long long deepOres = 0;
	long long dripstone = 0;
	long long wetMoss = 0;
	std::array<long long, COUNT> oreCounts{};

	for (int cz = -6; cz < 6; ++cz)
	{
		for (int cx = -6; cx < 6; ++cx)
		{
			ChunkData data =
				gen.generateChunk(cx * CHUNK_SIZE, cz * CHUNK_SIZE);
			for (int z = 0; z < CHUNK_SIZE; ++z)
			{
				for (int x = 0; x < CHUNK_SIZE; ++x)
				{
					const int column = z * CHUNK_SIZE + x;
					const BiomeType biome = data.biomes[column];
					const int caveTop = std::min(95, data.heightMap[column] - 8);
					for (int y = 0; y < CHUNK_HEIGHT; ++y)
					{
						const uint8_t raw = data.voxels[voxelIndex(x, y, z)].type;
						CHECK(raw == AIR || raw < COUNT,
							  "phase 4 generated a valid block id");
						const TextureType type = static_cast<TextureType>(raw);

						if (y >= TerrainGenerator::BEDROCK_LEVEL + 1 &&
							y <= caveTop)
						{
							++undergroundCells;
							if (type == AIR)
								++caveAir;
							else if (type == WATER)
								++caveWater;
							else if (type == LAVA)
								++caveLava;
							if (y < 40 && (type == AIR || type == WATER || type == LAVA))
								++deepCaveCells;
						}

						if (type == LAVA)
						{
							CHECK(y <= 11 || (biome == BIOME_VOLCANIC && y <= 24),
								  "lava respects the global depth limit and volcanic exception");
						}
						if (type == WATER && y <= caveTop)
							CHECK(y <= 36, "aquifer water stays below its configured local table");

						if (type == DEEPSLATE)
						{
							CHECK(y < 24, "deepslate stays below its transition ceiling");
							++deepslate;
						}
						if (type == DRIPSTONE_BLOCK)
							++dripstone;
						if (type == MOSS_BLOCK && y < TerrainGenerator::SEA_LEVEL - 8)
							++wetMoss;

						switch (type)
						{
						case COAL_ORE:
						case DEEPSLATE_COAL_ORE:
							CHECK(y >= 32 && y < 192, "coal ore vertical range");
							++oreCounts[COAL_ORE];
							break;
						case IRON_ORE:
						case DEEPSLATE_IRON_ORE:
							CHECK(y >= 4 && y < 144, "iron ore vertical range");
							++oreCounts[IRON_ORE];
							break;
						case COPPER_ORE:
						case DEEPSLATE_COPPER_ORE:
							CHECK(y >= 20 && y < 112, "copper ore vertical range");
							++oreCounts[COPPER_ORE];
							break;
						case GOLD_ORE:
						case DEEPSLATE_GOLD_ORE:
							CHECK(y >= 4 && y < 48, "gold ore vertical range");
							++oreCounts[GOLD_ORE];
							break;
						case LAPIS_ORE:
						case DEEPSLATE_LAPIS_ORE:
							CHECK(y >= 4 && y < 56, "lapis ore vertical range");
							++oreCounts[LAPIS_ORE];
							break;
						case REDSTONE_ORE:
						case DEEPSLATE_REDSTONE_ORE:
							CHECK(y >= 4 && y < 32, "redstone ore vertical range");
							++oreCounts[REDSTONE_ORE];
							break;
						case DIAMOND_ORE:
						case DEEPSLATE_DIAMOND_ORE:
							CHECK(y >= 4 && y < 24, "diamond ore vertical range");
							++oreCounts[DIAMOND_ORE];
							break;
						case EMERALD_ORE:
						case DEEPSLATE_EMERALD_ORE:
							CHECK(y >= 4 && y < 112, "emerald ore vertical range");
							CHECK(isMountainBiomeForTest(biome),
								  "emerald ore is restricted to mountain columns");
							++oreCounts[EMERALD_ORE];
							break;
						default:
							break;
						}

						if (type >= DEEPSLATE_COAL_ORE &&
							type <= DEEPSLATE_REDSTONE_ORE)
						{
							CHECK(y < 24, "deepslate ore variant stays in transition layer");
							++deepOres;
						}
					}
				}
			}
		}
	}

	CHECK(undergroundCells > 0, "underground calibration sampled cells");
	CHECK(caveAir > undergroundCells / 500,
		  "multi-component caves create a measurable dry volume");
	CHECK(caveAir + caveWater + caveLava < undergroundCells / 2,
		  "caves do not excessively hollow the lower world");
	CHECK(deepCaveCells > 100, "large deep cavern volume is present");
	CHECK(caveWater > 0, "regional water aquifers are present");
	CHECK(caveLava > 0, "deep lava lakes are present");
	CHECK(deepslate > 1000, "deepslate layer is present");
	CHECK(deepOres > 0, "deepslate ore variants are generated");
	CHECK(dripstone > 0, "stalactites and stalagmites are generated");
	CHECK(wetMoss > 0, "wet cave moss patches are generated");
	for (TextureType ore : {COAL_ORE, IRON_ORE, COPPER_ORE, GOLD_ORE,
							LAPIS_ORE, REDSTONE_ORE, DIAMOND_ORE})
		CHECK(oreCounts[ore] > 0, "each non-biome ore occurs in calibration region");

	// Locate mountain and badlands chunks from the deterministic biome map,
	// then validate emerald restriction and the measurable badlands gold bonus.
	constexpr int kMapSize = 384;
	std::vector<BiomeType> region;
	gen.getBiomeRegion(0.0f, 0.0f, static_cast<float>(CHUNK_SIZE),
					   kMapSize, kMapSize, region);
	long long mountainEmerald = 0;
	long long badlandsGold = 0;
	long long controlGold = 0;
	long long volcanicCaveMagma = 0;
	int mountainChunks = 0;
	int badlandsChunks = 0;
	int controlChunks = 0;
	int volcanicChunks = 0;
	for (int z = 0; z < kMapSize; ++z)
	{
		for (int x = 0; x < kMapSize; ++x)
		{
			const BiomeType sampled =
				region[static_cast<size_t>(z) * kMapSize + x];
			const bool takeMountain =
				isMountainBiomeForTest(sampled) && mountainChunks < 40;
			const bool takeBadlands =
				sampled == BIOME_BADLANDS && badlandsChunks < 40;
			const bool takeControl =
				sampled == BIOME_PLAINS && controlChunks < 40;
			const bool takeVolcanic =
				sampled == BIOME_VOLCANIC && volcanicChunks < 40;
			if (!takeMountain && !takeBadlands && !takeControl && !takeVolcanic)
				continue;

			const int worldX = (x - kMapSize / 2) * CHUNK_SIZE;
			const int worldZ = (z - kMapSize / 2) * CHUNK_SIZE;
			ChunkData data = gen.generateChunk(worldX, worldZ);
			long long emerald = 0;
			long long gold = 0;
			for (size_t voxelIndexValue = 0;
				 voxelIndexValue < data.voxels.size(); ++voxelIndexValue)
			{
				const Voxel &voxel = data.voxels[voxelIndexValue];
				const TextureType type = static_cast<TextureType>(voxel.type);
				emerald += type == EMERALD_ORE ||
							   type == DEEPSLATE_EMERALD_ORE;
				gold += isGold(type);
				const int y = static_cast<int>(
					voxelIndexValue / (CHUNK_SIZE * CHUNK_SIZE));
				if (takeVolcanic && type == MAGMA && y < 40)
					++volcanicCaveMagma;
			}
			if (takeMountain)
			{
				mountainEmerald += emerald;
				++mountainChunks;
			}
			if (takeBadlands)
			{
				badlandsGold += gold;
				++badlandsChunks;
			}
			if (takeControl)
			{
				controlGold += gold;
				++controlChunks;
			}
			if (takeVolcanic)
				++volcanicChunks;
		}
	}

	CHECK(mountainChunks >= 16 && mountainEmerald > 0,
		  "emerald occurs in a representative mountain sample");
	CHECK(badlandsChunks >= 16 && controlChunks >= 16,
		  "gold comparison has representative biome samples");
	CHECK(badlandsGold * controlChunks >
			  controlGold * badlandsChunks * 3 / 2,
		  "badlands have a measurable gold bonus");
	CHECK(volcanicChunks >= 8 && volcanicCaveMagma > 0,
		  "volcanic caves contain deterministic magma clusters");

	std::cout << "phase 4 underground: air=" << caveAir
			  << " water=" << caveWater << " lava=" << caveLava
			  << " deep-cave=" << deepCaveCells
			  << " deep-ores=" << deepOres
			  << " dripstone=" << dripstone
			  << " badlands-gold=" << badlandsGold
			  << " control-gold=" << controlGold
			  << " cave-magma=" << volcanicCaveMagma << '\n';
}

// ---------------------------------------------------------------------------
// World invariants
// ---------------------------------------------------------------------------

static void testWorldInvariants()
{
	constexpr int kSeed = 9001;
	TerrainGenerator gen(kSeed);

	const int coords[][2] = {
		{0, 0},
		{512, -768},
		{-2048, 1024},
	};
	for (const auto &c : coords)
	{
		ChunkData data = gen.generateChunk(c[0], c[1]);

		for (int z = 0; z < CHUNK_SIZE; ++z)
		{
			for (int x = 0; x < CHUNK_SIZE; ++x)
			{
				// Bedrock floor
				for (int y = 0; y <= TerrainGenerator::BEDROCK_LEVEL; ++y)
				{
					CHECK(data.voxels[voxelIndex(x, y, z)].type == BEDROCK,
						  "bedrock floor missing");
				}

				const int col = z * CHUNK_SIZE + x;
				CHECK(data.heightMap[col] >= 1 && data.heightMap[col] < CHUNK_HEIGHT,
					  "heightMap within [1, CHUNK_HEIGHT)");
				CHECK(static_cast<int>(data.biomes[col]) >= 0 &&
						  static_cast<int>(data.biomes[col]) < BIOME_COUNT,
					  "biome id in range");
				CHECK((data.grassColors[col] >> 24) == 255u &&
						  (data.foliageColors[col] >> 24) == 255u,
					  "packed biome colors have alpha 255");

				// Elevated surface water must belong to a generated channel.
				for (int y = TerrainGenerator::SEA_LEVEL + 1; y < CHUNK_HEIGHT; ++y)
				{
					CHECK(data.voxels[voxelIndex(x, y, z)].type != WATER ||
						  data.biomes[col] == BIOME_RIVER || data.biomes[col] == BIOME_FROZEN_RIVER,
						  "elevated water belongs to a river");
				}
			}
		}
	}
	std::cout << "invariants: bedrock floor, water level, heightMap/biome/color ranges OK\n";
}

// ---------------------------------------------------------------------------
// Biome histogram calibration tool (opt-in, not run under ctest)
// ---------------------------------------------------------------------------

static int runHistogram(int argc, char **argv)
{
	int size = 2048; // world blocks covered along each axis
	int step = 4;	 // blocks per sample
	if (argc > 2)
		size = std::atoi(argv[2]);
	if (argc > 3)
		step = std::atoi(argv[3]);
	const int seed = argc > 4 ? std::atoi(argv[4]) : 1337;
	if (size <= 0 || step <= 0)
	{
		std::cerr << "usage: test_terrain --histogram [size] [step] [seed]\n";
		return 2;
	}

	TerrainGenerator gen(seed);
	std::array<long long, BIOME_COUNT> counts{};
	long long total = 0;

	constexpr int kTile = 256;
	const int tiles = std::max(1, size / (kTile * step));

	const auto t0 = std::chrono::steady_clock::now();
	std::vector<BiomeType> biomes;
	for (int tz = 0; tz < tiles; ++tz)
	{
		for (int tx = 0; tx < tiles; ++tx)
		{
			const float cx = (tx - tiles * 0.5f + 0.5f) * kTile * step;
			const float cz = (tz - tiles * 0.5f + 0.5f) * kTile * step;
			gen.getBiomeRegion(cx, cz, static_cast<float>(step), kTile, kTile, biomes);
			for (BiomeType b : biomes)
			{
				const int idx = static_cast<int>(b);
				if (idx >= 0 && idx < BIOME_COUNT)
					++counts[static_cast<size_t>(idx)];
				++total;
			}
		}
	}
	const auto t1 = std::chrono::steady_clock::now();
	const double ms = std::chrono::duration<double, std::milli>(t1 - t0).count();

	std::cout << "Biome histogram (seed " << seed << ", " << size << "x" << size
			  << " blocks, step " << step << ", " << total << " samples, " << ms
			  << " ms)\n";
	for (int i = 0; i < BIOME_COUNT; ++i)
	{
		const double pct = total ? 100.0 * static_cast<double>(counts[static_cast<size_t>(i)]) /
									   static_cast<double>(total)
								 : 0.0;
		std::cout << "  " << biomeTypeString[i] << ": " << counts[static_cast<size_t>(i)]
				  << " (" << pct << "%)\n";
	}
	return 0;
}

static int runHeightHistogram(int argc, char **argv)
{
	const int grid = (argc > 2) ? std::max(1, std::atoi(argv[2])) : 16;
	constexpr int kSeed = 1337;
	TerrainGenerator gen(kSeed);
	std::vector<int> heights;
	heights.reserve(static_cast<size_t>(grid) * grid * CHUNK_SIZE * CHUNK_SIZE);

	const int start = -(grid / 2);
	const auto t0 = std::chrono::steady_clock::now();
	for (int cz = 0; cz < grid; ++cz)
	{
		for (int cx = 0; cx < grid; ++cx)
		{
			ChunkData data = gen.generateChunk((start + cx) * CHUNK_SIZE,
											  (start + cz) * CHUNK_SIZE);
			heights.insert(heights.end(), data.heightMap.begin(), data.heightMap.end());
		}
	}
	const auto t1 = std::chrono::steady_clock::now();
	const double ms = std::chrono::duration<double, std::milli>(t1 - t0).count();

	std::sort(heights.begin(), heights.end());
	auto percentile = [&](double p) {
		const size_t index = static_cast<size_t>(
			p * static_cast<double>(heights.size() - 1));
		return heights[index];
	};

	double sum = 0.0;
	size_t alpineColumns = 0;
	for (int h : heights)
	{
		sum += static_cast<double>(h);
		alpineColumns += h >= 200 ? 1u : 0u;
	}

	const double chunks = static_cast<double>(grid) * grid;
	std::cout << "Height histogram (seed " << kSeed << ", " << grid << "x" << grid
			  << " chunks, " << heights.size() << " columns)\n"
			  << "  min/p05/p50/p95/p99/max: "
			  << heights.front() << '/' << percentile(0.05) << '/'
			  << percentile(0.50) << '/' << percentile(0.95) << '/'
			  << percentile(0.99) << '/' << heights.back() << '\n'
			  << "  mean: " << (sum / static_cast<double>(heights.size()))
			  << ", columns >= 200: "
			  << (100.0 * static_cast<double>(alpineColumns) /
				  static_cast<double>(heights.size()))
			  << "%\n"
			  << "  generation: " << ms << " ms total, " << (ms / chunks)
			  << " ms/chunk\n";
	return 0;
}

static int runTerrainProfile(int argc, char **argv)
{
	const int grid = (argc > 2) ? std::max(1, std::atoi(argv[2])) : 32;
	const int seed = (argc > 3) ? std::atoi(argv[3]) : 1337;
	TerrainGenerator gen(seed);
	TerrainGenerationProfile profile;
	profile.auditLakeDensity = std::strcmp(argv[1], "--lake-parity") == 0;
	std::vector<double> durations;
	const int start = -(grid / 2);
	for (int z = 0; z < grid; ++z)
		for (int x = 0; x < grid; ++x)
		{
			const double before = profile.totalMs;
			gen.generateChunkProfiled((start + x) * CHUNK_SIZE,
									 (start + z) * CHUNK_SIZE, profile);
			durations.push_back(profile.totalMs - before);
		}
	std::sort(durations.begin(), durations.end());

	const double chunks = static_cast<double>(profile.chunks);
	auto print = [&](const char *name, double ms) {
		const double perChunk = chunks > 0.0 ? ms / chunks : 0.0;
		const double pct =
			profile.totalMs > 0.0 ? 100.0 * ms / profile.totalMs : 0.0;
		std::cout << "  " << name << ": " << perChunk << " ms/chunk ("
				  << pct << "% of wall total)\n";
	};

	std::cout << "Terrain profile (seed " << seed << ", " << grid << 'x'
			  << grid << " chunks, " << profile.chunks << " total)\n";
	print("2D terrain + biome noise", profile.noise2DMs);
	print("Aquifer field", profile.aquiferNoiseMs - profile.caveLakeMs);
	print("Cave lakes", profile.caveLakeMs);
	std::cout << "  Generation p95 (ms): " << durations[durations.size() - 1 - durations.size() / 20] << '\n';
	if (profile.auditLakeDensity)
		std::cout << "  Lake parity (audit overhead included; scalar output retained)"
				  << " SIMD cave/ravine: " << profile.lakeCaveSimd << '/' << profile.lakeRavineSimd
				  << " checked cave/ravine: " << profile.lakeCaveChecks << '/' << profile.lakeRavineChecks
				  << " scalar-only: " << profile.lakeScalarOnly
				  << " bit mismatches: " << profile.lakeBitMismatches << '\n';
	print("Thermal erosion", profile.erosionMs);
	print("Base cave/ravine/surface 3D", profile.base3DNoiseMs);
	print("Spaghetti 3D fields", profile.spaghettiNoiseMs);
	print("Large-cavern 3D field", profile.cavernNoiseMs);
	print("Voxel column fill", profile.voxelFillMs);
	print("Ore placement", profile.oreMs);
	print("Cave decoration", profile.decorationMs);
	print("Vegetation + aquatic features", profile.vegetationMs);
	print("Border shell generation", profile.borderMs);
	std::cout << "  total: "
			  << (chunks > 0.0 ? profile.totalMs / chunks : 0.0)
			  << " ms/chunk\n";
	if (profile.auditLakeDensity &&
		(profile.lakeBitMismatches || !profile.lakeCaveChecks || !profile.lakeRavineChecks))
		return 1;
	return 0;
}

static int oreGroup(TextureType type)
{
	switch (type)
	{
	case COAL_ORE:
	case DEEPSLATE_COAL_ORE:
		return 0;
	case IRON_ORE:
	case DEEPSLATE_IRON_ORE:
		return 1;
	case COPPER_ORE:
	case DEEPSLATE_COPPER_ORE:
		return 2;
	case GOLD_ORE:
	case DEEPSLATE_GOLD_ORE:
		return 3;
	case LAPIS_ORE:
	case DEEPSLATE_LAPIS_ORE:
		return 4;
	case REDSTONE_ORE:
	case DEEPSLATE_REDSTONE_ORE:
		return 5;
	case DIAMOND_ORE:
	case DEEPSLATE_DIAMOND_ORE:
		return 6;
	case EMERALD_ORE:
	case DEEPSLATE_EMERALD_ORE:
		return 7;
	default:
		return -1;
	}
}

/// Issue #78 review: informative wall-clock comparison between the owning
/// path and the pooled-target path over identical coordinates. NOT a CI
/// gate (runner variance) - the deterministic criteria are structural and
/// live in testGenerateChunkIntoTarget (capacity stability, byte equality).
///   ./test_terrain --gen-perf [chunks] [seed]
static int runGenPerf(int argc, char **argv)
{
	const int chunks = (argc > 2) ? std::clamp(std::atoi(argv[2]), 1, 100000) : 500;
	const int seed = (argc > 3) ? std::atoi(argv[3]) : 1337;

	TerrainGenerator gen(seed);
	constexpr int kSpan = 8; // 8x8 chunk region, revisited ring
	auto coordFor = [](int i, int &cx, int &cz) {
		cx = (i % kSpan) * CHUNK_SIZE;
		cz = (i / kSpan) * CHUNK_SIZE;
	};

	using Clock = std::chrono::steady_clock;

	// Warm-up both paths (caches, allocator).
	{
		TargetBuffers warm;
		for (int i = 0; i < 16; ++i)
		{
			int cx, cz;
			coordFor(i, cx, cz);
			auto owned = gen.generateChunk(cx, cz);
			(void)owned;
			gen.generateChunkInto(cx, cz, warm.target());
		}
	}

	// A. owning path: allocates + frees a ChunkData per chunk (old hot path).
	double owningMsPerChunk = 0.0;
	{
		const auto start = Clock::now();
		for (int i = 0; i < chunks; ++i)
		{
			int cx, cz;
			coordFor(i, cx, cz);
			auto owned = gen.generateChunk(cx, cz);
			(void)owned;
		}
		const double totalMs =
			std::chrono::duration<double, std::milli>(Clock::now() - start)
				.count();
		owningMsPerChunk = totalMs / chunks;
	}

	// B. pooled-target path: same buffers reused every iteration.
	TargetBuffers reusable;
	const size_t voxelCapacity = reusable.voxels.capacity();
	double pooledMsPerChunk = 0.0;
	{
		const auto start = Clock::now();
		for (int i = 0; i < chunks; ++i)
		{
			int cx, cz;
			coordFor(i, cx, cz);
			gen.generateChunkInto(cx, cz, reusable.target());
		}
		const double totalMs =
			std::chrono::duration<double, std::milli>(Clock::now() - start)
				.count();
		pooledMsPerChunk = totalMs / chunks;
	}
	const bool capacityStable =
		reusable.voxels.capacity() == voxelCapacity;

	const double deltaPct =
		owningMsPerChunk > 0.0
			? (pooledMsPerChunk - owningMsPerChunk) / owningMsPerChunk * 100.0
			: 0.0;

	std::cout << "[Chunk Gen Perf] seed=" << seed << " chunks=" << chunks
			  << "\nowning:      " << owningMsPerChunk << " ms/chunk"
			  << "\npooled-into: " << pooledMsPerChunk << " ms/chunk"
			  << "\ndelta:       " << deltaPct << "%"
			  << "\nreused-buffer capacity stable: "
			  << (capacityStable ? "yes" : "NO") << "\n";

	CHECK(capacityStable, "gen-perf reused-buffer capacity must stay stable");
	return testmain::exitCode();
}

static int runWorldStats(int argc, char **argv)
{
	const int grid = (argc > 2) ? std::max(1, std::atoi(argv[2])) : 16;
	const int seedCount =
		(argc > 3) ? std::clamp(std::atoi(argv[3]), 1, 16) : 3;
	constexpr int kReferenceSeeds[] = {1337, 4242, 9001};
	constexpr int kDepthBounds[] = {0, 16, 32, 64, 128, CHUNK_HEIGHT};
	constexpr const char *kOreNames[] = {
		"coal", "iron", "copper", "gold",
		"lapis", "redstone", "diamond", "emerald",
	};

	std::array<long long, BIOME_COUNT> biomeCounts{};
	std::array<std::array<long long, 5>, 8> oreCounts{};
	std::vector<int> heights;
	long long oceanColumns = 0;
	long long riverColumns = 0;
	long long logBlocks = 0;
	long long foliageBlocks = 0;
	long long groundCoverBlocks = 0;
	long long kelpBlocks = 0;
	long long caveAir = 0;
	long long caveWater = 0;
	long long caveLava = 0;
	double totalMs = 0.0;

	for (int seedIndex = 0; seedIndex < seedCount; ++seedIndex)
	{
		const int seed = seedIndex < static_cast<int>(std::size(kReferenceSeeds))
							 ? kReferenceSeeds[seedIndex]
							 : 1337 + seedIndex * 7919;
		TerrainGenerator gen(seed);
		const int start = -(grid / 2);
		// Prime stride spans roughly 7.5 km at the default grid while avoiding
		// alignment with the generator's large climate periods.
		constexpr int kChunkSampleStride = 31;
		const auto t0 = std::chrono::steady_clock::now();
		for (int cz = 0; cz < grid; ++cz)
		{
			for (int cx = 0; cx < grid; ++cx)
			{
				ChunkData data = gen.generateChunk(
					(start + cx) * CHUNK_SIZE * kChunkSampleStride,
					(start + cz) * CHUNK_SIZE * kChunkSampleStride);
				for (int z = 0; z < CHUNK_SIZE; ++z)
				{
					for (int x = 0; x < CHUNK_SIZE; ++x)
					{
						const int column = z * CHUNK_SIZE + x;
						const BiomeType biome = data.biomes[column];
						++biomeCounts[static_cast<size_t>(biome)];
						oceanColumns += biome == BIOME_OCEAN ||
									   biome == BIOME_FROZEN_OCEAN ||
									   biome == BIOME_CORAL_REEF;
						riverColumns += biome == BIOME_RIVER ||
									   biome == BIOME_FROZEN_RIVER;
						heights.push_back(data.heightMap[column]);
						const int caveTop =
							std::min(95, data.heightMap[column] - 8);

						for (int y = 0; y < CHUNK_HEIGHT; ++y)
						{
							const TextureType type = static_cast<TextureType>(
								data.voxels[voxelIndex(x, y, z)].type);
							logBlocks += isLogType(static_cast<uint8_t>(type));
							foliageBlocks += blockIsFoliage(type);
							groundCoverBlocks +=
								type == COBBLESTONE || type == MOSSY_COBBLESTONE ||
								type == CACTUS || type == BAMBOO_STALK ||
								type == RED_MUSHROOM_BLOCK ||
								type == BROWN_MUSHROOM_BLOCK;
							kelpBlocks += type == KELP || type == KELP_TOP;

							const int group = oreGroup(type);
							if (group >= 0)
							{
								for (int band = 0; band < 5; ++band)
								{
									if (y >= kDepthBounds[band] &&
										y < kDepthBounds[band + 1])
									{
										++oreCounts[static_cast<size_t>(group)]
												   [static_cast<size_t>(band)];
										break;
									}
								}
							}

							if (y > TerrainGenerator::BEDROCK_LEVEL && y <= caveTop)
							{
								caveAir += type == AIR;
								caveWater += type == WATER;
								caveLava += type == LAVA;
							}
						}
					}
				}
			}
		}
		totalMs += std::chrono::duration<double, std::milli>(
					   std::chrono::steady_clock::now() - t0)
					   .count();
	}

	std::sort(heights.begin(), heights.end());
	const long long columns = static_cast<long long>(heights.size());
	auto pct = [&](long long value) {
		return columns > 0 ? 100.0 * static_cast<double>(value) /
								 static_cast<double>(columns)
						   : 0.0;
	};
	auto percentile = [&](double p) {
		return heights[static_cast<size_t>(
			p * static_cast<double>(heights.size() - 1))];
	};
	const long long above160 =
		std::count_if(heights.begin(), heights.end(), [](int h) { return h >= 160; });
	const long long above200 =
		std::count_if(heights.begin(), heights.end(), [](int h) { return h >= 200; });

	std::cout << "World statistics (" << seedCount << " seeds, " << grid << 'x'
			  << grid << " sampled chunks/seed, stride 31 chunks, " << columns
			  << " columns)\n";
	std::cout << "  height min/p50/p95/p99/max: " << heights.front() << '/'
			  << percentile(0.50) << '/' << percentile(0.95) << '/'
			  << percentile(0.99) << '/' << heights.back() << '\n';
	std::cout << "  columns >=160: " << pct(above160)
			  << "%, >=200: " << pct(above200) << "%\n";
	std::cout << "  ocean: " << pct(oceanColumns)
			  << "%, rivers: " << pct(riverColumns) << "%\n";
	std::cout << "  logs/foliage/ground-cover/kelp per chunk: "
			  << static_cast<double>(logBlocks) / (grid * grid * seedCount) << '/'
			  << static_cast<double>(foliageBlocks) / (grid * grid * seedCount)
			  << '/'
			  << static_cast<double>(groundCoverBlocks) /
					 (grid * grid * seedCount)
			  << '/'
			  << static_cast<double>(kelpBlocks) / (grid * grid * seedCount)
			  << '\n';
	std::cout << "  cave air/water/lava: " << caveAir << '/' << caveWater
			  << '/' << caveLava << '\n';
	std::cout << "  ores by Y bands [0,16) [16,32) [32,64) [64,128) [128,256):\n";
	for (size_t ore = 0; ore < std::size(kOreNames); ++ore)
	{
		std::cout << "    " << kOreNames[ore] << ':';
		for (long long count : oreCounts[ore])
			std::cout << ' ' << count;
		std::cout << '\n';
	}
	std::cout << "  generation: " << totalMs << " ms total, "
			  << totalMs / (grid * grid * seedCount) << " ms/chunk\n";
	std::cout << "  biome coverage:\n";
	for (int i = 0; i < BIOME_COUNT; ++i)
		std::cout << "    " << biomeTypeString[i] << ": "
				  << pct(biomeCounts[static_cast<size_t>(i)]) << "%\n";
	return 0;
}

static void testBiomeQueryConsistency()
{
	constexpr int kTestSeeds[] = {1337, 42, 9001};
	const std::vector<std::pair<int, int>> kStaticCoords = {
		{0, 0},
		{CHUNK_SIZE, 0},
		{0, CHUNK_SIZE},
		{CHUNK_SIZE, CHUNK_SIZE},
		{-CHUNK_SIZE, 0},
		{0, -CHUNK_SIZE},
		{-CHUNK_SIZE, -CHUNK_SIZE},
		{-160, -80},
		{-320, 4000},
		{128, -256}
	};

	bool sawRiver = false;
	bool sawMountain = false;
	bool sawCoastOrOcean = false;
	bool sawRareOrDesert = false;
	int totalColumnsChecked = 0;

	for (int seed : kTestSeeds)
	{
		TerrainGenerator gen(seed);
		std::vector<std::pair<int, int>> chunkCoords = kStaticCoords;

		// Scan a grid to locate coordinates specifically hitting mountain, river, coast, and rare biomes
		bool foundMountainCoord = false;
		bool foundRiverCoord = false;
		bool foundCoastCoord = false;
		bool foundRareCoord = false;

		for (int cz = -20; cz <= 20 && (!foundMountainCoord || !foundRiverCoord || !foundCoastCoord || !foundRareCoord); cz += 3)
		{
			for (int cx = -20; cx <= 20 && (!foundMountainCoord || !foundRiverCoord || !foundCoastCoord || !foundRareCoord); cx += 3)
			{
				const int wx = cx * CHUNK_SIZE;
				const int wz = cz * CHUNK_SIZE;
				const BiomeType b = gen.getBiomeAt(wx, wz);
				if (!foundMountainCoord && isMountainBiomeForTest(b))
				{
					chunkCoords.push_back({wx, wz});
					foundMountainCoord = true;
				}
				if (!foundRiverCoord && (b == BIOME_RIVER || b == BIOME_FROZEN_RIVER))
				{
					chunkCoords.push_back({wx, wz});
					foundRiverCoord = true;
				}
				if (!foundCoastCoord && (b == BIOME_BEACH || b == BIOME_OCEAN || b == BIOME_FROZEN_OCEAN))
				{
					chunkCoords.push_back({wx, wz});
					foundCoastCoord = true;
				}
				if (!foundRareCoord && (b == BIOME_BADLANDS || b == BIOME_OASIS || b == BIOME_MUSHROOM_FIELDS || b == BIOME_ICE_SPIKES))
				{
					chunkCoords.push_back({wx, wz});
					foundRareCoord = true;
				}
			}
		}

		for (const auto &[chunkX, chunkZ] : chunkCoords)
		{
			ChunkData chunk = gen.generateChunk(chunkX, chunkZ);

			// 1. Point query consistency: getBiomeAt vs chunkData.biomes
			for (int lz = 0; lz < CHUNK_SIZE; ++lz)
			{
				for (int lx = 0; lx < CHUNK_SIZE; ++lx)
				{
					const int col = lz * CHUNK_SIZE + lx;
					const int wx = chunkX + lx;
					const int wz = chunkZ + lz;

					const BiomeType chunkBiome = chunk.biomes[col];
					const BiomeType pointBiome = gen.getBiomeAt(wx, wz);
					CHECK(chunkBiome == pointBiome,
						  "getBiomeAt must match chunk biomes exactly (seed=" << seed
						  << " wx=" << wx << " wz=" << wz
						  << " expected=" << biomeTypeString[chunkBiome]
						  << " got=" << biomeTypeString[pointBiome] << ")");

					if (chunkBiome == BIOME_RIVER || chunkBiome == BIOME_FROZEN_RIVER)
						sawRiver = true;
					if (isMountainBiomeForTest(chunkBiome))
						sawMountain = true;
					if (chunkBiome == BIOME_BEACH || chunkBiome == BIOME_OCEAN || chunkBiome == BIOME_FROZEN_OCEAN)
						sawCoastOrOcean = true;
					if (chunkBiome == BIOME_BADLANDS || chunkBiome == BIOME_OASIS || chunkBiome == BIOME_MUSHROOM_FIELDS || chunkBiome == BIOME_ICE_SPIKES)
						sawRareOrDesert = true;

					++totalColumnsChecked;
				}
			}

			// 2. Region query consistency for single chunk: getBiomeRegion vs chunkData.biomes
			const float centerX = static_cast<float>(chunkX) + CHUNK_SIZE * 0.5f;
			const float centerZ = static_cast<float>(chunkZ) + CHUNK_SIZE * 0.5f;
			std::vector<BiomeType> region;
			gen.getBiomeRegion(centerX, centerZ, 1.0f, CHUNK_SIZE, CHUNK_SIZE, region);
			CHECK(region.size() == static_cast<size_t>(CHUNK_SIZE * CHUNK_SIZE),
				  "region size should match chunk columns");

			for (int lz = 0; lz < CHUNK_SIZE; ++lz)
			{
				for (int lx = 0; lx < CHUNK_SIZE; ++lx)
				{
					const int col = lz * CHUNK_SIZE + lx;
					CHECK(region[col] == chunk.biomes[col],
						  "getBiomeRegion must match chunk biomes exactly (seed=" << seed
						  << " chunk=(" << chunkX << "," << chunkZ << ")"
						  << " lx=" << lx << " lz=" << lz
						  << " expected=" << biomeTypeString[chunk.biomes[col]]
						  << " got=" << biomeTypeString[region[col]] << ")");
				}
			}
		}

		// 3. Multi-chunk contiguous region query covering 3x3 chunks across chunk boundaries and negatives
		constexpr int kGridChunks = 3;
		constexpr int kRegionDim = kGridChunks * CHUNK_SIZE; // 48x48 blocks
		const int originChunkX = -CHUNK_SIZE;
		const int originChunkZ = -CHUNK_SIZE;
		const float regionCenterX = static_cast<float>(originChunkX) + kRegionDim * 0.5f;
		const float regionCenterZ = static_cast<float>(originChunkZ) + kRegionDim * 0.5f;

		std::vector<BiomeType> largeRegion;
		gen.getBiomeRegion(regionCenterX, regionCenterZ, 1.0f, kRegionDim, kRegionDim, largeRegion);
		CHECK(largeRegion.size() == static_cast<size_t>(kRegionDim * kRegionDim),
			  "largeRegion size must match 48x48");

		for (int cz = 0; cz < kGridChunks; ++cz)
		{
			for (int cx = 0; cx < kGridChunks; ++cx)
			{
				const int chunkX = originChunkX + cx * CHUNK_SIZE;
				const int chunkZ = originChunkZ + cz * CHUNK_SIZE;
				ChunkData chunk = gen.generateChunk(chunkX, chunkZ);

				for (int lz = 0; lz < CHUNK_SIZE; ++lz)
				{
					for (int lx = 0; lx < CHUNK_SIZE; ++lx)
					{
						const int chunkCol = lz * CHUNK_SIZE + lx;
						const int regX = cx * CHUNK_SIZE + lx;
						const int regZ = cz * CHUNK_SIZE + lz;
						const int regCol = regZ * kRegionDim + regX;

						CHECK(largeRegion[regCol] == chunk.biomes[chunkCol],
							  "multi-chunk getBiomeRegion must match chunkData.biomes across boundaries");
						CHECK(largeRegion[regCol] == gen.getBiomeAt(chunkX + lx, chunkZ + lz),
							  "multi-chunk getBiomeRegion must match getBiomeAt across boundaries");
					}
				}
			}
		}
	}

	CHECK(sawRiver, "test coverage includes river biomes");
	CHECK(sawMountain, "test coverage includes mountain biomes");
	CHECK(sawCoastOrOcean, "test coverage includes coast or ocean biomes");
	CHECK(sawRareOrDesert, "test coverage includes rare or badlands biomes");
	std::cout << "biome query consistency: " << totalColumnsChecked
			  << " columns verified identical across generateChunk, getBiomeAt, and getBiomeRegion\n";
}

// ---------------------------------------------------------------------------
// Canonical world<->voxel-column and world<->map-pixel mapping
// (BiomeRegionGrid). Expected values are hardcoded, never derived from the
// helpers under test.
// ---------------------------------------------------------------------------

static void testWorldToVoxelColumnConvention()
{
	// Canonical convention: continuous world position -> voxel column is
	// floor(). These cases cover exactly where floor() and round() diverge.
	constexpr float kCases[] = {
		123.60f, 123.00f, -0.20f, -1.00f, -15.10f,
		-0.01f, -0.49f, -0.50f, -0.99f,
		-15.99f, -16.00f, -16.01f,
		0.0f, 0.99f, 15.99f,
	};
	constexpr int kExpected[] = {
		123, 123, -1, -1, -16,
		-1, -1, -1, -1,
		-16, -16, -17,
		0, 0, 15,
	};
	static_assert(std::size(kCases) == std::size(kExpected));

	for (size_t i = 0; i < std::size(kCases); ++i)
	{
		CHECK(worldToVoxelColumn(kCases[i]) == kExpected[i],
			  "worldToVoxelColumn X must floor (" << kCases[i] << " -> "
			  << kExpected[i] << ")");
		// Z applies the identical convention; verify it separately.
		CHECK(worldToVoxelColumn(glm::vec2(kCases[i], kCases[i])).y == kExpected[i],
			  "worldToVoxelColumn Z must floor (" << kCases[i] << " -> "
			  << kExpected[i] << ")");
	}

	// Explicit negative-transition cross cases.
	CHECK(worldToVoxelColumn(glm::vec2(-0.2f, -0.8f)) == glm::ivec2(-1, -1),
		  "world -0.2/-0.8 -> column -1/-1");
	CHECK(worldToVoxelColumn(glm::vec2(0.8f, -0.2f)) == glm::ivec2(0, -1),
		  "world 0.8/-0.2 -> column 0/-1");

	std::cout << "worldToVoxelColumn: floor convention validated on "
			  << std::size(kCases) << " hardcoded cases per axis\n";
}

static void testBiomeRegionGridMapping()
{
	// --- worldAt: center (0,0), 4x4, step 1.
	const BiomeRegionGrid g = makeBiomeRegionGrid(0.0f, 0.0f, 1.0f, 4, 4);
	CHECK(g.worldAt(0, 0) == glm::vec2(-2.0f, -2.0f), "pixel 0,0 -> world (-2,-2)");
	CHECK(g.worldAt(2, 2) == glm::vec2(0.0f, 0.0f), "pixel 2,2 -> world (0,0)");
	CHECK(g.worldAt(3, 3) == glm::vec2(1.0f, 1.0f), "pixel 3,3 -> world (1,1)");

	// --- step = 2.
	const BiomeRegionGrid g2 = makeBiomeRegionGrid(0.0f, 0.0f, 2.0f, 4, 4);
	CHECK(g2.worldAt(0, 0) == glm::vec2(-4.0f, -4.0f), "step 2: pixel 0,0 -> (-4,-4)");
	CHECK(g2.worldAt(3, 3) == glm::vec2(2.0f, 2.0f), "step 2: pixel 3,3 -> (2,2)");

	// --- step = 0.5.
	const BiomeRegionGrid g05 = makeBiomeRegionGrid(0.0f, 0.0f, 0.5f, 4, 4);
	CHECK(g05.worldAt(0, 0) == glm::vec2(-1.0f, -1.0f), "step 0.5: pixel 0,0 -> (-1,-1)");
	CHECK(g05.worldAt(3, 3) == glm::vec2(0.5f, 0.5f), "step 0.5: pixel 3,3 -> (0.5,0.5)");

	// --- fractional center.
	const BiomeRegionGrid gf = makeBiomeRegionGrid(123.47f, -87.23f, 1.0f, 4, 4);
	CHECK(std::fabs(gf.worldAt(0, 0).x - 121.47f) < 1e-4f &&
			  std::fabs(gf.worldAt(0, 0).y - (-89.23f)) < 1e-4f,
		  "fractional center: pixel 0,0 at (121.47, -89.23)");

	// --- negative center.
	const BiomeRegionGrid gn = makeBiomeRegionGrid(-1000.0f, -2000.0f, 0.5f, 8, 8);
	CHECK(std::fabs(gn.worldAt(7, 7).x - (-998.5f)) < 1e-3f &&
			  std::fabs(gn.worldAt(7, 7).y - (-1998.5f)) < 1e-3f,
		  "negative center: last pixel at (-998.5, -1998.5)");

	// --- columnAt applies the canonical floor() to the pixel's world pos.
	const BiomeRegionGrid gc = makeBiomeRegionGrid(0.2f, 0.2f, 1.0f, 4, 4);
	// pixel worlds along x: ..., -0.8, 0.2, ...
	CHECK(gc.columnAt(1, 1) == glm::ivec2(-1, -1), "world -0.8 -> column -1");
	CHECK(gc.columnAt(2, 2) == glm::ivec2(0, 0), "world 0.2 -> column 0");
	CHECK(worldToVoxelColumn(gc.worldAt(3, 1)).x == 1 &&
			  worldToVoxelColumn(gc.worldAt(3, 1)).y == -1,
		  "worldAt -> columnAt cross: world (1.2, -0.8) -> column (1, -1)");

	// --- pixelForWorld round-trips exactly for representative centers,
	// steps (incl. zoom 8 and zoom 0.1), and both grid parities.
	for (float step : {1.0f, 0.5f, 2.0f, 0.125f, 10.0f})
	{
		for (const auto &[cx, cz] : {std::pair{0.0f, 0.0f}, std::pair{123.47f, -87.23f}})
		{
			const BiomeRegionGrid grid = makeBiomeRegionGrid(cx, cz, step, 32, 25);
			for (int z = 0; z < grid.height; ++z)
			{
				for (int x = 0; x < grid.width; ++x)
				{
					const glm::ivec2 pixel = grid.pixelForWorld(grid.worldAt(x, z));
					CHECK(pixel.x == x && pixel.y == z,
						  "pixelForWorld(worldAt(x,z)) must round-trip (step="
							  << step << " pixel=" << x << "," << z << ")");
				}
			}
			// Image edges and one step beyond them.
			CHECK(grid.pixelForWorld(grid.worldAt(0, 0)) == glm::ivec2(0, 0),
				  "edge pixel 0,0 round-trips");
			CHECK(grid.pixelForWorld(grid.worldAt(31, 24)) == glm::ivec2(31, 24),
				  "edge pixel 31,24 round-trips");
			CHECK(grid.pixelForWorld(grid.worldAt(0, 0) - glm::vec2(step, 0.0f)).x == -1,
				  "one step left of the grid maps to pixel -1");
			CHECK(grid.pixelForWorld(grid.worldAt(31, 24) + glm::vec2(step, 0.0f)).x == 32,
				  "one step right of the grid maps to pixel width");
		}
	}

	// Extreme world positions must not overflow the pixel computation.
	const BiomeRegionGrid grid = makeBiomeRegionGrid(0.0f, 0.0f, 1.0f, 32, 32);
	const glm::ivec2 farPixel = grid.pixelForWorld(glm::vec2(1e9f, -1e9f));
	CHECK(farPixel.x >= grid.width && farPixel.y < 0,
		  "extreme world positions resolve outside the grid without overflow");

	std::cout << "BiomeRegionGrid: worldAt/columnAt/pixelForWorld validated\n";
}

static void testBiomeRegionCancellationAndStats()
{
	TerrainGenerator gen(1337);

	// zoom = 0.1 (step 10) over a 256x256 UI map: the tiled path. The
	// adaptive tile dimension must keep every pixel on the dense
	// vectorized path (fallback is a safety net only).
	{
		const BiomeRegionGrid grid = makeBiomeRegionGrid(0.0f, 0.0f, 10.0f, 256, 256);
		TerrainGenerator::BiomeRegionStats stats;
		std::vector<BiomeType> biomes;
		const bool completed = gen.getBiomeRegion(grid, biomes, nullptr, {}, &stats);
		CHECK(completed, "zoom 0.1 map sampling must complete");
		CHECK(biomes.size() == static_cast<size_t>(256) * 256,
			  "zoom 0.1 map output size valid");
		CHECK(stats.denseTiles > 0, "zoom 0.1 must use dense tiles");
		CHECK(stats.fallbackPixels == 0,
			  "zoom 0.1 must not use the point-query fallback");
		// Peak scratch must stay within the documented bounds: 10 float
		// fields per dense point.
		CHECK(stats.peakDensePoints <= TerrainGenerator::kMaxTileDensePoints,
			  "tiled path must stay within the per-tile scratch bound");
		CHECK(stats.peakScratchBytes ==
				  stats.peakDensePoints * TerrainGenerator::kBiomeRegionScratchFields * sizeof(float),
			  "peak scratch bytes must track peak dense points");
	}

	// Deterministic sequential multi-tile cancellation: the callback cancels
	// exactly on the fourth poll (before tile 4), so exactly three tiles run.
	{
		const BiomeRegionGrid grid = makeBiomeRegionGrid(0.0f, 0.0f, 10.0f, 256, 256);
		int polls = 0;
		std::vector<BiomeType> biomes;
		const bool completed = gen.getBiomeRegion(grid, biomes, nullptr,
												  [&polls] { return ++polls == 4; });
		CHECK(!completed, "cancelled region sampling must report interruption");
		CHECK(biomes.empty(), "cancelled region sampling must not publish partial results");
		CHECK(polls == 4, "cancellation must fire exactly at the fourth tile checkpoint");
	}

	// A never-cancelling callback must complete identically to no callback.
	{
		const BiomeRegionGrid grid = makeBiomeRegionGrid(0.0f, 0.0f, 10.0f, 64, 64);
		std::vector<BiomeType> biomes;
		CHECK(gen.getBiomeRegion(grid, biomes, nullptr, [] { return false; }),
			  "never-cancelling callback must complete");
		CHECK(biomes.size() == static_cast<size_t>(64) * 64, "output size intact");
	}

	// Single-pass domain: an immediately-true callback is honored before
	// sampling, and nothing partial is returned.
	{
		const BiomeRegionGrid grid = makeBiomeRegionGrid(0.0f, 0.0f, 1.0f, 64, 64);
		std::vector<BiomeType> biomes;
		CHECK(!gen.getBiomeRegion(grid, biomes, nullptr, [] { return true; }),
			  "single-pass cancellation must report interruption");
		CHECK(biomes.empty(), "single-pass cancellation must publish nothing");
	}

	// Single-pass cancellation observed only AFTER sampling (poll 1 before,
	// poll 2 after the dense pass): the result must still be discarded —
	// never a fully-sampled but cancelled publication.
	{
		const BiomeRegionGrid grid = makeBiomeRegionGrid(0.0f, 0.0f, 1.0f, 64, 64);
		int polls = 0;
		std::vector<BiomeType> biomes;
		const bool completed = gen.getBiomeRegion(grid, biomes, nullptr,
												  [&polls] { return ++polls >= 2; });
		CHECK(!completed, "post-sampling cancellation must report interruption");
		CHECK(biomes.empty(), "post-sampling cancellation must publish nothing");
		CHECK(polls == 2, "post-sampling cancellation must poll before and after the pass");
	}

	// Invalid grids are rejected without sampling.
	{
		std::vector<BiomeType> biomes(16, BIOME_PLAINS);
		CHECK(!gen.getBiomeRegion(makeBiomeRegionGrid(0.0f, 0.0f, 0.0f, 8, 8), biomes),
			  "zero step must be rejected");
		CHECK(!gen.getBiomeRegion(makeBiomeRegionGrid(0.0f, 0.0f, -1.0f, 8, 8), biomes),
			  "negative step must be rejected");
		CHECK(!gen.getBiomeRegion(makeBiomeRegionGrid(0.0f, 0.0f, std::nanf(""), 8, 8), biomes),
			  "NaN step must be rejected");
		CHECK(!gen.getBiomeRegion(makeBiomeRegionGrid(std::nanf(""), 0.0f, 1.0f, 8, 8), biomes),
			  "NaN center must be rejected");
		CHECK(biomes.empty(), "invalid grid must clear the output buffer");
	}

	std::cout << "biome region cancellation: multi-tile and single-pass early exit, "
			  << "post-sampling rejection, invalid-grid rejection, and dense-path stats validated\n";
}

static void testBiomeRegionDeterminism()
{
	// Same seed + same grid must produce identical biome buffers across
	// repeated calls and across independent generator instances — for both
	// the single-pass dense path and the tiled path.
	struct Case
	{
		float step;
		int size;
	};
	constexpr Case kCases[] = {
		{1.0f, 96},  // span 99x99 -> single dense pass
		{10.0f, 256}, // span 2555x2555 -> tiled path
	};

	TerrainGenerator genA(4242);
	TerrainGenerator genB(4242); // independent instance, same seed

	for (const Case &tc : kCases)
	{
		const BiomeRegionGrid grid = makeBiomeRegionGrid(123.47f, -87.23f, tc.step, tc.size, tc.size);
		std::vector<BiomeType> first, second, fromOtherGen;
		CHECK(genA.getBiomeRegion(grid, first), "determinism sampling (call 1) must complete");
		CHECK(genA.getBiomeRegion(grid, second), "determinism sampling (call 2) must complete");
		CHECK(genB.getBiomeRegion(grid, fromOtherGen), "determinism sampling (other generator) must complete");
		CHECK(first == second, "repeated calls with the same grid must be identical");
		CHECK(first == fromOtherGen, "independent generators with the same seed must agree");
	}

	std::cout << "biome region determinism: repeated calls and independent generators agree\n";
}

static void testBiomeRegionDenseTiledEquivalence()
{
	// A region whose whole dense domain exceeds the single-pass cap must be
	// bit-for-bit identical to the same columns assembled from small dense
	// sub-queries. This protects the halo handling at tile boundaries.
	TerrainGenerator gen(1337);

	constexpr int kSize = 260;
	constexpr float kStep = 2.0f; // span 519+halo > 516^2 cap -> tiled path
	const BiomeRegionGrid grid = makeBiomeRegionGrid(500.0f, -500.0f, kStep, kSize, kSize);

	std::vector<BiomeType> tiled;
	CHECK(gen.getBiomeRegion(grid, tiled), "tiled sampling must complete");

	constexpr int kBlock = 4; // independent partitioning, not the tile size
	std::vector<BiomeType> reference(static_cast<size_t>(kSize) * kSize);
	static_assert(kSize % kBlock == 0, "full blocks keep the pixel mapping exact");
	for (int bz = 0; bz < kSize; bz += kBlock)
	{
		for (int bx = 0; bx < kSize; bx += kBlock)
		{
			// Anchor the sub-grid center on an actual pixel of the original
			// grid: with this grid contract an even-size grid samples its
			// center at pixel size/2, so the reconstructed pixels coincide
			// exactly with the original ones (a half-pixel midpoint would
			// shift every column by step/2).
			const glm::vec2 blockCenter = grid.worldAt(bx + kBlock / 2,
													   bz + kBlock / 2);
			const BiomeRegionGrid blockGrid = makeBiomeRegionGrid(
				blockCenter.x, blockCenter.y, kStep, kBlock, kBlock);
			std::vector<BiomeType> block;
			CHECK(gen.getBiomeRegion(blockGrid, block), "block sampling must complete");
			for (int z = 0; z < kBlock; ++z)
				for (int x = 0; x < kBlock; ++x)
					reference[static_cast<size_t>(bz + z) * kSize + (bx + x)] =
						block[static_cast<size_t>(z) * kBlock + x];
		}
	}

	{
		size_t mismatches = 0;
		for (int z = 0; z < kSize && mismatches < 5; ++z)
			for (int x = 0; x < kSize && mismatches < 5; ++x)
			{
				const BiomeType a = tiled[static_cast<size_t>(z) * kSize + x];
				const BiomeType b = reference[static_cast<size_t>(z) * kSize + x];
				if (a != b)
				{
					++mismatches;
					const glm::ivec2 col = grid.columnAt(x, z);
					std::cerr << "MISMATCH pixel=(" << x << "," << z << ") world=("
							  << grid.worldAt(x, z).x << "," << grid.worldAt(x, z).y
							  << ") col=(" << col.x << "," << col.y << ") tiled="
							  << biomeTypeString[a] << " dense=" << biomeTypeString[b]
							  << " getBiomeAt=" << biomeTypeString[gen.getBiomeAt(col.x, col.y)]
							  << '\n';
				}
			}
		CHECK(mismatches == 0, "tiled output must be bit-for-bit identical to dense sub-queries");
	}
	std::cout << "biome region equivalence: " << kSize << "x" << kSize
			  << " tiled output matches dense sub-queries bit-for-bit\n";
}

static void testBiomeRegionGridParity()
{
	// Even size: pixel size/2 samples the center exactly.
	const BiomeRegionGrid even = makeBiomeRegionGrid(0.0f, 0.0f, 1.0f, 4, 4);
	CHECK(even.worldAt(2, 2) == glm::vec2(0.0f, 0.0f),
		  "even size: pixel size/2 = center");
	CHECK(even.worldAt(0, 0) == glm::vec2(-2.0f, -2.0f) &&
			  even.worldAt(3, 3) == glm::vec2(1.0f, 1.0f),
		  "even size: pixels sample -2, -1, 0, 1");

	// Odd size: the center falls between the two central pixels.
	const BiomeRegionGrid odd = makeBiomeRegionGrid(0.0f, 0.0f, 1.0f, 5, 5);
	CHECK(odd.worldAt(2, 2) == glm::vec2(-0.5f, -0.5f) &&
			  odd.worldAt(3, 3) == glm::vec2(0.5f, 0.5f),
		  "odd size: center straddled by pixels 2 and 3");
	bool centerSampled = false;
	for (int z = 0; z < 5; ++z)
		for (int x = 0; x < 5; ++x)
			centerSampled |= (odd.worldAt(x, z) == glm::vec2(0.0f, 0.0f));
	CHECK(!centerSampled, "odd size: no pixel samples the center exactly");

	std::cout << "BiomeRegionGrid parity: even center-on-pixel / odd center-between-pixels validated\n";
}

static void testBiomeRegionExtremeGridGuard()
{
	// Extreme grid parameters (absurd step) must not overflow the span math
	// or the noise-domain translation: the call completes deterministically
	// with clamped canonical columns.
	TerrainGenerator gen(1337);
	constexpr float kHugeStep = 1e20f;
	const BiomeRegionGrid grid = makeBiomeRegionGrid(0.0f, 0.0f, kHugeStep, 8, 8);

	std::vector<BiomeType> first, second;
	CHECK(gen.getBiomeRegion(grid, first), "extreme-step grid must complete");
	CHECK(gen.getBiomeRegion(grid, second), "extreme-step grid must repeat");
	CHECK(first == second, "extreme-step grid must be deterministic");
	CHECK(first.size() == static_cast<size_t>(8) * 8, "extreme-step output size valid");

	// Columns clamp toward the limit: pixels left of the center floor to a
	// huge negative world (clamped to -limit), the center pixel itself maps
	// to world 0 (column 0), and pixels right of it clamp to +limit.
	for (int z = 0; z < 8; ++z)
	{
		for (int x = 1; x < 4; ++x)
			CHECK(first[static_cast<size_t>(z) * 8 + x] == first[static_cast<size_t>(z) * 8],
				  "negative-clamped half resolves consistently");
		for (int x = 6; x < 8; ++x)
			CHECK(first[static_cast<size_t>(z) * 8 + x] == first[static_cast<size_t>(z) * 8 + 5],
				  "positive-clamped half resolves consistently");
	}

	std::cout << "biome region extreme grid: absurd step handled without overflow\n";
}

static void testBiomeRegionScratchRetention()
{
	TerrainGenerator gen(1337);

	// Retention contract: after any attempt (or explicit trim), no scratch
	// field may retain capacity above the tiled-path bound. Assert the
	// bound, not an exact capacity — that is allocator-independent.
	const auto checkBounded = [](const TerrainGenerator::BiomeRegionScratch &s,
								 size_t cap = TerrainGenerator::kMaxTileDensePoints) {
		for (const std::vector<float> *field :
			 {&s.temperature, &s.humidity, &s.weirdness, &s.river,
			  &s.continental, &s.erosion, &s.peaksValleys, &s.ridge,
			  &s.height, &s.erosionTemp})
			CHECK(field->capacity() <= cap,
				  "retained scratch capacity must stay within the retention policy");
	};

	// Helper contract directly: oversized fields are released, while
	// tiled-sized contents survive for reuse.
	{
		TerrainGenerator::BiomeRegionScratch s;
		s.temperature.resize(TerrainGenerator::kMaxDenseDomainPoints); // oversized
		s.height.resize(TerrainGenerator::kMaxTileDensePoints + 1);	  // oversized by one
		s.erosion.resize(TerrainGenerator::kMaxTileDensePoints);	  // tiled-sized
		s.trimOversizedCapacity();
		checkBounded(s);
		CHECK(s.erosion.size() == TerrainGenerator::kMaxTileDensePoints,
			  "tiled-sized contents must be preserved by the trim");

		// A retention cap above the absolute dense bound is clamped by the
		// trim, so even a misconfigured owner cannot exceed the bound.
		s.retainedPointsCap = std::numeric_limits<size_t>::max();
		s.temperature.resize(TerrainGenerator::kMaxDenseDomainPoints + 1);
		s.trimOversizedCapacity();
		CHECK(s.temperature.capacity() <= TerrainGenerator::kMaxDenseDomainPoints,
			  "retention cap above the dense bound must clamp");
	}

	// Dense build cancelled at the final checkpoint: the call failed, yet
	// the oversized dense capacity must still have been released.
	{
		TerrainGenerator::BiomeRegionScratch scratch;
		const BiomeRegionGrid grid = makeBiomeRegionGrid(0.0f, 0.0f, 1.0f, 256, 256);
		int polls = 0;
		std::vector<BiomeType> biomes;
		const bool completed = gen.getBiomeRegion(grid, biomes, &scratch,
												  [&polls] { return ++polls >= 2; });
		CHECK(!completed, "late-cancelled dense build must report interruption");
		CHECK(biomes.empty(), "late-cancelled dense build must publish nothing");
		CHECK(polls == 2, "late cancellation must poll before and after the dense pass");
		checkBounded(scratch);
	}

	// Successful dense build: same retention invariant on the success path.
	{
		TerrainGenerator::BiomeRegionScratch scratch;
		const BiomeRegionGrid grid = makeBiomeRegionGrid(0.0f, 0.0f, 1.0f, 256, 256);
		std::vector<BiomeType> biomes;
		CHECK(gen.getBiomeRegion(grid, biomes, &scratch), "dense build must complete");
		CHECK(biomes.size() == static_cast<size_t>(256) * 256, "dense output size valid");
		checkBounded(scratch);
	}

	// Owner-set retention policy: a dedicated scratch may retain dense
	// capacity (up to the absolute bound) so successive dense builds reuse
	// it without allocation churn.
	{
		TerrainGenerator::BiomeRegionScratch scratch;
		scratch.retainedPointsCap = TerrainGenerator::kMaxDenseDomainPoints;
		const BiomeRegionGrid grid = makeBiomeRegionGrid(0.0f, 0.0f, 1.0f, 256, 256);

		std::vector<BiomeType> first, second, third;
		CHECK(gen.getBiomeRegion(grid, first, &scratch), "dense build 1 must complete");
		const size_t retained = scratch.temperature.capacity();
		CHECK(retained > TerrainGenerator::kMaxTileDensePoints &&
				  retained <= TerrainGenerator::kMaxDenseDomainPoints,
			  "dense capacity must be retained within the absolute bound");

		CHECK(gen.getBiomeRegion(grid, second, &scratch), "dense build 2 must complete");
		CHECK(scratch.temperature.capacity() == retained,
			  "successive dense builds must reuse the retained scratch (no churn)");
		CHECK(first == second, "reused scratch must produce identical output");

		// The cap clamps to the absolute dense bound, even for absurd values.
		scratch.retainedPointsCap = std::numeric_limits<size_t>::max();
		CHECK(gen.getBiomeRegion(grid, third, &scratch), "dense build 3 must complete");
		CHECK(scratch.temperature.capacity() <= TerrainGenerator::kMaxDenseDomainPoints,
			  "retention cap must clamp to the absolute dense bound");

		// Late cancellation under the dense cap: retention stays exactly
		// within the policy — neither released below it nor grown past the
		// absolute bound.
		int polls = 0;
		const bool cancelled = !gen.getBiomeRegion(grid, third, &scratch,
												   [&polls] { return ++polls >= 2; });
		CHECK(cancelled, "late-cancelled dense build must report interruption");
		CHECK(third.empty(), "late-cancelled dense build must publish nothing");
		checkBounded(scratch, TerrainGenerator::kMaxDenseDomainPoints);
	}

	// Policy enforced even when the cap is LOWERED and the next request is
	// invalid: dense retained -> policy lowered -> invalid request -> the
	// exit guard must still apply the new (lower) policy to all 10 fields.
	{
		TerrainGenerator::BiomeRegionScratch scratch;
		scratch.retainedPointsCap = TerrainGenerator::kMaxDenseDomainPoints;
		const BiomeRegionGrid denseGrid = makeBiomeRegionGrid(0.0f, 0.0f, 1.0f, 256, 256);
		std::vector<BiomeType> biomes;
		CHECK(gen.getBiomeRegion(denseGrid, biomes, &scratch),
			  "dense build must complete");
		CHECK(scratch.temperature.capacity() > TerrainGenerator::kMaxTileDensePoints,
			  "dense capacity must be retained under the dense cap");

		scratch.retainedPointsCap = TerrainGenerator::kMaxTileDensePoints;
		const BiomeRegionGrid invalidGrid = makeBiomeRegionGrid(0.0f, 0.0f, 0.0f, 256, 256);
		CHECK(!gen.getBiomeRegion(invalidGrid, biomes, &scratch),
			  "invalid grid must be rejected");
		checkBounded(scratch);
	}

	// Zero retention cap: after a call, no capacity is retained at all.
	// The trim swaps with empty vectors, so the applied policy bound (0)
	// holds exactly; asserted through the same bound-based helper.
	{
		TerrainGenerator::BiomeRegionScratch scratch;
		scratch.retainedPointsCap = 0;
		const BiomeRegionGrid grid = makeBiomeRegionGrid(0.0f, 0.0f, 1.0f, 64, 64);
		std::vector<BiomeType> biomes;
		CHECK(gen.getBiomeRegion(grid, biomes, &scratch),
			  "build with zero retention cap must complete");
		checkBounded(scratch, 0);
	}

	// Growing dense sizes: capacity grows once for the larger domain, then
	// stays reusable for smaller ones (no shrink, no churn).
	{
		TerrainGenerator::BiomeRegionScratch scratch;
		scratch.retainedPointsCap = TerrainGenerator::kMaxDenseDomainPoints;
		const BiomeRegionGrid small = makeBiomeRegionGrid(0.0f, 0.0f, 1.0f, 128, 128);
		const BiomeRegionGrid large = makeBiomeRegionGrid(0.0f, 0.0f, 1.0f, 256, 256);
		std::vector<BiomeType> biomes;
		CHECK(gen.getBiomeRegion(small, biomes, &scratch), "small dense build must complete");
		const size_t c1 = scratch.temperature.capacity();
		CHECK(gen.getBiomeRegion(large, biomes, &scratch), "large dense build must complete");
		const size_t c2 = scratch.temperature.capacity();
		CHECK(gen.getBiomeRegion(small, biomes, &scratch), "small dense rebuild must complete");
		const size_t c3 = scratch.temperature.capacity();
		CHECK(c1 < c2, "capacity must grow once for the larger dense domain");
		CHECK(c2 == c3, "capacity must stay reusable for smaller domains");
		CHECK(c2 <= TerrainGenerator::kMaxDenseDomainPoints,
			  "grown capacity must stay within the absolute dense bound");
	}

	std::cout << "biome region scratch retention: oversized capacity trimmed after "
			  << "success and cancellation, tiled-sized capacity preserved, "
			  << "owner-set dense retention churn-free and bounded\n";
}

static void testBiomeMapGridMatchesPointQueries()
{
	// Terrain <-> UI cross test: the biome rendered at the player's map pixel
	// must equal getBiomeAt() of the player's canonical voxel column whenever
	// the nearest display pixel actually represents that column.
	TerrainGenerator gen(1337);

	struct GridCase
	{
		float centerX;
		float centerZ;
		float zoom;
		int size;
	};
	constexpr GridCase kGrids[] = {
		{0.0f, 0.0f, 1.0f, 33},        // odd size: center falls between two pixels
		{0.0f, 0.0f, 0.5f, 32},        // step 2
		{123.47f, -87.23f, 2.0f, 32},  // step 0.5, fractional center
		{123.47f, -87.23f, 8.0f, 24},  // step 0.125, fractional center
		{-0.5f, -1.25f, 1.0f, 32},     // negative near-zero center
		{500.0f, -500.0f, 0.25f, 32},  // step 4
	};

	constexpr glm::vec2 kPlayers[] = {
		{0.0f, 0.0f}, {0.5f, -0.5f}, {-0.1f, 0.1f}, {-0.99f, -0.01f},
		{123.60f, -87.20f}, {-15.10f, 44.80f}, {100.3f, 200.7f},
		{0.0f, -0.1f}, {16.0f, -16.0f},
	};

	int checked = 0;
	for (const auto &gc : kGrids)
	{
		const BiomeRegionGrid grid =
			makeBiomeRegionGrid(gc.centerX, gc.centerZ, 1.0f / gc.zoom, gc.size, gc.size);
		std::vector<BiomeType> region;
		CHECK(gen.getBiomeRegion(grid, region), "grid sampling must complete");

		for (const glm::vec2 &player : kPlayers)
		{
			const glm::ivec2 pixel = grid.pixelForWorld(player);
			if (pixel.x < 0 || pixel.y < 0 ||
				pixel.x >= grid.width || pixel.y >= grid.height)
				continue; // marker outside the map is simply not drawn

			const glm::ivec2 column = worldToVoxelColumn(player);
			// The display pixel represents the player's column only when the
			// pixel's own world position floors to the same column.
			if (grid.columnAt(pixel.x, pixel.y) != column)
				continue;

			const BiomeType mapBiome =
				region[static_cast<size_t>(pixel.y) * grid.width + pixel.x];
			const BiomeType pointBiome = gen.getBiomeAt(column.x, column.y);
			CHECK(mapBiome == pointBiome,
				  "map pixel under the player marker must match getBiomeAt (grid="
					  << gc.centerX << "," << gc.centerZ << " zoom=" << gc.zoom
					  << " player=" << player.x << "," << player.y
					  << " map=" << biomeTypeString[mapBiome]
					  << " point=" << biomeTypeString[pointBiome] << ")");
			++checked;
		}

		// Pixel walk: place the player exactly at each (strided) pixel's world
		// position — a fractional position whenever center/step are fractional.
		// The nearest display pixel then always represents the player's column,
		// so every visited pair must agree.
		for (int z = 0; z < grid.height; z += 5)
		{
			for (int x = 0; x < grid.width; x += 5)
			{
				const glm::vec2 player = grid.worldAt(x, z);
				const glm::ivec2 pixel = grid.pixelForWorld(player);
				CHECK(pixel == glm::ivec2(x, z), "player at pixel world maps back to the pixel");

				const glm::ivec2 column = worldToVoxelColumn(player);
				CHECK(grid.columnAt(x, z) == column,
					  "pixel column equals player floor column");
				const BiomeType mapBiome =
					region[static_cast<size_t>(z) * grid.width + x];
				const BiomeType pointBiome = gen.getBiomeAt(column.x, column.y);
				CHECK(mapBiome == pointBiome,
					  "pixel-walk map biome must match getBiomeAt (zoom="
						  << gc.zoom << " pixel=" << x << "," << z << ")");
				++checked;
			}
		}
	}
	CHECK(checked > 50, "cross test exercised enough pixel/column pairs");

	std::cout << "terrain/UI cross: " << checked
			  << " player pixel/column pairs agree between biome map and getBiomeAt\n";
}

static void testBiomeRegionMultiStepAndZoomConsistency()
{
	using Clock = std::chrono::steady_clock;
	constexpr int kTestSeeds[] = {1337, 42};
	constexpr float kZoomLevels[] = {0.1f, 0.25f, 0.5f, 1.0f, 2.0f, 4.0f, 8.0f};

	struct TestCase
	{
		float centerX;
		float centerZ;
		int width;
		int height;
		const char *description;
	};

	const TestCase kCases[] = {
		{0.0f, 0.0f, 32, 32, "origin centered"},
		{123.47f, -87.23f, 32, 32, "fractional coordinates"},
		{-0.5f, -1.25f, 32, 32, "near zero negative transition"},
		{-16.0f, -15.75f, 32, 32, "chunk boundary negative transition"},
		{500.0f, -500.0f, 48, 48, "large coordinate non-power-of-two"}
	};

	int totalPixelsVerified = 0;
	int totalUniqueChunks = 0;

	for (int seed : kTestSeeds)
	{
		TerrainGenerator gen(seed);

		for (float zoom : kZoomLevels)
		{
			const float step = 1.0f / zoom;

			for (const auto &tc : kCases)
			{
				const BiomeRegionGrid grid =
					makeBiomeRegionGrid(tc.centerX, tc.centerZ, step, tc.width, tc.height);
				std::vector<BiomeType> region;
				CHECK(gen.getBiomeRegion(grid, region),
					  "region sampling must complete (seed=" << seed << " zoom=" << zoom << ")");

				CHECK(region.size() == static_cast<size_t>(tc.width * tc.height),
					  "region size must match requested dimensions");

				for (int zi = 0; zi < tc.height; ++zi)
				{
					for (int xi = 0; xi < tc.width; ++xi)
					{
						const glm::ivec2 col = grid.columnAt(xi, zi);
						const BiomeType expectedBiome = gen.getBiomeAt(col.x, col.y);
						const BiomeType actualBiome = region[zi * tc.width + xi];

						CHECK(actualBiome == expectedBiome,
							  "region pixel must match getBiomeAt (seed=" << seed
							  << " zoom=" << zoom << " step=" << step
							  << " case=" << tc.description
							  << " pixel=(" << xi << "," << zi << ")"
							  << " col=(" << col.x << "," << col.y << ")"
							  << " expected=" << biomeTypeString[expectedBiome]
							  << " got=" << biomeTypeString[actualBiome] << ")");

						++totalPixelsVerified;
					}
				}

				// If step < 1.0, verify sub-block discretization:
				// adjacent pixels mapping to the same discrete column must have identical biomes
				if (step < 1.0f)
				{
					for (int zi = 0; zi < tc.height; ++zi)
					{
						for (int xi = 0; xi < tc.width - 1; ++xi)
						{
							const glm::ivec2 colA = grid.columnAt(xi, zi);
							const glm::ivec2 colB = grid.columnAt(xi + 1, zi);
							if (colA == colB)
							{
								CHECK(region[zi * tc.width + xi] == region[zi * tc.width + (xi + 1)],
									  "adjacent pixels on the same column must match");
							}
						}
					}
				}
			}
		}

		// Direct chunk comparison for integer steps (step = 1.0, 2.0, 4.0).
		// Chunks are cached so every unique chunk is generated exactly once
		// instead of once per pixel.
		for (float step : {1.0f, 2.0f, 4.0f})
		{
			constexpr int kSize = 16;
			const int originChunkX = -16;
			const int originChunkZ = -16;
			const float cx = static_cast<float>(originChunkX) + kSize * step * 0.5f;
			const float cz = static_cast<float>(originChunkZ) + kSize * step * 0.5f;

			const BiomeRegionGrid grid = makeBiomeRegionGrid(cx, cz, step, kSize, kSize);
			std::vector<BiomeType> region;
			CHECK(gen.getBiomeRegion(grid, region), "integer-step region sampling must complete");

			std::map<std::pair<int, int>, ChunkData> chunkCache;
			auto getCachedChunk = [&](int chX, int chZ) -> const ChunkData & {
				const auto it = chunkCache.find({chX, chZ});
				if (it != chunkCache.end())
					return it->second;
				return chunkCache.emplace(std::make_pair(chX, chZ),
										  gen.generateChunk(chX, chZ))
					.first->second;
			};

			for (int zi = 0; zi < kSize; ++zi)
			{
				for (int xi = 0; xi < kSize; ++xi)
				{
					const glm::ivec2 col = grid.columnAt(xi, zi);

					// Determine which chunk contains this column
					const int chX = (col.x >= 0) ? (col.x / CHUNK_SIZE) * CHUNK_SIZE
												 : ((col.x - (CHUNK_SIZE - 1)) / CHUNK_SIZE) * CHUNK_SIZE;
					const int chZ = (col.y >= 0) ? (col.y / CHUNK_SIZE) * CHUNK_SIZE
												 : ((col.y - (CHUNK_SIZE - 1)) / CHUNK_SIZE) * CHUNK_SIZE;
					const int lx = col.x - chX;
					const int lz = col.y - chZ;

					const ChunkData &chunk = getCachedChunk(chX, chZ);
					const BiomeType chunkBiome = chunk.biomes[lz * CHUNK_SIZE + lx];
					CHECK(region[zi * kSize + xi] == chunkBiome,
						  "region pixel for integer step must match chunk data");
				}
			}

			totalUniqueChunks = std::max(totalUniqueChunks,
										 static_cast<int>(chunkCache.size()));
		}
	}

	// Performance/informational benchmark on a realistic 256x256 UI map.
	// Not a CI wall-clock gate: printed for calibration and manual regression
	// tracking across zoom levels (docs/terrain-generation.md).
	{
		TerrainGenerator gen(1337);
		std::vector<BiomeType> fullMap;
		constexpr int kMapDim = 256;
		for (float zoom : {0.1f, 0.25f, 0.5f, 1.0f, 2.0f, 4.0f, 8.0f})
		{
			const float step = 1.0f / zoom;
			const BiomeRegionGrid grid = makeBiomeRegionGrid(0.0f, 0.0f, step, kMapDim, kMapDim);
			TerrainGenerator::BiomeRegionStats stats;
			const auto tStart = Clock::now();
			const bool ok = gen.getBiomeRegion(grid, fullMap, nullptr, {}, &stats);
			const double ms = std::chrono::duration<double, std::milli>(Clock::now() - tStart).count();
			CHECK(ok && fullMap.size() == static_cast<size_t>(kMapDim) * kMapDim,
				  "256x256 map output size valid");
			std::cout << "  [UI Map Perf] zoom=" << zoom << " (step=" << step << "): "
					  << ms << " ms (" << (kMapDim * kMapDim / (ms * 1000.0)) << " Mpixels/sec)"
					  << " denseTiles=" << stats.denseTiles
					  << " fallbackPixels=" << stats.fallbackPixels
					  << " peakScratchBytes=" << stats.peakScratchBytes
					  << " avgMsPerTile=" << (stats.denseTiles ? ms / static_cast<double>(stats.denseTiles) : ms)
					  << '\n';
			// Deterministic (not wall-clock) regression gate: every UI map
			// zoom must stay on the vectorized dense tile path.
			CHECK(stats.fallbackPixels == 0,
				  "UI map sampling must not fall back to point queries");
		}
	}

	std::cout << "biome region multi-step consistency: " << totalPixelsVerified
			  << " pixels verified across all zoom levels, steps, and fractional coordinates ("
			  << totalUniqueChunks << " unique chunks generated via cache)\n";
}

static void testBiomeRegionSparseDiamondBitExactness()
{
	auto samplesBitEqual = [](const TerrainGenerator::TerrainSample &a,
							  const TerrainGenerator::TerrainSample &b) {
		auto fEq = [](float x, float y) {
			return std::bit_cast<uint32_t>(x) == std::bit_cast<uint32_t>(y);
		};
		if (a.postErosionHeight != b.postErosionHeight || a.biome != b.biome ||
			a.waterLevel != b.waterLevel || a.regionId != b.regionId ||
			a.geologyId != b.geologyId || a.featureMask != b.featureMask ||
			!fEq(a.continentality, b.continentality) ||
			!fEq(a.erosion, b.erosion) ||
			!fEq(a.weirdness, b.weirdness) ||
			!fEq(a.temperature, b.temperature) ||
			!fEq(a.humidity, b.humidity) ||
			!fEq(a.uplift, b.uplift) ||
			!fEq(a.fragmentation, b.fragmentation) ||
			!fEq(a.landFactor, b.landFactor) ||
			!fEq(a.shelfFactor, b.shelfFactor))
			return false;
		for (size_t i = 0; i < a.reliefWeights.size(); ++i)
			if (!fEq(a.reliefWeights[i], b.reliefWeights[i]))
				return false;
		return true;
	};

	struct SparseCase
	{
		int seed;
		float centerX;
		float centerZ;
		float step;
		int size;
		int stride;
		const char *label;
	};
	constexpr SparseCase kCases[] = {
		{1337, 0.0f, 0.0f, 10.0f, 256, 1, "seed1337_zoom0.10_full256"},
		{42, 0.0f, 0.0f, 10.0f, 256, 5, "seed42_zoom0.10_256"},
		{863251, 0.0f, 0.0f, 10.0f, 256, 5, "seed863251_zoom0.10_256"},
		{1337, 0.0f, 0.0f, 4.0f, 256, 1, "seed1337_zoom0.25_full256"},
		{42, 123.47f, -87.23f, 64.0f, 64, 1, "seed42_macro_step64"},
		{1337, 0.0f, 0.0f, 1e20f, 16, 1, "seed1337_extreme_step1e20"},
	};

	constexpr int kColumnLimit = 1000000000;
	size_t totalChecked = 0;
	size_t riverChecked = 0;

	for (const SparseCase &tc : kCases)
	{
		TerrainGenerator gen(tc.seed);
		const BiomeRegionGrid grid =
			makeBiomeRegionGrid(tc.centerX, tc.centerZ, tc.step, tc.size, tc.size);

		std::vector<TerrainGenerator::TerrainSample> samples;
		TerrainGenerator::BiomeRegionStats stats{};
		CHECK(gen.getTerrainSampleRegion(grid, samples, nullptr, {}, &stats),
			  "sparse sample region must succeed (" << tc.label << ")");
		CHECK(stats.denseTiles > 0 && stats.fallbackPixels == 0,
			  "sparse sample region must stay on vectorized path with 0 fallback (" << tc.label << ")");
		CHECK(stats.peakDensePoints <= TerrainGenerator::kMaxTileDensePoints,
			  "sparse sample region scratch must stay within tiled bound (" << tc.label << ")");

		std::vector<BiomeType> biomes;
		TerrainGenerator::BiomeRegionStats biomeStats{};
		CHECK(gen.getBiomeRegion(grid, biomes, nullptr, {}, &biomeStats),
			  "sparse biome region must succeed (" << tc.label << ")");
		CHECK(biomeStats.denseTiles == stats.denseTiles && biomeStats.fallbackPixels == 0,
			  "biome and sample region stats must agree (" << tc.label << ")");

		size_t mismatches = 0;
		for (int z = 0; z < tc.size; ++z)
		{
			for (int x = 0; x < tc.size; ++x)
			{
				const size_t idx = static_cast<size_t>(z) * tc.size + x;
				CHECK(biomes[idx] == samples[idx].biome,
					  "biome region must match sample region (" << tc.label << ")");
				const bool isRiver = (samples[idx].biome == BIOME_RIVER ||
									  samples[idx].biome == BIOME_FROZEN_RIVER ||
									  samples[idx].waterLevel > TerrainGenerator::SEA_LEVEL);
				if ((x % tc.stride != 0 || z % tc.stride != 0) && !isRiver)
					continue;

				const glm::ivec2 rawCol = grid.columnAt(x, z);
				const int cx = std::clamp(rawCol.x, -kColumnLimit, kColumnLimit);
				const int cz = std::clamp(rawCol.y, -kColumnLimit, kColumnLimit);
				const auto ref = gen.getTerrainSample(cx, cz);
				if (!samplesBitEqual(samples[idx], ref))
				{
					if (mismatches < 5)
					{
						std::cerr << "SPARSE MISMATCH " << tc.label << " pixel=(" << x << "," << z
								  << ") col=(" << cx << "," << cz << ") got(h=" << samples[idx].postErosionHeight
								  << ",b=" << biomeTypeString[samples[idx].biome]
								  << ",w=" << samples[idx].waterLevel << ") ref(h=" << ref.postErosionHeight
								  << ",b=" << biomeTypeString[ref.biome]
								  << ",w=" << ref.waterLevel << ")\n";
					}
					++mismatches;
				}
				++totalChecked;
				if (isRiver)
					++riverChecked;
			}
		}
		CHECK(mismatches == 0,
			  "sparse diamond sample region must be bit-for-bit identical to getTerrainSample ("
				  << tc.label << ", mismatches=" << mismatches << ")");
	}

	CHECK(riverChecked > 200, "sparse diamond bit-exactness test must cover river/elevated-water pixels");
	std::cout << "sparse diamond bit-exactness: " << totalChecked
			  << " TerrainSample columns (" << riverChecked
			  << " river/elevated-water) matched getTerrainSample bit-for-bit\n";
}

static void testRegionalGeologyVoxelContinuity()
{
	auto isStrataBand = [](uint8_t t) {
		return t == TERRACOTTA || t == ORANGE_TERRACOTTA || t == YELLOW_TERRACOTTA ||
			   t == RED_TERRACOTTA || t == BROWN_TERRACOTTA || t == WHITE_TERRACOTTA ||
			   t == RED_SANDSTONE;
	};
	auto isOreVoxel = [](uint8_t t) {
		return t == COAL_ORE || t == IRON_ORE || t == COPPER_ORE || t == GOLD_ORE ||
			   t == LAPIS_ORE || t == REDSTONE_ORE || t == DIAMOND_ORE || t == EMERALD_ORE ||
			   (t >= DEEPSLATE_COAL_ORE && t <= DEEPSLATE_REDSTONE_ORE);
	};
	// Exact core/shell contract predicate (P3-02):
	// Surface vegetation, props, ice, boulders, and surface/cliff geology (including
	// surface MOSS_BLOCK, MAGMA, DRIPSTONE_BLOCK) are generated in BOTH core and shell
	// and MUST match bit-for-bit. Only the two core-only underground passes may differ:
	//   1) Ores replacing an ore-host rock in the core.
	//   2) Underground cave decorations (y < min(80, h - 6)): DRIPSTONE_BLOCK grown
	//      into cave AIR, or MOSS_BLOCK/MAGMA replacing an underground ore-host rock.
	auto isAuthorizedCoreOnlyOverwrite = [&](int y, int colHeight, uint8_t shellVoxel, uint8_t coreVoxel) {
		if (shellVoxel == coreVoxel)
			return true;
		const auto shellT = static_cast<TextureType>(shellVoxel);
		const auto coreT = static_cast<TextureType>(coreVoxel);
		if (isOreVoxel(coreVoxel) && blockIsOreHost(shellT))
			return true;
		const int caveDecoLimit = std::min(80, colHeight - 6);
		if (y > TerrainGenerator::BEDROCK_LEVEL + 1 && y < caveDecoLimit)
		{
			if (coreT == DRIPSTONE_BLOCK && shellT == AIR)
				return true;
			if ((coreT == MOSS_BLOCK || coreT == MAGMA) && blockIsOreHost(shellT))
				return true;
		}
		return false;
	};
	// Negative self-tests (P3-02): verify geological and surface mismatches are caught.
	{
		CHECK(!isAuthorizedCoreOnlyOverwrite(90, 95, STONE, GRANITE),
			  "base-terrain geological mismatch (STONE vs GRANITE) is rejected");
		CHECK(!isAuthorizedCoreOnlyOverwrite(80, 90, TERRACOTTA, RED_SANDSTONE),
			  "badlands strata mismatch (TERRACOTTA vs RED_SANDSTONE) is rejected");
		CHECK(!isAuthorizedCoreOnlyOverwrite(95, 95, BASALT, MAGMA),
			  "surface volcanic MAGMA mismatch is not exempted");
		CHECK(!isAuthorizedCoreOnlyOverwrite(95, 95, GRASS_TOP, MOSS_BLOCK),
			  "surface MOSS_BLOCK mismatch is not exempted");
		CHECK(!isAuthorizedCoreOnlyOverwrite(92, 95, DIORITE, DRIPSTONE_BLOCK),
			  "cliff-face DRIPSTONE_BLOCK mismatch is not exempted");
		CHECK(!isAuthorizedCoreOnlyOverwrite(40, 95, MAGMA, BASALT),
			  "shell-side MAGMA mismatch is not exempted");
		CHECK(!isAuthorizedCoreOnlyOverwrite(95, 95, GRASS_TOP, OAK_LOG),
			  "surface vegetation mismatch is not exempted");
		CHECK(isAuthorizedCoreOnlyOverwrite(40, 95, STONE, IRON_ORE),
			  "core-only ore over ore-host is authorized");
		CHECK(isAuthorizedCoreOnlyOverwrite(40, 95, AIR, DRIPSTONE_BLOCK),
			  "underground cave dripstone in air is authorized");
		CHECK(isAuthorizedCoreOnlyOverwrite(40, 95, STONE, MOSS_BLOCK),
			  "underground cave moss over ore-host is authorized");
	}
	auto isExposedVoxel = [](const ChunkData &c, int x, int y, int z) {
		auto sample = [&](int nx, int ny, int nz) -> uint8_t {
			if (ny < 0 || ny >= CHUNK_HEIGHT) return AIR;
			if (nx >= 0 && nx < CHUNK_SIZE && nz >= 0 && nz < CHUNK_SIZE)
				return c.voxels[ny * CHUNK_SIZE * CHUNK_SIZE + nz * CHUNK_SIZE + nx].type;
			return c.borderVoxels[(ny + 1) * 18 * 18 + (nz + 1) * 18 + (nx + 1)];
		};
		const int dirs[6][3] = {{1,0,0},{-1,0,0},{0,1,0},{0,-1,0},{0,0,1},{0,0,-1}};
		for (const auto &d : dirs)
		{
			const uint8_t nb = sample(x + d[0], y + d[1], z + d[2]);
			if (nb == AIR || nb == WATER)
				return true;
		}
		return false;
	};

	// 0. Synthetic negative self-test (P3-02): verify continuity metric catches
	//    artificial strata disappearance and abrupt phase jumps at chunk borders.
	{
		struct SyntheticMetric {
			size_t expected{0}, nonStrataTransitions{0}, exact{0}, smoothDip{0};
		};
		auto evalSynthetic = [&](const std::vector<uint8_t> &sideA,
								 const std::vector<uint8_t> &sideB) {
			SyntheticMetric m{};
			for (size_t y = 1; y + 1 < sideA.size(); ++y)
			{
				++m.expected;
				if (isStrataBand(sideA[y]) != isStrataBand(sideB[y]))
					++m.nonStrataTransitions;
				if (isStrataBand(sideA[y]) && isStrataBand(sideB[y]))
				{
					if (sideA[y] == sideB[y]) ++m.exact;
					if (sideA[y] == sideB[y] || sideA[y] == sideB[y - 1] || sideA[y] == sideB[y + 1])
						++m.smoothDip;
				}
			}
			return m;
		};
		const std::vector<uint8_t> goodA = {
			TERRACOTTA, TERRACOTTA, ORANGE_TERRACOTTA, ORANGE_TERRACOTTA,
			YELLOW_TERRACOTTA, RED_SANDSTONE, RED_TERRACOTTA, WHITE_TERRACOTTA,
			BROWN_TERRACOTTA, TERRACOTTA};
		const std::vector<uint8_t> droppedB(goodA.size(), STONE);
		const std::vector<uint8_t> jumpedB = {
			WHITE_TERRACOTTA, BROWN_TERRACOTTA, RED_TERRACOTTA, RED_SANDSTONE,
			TERRACOTTA, WHITE_TERRACOTTA, YELLOW_TERRACOTTA, ORANGE_TERRACOTTA,
			RED_SANDSTONE, BROWN_TERRACOTTA};
		const auto mDrop = evalSynthetic(goodA, droppedB);
		const auto mJump = evalSynthetic(goodA, jumpedB);
		CHECK(mDrop.nonStrataTransitions == mDrop.expected && mDrop.exact == 0,
			  "badlands continuity metric catches artificial strata disappearance");
		CHECK(static_cast<double>(mJump.smoothDip) / static_cast<double>(mJump.expected) < 0.50,
			  "badlands continuity metric catches large phase discontinuity");
	}

	// 1. Real generated Badlands chunks across BOTH X and Z chunk boundaries,
	//    including negative coordinates (P3-02).
	TerrainGenerator gen42(42);
	int badlandsX = 0, badlandsZ = 0;
	bool foundBadlands = false;
	// Prefer negative coordinates so both axes & negative math are exercised.
	for (int cz = -2048; cz <= 2048 && !foundBadlands; cz += 64)
	{
		for (int cx = -2048; cx <= 2048 && !foundBadlands; cx += 64)
		{
			if (cx >= 0 && cz >= 0) continue;
			if (gen42.getBiomeAt(cx + 15, cz + 8) == BIOME_BADLANDS &&
				gen42.getBiomeAt(cx + 16, cz + 8) == BIOME_BADLANDS &&
				gen42.getBiomeAt(cx + 8, cz + 15) == BIOME_BADLANDS &&
				gen42.getBiomeAt(cx + 8, cz + 16) == BIOME_BADLANDS)
			{
				badlandsX = cx;
				badlandsZ = cz;
				foundBadlands = true;
			}
		}
	}
	CHECK(foundBadlands, "located negative-coordinate badlands X+Z chunk boundaries on seed 42");
	if (foundBadlands)
	{
		const ChunkData base  = gen42.generateChunk(badlandsX, badlandsZ);
		const ChunkData east  = gen42.generateChunk(badlandsX + CHUNK_SIZE, badlandsZ);
		const ChunkData north = gen42.generateChunk(badlandsX, badlandsZ + CHUNK_SIZE);

		auto auditBoundary = [&](const ChunkData &a, const ChunkData &b, bool xAxis, const char *label) {
			size_t expectedPairs = 0, nonStrataTransitions = 0, strataMatches = 0, smoothDipMatches = 0;
			size_t shellChecked = 0, shellMismatches = 0;
			for (int t = 0; t < CHUNK_SIZE; ++t)
			{
				const int ax = xAxis ? 15 : t, az = xAxis ? t : 15;
				const int bx = xAxis ? 0  : t, bz = xAxis ? t : 0;
				const int borderX = xAxis ? 17 : (t + 1);
				const int borderZ = xAxis ? (t + 1) : 17;

				// A) Independent core/shell parity across full vertical column (P3-02).
				const int hCore = b.heightMap[bz * CHUNK_SIZE + bx];
				for (int y = 1; y < CHUNK_HEIGHT - 1; ++y)
				{
					const uint8_t bv = b.voxels[y * CHUNK_SIZE * CHUNK_SIZE + bz * CHUNK_SIZE + bx].type;
					const uint8_t ab = a.borderVoxels[(y + 1) * 18 * 18 + borderZ * 18 + borderX];
					++shellChecked;
					if (!isAuthorizedCoreOnlyOverwrite(y, hCore, ab, bv))
						++shellMismatches;
				}

				// B) Badlands strata continuity in the expected strata zone.
				if (a.biomes[az * CHUNK_SIZE + ax] != BIOME_BADLANDS ||
					b.biomes[bz * CHUNK_SIZE + bx] != BIOME_BADLANDS)
					continue;
				const int hA = a.heightMap[az * CHUNK_SIZE + ax];
				const int hB = b.heightMap[bz * CHUNK_SIZE + bx];
				const int minH = std::min(hA, hB);
				const int maxH = std::max(hA, hB);
				// Stay inside the expected 16-block badlands strata zone (with 4-block margin
				// for 3D surface perturbation) and below the 1-block RED_SAND surface cap.
				const int yLo = std::max(66, maxH - 12);
				const int yHi = minH - 1;
				for (int y = yLo; y < yHi; ++y)
				{
					const uint8_t av = a.voxels[y * CHUNK_SIZE * CHUNK_SIZE + az * CHUNK_SIZE + ax].type;
					const uint8_t bv = b.voxels[y * CHUNK_SIZE * CHUNK_SIZE + bz * CHUNK_SIZE + bx].type;
					// Exclude legitimate cave/air/water/ore/surface-sand exceptions.
					if (av == AIR || bv == AIR || av == WATER || bv == WATER || av == LAVA || bv == LAVA ||
						isOreVoxel(av) || isOreVoxel(bv) || av == RED_SAND || bv == RED_SAND)
						continue;
					++expectedPairs;
					const bool aBand = isStrataBand(av);
					const bool bBand = isStrataBand(bv);
					if (aBand != bBand)
					{
						++nonStrataTransitions;
					}
					else if (aBand && bBand)
					{
						const uint8_t bvDn = b.voxels[(y - 1) * CHUNK_SIZE * CHUNK_SIZE + bz * CHUNK_SIZE + bx].type;
						const uint8_t bvUp = b.voxels[(y + 1) * CHUNK_SIZE * CHUNK_SIZE + bz * CHUNK_SIZE + bx].type;
						if (av == bv) ++strataMatches;
						if (av == bv || av == bvDn || av == bvUp) ++smoothDipMatches;
					}
				}
			}
			CHECK(shellChecked > 500 && shellMismatches == 0,
				  "core/shell parity exact on badlands " << label << " boundary");
			CHECK(expectedPairs >= 16,
				  "badlands " << label << " boundary sampled expected strata zone");
			const double nonStrataPct = expectedPairs > 0
				? static_cast<double>(nonStrataTransitions) / static_cast<double>(expectedPairs) : 1.0;
			const double exactRatio = expectedPairs > 0
				? static_cast<double>(strataMatches) / static_cast<double>(expectedPairs) : 0.0;
			const double dipRatio = expectedPairs > 0
				? static_cast<double>(smoothDipMatches) / static_cast<double>(expectedPairs) : 0.0;
			CHECK(nonStrataPct <= 0.02,
				  "badlands " << label << " boundary has no abrupt strata disappearance");
			CHECK(exactRatio >= 0.65,
				  "real badlands strata stay coherent across " << label << " chunk boundary");
			CHECK(dipRatio >= 0.95,
				  "real badlands strata transitions across " << label << " boundary are smooth (<=1 block dip)");
			std::cout << "geology badlands continuity [" << label << "]: (" << badlandsX << "," << badlandsZ
					  << ") expected=" << expectedPairs << " non_strata=" << nonStrataTransitions
					  << " exact=" << (exactRatio * 100.0) << "% smooth_dip=" << (dipRatio * 100.0)
					  << "% shell_checked=" << shellChecked << " shell_mismatches=" << shellMismatches << "\n";
		};

		auditBoundary(base, east, true, "X-axis");
		auditBoundary(base, north, false, "Z-axis");

		// Verify exposed badlands strata (P2-03): not just buried colored blocks.
		size_t exposedStrata = 0;
		std::array<bool, COUNT> seenExposedBands{};
		for (int z = 0; z < CHUNK_SIZE; ++z)
		{
			for (int x = 0; x < CHUNK_SIZE; ++x)
			{
				for (int y = 64; y < CHUNK_HEIGHT - 1; ++y)
				{
					const uint8_t t = base.voxels[y * CHUNK_SIZE * CHUNK_SIZE + z * CHUNK_SIZE + x].type;
					if (isStrataBand(t) && isExposedVoxel(base, x, y, z))
					{
						++exposedStrata;
						seenExposedBands[t] = true;
					}
				}
			}
		}
		size_t distinctExposedBands = 0;
		for (bool b : seenExposedBands) if (b) ++distinctExposedBands;
		CHECK(exposedStrata >= 40 && distinctExposedBands >= 3,
			  "badlands chunk exposes readable multi-band strata faces (exposed="
				  << exposedStrata << ", bands=" << distinctExposedBands << ")");
	}

	// 2. Exposed rock faces per province + deep ore-host preservation in real chunks (P2-01 & P2-03).
	TerrainGenerator gen1337(1337);
	bool foundGraniticMountain = false, foundVolcanicRegion = false, foundTransition = false;
	size_t deepVolcanicNonHost = 0, deepVolcanicChecked = 0;
	for (int cz = -4096; cz <= 4096 && (!foundGraniticMountain || !foundVolcanicRegion || !foundTransition); cz += 128)
	{
		for (int cx = -4096; cx <= 4096 && (!foundGraniticMountain || !foundVolcanicRegion || !foundTransition); cx += 128)
		{
			const auto s = gen1337.getTerrainSample(cx + 8, cz + 8);
			const auto g = gen1337.sampleGeology(cx + 8, cz + 8);
			if (!foundGraniticMountain && s.biome == BIOME_MOUNTAINS &&
				g.dominant == worldgen::GeologyProvince::Granitic)
			{
				const ChunkData c = gen1337.generateChunk(cx, cz);
				size_t totalGranitic = 0, exposedGranitic = 0;
				for (int y = 24; y < CHUNK_HEIGHT - 1; ++y)
					for (int z = 0; z < CHUNK_SIZE; ++z)
						for (int x = 0; x < CHUNK_SIZE; ++x)
						{
							const uint8_t t = c.voxels[y * CHUNK_SIZE * CHUNK_SIZE + z * CHUNK_SIZE + x].type;
							if (t == GRANITE || t == DIORITE)
							{
								++totalGranitic;
								if (isExposedVoxel(c, x, y, z))
									++exposedGranitic;
							}
						}
				if (totalGranitic > 500 && exposedGranitic > 40)
				{
					foundGraniticMountain = true;
					std::cout << "geology granitic mountain: (" << cx << "," << cz
							  << ") total=" << totalGranitic << " exposed=" << exposedGranitic << "\n";
				}
			}
			if (!foundVolcanicRegion && s.postErosionHeight >= 80 &&
				(s.biome == BIOME_VOLCANIC || g.dominant == worldgen::GeologyProvince::Volcanic))
			{
				const ChunkData c = gen1337.generateChunk(cx, cz);
				size_t totalVolcanic = 0, exposedVolcanic = 0;
				for (int y = 24; y < CHUNK_HEIGHT - 1; ++y)
					for (int z = 0; z < CHUNK_SIZE; ++z)
						for (int x = 0; x < CHUNK_SIZE; ++x)
						{
							const uint8_t t = c.voxels[y * CHUNK_SIZE * CHUNK_SIZE + z * CHUNK_SIZE + x].type;
							if (t == BASALT || t == BLACKSTONE)
							{
								++totalVolcanic;
								if (isExposedVoxel(c, x, y, z))
									++exposedVolcanic;
							}
							const int h = c.heightMap[z * CHUNK_SIZE + x];
							if (y < h - 12 && t != AIR && t != WATER && t != LAVA &&
								!isOreVoxel(t) && t != MOSS_BLOCK && t != DRIPSTONE_BLOCK && t != MAGMA)
							{
								++deepVolcanicChecked;
								if (!blockIsOreHost(static_cast<TextureType>(t)))
									++deepVolcanicNonHost;
							}
						}
				if (totalVolcanic > 100 && exposedVolcanic > 40)
				{
					foundVolcanicRegion = true;
					std::cout << "geology volcanic region: (" << cx << "," << cz
							  << ") total=" << totalVolcanic << " exposed=" << exposedVolcanic
							  << " deep_checked=" << deepVolcanicChecked
							  << " deep_non_host=" << deepVolcanicNonHost << "\n";
				}
			}
			if (!foundTransition && s.postErosionHeight >= 85 &&
				g.weights[static_cast<size_t>(g.dominant)] < 0.62f)
			{
				const ChunkData c = gen1337.generateChunk(cx, cz);
				std::array<bool, COUNT> rockTypes{};
				size_t rockVoxels = 0;
				for (int y = 24; y < CHUNK_HEIGHT - 1; ++y)
					for (int z = 0; z < CHUNK_SIZE; ++z)
						for (int x = 0; x < CHUNK_SIZE; ++x)
						{
							const uint8_t t = c.voxels[y * CHUNK_SIZE * CHUNK_SIZE + z * CHUNK_SIZE + x].type;
							if (t == STONE || t == ANDESITE || t == DIORITE || t == GRANITE ||
								t == BASALT || t == BLACKSTONE || t == SANDSTONE)
							{
								rockTypes[t] = true;
								++rockVoxels;
							}
						}
				size_t distinctRocks = 0;
				for (bool b : rockTypes) if (b) ++distinctRocks;
				if (rockVoxels > 1000 && distinctRocks >= 3)
					foundTransition = true;
			}
		}
	}
	CHECK(foundGraniticMountain, "granitic mountain chunk exposes visible granite/diorite rock faces");
	CHECK(foundVolcanicRegion, "volcanic region exposes visible basalt/blackstone rock faces");
	CHECK(deepVolcanicChecked > 1000 && deepVolcanicNonHost == 0,
		  "deep substrate under volcanic regions remains 100% ore-hosting");
	CHECK(foundTransition, "province transition zone exhibits interfingered multi-rock diversity");

	// 2b. Real geological province transect (P3-03): Sedimentary -> Granitic ridge
	//     on seed 42 along z = -1700 from x = 160 to x = 1200. Verifies smooth weight
	//     progression, bounded strataOffset gradient, and characteristic lithologies
	//     interfingering across the transition zone rather than an abrupt palette snap.
	{
		constexpr int kZ = -1700;
		constexpr int kStartX = 160, kEndX = 1200, kStep = 16;
		constexpr size_t kSed = static_cast<size_t>(worldgen::GeologyProvince::Sedimentary);
		constexpr size_t kGran = static_cast<size_t>(worldgen::GeologyProvince::Granitic);
		bool sawSedCore = false, sawMixZone = false, sawGranCore = false;
		size_t mixSteps = 0;
		float maxWeightStep = 0.f, maxStrataStep = 0.f;
		auto prevG = gen42.sampleGeology(kStartX, kZ);
		for (int x = kStartX; x <= kEndX; x += kStep)
		{
			const auto g = gen42.sampleGeology(x, kZ);
			if (x > kStartX)
			{
				const float dw = std::max(std::abs(g.weights[kSed] - prevG.weights[kSed]),
										  std::abs(g.weights[kGran] - prevG.weights[kGran]));
				maxWeightStep = std::max(maxWeightStep, dw);
				maxStrataStep = std::max(maxStrataStep, std::abs(g.strataOffset - prevG.strataOffset));
			}
			prevG = g;
			if (g.dominant == worldgen::GeologyProvince::Sedimentary && g.weights[kSed] >= 0.70f)
				sawSedCore = true;
			if (g.weights[kSed] >= 0.20f && g.weights[kGran] >= 0.20f)
			{
				sawMixZone = true;
				++mixSteps;
			}
			if (g.dominant == worldgen::GeologyProvince::Granitic && g.weights[kGran] >= 0.70f)
				sawGranCore = true;
		}
		CHECK(sawSedCore && sawMixZone && sawGranCore && mixSteps >= 8,
			  "transect spans Sedimentary core -> wide mixing zone (>=128b) -> Granitic core");
		CHECK(maxWeightStep < 0.08f && maxStrataStep < 5.0f,
			  "transect weights and strataOffset vary smoothly without abrupt step discontinuity");

		// Sample real generated chunks at the Sedimentary core, mixing zone, and Granitic core.
		auto countGraniticRocks = [](const ChunkData &c) {
			size_t n = 0;
			for (int y = 24; y < CHUNK_HEIGHT - 1; ++y)
				for (int z = 0; z < CHUNK_SIZE; ++z)
					for (int x = 0; x < CHUNK_SIZE; ++x)
					{
						const uint8_t t = c.voxels[y * CHUNK_SIZE * CHUNK_SIZE + z * CHUNK_SIZE + x].type;
						if (t == GRANITE) ++n;
					}
			return n;
		};
		const size_t granAtSed  = countGraniticRocks(gen42.generateChunk(256, -1712));
		const size_t granAtMix  = countGraniticRocks(gen42.generateChunk(688, -1712));
		const size_t granAtGran = countGraniticRocks(gen42.generateChunk(1120, -1712));
		CHECK(granAtSed == 0 && granAtMix > 0 && granAtGran > granAtMix,
			  "real chunks show progressive GRANITE emergence across Sedimentary -> mix -> Granitic transect ("
				  << granAtSed << " -> " << granAtMix << " -> " << granAtGran << ")");
		std::cout << "geology transect (seed 42, z=-1700): mix_steps=" << mixSteps
				  << " GRANITE voxels sed/mix/gran=" << granAtSed << "/" << granAtMix << "/" << granAtGran << "\n";
	}

	// 3. Coral reef bed composition audit (P3-04): gravel-dominant with continuous sand & clay patches.
	{
		size_t gravelCols = 0, sandCols = 0, clayCols = 0, coralBlocks = 0, reefChunks = 0;
		for (int cz = -4096; cz <= 4096 && reefChunks < 6; cz += 128)
		{
			for (int cx = -4096; cx <= 4096 && reefChunks < 6; cx += 128)
			{
				if (gen1337.getBiomeAt(cx + 8, cz + 8) != BIOME_CORAL_REEF)
					continue;
				const ChunkData c = gen1337.generateChunk(cx, cz);
				++reefChunks;
				for (int z = 0; z < CHUNK_SIZE; ++z)
				{
					for (int x = 0; x < CHUNK_SIZE; ++x)
					{
						if (c.biomes[z * CHUNK_SIZE + x] != BIOME_CORAL_REEF)
							continue;
						const int h = c.heightMap[z * CHUNK_SIZE + x];
						if (h > TerrainGenerator::BEDROCK_LEVEL && h < TerrainGenerator::SEA_LEVEL - 1)
						{
							const uint8_t t = c.voxels[h * CHUNK_SIZE * CHUNK_SIZE + z * CHUNK_SIZE + x].type;
							if (t == GRAVEL) ++gravelCols;
							else if (t == SAND) ++sandCols;
							else if (t == CLAY) ++clayCols;
						}
						for (int y = h + 1; y < TerrainGenerator::SEA_LEVEL; ++y)
						{
							const uint8_t t = c.voxels[y * CHUNK_SIZE * CHUNK_SIZE + z * CHUNK_SIZE + x].type;
							if (t >= TUBE_CORAL_BLOCK && t <= HORN_CORAL_BLOCK)
								++coralBlocks;
						}
					}
				}
			}
		}
		const size_t totalBed = gravelCols + sandCols + clayCols;
		CHECK(reefChunks >= 3 && totalBed > 200, "sampled real coral reef chunks for substrate audit");
		CHECK(gravelCols > sandCols, "coral reef bed preserves v7 gravel-dominant composition");
		CHECK(sandCols > 0 && clayCols > 0, "coral reef bed includes continuous sand and clay patches");
		CHECK(coralBlocks > 0, "coral reef generates coral structures without regression");
		std::cout << "geology coral reef bed: chunks=" << reefChunks
				  << " gravel=" << gravelCols << " sand=" << sandCols
				  << " clay=" << clayCols << " coral_blocks=" << coralBlocks << "\n";
	}
}

// Friend bridge for testing individual feature placers & declared FeatureBounds (Phase G / #345).
struct TerrainVegetationTestAccess
{
	static auto resolve(TerrainGenerator &gen, int x, int z, bool &late, TerrainGenerator::Landmark *candidate = nullptr)
	{
		return gen.resolveLandmark(x, z, late, candidate);
	}

	static int placeFeature(TerrainGenerator &gen, const ChunkGenerationTarget &target,
							int localX, int localZ, int baseY,
							worldgen::FeatureFamily family, worldgen::TreeAgeClass age,
							int worldX, int worldZ, uint32_t hash,
							const worldgen::SupportGrid5x5 *support = nullptr,
							const worldgen::HaloQueryFn *halo = nullptr)
	{
		return gen.placeFeatureFamily(target, localX, localZ, baseY, family, age, worldX, worldZ, hash, support, halo);
	}

	static void boulder(TerrainGenerator &gen, const ChunkGenerationTarget &target,
						int x, int y, int z, TextureType rock)
	{
		gen.placeBoulder(target, x, y, z, rock, 2, worldgen::SupportGrid5x5::flatDry(0));
	}

	static bool setWithPolicy(TerrainGenerator &gen, const ChunkGenerationTarget &target,
							  int x, int y, int z, TextureType type, worldgen::VoxelReplacePolicy policy)
	{
		return gen.setVoxelWithPolicy(target, x, y, z, type, policy);
	}

	static void generateWithOccupancyStats(TerrainGenerator &gen, int chunkX, int chunkZ,
										   const ChunkGenerationTarget &target,
										   worldgen::StructuralOccupancyStats &stats)
	{
		gen.m_activeOccupancyStats = &stats;
		gen.generateChunkInto(chunkX, chunkZ, target);
		gen.m_activeOccupancyStats = nullptr;
	}
};

void testForestCompositionAndVegetationContract()
{
	auto isStructuralWood = [](TextureType t) -> bool {
		return t == OAK_LOG || t == BIRCH_LOG || t == SPRUCE_LOG ||
			   t == JUNGLE_LOG || t == ACACIA_LOG || t == DARK_OAK_LOG ||
			   t == CHERRY_LOG || t == MANGROVE_LOG || t == MANGROVE_ROOTS ||
			   t == MUSHROOM_STEM;
	};

	std::vector<Voxel> voxels(CHUNK_VOLUME, Voxel{AIR});
	ChunkNeighborBorders borders{};
	std::array<BiomeType, CHUNK_SIZE * CHUNK_SIZE> biomes{};
	std::array<int, CHUNK_SIZE * CHUNK_SIZE> heightMap{};
	std::array<uint32_t, CHUNK_SIZE * CHUNK_SIZE> grassColors{};
	std::array<uint32_t, CHUNK_SIZE * CHUNK_SIZE> foliageColors{};
	ChunkGenerationTarget target{
		std::span<Voxel, CHUNK_VOLUME>(voxels.data(), CHUNK_VOLUME),
		&borders,
		biomes, heightMap, grassColors, foliageColors};

	auto clearTarget = [&]() {
		std::fill(voxels.begin(), voxels.end(), Voxel{AIR});
		borders.resetToAir();
	};

	auto fillBaseFloor = [&](int floorY, TextureType floorMat, TextureType subMat, int waterTopY = -1) {
		clearTarget();
		for (int z = -1; z <= CHUNK_SIZE; ++z)
		{
			for (int x = -1; x <= CHUNK_SIZE; ++x)
			{
				auto writeCol = [&](int y, TextureType t) {
					if (x >= 0 && x < CHUNK_SIZE && z >= 0 && z < CHUNK_SIZE)
						voxels[voxelIndex(x, y, z)].type = static_cast<uint8_t>(t);
					else
						borders.mutableAt(x, y, z) = static_cast<uint8_t>(t);
				};
				for (int y = 0; y <= 5; ++y)
					writeCol(y, BEDROCK);
				for (int y = 6; y < floorY; ++y)
					writeCol(y, subMat);
				writeCol(floorY, floorMat);
				for (int y = floorY + 1; y <= waterTopY; ++y)
					writeCol(y, WATER);
			}
		}
	};

	// 1. Verify ALL 27 FeatureSpec entries, unclipped bounds (via shifted anchors + sloped/submerged
	//    SupportGrid5x5 profiles), nominalHeight, and strict 6-neighbor face connectivity (P2-01, P2-02, P2-04, P3-03).
	{
		TerrainGenerator gen(1337);
		for (size_t fi = 0; fi < worldgen::kFeatureFamilyCount; ++fi)
		{
			const auto family = static_cast<worldgen::FeatureFamily>(fi);
			const auto &spec = worldgen::featureSpec(family);
			CHECK(worldgen::horizontalReach(spec) <= worldgen::maxFeatureRadius,
				  "FeatureSpec horizontal reach fits maxFeatureRadius: " << worldgen::featureFamilyName(family));
			if (spec.competition == worldgen::CompetitionMode::MaternTypeII)
				CHECK(spec.minSpacing > 0 && spec.minSpacing <= worldgen::kMaxCompetitionRadius,
					  "MaternTypeII minSpacing fits 1-hop radius: " << worldgen::featureFamilyName(family));
			else
				CHECK(spec.minSpacing == 0,
					  "LocalGroundPass family declares minSpacing == 0: " << worldgen::featureFamilyName(family));
		}

		constexpr worldgen::FeatureFamily kPlacerFamilies[] = {
			worldgen::FeatureFamily::Oak,
			worldgen::FeatureFamily::MatureOak,
			worldgen::FeatureFamily::Birch,
			worldgen::FeatureFamily::MatureBirch,
			worldgen::FeatureFamily::Spruce,
			worldgen::FeatureFamily::MatureSpruce,
			worldgen::FeatureFamily::Redwood,
			worldgen::FeatureFamily::MatureRedwood,
			worldgen::FeatureFamily::DarkOak,
			worldgen::FeatureFamily::MatureDarkOak,
			worldgen::FeatureFamily::Cherry,
			worldgen::FeatureFamily::MatureCherry,
			worldgen::FeatureFamily::Acacia,
			worldgen::FeatureFamily::MatureAcacia,
			worldgen::FeatureFamily::Jungle,
			worldgen::FeatureFamily::MatureJungle,
			worldgen::FeatureFamily::Mangrove,
			worldgen::FeatureFamily::MatureMangrove,
			worldgen::FeatureFamily::Palm,
			worldgen::FeatureFamily::Bamboo,
			worldgen::FeatureFamily::GiantMushroom,
			worldgen::FeatureFamily::IceSpike,
		};

		int maxRedwoodH = 0;
		int maxOakH = 0;
		int matureBirchTrunkCols = 0;
		int matureOakTrunkCols = 0;
		int secondaryBambooTrials = 0;

		for (worldgen::FeatureFamily family : kPlacerFamilies)
		{
			const auto &spec = worldgen::featureSpec(family);
			const bool isMangrove = (family == worldgen::FeatureFamily::Mangrove ||
									 family == worldgen::FeatureFamily::MatureMangrove);
			const bool isBamboo = (family == worldgen::FeatureFamily::Bamboo);
			const bool isIce = (family == worldgen::FeatureFamily::IceSpike);

			int obsMinX = 999, obsMaxX = -999;
			int obsMinZ = 999, obsMaxZ = -999;
			int obsMinY = 999, obsMaxY = -999;
			size_t totalPlaced = 0;
			size_t disconnectedTrials = 0;

			// Shifted anchors cover [-9..+9] unclipped inside [-1..16].
			constexpr int kAnchors[4][2] = {{8, 8}, {7, 7}, {6, 6}, {10, 10}};
			constexpr int baseY = 80;
			const worldgen::TreeAgeClass ages[3] = {
				worldgen::TreeAgeClass::Young,
				worldgen::TreeAgeClass::Standard,
				worldgen::TreeAgeClass::Tall,
			};

			for (int trial = 0; trial < 36; ++trial)
			{
				clearTarget();

				const int anchorX = kAnchors[trial % 4][0];
				const int anchorZ = kAnchors[trial % 4][1];
				const int wx = (trial - 18) * 37;
				const int wz = (trial * 53) - 411;
				const uint32_t h = static_cast<uint32_t>(trial * 2654435761u ^ 0x51a7c311u);
				const auto age = worldgen::isMatureFamily(family)
									 ? worldgen::TreeAgeClass::OldGrowth
									 : ages[trial % 3];

				worldgen::SupportGrid5x5 sg = isMangrove
												  ? worldgen::SupportGrid5x5::flatShallowWater(-4)
												  : (isIce ? worldgen::SupportGrid5x5::flatGlacial(-1)
														   : worldgen::SupportGrid5x5::flatDry(-1));
				if (!isMangrove && !isBamboo && (trial % 4 == 1))
				{
					// Asymmetric 1-block downward step on +X/+Z side
					for (int dz = -2; dz <= 2; ++dz)
						for (int dx = 1; dx <= 2; ++dx)
							sg.at(dx, dz).deltaY = -2;
				}

				const int nominalH = TerrainVegetationTestAccess::placeFeature(
					gen, target, anchorX, anchorZ, baseY, family, age, wx, wz, h, &sg);
				CHECK(nominalH > 0 && nominalH <= spec.maxY + 1,
					  "nominalHeight fits FeatureSpec maxY for " << worldgen::featureFamilyName(family));

				int trialTrunkCols = 0;
				std::vector<glm::ivec3> woodNodes;
				int bambooCols = 0;
				for (int z = -1; z <= CHUNK_SIZE; ++z)
				{
					for (int x = -1; x <= CHUNK_SIZE; ++x)
					{
						bool hasBaseLog = false;
						bool hasBambooInCol = false;
						for (int y = 0; y < CHUNK_HEIGHT; ++y)
						{
							const TextureType t = (x >= 0 && x < CHUNK_SIZE && z >= 0 && z < CHUNK_SIZE)
													  ? static_cast<TextureType>(voxels[voxelIndex(x, y, z)].type)
													  : static_cast<TextureType>(borders.at(x, y, z));
							if (t == AIR)
								continue;
							++totalPlaced;
							const int dx = x - anchorX;
							const int dy = y - baseY;
							const int dz = z - anchorZ;
							obsMinX = std::min(obsMinX, dx);
							obsMaxX = std::max(obsMaxX, dx);
							obsMinZ = std::min(obsMinZ, dz);
							obsMaxZ = std::max(obsMaxZ, dz);
							obsMinY = std::min(obsMinY, dy);
							obsMaxY = std::max(obsMaxY, dy);
							if (dy == 4 && (t == OAK_LOG || t == BIRCH_LOG))
								hasBaseLog = true;
							if (isStructuralWood(t) && anchorX == 8 && anchorZ == 8)
								woodNodes.push_back({x, y, z});
							if (t == BAMBOO_STALK || t == BAMBOO_BLOCK)
								hasBambooInCol = true;
						}
						if (hasBaseLog)
							++trialTrunkCols;
						if (hasBambooInCol)
							++bambooCols;
					}
				}
				if (isBamboo && bambooCols >= 2)
					++secondaryBambooTrials;

				// 6-neighbor BFS connectivity check for all wood/root structural voxels (P2-02).
				if (!isBamboo && !isIce && anchorX == 8 && anchorZ == 8 && !woodNodes.empty())
				{
					std::vector<uint8_t> vis(woodNodes.size(), 0);
					std::vector<size_t> q{0};
					vis[0] = 1;
					for (size_t qi = 0; qi < q.size(); ++qi)
					{
						const auto &a = woodNodes[q[qi]];
						for (size_t j = 0; j < woodNodes.size(); ++j)
						{
							if (vis[j]) continue;
							const auto &b = woodNodes[j];
							const int manhattan = std::abs(a.x - b.x) + std::abs(a.y - b.y) + std::abs(a.z - b.z);
							if (manhattan == 1)
							{
								vis[j] = 1;
								q.push_back(j);
							}
						}
					}
					if (q.size() != woodNodes.size())
						++disconnectedTrials;
				}

				if (trial == 0)
				{
					if (family == worldgen::FeatureFamily::MatureBirch)
						matureBirchTrunkCols = trialTrunkCols;
					if (family == worldgen::FeatureFamily::MatureOak)
						matureOakTrunkCols = trialTrunkCols;
				}
			}

			CHECK(totalPlaced > 0, "feature family places voxels: " << worldgen::featureFamilyName(family));
			CHECK(obsMinX >= spec.minX && obsMaxX <= spec.maxX &&
					  obsMinZ >= spec.minZ && obsMaxZ <= spec.maxZ &&
					  obsMinY >= spec.minY && obsMaxY <= spec.maxY,
				  "FeatureBounds contains all placed voxels for " << worldgen::featureFamilyName(family)
				  << " obs=[" << obsMinX << ".." << obsMaxX << ", " << obsMinY << ".." << obsMaxY
				  << ", " << obsMinZ << ".." << obsMaxZ << "] spec=["
				  << spec.minX << ".." << spec.maxX << ", " << spec.minY << ".." << spec.maxY
				  << ", " << spec.minZ << ".." << spec.maxZ << "]");
			CHECK(disconnectedTrials == 0,
				  "all wood/root voxels are 6-connected for " << worldgen::featureFamilyName(family)
				  << " (disconnected=" << disconnectedTrials << ")");

			if (family == worldgen::FeatureFamily::MatureRedwood)
				maxRedwoodH = obsMaxY;
			if (family == worldgen::FeatureFamily::MatureOak)
				maxOakH = obsMaxY;
		}
		CHECK(maxRedwoodH > maxOakH + 6,
			  "MatureRedwood towers distinctly above MatureOak (" << maxRedwoodH << " vs " << maxOakH << ")");
		CHECK(matureBirchTrunkCols == 1 && matureOakTrunkCols == 4,
			  "MatureBirch keeps slender 1x1 trunk while MatureOak uses 2x2 (" << matureBirchTrunkCols
			  << " vs " << matureOakTrunkCols << ")");
		CHECK(secondaryBambooTrials >= 10 && secondaryBambooTrials <= 28,
			  "secondary bamboo culms generate on flat dry support (trials=" << secondaryBambooTrials << "/36)");

		// 1b. Synthetic P2-01, P2-02, P2-03, P3-02, P3-03 fixtures with REAL soil, water, stone, and wood voxels:
		{
			// (a) Cavity under optional buttress -> zero floating blocks placed.
			fillBaseFloor(79, GRASS_TOP, DIRT);
			voxels[voxelIndex(7, 79, 8)].type = AIR;
			auto sg = worldgen::SupportGrid5x5::flatDry(-1);
			sg.at(-1, 0) = worldgen::SupportCell{}; // explicit kNoSupport cavity under west buttress
			TerrainVegetationTestAccess::placeFeature(
				gen, target, 8, 8, 80, worldgen::FeatureFamily::MatureOak,
				worldgen::TreeAgeClass::OldGrowth, 100, 200, 0x12345u, &sg);
			CHECK(voxels[voxelIndex(7, 80, 8)].type == AIR && voxels[voxelIndex(7, 79, 8)].type == AIR,
				  "MatureOak skips optional buttress over cavity (no floating buttress)");

			// (b) Incompatible SAND material under optional buttress -> skipped cleanly.
			fillBaseFloor(79, GRASS_TOP, DIRT);
			voxels[voxelIndex(7, 79, 8)].type = SAND;
			auto sgSandButtress = worldgen::SupportGrid5x5::flatDry(-1);
			sgSandButtress.at(-1, 0).flags = worldgen::SupportCell::kValid | worldgen::SupportCell::kOasisSand;
			TerrainVegetationTestAccess::placeFeature(
				gen, target, 8, 8, 80, worldgen::FeatureFamily::MatureOak,
				worldgen::TreeAgeClass::OldGrowth, 100, 200, 0x12345u, &sgSandButtress);
			CHECK(voxels[voxelIndex(7, 80, 8)].type == AIR,
				  "MatureOak skips optional buttress over incompatible SAND substrate");

			// (c) Solid STONE obstacle next to trunk is NOT overwritten.
			fillBaseFloor(79, GRASS_TOP, DIRT);
			voxels[voxelIndex(9, 81, 8)].type = STONE;
			auto sgFlat = worldgen::SupportGrid5x5::flatDry(-1);
			TerrainVegetationTestAccess::placeFeature(
				gen, target, 8, 8, 80, worldgen::FeatureFamily::MatureOak,
				worldgen::TreeAgeClass::OldGrowth, 100, 200, 0x12345u, &sgFlat);
			CHECK(voxels[voxelIndex(9, 81, 8)].type == STONE,
				  "wood placement never overwrites solid STONE obstacle");

			// (d) Mangrove root sync: wantWide with invalid dist-1 & valid dist-2,
			//     intermediate obstacle blocking archY, and < 2 valid cardinal roots rejection (P2-01).
			{
				// Find a world coord where Mangrove wants wide root on +X (dir 0: (h >> 8) & 1 == 1)
				int wideWx = 0;
				while ((worldgen::featureHash(wideWx, 0, 1337 + 580) & (1u << 8)) == 0u)
					++wideWx;

				// (d1) dist-1 is invalid (cavity), dist-2 is valid ShallowWater -> wide root lands at +2!
				auto sgWide = worldgen::SupportGrid5x5::flatShallowWater(-3);
				sgWide.at(1, 0) = worldgen::SupportCell{}; // cavity under dist-1 (shoulder at archY is open water/air)
				const auto planWide = worldgen::planMangroveRoots(false, wideWx, 0, 1337, 0u, sgWide);
				CHECK(planWide.validCardinalCount == 4 && planWide.roots[0].rx == 2 && planWide.roots[0].rz == 0,
					  "planMangroveRoots accepts wide root at +2 when dist-1 bed has cavity and shoulder is clear");

				// (d2) Intermediate terrain obstacle at (1, 0) rises to archY (deltaY >= archY) -> wide root blocked,
				//      fallback to (1, 0) also unseatable -> root omitted so zero disconnected root at (2, 0)!
				auto sgBlocked = sgWide;
				sgBlocked.at(1, 0).deltaY = 2; // solid mound rising above archY
				sgBlocked.at(1, 0).flags = worldgen::SupportCell::kValid | worldgen::SupportCell::kShallowBed;
				fillBaseFloor(60, MUD, CLAY, 63);
				const int mh = TerrainVegetationTestAccess::placeFeature(
					gen, target, 8, 8, 64, worldgen::FeatureFamily::Mangrove,
					worldgen::TreeAgeClass::Standard, wideWx, 0, 0u, &sgBlocked);
				CHECK(mh > 0 && voxels[voxelIndex(10, 63, 8)].type == WATER &&
						  voxels[voxelIndex(10, 64, 8)].type == AIR,
					  "Mangrove omits root when intermediate obstacle blocks arch (no disconnected +2 root)");

				// (d3) Fewer than 2 usable cardinal roots -> rejected cleanly (returns 0, places nothing)
				auto sgSparse = worldgen::SupportGrid5x5::flatShallowWater(-3);
				for (int dz = -2; dz <= 2; ++dz)
					for (int dx = -2; dx <= 2; ++dx)
						if (!(dx == 0 && dz == 0) && !(dx == 1 && dz == 0) && !(dx == 2 && dz == 0))
							sgSparse.at(dx, dz) = worldgen::SupportCell{};
				fillBaseFloor(60, MUD, CLAY, 63);
				const int rejectedH = TerrainVegetationTestAccess::placeFeature(
					gen, target, 8, 8, 64, worldgen::FeatureFamily::Mangrove,
					worldgen::TreeAgeClass::Standard, wideWx, 0, 0u, &sgSparse);
				CHECK(rejectedH == 0 && voxels[voxelIndex(8, 64, 8)].type == AIR,
					  "Mangrove with < 2 valid cardinal roots is rejected and places zero voxels");
			}

			// (e) DarkOak 1x1 vs 2x2 shared footprint check (P3-02).
			{
				int thinWx = 0;
				while ((worldgen::featureHash(thinWx, 0, 1337 + 480) & 3u) != 0u)
					++thinWx;
				CHECK(!worldgen::treeUsesTwoByTwoTrunk(
						  worldgen::FeatureFamily::DarkOak, worldgen::TreeAgeClass::Standard, thinWx, 0, 1337),
					  "DarkOak 1x1 variant reports 1x1 trunk footprint");
				fillBaseFloor(79, GRASS_TOP, DIRT);
				auto sgThin = worldgen::SupportGrid5x5::flatDry(-1);
				sgThin.at(1, 0) = worldgen::SupportCell{};
				sgThin.at(0, 1) = worldgen::SupportCell{};
				sgThin.at(1, 1) = worldgen::SupportCell{};
				const int hThin = TerrainVegetationTestAccess::placeFeature(
					gen, target, 8, 8, 80, worldgen::FeatureFamily::DarkOak,
					worldgen::TreeAgeClass::Standard, thinWx, 0, 0u, &sgThin);
				CHECK(hThin > 0 && voxels[voxelIndex(8, 81, 8)].type == DARK_OAK_LOG &&
						  voxels[voxelIndex(9, 81, 8)].type == AIR,
					  "DarkOak 1x1 places cleanly even when neighbor 2x2 columns lack support");
			}

			// (f) IceSpike colliding with tree + thick IceSpike on irregular slope (P2-02, P2-03).
			{
				int thickWx = 0;
				while (((worldgen::featureHash(thickWx, 0, 1337 + 600) >> 4) & 7u) != 0u)
					++thickWx;
				fillBaseFloor(79, PACKED_ICE, PACKED_ICE);
				voxels[voxelIndex(8, 80, 8)].type = SPRUCE_LOG;
				voxels[voxelIndex(8, 81, 8)].type = SPRUCE_LOG;
				voxels[voxelIndex(8, 82, 8)].type = SPRUCE_LEAVES;
				auto sgIce = worldgen::SupportGrid5x5::flatGlacial(-1);
				const int iceBlocked = TerrainVegetationTestAccess::placeFeature(
					gen, target, 8, 8, 80, worldgen::FeatureFamily::IceSpike,
					worldgen::TreeAgeClass::Standard, thickWx, 0, 0u, &sgIce);
				CHECK(iceBlocked == 0 && voxels[voxelIndex(8, 80, 8)].type == SPRUCE_LOG &&
						  voxels[voxelIndex(8, 82, 8)].type == SPRUCE_LEAVES,
					  "IceSpike colliding with tree trunk preserves tree and leaves");

				// Thick IceSpike with cavity on (-1, 0): omits (-1, 0) thick base (no floating ice)
				fillBaseFloor(79, PACKED_ICE, PACKED_ICE);
				voxels[voxelIndex(7, 79, 8)].type = AIR;
				sgIce.at(-1, 0) = worldgen::SupportCell{};
				const int iceSlope = TerrainVegetationTestAccess::placeFeature(
					gen, target, 8, 8, 80, worldgen::FeatureFamily::IceSpike,
					worldgen::TreeAgeClass::Standard, thickWx, 0, 0u, &sgIce);
				CHECK(iceSlope > 0 && voxels[voxelIndex(7, 80, 8)].type == AIR &&
						  voxels[voxelIndex(8, 80, 8)].type != AIR,
					  "thick IceSpike omits unsupported peripheral column over cavity");
			}

			// (g) GiantMushroom colliding with solid obstacle & tree trunk (P2-02).
			{
				fillBaseFloor(79, GRASS_TOP, DIRT);
				voxels[voxelIndex(8, 82, 8)].type = STONE;
				auto sgDry = worldgen::SupportGrid5x5::flatDry(-1);
				const int mushBlocked = TerrainVegetationTestAccess::placeFeature(
					gen, target, 8, 8, 80, worldgen::FeatureFamily::GiantMushroom,
					worldgen::TreeAgeClass::Standard, 12, 34, 0u, &sgDry);
				CHECK(mushBlocked == 0 && voxels[voxelIndex(8, 82, 8)].type == STONE &&
						  voxels[voxelIndex(8, 86, 8)].type == AIR,
					  "GiantMushroom aborts without floating cap when stem hits solid STONE obstacle");

				// Cap edge touching adjacent OAK_LOG preserves the log
				fillBaseFloor(79, GRASS_TOP, DIRT);
				for (int y = 80; y <= 88; ++y)
					voxels[voxelIndex(10, y, 8)].type = OAK_LOG;
				const int mushOk = TerrainVegetationTestAccess::placeFeature(
					gen, target, 8, 8, 80, worldgen::FeatureFamily::GiantMushroom,
					worldgen::TreeAgeClass::Standard, 12, 34, 0u, &sgDry);
				CHECK(mushOk > 0 && voxels[voxelIndex(10, 85, 8)].type == OAK_LOG,
					  "GiantMushroom cap never overwrites neighboring OAK_LOG trunk");
			}

			// (h) VoxelReplacePolicy checks for BoulderBase, BoulderTop, Coral, AirOnly (P2-02).
			{
				fillBaseFloor(79, GRASS_TOP, DIRT);
				voxels[voxelIndex(5, 79, 5)].type = MANGROVE_ROOTS;
				voxels[voxelIndex(6, 79, 5)].type = WATER;
				voxels[voxelIndex(7, 79, 5)].type = DIRT;
				voxels[voxelIndex(5, 80, 5)].type = OAK_LOG;
				voxels[voxelIndex(6, 80, 5)].type = OAK_LEAVES;

				CHECK(!TerrainVegetationTestAccess::setWithPolicy(
						  gen, target, 5, 79, 5, STONE, worldgen::VoxelReplacePolicy::BoulderBase),
					  "BoulderBase preserves MANGROVE_ROOTS");
				CHECK(!TerrainVegetationTestAccess::setWithPolicy(
						  gen, target, 6, 79, 5, STONE, worldgen::VoxelReplacePolicy::BoulderBase),
					  "BoulderBase preserves WATER");
				CHECK(TerrainVegetationTestAccess::setWithPolicy(
						  gen, target, 7, 79, 5, STONE, worldgen::VoxelReplacePolicy::BoulderBase),
					  "BoulderBase replaces compatible DIRT");
				CHECK(!TerrainVegetationTestAccess::setWithPolicy(
						  gen, target, 5, 80, 5, STONE, worldgen::VoxelReplacePolicy::BoulderTop),
					  "BoulderTop preserves OAK_LOG");
				CHECK(!TerrainVegetationTestAccess::setWithPolicy(
						  gen, target, 6, 80, 5, STONE, worldgen::VoxelReplacePolicy::BoulderTop),
					  "BoulderTop preserves OAK_LEAVES");
				CHECK(!TerrainVegetationTestAccess::setWithPolicy(
						  gen, target, 5, 79, 5, TUBE_CORAL_BLOCK, worldgen::VoxelReplacePolicy::Coral),
					  "Coral cannot replace non-WATER");
				CHECK(TerrainVegetationTestAccess::setWithPolicy(
						  gen, target, 6, 79, 5, TUBE_CORAL_BLOCK, worldgen::VoxelReplacePolicy::Coral),
					  "Coral replaces WATER");
				CHECK(worldgen::isMaterialCompatibleWithPolicy(GRANITE, worldgen::SupportPolicy::RockyGround) &&
						  !worldgen::isMaterialCompatibleWithPolicy(WATER, worldgen::SupportPolicy::RockyGround),
					  "RockyGround supports mineral/rock surfaces and rejects WATER");
			}

			// (i) Bamboo secondary culm does NOT spawn over cavity or incompatible soil (P2-03).
			int badSecondary = 0;
			for (int t = 0; t < 20; ++t)
			{
				fillBaseFloor(79, GRASS_TOP, DIRT);
				auto sgBad = worldgen::SupportGrid5x5::flatDry(-1);
				sgBad.at(1, 0) = worldgen::SupportCell{};
				sgBad.at(-1, 0) = worldgen::SupportCell{};
				sgBad.at(0, 1) = worldgen::SupportCell{};
				sgBad.at(0, -1) = worldgen::SupportCell{};
				TerrainVegetationTestAccess::placeFeature(
					gen, target, 8, 8, 80, worldgen::FeatureFamily::Bamboo,
					worldgen::TreeAgeClass::Standard, t * 17, t * 29, 0u, &sgBad);
				if (voxels[voxelIndex(9, 80, 8)].type != AIR || voxels[voxelIndex(7, 80, 8)].type != AIR ||
					voxels[voxelIndex(8, 80, 9)].type != AIR || voxels[voxelIndex(8, 80, 7)].type != AIR)
					++badSecondary;
			}
			CHECK(badSecondary == 0, "secondary bamboo never spawns over missing/incompatible support");
		}
	}

	// 2. Direct Matern Type II competition unit tests (P3-04): symmetry, priority, tie-break,
	//    order independence, and 1-hop boundedness (no transitive chains).
	{
		for (size_t a = 0; a < worldgen::kFeatureFamilyCount; ++a)
			for (size_t b = 0; b < worldgen::kFeatureFamilyCount; ++b)
				CHECK(worldgen::pairMinSpacing(static_cast<worldgen::FeatureFamily>(a),
											   static_cast<worldgen::FeatureFamily>(b)) ==
						  worldgen::pairMinSpacing(static_cast<worldgen::FeatureFamily>(b),
												   static_cast<worldgen::FeatureFamily>(a)),
					  "pairMinSpacing is symmetric");

		const worldgen::MaternCandidate a{0, 0, worldgen::FeatureFamily::MatureOak, 100u};
		const worldgen::MaternCandidate b{5, 0, worldgen::FeatureFamily::Redwood, 999u};
		const worldgen::MaternCandidate c{9, 0, worldgen::FeatureFamily::Oak, 500u};
		const worldgen::MaternCandidate d{15, 0, worldgen::FeatureFamily::Birch, 500u};
		const worldgen::MaternCandidate pool1[4] = {a, b, c, d};
		const worldgen::MaternCandidate pool2[4] = {d, c, b, a};
		const worldgen::MaternCandidate pool3[4] = {b, d, a, c};

		CHECK(worldgen::survivesMaternThinning(a, pool1, 4), "highest-tier MatureOak survives");
		CHECK(!worldgen::survivesMaternThinning(b, pool1, 4), "Redwood within spacing 7 of MatureOak is suppressed");
		CHECK(!worldgen::survivesMaternThinning(c, pool1, 4), "Oak within spacing 5 of raw Redwood is suppressed (1-hop)");
		CHECK(worldgen::survivesMaternThinning(d, pool1, 4), "Birch outside spacing survives");

		for (const auto &cand : pool1)
		{
			const bool s1 = worldgen::survivesMaternThinning(cand, pool1, 4);
			const bool s2 = worldgen::survivesMaternThinning(cand, pool2, 4);
			const bool s3 = worldgen::survivesMaternThinning(cand, pool3, 4);
			CHECK(s1 == s2 && s2 == s3, "Matern Type II thinning is independent of pool order");
		}
	}

	// 3. Multi-scale forest stand fields are bounded, deterministic, and produce clearings + old-growth.
	{
		TerrainGenerator gen(1337);
		size_t clearingCount = 0, oldGrowthCount = 0, oakDomCount = 0, birchMixCount = 0;
		for (int z = -512; z < 512; z += 16)
		{
			for (int x = -512; x < 512; x += 16)
			{
				const auto s = gen.sampleForestStand(x, z);
				CHECK(s.macroCanopy >= -1.f && s.macroCanopy <= 1.f &&
						  s.standDensity >= 0.f && s.standDensity <= 1.f &&
						  s.clearingFactor >= 0.f && s.clearingFactor <= 1.f &&
						  s.oldGrowthFactor >= 0.f && s.oldGrowthFactor <= 1.f &&
						  s.speciesMix >= -1.f && s.speciesMix <= 1.f &&
						  s.ageBias >= 0.f && s.ageBias <= 1.f &&
						  s.understoryPatch >= 0.f && s.understoryPatch <= 1.f,
					  "ForestStandSample fields stay in canonical bounds");
				if (s.clearingFactor > 0.55f) ++clearingCount;
				if (s.oldGrowthFactor > 0.45f) ++oldGrowthCount;
				if (s.speciesMix > 0.30f) ++oakDomCount;
				if (s.speciesMix < -0.30f) ++birchMixCount;
			}
		}
		CHECK(clearingCount > 50, "forest stand field produces coherent clearings (" << clearingCount << ")");
		CHECK(oldGrowthCount > 50, "forest stand field produces coherent old-growth pockets (" << oldGrowthCount << ")");
		CHECK(oakDomCount > 50 && birchMixCount > 50,
			  "speciesMix field produces distinct regional dominant/mixed stands");

		const auto farA = gen.sampleForestStand(-450123, 389765);
		const auto farB = gen.sampleForestStand(-450123, 389765);
		CHECK(farA.standDensity == farB.standDensity && farA.clearingFactor == farB.clearingFactor &&
				  farA.oldGrowthFactor == farB.oldGrowthFactor && farA.speciesMix == farB.speciesMix,
			  "ForestStandSample is deterministic at distant negative coordinates");
	}

	// 4. Verify generateChunkInto == generateChunkIntoWithAnchors byte-for-byte,
	//    zero spacing violations, and area-normalized ecological trends across multiple seeds (P3-04).
	{
		// 4a. Byte-for-byte parity between generateChunkInto and generateChunkIntoWithAnchors
		{
			TerrainGenerator gen(42);
			std::vector<Voxel> vA(CHUNK_VOLUME), vB(CHUNK_VOLUME);
			ChunkNeighborBorders bA{}, bB{};
			std::array<BiomeType, CHUNK_SIZE * CHUNK_SIZE> bmA{}, bmB{};
			std::array<int, CHUNK_SIZE * CHUNK_SIZE> hmA{}, hmB{};
			std::array<uint32_t, CHUNK_SIZE * CHUNK_SIZE> gcA{}, gcB{}, fcA{}, fcB{};
			ChunkGenerationTarget tA{std::span<Voxel, CHUNK_VOLUME>(vA.data(), CHUNK_VOLUME), &bA, bmA, hmA, gcA, fcA};
			ChunkGenerationTarget tB{std::span<Voxel, CHUNK_VOLUME>(vB.data(), CHUNK_VOLUME), &bB, bmB, hmB, gcB, fcB};
			std::vector<worldgen::AcceptedTreeAnchor> diagAnchors;

			constexpr int kCoords[6][2] = {{0, 0}, {-16, -16}, {400, -464}, {384, 560}, {-320, 128}, {864, 96}};
			for (const auto &c : kCoords)
			{
				gen.generateChunkInto(c[0], c[1], tA);
				gen.generateChunkIntoWithAnchors(c[0], c[1], tB, diagAnchors);
				CHECK(std::memcmp(vA.data(), vB.data(), CHUNK_VOLUME * sizeof(Voxel)) == 0,
					  "generateChunkIntoWithAnchors voxels match generateChunkInto at (" << c[0] << "," << c[1] << ")");
				CHECK(std::memcmp(&bA, &bB, sizeof(ChunkNeighborBorders)) == 0,
					  "generateChunkIntoWithAnchors borders match generateChunkInto at (" << c[0] << "," << c[1] << ")");
				CHECK(bmA == bmB && hmA == hmB && gcA == gcB && fcA == fcB,
					  "generateChunkIntoWithAnchors column metadata matches generateChunkInto");
			}
		}

		// 4b. Area-normalized clearing vs stand density and old-growth mature ratio across 2 forested seeds
		size_t eligibleStandCols = 0, eligibleClearingCols = 0;
		size_t standTrees = 0, clearingTrees = 0;
		size_t oldGrowthTotal = 0, oldGrowthMature = 0, nonOldGrowthTotal = 0, nonOldGrowthMature = 0;
		size_t spacingViolations = 0;

		struct WinCfg { int seed, c0x, c0z; };
		constexpr WinCfg kForestWindows[6] = {
			{42, -4, -4},
			{42, -20, 12},
			{42, 16, -20},
			{-54321, 27, -11},
			{1337, -16, -16},
			{1337, 8, 8},
		};
		for (const auto &w : kForestWindows)
		{
			TerrainGenerator gen(w.seed);
			std::vector<worldgen::AcceptedTreeAnchor> anchors;
			for (int cz = 0; cz < 8; ++cz)
			{
				for (int cx = 0; cx < 8; ++cx)
				{
					const int wx0 = (w.c0x + cx) * CHUNK_SIZE;
					const int wz0 = (w.c0z + cz) * CHUNK_SIZE;
					gen.generateChunkIntoWithAnchors(wx0, wz0, target, anchors);
					for (int lz = 0; lz < CHUNK_SIZE; ++lz)
					{
						for (int lx = 0; lx < CHUNK_SIZE; ++lx)
						{
							const int col = lz * CHUNK_SIZE + lx;
							if (heightMap[col] <= TerrainGenerator::SEA_LEVEL)
								continue;
							if (TerrainGenerator::getBiomeConfig(biomes[col]).treeDensity < 0.08f)
								continue;
							const auto st = gen.sampleForestStand(wx0 + lx, wz0 + lz);
							if (st.clearingFactor > 0.55f) ++eligibleClearingCols;
							else if (st.clearingFactor < 0.25f) ++eligibleStandCols;
						}
					}
				}
			}

			for (size_t i = 0; i < anchors.size(); ++i)
			{
				const auto &a = anchors[i];
				const auto st = gen.sampleForestStand(a.worldX, a.worldZ);
				if (st.clearingFactor > 0.55f) ++clearingTrees;
				else if (st.clearingFactor < 0.25f) ++standTrees;
				if (st.oldGrowthFactor > 0.45f)
				{
					++oldGrowthTotal;
					if (worldgen::isMatureFamily(a.family)) ++oldGrowthMature;
				}
				else
				{
					++nonOldGrowthTotal;
					if (worldgen::isMatureFamily(a.family)) ++nonOldGrowthMature;
				}
				for (size_t j = i + 1; j < anchors.size(); ++j)
				{
					const auto &b = anchors[j];
					const int dx = a.worldX - b.worldX;
					const int dz = a.worldZ - b.worldZ;
					const int minD = worldgen::pairMinSpacing(a.family, b.family);
					if (dx * dx + dz * dz < minD * minD)
						++spacingViolations;
				}
			}
		}

		CHECK(spacingViolations == 0,
			  "zero Matern Type II spacing violations across multi-seed windows (violations=" << spacingViolations << ")");
		CHECK(eligibleStandCols >= 500 && eligibleClearingCols >= 200,
			  "sufficient eligible stand/clearing surface columns sampled (stand=" << eligibleStandCols
			  << ", clearing=" << eligibleClearingCols << ")");
		const double standDensity = static_cast<double>(standTrees) / static_cast<double>(std::max<size_t>(1, eligibleStandCols));
		const double clearingDensity = static_cast<double>(clearingTrees) / static_cast<double>(std::max<size_t>(1, eligibleClearingCols));
		CHECK(standDensity > clearingDensity * 2.0,
			  "area-normalized tree density is >2x higher in forest stands than clearings ("
			  << standDensity << " vs " << clearingDensity << ")");
		CHECK(oldGrowthTotal >= 30 && nonOldGrowthTotal >= 30,
			  "sufficient old-growth and ordinary forest anchors sampled (og=" << oldGrowthTotal
			  << ", std=" << nonOldGrowthTotal << ")");
		const double ogRate = static_cast<double>(oldGrowthMature) / static_cast<double>(std::max<size_t>(1, oldGrowthTotal));
		const double stdRate = static_cast<double>(nonOldGrowthMature) / static_cast<double>(std::max<size_t>(1, nonOldGrowthTotal));
		CHECK(ogRate > stdRate,
			  "old-growth pockets have strictly higher mature tree share than ordinary forest ("
			  << ogRate << " vs " << stdRate << ")");
	}

	// 5. Verify shallow-water mangroves establish with grounded roots, clean fluid semantics,
	//    and zero chunk-border seams on mangrove edges across multiple seeds (WG-26, P3-04).
	{
		size_t submergedMangroveRootCols = 0;
		size_t floatingRoots = 0;
		size_t underwaterLeaves = 0;
		size_t mangroveBorderSeams = 0;
		const int seeds[] = {1337, 42, 863251};
		for (int seed : seeds)
		{
			TerrainGenerator gen(seed);
			size_t mangroveWaterChunks = 0;
			for (int cz = -80; cz <= 80 && mangroveWaterChunks < 16; cz += 2)
			{
				for (int cx = -80; cx <= 80 && mangroveWaterChunks < 16; cx += 2)
				{
					const auto s = gen.getTerrainSample(cx * CHUNK_SIZE + 8, cz * CHUNK_SIZE + 8);
					const bool nearMangrove = (s.biome == BIOME_MANGROVE_SWAMP && s.postErosionHeight <= TerrainGenerator::SEA_LEVEL + 4) ||
											  ((s.biome == BIOME_BEACH || s.biome == BIOME_OCEAN) &&
											   s.postErosionHeight >= TerrainGenerator::SEA_LEVEL - 3 &&
											   s.postErosionHeight <= TerrainGenerator::SEA_LEVEL + 1 &&
											   s.temperature > 0.12f && s.humidity > 0.32f);
					if (!nearMangrove)
						continue;
					++mangroveWaterChunks;

					ChunkData cWest = gen.generateChunk(cx * CHUNK_SIZE, cz * CHUNK_SIZE);
					ChunkData cEast = gen.generateChunk((cx + 1) * CHUNK_SIZE, cz * CHUNK_SIZE);
					ChunkData cSouth = gen.generateChunk(cx * CHUNK_SIZE, (cz + 1) * CHUNK_SIZE);

					// Check core/shell border parity on mangrove & water blocks
					for (int y = 0; y < CHUNK_HEIGHT; ++y)
					{
						for (int t = 0; t < CHUNK_SIZE; ++t)
						{
							const uint8_t bE = cWest.borderVoxels[borderIndex(CHUNK_SIZE, y, t)];
							const uint8_t vE = cEast.voxels[voxelIndex(0, y, t)].type;
							if (bE != vE && (bE == MANGROVE_ROOTS || vE == MANGROVE_ROOTS ||
											 bE == MANGROVE_LOG || vE == MANGROVE_LOG ||
											 bE == MANGROVE_LEAVES || vE == MANGROVE_LEAVES ||
											 bE == WATER || vE == WATER))
								++mangroveBorderSeams;

							const uint8_t bS = cWest.borderVoxels[borderIndex(t, y, CHUNK_SIZE)];
							const uint8_t vS = cSouth.voxels[voxelIndex(t, y, 0)].type;
							if (bS != vS && (bS == MANGROVE_ROOTS || vS == MANGROVE_ROOTS ||
											 bS == MANGROVE_LOG || vS == MANGROVE_LOG ||
											 bS == MANGROVE_LEAVES || vS == MANGROVE_LEAVES ||
											 bS == WATER || vS == WATER))
								++mangroveBorderSeams;
						}
					}

					for (const ChunkData *cp : {&cWest, &cEast})
					{
						const ChunkData &chunk = *cp;
						for (int z = 0; z < CHUNK_SIZE; ++z)
						{
							for (int x = 0; x < CHUNK_SIZE; ++x)
							{
								for (int y = 1; y < CHUNK_HEIGHT - 1; ++y)
								{
									const auto t = static_cast<TextureType>(chunk.voxels[voxelIndex(x, y, z)].type);
									if (t == MANGROVE_ROOTS && y <= TerrainGenerator::SEA_LEVEL)
									{
										bool adjWater = false;
										if (x > 0 && chunk.voxels[voxelIndex(x - 1, y, z)].type == WATER) adjWater = true;
										if (x + 1 < CHUNK_SIZE && chunk.voxels[voxelIndex(x + 1, y, z)].type == WATER) adjWater = true;
										if (z > 0 && chunk.voxels[voxelIndex(x, y, z - 1)].type == WATER) adjWater = true;
										if (z + 1 < CHUNK_SIZE && chunk.voxels[voxelIndex(x, y, z + 1)].type == WATER) adjWater = true;
										if (adjWater)
										{
											++submergedMangroveRootCols;
											int ry = y - 1;
											while (ry > 0 && chunk.voxels[voxelIndex(x, ry, z)].type == MANGROVE_ROOTS)
												--ry;
											const auto below = static_cast<TextureType>(chunk.voxels[voxelIndex(x, ry, z)].type);
											if (below == AIR || below == WATER)
												++floatingRoots;
										}
									}
									if (t == MANGROVE_LEAVES && y <= TerrainGenerator::SEA_LEVEL)
									{
										if (chunk.voxels[voxelIndex(x, y + 1, z)].type == WATER)
											++underwaterLeaves;
									}
								}
							}
						}
					}
				}
			}
		}
		CHECK(submergedMangroveRootCols > 0,
			  "mangroves establish in shallow water with submerged MANGROVE_ROOTS (found "
			  << submergedMangroveRootCols << ")");
		CHECK(floatingRoots == 0,
			  "submerged mangrove roots are continuously grounded to solid bed (floating=" << floatingRoots << ")");
		CHECK(underwaterLeaves == 0,
			  "mangrove leaves never spawn underwater (underwater=" << underwaterLeaves << ")");
		CHECK(mangroveBorderSeams == 0,
			  "zero mangrove/water chunk-border seams (seams=" << mangroveBorderSeams << ")");
	}

	// 6. Verify zero vegetation & local ground-prop chunk-border seams across a contiguous 4x4 forested region
	//    plus coral-reef submerged bounds and core/shell parity (P3-03).
	{
		TerrainGenerator gen(42);
		constexpr int kGrid = 4;
		std::vector<ChunkData> chunks;
		chunks.reserve(kGrid * kGrid);
		for (int cz = -2; cz < 2; ++cz)
			for (int cx = -2; cx < 2; ++cx)
				chunks.push_back(gen.generateChunk(cx * CHUNK_SIZE, cz * CHUNK_SIZE));

		auto isVegOrPropBlock = [](uint8_t raw) -> bool {
			const auto t = static_cast<TextureType>(raw);
			return blockIsLeaves(t) || t == OAK_LOG || t == BIRCH_LOG || t == SPRUCE_LOG ||
				   t == JUNGLE_LOG || t == ACACIA_LOG || t == DARK_OAK_LOG ||
				   t == CHERRY_LOG || t == MANGROVE_LOG || t == MANGROVE_ROOTS ||
				   t == BAMBOO_STALK || t == BAMBOO_BLOCK || t == CACTUS ||
				   t == SHORT_GRASS || t == FERN || t == WILDFLOWER || t == DRY_SHRUB ||
				   t == LILY_PAD || t == PACKED_ICE || t == BLUE_ICE ||
				   (t >= TUBE_CORAL_BLOCK && t <= HORN_CORAL_BLOCK);
		};
		size_t vegBorderMismatches = 0;
		for (int gz = 0; gz < kGrid; ++gz)
		{
			for (int gx = 0; gx < kGrid; ++gx)
			{
				const auto &c = chunks[gz * kGrid + gx];
				if (gx + 1 < kGrid)
				{
					const auto &east = chunks[gz * kGrid + (gx + 1)];
					for (int y = 0; y < CHUNK_HEIGHT; ++y)
						for (int z = 0; z < CHUNK_SIZE; ++z)
						{
							const uint8_t bVal = c.borderVoxels[borderIndex(CHUNK_SIZE, y, z)];
							const uint8_t eVal = east.voxels[voxelIndex(0, y, z)].type;
							if (bVal != eVal && (isVegOrPropBlock(bVal) || isVegOrPropBlock(eVal)))
								++vegBorderMismatches;
						}
				}
				if (gz + 1 < kGrid)
				{
					const auto &south = chunks[(gz + 1) * kGrid + gx];
					for (int y = 0; y < CHUNK_HEIGHT; ++y)
						for (int x = 0; x < CHUNK_SIZE; ++x)
						{
							const uint8_t bVal = c.borderVoxels[borderIndex(x, y, CHUNK_SIZE)];
							const uint8_t sVal = south.voxels[voxelIndex(x, y, 0)].type;
							if (bVal != sVal && (isVegOrPropBlock(bVal) || isVegOrPropBlock(sVal)))
								++vegBorderMismatches;
						}
				}
			}
		}
		CHECK(vegBorderMismatches == 0,
			  "zero vegetation/prop chunk-border seams across 4x4 forested region (mismatches=" << vegBorderMismatches << ")");
	}

	// 7. Pass 3 (P3-02, P3-03, P3-01): pre-clipping bounds, collision connectivity, zero partial mutation,
	//    nominal height invariance, LocalGroundPass geometric checks, and unfiltered E/W/N/S + corner parity.
	{
		TerrainGenerator gen(42);
		const int baseY = 72;

		auto voxelAt = [&](int lx, int y, int lz) -> TextureType {
			if (lx >= 0 && lx < CHUNK_SIZE && lz >= 0 && lz < CHUNK_SIZE)
				return static_cast<TextureType>(voxels[voxelIndex(lx, y, lz)].type);
			return static_cast<TextureType>(borders.at(lx, y, lz));
		};
		auto setSyntheticBlock = [&](int lx, int y, int lz, TextureType t) {
			if (lx >= 0 && lx < CHUNK_SIZE && lz >= 0 && lz < CHUNK_SIZE)
				voxels[voxelIndex(lx, y, lz)].type = static_cast<uint8_t>(t);
			else
				borders.mutableAt(lx, y, lz) = static_cast<uint8_t>(t);
		};

		// 7a. Pre-clipping attempt instrumentation at corner/edge anchors (P3-02)
		{
			struct AttemptBoundsCtx
			{
				int lx, lz, by;
				worldgen::FeatureSpec spec;
				size_t oob{0};
				size_t count{0};
			} recCtx{};
			auto onAttempt = [](const void *p, int ax, int ay, int az, TextureType) {
				auto *c = const_cast<AttemptBoundsCtx *>(static_cast<const AttemptBoundsCtx *>(p));
				++c->count;
				const int dx = ax - c->lx;
				const int dz = az - c->lz;
				const int dy = ay - c->by;
				if (dx < c->spec.minX || dx > c->spec.maxX ||
					dz < c->spec.minZ || dz > c->spec.maxZ ||
					dy < c->spec.minY || dy > c->spec.maxY)
					++c->oob;
			};
			worldgen::VoxelAttemptRecorder recorder{&recCtx, onAttempt};
			constexpr int kEdgeAnchors[4][2] = {{0, 0}, {15, 15}, {0, 15}, {15, 0}};
			size_t totalPreClipOob = 0;

			for (size_t fi = 0; fi < worldgen::kFeatureFamilyCount; ++fi)
			{
				const auto family = static_cast<worldgen::FeatureFamily>(fi);
				const auto &spec = worldgen::featureSpec(family);
				if (spec.competition == worldgen::CompetitionMode::LocalGroundPass &&
					family != worldgen::FeatureFamily::IceSpike)
					continue;
				for (const auto &anch : kEdgeAnchors)
				{
					const bool isIce = (family == worldgen::FeatureFamily::IceSpike);
					const bool isWet = (spec.support == worldgen::SupportPolicy::ShallowWater);
					fillBaseFloor(baseY - 1, isIce ? PACKED_ICE : (isWet ? MUD : GRASS_TOP), DIRT);
					const auto sg = isIce ? worldgen::SupportGrid5x5::flatGlacial(-1)
										  : worldgen::SupportGrid5x5::flatDry(-1);
					recCtx = AttemptBoundsCtx{anch[0], anch[1], baseY, spec, 0, 0};
					target.attemptRecorder = &recorder;
					const int nh = TerrainVegetationTestAccess::placeFeature(
						gen, target, anch[0], anch[1], baseY, family,
						worldgen::TreeAgeClass::OldGrowth, 1000 + anch[0], 2000 + anch[1], 0x55AA3311u, &sg);
					target.attemptRecorder = nullptr;
					CHECK(nh > 0 && recCtx.count > 0,
						  "pre-clipping edge placement produced attempts for " << worldgen::featureFamilyName(family));
					totalPreClipOob += recCtx.oob;
				}
			}
			CHECK(totalPreClipOob == 0,
				  "zero pre-clipping out-of-bounds attempts across 22 families on chunk corners (oob=" << totalPreClipOob << ")");
		}

		// 7b. Mid-trunk obstacle & GiantMushroom partial-mutation + Palm/Acacia connectivity (P2-02, P2-03)
		{
			// GiantMushroom blocked at y = baseY + 2 must reject (0) with ZERO residual stem/cap voxels
			fillBaseFloor(baseY - 1, GRASS_TOP, DIRT);
			setSyntheticBlock(8, baseY + 2, 8, STONE);
			const auto sgDry = worldgen::SupportGrid5x5::flatDry(-1);
			const int mushRet = TerrainVegetationTestAccess::placeFeature(
				gen, target, 8, 8, baseY, worldgen::FeatureFamily::GiantMushroom,
				worldgen::TreeAgeClass::Standard, 123, 456, 0x1111u, &sgDry);
			size_t residualMush = 0;
			for (int y = baseY; y <= baseY + 15; ++y)
				for (int z = 2; z <= 14; ++z)
					for (int x = 2; x <= 14; ++x)
					{
						const auto t = voxelAt(x, y, z);
						if (t == MUSHROOM_STEM || t == RED_MUSHROOM_BLOCK || t == BROWN_MUSHROOM_BLOCK)
							++residualMush;
					}
			CHECK(mushRet == 0 && residualMush == 0,
				  "GiantMushroom blocked mid-stem returns 0 with zero partial mutations (ret="
				  << mushRet << ", residual=" << residualMush << ")");

			// Mid-1x1 trunk obstacle (Oak, Palm, Acacia) must leave zero floating wood/leaves above obstacle
			constexpr worldgen::FeatureFamily kMidObsFamilies[] = {
				worldgen::FeatureFamily::Oak,
				worldgen::FeatureFamily::Palm,
				worldgen::FeatureFamily::Acacia,
			};
			for (auto fam : kMidObsFamilies)
			{
				fillBaseFloor(baseY - 1, fam == worldgen::FeatureFamily::Palm ? SAND : GRASS_TOP, DIRT);
				setSyntheticBlock(8, baseY + 2, 8, STONE);
				const auto sg = worldgen::SupportGrid5x5::flatDry(-1);
				TerrainVegetationTestAccess::placeFeature(
					gen, target, 8, 8, baseY, fam, worldgen::TreeAgeClass::Standard, 321, 654, 0x2222u, &sg);
				size_t floatingAboveObs = 0;
				for (int y = baseY + 3; y <= baseY + 20; ++y)
					for (int z = 1; z <= 15; ++z)
						for (int x = 1; x <= 15; ++x)
						{
							const auto t = voxelAt(x, y, z);
							if (isStructuralWood(t) || blockIsLeaves(t))
								++floatingAboveObs;
						}
				CHECK(floatingAboveObs == 0,
					  "mid-trunk STONE obstacle produces zero floating segments/canopy for "
					  << worldgen::featureFamilyName(fam) << " (floating=" << floatingAboveObs << ")");
			}

			// MatureOak & MatureAcacia nominalHeight invariance + branch obstacle no floating wood/leaves
			{
				const uint32_t mHash = 0x13572468u;
				fillBaseFloor(baseY - 1, GRASS_TOP, DIRT);
				const int clearHeightOak = TerrainVegetationTestAccess::placeFeature(
					gen, target, 8, 8, baseY, worldgen::FeatureFamily::MatureOak,
					worldgen::TreeAgeClass::OldGrowth, 700, 900, mHash, &sgDry);
				fillBaseFloor(baseY - 1, GRASS_TOP, DIRT);
				// Surround upper ring at distance 2 around fork height to force limb truncation
				for (int y = baseY + 6; y <= baseY + 18; ++y)
					for (int dz = -2; dz <= 2; ++dz)
						for (int dx = -2; dx <= 2; ++dx)
							if (std::abs(dx) == 2 || std::abs(dz) == 2)
								setSyntheticBlock(8 + dx, y, 8 + dz, STONE);
				const int obsHeightOak = TerrainVegetationTestAccess::placeFeature(
					gen, target, 8, 8, baseY, worldgen::FeatureFamily::MatureOak,
					worldgen::TreeAgeClass::OldGrowth, 700, 900, mHash, &sgDry);
				CHECK(clearHeightOak == obsHeightOak && clearHeightOak > 0,
					  "MatureOak nominalHeight is independent of limb obstacles (" << clearHeightOak << " vs " << obsHeightOak << ")");

				// Verify all structural wood in the obstructed MatureOak remains 6-connected to trunk base
				std::vector<std::array<int, 3>> q;
				std::vector<uint8_t> vis(CHUNK_VOLUME, 0);
				if (isStructuralWood(voxelAt(8, baseY, 8)))
				{
					q.push_back({8, baseY, 8});
					vis[voxelIndex(8, baseY, 8)] = 1;
				}
				size_t head = 0;
				constexpr int kD6[6][3] = {{1,0,0},{-1,0,0},{0,1,0},{0,-1,0},{0,0,1},{0,0,-1}};
				while (head < q.size())
				{
					const auto p = q[head++];
					for (const auto &d : kD6)
					{
						const int nx = p[0] + d[0], ny = p[1] + d[1], nz = p[2] + d[2];
						if (nx < 0 || nx >= CHUNK_SIZE || nz < 0 || nz >= CHUNK_SIZE || ny < baseY || ny > baseY + 25)
							continue;
						const int vi = voxelIndex(nx, ny, nz);
						if (!vis[vi] && isStructuralWood(voxelAt(nx, ny, nz)))
						{
							vis[vi] = 1;
							q.push_back({nx, ny, nz});
						}
					}
				}
				size_t discWood = 0;
				for (int y = baseY; y <= baseY + 25; ++y)
					for (int z = 1; z < CHUNK_SIZE - 1; ++z)
						for (int x = 1; x < CHUNK_SIZE - 1; ++x)
							if (isStructuralWood(voxelAt(x, y, z)) && !vis[voxelIndex(x, y, z)])
								++discWood;
				CHECK(discWood == 0,
					  "MatureOak structural wood stays 6-connected after limb obstacles (disconnected=" << discWood << ")");

				fillBaseFloor(baseY - 1, GRASS_TOP, DIRT);
				const int clearAcacia = TerrainVegetationTestAccess::placeFeature(
					gen, target, 8, 8, baseY, worldgen::FeatureFamily::MatureAcacia,
					worldgen::TreeAgeClass::OldGrowth, 710, 910, mHash, &sgDry);
				fillBaseFloor(baseY - 1, GRASS_TOP, DIRT);
				for (int y = baseY + 5; y <= baseY + 16; ++y)
					for (int dz = -2; dz <= 2; ++dz)
						for (int dx = -2; dz <= 2 && dx <= 2; ++dx)
							if (std::abs(dx) == 2 || std::abs(dz) == 2)
								setSyntheticBlock(8 + dx, y, 8 + dz, STONE);
				const int obsAcacia = TerrainVegetationTestAccess::placeFeature(
					gen, target, 8, 8, baseY, worldgen::FeatureFamily::MatureAcacia,
					worldgen::TreeAgeClass::OldGrowth, 710, 910, mHash, &sgDry);
				CHECK(clearAcacia == obsAcacia && clearAcacia > 0,
					  "MatureAcacia nominalHeight is independent of limb obstacles (" << clearAcacia << " vs " << obsAcacia << ")");
			}
		}

		// 7c. Direct cross-border parity test with shared world-space HaloQueryFn across Chunk 0 [0..15] & Chunk 1 [16..31] (P2-01, P3-03)
		{
			// Virtual world volume covering worldX in [-4..35], worldZ in [0..15], Y in [0..CH]
			// Obstacle sits at worldX = 17 (OUTSIDE Chunk 0 shell [-1, 16], INSIDE Chunk 1 core [16..31]!)
			constexpr int kVX0 = -4;
			constexpr int kVW = 40;
			struct VirtualWorld
			{
				int chunkX{0};
				int floorY{71};
				std::vector<uint8_t> blocks; // size kVW * CHUNK_HEIGHT * CHUNK_SIZE
				TextureType getWorld(int wx, int y, int wz) const
				{
					if (y < 0 || y >= CHUNK_HEIGHT || wx < kVX0 || wx >= kVX0 + kVW || wz < 0 || wz >= CHUNK_SIZE)
						return AIR;
					return static_cast<TextureType>(blocks[(y * CHUNK_SIZE + wz) * kVW + (wx - kVX0)]);
				}
				void setWorld(int wx, int y, int wz, TextureType t)
				{
					blocks[(y * CHUNK_SIZE + wz) * kVW + (wx - kVX0)] = static_cast<uint8_t>(t);
				}
			} vw;
			vw.blocks.assign(kVW * CHUNK_HEIGHT * CHUNK_SIZE, static_cast<uint8_t>(AIR));
			for (int y = 0; y <= vw.floorY; ++y)
				for (int wz = 0; wz < CHUNK_SIZE; ++wz)
					for (int wx = kVX0; wx < kVX0 + kVW; ++wx)
						vw.setWorld(wx, y, wz, y == vw.floorY ? GRASS_TOP : DIRT);

			// Place solid STONE wall at worldX = 17, worldZ = 8 across baseY..baseY+14 (outside Chunk 0 shell!)
			for (int y = baseY; y <= baseY + 14; ++y)
				vw.setWorld(17, y, 8, STONE);

			auto vCanOccupy = [](const void *ctx, int lx, int wy, int lz, worldgen::VoxelReplacePolicy pol) -> bool {
				const auto *w = static_cast<const VirtualWorld *>(ctx);
				return worldgen::canReplaceVoxel(w->getWorld(w->chunkX + lx, wy, lz), pol);
			};
			auto vMatches = [](const void *ctx, int lx, int wy, int lz, TextureType t) -> bool {
				const auto *w = static_cast<const VirtualWorld *>(ctx);
				return w->getWorld(w->chunkX + lx, wy, lz) == t;
			};

			auto checkBorderFeature = [&](worldgen::FeatureFamily fam, worldgen::TreeAgeClass age,
										  int anchorWorldX, int anchorWorldZ, uint32_t fHash, bool glacial,
										  int minYOff, int maxYOff) -> size_t {
				std::vector<Voxel> v0(CHUNK_VOLUME, Voxel{AIR}), v1(CHUNK_VOLUME, Voxel{AIR});
				ChunkNeighborBorders b0{}, b1{};
				b0.resetToAir();
				b1.resetToAir();
				for (int y = 0; y <= vw.floorY; ++y)
				{
					for (int z = 0; z < CHUNK_SIZE; ++z)
					{
						for (int x = 0; x < CHUNK_SIZE; ++x)
						{
							v0[voxelIndex(x, y, z)].type = static_cast<uint8_t>(vw.getWorld(x, y, z));
							v1[voxelIndex(x, y, z)].type = static_cast<uint8_t>(vw.getWorld(CHUNK_SIZE + x, y, z));
						}
						b0.mutableAt(-1, y, z) = static_cast<uint8_t>(vw.getWorld(-1, y, z));
						b0.mutableAt(CHUNK_SIZE, y, z) = static_cast<uint8_t>(vw.getWorld(CHUNK_SIZE, y, z));
						b1.mutableAt(-1, y, z) = static_cast<uint8_t>(vw.getWorld(CHUNK_SIZE - 1, y, z));
						b1.mutableAt(CHUNK_SIZE, y, z) = static_cast<uint8_t>(vw.getWorld(CHUNK_SIZE * 2, y, z));
					}
				}
				for (int y = baseY; y <= baseY + 14; ++y)
					if (y >= 0 && y < CHUNK_HEIGHT)
						v1[voxelIndex(1, y, 8)].type = static_cast<uint8_t>(STONE); // wall at worldX=17, lz=8

				std::array<BiomeType, CHUNK_SIZE * CHUNK_SIZE> bm{};
				std::array<int, CHUNK_SIZE * CHUNK_SIZE> hm{};
				std::array<uint32_t, CHUNK_SIZE * CHUNK_SIZE> gc{}, fc{};
				ChunkGenerationTarget t0{std::span<Voxel, CHUNK_VOLUME>(v0.data(), CHUNK_VOLUME), &b0, bm, hm, gc, fc};
				ChunkGenerationTarget t1{std::span<Voxel, CHUNK_VOLUME>(v1.data(), CHUNK_VOLUME), &b1, bm, hm, gc, fc};
				const auto sg = glacial ? worldgen::SupportGrid5x5::flatGlacial(-1)
										: worldgen::SupportGrid5x5::flatDry(-1);

				vw.chunkX = 0;
				worldgen::HaloQueryFn h0{&vw, vCanOccupy, vMatches};
				const int nh0 = TerrainVegetationTestAccess::placeFeature(
					gen, t0, anchorWorldX, anchorWorldZ, baseY, fam, age, anchorWorldX, anchorWorldZ, fHash, &sg, &h0);

				vw.chunkX = CHUNK_SIZE;
				worldgen::HaloQueryFn h1{&vw, vCanOccupy, vMatches};
				const int nh1 = TerrainVegetationTestAccess::placeFeature(
					gen, t1, anchorWorldX - CHUNK_SIZE, anchorWorldZ, baseY, fam, age, anchorWorldX, anchorWorldZ, fHash, &sg, &h1);

				CHECK(nh0 == nh1,
					  "cross-border nominalHeight identical across Chunk 0 & Chunk 1 for "
					  << worldgen::featureFamilyName(fam) << " (" << nh0 << " vs " << nh1 << ")");

				size_t diff = 0;
				for (int y = baseY + minYOff; y <= baseY + maxYOff; ++y)
					for (int z = 0; z < CHUNK_SIZE; ++z)
					{
						if (v0[voxelIndex(CHUNK_SIZE - 1, y, z)].type != b1.at(-1, y, z))
							++diff;
						if (b0.at(CHUNK_SIZE, y, z) != v1[voxelIndex(0, y, z)].type)
							++diff;
					}
				return diff;
			};

			// Check GiantMushroom at worldX = 17 (stem blocked at 17; cap reaches 15..16)
			{
				const size_t diff = checkBorderFeature(
					worldgen::FeatureFamily::GiantMushroom, worldgen::TreeAgeClass::Standard,
					17, 8, 0x99887766u, false, 0, 14);
				CHECK(diff == 0, "cross-border GiantMushroom with stem blocked outside shell has zero seam mismatches (diff=" << diff << ")");
			}

			// Check IceSpike at worldX = 17 (blocked at 17; thick base skirt reaches 16)
			{
				for (int y = 0; y <= vw.floorY; ++y)
					for (int wz = 0; wz < CHUNK_SIZE; ++wz)
						for (int wx = kVX0; wx < kVX0 + kVW; ++wx)
							vw.setWorld(wx, y, wz, y == vw.floorY ? PACKED_ICE : DIRT);
				size_t diff = 0;
				for (int wz = 4; wz <= 12; ++wz)
					diff += checkBorderFeature(
						worldgen::FeatureFamily::IceSpike, worldgen::TreeAgeClass::Standard,
						17, wz, 0u, true, -1, 25);
				CHECK(diff == 0, "cross-border IceSpike blocked outside shell has zero seam mismatches (diff=" << diff << ")");
			}

			// Check MatureOak centered at worldX = 18 with limb hitting worldX = 17
			{
				for (int y = 0; y <= vw.floorY; ++y)
					for (int wz = 0; wz < CHUNK_SIZE; ++wz)
						for (int wx = kVX0; wx < kVX0 + kVW; ++wx)
							vw.setWorld(wx, y, wz, y == vw.floorY ? GRASS_TOP : DIRT);
				size_t diff = 0;
				for (uint32_t k = 0; k < 4u; ++k)
					diff += checkBorderFeature(
						worldgen::FeatureFamily::MatureOak, worldgen::TreeAgeClass::OldGrowth,
						18, 8, 0x12345678u + k * 0x101u, false, -1, 22);
				CHECK(diff == 0, "cross-border MatureOak branch blocked outside shell has zero seam mismatches (diff=" << diff << ")");
			}
		}

		// 7d. Unfiltered (all non-ore/non-deep-cave-decor block types) E/W/N/S + 4-corner parity & real LocalGroundPass geometric audit (P3-02, P3-03)
		{
			auto isChunkLocalUnderground = [](TextureType t, int y, int colHm) -> bool {
				if ((t >= COAL_ORE && t <= REDSTONE_ORE) || (t >= DEEPSLATE_COAL_ORE && t <= DEEPSLATE_REDSTONE_ORE))
					return true;
				return y < std::min(80, colHm - 6) && (t == DRIPSTONE_BLOCK || t == MAGMA || t == MOSS_BLOCK);
			};
			auto verifyGridParity = [&](int seed, int cx0, int cz0, int gridW, const char *label) {
				TerrainGenerator gFwd(seed), gRev(seed);
				std::vector<ChunkData> fwd(gridW * gridW), rev(gridW * gridW);
				for (int gz = 0; gz < gridW; ++gz)
					for (int gx = 0; gx < gridW; ++gx)
						fwd[gz * gridW + gx] = gFwd.generateChunk((cx0 + gx) * CHUNK_SIZE, (cz0 + gz) * CHUNK_SIZE);
				for (int gz = gridW - 1; gz >= 0; --gz)
					for (int gx = gridW - 1; gx >= 0; --gx)
						rev[gz * gridW + gx] = gRev.generateChunk((cx0 + gx) * CHUNK_SIZE, (cz0 + gz) * CHUNK_SIZE);

				size_t orderDiff = 0, edgeDiff = 0, cornerDiff = 0;
				for (size_t i = 0; i < fwd.size(); ++i)
					if (std::memcmp(fwd[i].voxels.data(), rev[i].voxels.data(), CHUNK_VOLUME * sizeof(Voxel)) != 0 ||
						fwd[i].borderVoxels != rev[i].borderVoxels)
						++orderDiff;

				for (int gz = 0; gz < gridW; ++gz)
				{
					for (int gx = 0; gx < gridW; ++gx)
					{
						const auto &c = fwd[gz * gridW + gx];
						if (gx + 1 < gridW)
						{
							const auto &e = fwd[gz * gridW + gx + 1];
							for (int z = 0; z < CHUNK_SIZE; ++z)
							{
								const int hmE = e.heightMap[z * CHUNK_SIZE];
								const int hmW = c.heightMap[z * CHUNK_SIZE + CHUNK_SIZE - 1];
								for (int y = 0; y < CHUNK_HEIGHT; ++y)
								{
									const auto be = static_cast<TextureType>(c.borderVoxels[borderIndex(CHUNK_SIZE, y, z)]);
									const auto ce = static_cast<TextureType>(e.voxels[voxelIndex(0, y, z)].type);
									if (be != ce && !isChunkLocalUnderground(be, y, hmE) && !isChunkLocalUnderground(ce, y, hmE))
										++edgeDiff;
									const auto bw = static_cast<TextureType>(e.borderVoxels[borderIndex(-1, y, z)]);
									const auto cw = static_cast<TextureType>(c.voxels[voxelIndex(CHUNK_SIZE - 1, y, z)].type);
									if (bw != cw && !isChunkLocalUnderground(bw, y, hmW) && !isChunkLocalUnderground(cw, y, hmW))
										++edgeDiff;
								}
							}
						}
						if (gz + 1 < gridW)
						{
							const auto &s = fwd[(gz + 1) * gridW + gx];
							for (int x = 0; x < CHUNK_SIZE; ++x)
							{
								const int hmS = s.heightMap[x];
								const int hmN = c.heightMap[(CHUNK_SIZE - 1) * CHUNK_SIZE + x];
								for (int y = 0; y < CHUNK_HEIGHT; ++y)
								{
									const auto bs = static_cast<TextureType>(c.borderVoxels[borderIndex(x, y, CHUNK_SIZE)]);
									const auto cs = static_cast<TextureType>(s.voxels[voxelIndex(x, y, 0)].type);
									if (bs != cs && !isChunkLocalUnderground(bs, y, hmS) && !isChunkLocalUnderground(cs, y, hmS))
										++edgeDiff;
									const auto bn = static_cast<TextureType>(s.borderVoxels[borderIndex(x, y, -1)]);
									const auto cn = static_cast<TextureType>(c.voxels[voxelIndex(x, y, CHUNK_SIZE - 1)].type);
									if (bn != cn && !isChunkLocalUnderground(bn, y, hmN) && !isChunkLocalUnderground(cn, y, hmN))
										++edgeDiff;
								}
							}
						}
						if (gx + 1 < gridW && gz + 1 < gridW)
						{
							const auto &se = fwd[(gz + 1) * gridW + gx + 1];
							const auto &e = fwd[gz * gridW + gx + 1];
							const auto &s = fwd[(gz + 1) * gridW + gx];
							const int hmSE = se.heightMap[0];
							const int hmBR = c.heightMap[(CHUNK_SIZE - 1) * CHUNK_SIZE + CHUNK_SIZE - 1];
							const int hmTR = s.heightMap[CHUNK_SIZE - 1];
							const int hmBL = e.heightMap[(CHUNK_SIZE - 1) * CHUNK_SIZE];
							for (int y = 0; y < CHUNK_HEIGHT; ++y)
							{
								const auto cSE = static_cast<TextureType>(c.borderVoxels[borderIndex(CHUNK_SIZE, y, CHUNK_SIZE)]);
								const auto dNW = static_cast<TextureType>(se.voxels[voxelIndex(0, y, 0)].type);
								if (cSE != dNW && !isChunkLocalUnderground(cSE, y, hmSE) && !isChunkLocalUnderground(dNW, y, hmSE))
									++cornerDiff;
								const auto seNW = static_cast<TextureType>(se.borderVoxels[borderIndex(-1, y, -1)]);
								const auto cBR = static_cast<TextureType>(c.voxels[voxelIndex(CHUNK_SIZE - 1, y, CHUNK_SIZE - 1)].type);
								if (seNW != cBR && !isChunkLocalUnderground(seNW, y, hmBR) && !isChunkLocalUnderground(cBR, y, hmBR))
									++cornerDiff;
								const auto eSW = static_cast<TextureType>(e.borderVoxels[borderIndex(-1, y, CHUNK_SIZE)]);
								const auto sTR = static_cast<TextureType>(s.voxels[voxelIndex(CHUNK_SIZE - 1, y, 0)].type);
								if (eSW != sTR && !isChunkLocalUnderground(eSW, y, hmTR) && !isChunkLocalUnderground(sTR, y, hmTR))
									++cornerDiff;
								const auto sNE = static_cast<TextureType>(s.borderVoxels[borderIndex(CHUNK_SIZE, y, -1)]);
								const auto eBL = static_cast<TextureType>(e.voxels[voxelIndex(0, y, CHUNK_SIZE - 1)].type);
								if (sNE != eBL && !isChunkLocalUnderground(sNE, y, hmBL) && !isChunkLocalUnderground(eBL, y, hmBL))
									++cornerDiff;
							}
						}
					}
				}
				CHECK(orderDiff == 0 && edgeDiff == 0 && cornerDiff == 0,
					  label << " unfiltered E/W/N/S, corner, and generation-order parity (order="
					  << orderDiff << ", edge=" << edgeDiff << ", corner=" << cornerDiff << ")");
			};

			verifyGridParity(42, -2, -2, 4, "seed42 forested 4x4");
			verifyGridParity(-54321, -6, -6, 3, "seed-54321 negative 3x3");
			verifyGridParity(1337, 9, 61, 3, "seed1337 mangrove_wetland 3x3");

			// Real-world LocalGroundPass checks: CoralCluster submerged in reef, IceSpike in spikes, Cactus in desert,
			// Boulder/FallenLog/Bush grounded in forested terrain.
			{
				TerrainGenerator gIce(42);
				const auto icePos = locateBiome(gIce, BIOME_ICE_SPIKES);
				verifyGridParity(42, (icePos.x >> 4) - 1, (icePos.y >> 4) - 1, 2, "seed42 ice_spikes 2x2");
				const ChunkData iceChunk = gIce.generateChunk((icePos.x >> 4) * CHUNK_SIZE, (icePos.y >> 4) * CHUNK_SIZE);
				size_t floatingIce = 0;
				for (int z = 0; z < CHUNK_SIZE; ++z)
					for (int x = 0; x < CHUNK_SIZE; ++x)
						for (int y = 2; y < CHUNK_HEIGHT - 1; ++y)
						{
							const auto t = static_cast<TextureType>(iceChunk.voxels[voxelIndex(x, y, z)].type);
							if (t == BLUE_ICE)
							{
								const auto below = static_cast<TextureType>(iceChunk.voxels[voxelIndex(x, y - 1, z)].type);
								if (below == AIR || below == WATER)
									++floatingIce;
							}
						}
				CHECK(floatingIce == 0, "real IceSpike cores are continuously supported (floating=" << floatingIce << ")");

				TerrainGenerator gDes(1337);
				const auto desPos = locateBiome(gDes, BIOME_DESERT);
				verifyGridParity(1337, (desPos.x >> 4) - 1, (desPos.y >> 4) - 1, 2, "seed1337 desert 2x2");
				const ChunkData desChunk = gDes.generateChunk((desPos.x >> 4) * CHUNK_SIZE, (desPos.y >> 4) * CHUNK_SIZE);
				size_t floatingCactus = 0;
				for (int z = 0; z < CHUNK_SIZE; ++z)
					for (int x = 0; x < CHUNK_SIZE; ++x)
						for (int y = 2; y < CHUNK_HEIGHT - 1; ++y)
						{
							if (desChunk.voxels[voxelIndex(x, y, z)].type == CACTUS)
							{
								const auto below = static_cast<TextureType>(desChunk.voxels[voxelIndex(x, y - 1, z)].type);
								if (below != CACTUS && below != SAND && below != RED_SAND)
									++floatingCactus;
							}
						}
				CHECK(floatingCactus == 0, "real Cactus blocks rest only on sand/cactus (floating=" << floatingCactus << ")");

				TerrainGenerator gReef(1337);
				const auto reefPos = locateBiome(gReef, BIOME_CORAL_REEF);
				verifyGridParity(1337, (reefPos.x >> 4) - 1, (reefPos.y >> 4) - 1, 2, "seed1337 coral_reef 2x2");
				const ChunkData reefChunk = gReef.generateChunk((reefPos.x >> 4) * CHUNK_SIZE, (reefPos.y >> 4) * CHUNK_SIZE);
				size_t floatingCoral = 0, exposedCoral = 0;
				for (int z = 0; z < CHUNK_SIZE; ++z)
					for (int x = 0; x < CHUNK_SIZE; ++x)
						for (int y = 2; y < CHUNK_HEIGHT - 1; ++y)
						{
							const auto t = static_cast<TextureType>(reefChunk.voxels[voxelIndex(x, y, z)].type);
							if (t >= TUBE_CORAL_BLOCK && t <= HORN_CORAL_BLOCK)
							{
								const auto below = static_cast<TextureType>(reefChunk.voxels[voxelIndex(x, y - 1, z)].type);
								if (below == AIR || below == WATER)
									++floatingCoral;
								if (y >= TerrainGenerator::SEA_LEVEL)
									++exposedCoral;
							}
						}
				CHECK(floatingCoral == 0 && exposedCoral == 0,
					  "real CoralCluster blocks are strictly submerged and grounded (floating="
					  << floatingCoral << ", exposed=" << exposedCoral << ")");
			}

			// =========================================================================
			// Pass 4 P2-01 & P3-02: Reference tests of retired StructuralOccupancyMap,
			// priority-ordered non-transitive collision resolution, attempt/occupancy
			// decoupling, frozen surfaces, and real-world LocalGroundPass observation.
			// =========================================================================
			{
				using OccMap = worldgen::StructuralOccupancyMap<4096>;
				using SmallMap16 = worldgen::StructuralOccupancyMap<16>;
				using SmallMap32 = worldgen::StructuralOccupancyMap<32>;

				// 1. 17 distinct X coordinates with identical Y and Z (reproduces bf25abe hash/16-probe drop)
				{
					OccMap m{};
					for (int i = 0; i < 17; ++i)
					{
						const int x = -16 + i * 2;
						const auto res = m.insert(x, 70, 5, OAK_LOG, static_cast<uint16_t>(i + 1), static_cast<uint16_t>(10 + i));
						CHECK(res == worldgen::OccupancyInsertResult::Inserted,
							  "17 distinct X with same Y/Z must all insert cleanly (i=" << i << ")");
					}
					for (int i = 0; i < 17; ++i)
					{
						const int x = -16 + i * 2;
						OccMap::Entry e{};
						CHECK(m.find(x, 70, 5, e) && e.block == OAK_LOG &&
							  e.ownerId == static_cast<uint16_t>(i + 1) &&
							  e.priority == static_cast<uint16_t>(10 + i),
							  "all 17 distinct X entries must be retrieved losslessly");
					}
					CHECK(m.size() == 17 && !m.isSaturated() && m.stats().insertFailures == 0,
						  "17-X test has exact size and zero failures");
				}

				// 2. Negative and positive coordinates across the domain: zero logical key collisions
				{
					OccMap m{};
					const int coords[][3] = {
						{-2048, 0, -2048}, {-2048, 255, 2047}, {2047, 0, -2048}, {2047, 255, 2047},
						{-20, 64, -20}, {-1, 64, -1}, {0, 64, 0}, {1, 64, 1}, {35, 64, 35},
						{-16, 128, 31}, {31, 128, -16}, {-500, 100, 500}, {500, 100, -500},
					};
					for (size_t i = 0; i < sizeof(coords) / sizeof(coords[0]); ++i)
					{
						const auto res = m.insert(coords[i][0], coords[i][1], coords[i][2],
												  BIRCH_LOG, static_cast<uint16_t>(i + 1), static_cast<uint16_t>(100 + i));
						CHECK(res == worldgen::OccupancyInsertResult::Inserted,
							  "neg/pos coordinate must insert without logical aliasing");
					}
					for (size_t i = 0; i < sizeof(coords) / sizeof(coords[0]); ++i)
					{
						OccMap::Entry e{};
						CHECK(m.find(coords[i][0], coords[i][1], coords[i][2], e) &&
							  e.ownerId == static_cast<uint16_t>(i + 1),
							  "neg/pos coordinate must retrieve its exact owner");
					}
				}

				// 3. Repeated coordinate insertion: higher priority wins regardless of insertion order
				{
					OccMap mLowFirst{};
					CHECK(mLowFirst.insert(4, 72, 4, OAK_LOG, 1, 10) == worldgen::OccupancyInsertResult::Inserted,
						  "low-priority initial insert");
					CHECK(mLowFirst.insert(4, 72, 4, SPRUCE_LOG, 2, 50) == worldgen::OccupancyInsertResult::UpdatedHigherPriority,
						  "higher-priority insert must replace lower-priority owner");
					CHECK(mLowFirst.insert(4, 72, 4, BIRCH_LOG, 3, 20) == worldgen::OccupancyInsertResult::KeptHigherPriority,
						  "lower-priority insert must not overwrite higher-priority owner");
					CHECK(mLowFirst.insert(4, 72, 4, SPRUCE_LOG, 2, 50) == worldgen::OccupancyInsertResult::SameOwner,
						  "same-owner reinsert returns SameOwner");

					OccMap mHighFirst{};
					CHECK(mHighFirst.insert(4, 72, 4, SPRUCE_LOG, 2, 50) == worldgen::OccupancyInsertResult::Inserted, "fixture owner");
					CHECK(mHighFirst.insert(4, 72, 4, OAK_LOG, 1, 10) == worldgen::OccupancyInsertResult::KeptHigherPriority, "fixture owner");
					CHECK(mHighFirst.insert(4, 72, 4, BIRCH_LOG, 3, 20) == worldgen::OccupancyInsertResult::KeptHigherPriority, "fixture owner");

					OccMap::Entry e1{}, e2{};
					CHECK(mLowFirst.find(4, 72, 4, e1) && mHighFirst.find(4, 72, 4, e2) &&
						  e1.ownerId == 2 && e2.ownerId == 2 &&
						  e1.block == SPRUCE_LOG && e2.block == SPRUCE_LOG &&
						  e1.priority == 50 && e2.priority == 50,
						  "priority conflict resolution is order-independent");
				}

				// 4. Dense structural voxel distribution: 2048 distinct entries with zero loss
				{
					OccMap m{};
					uint32_t inserted = 0;
					for (int x = -16; x < 16; ++x)
						for (int z = -8; z < 8; ++z)
							for (int y = 64; y < 68; ++y)
							{
								const auto res = m.insert(x, y, z, JUNGLE_LOG,
														  static_cast<uint16_t>((inserted % 140) + 1),
														  static_cast<uint16_t>(10 + (inserted % 140)));
								CHECK(res == worldgen::OccupancyInsertResult::Inserted, "dense load insert succeeds");
								++inserted;
							}
					CHECK(inserted == 2048 && m.size() == 2048 && !m.isSaturated() && m.stats().insertFailures == 0,
						  "dense load 2048 entries lossless (size=" << m.size() << ", maxProbes=" << m.stats().maxProbes << ")");
					for (int x = -16; x < 16; ++x)
						for (int z = -8; z < 8; ++z)
							for (int y = 64; y < 68; ++y)
								CHECK(m.findBlock(x, y, z) == JUNGLE_LOG, "dense load retrieval exact");
				}

				// 5. Near-saturation (31/32 and 32/32) & 6. Overflow (17th entry in 16-slot map)
				{
					SmallMap32 m32{};
					for (int i = 0; i < 32; ++i)
					{
						const auto res = m32.insert(i - 16, 65, i & 3, DARK_OAK_LOG,
													static_cast<uint16_t>(i + 1), static_cast<uint16_t>(10 + i));
						CHECK(res == worldgen::OccupancyInsertResult::Inserted,
							  "32-slot map fills to 32/32 without drop (i=" << i << ")");
					}
					CHECK(m32.size() == 32 && !m32.isSaturated() && m32.stats().saturations == 0,
						  "full 32/32 map not yet overflowed");
					for (int i = 0; i < 32; ++i)
						CHECK(m32.findBlock(i - 16, 65, i & 3) == DARK_OAK_LOG,
							  "every entry in full 32/32 map retrieved");

					SmallMap16 m16{};
					for (int i = 0; i < 16; ++i)
						CHECK(m16.insert(i, 70, 0, OAK_LOG, 1, 10) == worldgen::OccupancyInsertResult::Inserted,
							  "16-slot map accepts 16 entries");
					CHECK(m16.insert(2048,70,0,OAK_LOG,2,20) == worldgen::OccupancyInsertResult::OutOfDomain &&
						  m16.size() == 16, "out-of-domain proposal cannot mutate the reference map");
					const auto ov = m16.insert(16, 70, 0, OAK_LOG, 2, 20);
					CHECK(ov == worldgen::OccupancyInsertResult::Saturated &&
						  m16.isSaturated() && m16.stats().saturations == 1 && m16.stats().insertFailures == 2,
						  "17th entry triggers explicit deterministic saturation");
					for (int i = 0; i < 16; ++i)
						CHECK(m16.findBlock(i, 70, 0) == OAK_LOG,
							  "existing entries preserved deterministically after saturation");
				}

				// Raw reservations include competitors outside the writing window.
				{
					using F = worldgen::FeatureFamily;
					using M = worldgen::MaternCandidate;
					const M chain[] = {{-13,8,F::MatureOak,30}, {-6,8,F::MatureOak,20}, {1,8,F::MatureOak,10}};
					for (const auto &c : chain)
						CHECK(worldgen::survivesMaternThinning(c, chain, 3), "distinct chain anchors survive thinning");
					CHECK(worldgen::reservedByTree(chain, 3, &chain[1], -9, 8) &&
						  !worldgen::reservedByTree(chain+1, 2, &chain[1], -9, 8),
						  "outside A competes for B branch");
					CHECK(worldgen::reservedByTree(chain, 3, &chain[2], -3, 8) &&
						  worldgen::reservedByTree(chain+1, 2, &chain[2], -3, 8),
						  "B still competes for C branch with or without A");
					std::array<M,144> full{};
					size_t used = 0;
					for (int z = -16; z < 32; z += 4)
						for (int x = -16; x < 32; x += 4)
							full[used++] = {x+1,z+1,F::Bamboo,1};
					for (const auto &c : full)
						CHECK(worldgen::reservedByTree(full.data(), used, nullptr, c.worldX, c.worldZ),
							  "full 12x12 domain retains every raw reservation");
					CHECK(!worldgen::reservedByTree(full.data(), used, nullptr, 3, 3),
						  "full domain does not reject unrelated space");
				}

				// Pass 4 accepted 8/12/16 vs 10/14. Compare both shared
				// columns with different materials and an obstructed top.
				{
					int iceZ = 8;
					while (((worldgen::featureHash(14,iceZ,42+600) >> 4) & 7u) ||
						   ((worldgen::featureHash(16,iceZ,42+600) >> 4) & 7u)) ++iceZ;
					auto run = [&](int origin, bool ice) {
						fillBaseFloor(80, ice ? PACKED_ICE : DIRT, DIRT);
						setSyntheticBlock(15-origin,81,8,OAK_LEAVES);
						for (int wx = 8; wx <= 16; wx += 2)
						{
							const int x = wx-origin;
							if (x < -3 || x > 18) continue;
							if (ice)
							{
								const auto grid = worldgen::SupportGrid5x5::flatGlacial(-1);
								TerrainVegetationTestAccess::placeFeature(gen,target,x,8,81,worldgen::FeatureFamily::IceSpike,
									worldgen::TreeAgeClass::Standard,wx,iceZ,0,&grid);
							}
							else
								TerrainVegetationTestAccess::boulder(gen,target,x,80,8,wx == 16 ? GRANITE : STONE);
						}
						std::vector<TextureType> result;
						for (int wx : {15,16})
							for (int z = 6; z <= 10; ++z)
								for (int y = 80; y <= 106; ++y)
									result.push_back(voxelAt(wx-origin,y,z));
						if (ice)
							CHECK(blockIsIce(voxelAt(15-origin,81,9)) && voxelAt(15-origin,82,8) == AIR,
								  "thick skirts overlap and stop at obstructed leaves");
						CHECK(voxelAt(15-origin,81,8) == OAK_LEAVES, "blocked top preserves foliage");
						CHECK(ice ? blockIsIce(voxelAt(16-origin,82,8)) :
							(voxelAt(16-origin,81,8) == STONE && voxelAt(16-origin,82,8) == AIR),
							"shared center exercised, earlier rock owns top without a detached second block");
						return result;
					};
					for (bool ice : {false,true})
						CHECK(run(0,ice) == run(16,ice), "shifted local windows agree including blocked writes");
				}

				// 10. Frozen surface (BIOME_FROZEN_OCEAN / BIOME_FROZEN_RIVER):
				//     real frozen ocean/river chunks generate ICE at SEA_LEVEL and have 0 border seams.
				{
					TerrainGenerator gFrozen(1337);
					const auto fPos = locateBiome(gFrozen, BIOME_FROZEN_OCEAN);
					const int fcx = (fPos.x >> 4);
					const int fcz = (fPos.y >> 4);
					verifyGridParity(1337, fcx, fcz, 2, "seed1337 frozen_ocean 2x2");
					const ChunkData fChunk = gFrozen.generateChunk(fcx * CHUNK_SIZE, fcz * CHUNK_SIZE);
					size_t surfaceIce = 0;
					for (int z = 0; z < CHUNK_SIZE; ++z)
						for (int x = 0; x < CHUNK_SIZE; ++x)
							if (fChunk.voxels[voxelIndex(x, TerrainGenerator::SEA_LEVEL, z)].type == ICE)
								++surfaceIce;
					CHECK(surfaceIce > 0, "frozen ocean test actually observes surface ICE voxels (count=" << surfaceIce << ")");
				}

				// 11. Blocked mangrove root in StructuralOccupancyMap (different owner, same MANGROVE_ROOTS block)
				{
					OccMap occ{};
					// Block 3 of 4 cardinal directions at archY = 1..2 with a higher-priority owner (owner 1, prio 50)
					for (int y = 60; y <= 75; ++y)
					{
						CHECK(occ.insert(9, y, 8, MANGROVE_ROOTS, 1, 50) == worldgen::OccupancyInsertResult::Inserted, "fixture owner");
						CHECK(occ.insert(7, y, 8, MANGROVE_ROOTS, 1, 50) == worldgen::OccupancyInsertResult::Inserted, "fixture owner");
						CHECK(occ.insert(8, y, 9, MANGROVE_ROOTS, 1, 50) == worldgen::OccupancyInsertResult::Inserted, "fixture owner");
					}
					struct MgrCtx { const OccMap *map; uint16_t owner; uint16_t prio; } mctx{&occ, 2, 10};
					const worldgen::HaloQueryFn mHalo{
						&mctx,
						[](const void *c, int px, int py, int pz, worldgen::VoxelReplacePolicy pol) -> bool {
							const auto *mc = static_cast<const MgrCtx *>(c);
							OccMap::Entry e{};
							if (mc->map->find(px, py, pz, e))
							{
								if (e.ownerId == mc->owner) return true;
								if (e.priority > mc->prio) return false;
								return worldgen::canReplaceVoxel(e.block, pol);
							}
							return worldgen::canReplaceVoxel(AIR, pol);
						},
						[](const void *c, int px, int py, int pz, TextureType t) -> bool {
							const auto *mc = static_cast<const MgrCtx *>(c);
							return mc->map->isOwnedBy(px, py, pz, mc->owner, t);
						},
					};
					const auto wetSg = worldgen::SupportGrid5x5::flatShallowWater(-3);
					const auto plan = worldgen::planMangroveRoots(false, 8, 8, 1337, 0x55u, wetSg, 8, 8, 65, &mHalo);
					CHECK(plan.validCardinalCount < 2,
						  "higher-priority same-material MANGROVE_ROOTS blocks 3 cardinal roots (valid="
						  << plan.validCardinalCount << ")");
					std::fill(voxels.begin(), voxels.end(), Voxel{AIR});
					borders = {};
					const int hm = TerrainVegetationTestAccess::placeFeature(
						gen, target, 8, 8, 65, worldgen::FeatureFamily::Mangrove,
						worldgen::TreeAgeClass::Standard, 8, 8, 0x55u, &wetSg, &mHalo);
					CHECK(hm == 0, "mangrove rejected cleanly when higher-priority obstacle leaves <2 cardinal roots");
				}

				// 12. Real-world production occupancy telemetry + pre-clipping VoxelAttemptRecorder
				//     exercising all 5 remaining LocalGroundPass families (CoralCluster, Boulder,
				//     FallenLog, Bush, Cactus) with non-zero observed feature counts.
				{
					worldgen::StructuralOccupancyStats denseStats{};
					TerrainGenerator gDense(42);
					std::vector<Voxel> dv(CHUNK_VOLUME);
					ChunkNeighborBorders db{};
					std::array<BiomeType, CHUNK_SIZE * CHUNK_SIZE> dbi{};
					std::array<int, CHUNK_SIZE * CHUNK_SIZE> dhm{};
					std::array<uint32_t, CHUNK_SIZE * CHUNK_SIZE> dgc{}, dfc{};
					ChunkGenerationTarget dTarget{
						std::span<Voxel, CHUNK_VOLUME>(dv.data(), CHUNK_VOLUME),
						&db,
						std::span<BiomeType, CHUNK_SIZE * CHUNK_SIZE>(dbi.data(), CHUNK_SIZE * CHUNK_SIZE),
						std::span<int, CHUNK_SIZE * CHUNK_SIZE>(dhm.data(), CHUNK_SIZE * CHUNK_SIZE),
						std::span<uint32_t, CHUNK_SIZE * CHUNK_SIZE>(dgc.data(), CHUNK_SIZE * CHUNK_SIZE),
						std::span<uint32_t, CHUNK_SIZE * CHUNK_SIZE>(dfc.data(), CHUNK_SIZE * CHUNK_SIZE),
					};
					using F = worldgen::FeatureFamily;
					struct RecStats
					{
						const worldgen::VoxelAttemptRecorder *rec;
						size_t hits[worldgen::kFeatureFamilyCount]{};
						size_t oob{};
					} stats{};
					worldgen::VoxelAttemptRecorder dRec{
						&stats,
						[](const void *c, int x, int y, int z, TextureType type) {
							auto &st = *const_cast<RecStats *>(static_cast<const RecStats *>(c));
							const auto &r = *st.rec;
							if (r.family == F::Count) return;
							const auto &spec = worldgen::featureSpec(r.family);
							++st.hits[static_cast<size_t>(r.family)];
							const int dx = x-r.anchorX, dy = y-r.anchorY, dz = z-r.anchorZ;
							if (dx < spec.minX || dx > spec.maxX || dz < spec.minZ || dz > spec.maxZ ||
								dy < spec.minY || dy > spec.maxY || y < 0 || y >= CHUNK_HEIGHT ||
								x < -20 || x > 35 || z < -20 || z > 35 ||
								(spec.competition == worldgen::CompetitionMode::MaternTypeII && !blockIsLeaves(type) &&
								 std::max(std::abs(dx),std::abs(dz)) > worldgen::structuralRadius(r.family)))
								++st.oob;
						},
					};
					stats.rec = &dRec;
					dTarget.attemptRecorder = &dRec;
					for (int cz = -4; cz < 4; ++cz)
						for (int cx = -4; cx < 4; ++cx)
							TerrainVegetationTestAccess::generateWithOccupancyStats(
								gDense, cx * CHUNK_SIZE, cz * CHUNK_SIZE, dTarget, denseStats);

					for (auto biome : {BIOME_CORAL_REEF, BIOME_DESERT, BIOME_FROZEN_OCEAN, BIOME_ICE_SPIKES})
					{
						TerrainGenerator local(1337);
						const auto pos = locateBiome(local, biome);
						for (int dz = -2; dz <= 2; ++dz)
							for (int dx = -2; dx <= 2; ++dx)
								TerrainVegetationTestAccess::generateWithOccupancyStats(local,
									((pos.x >> 4)+dx)*16, ((pos.y >> 4)+dz)*16, dTarget, denseStats);
					}
					for (auto family : {F::Boulder,F::IceSpike,F::CoralCluster,F::Cactus,F::Bush,F::FallenLog})
						CHECK(stats.hits[static_cast<size_t>(family)] > 0, "observed " << worldgen::featureFamilyName(family));
					CHECK(stats.oob == 0, "production attempts within family bounds " << stats.oob);
					CHECK(denseStats.saturations == 0 && denseStats.insertFailures == 0 &&
						  denseStats.maxFill > 0 && denseStats.maxFill <= 144, "bounded raw reservations");
					std::cout << "raw peak=" << denseStats.maxFill << " surfaces=" << denseStats.surfaces
							  << " water=" << denseStats.water << " ice=" << denseStats.ice
							  << " cavity=" << denseStats.cavityAir << " mismatches=" << denseStats.mismatches
							  << " TLS=" << TerrainGenerator::generationScratchBytes() << "\n";
					CHECK(denseStats.surfaces && denseStats.water && denseStats.ice && denseStats.cavityAir &&
						  !denseStats.mismatches, "halo matches undecorated surface band");
				}
			}
		}
	}
}

// ---------------------------------------------------------------------------

using RegionalPlan = TerrainGenerator::Landmark;

// Independent six-neighbor flood fill on the actual added voxels, including
// the two pier contacts. A vertical cut must invalidate a spanning component.
struct RockVolume
{
	static constexpr int side = 51, plane = side * side;
	std::vector<uint8_t> voxels = std::vector<uint8_t>(plane * CHUNK_HEIGHT);
	static int index(int u, int y, int v) { return y * plane + (u + 25) * side + v + 25; }

	bool supported(bool arch) const
	{
		auto remaining = voxels;
		bool span = false;
		std::vector<int> queue;
		for (int i = 0; i < int(remaining.size()); ++i)
		{
			if (!remaining[i]) continue;
			queue.assign(1, i);
			remaining[i] = 0;
			bool rooted = false, left = false, right = false;
			for (size_t j = 0; j < queue.size(); ++j)
			{
				const int k = queue[j], u = (k % plane) / side - 25;
				if (voxels[k] == 2)
				{
					rooted = true;
					left |= u == -16;
					right |= u == 16;
				}
				for (int n : {k - plane, k + plane, k - side, k + side, k - 1, k + 1})
					if (n >= 0 && n < int(remaining.size()) && remaining[n])
					{
						queue.push_back(n);
						remaining[n] = 0;
					}
			}
			if (!rooted) return false;
			span |= left && right;
		}
		return !arch || span;
	}
};

static bool validAddition(uint8_t before, uint8_t after, int y, int substrate)
{
	return before == after || (before == AIR && y > substrate &&
		(after == SANDSTONE || after == RED_SANDSTONE || after == BASALT || after == GRANITE || after == SNOW));
}

static int auditFormation(TerrainGenerator &gen, const RegionalPlan &p, bool detailed)
{
	const bool arch = p.family == RegionalPlan::Family::Arch;
	RockVolume volume;
	TargetBuffers chunk;
	auto target = chunk.target();
	std::array<Voxel, CHUNK_VOLUME> before{}, after{};
	std::array<int, 256> substrate{};
	target.beforeLandmark = &before;
	target.afterLandmark = &after;
	target.substrateHeights = &substrate;
	int added = 0, elevated = 0;
	std::array<int, 21> path{};
	worldgen::StructuralOccupancyStats stats{};
	const int rx = p.swapped() ? p.halfDepth() : p.radius;
	const int rz = p.swapped() ? p.radius : p.halfDepth();
	for (int x = (p.x - rx) & ~15; x <= p.x + rx; x += 16)
		for (int z = (p.z - rz) & ~15; z <= p.z + rz; z += 16)
		{
			if (detailed)
				TerrainVegetationTestAccess::generateWithOccupancyStats(gen, x, z, target, stats);
			else
				gen.generateChunkInto(x, z, target);
			for (int i = 0; i < 256; ++i)
			{
				const int wx = x + i % 16, wz = z + i / 16;
				int u = wx - p.x, v = wz - p.z;
				if (p.swapped()) std::swap(u, v);
				const bool inside = p.reserves(wx, wz, 0);
				int top = substrate[i];
				for (int y = 0; y < CHUNK_HEIGHT; ++y)
				{
					const int k = 256 * y + i;
					const auto old = before[k].type, rock = after[k].type;
					if (inside) CHECK(chunk.voxels[k].type == rock, "vegetation entered reserved column");
					if (old == rock) continue;
					CHECK(inside && validAddition(old, rock, y, substrate[i]), "air-only above substrate");
					if (!inside || y == 0) continue;
					if (y >= p.y + 8 && rock != SNOW) ++elevated;
					CHECK(y <= p.y + 39, "bounded rock height");
					const auto below = before[k - 256].type;
					CHECK(below != WATER && below != LAVA, "dry support");
					volume.voxels[RockVolume::index(u, y, v)] = below == AIR ? 1 : 2;
					top = y;
					++added;
				}
				CHECK(top == chunk.heightMap[i], "physical top includes exactly the added rock");
				if (arch && u == 0 && inside)
				{
					path[v + 10] = substrate[i];
					for (int dy = 1; dy <= 3; ++dy)
						CHECK(chunk.voxels[256 * (substrate[i] + dy) + i].type == AIR,
							  "clear through route for the 0.6 x 1.8 player");
				}
			}
		}
	if (detailed)
	{
		CHECK(elevated > 500, "substantial newly added rock above the surface");
		CHECK(stats.surfaces && !stats.mismatches, "occupancy checked on the actual pre-rock substrate");
	}
	CHECK(added > 500 && volume.supported(arch), "rooted components and both arch piers");
	if (arch)
	{
		for (size_t i = 1; i < path.size(); ++i)
			CHECK(std::abs(path[i] - path[i - 1]) <= 1, "traversable step");
		if (detailed)
		{
			for (int y = 0; y < CHUNK_HEIGHT; ++y)
				for (int v = -10; v <= 10; ++v)
					volume.voxels[RockVolume::index(0, y, v)] = 0;
			CHECK(!volume.supported(true), "artificial crown cut detected");
		}
	}
	return added;
}


static void testRegionalLandmarks()
{
	CHECK(!validAddition(WATER, BASALT, 90, 80) && !validAddition(STONE, GRANITE, 80, 80) &&
		  !validAddition(AIR, SANDSTONE, 69, 80), "fluid, solid and cave mutation controls");
	for (int cell = -3; cell <= 3; ++cell)
	{
		const int edge = cell * RegionalPlan::cell;
		CHECK(RegionalPlan::cellAt(edge - 1) == cell - 1 && RegionalPlan::cellAt(edge) == cell &&
			  RegionalPlan::cellAt(edge + 1) == cell, "signed half-open regional ownership");
	}
	for (const auto &bad : std::array<std::array<int, 3>, 3>{{
		{42, -1355, 2202}, {202607, 3247, 3647}, {1337, -3819, -4483}}})
	{
		TerrainGenerator gen(bad[0]);
		bool late = false;
		const auto plan = TerrainVegetationTestAccess::resolve(gen, RegionalPlan::cellAt(bad[1]),
			RegionalPlan::cellAt(bad[2]), late);
		CHECK(!plan && late, "old detached or structurally incompatible arch rejected");
	}
	// This basalt toe intersects an elevated river with an ice cap.
	// Observe the wet column before and after the rock pass, independently
	// of any subsequent aquatic vegetation.
	{
		TerrainGenerator gen(202607);
		const auto wet = gen.landmarkAtCell(0, 15);
		CHECK(wet && wet->family == RegionalPlan::Family::Basalt && wet->reserves(143, 4478, 0),
			  "known wet margin inside an accepted basalt footprint");
		TargetBuffers chunk;
		auto target = chunk.target();
		std::array<Voxel, CHUNK_VOLUME> before{}, after{};
		target.beforeLandmark = &before;
		target.afterLandmark = &after;
		gen.generateChunkInto(128, 4464, target);
		for (int y = 0; y < CHUNK_HEIGHT; ++y)
		{
			const int k = voxelIndex(15, y, 14);
			if (y == 68) CHECK(before[k].type == WATER, "wet fixture contains water");
			if (y == 69) CHECK(before[k].type == ICE, "frozen river cap");
			CHECK(before[k].type == after[k].type, "wet bed, water and air remain intact");
		}
	}
	using Plan = TerrainGenerator::Landmark;
	struct Site { int seed, cx, cz, x, z; Plan::Family family; };
	for (const Site site : {
		Site{1337, -2, 3, -391, 1045, Plan::Family::Arch},
		Site{-54321, 3, 2, 1016, 715, Plan::Family::Basalt},
		Site{202607, -2, -2, -493, -434, Plan::Family::Tor},
		Site{1337, -12, -16, -3295, -4526, Plan::Family::Arch}})
	{
		TerrainGenerator gen(site.seed);
		const auto p = gen.landmarkAtCell(site.cx, site.cz);
		CHECK(p && p->family == site.family && p->x == site.x && p->z == site.z, "landmark catalog");
		if (!p) continue;
		auditFormation(gen, *p, true);
		using Grid = std::map<std::pair<int, int>, ChunkData>;
		const auto origin = [](int v) { return v - (v % 16 + 16) % 16; };
		auto generate = [=](bool reverse) {
			TerrainGenerator worker(site.seed);
			Grid grid;
			for (int k = 0; k < 81; ++k)
			{
				const int n = reverse ? 80 - k : k;
				const int x = origin(site.x) + 16 * (n % 9 - 4);
				const int z = origin(site.z) + 16 * (n / 9 - 4);
				grid.emplace(std::make_pair(x, z), worker.generateChunk(x, z));
			}
			return grid;
		};
		auto concurrent = std::async(std::launch::async, generate, true);
		const Grid chunks = generate(false);
		const Grid other = concurrent.get();
		std::vector<worldgen::AcceptedTreeAnchor> anchors;
		TargetBuffers replay;
		std::map<std::pair<int, int>, std::array<int, 256>> floors;
		for (const auto &[coord, chunk] : chunks)
		{
			auto target = replay.target();
			target.substrateHeights = &floors[coord];
			gen.generateChunkIntoWithAnchors(coord.first, coord.second, target, anchors);
			CHECK(chunkDataMatchesTarget(chunk, replay), "anchor capture preserves core and shell");
		}
		for (const auto &[coord, chunk] : chunks)
		{
			const auto &copy = other.at(coord);
			CHECK(chunk.borderVoxels == copy.borderVoxels && chunk.heightMap == copy.heightMap &&
				  !std::memcmp(chunk.voxels.data(), copy.voxels.data(), CHUNK_VOLUME * sizeof(Voxel)),
				  "regional generation independent of order and worker");
			for (int x = -1; x <= 16; ++x)
				for (int z = -1; z <= 16; ++z)
				{
					const int wx = coord.first + x, wz = coord.second + z;
					if (!p->reserves(wx, wz, 23)) continue;
					const int ox = origin(wx), oz = origin(wz);
					const auto &owner = chunks.at({ox, oz});
					const bool shell = x < 0 || z < 0 || x == 16 || z == 16;
					const int floor = floors.at({ox, oz})[(wz - oz) * 16 + wx - ox];
					const int first = std::min(p->y + 8, floor);
					for (int y = std::max(0, first); y < CHUNK_HEIGHT; ++y)
					{
						const auto type = owner.voxels[voxelIndex(wx - ox, y, wz - oz)].type;
						if (shell)
						{
							// The v9 ore walk only runs in the core. Never allow
							// an ore-host exception above the original surface.
							const auto neighbor = chunk.borderVoxels[borderIndex(x, y, z)];
							const bool ore = (type >= COAL_ORE && type <= REDSTONE_ORE) ||
								(type >= DEEPSLATE_COAL_ORE && type <= DEEPSLATE_REDSTONE_ORE);
							CHECK(neighbor == type || (y <= floor && ore && blockIsOreHost(TextureType(neighbor))),
								  "landmark shell including corners " << site.seed << " " << wx << "," << y << "," << wz
								  << " core=" << int(type) << " shell=" << int(chunk.borderVoxels[borderIndex(x, y, z)])
								  << " substrate=" << floor);
						}
						if (wx == p->x && wz == p->z && site.family == Plan::Family::Arch)
						{
							if (y == p->y + 8) CHECK(type == AIR, "open arch window");
							if (y == p->y + 19 + int((p->key >> 26) & 7u)) CHECK(type == SANDSTONE || type == RED_SANDSTONE, "solid arch crown");
						}
					}
				}
		}
		for (const auto &anchor : anchors)
			CHECK(!p->reserves(anchor.worldX, anchor.worldZ, worldgen::maxFeatureRadius),
				  "Matérn winners respect the exclusion even in peripheral chunks");
	}
}


static void testLandmarkScratchAccounting()
{
	// P3-01 (#346): the arch structural screen reports its retained growth and
	// its one-call temporaries apart from the fixed TLS block, so the per-worker
	// balance is additive while generationScratchBytes() stays comparable.
	CHECK(TerrainGenerator::kArchScreenWidth == 33 &&
			  TerrainGenerator::kArchScreenDepth == 21 &&
			  TerrainGenerator::kArchScreenPoints == 33 * 21,
		  "arch screen stays 33 x 21 canonical columns");
	CHECK(TerrainGenerator::kArchScreenDensePoints == 39 * 27,
		  "arch screen dense domain adds the 3-block surface-context halo");
	CHECK(TerrainGenerator::landmarkRegionDenseBytes() == 42120,
		  "retained growth per arch screen is 42,120 B");
	CHECK(TerrainGenerator::landmarkRegionDenseBytes() <=
			  TerrainGenerator::kMaxTileDensePoints *
				  TerrainGenerator::kBiomeRegionScratchFields * sizeof(float),
		  "retained growth stays inside the generic retention bound");

	// Transient side: the SurfaceContext vector plus the three connectivity
	// arrays, all sized to the same column count and all released on return.
	const size_t perColumn = sizeof(TerrainGenerator::SurfaceContext) +
							 2 * sizeof(int) + sizeof(bool) + sizeof(int);
	CHECK(TerrainGenerator::landmarkTransientBytes() ==
			  TerrainGenerator::kArchScreenPoints * perColumn,
		  "transient accounting covers contexts and connectivity arrays");
	CHECK(TerrainGenerator::landmarkTransientBytes() == 83853,
		  "transient footprint per arch screen is 83,853 B");
	std::cout << "landmark scratch: transient=" << TerrainGenerator::landmarkTransientBytes()
			  << " B (" << sizeof(TerrainGenerator::SurfaceContext) << " B/context), retained="
			  << TerrainGenerator::landmarkRegionDenseBytes() << " B, fixed TLS="
			  << TerrainGenerator::generationScratchBytes() << " B\n";

	// A fresh worker thread starts with no retained region scratch. Resolving
	// the known seed 1337 arch runs one structural screen, which grows the
	// internal scratch by at least the dense arch fields and must leave it
	// inside the retention bound: the scratch is reused, never re-allocated
	// per call, and the transients above are not part of it.
	std::atomic<bool> emptyStart{false}, grew{false}, bounded{false}, reused{false};
	std::thread worker([&] {
		emptyStart = TerrainGenerator::threadRegionScratchBytes() == 0;
		TerrainGenerator gen(1337);
		bool late = false;
		const auto plan = TerrainVegetationTestAccess::resolve(gen, -2, 3, late);
		CHECK(plan && plan->family == TerrainGenerator::Landmark::Family::Arch && !late,
			  "known seed 1337 arch survives the structural screen");
		const size_t after = TerrainGenerator::threadRegionScratchBytes();
		grew = after >= TerrainGenerator::landmarkRegionDenseBytes();
		bounded = after <= TerrainGenerator::kMaxTileDensePoints *
							   TerrainGenerator::kBiomeRegionScratchFields * sizeof(float);
		bool again = false;
		TerrainVegetationTestAccess::resolve(gen, -2, 3, again);
		reused = TerrainGenerator::threadRegionScratchBytes() == after;
	});
	worker.join();
	CHECK(emptyStart.load(), "a fresh worker holds no retained region scratch");
	CHECK(grew.load(), "the arch screen grows the thread-local region scratch");
	CHECK(bounded.load(), "the retained growth stays inside the retention bound");
	CHECK(reused.load(), "a second screen reuses the retained capacity");
}

static int landmarkSurvey(bool audit)
{
	using Clock = std::chrono::steady_clock;
	std::map<std::string, std::vector<double>> samples;
	TargetBuffers chunk;
	int sites = 0, added = 0;
	for (int seed : {1337, 42, -54321, 202607})
	{
		TerrainGenerator gen(seed);
		auto measure = [&](const std::string &name, int x, int z) {
			const auto start = Clock::now();
			gen.generateChunkInto(x, z, chunk.target());
			const auto elapsed = std::chrono::duration<double, std::milli>(Clock::now() - start);
			samples[name].push_back(elapsed.count());
		};
		int traversals = 0;
		for (int z = -16; z < 16; ++z)
			for (int x = -16; x < 16; ++x)
			{
				bool late = false;
				RegionalPlan proposal{};
				const auto p = TerrainVegetationTestAccess::resolve(gen, x, z, late, &proposal);
				if (!p && !late) continue;
				if (audit)
				{
					if (!p) continue;
					++sites;
					added += auditFormation(gen, *p, false);
					continue;
				}
				const int cx = proposal.x & ~15, cz = proposal.z & ~15;
				TerrainGenerator::resetDiagnosticCaches();
				measure(late ? "late-cold" : "center-cold", cx, cz);
				measure(late ? "late-warm" : "center-warm", cx, cz);
				if (!p) continue;
				const int edge = (proposal.x + 40) & ~15;
				TerrainGenerator::resetDiagnosticCaches();
				measure("periphery-cold", edge, cz);
				measure("periphery-warm", edge, cz);
				if (traversals++ < 12)
				{
					TerrainGenerator::resetDiagnosticCaches();
					for (int dz = -2; dz <= 2; ++dz)
						for (int dx = -2; dx <= 2; ++dx)
							measure("concentrated", cx + 16 * dx, cz + 16 * dz);
				}
			}
		if (!audit)
		{
			TerrainGenerator::resetDiagnosticCaches();
			for (int z = -8; z < 8; ++z)
				for (int x = -8; x < 8; ++x)
					measure("ordinary", x * 496, z * 496);
		}
	}
	if (audit)
	{
		std::cout << sites << " accepted sites, " << added << " added voxels\n";
		CHECK(sites > 300, "multi-seed geometry sample");
		return testmain::exitCode();
	}
	for (auto &[name, times] : samples)
	{
		std::sort(times.begin(), times.end());
		std::cout << name << " n=" << times.size();
		for (size_t q : {50, 95, 99})
			std::cout << " p" << q << "=" << times[(q * times.size() + 99) / 100 - 1] << "ms";
		std::cout << "\n";
	}
	return samples.size() == 8 ? 0 : 1;
}

static void testWorldgenCorrectness484()
{
	TerrainGenerator gen(1337);

	// 1. Unaligned chunk origins across all 4 mod-4 residue classes (positive & negative),
	// including origin % 4 == 2 where the inclusive candidate loop spans 13x13 = 169 cells.
	const int origins[] = {0, 1, 2, 3, -1, -2, -3, -4, 18, -14};
	for (int cx : origins)
	{
		for (int cz : {2, -2, 1, -3})
		{
			const auto c1 = gen.generateChunk(cx, cz);
			const auto c2 = gen.generateChunk(cx, cz);
			CHECK(c1.voxels.size() == c2.voxels.size() && !c1.voxels.empty(),
				  "unaligned chunk origin generates non-empty deterministic chunk");
			CHECK(std::memcmp(c1.voxels.data(), c2.voxels.data(),
							  c1.voxels.size() * sizeof(c1.voxels[0])) == 0,
				  "unaligned chunk origin generation is bit-identical across calls");
		}
	}

	// 2. Exact -1.0f density must be treated as negative (air above water, water at/below water),
	// never overridden to (terrainHeight - worldY) as a legacy sentinel.
	const auto geo = gen.sampleGeology(0, 0);
	const TextureType airAtMinusOne = TerrainUndergroundTestAccess::voxelTypeAt(
		gen, 0, 70, 0, 75, BIOME_PLAINS, 0.0f, 0.0f, 0.0f, -1.0f,
		BIOME_PLAINS, false, 64, geo);
	CHECK(airAtMinusOne == TextureType::AIR,
		  "density == -1.0f above waterLevel resolves to AIR even when worldY < terrainHeight");

	const TextureType waterAtMinusOne = TerrainUndergroundTestAccess::voxelTypeAt(
		gen, 0, 60, 0, 65, BIOME_PLAINS, 0.0f, 0.0f, 0.0f, -1.0f,
		BIOME_PLAINS, false, 64, geo);
	CHECK(waterAtMinusOne == TextureType::WATER,
		  "density == -1.0f at/below waterLevel resolves to WATER even when worldY < terrainHeight");

	// 3. SupportCell::compatibleWith() handles every SupportPolicy enumerator.
	auto makeCell = [](uint16_t flags) {
		worldgen::SupportCell c{};
		c.deltaY = 0;
		c.flags = static_cast<uint16_t>(worldgen::SupportCell::kValid | flags);
		return c;
	};
	CHECK(makeCell(worldgen::SupportCell::kDrySoil).compatibleWith(worldgen::SupportPolicy::DrySoil),
		  "SupportCell matches DrySoil when dry");
	CHECK(makeCell(worldgen::SupportCell::kDrySoil).compatibleWith(worldgen::SupportPolicy::FungalGround),
		  "SupportCell matches FungalGround when dry");
	CHECK(makeCell(worldgen::SupportCell::kOasisSand).compatibleWith(worldgen::SupportPolicy::OasisSand),
		  "SupportCell matches OasisSand when dry");
	CHECK(makeCell(worldgen::SupportCell::kShallowBed).compatibleWith(worldgen::SupportPolicy::ShallowWater),
		  "SupportCell matches ShallowWater when non-river");
	CHECK(!makeCell(worldgen::SupportCell::kShallowBed | worldgen::SupportCell::kTouchesRiver)
			   .compatibleWith(worldgen::SupportPolicy::ShallowWater),
		  "SupportCell rejects ShallowWater when touching river");
	CHECK(makeCell(worldgen::SupportCell::kAridSand).compatibleWith(worldgen::SupportPolicy::AridSand),
		  "SupportCell matches AridSand when dry");
	CHECK(!makeCell(worldgen::SupportCell::kAridSand | worldgen::SupportCell::kSubmerged)
			   .compatibleWith(worldgen::SupportPolicy::AridSand),
		  "SupportCell rejects AridSand when submerged");
	CHECK(makeCell(worldgen::SupportCell::kGlacialIce).compatibleWith(worldgen::SupportPolicy::GlacialIce),
		  "SupportCell matches GlacialIce when dry");
	CHECK(makeCell(worldgen::SupportCell::kSubmerged | worldgen::SupportCell::kSubmergedBed)
			  .compatibleWith(worldgen::SupportPolicy::SubmergedBed),
		  "SupportCell matches SubmergedBed when submerged");
	CHECK(!makeCell(worldgen::SupportCell::kSubmergedBed)
			   .compatibleWith(worldgen::SupportPolicy::SubmergedBed),
		  "SupportCell rejects SubmergedBed when not submerged");
	CHECK(makeCell(worldgen::SupportCell::kRockyGround).compatibleWith(worldgen::SupportPolicy::RockyGround),
		  "SupportCell matches RockyGround when dry");

	// 4. Ground-prop species parity for BIOME_OASIS (palm -> jungle) and BIOME_SNOWY_TUNDRA (spruce).
	for (uint32_t h : {0u, 1u, 7u, 19u})
	{
		CHECK(worldgen::groundPropLeafForBiome(BIOME_OASIS, h) == TextureType::JUNGLE_LEAVES,
			  "BIOME_OASIS ground props use JUNGLE_LEAVES matching palm trees");
		CHECK(worldgen::groundPropLogForBiome(BIOME_OASIS, h) == TextureType::JUNGLE_LOG,
			  "BIOME_OASIS ground props use JUNGLE_LOG matching palm trees");
		CHECK(worldgen::groundPropLeafForBiome(BIOME_SNOWY_TUNDRA, h) == TextureType::SPRUCE_LEAVES,
			  "BIOME_SNOWY_TUNDRA ground props use SPRUCE_LEAVES matching spruce trees");
		CHECK(worldgen::groundPropLogForBiome(BIOME_SNOWY_TUNDRA, h) == TextureType::SPRUCE_LOG,
			  "BIOME_SNOWY_TUNDRA ground props use SPRUCE_LOG matching spruce trees");
	}

	// 5. sampleSurfaceBlock() shoreline +2 wet-bank rule vs dry surface at waterLevel + 3.
	TerrainGenerator::SurfaceContext ctx{};
	ctx.biome = BIOME_PLAINS;
	ctx.surfaceBiome = BIOME_PLAINS;
	ctx.temperature = 0.0f;
	ctx.humidity = 0.0f;
	ctx.slope = 0.0f;
	ctx.waterLevel = 64;
	ctx.effectiveWaterLevel = 64;
	ctx.sediment = false;
	ctx.geology = geo;

	ctx.postErosionHeight = 65; // waterLevel + 1 (wet-bank band)
	const TextureType bankPlus1 = gen.sampleSurfaceBlock(0, 0, ctx);
	ctx.postErosionHeight = 66; // waterLevel + 2 (wet-bank band)
	const TextureType bankPlus2 = gen.sampleSurfaceBlock(0, 0, ctx);
	ctx.postErosionHeight = 67; // waterLevel + 3 (dry surface)
	const TextureType dryPlus3 = gen.sampleSurfaceBlock(0, 0, ctx);
	CHECK(bankPlus1 != TextureType::GRASS_TOP && bankPlus2 != TextureType::GRASS_TOP,
		  "sampleSurfaceBlock applies wet-bank/riparian substrate at waterLevel + 1 and + 2");
	CHECK(dryPlus3 == TextureType::GRASS_TOP,
		  "sampleSurfaceBlock returns dry biome surfaceBlock at waterLevel + 3");
}

int main(int argc, char **argv)
{
	if (argc > 1 && std::strcmp(argv[1], "--landmark-check") == 0)
	{
		testRegionalLandmarks();
		return testmain::exitCode();
	}
	if (argc > 1 && std::strcmp(argv[1], "--landmark-audit") == 0) return landmarkSurvey(true);
	if (argc > 1 && std::strcmp(argv[1], "--landmark-perf") == 0) return landmarkSurvey(false);
	if (argc > 1 && std::strcmp(argv[1], "--landmarks") == 0)
	{
		for (int seed : {1337, 42, -54321, 202607})
		{
			TerrainGenerator gen(seed);
			for (int z = -16; z < 16; ++z)
				for (int x = -16; x < 16; ++x)
					if (auto p = gen.landmarkAtCell(x, z))
						std::cout << seed << " " << int(p->family) << " " << p->x << " "
								<< p->y << " " << p->z << " " << p->swapped() << "\n";
		}
		return 0;
	}
	// Column records for underground.py in chunk Z/X, local Z/X order.
	if (argc == 4 && std::strcmp(argv[1], "--underground") == 0)
	{
		TerrainGenerator gen(std::stoi(argv[2]));
		std::ofstream out(argv[3], std::ios::binary);
		for (int region = -1; region < 5; ++region)
		{
			int ox = -96, oz = -96;
			if (region >= 0)
			{
				bool found = false;
				for (int z = -8192; z <= 8192 && !found; z += 512)
					for (int x = -8192; x <= 8192; x += 512)
						if (gen.sampleGeology(x, z).weights[region] > 0.8f)
						{
							ox += x;
							oz += z;
							found = true;
							break;
						}
				if (!found) return 1;
			}
			std::cout << region << " " << ox << " " << oz << '\n';
			for (int cz = oz; cz < oz + 192; cz += 16)
				for (int cx = ox; cx < ox + 192; cx += 16)
				{
					const auto data = gen.generateChunk(cx, cz);
					for (int z = 0; z < 16; ++z)
						for (int x = 0; x < 16; ++x)
						{
							out.put(char(data.heightMap[z * 16 + x]));
							out.put(char(gen.sampleGeology(cx + x, cz + z).dominant));
							for (int y = 0; y < 256; ++y)
							{
								const auto t = TextureType(data.voxels[voxelIndex(x, y, z)].type);
								out.put(char(t == AIR ? 1 : t == WATER ? 2 : t == LAVA ? 3 :
											 oreGroup(t) < 0 ? 0 : 4 + oreGroup(t)));
							}
						}
				}
		}
		return out.flush() ? 0 : 1;
	}
	// Large-scale multi-period underground slices + Z=0 cross-section (streaming row-by-row).
	if ((argc == 4 || argc == 5) && std::strcmp(argv[1], "--underground-large") == 0)
	{
		TerrainGenerator gen(std::stoi(argv[2]));
		std::ofstream out(argv[3], std::ios::binary);
		const int size = (argc == 5) ? std::max(192, (std::stoi(argv[4]) / 16) * 16) : 1024;
		const int ox = -(size / 2 / 16) * 16;
		const int oz = ox;
		constexpr uint32_t ySlices[4] = {20, 28, 36, 48};
		constexpr uint32_t crossH = 80;
		const uint32_t crossZ = static_cast<uint32_t>(-oz);
		auto encodeVox = [](TextureType t) -> uint8_t {
			if (t == AIR) return 1;
			if (t == WATER) return 2;
			if (t == LAVA) return 3;
			const int og = oreGroup(t);
			return static_cast<uint8_t>(og < 0 ? 0 : 4 + og);
		};
		auto writeU32 = [&](uint32_t v) {
			out.write(reinterpret_cast<const char *>(&v), sizeof(v));
		};
		out.write("FTUL", 4);
		writeU32(static_cast<uint32_t>(size));
		for (uint32_t ys : ySlices) writeU32(ys);
		writeU32(crossZ);
		writeU32(crossH);

		TargetBuffers buf;
		std::vector<uint8_t> strip(static_cast<size_t>(16) * size * 8);
		std::vector<uint8_t> cross(static_cast<size_t>(size) * crossH, 0);
		for (int cz = oz; cz < oz + size; cz += 16)
		{
			std::fill(strip.begin(), strip.end(), uint8_t{0});
			for (int cx = ox; cx < ox + size; cx += 16)
			{
				gen.generateChunkInto(cx, cz, buf.target());
				const int bx = cx - ox;
				for (int z = 0; z < 16; ++z)
				{
					const int wz = cz + z;
					for (int x = 0; x < 16; ++x)
					{
						const int wx = cx + x;
						const size_t colBase = (static_cast<size_t>(z) * size + (bx + x)) * 8;
						const int hm = std::clamp(buf.heightMap[z * 16 + x], 0, 255);
						strip[colBase + 0] = static_cast<uint8_t>(hm);
						strip[colBase + 1] = static_cast<uint8_t>(gen.sampleGeology(wx, wz).dominant);
						for (int k = 0; k < 4; ++k)
							strip[colBase + 2 + k] = encodeVox(static_cast<TextureType>(
								buf.voxels[voxelIndex(x, static_cast<int>(ySlices[k]), z)].type));
						int voidCount = 0;
						int run = 0, maxRun = 0;
						for (int y = 12; y <= 60; ++y)
						{
							const auto t = static_cast<TextureType>(buf.voxels[voxelIndex(x, y, z)].type);
							if (t == AIR)
							{
								if (y < 48) ++voidCount;
								++run;
								maxRun = std::max(maxRun, run);
							}
							else
							{
								run = 0;
							}
						}
						strip[colBase + 6] = static_cast<uint8_t>(std::min(255, voidCount));
						strip[colBase + 7] = static_cast<uint8_t>(std::min(255, maxRun));
						if (wz == 0)
						{
							for (uint32_t y = 0; y < crossH; ++y)
								cross[static_cast<size_t>(bx + x) * crossH + y] = encodeVox(
									static_cast<TextureType>(buf.voxels[voxelIndex(x, static_cast<int>(y), z)].type));
						}
					}
				}
			}
			out.write(reinterpret_cast<const char *>(strip.data()), static_cast<std::streamsize>(strip.size()));
		}
		out.write(reinterpret_cast<const char *>(cross.data()), static_cast<std::streamsize>(cross.size()));
		return out.flush() ? 0 : 1;
	}
	// Cover-controlled dry-land province windows across seeds 1337, 42, 863251.
	if (argc == 3 && std::strcmp(argv[1], "--underground-provinces") == 0)
	{
		std::ofstream out(argv[2], std::ios::binary);
		TargetBuffers buf;
		for (int seed : {1337, 42, 863251})
		{
			TerrainGenerator gen(seed);
			for (int region = 0; region < 5; ++region)
			{
				int ox = -96, oz = -96;
				bool found = false;
				for (int minH : {66, 62, 56})
				{
					for (int z = -8192; z <= 8192 && !found; z += 128)
						for (int x = -8192; x <= 8192; x += 128)
						{
							if (gen.sampleGeology(x, z).weights[region] <= 0.8f)
								continue;
							const int hC = gen.getTerrainSample(x, z).postErosionHeight;
							if (hC < minH + 4) continue;
							const int h0 = gen.getTerrainSample(x - 72, z - 72).postErosionHeight;
							const int h1 = gen.getTerrainSample(x + 72, z - 72).postErosionHeight;
							const int h2 = gen.getTerrainSample(x - 72, z + 72).postErosionHeight;
							const int h3 = gen.getTerrainSample(x + 72, z + 72).postErosionHeight;
							if (std::min({h0, h1, h2, h3}) >= minH)
							{
								ox = ((x / 16 - int(x % 16 < 0)) * 16) - 96;
								oz = ((z / 16 - int(z % 16 < 0)) * 16) - 96;
								found = true;
								break;
							}
						}
					if (found) break;
				}
				if (!found) return 1;
				std::cout << seed << " " << region << " " << ox << " " << oz << '\n';
				for (int cz = oz; cz < oz + 192; cz += 16)
					for (int cx = ox; cx < ox + 192; cx += 16)
					{
						gen.generateChunkInto(cx, cz, buf.target());
						for (int z = 0; z < 16; ++z)
							for (int x = 0; x < 16; ++x)
							{
								out.put(char(buf.heightMap[z * 16 + x]));
								out.put(char(gen.sampleGeology(cx + x, cz + z).dominant));
								for (int y = 0; y < 256; ++y)
								{
									const auto t = TextureType(buf.voxels[voxelIndex(x, y, z)].type);
									out.put(char(t == AIR ? 1 : t == WATER ? 2 : t == LAVA ? 3 :
												 oreGroup(t) < 0 ? 0 : 4 + oreGroup(t)));
								}
							}
					}
			}
		}
		return out.flush() ? 0 : 1;
	}
    if (argc > 1 && std::strcmp(argv[1], "--atlas") == 0) return exportTerrainAtlas(argc, argv);
	if (argc > 1 && std::strcmp(argv[1], "--analyze") == 0)
		return worldgen_analyzer::runAnalyzeCli(argc, argv);
	if (argc > 1 && std::strcmp(argv[1], "--analyze-perf") == 0)
		return worldgen_analyzer::runAnalyzePerfCli(argc, argv);
	if (argc > 1 && std::strcmp(argv[1], "--histogram") == 0)
		return runHistogram(argc, argv);
	if (argc > 1 && std::strcmp(argv[1], "--height-histogram") == 0)
		return runHeightHistogram(argc, argv);
	if (argc > 1 && (std::strcmp(argv[1], "--profile") == 0 ||
					 std::strcmp(argv[1], "--lake-parity") == 0))
		return runTerrainProfile(argc, argv);
	if (argc > 1 && std::strcmp(argv[1], "--gen-perf") == 0)
		return runGenPerf(argc, argv);
	if (argc > 1 && std::strcmp(argv[1], "--world-stats") == 0)
		return runWorldStats(argc, argv);

	// Issue #81: must stay the first test — it exercises the concurrent
	// FIRST access to getBiomeConfig() before any TerrainGenerator exists.
	testBiomeConfigConcurrentInit();
	testRegionalLandmarks();
	testDeterminismSameSeed();
	testDifferentSeedsDiffer();
	testConcurrentAndMultiSeedDeterminism();
	testUndergroundNetwork();
	testWalkabilityFixtures();
	testOreReachValidation();
	testTrilinearReconstruction();
	testMultiChunkOreVeins();
	testGalleryCellBoundaries();
	testGenerateChunkIntoTarget();
	testTerrainProfilingDoesNotChangeOutput();
	testBorderConsistency();
	testSteepDivide();
	testBorderTrunks();
	testRiverChannels();
	testReachConnectivity();
	testSealedBedsAndCaveLakes();
	testBiomeRegistry();
	testBiomeQueryConsistency();
	testWorldToVoxelColumnConvention();
	testBiomeRegionGridMapping();
	testBiomeRegionGridParity();
	testBiomeRegionCancellationAndStats();
	testBiomeRegionDeterminism();
	testBiomeRegionDenseTiledEquivalence();
	testBiomeRegionScratchRetention();
	testLandmarkScratchAccounting();
	testBiomeRegionExtremeGridGuard();
	testBiomeMapGridMatchesPointQueries();
	testBiomeRegionMultiStepAndZoomConsistency();
	testBiomeRegionSparseDiamondBitExactness();
	testPhase3BiomePresence();
	testPhase3FeatureBlocks();
	testOasisPonds();
	testPhase5AquaticPolish();
	testPhase4Underground();
	testRegionalGeologyVoxelContinuity();
	testForestCompositionAndVegetationContract();
	testWorldInvariants();
	testWorldgenCorrectness484();

	if (testmain::fails != 0)
	{
		std::cerr << testmain::fails << " check(s) failed\n";
		return 1;
	}
	std::cout << "PASS: terrain determinism + border consistency + world invariants\n";
	return 0;
}
