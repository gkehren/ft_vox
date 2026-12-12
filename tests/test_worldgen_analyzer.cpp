// CPU-only unit tests for the multi-scale Worldgen Analyzer (issue #339, Epic #338 Phase A).
// Verifies canonical batch terrain sampling parity, connected-component boundary
// censoring, pure-C++ PNG output, deterministic reports, cache-reset invariance,
// and v3 terrain output invariance.

#include "WorldgenAnalyzer.hpp"
#include "TestMain.hpp"

#include <Chunk/BiomeRegionGrid.hpp>
#include <Chunk/TerrainGenerator.hpp>

#include <array>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>

namespace
{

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

void testCanonicalBatchSampleParity()
{
	TerrainGenerator gen(1337);
	struct Case
	{
		float cx, cz, step;
		int w, h;
	};
	constexpr Case kCases[] = {
		{0.0f, 0.0f, 1.0f, 32, 32},        // dense single-pass
		{-120.5f, 44.25f, 4.0f, 24, 24},   // fractional negative dense
		{0.0f, 0.0f, 32.0f, 24, 24},       // tiled coarse
		{-2204.0f, -1594.0f, 1.0f, 17, 19} // odd dimensions near river mouth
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
				CHECK(samples[idx].regionId == 0 && samples[idx].geologyId == 0 &&
						  samples[idx].featureMask == 0,
					  "v3 reserved v4 layer slots remain zero");
			}
		}
	}

	// Cancellation & scratch retention check.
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

void testConnectedComponentsBoundaryCensoring()
{
	// 8x8 synthetic grid with label 1:
	// - One 2x2 interior component at (2..3, 2..3) -> area = 4 * step^2
	// - One 1x1 interior speck at (5, 5)           -> area = 1 * step^2
	// - One boundary-touching component at (0..1, 0) -> censored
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

void testDiagnosticCacheResetAndV3Invariance()
{
	TerrainGenerator gen(1337);
	const ChunkData before = gen.generateChunk(464, -224);
	const auto sampleBefore = gen.getTerrainSample(464, -224);
	const auto nodeBefore = gen.drainageNode(5, -3);

	TerrainGenerator::resetDiagnosticCaches();

	const ChunkData afterReset = gen.generateChunk(464, -224);
	const auto sampleAfterReset = gen.getTerrainSample(464, -224);
	const auto nodeAfterReset = gen.drainageNode(5, -3);

	CHECK(std::memcmp(before.voxels.data(), afterReset.voxels.data(),
					  before.voxels.size() * sizeof(Voxel)) == 0,
		  "resetDiagnosticCaches does not change chunk voxels");
	CHECK(before.heightMap == afterReset.heightMap && before.biomes == afterReset.biomes,
		  "resetDiagnosticCaches does not change chunk heightMap/biomes");
	CHECK(sameTerrainSample(sampleBefore, sampleAfterReset),
		  "resetDiagnosticCaches does not change getTerrainSample");
	CHECK(nodeBefore.x == nodeAfterReset.x && nodeBefore.z == nodeAfterReset.z &&
			  nodeBefore.level == nodeAfterReset.level && nodeBefore.flow == nodeAfterReset.flow,
		  "resetDiagnosticCaches does not change drainageNode");
	CHECK(TerrainGenerator::kGeneratorVersion == 3,
		  "diagnostic-only Phase A keeps generator version at 3");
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
	CHECK(r1.terrestrialComponentsTotal == r2.terrestrialComponentsTotal &&
			  r1.hydrology.activeLinks == r2.hydrology.activeLinks &&
			  r1.hydrology.riverComponents.totalComponents == r2.hydrology.riverComponents.totalComponents,
		  "geographic and hydrology metrics are deterministic");
	CHECK(r1.voxelAudit.enabled && r1.voxelAudit.chunksSampled == 4 &&
			  r1.voxelAudit.columnsSampled == 4 * CHUNK_SIZE * CHUNK_SIZE,
		  "exact chunk voxel audit ran on 2x2 chunks");
	CHECK(r1.hydrology.rasterIsExactBlockStep && r1.relief.slopeIsExactBlockStep,
		  "step=1 reports exact block-step provenance");

	// Verify all expected output artifacts exist and PNG signatures + bytes match deterministically.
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

	// Verify running the analyzer and perf benchmark leaves v3 terrain output untouched.
	worldgen_analyzer::PerfBenchmarkConfig pcfg{};
	pcfg.seed = 1337;
	pcfg.chunkGrid = 2;
	pcfg.pointSamples = 100;
	pcfg.mapIterations = 3;
	pcfg.mapSize = 64;
	const auto perf = worldgen_analyzer::runPerfBenchmark(pcfg);
	CHECK(perf.generatorVersion == 3 && !perf.cases.empty(), "perf benchmark records cases");
	CHECK(perf.drainageCacheBytesPerWorker == TerrainGenerator::drainageCacheBytes(),
		  "perf benchmark reports drainage cache footprint");

	const std::string perfJson = worldgen_analyzer::formatPerfJson(perf);
	CHECK(perfJson.find("chunk_adjacent_cold") != std::string::npos &&
			  perfJson.find("chunk_dispersed_warm") != std::string::npos &&
			  perfJson.find("point_getBiomeAt_cold") != std::string::npos &&
			  perfJson.find("map_biome_256_zoom0.10_tiled_cold") != std::string::npos,
		  "perf JSON includes chunk, point, and map cold/warm cases");

	fs::remove_all(tmpDir, ec);
}

} // namespace

int main()
{
	testCanonicalBatchSampleParity();
	testConnectedComponentsBoundaryCensoring();
	testDiagnosticCacheResetAndV3Invariance();
	testAnalyzerEndToEndDeterminismAndOutputs();

	if (testmain::fails != 0)
	{
		std::cerr << testmain::fails << " check(s) failed\n";
		return 1;
	}
	std::cout << "PASS: WorldgenAnalyzer canonical batch parity, censoring, PNG/JSON/CSV, and v3 invariance\n";
	return 0;
}
