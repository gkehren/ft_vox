#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

#include <Block/BlockTraits.hpp>
#include <Chunk/TerrainProfiles.hpp>
#include <utils.hpp>

namespace worldgen
{

// Shared feature placement contract (Epic #338 Phase G / #345, coordinated with Phase H / #346).
//
// PlacementScope distinguishes features evaluated inside the fixed chunk halo
// (horizontalReach <= maxFeatureRadius == 8, EXT_SIZE == 56) from rare large
// landmarks (Phase H) that use a dedicated regional volume path so rare large
// features never inflate the per-chunk halo for ordinary terrain.
enum class PlacementScope : uint8_t
{
    ChunkHalo = 0,
    RegionalVolume = 1,
};

// Explicit support policy per feature family (WG-26).
enum class SupportPolicy : uint8_t
{
    DrySoil = 0,      // Dry land above waterLevel, plantable non-sand soil
    OasisSand = 1,    // Dry land above waterLevel, allows SAND + plantable soil (not RED_SAND)
    ShallowWater = 2, // Dry wetland soil OR submerged 1..3 blocks under WATER over seated bed
    FungalGround = 3, // Dry land above waterLevel, plantable non-sand soil
    AridSand = 4,     // Dry land above waterLevel, blockIsCactusGround
    GlacialIce = 5,   // Dry land above waterLevel, SNOW / PACKED_ICE / BLUE_ICE / ICE
    SubmergedBed = 6, // Underwater solid bed below waterLevel - 2
};

// Age / stature class selected by multi-scale stand composition + candidate hash.
enum class TreeAgeClass : uint8_t
{
    Young = 0,
    Standard = 1,
    Tall = 2,
    OldGrowth = 3,
};

// Complete per-family feature catalog with declared horizontal/vertical reach,
// slope limit, competition spacing, priority tier, support policy and scope.
enum class FeatureFamily : uint8_t
{
    Oak = 0,
    MatureOak,
    Birch,
    MatureBirch,
    Spruce,
    MatureSpruce,
    Redwood,
    MatureRedwood,
    DarkOak,
    MatureDarkOak,
    Cherry,
    MatureCherry,
    Acacia,
    MatureAcacia,
    Jungle,
    MatureJungle,
    Mangrove,
    MatureMangrove,
    Palm,
    Bamboo,
    GiantMushroom,
    IceSpike,
    CoralCluster,
    Boulder,
    FallenLog,
    Bush,
    Cactus,
    Count
};

inline constexpr size_t kFeatureFamilyCount = static_cast<size_t>(FeatureFamily::Count);

struct FeatureSpec
{
    int minX;
    int maxX;
    int minZ;
    int maxZ;
    int minY; // Lowest voxel offset relative to anchor baseY (negative for buttresses/roots)
    int maxY; // Highest voxel offset relative to anchor baseY
    float maxSlope;
    int minSpacing;       // Matern Type II minimum center-to-center distance (<= 7 for 1-hop halo)
    uint8_t priorityTier; // Higher wins deterministic competition (Phase H landmarks >= 4)
    SupportPolicy support;
    PlacementScope scope;
};

inline constexpr int kMaxCompetitionRadius = 7;
static_assert(kMaxCompetitionRadius <= maxFeatureRadius,
              "1-hop competition radius must fit inside EXT_CORE_OFFSET without halo inflation");

inline constexpr std::array<FeatureSpec, kFeatureFamilyCount> kFeatureSpecs = {{
    // minX, maxX, minZ, maxZ, minY, maxY, maxSlope, minSpacing, tier, support, scope
    {-3, 3, -3, 3, -1, 11, 2.5f, 4, 1, SupportPolicy::DrySoil,      PlacementScope::ChunkHalo}, // Oak
    {-7, 7, -7, 7, -1, 21, 1.5f, 7, 3, SupportPolicy::DrySoil,      PlacementScope::ChunkHalo}, // MatureOak
    {-2, 2, -2, 2, -1, 12, 2.5f, 3, 1, SupportPolicy::DrySoil,      PlacementScope::ChunkHalo}, // Birch
    {-4, 4, -4, 4, -1, 18, 2.0f, 5, 3, SupportPolicy::DrySoil,      PlacementScope::ChunkHalo}, // MatureBirch
    {-4, 4, -4, 4, -1, 16, 2.5f, 4, 1, SupportPolicy::DrySoil,      PlacementScope::ChunkHalo}, // Spruce
    {-5, 6, -5, 6, -1, 28, 2.0f, 6, 3, SupportPolicy::DrySoil,      PlacementScope::ChunkHalo}, // MatureSpruce
    {-4, 5, -4, 5, -1, 27, 2.0f, 5, 2, SupportPolicy::DrySoil,      PlacementScope::ChunkHalo}, // Redwood
    {-5, 6, -5, 6, -1, 38, 1.5f, 7, 3, SupportPolicy::DrySoil,      PlacementScope::ChunkHalo}, // MatureRedwood
    {-4, 5, -4, 5, -1, 12, 2.0f, 5, 2, SupportPolicy::DrySoil,      PlacementScope::ChunkHalo}, // DarkOak
    {-6, 7, -6, 7, -1, 18, 1.5f, 7, 3, SupportPolicy::DrySoil,      PlacementScope::ChunkHalo}, // MatureDarkOak
    {-5, 5, -5, 5, -1, 11, 2.5f, 4, 1, SupportPolicy::DrySoil,      PlacementScope::ChunkHalo}, // Cherry
    {-6, 6, -6, 6, -1, 16, 1.5f, 6, 3, SupportPolicy::DrySoil,      PlacementScope::ChunkHalo}, // MatureCherry
    {-5, 5, -5, 5, -1, 10, 2.5f, 4, 1, SupportPolicy::DrySoil,      PlacementScope::ChunkHalo}, // Acacia
    {-7, 7, -7, 7, -1, 16, 1.5f, 7, 3, SupportPolicy::DrySoil,      PlacementScope::ChunkHalo}, // MatureAcacia
    {-5, 5, -5, 5, -1, 19, 2.5f, 4, 2, SupportPolicy::DrySoil,      PlacementScope::ChunkHalo}, // Jungle
    {-7, 8, -7, 8, -1, 31, 1.5f, 7, 3, SupportPolicy::DrySoil,      PlacementScope::ChunkHalo}, // MatureJungle
    {-5, 5, -5, 5, -5, 16, 2.0f, 5, 2, SupportPolicy::ShallowWater, PlacementScope::ChunkHalo}, // Mangrove
    {-6, 6, -6, 6, -6, 20, 1.5f, 6, 3, SupportPolicy::ShallowWater, PlacementScope::ChunkHalo}, // MatureMangrove
    {-5, 5, -5, 5, -1, 14, 2.0f, 4, 1, SupportPolicy::OasisSand,    PlacementScope::ChunkHalo}, // Palm
    {-1, 1, -1, 1,  0, 16, 2.5f, 2, 0, SupportPolicy::DrySoil,      PlacementScope::ChunkHalo}, // Bamboo
    {-4, 4, -4, 4, -1, 12, 2.0f, 5, 2, SupportPolicy::FungalGround, PlacementScope::ChunkHalo}, // GiantMushroom
    {-2, 2, -2, 2, -1, 26, 1.5f, 4, 2, SupportPolicy::GlacialIce,   PlacementScope::ChunkHalo}, // IceSpike
    {-1, 1, -1, 1,  0,  4, 2.5f, 2, 0, SupportPolicy::SubmergedBed, PlacementScope::ChunkHalo}, // CoralCluster
    {-2, 2, -2, 2, -1,  3, 1.5f, 3, 0, SupportPolicy::DrySoil,      PlacementScope::ChunkHalo}, // Boulder
    { 0, 4,  0, 4,  0,  1, 1.5f, 3, 0, SupportPolicy::DrySoil,      PlacementScope::ChunkHalo}, // FallenLog
    {-1, 1, -1, 1,  0,  2, 1.5f, 2, 0, SupportPolicy::DrySoil,      PlacementScope::ChunkHalo}, // Bush
    { 0, 0,  0, 0,  0,  5, 1.5f, 2, 0, SupportPolicy::AridSand,     PlacementScope::ChunkHalo}, // Cactus
}};

inline constexpr const FeatureSpec &featureSpec(FeatureFamily family)
{
    return kFeatureSpecs[static_cast<size_t>(family)];
}

inline constexpr int horizontalReach(const FeatureSpec &spec)
{
    const int rx = (-spec.minX > spec.maxX) ? -spec.minX : spec.maxX;
    const int rz = (-spec.minZ > spec.maxZ) ? -spec.minZ : spec.maxZ;
    return rx > rz ? rx : rz;
}

inline constexpr bool allChunkHaloSpecsFit()
{
    for (size_t i = 0; i < kFeatureFamilyCount; ++i)
    {
        const auto &s = kFeatureSpecs[i];
        if (s.scope == PlacementScope::ChunkHalo)
        {
            if (horizontalReach(s) > maxFeatureRadius)
                return false;
            if (s.minSpacing > kMaxCompetitionRadius)
                return false;
        }
        if (s.minX > s.maxX || s.minZ > s.maxZ || s.minY > s.maxY)
            return false;
    }
    return true;
}
static_assert(allChunkHaloSpecsFit(),
              "Every ChunkHalo FeatureSpec must fit within maxFeatureRadius and kMaxCompetitionRadius");

inline constexpr bool isMatureFamily(FeatureFamily family)
{
    switch (family)
    {
    case FeatureFamily::MatureOak:
    case FeatureFamily::MatureBirch:
    case FeatureFamily::MatureSpruce:
    case FeatureFamily::MatureRedwood:
    case FeatureFamily::MatureDarkOak:
    case FeatureFamily::MatureCherry:
    case FeatureFamily::MatureAcacia:
    case FeatureFamily::MatureJungle:
    case FeatureFamily::MatureMangrove:
        return true;
    default:
        return false;
    }
}

inline constexpr const char *featureFamilyName(FeatureFamily family)
{
    switch (family)
    {
    case FeatureFamily::Oak:            return "Oak";
    case FeatureFamily::MatureOak:      return "MatureOak";
    case FeatureFamily::Birch:          return "Birch";
    case FeatureFamily::MatureBirch:    return "MatureBirch";
    case FeatureFamily::Spruce:         return "Spruce";
    case FeatureFamily::MatureSpruce:   return "MatureSpruce";
    case FeatureFamily::Redwood:        return "Redwood";
    case FeatureFamily::MatureRedwood:  return "MatureRedwood";
    case FeatureFamily::DarkOak:        return "DarkOak";
    case FeatureFamily::MatureDarkOak:  return "MatureDarkOak";
    case FeatureFamily::Cherry:         return "Cherry";
    case FeatureFamily::MatureCherry:   return "MatureCherry";
    case FeatureFamily::Acacia:         return "Acacia";
    case FeatureFamily::MatureAcacia:   return "MatureAcacia";
    case FeatureFamily::Jungle:         return "Jungle";
    case FeatureFamily::MatureJungle:   return "MatureJungle";
    case FeatureFamily::Mangrove:       return "Mangrove";
    case FeatureFamily::MatureMangrove: return "MatureMangrove";
    case FeatureFamily::Palm:           return "Palm";
    case FeatureFamily::Bamboo:         return "Bamboo";
    case FeatureFamily::GiantMushroom:  return "GiantMushroom";
    case FeatureFamily::IceSpike:       return "IceSpike";
    case FeatureFamily::CoralCluster:   return "CoralCluster";
    case FeatureFamily::Boulder:        return "Boulder";
    case FeatureFamily::FallenLog:      return "FallenLog";
    case FeatureFamily::Bush:           return "Bush";
    case FeatureFamily::Cactus:         return "Cactus";
    default:                            return "Unknown";
    }
}

// Explicit soil/substrate support compatibility checks per SupportPolicy.
inline bool isDrySoilCompatible(TextureType ground, SupportPolicy policy)
{
    switch (policy)
    {
    case SupportPolicy::DrySoil:
    case SupportPolicy::FungalGround:
        return blockIsPlantableSurface(ground) && ground != SAND && ground != RED_SAND &&
               ground != PACKED_ICE;
    case SupportPolicy::OasisSand:
        return blockIsPlantableSurface(ground) && ground != RED_SAND && ground != PACKED_ICE;
    case SupportPolicy::ShallowWater:
        return ground == MUD || ground == MOSS_BLOCK || ground == GRASS_TOP ||
               ground == DIRT || ground == CLAY || ground == COARSE_DIRT ||
               ground == PODZOL;
    case SupportPolicy::AridSand:
        return blockIsCactusGround(ground);
    case SupportPolicy::GlacialIce:
        return ground == SNOW || blockIsIce(ground);
    case SupportPolicy::SubmergedBed:
        return false;
    default:
        return false;
    }
}

inline bool isShallowWaterBedCompatible(TextureType bed)
{
    return bed == MUD || bed == CLAY || bed == SAND || bed == GRAVEL ||
           bed == DIRT || bed == MOSS_BLOCK || bed == GRASS_TOP;
}

// Symmetric minimum horizontal center-to-center spacing between two candidates.
inline constexpr int pairMinSpacing(FeatureFamily a, FeatureFamily b)
{
    const int sa = featureSpec(a).minSpacing;
    const int sb = featureSpec(b).minSpacing;
    return sa > sb ? sa : sb;
}

// ============================================================================
// Multi-scale forest stand composition fields (stateless, zero worker cache).
// ============================================================================
struct ForestStandSample
{
    float macroCanopy{0.f};       // [-1, 1], ~220-block regional forest character
    float standDensity{0.5f};     // [0, 1], combined macro + meso (~68b) stand vigor
    float clearingFactor{0.f};    // [0, 1], coherent open forest glade/clearing signal
    float oldGrowthFactor{0.f};   // [0, 1], regional + local old-growth pocket concentration
    float speciesMix{0.f};        // [-1, 1], ~96-block dominant vs mixed species stand bias
    float ageBias{0.5f};          // [0, 1], continuous stand age/stature bias
    float understoryPatch{0.5f};  // [0, 1], ~22-block coherent fern/shrub/wildflower patch
};

namespace veg_detail
{

inline uint32_t mixVegHash(uint32_t h)
{
    h ^= h >> 16;
    h *= 0x7feb352du;
    h ^= h >> 15;
    h *= 0x846ca68bu;
    h ^= h >> 16;
    return h;
}

inline float latticeSigned(int ix, int iz, uint32_t salt)
{
    const uint32_t h = mixVegHash(salt ^ (static_cast<uint32_t>(ix) * 0x9e3779b9u)
                                       ^ (static_cast<uint32_t>(iz) * 0x85ebca6bu));
    return static_cast<float>(h & 0xFFFFu) * (2.f / 65535.f) - 1.f;
}

inline float quintic(float t)
{
    return t * t * t * (t * (t * 6.f - 15.f) + 10.f);
}

// Translation-invariant rotated C^2 quintic value noise using double-precision
// coordinate projection so negative and distant (±8M) coordinates stay exact.
inline float rotatedValueNoise(int worldX, int worldZ, double invScale,
                               double cosA, double sinA, uint32_t salt)
{
    const double wx = static_cast<double>(worldX);
    const double wz = static_cast<double>(worldZ);
    const double rx = (wx * cosA - wz * sinA) * invScale;
    const double rz = (wx * sinA + wz * cosA) * invScale;
    const double fx = std::floor(rx);
    const double fz = std::floor(rz);
    const int ix = static_cast<int>(fx);
    const int iz = static_cast<int>(fz);
    const float tx = quintic(static_cast<float>(rx - fx));
    const float tz = quintic(static_cast<float>(rz - fz));

    const float v00 = latticeSigned(ix,     iz,     salt);
    const float v10 = latticeSigned(ix + 1, iz,     salt);
    const float v01 = latticeSigned(ix,     iz + 1, salt);
    const float v11 = latticeSigned(ix + 1, iz + 1, salt);

    const float a = v00 + (v10 - v00) * tx;
    const float b = v01 + (v11 - v01) * tx;
    return a + (b - a) * tz;
}

} // namespace veg_detail

// Evaluate multi-scale forest stand composition at (worldX, worldZ).
// Independent of chunk borders, load order, and FastNoise grids; unaligned
// rotations avoid correlation with chunks, continents, drainage and geology.
inline ForestStandSample sampleForestStand(int worldX, int worldZ, int seed)
{
    const uint32_t s = static_cast<uint32_t>(seed);

    // Macro regional forest character (~224b), rotated by (7/25, 24/25).
    const float macro = veg_detail::rotatedValueNoise(
        worldX, worldZ, 1.0 / 224.0, 0.28, 0.96, s ^ 0x51a7c311u);

    // Meso stand & clearing field (~68b), rotated by (20/29, 21/29).
    const float meso = veg_detail::rotatedValueNoise(
        worldX, worldZ, 1.0 / 68.0, 20.0 / 29.0, 21.0 / 29.0, s ^ 0x9b3e174du);

    // Fine glade/understory modulation (~22b), rotated by (8/17, -15/17).
    const float fine = veg_detail::rotatedValueNoise(
        worldX, worldZ, 1.0 / 22.0, 8.0 / 17.0, -15.0 / 17.0, s ^ 0x2c6f8a93u);

    // Species stand dominance (~96b), rotated by (9/41, 40/41).
    const float speciesMacro = veg_detail::rotatedValueNoise(
        worldX, worldZ, 1.0 / 96.0, 9.0 / 41.0, 40.0 / 41.0, s ^ 0x7d4b5e29u);
    const float speciesDetail = veg_detail::rotatedValueNoise(
        worldX, worldZ, 1.0 / 32.0, 15.0 / 17.0, 8.0 / 17.0, s ^ 0xe194a26bu);

    // Clearing field: coherent open glades (roughly 18-45 blocks across) inside forests,
    // biased to appear more often where macro canopy is moderate rather than deep old-growth.
    const float clearingRaw = -meso - 0.30f * macro + 0.22f * fine;
    const float clearing = blend(0.28f, 0.72f, clearingRaw);

    // Stand vigor combines macro regional character and meso grove density, suppressed in clearings.
    const float rawVigor = 0.50f + 0.32f * macro + 0.36f * meso + 0.10f * fine;
    const float standDensity = std::clamp(rawVigor, 0.f, 1.f) * (1.f - 0.88f * clearing);

    // Old-growth pockets concentrate where both macro canopy and meso stand are strong.
    const float oldGrowthRaw = 0.55f * macro + 0.45f * meso - 0.40f * clearing;
    const float oldGrowth = blend(0.18f, 0.68f, oldGrowthRaw);

    // Stand age bias: older in dense interiors/old-growth, younger near clearings.
    const float ageBias = std::clamp(0.42f + 0.38f * oldGrowth + 0.20f * standDensity - 0.35f * clearing,
                                     0.f, 1.f);

    // Coherent understory patch: thrives in dappled shade, clearing edges, and moist pockets.
    const float clearingEdge = 4.f * clearing * (1.f - clearing); // peaks at 1.0 along glade rims
    const float understory = std::clamp(0.45f + 0.38f * fine + 0.22f * clearingEdge + 0.12f * oldGrowth,
                                        0.f, 1.f);

    ForestStandSample out{};
    out.macroCanopy = macro;
    out.standDensity = standDensity;
    out.clearingFactor = clearing;
    out.oldGrowthFactor = oldGrowth;
    out.speciesMix = std::clamp(0.75f * speciesMacro + 0.25f * speciesDetail, -1.f, 1.f);
    out.ageBias = ageBias;
    out.understoryPatch = understory;
    return out;
}

// Select dominant/mixed species family for a biome given stand composition,
// boreal affinity, and candidate hash. Preserves the existing biome catalog
// while producing recognizable species-dominant stands and mixed edges.
inline FeatureFamily selectTreeSpecies(BiomeType biome, const ForestStandSample &stand,
                                       float spruceBias, uint32_t speciesHash, bool mature)
{
    const float u = static_cast<float>(speciesHash & 65535u) / 65536.f;
    const float mix = stand.speciesMix; // [-1, 1]

    // Smooth boreal infiltration into temperate woodlands before the snow line.
    if ((biome == BIOME_FOREST || biome == BIOME_BIRCH_FOREST ||
         biome == BIOME_DARK_FOREST || biome == BIOME_AUTUMN_FOREST) &&
        spruceBias > 0.05f && u < spruceBias * 0.72f)
    {
        return mature ? FeatureFamily::MatureSpruce : FeatureFamily::Spruce;
    }

    switch (biome)
    {
    case BIOME_SNOWY_TAIGA:
    case BIOME_SNOWY_TUNDRA:
    case BIOME_SNOWY_MOUNTAINS:
        return mature ? FeatureFamily::MatureSpruce : FeatureFamily::Spruce;

    case BIOME_REDWOOD_FOREST:
        // Redwood groves with occasional tall spruce understory/companions
        if (mix < -0.45f && u < 0.25f && !mature)
            return FeatureFamily::Spruce;
        return mature ? FeatureFamily::MatureRedwood : FeatureFamily::Redwood;

    case BIOME_CHERRY_GROVE:
        // Cherry dominant, rare birch accent on grove edges
        if (mix < -0.55f && u < 0.14f && !mature)
            return FeatureFamily::Birch;
        return mature ? FeatureFamily::MatureCherry : FeatureFamily::Cherry;

    case BIOME_MOUNTAINS:
        // Spruce dominant on high/cool stands, oak/birch pockets in lower sheltered stands
        if (u < std::clamp(0.68f - 0.22f * mix, 0.35f, 0.90f))
            return mature ? FeatureFamily::MatureSpruce : FeatureFamily::Spruce;
        return mature ? FeatureFamily::MatureOak : FeatureFamily::Oak;

    case BIOME_BIRCH_FOREST:
    {
        // Birch-dominant stands (70-92%) with occasional oak companions
        const float birchShare = std::clamp(0.80f + 0.14f * mix, 0.62f, 0.94f);
        if (u < birchShare)
            return mature ? FeatureFamily::MatureBirch : FeatureFamily::Birch;
        return mature ? FeatureFamily::MatureOak : FeatureFamily::Oak;
    }

    case BIOME_DARK_FOREST:
    case BIOME_AUTUMN_FOREST:
    {
        // Coherent dark-oak groves vs mixed conifer/birch sub-stands
        const float darkOakShare = std::clamp(0.58f + 0.24f * mix, 0.32f, 0.85f);
        const float spruceShare = std::clamp(0.24f - 0.12f * mix, 0.08f, 0.40f);
        if (u < darkOakShare)
            return mature ? FeatureFamily::MatureDarkOak : FeatureFamily::DarkOak;
        if (u < darkOakShare + spruceShare)
            return mature ? FeatureFamily::MatureSpruce : FeatureFamily::Spruce;
        return mature ? FeatureFamily::MatureBirch : FeatureFamily::Birch;
    }

    case BIOME_FOREST:
    {
        // Distinct oak-dominant vs mixed oak-birch stands across regions
        const float oakShare = std::clamp(0.66f + 0.28f * mix, 0.32f, 0.92f);
        if (u < oakShare)
            return mature ? FeatureFamily::MatureOak : FeatureFamily::Oak;
        return mature ? FeatureFamily::MatureBirch : FeatureFamily::Birch;
    }

    case BIOME_JUNGLE:
        return mature ? FeatureFamily::MatureJungle : FeatureFamily::Jungle;

    case BIOME_MANGROVE_SWAMP:
        return mature ? FeatureFamily::MatureMangrove : FeatureFamily::Mangrove;

    case BIOME_BAMBOO_JUNGLE:
        // Dense bamboo culms with occasional emergent jungle trees for canopy structure
        if (mix > 0.35f && u < 0.12f)
            return mature ? FeatureFamily::MatureJungle : FeatureFamily::Jungle;
        return FeatureFamily::Bamboo;

    case BIOME_SAVANNA:
        return mature ? FeatureFamily::MatureAcacia : FeatureFamily::Acacia;

    case BIOME_OASIS:
        return FeatureFamily::Palm;

    case BIOME_SWAMP:
        // Classic swamp oaks with occasional mangrove edge in wettest warm pockets
        if (mix > 0.55f && u < 0.15f)
            return mature ? FeatureFamily::MatureMangrove : FeatureFamily::Mangrove;
        return mature ? FeatureFamily::MatureOak : FeatureFamily::Oak;

    case BIOME_MOOR:
        if (u < std::clamp(0.55f - 0.20f * mix, 0.30f, 0.80f))
            return FeatureFamily::Spruce;
        return FeatureFamily::Oak;

    case BIOME_MUSHROOM_FIELDS:
        return FeatureFamily::GiantMushroom;

    default:
        return mature ? FeatureFamily::MatureOak : FeatureFamily::Oak;
    }
}

inline TreeAgeClass selectTreeAgeClass(const ForestStandSample &stand, bool mature, uint32_t ageHash)
{
    if (mature)
        return TreeAgeClass::OldGrowth;
    const float u = static_cast<float>(ageHash & 65535u) / 65536.f;
    // Clearing edges and low-vigor stands produce more young trees; old-growth stands skew tall.
    const float youngThreshold = std::clamp(0.32f - 0.22f * stand.ageBias + 0.25f * stand.clearingFactor,
                                            0.08f, 0.55f);
    const float tallThreshold = std::clamp(0.74f - 0.24f * stand.oldGrowthFactor - 0.12f * stand.ageBias,
                                           0.40f, 0.88f);
    if (u < youngThreshold)
        return TreeAgeClass::Young;
    if (u >= tallThreshold)
        return TreeAgeClass::Tall;
    return TreeAgeClass::Standard;
}

} // namespace worldgen
