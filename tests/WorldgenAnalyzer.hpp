#pragma once

#include <Chunk/TerrainGenerator.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace worldgen_analyzer
{

struct AnalyzerConfig
{
	int seed{1337};
	int centerX{0};
	int centerZ{0};
	int width{256};
	int height{256};
	int step{8};
	std::string presetName{"custom"};
	std::string outDir;
	bool writeCsv{false};
	bool writeMaps{true};
	bool writeReport{true};
	int chunkGrid{0};   // 0 = skip chunk voxel audit; >0 = N x N chunks
	int chunkStride{1}; // chunk stride between sampled chunks (1 = contiguous, 31 = dispersed)
};

struct ConnectedComponentSummary
{
	size_t totalComponents{0};
	size_t interiorComponents{0};
	size_t boundaryComponents{0};
	size_t singleSampleInteriorComponents{0};
	size_t interiorAreaMin{0};
	size_t interiorAreaP50{0};
	size_t interiorAreaP90{0};
	size_t interiorAreaMax{0};
	double interiorAreaMean{0.0};
	size_t allMaxArea{0};
};

struct QuantileStats
{
	double min{0.0};
	double p05{0.0};
	double p25{0.0};
	double p50{0.0};
	double p75{0.0};
	double p90{0.0};
	double p95{0.0};
	double p99{0.0};
	double max{0.0};
	double mean{0.0};
	double stddev{0.0};
	size_t count{0};
};

struct BiomeMetrics
{
	size_t samples{0};
	double coveragePct{0.0};
	ConnectedComponentSummary components{};
};

struct ReliefMetrics
{
	QuantileStats heightAll{};
	QuantileStats heightLand{};
	double landAbove120Pct{0.0};
	double landAbove160Pct{0.0};
	double landAbove200Pct{0.0};

	int reliefWindowBlocks{0};
	QuantileStats localReliefAmplitude{};

	int prominenceWindowBlocks{0};
	size_t peaksAbove20{0};
	size_t peaksAbove30{0};
	double maxProminence{0.0};
	double peaksAbove30PerKm2{0.0};

	bool slopeIsExactBlockStep{false};
	QuantileStats slopeMaxDelta{};
	QuantileStats slopeGradient{};
	double steepGe1Pct{0.0};
	double steepGe2Pct{0.0};

	std::array<double, static_cast<size_t>(worldgen::Relief::Count)> dominantProfilePct{};
	std::array<double, static_cast<size_t>(worldgen::Relief::Count)> meanProfileWeight{};
};

struct HydrologyMetrics
{
	// Exact drainage-cell graph metrics over all 80x80 cells intersecting the window.
	size_t drainageCellsTotal{0};
	size_t drainageCellsLand{0};
	size_t activeNodes{0};
	size_t activeLinks{0};
	size_t headwaterNodes{0};
	size_t confluenceNodes{0};
	size_t oceanOutlets{0};
	size_t inlandTerminalLakes{0};
	size_t drySinks{0};
	std::array<size_t, 7> flowHistogram{};
	size_t elevatedReaches{0};
	QuantileStats reachElevationDrop{};
	size_t activeChains{0};
	QuantileStats chainHops{};
	QuantileStats chainLengthBlocks{};
	double chainReachingOceanPct{0.0};
	double chainTerminatingInlandPct{0.0};

	// Rasterized water/river metrics over the sampled grid (exact when step == 1).
	bool rasterIsExactBlockStep{false};
	double oceanPct{0.0};
	double frozenOceanPct{0.0};
	double coralReefPct{0.0};
	double beachPct{0.0};
	double landPct{0.0};
	double riverPct{0.0};
	double inlandNonOceanWetPct{0.0};
	double elevatedWaterPct{0.0};

	ConnectedComponentSummary riverComponents{};
	QuantileStats riverWidthBlocks{};

	size_t rasterLinksTested{0};
	size_t rasterLinksConnected{0};
	double rasterLinkConnectivityPct{0.0};

	ConnectedComponentSummary inlandWaterComponents{};
	size_t inlandLakeLikeComponents{0};
	size_t largestInlandWaterBlocks2{0};
};

struct ChunkVoxelAudit
{
	bool enabled{false};
	int chunkGrid{0};
	int chunkStride{1};
	size_t chunksSampled{0};
	size_t columnsSampled{0};

	double logBlocksPerChunk{0.0};
	double foliageBlocksPerChunk{0.0};
	double canopyColumnPct{0.0};
	size_t trunkColumnCount{0};
	double trunkColumnsPerChunk{0.0};
	double smallVegBlocksPerChunk{0.0};
	double groundPropBlocksPerChunk{0.0};
	double aquaticVegBlocksPerChunk{0.0};

	double caveAirPct{0.0};
	size_t caveWaterLowerVoxels{0};
	size_t caveWaterUpperVoxels{0};
	size_t caveLavaVoxels{0};
	size_t dripstoneVoxels{0};
	size_t mossVoxels{0};
	size_t magmaVoxels{0};

	// 8 ore groups x 5 Y bands: [0,16), [16,32), [32,64), [64,128), [128,256)
	std::array<std::array<uint64_t, 5>, 8> oreCounts{};
	std::array<double, 8> orePerChunk{};

	double meanAbsHeightDelta{0.0};
	int maxAbsHeightDelta{0};
	double auditMs{0.0};
};

struct PointOfInterest
{
	std::string kind;
	int worldX{0};
	int worldZ{0};
	int height{0};
	int waterLevel{0};
	BiomeType biome{BIOME_PLAINS};
	std::string detail;
};

struct AnalyzerReport
{
	static constexpr int kSchemaVersion = 1;

	AnalyzerConfig config{};
	uint32_t generatorVersion{TerrainGenerator::kGeneratorVersion};
	int worldMinX{0};
	int worldMaxX{0};
	int worldMinZ{0};
	int worldMaxZ{0};
	double spanBlocksX{0.0};
	double spanBlocksZ{0.0};
	double areaKm2{0.0};
	double sampleElapsedMs{0.0};
	TerrainGenerator::BiomeRegionStats samplingStats{};

	std::array<BiomeMetrics, BIOME_COUNT> biomes{};
	size_t terrestrialComponentsTotal{0};
	size_t terrestrialComponentsInterior{0};
	size_t terrestrialComponentsBoundary{0};
	size_t terrestrialSingleSampleInterior{0};
	double terrestrialComponentsPerKm2{0.0};
	double terrestrialInteriorComponentsPerKm2{0.0};
	double terrestrialSingleSampleFraction{0.0};
	double boundaryTransitionRate{0.0};
	double terrestrialBoundaryTransitionRate{0.0};
	double shannonDiversity{0.0};
	double effectiveBiomeCount{0.0};
	QuantileStats terrestrialInteriorAreaBlocks2{};

	ReliefMetrics relief{};
	HydrologyMetrics hydrology{};
	ChunkVoxelAudit voxelAudit{};
	std::vector<PointOfInterest> pois;
};

struct PerfBenchmarkConfig
{
	int seed{1337};
	int chunkGrid{16};      // 16x16 = 256 chunks per pattern
	int dispersedStride{31}; // prime chunk stride (496 blocks)
	int pointSamples{2000};
	int mapIterations{5};
	int mapSize{256};
	std::string outJson;
};

struct PerfCaseResult
{
	std::string name;
	std::string unit;
	QuantileStats stats{};
	TerrainGenerator::BiomeRegionStats regionStats{};
	bool hasRegionStats{false};
};

struct PerfBenchmarkReport
{
	static constexpr int kSchemaVersion = 1;
	uint32_t generatorVersion{TerrainGenerator::kGeneratorVersion};
	int seed{1337};
	std::vector<PerfCaseResult> cases;
	TerrainGenerationProfile stageProfile{};
	size_t drainageCacheBytesPerWorker{0};
	size_t denseScratchCapBytes{0};
	size_t tiledScratchCapBytes{0};
	size_t chunkTargetBytes{0};
	uint64_t processPeakRssBytes{0};
};

// Pure helpers (exposed for unit tests).
QuantileStats computeQuantiles(std::vector<double> values);
ConnectedComponentSummary computeLabelComponents(
	const std::vector<uint8_t> &labels, int width, int height, int step, uint8_t targetLabel);

// Pure-C++ dependency-free 8-bit RGB PNG writer (uncompressed DEFLATE stored
// blocks with valid Adler-32 + CRC-32; zero external library dependencies so
// CPU-only FT_VOX_GRAPHICS=OFF builds remain clean).
bool writeRgbPng(const std::string &path, uint32_t width, uint32_t height,
				 const std::vector<uint8_t> &rgb);

// Query process peak resident set / working set size in bytes (0 if unavailable).
uint64_t queryProcessPeakRssBytes();

// Run a full analysis window (optionally writing PNG maps, CSV, JSON, Markdown).
bool runAnalysis(const AnalyzerConfig &config, AnalyzerReport &outReport, std::string &outError);

// Serialize report to JSON / Markdown strings.
std::string formatReportJson(const AnalyzerReport &report);
std::string formatReportMarkdown(const AnalyzerReport &report);

// Run the CPU performance & memory baseline suite.
PerfBenchmarkReport runPerfBenchmark(const PerfBenchmarkConfig &config);
std::string formatPerfJson(const PerfBenchmarkReport &report);
std::string formatPerfMarkdown(const PerfBenchmarkReport &report);

// CLI entrypoints wired into test_terrain (--analyze and --analyze-perf).
int runAnalyzeCli(int argc, char **argv);
int runAnalyzePerfCli(int argc, char **argv);

} // namespace worldgen_analyzer
