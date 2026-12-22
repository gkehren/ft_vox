#pragma once

#include <Chunk/DrainageSamples.hpp>

#include <FastNoise/FastNoise.h>
#include <array>
#include <optional>
#include <functional>
#include <glm/glm.hpp>
#include <span>
#include <unordered_map>
#include <memory>
#include <cstdint>

#include <utils.hpp>
#include <Chunk/BiomeRegionGrid.hpp>
#include <Chunk/TerrainProfiles.hpp>
#include <Chunk/Drainage.hpp>
#include <Chunk/Geology.hpp>
#include <Chunk/Vegetation.hpp>
#include <Chunk/ChunkBorders.hpp>
#include <Block/BlockTraits.hpp>

struct ChunkData
{
  std::vector<Voxel> voxels;

  // Border voxels from neighboring chunks (1-thick shell: 18x(H+2)x18)
  std::vector<uint8_t> borderVoxels;

  // Biome data for the chunk (per column)
  std::array<BiomeType, CHUNK_SIZE * CHUNK_SIZE> biomes;

  // Height map for quick access
  std::array<int, CHUNK_SIZE * CHUNK_SIZE> heightMap;

  // Precomputed packed RGBA biome colors per column (for mesh generation)
  std::array<uint32_t, CHUNK_SIZE * CHUNK_SIZE> grassColors;
  std::array<uint32_t, CHUNK_SIZE * CHUNK_SIZE> foliageColors;
};

// 1-thick neighbor shell around a chunk (18 x (CHUNK_HEIGHT + 2) x 18).
// Dense layout kept only for the owning ChunkData test/tool API; the runtime
// border contract is the compact ChunkNeighborBorders below.
constexpr size_t kBorderVoxelCount =
    static_cast<size_t>(18) * (CHUNK_HEIGHT + 2) * 18;

struct ChunkNeighborBorders;

// Caller-owned destination storage for one chunk generation. The spans refer
// to memory owned by the caller - pooled Chunk storage at runtime, an owning
// ChunkData in tests/tools. generateChunkInto() fully resets every field
// before generating, so reused storage cannot leak data between chunks.
// Fixed extents encode the required target sizes in the type. Callers
// constructing these spans from dynamically-sized storage must ensure the
// backing ranges have exactly the required sizes (debug builds verify this
// at construction). View semantics: a const target still allows writing
// through its spans (only the span members themselves are protected).
struct ChunkGenerationTarget
{
  std::span<Voxel, CHUNK_VOLUME> voxels;
  // Compact border output (issue #103): generation writes only the four
  // horizontal neighbor faces plus the four diagonal corner columns; the
  // vertical padding rows of the old dense shell were never written
  // (border fill bounds start at kBedrock = 0 and stop at CHUNK_HEIGHT).
  ChunkNeighborBorders *borders;
  std::span<BiomeType, CHUNK_SIZE * CHUNK_SIZE> biomes;
  std::span<int, CHUNK_SIZE * CHUNK_SIZE> heightMap;
  std::span<uint32_t, CHUNK_SIZE * CHUNK_SIZE> grassColors;
  std::span<uint32_t, CHUNK_SIZE * CHUNK_SIZE> foliageColors;
  worldgen::VoxelAttemptRecorder *attemptRecorder{nullptr};
  // Substrate = solid top after density and caves, before regional rock.
  // Optional caller-owned diagnostic snapshots. Never retained by the generator.
  std::array<int, CHUNK_SIZE * CHUNK_SIZE> *substrateHeights{nullptr};
  std::array<Voxel, CHUNK_VOLUME> *beforeLandmark{nullptr};
  std::array<Voxel, CHUNK_VOLUME> *afterLandmark{nullptr};
  DrainageSamples *drainageSamples{nullptr};
};

struct TerrainGenerationProfile
{
  double noise2DMs{0.0};
  double aquiferNoiseMs{0.0}; // Includes caveLakeMs for historical comparisons.
  double caveLakeMs{0.0};
  // Optional parity audit. Never substitute grid values into the generator.
  bool auditLakeDensity{false};
  uint64_t lakeCaveChecks{0}, lakeRavineChecks{0};
  uint64_t lakeScalarOnly{0}, lakeBitMismatches{0};
  int lakeCaveSimd{0}, lakeRavineSimd{0};
  double erosionMs{0.0};
  double base3DNoiseMs{0.0};
  double spaghettiNoiseMs{0.0};
  double cavernNoiseMs{0.0};
  double voxelFillMs{0.0};
  double oreMs{0.0};
  double decorationMs{0.0};
  double vegetationMs{0.0};
  double borderMs{0.0};
  double totalMs{0.0};
  uint64_t chunks{0};
};

// Biome properties for terrain generation
struct BiomeConfig
{
  TextureType surfaceBlock;
  TextureType subsurfaceBlock;
  TextureType underwaterBlock;
  int subsurfaceDepth;
  float treeDensity;      // 0.0 to 1.0
  float bushDensity;      // 0.0 to 1.0 — leaf bushes on the surface
  float rockDensity;      // 0.0 to 1.0 — small boulder clusters
  float fallenLogDensity; // 0.0 to 1.0 — fallen trunks (forests)
  glm::vec3 grassColor;
  glm::vec3 foliageColor;
  bool hasSnow;
  bool hasCacti;
  // Amplitude of the 3D surface perturbation (overhangs/cliffs). 0 = flat
  // heightmap terrain; mountains use ~8, badlands hoodoos ~5.
  float surfacePerturbAmp;
  worldgen::Relief relief{worldgen::Relief::Rolling};
  worldgen::Palette palette{worldgen::Palette::Temperate};
  worldgen::Decoration decoration{worldgen::Decoration::Meadow};
};

class TerrainGenerator
{
public:
  // Terrain generation constants
  // Identifies terrain-generation semantics for save compatibility (issue
  // #180): stored in `world.meta` and validated when opening a saved world.
  // Bump whenever a worldgen change would alter what an unmodified voxel is
  // for the same seed.
  static constexpr uint32_t kGeneratorVersion = 11;
  static constexpr int SEA_LEVEL = 64;
  static constexpr int BEDROCK_LEVEL = 5;
  // Max horizontal reach of any vegetation feature from its trunk/center column.
  // Vegetation candidates are evaluated in a ring of this width around each
  // chunk so canopies from neighbor chunks are placed deterministically.
  static constexpr int MAX_TREE_RADIUS = worldgen::maxFeatureRadius;
  // Offset added to all noise coordinates to avoid symmetry artifacts near the origin.
  static constexpr float NOISE_OFFSET = 10000.0f;

  explicit TerrainGenerator(int seed = 1337);
  // Owning convenience wrapper (tests/tools): allocates a fresh ChunkData
  // and generates into it. The runtime streaming hot path must use
  // generateChunkInto() instead so pooled storage is reused directly.
  ChunkData generateChunk(int chunkX, int chunkZ);
  // Generates a chunk directly into caller-owned reusable storage. Fully
  // resets all destination state first (voxels, neighbor shell, biomes,
  // height map, colors), so nothing leaks from a previously generated
  // chunk. Equivalent output to generateChunk().
  void generateChunkInto(int chunkX, int chunkZ,
                         const ChunkGenerationTarget &target);
  ChunkData generateChunkProfiled(int chunkX, int chunkZ,
                                  TerrainGenerationProfile &profile);
  // CPU-only diagnostic overload (P3-01 / P3-04): generates the chunk identically
  // to generateChunkInto() and appends every accepted Matern tree anchor whose
  // center lies inside [chunkX, chunkX + CHUNK_SIZE) x [chunkZ, chunkZ + CHUNK_SIZE).
  // Zero cost in normal generation when unused.
  void generateChunkIntoWithAnchors(int chunkX, int chunkZ,
                                    const ChunkGenerationTarget &target,
                                    std::vector<worldgen::AcceptedTreeAnchor> &outAnchors);

  // Getter for thread-local generator to avoid redundant node graph setup
  static TerrainGenerator &getThreadLocal(int seed);

  // Getter for seed to enable thread-safe generation
  int getSeed() const { return m_seed; }

  // Get biome at world position (for cross-chunk queries). Equivalent to
  // the biome stored in the generated chunk containing (worldX, worldZ).
  BiomeType getBiomeAt(int worldX, int worldZ) const;

  // Calibration/inspection API. Same block-resolution erosion and final
  // channel height as generateChunkInto; no voxels, threads or GPU resources.
  struct Province
  {
    uint32_t id; // nearest site, diagnostic only
    float uplift, fragmentation; // smoothly weighted traits in [-1,1]
  };
  Province provinceAt(int x, int z) const;

  // Lightweight geographic contract for downstream phases (C: relief,
  // D: climate, E: hydrology, F: geology). Evaluable independently of the
  // full height/erosion/river pipeline in getTerrainSample().
  struct GeographySample
  {
    // Composed v4 continentality combining macro (7,200-block), warped
    // detail (2,222-block), and continuous province traits. Typical range is
    // roughly [-1.2, +1.2]; <= -0.50 is open ocean, >= -0.18 is inland.
    float continentality{0.f};
    // Nearest rotated Voronoi site hash (nonzero, diagnostic identity only;
    // sharp site boundaries never drive terrain directly).
    uint32_t regionId{0};
    // Smoothly weighted regional uplift in [-1, 1] across the 9-site stencil.
    float uplift{0.f};
    // Smoothly weighted coastline fragmentation in [-1, 1]; higher values
    // retain more detail coastline noise to break shelves into archipelagos.
    float fragmentation{0.f};
    // Smooth land-transition blend in [0, 1] derived from composed
    // continentality: blend(-0.50, -0.18, continentality).
    float landFactor{0.f};
    // Continental-shelf influence in [0, 1] in *continentality noise space*
    // (blend(-0.70, -0.45, continentality) * (1 - landFactor)), NOT a physical
    // block distance to the coastline.
    float shelfFactor{0.f};
  };
  GeographySample sampleGeography(int worldX, int worldZ) const;

  // Regional geology and continuous stratigraphic fields (Phase F / #344).
  // Independent of climate; shared by surface materials, landmarks, caves and ores.
  worldgen::GeologySample sampleGeology(int worldX, int worldZ) const;

  // Multi-scale forest stand composition fields (Phase G / #345).
  // Stateless, deterministic from (seed, worldX, worldZ) only.
  worldgen::ForestStandSample sampleForestStand(int worldX, int worldZ) const
  {
    return worldgen::sampleForestStand(worldX, worldZ, m_seed);
  }

  // Continuous structural surface before thermal redistribution and river
  // carving. Slope is the maximum absolute cardinal rise over one block.
  struct ReliefSample
  {
    float height, ridge, valley, slope;
  };
  // Clamp centers to the analyzer domain before taking adjacent samples.
  static constexpr int kReliefColumnLimit = 8000000;
  ReliefSample sampleRelief(int worldX, int worldZ) const;

  struct TerrainSample
  {
    // Canonical post-erosion 2D terrain height used for biome classification.
    // Does not include surface 3D perturbation, caves, vegetation, props or
    // ores, so it is not the final highest solid voxel of a generated chunk.
    int postErosionHeight;
    BiomeType biome;
    float continentality, erosion, weirdness, temperature, humidity;
    int waterLevel; // surface level in wet columns, zero on dry land
    std::array<float, static_cast<size_t>(worldgen::Relief::Count)> reliefWeights;

    uint32_t regionId{0};
    uint32_t geologyId{0};
    uint32_t featureMask{0};
    float uplift{}, fragmentation{}, landFactor{}, shelfFactor{};
  };
  TerrainSample getTerrainSample(int worldX, int worldZ) const;
  worldgen::DrainageNode drainageNode(int cellX, int cellZ) const;

  // Diagnostic helpers for cold-cache latency benchmarks and memory accounting.
  // Clearing the thread-local caches never changes generated output.
  static void resetDiagnosticCaches();
  static constexpr size_t drainageCacheBytes() { return worldgen::kDrainageCacheBytes; }
  static size_t provinceCacheBytes();
  static constexpr size_t geologyCacheBytes() { return worldgen::geologyCacheBytes(); }
  static size_t generationScratchBytes();
  static size_t workerCacheBytes() { return drainageCacheBytes() + provinceCacheBytes() + geologyCacheBytes(); }

  // Optional early-exit hook polled between region tiles; return true to
  // cancel. Kept as a lightweight std::function so TerrainGenerator stays
  // decoupled from any specific threading primitive. getBiomeRegion() runs
  // its tiles sequentially on the calling thread, so no extra
  // synchronization is required of the callable.
  using BiomeCancelCheck = std::function<bool()>;

  // Domain point-count bounds. No region buffer may exceed these without an
  // explicit fallback path; kMaxDenseDomainPoints bounds the single-pass
  // dense scratch (~10 MiB across all 10 float fields), kMaxTileDensePoints
  // the per-tile scratch (~68 KB per field).
  static constexpr size_t kMaxDenseDomainPoints = 516 * 516;
  static constexpr size_t kMaxTileDensePoints = 132 * 132;
  static constexpr size_t kBiomeRegionScratchFields = 10;

  // Arch structural screen of validateArch() (Phase H): 2 * pier + 1 by 21
  // canonical columns, sampled through getSurfaceContextRegion(), whose dense
  // domain adds kSurfaceContextHalo on every side. Pinned against pier and
  // depth in TerrainGenerator.cpp.
  static constexpr int kArchScreenWidth = 33;
  static constexpr int kArchScreenDepth = 21;
  static constexpr int kSurfaceContextHalo = 3;
  static constexpr size_t kArchScreenPoints =
      static_cast<size_t>(kArchScreenWidth) * static_cast<size_t>(kArchScreenDepth);
  static constexpr size_t kArchScreenDensePoints =
      static_cast<size_t>(kArchScreenWidth + 2 * kSurfaceContextHalo) *
      static_cast<size_t>(kArchScreenDepth + 2 * kSurfaceContextHalo);

  // Scratch working set for one getBiomeRegion() call. Owned by the caller
  // so heavy capacity is not retained indefinitely inside TerrainGenerator's
  // shared thread-local chunk buffers. Reuse one scratch per producer job
  // (e.g. the biome-map worker) to avoid re-allocating between refreshes.
  struct BiomeRegionScratch
  {
    std::vector<float> temperature;
    std::vector<float> humidity;
    std::vector<float> weirdness;
    std::vector<float> river;
    std::vector<float> continental;
    std::vector<float> erosion;
    std::vector<float> peaksValleys;
    std::vector<float> ridge;
    std::vector<float> height;
    std::vector<float> erosionTemp;

    // Per-field capacity retained across attempts (points). The contract
    // after getBiomeRegion() returns - on success, cancellation, invalid
    // request, or exception - is exactly:
    //
    //   capacity() <= min(retainedPointsCap, kMaxDenseDomainPoints)
    //
    // for every field. The default keeps only tiled-path capacity so a
    // generic scratch stays small no matter who owns it; a producer with a
    // single dedicated scratch (e.g. the biome-map job) may raise it up to
    // kMaxDenseDomainPoints to reuse dense capacity across refreshes
    // without allocation churn - retention then stays bounded to the
    // absolute maximum of kMaxDenseDomainPoints points per field, i.e.
    // a logical payload of ~10 MiB for that one scratch
    // (516^2 points x 10 fields x 4 bytes).
    size_t retainedPointsCap{kMaxTileDensePoints};

    // Releases per-field capacity above retainedPointsCap (clamped to
    // kMaxDenseDomainPoints). getBiomeRegion() runs this automatically on
    // every exit - after successful AND cancelled/failed attempts - so the
    // contract above always holds. Call it manually only when mutating a
    // scratch outside getBiomeRegion().
    void trimOversizedCapacity();
  };

  // Phase H (#346) landmark memory accounting. These describe the arch
  // structural screen without changing it, and stay separate from
  // generationScratchBytes() so historical TLS figures remain comparable:
  //
  //   fixed      sizeof(GenBuffers), the per-thread block chunk generation
  //              always holds (reported by generationScratchBytes()).
  //   retained   capacity a region scratch keeps between calls, bounded per
  //              field by min(retainedPointsCap, kMaxDenseDomainPoints).
  //   transient  one arch screen's one-call temporaries, released on return.
  //
  // The arch screen contributes landmarkRegionDenseBytes() to the internal
  // thread-local scratch (retained, still inside the retention bound) and
  // landmarkTransientBytes() per call (never retained).
  static size_t regionScratchBytes(const BiomeRegionScratch &scratch);
  static size_t threadRegionScratchBytes();
  static size_t landmarkTransientBytes();
  static constexpr size_t landmarkRegionDenseBytes()
  {
    return kArchScreenDensePoints * kBiomeRegionScratchFields * sizeof(float);
  }

  // Counters describing how a getBiomeRegion() call was executed.
  struct BiomeRegionStats
  {
    uint64_t denseTiles{0};      // tiles processed by the vectorized dense path
    uint64_t fallbackPixels{0};  // pixels evaluated by point-query fallback
    size_t peakDensePoints{0};   // largest dense domain sampled in one shot
    size_t peakScratchBytes{0};  // peakDensePoints * fields * sizeof(float)
  };

  struct BiomeRegionTile
  {
    int x{0}, z{0}, width{0}, height{0};
  };
  // Independent output rectangles in the ORIGINAL grid. No recentering:
  // float rounding and canonical column selection must match the full map.
  // Planning and sampling are sequential; scheduling belongs to the caller.
  static std::vector<BiomeRegionTile> buildBiomeRegionPlan(const BiomeRegionGrid &grid);
  // Tile-local row-major output (tile.width stride). Invalid/out-of-grid
  // rectangles and cancellation clear output. Scratch retention follows the
  // same contract as getBiomeRegion(); concurrent callers need distinct scratch.
  bool getBiomeRegionTile(const BiomeRegionGrid &grid, const BiomeRegionTile &tile,
                         std::vector<BiomeType> &outBiomes,
                         BiomeRegionScratch *scratch = nullptr,
                         const BiomeCancelCheck &shouldCancel = {},
                         BiomeRegionStats *outStats = nullptr) const;

  // Canonical batch terrain sampling over a BiomeRegionGrid (or tile). Shares
  // the exact dense/tiled/fallback pipeline, cancellation checks, and scratch
  // retention contract as getBiomeRegion(). Every output entry is bit-for-bit
  // equivalent to getTerrainSample(col.x, col.y) for the pixel's canonical column.
  bool getTerrainSampleRegionTile(const BiomeRegionGrid &grid, const BiomeRegionTile &tile,
                                  std::vector<TerrainSample> &outSamples,
                                  BiomeRegionScratch *scratch = nullptr,
                                  const BiomeCancelCheck &shouldCancel = {},
                                  BiomeRegionStats *outStats = nullptr) const;
  bool getTerrainSampleRegion(const BiomeRegionGrid &grid,
                              std::vector<TerrainSample> &outSamples,
                              BiomeRegionScratch *scratch = nullptr,
                              const BiomeCancelCheck &shouldCancel = {},
                              BiomeRegionStats *outStats = nullptr) const;

  // Canonical 2D surface composition context matching chunk generation
  // (extSurfaceBiomes, surfaceMaterial, surfaceWaterLevel, and exact 1-block
  // cardinal slope). Independent of map step/resolution and map/tile borders.
  struct SurfaceContext
  {
    BiomeType biome{BIOME_PLAINS};
    BiomeType surfaceBiome{BIOME_PLAINS};
    bool sediment{false};
    bool hasSurfacePerturbation{false}; // true iff 3D surface noise perturbs density at this column
    int postErosionHeight{SEA_LEVEL};
    int waterLevel{0};                  // Diagnostic water level (TerrainSample::waterLevel)
    int effectiveWaterLevel{SEA_LEVEL}; // Generator water level (surfaceWaterLevel)
    float temperature{0.0f};
    float humidity{0.0f};
    float slope{0.0f};                  // Exact 1-block cardinal max |delta H|
    worldgen::GeologySample geology{};
  };

  // Phase H. One inset owner per region. The point query returns the
  // accepted plan, independent of residency and of the observing chunk.
  struct Landmark
  {
    enum class Family { Arch, Basalt, Tor };
    static constexpr int cell = 288, inset = 64, radius = 24;
    Family family;
    int x, y, z;
    uint32_t key;
    static int cellAt(int i) { return i / cell - (i % cell < 0); }
    int halfDepth() const { return family == Family::Arch ? 10 : 16; }
    bool swapped() const { return (key & 1u) != 0; }
    bool reserves(int wx, int wz, int reach) const;
  };
  std::optional<Landmark> landmarkAtCell(int cx, int cz) const;

  SurfaceContext sampleSurfaceContext(int worldX, int worldZ) const;
  bool getSurfaceContextRegionTile(const BiomeRegionGrid &grid, const BiomeRegionTile &tile,
                                   std::vector<SurfaceContext> &outContexts,
                                   BiomeRegionScratch *scratch = nullptr,
                                   const BiomeCancelCheck &shouldCancel = {},
                                   BiomeRegionStats *outStats = nullptr) const;
  bool getSurfaceContextRegion(const BiomeRegionGrid &grid,
                               std::vector<SurfaceContext> &outContexts,
                               BiomeRegionScratch *scratch = nullptr,
                               const BiomeCancelCheck &shouldCancel = {},
                               BiomeRegionStats *outStats = nullptr) const;

  // Canonical solid terrain surface block at (worldX, worldZ) using the exact
  // getVoxelTypeAt path and 2D context of chunk generation (dry surface on land
  // for postErosionHeight > waterLevel + 2; shoreline/wet-bank and underwater
  // substrate via underwaterSurfaceBlockForBiome when postErosionHeight <=
  // waterLevel + 2, matching chunk generation; excludes 3D surface perturbation,
  // caves, ores, and vegetation/props).
  TextureType sampleSurfaceBlock(int worldX, int worldZ,
                                 const SurfaceContext &ctx) const;
  TextureType sampleSurfaceBlock(int worldX, int worldZ) const;

  // Batch biome sampling for map visualization. `grid` is the single source
  // of truth for the pixel <-> world <-> voxel-column mapping (see
  // BiomeRegionGrid.hpp). Output is row-major, outBiomes[grid.width * z + x].
  // The canonical block-resolution pipeline (incl. erosion at step = 1.0f) is
  // independent of grid.step: the grid only selects which canonical columns
  // are sampled. Runs sequentially on the calling thread; tiles are sampled
  // in a fixed order so the result is deterministic and the scheduler only
  // decides when the whole call runs, not what it produces. Returns false
  // (and clears outBiomes) when the grid is invalid or `shouldCancel`
  // returned true; partial results are never returned. On every exit —
  // success, cancellation, failure, or exception — the scratch is trimmed
  // to its configured retention bound. `outStats` is optional. `scratch` may be null, in
  // which case a dedicated internal thread-local scratch is used; pass a
  // caller-owned scratch to control memory retention (see
  // BiomeRegionScratch).
  bool getBiomeRegion(const BiomeRegionGrid &grid,
                      std::vector<BiomeType> &outBiomes,
                      BiomeRegionScratch *scratch = nullptr,
                      const BiomeCancelCheck &shouldCancel = {},
                      BiomeRegionStats *outStats = nullptr) const;

  // Convenience overload building the grid from explicit parameters.
  bool getBiomeRegion(float centerX, float centerZ, float step,
                      int width, int height,
                      std::vector<BiomeType> &outBiomes,
                      const BiomeCancelCheck &shouldCancel = {},
                      BiomeRegionStats *outStats = nullptr) const;

  // Get biome configuration
  static const BiomeConfig &getBiomeConfig(BiomeType biome);

  // Pack a float RGB color into a uint32_t RGBA (alpha = 255)
  static inline uint32_t packColor(const glm::vec3 &c)
  {
    uint32_t r = static_cast<uint32_t>(c.r * 255.0f);
    uint32_t g = static_cast<uint32_t>(c.g * 255.0f);
    uint32_t b = static_cast<uint32_t>(c.b * 255.0f);
    return r | (g << 8) | (b << 16) | (255u << 24);
  }

private:
  friend struct TerrainReliefTestAccess; // Inspect the production grid before thermal erosion.
  friend struct TerrainVegetationTestAccess; // Inspect individual feature placers & bounds.
  friend struct TerrainUndergroundTestAccess; // Inspect underground invariants, trilinear sampling & vein walks.
  // =============================================
  // NOISE GENERATORS
  // =============================================

  // Terrain shape noise
  FastNoise::SmartNode<FastNoise::Generator> m_macroNoise, m_continentalNoise;
  FastNoise::SmartNode<FastNoise::Generator> m_erosionNoise;
  FastNoise::SmartNode<FastNoise::Generator> m_peaksValleysNoise;
  FastNoise::SmartNode<FastNoise::Generator> m_ridgeNoise;

  // Biome noise
  FastNoise::SmartNode<FastNoise::Generator> m_regionalClimate;
  FastNoise::SmartNode<FastNoise::Generator> m_temperatureNoise;
  FastNoise::SmartNode<FastNoise::Generator> m_humidityNoise;
  FastNoise::SmartNode<FastNoise::Generator> m_weirdnessNoise; // For rare biomes

  // Cave and structure noise
  FastNoise::SmartNode<FastNoise::Generator> m_caveNoise;
  FastNoise::SmartNode<FastNoise::Generator> m_ravineNoise;
  FastNoise::SmartNode<FastNoise::Generator> m_spaghettiNoise;
  FastNoise::SmartNode<FastNoise::Generator> m_cavernNoise;
  FastNoise::SmartNode<FastNoise::Generator> m_aquiferNoise;
  FastNoise::SmartNode<FastNoise::Generator> m_surface3DNoise;

  // Vegetation noise
  FastNoise::SmartNode<FastNoise::Generator> m_treeNoise;
  FastNoise::SmartNode<FastNoise::Generator> m_forestDensityNoise; // Large-scale forest cluster noise

  // Ore generation
  enum class OreDistribution : uint8_t
  {
    Uniform,
    High,
    Mid,
    Deep
  };

  struct OreDef
  {
    TextureType type;
    TextureType deepType;
    int minHeight;
    int maxHeight;
    int clusterSize;
    int clustersPerChunk;
    int seedOffset;
    OreDistribution distribution;
    bool mountainOnly;
    int badlandsBonusClusters;
  };
  static constexpr bool isValidOreDef(const OreDef &ore, int maxReach) noexcept
  {
    return ore.clusterSize > 0 &&
           (ore.clusterSize - 1) <= maxReach &&
           ore.minHeight >= 0 &&
           ore.minHeight < ore.maxHeight &&
           ore.maxHeight <= CHUNK_HEIGHT &&
           ore.clustersPerChunk >= 0 &&
           ore.badlandsBonusClusters >= 0;
  }
  static void validateOreDefs(std::span<const OreDef> ores);
  static int computeOreStartY(const OreDef &ore, uint32_t h1, uint32_t h2, int minY, int maxY) noexcept;
  static void stepOreWalk(int &worldX, int &worldY, int &worldZ, int salt, int step, int minY, int maxY) noexcept;
  std::vector<OreDef> m_ores;

  struct OreWalkTrace
  {
    TextureType type{AIR};
    TextureType deepType{AIR};
    int minY{0};
    int maxY{0};
    int clusterSize{0};
    int startX{0};
    int startY{0};
    int startZ{0};
    bool mountainOnly{false};
    bool accepted{false};
    std::vector<glm::ivec3> steps;
  };
  struct UndergroundDebugInfo
  {
    uint64_t openings{0};
    float siteX{0.f};
    float siteZ{0.f};
    float siteY{0.f};
    uint32_t siteHash{0};
    float tunnelBias{0.f};
    float chamberBias{0.f};
    worldgen::GeologyProvince dominant{worldgen::GeologyProvince::Sedimentary};
  };
  static float sampleCoarseUndergroundForTest(const float *values, int localX, int worldY, int localZ);
  void fillCoarseSpaghettiAForTest(int chunkX, int chunkZ, std::vector<float> &out) const;
  OreWalkTrace traceOreCandidateForTest(size_t oreIndex, int cellX, int cellZ, int candidateIndex) const;
  UndergroundDebugInfo undergroundInfoForTest(int worldX, int worldZ) const;
  static void validateOreConfigForTest(int clusterSize, int minHeight, int maxHeight);

  // Generation parameters
  int m_seed;
  TerrainGenerationProfile *m_activeProfile{nullptr};
  std::vector<worldgen::AcceptedTreeAnchor> *m_activeAnchorSink{nullptr};
  worldgen::StructuralOccupancyStats *m_activeOccupancyStats{nullptr};

  // Biome configurations (static)
  static std::array<BiomeConfig, BIOME_COUNT> s_biomeConfigs;
  // Lazily fills s_biomeConfigs exactly once; std::call_once is the single
  // synchronization mechanism, so this is safe to call from any thread.
  static void initBiomeConfigs();
  // =============================================
  // SETUP METHODS
  // =============================================
  void setupNoiseGenerators();
  void setupTerrainNoise();
  void setupBiomeNoise();
  void setupCaveNoise();
  void setupVegetationNoise();
  void setupOres();

  // =============================================
  // GENERATION METHODS
  // =============================================

  // Core terrain generation
  template<bool Audit>
  void prepareCaveLakes(int chunkX, int chunkZ, int yMin, int ySize);
  void generateChunkBatch(const ChunkGenerationTarget &chunkData, int chunkX, int chunkZ);
  void generateChunkBorders(const ChunkGenerationTarget &chunkData, int chunkX, int chunkZ);

  ReliefSample reliefAt(int x, int z, float *humidity = nullptr) const;
  auto drainage() const;
  static ReliefSample composeRelief(float continental, float uplift, float fragmentation,
                                    float erosion, float peaksValleys, float axis,
                                    float weirdness, float temperature, float humidity);
  void applyCanonicalErosion(float *heightMap, int width, int height, float *tempBuffer = nullptr) const;

  // Shared canonical column pipeline stages
  struct TerrainColumnBuffers
  {
    float *continental{nullptr};
    float *erosion{nullptr};
    float *peaksValleys{nullptr};
    float *ridge{nullptr}; // ridge axis until relief, flora after climate
    float *temperature{nullptr}; // local -> regional
    float *humidity{nullptr}; // local -> base -> bank-enriched
    float *weirdness{nullptr};
    float *river{nullptr}; // uplift -> regional air -> stage/bank
    float *heightMap{nullptr};
    float *erosionTemp{nullptr}; // fragmentation -> thermal scratch -> regional moisture -> pre-cut height
  };

  void sampleTerrainColumnFields(
      const TerrainColumnBuffers &buffers,
      int extStartX, int extStartZ,
      int extWidth, int extHeight) const;

  void calculateTerrainHeights(
      const TerrainColumnBuffers &buffers,
      int extWidth, int extHeight) const;

  void shapeRivers(const TerrainColumnBuffers &buffers, int x, int z, int w, int h,
                   DrainageSamples *samples = nullptr) const;

  BiomeType evaluateBiomeAt(
      const TerrainColumnBuffers &buffers,
      int extIndex) const;

  TerrainSample evaluateSampleAt(
      const TerrainColumnBuffers &buffers,
      int extIndex, int x, int z) const;

  SurfaceContext evaluateSurfaceContextAt(
      const TerrainColumnBuffers &buffers,
      int extIndex, int stride, int x, int z) const;

  size_t sampleSparseDiamondTile(const int *colX, int tw,
                                 const int *colZ, int th,
                                 BiomeRegionScratch &bufs) const;

  template <int Halo = 2, typename OutElem, typename EvalDenseFn, typename EvalFallbackFn>
  bool sampleRegionTileImpl(const BiomeRegionGrid &grid,
                            const BiomeRegionTile &tile,
                            std::vector<OutElem> &out,
                            BiomeRegionScratch *scratch,
                            const BiomeCancelCheck &shouldCancel,
                            BiomeRegionStats *outStats,
                            EvalDenseFn &&evalDense,
                            EvalFallbackFn &&evalFallback) const;

  // Canonical column biome evaluation primitive (5x5 halo window at
  // step = 1.0f). Private: external callers must use getBiomeAt().
  BiomeType evaluateBiomeColumn(int worldX, int worldZ) const;

  // Vegetation generation
  struct SurfaceMaterial
  {
    BiomeType community;
    bool sediment{false};
  };
  static BiomeType resolveSurfaceBiome(
      BiomeType biome, int height, float altitude,
      float temperature, float humidity, float erosion,
      float flora, float weirdness, uint32_t hash);
  static SurfaceMaterial resolveSurfaceMaterial(
      BiomeType biome, BiomeType surfaceBiome, int height,
      float humidity, float river, uint32_t hash);
  static SurfaceMaterial surfaceMaterial(int i, int x, int z, int seed);
  struct VegHaloCtx;
  void placeBoulder(const ChunkGenerationTarget &, int x, int y, int z, TextureType rock,
                    int radius, const worldgen::SupportGrid5x5 &support);
  std::optional<Landmark> resolveLandmark(int cx, int cz, bool &structuralReject, Landmark *candidate = nullptr) const;
  bool validateArch(const Landmark &p) const;
  std::optional<Landmark> nearbyLandmark(int chunkX, int chunkZ) const;
  void generateLandmark(const ChunkGenerationTarget &data, int chunkX, int chunkZ,
                        const Landmark &plan, const VegHaloCtx &background);
  void generateVegetation(const ChunkGenerationTarget &chunkData, int chunkX, int chunkZ,
                          const Landmark *plan);
  int placeFeatureFamily(const ChunkGenerationTarget &chunkData, int localX, int localZ,
                         int baseY, worldgen::FeatureFamily family, worldgen::TreeAgeClass age,
                         int worldX, int worldZ, uint32_t hash,
                         const worldgen::SupportGrid5x5 *support = nullptr,
                         const worldgen::HaloQueryFn *halo = nullptr);
  void placeTree(const ChunkGenerationTarget &chunkData, int localX, int localZ, int baseY, BiomeType biome, int worldX, int worldZ);
  int placeOakTree(const ChunkGenerationTarget &chunkData, int localX, int localZ, int baseY, int worldX, int worldZ,
                   worldgen::TreeAgeClass age = worldgen::TreeAgeClass::Standard, const worldgen::SupportGrid5x5 *support = nullptr,
                   const worldgen::HaloQueryFn *halo = nullptr);
  int placeMatureOakTree(const ChunkGenerationTarget &chunkData, int localX, int localZ, int baseY, int worldX, int worldZ,
                         uint32_t hash, const worldgen::SupportGrid5x5 *support = nullptr,
                         const worldgen::HaloQueryFn *halo = nullptr);
  int placeBirchTree(const ChunkGenerationTarget &chunkData, int localX, int localZ, int baseY, int worldX, int worldZ,
                     worldgen::TreeAgeClass age = worldgen::TreeAgeClass::Standard, const worldgen::SupportGrid5x5 *support = nullptr,
                     const worldgen::HaloQueryFn *halo = nullptr);
  int placeMatureBirchTree(const ChunkGenerationTarget &chunkData, int localX, int localZ, int baseY, int worldX, int worldZ,
                           uint32_t hash, const worldgen::SupportGrid5x5 *support = nullptr,
                           const worldgen::HaloQueryFn *halo = nullptr);
  int placeSpruceTree(const ChunkGenerationTarget &chunkData, int localX, int localZ, int baseY, int worldX, int worldZ,
                      worldgen::TreeAgeClass age = worldgen::TreeAgeClass::Standard, const worldgen::SupportGrid5x5 *support = nullptr,
                      const worldgen::HaloQueryFn *halo = nullptr);
  int placeMatureSpruceTree(const ChunkGenerationTarget &chunkData, int localX, int localZ, int baseY, int worldX, int worldZ,
                            uint32_t hash, const worldgen::SupportGrid5x5 *support = nullptr,
                            const worldgen::HaloQueryFn *halo = nullptr);
  int placeJungleTree(const ChunkGenerationTarget &chunkData, int localX, int localZ, int baseY, int worldX, int worldZ,
                      worldgen::TreeAgeClass age = worldgen::TreeAgeClass::Standard, const worldgen::SupportGrid5x5 *support = nullptr,
                      const worldgen::HaloQueryFn *halo = nullptr);
  int placeMatureJungleTree(const ChunkGenerationTarget &chunkData, int localX, int localZ, int baseY, int worldX, int worldZ,
                            uint32_t hash, const worldgen::SupportGrid5x5 *support = nullptr,
                            const worldgen::HaloQueryFn *halo = nullptr);
  int placeAcaciaTree(const ChunkGenerationTarget &chunkData, int localX, int localZ, int baseY, int worldX, int worldZ,
                      worldgen::TreeAgeClass age = worldgen::TreeAgeClass::Standard, const worldgen::SupportGrid5x5 *support = nullptr,
                      const worldgen::HaloQueryFn *halo = nullptr);
  int placeMatureAcaciaTree(const ChunkGenerationTarget &chunkData, int localX, int localZ, int baseY, int worldX, int worldZ,
                            uint32_t hash, const worldgen::SupportGrid5x5 *support = nullptr,
                            const worldgen::HaloQueryFn *halo = nullptr);
  int placeDarkOakTree(const ChunkGenerationTarget &chunkData, int localX, int localZ, int baseY, int worldX, int worldZ,
                       worldgen::TreeAgeClass age = worldgen::TreeAgeClass::Standard, const worldgen::SupportGrid5x5 *support = nullptr,
                       const worldgen::HaloQueryFn *halo = nullptr);
  int placeMatureDarkOakTree(const ChunkGenerationTarget &chunkData, int localX, int localZ, int baseY, int worldX, int worldZ,
                             uint32_t hash, const worldgen::SupportGrid5x5 *support = nullptr,
                             const worldgen::HaloQueryFn *halo = nullptr);
  int placeCherryTree(const ChunkGenerationTarget &chunkData, int localX, int localZ, int baseY, int worldX, int worldZ,
                      worldgen::TreeAgeClass age = worldgen::TreeAgeClass::Standard, const worldgen::SupportGrid5x5 *support = nullptr,
                      const worldgen::HaloQueryFn *halo = nullptr);
  int placeMatureCherryTree(const ChunkGenerationTarget &chunkData, int localX, int localZ, int baseY, int worldX, int worldZ,
                            uint32_t hash, const worldgen::SupportGrid5x5 *support = nullptr,
                            const worldgen::HaloQueryFn *halo = nullptr);
  int placeRedwoodTree(const ChunkGenerationTarget &chunkData, int localX, int localZ, int baseY, int worldX, int worldZ,
                       worldgen::TreeAgeClass age = worldgen::TreeAgeClass::Standard, const worldgen::SupportGrid5x5 *support = nullptr,
                       const worldgen::HaloQueryFn *halo = nullptr);
  int placeMatureRedwoodTree(const ChunkGenerationTarget &chunkData, int localX, int localZ, int baseY, int worldX, int worldZ,
                             uint32_t hash, const worldgen::SupportGrid5x5 *support = nullptr,
                             const worldgen::HaloQueryFn *halo = nullptr);
  int placePalmTree(const ChunkGenerationTarget &chunkData, int localX, int localZ, int baseY, int worldX, int worldZ,
                    const worldgen::SupportGrid5x5 *support = nullptr,
                    const worldgen::HaloQueryFn *halo = nullptr);
  int placeMangroveTree(const ChunkGenerationTarget &chunkData, int localX, int localZ, int baseY, int worldX, int worldZ,
                        worldgen::TreeAgeClass age = worldgen::TreeAgeClass::Standard, const worldgen::SupportGrid5x5 *support = nullptr,
                        const worldgen::HaloQueryFn *halo = nullptr);
  int placeMatureMangroveTree(const ChunkGenerationTarget &chunkData, int localX, int localZ, int baseY, int worldX, int worldZ,
                              uint32_t hash, const worldgen::SupportGrid5x5 *support = nullptr,
                              const worldgen::HaloQueryFn *halo = nullptr);
  int placeBamboo(const ChunkGenerationTarget &chunkData, int localX, int localZ, int baseY, int worldX, int worldZ,
                  const worldgen::SupportGrid5x5 *support = nullptr,
                  const worldgen::HaloQueryFn *halo = nullptr);
  int placeGiantMushroom(const ChunkGenerationTarget &chunkData, int localX, int localZ, int baseY, int worldX, int worldZ,
                         const worldgen::SupportGrid5x5 *support = nullptr,
                         const worldgen::HaloQueryFn *halo = nullptr);
  int placeIceSpike(const ChunkGenerationTarget &chunkData, int localX, int localZ, int baseY, int worldX, int worldZ,
                    const worldgen::SupportGrid5x5 *support = nullptr,
                    const worldgen::HaloQueryFn *halo = nullptr);

  // Per-tree deterministic RNG from world position
  static inline uint32_t treeHash(int worldX, int worldZ, int seed)
  {
    return worldgen::featureHash(worldX, worldZ, seed);
  }

  struct ColumnVoxelContext
  {
    int terrainHeight;
    BiomeType biome;
    const BiomeConfig &config;
    BiomeType materialBiome;
    const BiomeConfig &materialConfig;
    float humidity;
    float slope;
    int waterLevel;
    bool sediment;
    const worldgen::GeologySample &geology;
    bool cliff;
    float snowLine;
    int effectiveSubsurfaceDepth;
    float exposedCliffThreshold;
  };
  ColumnVoxelContext makeColumnVoxelContext(int terrainHeight, BiomeType biome,
                                            float temperature, float humidity,
                                            float slope, SurfaceMaterial surface,
                                            int waterLevel,
                                            const worldgen::GeologySample &geology) const;
  static TextureType voxelTypeInColumn(const ColumnVoxelContext &ctx, int worldY, float density);

  // Voxel type determination (slope = max |height delta| to 4 neighbors, for rock exposure)
  TextureType getVoxelTypeAt(int worldX, int worldY, int worldZ, int terrainHeight, BiomeType biome, float temperature, float humidity, float slope, float density, SurfaceMaterial surface, int waterLevel, const worldgen::GeologySample &geology) const;

  // =============================================
  // UTILITY FUNCTIONS
  // =============================================
  inline int getVoxelIndex(int x, int y, int z) const
  {
    return y * CHUNK_SIZE * CHUNK_SIZE + z * CHUNK_SIZE + x;
  }

  inline int getColumnIndex(int x, int z) const
  {
    return z * CHUNK_SIZE + x;
  }

  // Spatial chunk+shell clipping helper; delegates replacement filtering to VoxelReplacePolicy.
  inline bool setVoxelWithPolicy(const ChunkGenerationTarget &data, int x, int y, int z,
                                 TextureType type, worldgen::VoxelReplacePolicy policy)
  {
    if (data.attemptRecorder && data.attemptRecorder->onAttempt)
      data.attemptRecorder->onAttempt(data.attemptRecorder->ctx, x, y, z, type);
    if (x < -1 || x > CHUNK_SIZE || z < -1 || z > CHUNK_SIZE || y < 0 || y >= CHUNK_HEIGHT)
      return false;
    const auto old = featureVoxel(data, x, y, z);
    if (!worldgen::canReplaceVoxel(old, policy))
      return false;
    if (x >= 0 && x < CHUNK_SIZE && z >= 0 && z < CHUNK_SIZE)
      data.voxels[getVoxelIndex(x, y, z)].type = static_cast<uint8_t>(type);
    else
      data.borders->mutableAt(x, y, z) = static_cast<uint8_t>(type);
    return true;
  }

  // A feature writes the core and its meshing shell through the same path.
  inline bool setVoxelSafe(const ChunkGenerationTarget &data, int x, int y, int z, TextureType type)
  {
    if (x < -1 || x > CHUNK_SIZE || z < -1 || z > CHUNK_SIZE || y < 0 || y >= CHUNK_HEIGHT)
      return false;
    const auto old = featureVoxel(data, x, y, z);
    if (blockIsLeaves(type) && old != AIR && !blockIsLeaves(old)) return false;
    if (x >= 0 && x < CHUNK_SIZE && z >= 0 && z < CHUNK_SIZE)
      data.voxels[getVoxelIndex(x, y, z)].type = static_cast<uint8_t>(type);
    else
      data.borders->mutableAt(x, y, z) = static_cast<uint8_t>(type);
    return true;
  }
  inline TextureType featureVoxel(const ChunkGenerationTarget &data, int x, int y, int z) const
  {
    if (y < 0 || y >= CHUNK_HEIGHT) return AIR;
    if (x >= 0 && x < CHUNK_SIZE && z >= 0 && z < CHUNK_SIZE)
      return static_cast<TextureType>(data.voxels[getVoxelIndex(x, y, z)].type);
    return static_cast<TextureType>(data.borders->at(x, y, z));
  }

  // Chunk-independent structural availability & spine pre-validation helpers (P2-01, P2-02, P2-03).
  inline bool canOccupyStructural(const ChunkGenerationTarget &data,
                                  const worldgen::HaloQueryFn *halo,
                                  int px, int py, int pz,
                                  TextureType selfType,
                                  worldgen::VoxelReplacePolicy policy) const
  {
    if (py < 0 || py >= CHUNK_HEIGHT)
      return false;
    if (halo)
    {
      if (selfType != AIR && halo->matchesBlock(px, py, pz, selfType))
        return true;
      return halo->available(px, py, pz, policy);
    }
    if (px < -1 || px > CHUNK_SIZE || pz < -1 || pz > CHUNK_SIZE)
      return true;
    const auto old = featureVoxel(data, px, py, pz);
    if (selfType != AIR && old == selfType)
      return true;
    return worldgen::canReplaceVoxel(old, policy);
  }

  inline bool validateVerticalTrunk(const ChunkGenerationTarget &data,
                                    const worldgen::HaloQueryFn *halo,
                                    int px, int baseY, int pz,
                                    int startRelY, int topRelY,
                                    TextureType logType,
                                    worldgen::VoxelReplacePolicy policy) const
  {
    for (int y = startRelY; y < topRelY; ++y)
    {
      if (!canOccupyStructural(data, halo, px, baseY + y, pz, logType, policy))
        return false;
    }
    return true;
  }

  inline bool validateTwoByTwoTrunk(const ChunkGenerationTarget &data,
                                    const worldgen::HaloQueryFn *halo,
                                    int px, int baseY, int pz,
                                    const worldgen::SupportGrid5x5 &sg,
                                    int minAllowedY, int colTopMain, int colTopOther,
                                    TextureType logType) const
  {
    for (int dz = 0; dz <= 1; ++dz)
      for (int dx = 0; dx <= 1; ++dx)
      {
        const auto &cell = sg.at(dx, dz);
        if (!cell.valid())
          return false;
        const int sY = std::max(minAllowedY, static_cast<int>(cell.deltaY) + 1);
        const int cTop = (dx == 0 && dz == 0) ? colTopMain : colTopOther;
        if (!validateVerticalTrunk(data, halo, px + dx, baseY, pz + dz,
                                   sY, cTop, logType, worldgen::VoxelReplacePolicy::DryWood))
          return false;
      }
    return true;
  }

  void placeMatureTree(const ChunkGenerationTarget &, int, int, int, BiomeType, uint32_t);
};
