#pragma once

#include <Chunk/TerrainGenerator.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace worldgen_analyzer
{

// Safe coordinate bound well inside float32's exact integer range (2^24 = 16,777,216)
// so BiomeRegionGrid::worldAt/columnAt preserves exact 1-block spacing at step=1
// and 64-bit coordinate/area arithmetic cannot overflow.
inline constexpr int64_t kSafeWorldCoordLimit = 8000000;
inline constexpr int kMinGridDim = 4;
inline constexpr int kMaxGridDim = 1024;
inline constexpr int kMinStep = 1;
inline constexpr int kMaxStep = 1024;
inline constexpr int kMaxChunkGrid = 64;
inline constexpr int kMaxChunkStride = 256;
inline constexpr int kDrainageFlowCap = worldgen::catchmentCap;
inline constexpr int kMaxChainHopsCap = 512;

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

// Quantiles use the nearest-rank method: index = ceil(p * N) - 1, clamped to [0, N-1].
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

	bool localReliefAvailable{false};
	int reliefWindowBlocks{0};
	QuantileStats localReliefAmplitude{};

	bool prominenceAvailable{false};
	int prominenceWindowBlocks{0};
	size_t peaksAbove20{0};
	size_t peaksAbove30{0};
	double maxProminence{0.0};
	double peaksAbove30PerKm2{0.0};

	bool slopeAvailable{false};
	bool slopeIsExactBlockStep{false};
	QuantileStats slopeMaxDelta{};
	QuantileStats plainsSlopeMaxDelta{}; // R17: exact step, BIOME_PLAINS centers only
	QuantileStats slopeGradient{};
	double steepGe1Pct{0.0};
	double steepGe2Pct{0.0};

	std::array<double, static_cast<size_t>(worldgen::Relief::Count)> dominantProfilePct{};
	std::array<double, static_cast<size_t>(worldgen::Relief::Count)> meanProfileWeight{};
};

enum class ConnectivityStatus : uint8_t
{
	NoEligibleLinks,
	Measured,
	Failed
};

struct DrainageWaypoint
{
	int x{0};
	int z{0};
	int elevation{0};
	int level{0};
	int flow{0};
};

struct LongestDrainageChain
{
	bool present{false};
	bool truncated{false};
	int maxHopsCap{kMaxChainHopsCap};
	int hops{0};
	double lengthBlocks{0.0};
	int startX{0};
	int startZ{0};
	int endX{0};
	int endZ{0};
	std::string termination; // "ocean_outlet" | "inland_terminal_lake" | "truncated" | "other"
	std::vector<DrainageWaypoint> waypoints;
};

struct FlowSaturationSummary
{
	int flowCapValue{kDrainageFlowCap};
	size_t activeNodes{0};
	size_t activeSaturatedNodes{0};
	bool defined{false};
	double activeSaturationPct{0.0};
};

struct LakeMeasurement
{
	bool ok{false};
	int area{0};
	int depth{0};
};

struct HydrologyMetrics
{
	// Exact drainage-cell graph metrics over all 320x320 cells intersecting the window.
	size_t drainageCellsTotal{0};
	size_t drainageCellsLand{0};
	size_t activeNodes{0};
	size_t activeLinks{0};
	std::array<size_t, 4> orders{};
	QuantileStats nominalWidthBlocks{};
	size_t chainsToMajorLake{0}, chainsToConnectedLake{}, openTarns{};
	size_t chainsToUnmeasuredLake{0};
	size_t lakeMeasurementsSucceeded{0};
	size_t lakeMeasurementsEmpty{0};
	size_t lakeMeasurementsFailed{0};
	std::string lakeMeasurementStatus{"none"};
	std::array<size_t, worldgen::dischargeCap + 1> dischargeHistogram{};
	QuantileStats lakeArea{}, lakeDepth{}, excavation{}, fill{};
	size_t headwaterNodes{0};
	size_t confluenceNodes{0};
	size_t oceanOutlets{0};
	size_t inlandTerminalLakes{0};
	size_t drySinks{0};
	std::array<size_t, worldgen::catchmentCap + 1> flowHistogramAll{};
	std::array<size_t, worldgen::catchmentCap + 1> flowHistogramActive{};
	FlowSaturationSummary activeFlowSaturation{};
	size_t elevatedReaches{0};
	QuantileStats reachElevationDrop{};
	size_t activeChains{0};
	size_t truncatedChains{0};
	QuantileStats chainHops{};
	QuantileStats chainLengthBlocks{};
	double chainReachingOceanPct{0.0};
	double chainTerminatingInlandPct{0.0};
	bool chainReachingOceanOrConnectedLakeAvailable{false};
	double chainReachingOceanOrConnectedLakePct{0.0};
	LongestDrainageChain longestChain{};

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

	ConnectivityStatus rasterLinkConnectivityStatus{ConnectivityStatus::NoEligibleLinks};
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
	size_t submergedMangroveRootCols{0};
	size_t acceptedTreeCount{0};
	double acceptedTreesPerChunk{0.0};
	std::array<size_t, worldgen::kFeatureFamilyCount> acceptedFamilyCounts{};
	std::array<size_t, 4> acceptedAgeCounts{}; // Young, Standard, Tall, OldGrowth
	bool treeSpacingAvailable{false};          // true only on contiguous chunk grids with uncensored samples
	size_t treeSpacingBoundaryExcluded{0};     // anchors excluded by Hanisch window-border censoring
	QuantileStats treeHeightBlocks{};          // nominal geometric height above anchorY of accepted anchors
	QuantileStats treeCenterVoxelHeightBlocks{}; // center-column voxel-scan proxy (sensitive to lean/neighbors)
	QuantileStats treeNearestSpacingBlocks{};
	ConnectedComponentSummary canopyStands{};
	ConnectedComponentSummary forestClearings{};

	uint64_t caveCandidateVoxels{0};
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

	size_t heightDeltaColumnsCompared{0};
	double meanAbsHeightDelta{0.0};
	int maxAbsHeightDelta{0};
	size_t surfaceMaterialColumnsCompared{0};
	size_t surfaceMaterialExactMatches{0};
	size_t surfaceMaterialPossiblePerturb3d{0};
	size_t surfaceMaterialPossibleCave{0};
	size_t surfaceMaterialPossibleDecoration{0};
	size_t surfaceMaterialUnexplainedMismatches{0};
	double surfaceMaterialMatchPct{0.0};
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

struct GeologyMetrics
{
	size_t uniqueProvinceSites{0};
	std::array<double, worldgen::kGeologyProvinceCount> provinceCoveragePct{};
	QuantileStats hardness{};
	QuantileStats karstPotential{};
	QuantileStats volcanicPotential{};
	QuantileStats mineralRichness{};
	QuantileStats strataOffset{};
};

struct LandmarkRegion
{
	std::string family;
	int x, y, z, minX, maxX, minZ, maxZ;
	bool operator==(const LandmarkRegion &) const = default;
};

struct AnalyzerReport
{
	std::vector<LandmarkRegion> landmarks;
	bool landmarksComplete{true};
	static constexpr int kSchemaVersion = 3;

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
	GeologyMetrics geology{};
	ChunkVoxelAudit voxelAudit{};
	std::vector<PointOfInterest> pois;
};

struct PerfBenchmarkConfig
{
	int seed{1337};
	int chunkGrid{16};        // 16x16 = 256 chunks for streaming passes
	int dispersedStride{31};  // prime chunk stride (496 blocks)
	int microChunkSamples{100}; // identical-coordinate cold/warm chunk microbenchmark
	int pointSamples{500};    // identical-coordinate cold/warm point microbenchmark
	int mapIterations{20};    // >= 20 for representative p95
	int mapSize{256};
	std::string outJson;
};

struct PerfCaseResult
{
	std::string name;
	std::string category; // "micro_cache" | "streaming" | "map_region"
	std::string unit;
	QuantileStats stats{};
	bool p95Representative{false};
	bool p99Representative{false};
	TerrainGenerator::BiomeRegionStats regionStats{};
	bool hasRegionStats{false};
	size_t failedCalls{0};
};

struct PerfBenchmarkReport
{
	static constexpr int kSchemaVersion = 2;
	uint32_t generatorVersion{TerrainGenerator::kGeneratorVersion};
	PerfBenchmarkConfig config{};
	int seed{1337};
	bool ok{true};
	std::string error;
	std::vector<PerfCaseResult> cases;
	TerrainGenerationProfile stageProfile{};
	size_t drainageCacheBytesPerWorker{0};
	size_t provinceCacheBytesPerWorker{0};
	size_t geologyCacheBytesPerWorker{0};
	size_t workerCacheBytesPerWorker{0};
	size_t denseScratchCapBytes{0};
	size_t tiledScratchCapBytes{0};
	size_t chunkTargetBytes{0};
	uint64_t processPeakRssBytes{0};
};

// Pure helpers (exposed for unit tests).
LakeMeasurement measureLake(
	TerrainGenerator &gen, const worldgen::DrainageNode &n,
	const TerrainGenerator::BiomeCancelCheck &shouldCancel = {});
void recordTerminalLakeMeasurement(
	HydrologyMetrics &hyd, std::vector<double> &areas, std::vector<double> &depths,
	const LakeMeasurement &m);
void recordChainLakeArrival(HydrologyMetrics &hyd, const LakeMeasurement &m);
std::string classifyLakeMeasurementStatus(const HydrologyMetrics &hyd);
QuantileStats computeQuantiles(std::vector<double> values);
ConnectedComponentSummary computeLabelComponents(
	const std::vector<uint8_t> &labels, int width, int height, int step, uint8_t targetLabel);
FlowSaturationSummary computeActiveFlowSaturation(
	const std::array<size_t, worldgen::catchmentCap + 1> &activeHistogram, int flowCapValue = kDrainageFlowCap);
bool checkRasterLinkConnectivity(
	const std::vector<int> &waterLevels, int width, int height,
	int axPx, int azPx, int bxPx, int bzPx, int targetLevel);

bool validateAnalyzerConfig(const AnalyzerConfig &config, std::string &outError);
bool validatePerfConfig(const PerfBenchmarkConfig &config, std::string &outError);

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
