// CPU-only unit tests for the multi-scale Worldgen Analyzer (issue #339, Epic #338 Phase A).
// Verifies:
// - Historical v3 non-regression against base commit 07c60634fbabd1b53c72835c097dee840271ac2f (P2-05)
// - Canonical batch terrain sampling parity, cancellation, and scratch retention
// - CLI/config validation, minimum grid dimensions, and extreme coordinate guards (P2-06)
// - Nearest-rank quantiles across N=0,1,2,5,20,100 + extreme outliers (P2-03)
// - Active hydrology flow saturation populations (P2-04)
// - Synthetic rasterized hydrology connectivity (continuous, broken, non-monotonic) (P3-01)
// - Deterministic PNG/JSON/CSV outputs, longest chain, voxel audit denominators, and perf schema (P2-02, P3-03, P3-05)

#include "WorldgenAnalyzer.hpp"
#include "TestMain.hpp"

#include <Chunk/BiomeRegionGrid.hpp>
#include <Chunk/Drainage.hpp>
#include <Chunk/TerrainGenerator.hpp>

#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <string>
#include <vector>

namespace
{

struct CanonicalFnv64
{
	uint64_t h = 14695981039346656037ull;
	void u8(uint8_t v)
	{
		h ^= v;
		h *= 1099511628211ull;
	}
	void u32(uint32_t v)
	{
		u8(static_cast<uint8_t>(v & 0xFFu));
		u8(static_cast<uint8_t>((v >> 8) & 0xFFu));
		u8(static_cast<uint8_t>((v >> 16) & 0xFFu));
		u8(static_cast<uint8_t>((v >> 24) & 0xFFu));
	}
	void i32(int32_t v) { u32(static_cast<uint32_t>(v)); }
	void f32(float v)
	{
		if (v == 0.0f) v = 0.0f;
		u32(std::bit_cast<uint32_t>(v));
	}
};

struct AnchorHashes
{
	uint64_t chunkHash{0};
	uint64_t sampleHash{0};
	uint64_t drainageHash{0};
};

AnchorHashes computeAnchorHashes(TerrainGenerator &gen, int cx, int cz)
{
	const ChunkData c = gen.generateChunk(cx, cz);
	CanonicalFnv64 ch;
	for (const auto &v : c.voxels) ch.u8(v.type);
	for (uint8_t b : c.borderVoxels) ch.u8(b);
	for (int h : c.heightMap) ch.i32(h);
	for (BiomeType b : c.biomes) ch.u8(static_cast<uint8_t>(b));
	for (uint32_t col : c.grassColors) ch.u32(col);
	for (uint32_t col : c.foliageColors) ch.u32(col);

	CanonicalFnv64 sh;
	for (const auto &[ox, oz] : std::array<std::pair<int, int>, 4>{{{0, 0}, {7, 7}, {15, 0}, {0, 15}}})
	{
		const auto s = gen.getTerrainSample(cx + ox, cz + oz);
		CHECK(s.regionId == 0 && s.geologyId == 0 && s.featureMask == 0,
			  "v3 reserved v4 layer slots remain zero");
		sh.i32(s.postErosionHeight);
		sh.u8(static_cast<uint8_t>(s.biome));
		sh.f32(s.continentality);
		sh.f32(s.erosion);
		sh.f32(s.weirdness);
		sh.f32(s.temperature);
		sh.f32(s.humidity);
		sh.i32(s.waterLevel);
		for (float w : s.reliefWeights) sh.f32(w);
	}

	CanonicalFnv64 dh;
	const int dcx = worldgen::drainageCell(cx);
	const int dcz = worldgen::drainageCell(cz);
	for (int dz = -1; dz <= 1; ++dz)
	{
		for (int dx = -1; dx <= 1; ++dx)
		{
			const auto n = gen.drainageNode(dcx + dx, dcz + dz);
			dh.i32(n.x); dh.i32(n.z); dh.i32(n.elevation); dh.i32(n.level);
			dh.i32(n.rank); dh.i32(n.dx); dh.i32(n.dz); dh.i32(n.flow);
			dh.u32(n.hash);
		}
	}
	return {ch.h, sh.h, dh.h};
}

bool sameTerrainSample(const TerrainGenerator::TerrainSample &a,
					   const TerrainGenerator::TerrainSample &b)
{
	return a.postErosionHeight == b.postErosionHeight &&
		   a.biome == b.biome &&
		   a.continentality == b.continentality &&
		   a.erosion == b.erosion &&
		   a.weirdness == b.weirdness &&
		   a.temperature == b.temperature &&
		   a.humidity == b.humidity &&
		   a.waterLevel == b.waterLevel &&
		   a.reliefWeights == b.reliefWeights &&
		   a.regionId == b.regionId &&
		   a.geologyId == b.geologyId &&
		   a.featureMask == b.featureMask;
}

// ---------------------------------------------------------------------------
// P2-05: True non-regression against unmodified v3 base commit
//        07c60634fbabd1b53c72835c097dee840271ac2f.
//
// Compiler/architecture reproducibility note:
// These golden hashes serialize raw IEEE-754 float32 bits of FastNoise2/relief
// outputs and were captured on MSVC x64 Release (/O2, FastNoise2 AVX2/SSE).
// Cross-compiler FMA contraction (-ffp-contract=fast on GCC/Clang) or Debug
// builds can differ by 1 ULP in raw float bits; therefore the exact bit-level
// comparison against the 07c60634 MSVC x64 Release corpus is asserted strictly
// on MSVC x64 Release without relaxing tolerances, while cache-reset, reverse
// order, cross-seed interleaving, reserved-zero, and kGeneratorVersion==3
// invariants are enforced unconditionally on every compiler and architecture.
// ---------------------------------------------------------------------------
void testHistoricalV3NonRegression()
{
	CHECK(TerrainGenerator::kGeneratorVersion == 3,
		  "diagnostic-only Phase A keeps generator version at 3");

	struct ReferenceAnchor
	{
		int seed, cx, cz;
		const char *label;
		uint64_t expectedChunkHash;
		uint64_t expectedSampleHash;
		uint64_t expectedDrainageHash;
	};

	// Captured directly from unmodified commit 07c60634fbabd1b53c72835c097dee840271ac2f
	// in an isolated git worktree (MSVC 14.52 x64 Release).
	constexpr ReferenceAnchor kCorpus[] = {
		{1337, 0, 0, "s1337_origin", 0xaa988d0bb01f0200ull, 0x94f651f8813e8384ull, 0x7f61c5d501a95387ull},
		{1337, 288, -32, "s1337_mountains", 0x93d6f3f83507d366ull, 0xc057e234e3332230ull, 0x40b34acce5a39b02ull},
		{1337, 464, -224, "s1337_river_steps", 0x3c9488814a6f0314ull, 0xd2d8a21d544ee8f2ull, 0xfa744930697b2e12ull},
		{1337, -2208, -1600, "s1337_river_mouth", 0x43e7d1e80903a747ull, 0x7069cdaca4d57a28ull, 0x03a62158d544b62full},
		{42, 384, 560, "s42_badlands", 0x1ee274adb539a456ull, 0xe13aa42e2a869bf2ull, 0x2a4da7da02cd84d9ull},
		{42, 0, 0, "s42_forest", 0x5f70915216f2e97aull, 0xce5c1244a99176d5ull, 0x3555412fbb8e9803ull},
		{863251, -3072, 2048, "s863251_coast_highland", 0x3fd534cbc8dfae3bull, 0x5889727e0dc316a2ull, 0x64a58468a30b386aull},
		{-54321, -160, 320, "sneg54321_neg_seed", 0x7c88d7892c386649ull, 0x48b3d6f427963be0ull, 0x3e7801f9835e1840ull},
	};

	std::array<AnchorHashes, std::size(kCorpus)> forward{};
	for (size_t i = 0; i < std::size(kCorpus); ++i)
	{
		const auto &a = kCorpus[i];
		TerrainGenerator gen(a.seed);
		forward[i] = computeAnchorHashes(gen, a.cx, a.cz);
#if defined(_MSC_VER) && defined(_M_X64) && defined(NDEBUG)
		CHECK(forward[i].chunkHash == a.expectedChunkHash,
			  "chunk fingerprint matches base commit 07c60634: " << a.label);
		CHECK(forward[i].sampleHash == a.expectedSampleHash,
			  "TerrainSample fingerprint matches base commit 07c60634: " << a.label);
		CHECK(forward[i].drainageHash == a.expectedDrainageHash,
			  "DrainageNode fingerprint matches base commit 07c60634: " << a.label);
#endif
	}

	// Reverse order + cache resets + cross-seed interleaving on the same thread.
	TerrainGenerator::resetDiagnosticCaches();
	for (size_t rev = std::size(kCorpus); rev-- > 0;)
	{
		const auto &a = kCorpus[rev];
		// Interleave a different seed on the same thread before re-evaluating.
		TerrainGenerator noiseGen(a.seed ^ 0x5A5A);
		(void)noiseGen.getTerrainSample(a.cx + 123, a.cz - 77);
		if ((rev & 1u) == 0u)
			TerrainGenerator::resetDiagnosticCaches();

		TerrainGenerator gen(a.seed);
		const AnchorHashes again = computeAnchorHashes(gen, a.cx, a.cz);
		CHECK(again.chunkHash == forward[rev].chunkHash &&
				  again.sampleHash == forward[rev].sampleHash &&
				  again.drainageHash == forward[rev].drainageHash,
			  "order, cache-reset, and cross-seed interleaving invariance: " << a.label);
	}
}

void testCanonicalBatchSampleParity()
{
	TerrainGenerator gen(1337);
	struct Case
	{
		float cx, cz, step;
		int w, h;
	};
	constexpr Case kCases[] = {
		{0.0f, 0.0f, 1.0f, 32, 32},
		{-120.5f, 44.25f, 4.0f, 24, 24},
		{0.0f, 0.0f, 32.0f, 24, 24},
		{-2204.0f, -1594.0f, 1.0f, 17, 19}
	};

	for (const auto &c : kCases)
	{
		const BiomeRegionGrid grid = makeBiomeRegionGrid(c.cx, c.cz, c.step, c.w, c.h);
		std::vector<TerrainGenerator::TerrainSample> samples;
		std::vector<BiomeType> biomes;
		TerrainGenerator::BiomeRegionStats sampleStats{};
		TerrainGenerator::BiomeRegionStats biomeStats{};

		CHECK(gen.getTerrainSampleRegion(grid, samples, nullptr, {}, &sampleStats),
			  "getTerrainSampleRegion succeeds");
		CHECK(gen.getBiomeRegion(grid, biomes, nullptr, {}, &biomeStats),
			  "getBiomeRegion succeeds");
		CHECK(samples.size() == biomes.size(), "sample and biome region sizes match");
		CHECK(sampleStats.denseTiles == biomeStats.denseTiles &&
				  sampleStats.fallbackPixels == biomeStats.fallbackPixels,
			  "sample and biome region use identical dense/tiled execution");

		for (int z = 0; z < c.h; ++z)
		{
			for (int x = 0; x < c.w; ++x)
			{
				const size_t idx = static_cast<size_t>(z * c.w + x);
				const glm::ivec2 col = grid.columnAt(x, z);
				const auto exact = gen.getTerrainSample(col.x, col.y);
				CHECK(sameTerrainSample(samples[idx], exact),
					  "batch TerrainSample matches point getTerrainSample bit-for-bit");
				CHECK(samples[idx].biome == biomes[idx],
					  "batch TerrainSample biome matches getBiomeRegion");
			}
		}
	}

	{
		TerrainGenerator::BiomeRegionScratch scratch;
		const BiomeRegionGrid grid = makeBiomeRegionGrid(0.0f, 0.0f, 10.0f, 64, 64);
		std::vector<TerrainGenerator::TerrainSample> samples;
		int polls = 0;
		const bool ok = gen.getTerrainSampleRegion(
			grid, samples, &scratch, [&polls]() { return ++polls == 2; });
		CHECK(!ok, "cancelled getTerrainSampleRegion returns false");
		CHECK(samples.empty(), "cancelled getTerrainSampleRegion clears output");
		CHECK(scratch.temperature.capacity() <= TerrainGenerator::kMaxTileDensePoints,
			  "cancelled getTerrainSampleRegion respects scratch retention bound");
	}
}

// ---------------------------------------------------------------------------
// P2-03: Nearest-rank quantile synthetic verification (N = 0, 1, 2, 5, 20, 100 + outlier)
// ---------------------------------------------------------------------------
void testNearestRankQuantiles()
{
	// N = 0
	{
		const auto q = worldgen_analyzer::computeQuantiles({});
		CHECK(q.count == 0 && q.min == 0.0 && q.max == 0.0, "empty quantiles are zeroed");
	}
	// N = 1
	{
		const auto q = worldgen_analyzer::computeQuantiles({42.0});
		CHECK(q.count == 1 && q.min == 42.0 && q.p50 == 42.0 && q.p95 == 42.0 && q.p99 == 42.0 && q.max == 42.0,
			  "single-sample quantiles equal the sample");
	}
	// N = 2
	{
		const auto q = worldgen_analyzer::computeQuantiles({10.0, 20.0});
		CHECK(q.count == 2 && q.p50 == 10.0 && q.p95 == 20.0 && q.p99 == 20.0,
			  "2-sample nearest-rank captures upper sample at p95/p99");
	}
	// N = 5 with extreme outlier
	{
		const auto q = worldgen_analyzer::computeQuantiles({1.0, 2.0, 3.0, 4.0, 1000.0});
		CHECK(q.count == 5 && q.p50 == 3.0 && q.p95 == 1000.0 && q.p99 == 1000.0 && q.max == 1000.0,
			  "5-sample nearest-rank does not underestimate extreme outlier at p95/p99");
	}
	// N = 20 (1..20)
	{
		std::vector<double> v(20);
		for (size_t i = 0; i < 20; ++i) v[i] = static_cast<double>(i + 1);
		const auto q = worldgen_analyzer::computeQuantiles(v);
		CHECK(q.count == 20 && q.p50 == 10.0 && q.p95 == 19.0 && q.p99 == 20.0,
			  "20-sample nearest-rank: p50=10, p95=19, p99=20");
	}
	// N = 100 (1..100)
	{
		std::vector<double> v(100);
		for (size_t i = 0; i < 100; ++i) v[i] = static_cast<double>(i + 1);
		const auto q = worldgen_analyzer::computeQuantiles(v);
		CHECK(q.count == 100 && q.p05 == 5.0 && q.p50 == 50.0 && q.p90 == 90.0 && q.p95 == 95.0 && q.p99 == 99.0,
			  "100-sample nearest-rank matches exact 1-based ranks");
	}
}

// ---------------------------------------------------------------------------
// P2-04: Synthetic active flow saturation tests
// ---------------------------------------------------------------------------
void testActiveFlowSaturation()
{
	// Empty active population -> undefined.
	{
		const std::array<size_t, 7> empty{};
		const auto s = worldgen_analyzer::computeActiveFlowSaturation(empty, 6);
		CHECK(!s.defined && s.activeNodes == 0 && s.activeSaturatedNodes == 0,
			  "0 active nodes -> saturation undefined");
	}
	// Partial saturation: 2/10 = 20%.
	{
		const std::array<size_t, 7> hist{0, 3, 2, 1, 1, 1, 2};
		const auto s = worldgen_analyzer::computeActiveFlowSaturation(hist, 6);
		CHECK(s.defined && s.activeNodes == 10 && s.activeSaturatedNodes == 2 &&
				  std::abs(s.activeSaturationPct - 20.0) < 1e-6,
			  "2/10 active saturated nodes = 20%");
	}
	// Full saturation: 5/5 = 100%.
	{
		const std::array<size_t, 7> hist{0, 0, 0, 0, 0, 0, 5};
		const auto s = worldgen_analyzer::computeActiveFlowSaturation(hist, 6);
		CHECK(s.defined && s.activeNodes == 5 && s.activeSaturatedNodes == 5 &&
				  std::abs(s.activeSaturationPct - 100.0) < 1e-6,
			  "5/5 active saturated nodes = 100%");
	}
}

// ---------------------------------------------------------------------------
// P3-01: Synthetic rasterized hydrology link connectivity tests
// ---------------------------------------------------------------------------
void testSyntheticRasterConnectivity()
{
	constexpr int W = 9, H = 9;
	// 1. Continuous monotonically descending path from (1,4) level 70 -> (7,4) level 66.
	{
		std::vector<int> wl(W * H, 0);
		wl[4 * W + 1] = 70; wl[4 * W + 2] = 70; wl[4 * W + 3] = 68;
		wl[4 * W + 4] = 68; wl[4 * W + 5] = 67; wl[4 * W + 6] = 66; wl[4 * W + 7] = 66;
		CHECK(worldgen_analyzer::checkRasterLinkConnectivity(wl, W, H, 1, 4, 7, 4, 66),
			  "continuous descending path is connected");
	}
	// 2. Broken path (dry gap at x=4).
	{
		std::vector<int> wl(W * H, 0);
		wl[4 * W + 1] = 70; wl[4 * W + 2] = 70; wl[4 * W + 3] = 68;
		wl[4 * W + 4] = 0; // dry gap
		wl[4 * W + 5] = 67; wl[4 * W + 6] = 66; wl[4 * W + 7] = 66;
		CHECK(!worldgen_analyzer::checkRasterLinkConnectivity(wl, W, H, 1, 4, 7, 4, 66),
			  "broken dry gap is detected as disconnected");
	}
	// 3. Non-monotonic path (uphill barrier at x=4: 68 -> 71 -> 67).
	{
		std::vector<int> wl(W * H, 0);
		wl[4 * W + 1] = 70; wl[4 * W + 2] = 70; wl[4 * W + 3] = 68;
		wl[4 * W + 4] = 71; // uphill barrier > curLvl (68)
		wl[4 * W + 5] = 67; wl[4 * W + 6] = 66; wl[4 * W + 7] = 66;
		CHECK(!worldgen_analyzer::checkRasterLinkConnectivity(wl, W, H, 1, 4, 7, 4, 66),
			  "non-monotonic uphill barrier is detected as disconnected");
	}
}

// ---------------------------------------------------------------------------
// P2-06: CLI / numeric bounds & minimum allowed grid dimensions
// ---------------------------------------------------------------------------
void testConfigBoundsAndMinimalGrid()
{
	std::string err;
	// Minimum allowed 4x4 grid must succeed cleanly without std::clamp UB,
	// marking local relief & prominence unavailable.
	{
		worldgen_analyzer::AnalyzerConfig cfg{};
		cfg.seed = 1337;
		cfg.width = 4;
		cfg.height = 4;
		cfg.step = 1;
		cfg.writeMaps = false;
		cfg.writeReport = false;
		worldgen_analyzer::AnalyzerReport rep{};
		CHECK(worldgen_analyzer::runAnalysis(cfg, rep, err),
			  "minimum 4x4 grid succeeds cleanly: " << err);
		CHECK(!rep.relief.localReliefAvailable && !rep.relief.prominenceAvailable,
			  "4x4 grid marks local relief and prominence unavailable");
		CHECK(rep.hydrology.rasterLinkConnectivityStatus ==
				  worldgen_analyzer::ConnectivityStatus::NoEligibleLinks,
			  "4x4 grid reports no_eligible_links rather than failure");
	}

	// Invalid configs rejected cleanly.
	{
		worldgen_analyzer::AnalyzerConfig bad{};
		bad.width = 3; bad.height = 3;
		CHECK(!worldgen_analyzer::validateAnalyzerConfig(bad, err), "width=3 rejected");

		bad = {};
		bad.step = 0;
		CHECK(!worldgen_analyzer::validateAnalyzerConfig(bad, err), "step=0 rejected");

		bad = {};
		bad.centerX = 20000000;
		CHECK(!worldgen_analyzer::validateAnalyzerConfig(bad, err), "extreme centerX rejected");

		bad = {};
		bad.centerZ = -20000000;
		CHECK(!worldgen_analyzer::validateAnalyzerConfig(bad, err), "extreme negative centerZ rejected");

		bad = {};
		bad.centerX = 7999000;
		bad.width = 256;
		bad.step = 64;
		CHECK(!worldgen_analyzer::validateAnalyzerConfig(bad, err), "window crossing safe limit rejected");

		bad = {};
		bad.chunkGrid = 100;
		CHECK(!worldgen_analyzer::validateAnalyzerConfig(bad, err), "chunkGrid=100 rejected");
	}

	// Invalid perf configs rejected cleanly.
	{
		worldgen_analyzer::PerfBenchmarkConfig pbad{};
		pbad.chunkGrid = 1;
		CHECK(!worldgen_analyzer::validatePerfConfig(pbad, err), "perf chunkGrid=1 rejected");

		pbad = {};
		pbad.mapIterations = 0;
		CHECK(!worldgen_analyzer::validatePerfConfig(pbad, err), "perf mapIterations=0 rejected");

		pbad = {};
		pbad.mapSize = 8;
		CHECK(!worldgen_analyzer::validatePerfConfig(pbad, err), "perf mapSize=8 rejected");

		pbad = {};
		pbad.pointSamples = 50000;
		CHECK(!worldgen_analyzer::validatePerfConfig(pbad, err), "perf pointSamples=50000 rejected");
	}
}

void testConnectedComponentsBoundaryCensoring()
{
	constexpr int W = 8, H = 8, kStep = 4;
	std::vector<uint8_t> labels(static_cast<size_t>(W) * H, 0);
	labels[0 * W + 0] = 1;
	labels[0 * W + 1] = 1;
	labels[2 * W + 2] = 1;
	labels[2 * W + 3] = 1;
	labels[3 * W + 2] = 1;
	labels[3 * W + 3] = 1;
	labels[5 * W + 5] = 1;

	const auto summary = worldgen_analyzer::computeLabelComponents(labels, W, H, kStep, 1);
	CHECK(summary.totalComponents == 3, "3 total components detected");
	CHECK(summary.interiorComponents == 2, "2 uncensored interior components detected");
	CHECK(summary.boundaryComponents == 1, "1 boundary-censored component detected");
	CHECK(summary.singleSampleInteriorComponents == 1, "1 single-sample interior speck detected");
	CHECK(summary.interiorAreaMin == 16, "interior min area = 1 * 4^2 = 16");
	CHECK(summary.interiorAreaMax == 64, "interior max area = 4 * 4^2 = 64");
	CHECK(summary.allMaxArea == 64, "largest component overall = 64");
}

void testAnalyzerEndToEndDeterminismAndOutputs()
{
	namespace fs = std::filesystem;
	const fs::path tmpDir = fs::temp_directory_path() / "ft_vox_test_worldgen_analyzer";
	std::error_code ec;
	fs::remove_all(tmpDir, ec);

	worldgen_analyzer::AnalyzerConfig cfg{};
	cfg.seed = 1337;
	cfg.centerX = 464;
	cfg.centerZ = -224;
	cfg.width = 48;
	cfg.height = 48;
	cfg.step = 1;
	cfg.presetName = "local";
	cfg.outDir = (tmpDir / "run1").string();
	cfg.writeCsv = true;
	cfg.writeMaps = true;
	cfg.writeReport = true;
	cfg.chunkGrid = 2;
	cfg.chunkStride = 1;

	worldgen_analyzer::AnalyzerReport r1{}, r2{};
	std::string err;
	CHECK(worldgen_analyzer::runAnalysis(cfg, r1, err), "first analyzer run succeeds: " << err);

	cfg.outDir = (tmpDir / "run2").string();
	CHECK(worldgen_analyzer::runAnalysis(cfg, r2, err), "second analyzer run succeeds: " << err);

	CHECK(r1.generatorVersion == 3, "report records generator version 3");
	CHECK(r1.worldMinX == r2.worldMinX && r1.worldMaxX == r2.worldMaxX &&
			  r1.worldMinZ == r2.worldMinZ && r1.worldMaxZ == r2.worldMaxZ,
		  "report world bounds are deterministic");

	// P2-04 invariant: active flow histogram sums exactly to activeNodes.
	size_t activeHistSum = 0;
	for (size_t c : r1.hydrology.flowHistogramActive) activeHistSum += c;
	CHECK(activeHistSum == r1.hydrology.activeNodes,
		  "flowHistogramActive sums exactly to activeNodes");
	CHECK(r1.hydrology.activeFlowSaturation.activeNodes == r1.hydrology.activeNodes,
		  "activeFlowSaturation denominator matches activeNodes");

	// P3-03 invariant: voxel audit denominators populated.
	CHECK(r1.voxelAudit.enabled && r1.voxelAudit.chunksSampled == 4 &&
			  r1.voxelAudit.heightDeltaColumnsCompared == 16 &&
			  r1.voxelAudit.caveCandidateVoxels > 0,
		  "voxel audit populates explicit denominators");

	// P3-05 invariant: longest chain deterministic.
	CHECK(r1.hydrology.longestChain.present == r2.hydrology.longestChain.present &&
			  r1.hydrology.longestChain.hops == r2.hydrology.longestChain.hops &&
			  r1.hydrology.longestChain.startX == r2.hydrology.longestChain.startX &&
			  r1.hydrology.longestChain.startZ == r2.hydrology.longestChain.startZ,
		  "longest drainage chain is deterministic");

	const char *kFiles[] = {
		"report.json", "summary.md", "samples.csv",
		"height.png", "shaded_relief.png", "continentality.png",
		"climate.png", "biome.png", "relief_profile.png", "drainage.png"};
	constexpr uint8_t kPngSig[8] = {137, 80, 78, 71, 13, 10, 26, 10};

	for (const char *name : kFiles)
	{
		const fs::path p1 = tmpDir / "run1" / name;
		const fs::path p2 = tmpDir / "run2" / name;
		CHECK(fs::exists(p1) && fs::file_size(p1) > 0, "artifact written: " << name);
		CHECK(fs::exists(p2) && fs::file_size(p2) > 0, "second run artifact written: " << name);

		std::ifstream f1(p1, std::ios::binary);
		std::ifstream f2(p2, std::ios::binary);
		std::vector<uint8_t> b1((std::istreambuf_iterator<char>(f1)), {});
		std::vector<uint8_t> b2((std::istreambuf_iterator<char>(f2)), {});
		if (std::string_view(name).ends_with(".png"))
		{
			CHECK(b1.size() > 32 && std::memcmp(b1.data(), kPngSig, 8) == 0,
				  "valid PNG signature: " << name);
			CHECK(b1 == b2, "PNG output is byte-identical across runs: " << name);
		}
		else if (std::string_view(name) == "samples.csv")
		{
			CHECK(b1 == b2, "CSV output is byte-identical across runs");
		}
	}

	// Fast perf profile in unit tests (keeps CTest ~1-2s).
	worldgen_analyzer::PerfBenchmarkConfig pcfg{};
	pcfg.seed = 1337;
	pcfg.chunkGrid = 2;
	pcfg.microChunkSamples = 4;
	pcfg.pointSamples = 20;
	pcfg.mapIterations = 2;
	pcfg.mapSize = 64;
	const auto perf = worldgen_analyzer::runPerfBenchmark(pcfg);
	CHECK(perf.ok && perf.generatorVersion == 3 && !perf.cases.empty(),
		  "fast perf benchmark succeeds and records cases");
	CHECK(perf.drainageCacheBytesPerWorker == TerrainGenerator::drainageCacheBytes(),
		  "perf benchmark reports drainage cache footprint");

	const std::string perfJson = worldgen_analyzer::formatPerfJson(perf);
	CHECK(perfJson.find("\"schema_version\": 2") != std::string::npos &&
			  perfJson.find("\"quantile_method\": \"nearest_rank\"") != std::string::npos &&
			  perfJson.find("micro_chunk_cold") != std::string::npos &&
			  perfJson.find("micro_chunk_warm") != std::string::npos &&
			  perfJson.find("micro_point_getBiomeAt_cold") != std::string::npos &&
			  perfJson.find("stream_chunk_adjacent_pass1_empty_cache") != std::string::npos &&
			  perfJson.find("stream_chunk_dispersed_pass2_reused_cache") != std::string::npos &&
			  perfJson.find("map_biome_256_zoom0.10_tiled_cold") != std::string::npos,
		  "perf JSON includes v2 schema, nearest_rank, micro, streaming, and map cases");

	fs::remove_all(tmpDir, ec);
}

} // namespace

int main()
{
	testHistoricalV3NonRegression();
	testCanonicalBatchSampleParity();
	testNearestRankQuantiles();
	testActiveFlowSaturation();
	testSyntheticRasterConnectivity();
	testConfigBoundsAndMinimalGrid();
	testConnectedComponentsBoundaryCensoring();
	testAnalyzerEndToEndDeterminismAndOutputs();

	if (testmain::fails != 0)
	{
		std::cerr << testmain::fails << " check(s) failed\n";
		return 1;
	}
	std::cout << "PASS: WorldgenAnalyzer v3 non-regression, bounds, quantiles, hydrology, and outputs\n";
	return 0;
}
