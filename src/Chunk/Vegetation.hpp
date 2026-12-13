#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>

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

// Placement / competition pipeline ownership per feature family (P2-04).
// Only MaternTypeII families participate in 1-hop Matern Type II spacing;
// LocalGroundPass features use deterministic local support & voxel checks
// after trees so they never overwrite trunks or compete artificially.
enum class CompetitionMode : uint8_t
{
    MaternTypeII = 0,
    LocalGroundPass = 1,
};

// Explicit support policy per feature family (WG-26, P2-01, P2-04).
enum class SupportPolicy : uint8_t
{
    DrySoil = 0,      // Dry land above waterLevel, plantable non-sand/non-ice soil
    OasisSand = 1,    // Dry land above waterLevel, allows SAND + plantable soil (not RED_SAND/PACKED_ICE)
    ShallowWater = 2, // Non-river dry wetland soil OR submerged 1..3 blocks under WATER over seated bed
    FungalGround = 3, // Dry land above waterLevel, plantable non-sand/non-ice soil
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

// Complete per-family feature catalog (27 families) with declared anchor-relative
// horizontal/vertical reach, slope limit, competition mode & spacing, priority
// tier, support policy and scope.
//
// Uniform anchor convention:
// - Trees & vertical dry features: anchorY = supportY + 1 (first air voxel above ground).
// - Submerged mangroves: anchorY = waterLevel + 1 (first air voxel above water surface);
//   stilt roots descend down to supportY + 1 within [minY, 0].
// - Ground props (Boulder, CoralCluster, FallenLog, Bush, Cactus): anchorY = supportY
//   for buried-base Boulder/CoralCluster, or supportY + 1 for surface-resting props.
//
// Voxel replacement contract:
// - Leaves only replace AIR or existing leaves (never logs, water, or terrain).
// - Dry wood/roots replace AIR, leaves, or non-solid ground plants (never solid terrain or water).
// - ShallowWater mangrove roots may additionally replace WATER/SEAGRASS/KELP in non-river
//   columns, always resting on a verified solid bed without breaching bed seals.
// - Ground props run after trees and never overwrite tree trunks or canopies.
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
    int minY; // Lowest voxel offset relative to anchorY (negative for seated slopes/buttresses/roots)
    int maxY; // Highest voxel offset relative to anchorY
    float maxSlope;
    int minSpacing;       // Matern Type II minimum center-to-center distance (<= 7; 0 for LocalGroundPass)
    uint8_t priorityTier; // Higher wins deterministic competition (Phase H landmarks >= 4)
    SupportPolicy support;
    PlacementScope scope;
    CompetitionMode competition;
};

inline constexpr int kMaxCompetitionRadius = 7;
static_assert(kMaxCompetitionRadius <= maxFeatureRadius,
              "1-hop competition radius must fit inside EXT_CORE_OFFSET without halo inflation");

inline constexpr std::array<FeatureSpec, kFeatureFamilyCount> kFeatureSpecs = {{
    // minX, maxX, minZ, maxZ, minY, maxY, maxSlope, minSpacing, tier, support, scope, competition
    {-3, 3, -3, 3, -1, 11, 2.5f, 4, 1, SupportPolicy::DrySoil,      PlacementScope::ChunkHalo, CompetitionMode::MaternTypeII},    // Oak
    {-7, 7, -7, 7, -1, 21, 1.5f, 7, 3, SupportPolicy::DrySoil,      PlacementScope::ChunkHalo, CompetitionMode::MaternTypeII},    // MatureOak
    {-2, 2, -2, 2, -1, 12, 2.5f, 3, 1, SupportPolicy::DrySoil,      PlacementScope::ChunkHalo, CompetitionMode::MaternTypeII},    // Birch
    {-4, 4, -4, 4, -1, 18, 2.0f, 5, 3, SupportPolicy::DrySoil,      PlacementScope::ChunkHalo, CompetitionMode::MaternTypeII},    // MatureBirch
    {-4, 4, -4, 4, -1, 16, 2.5f, 4, 1, SupportPolicy::DrySoil,      PlacementScope::ChunkHalo, CompetitionMode::MaternTypeII},    // Spruce
    {-5, 6, -5, 6, -1, 28, 2.0f, 6, 3, SupportPolicy::DrySoil,      PlacementScope::ChunkHalo, CompetitionMode::MaternTypeII},    // MatureSpruce
    {-4, 5, -4, 5, -1, 27, 2.0f, 5, 2, SupportPolicy::DrySoil,      PlacementScope::ChunkHalo, CompetitionMode::MaternTypeII},    // Redwood
    {-5, 6, -5, 6, -1, 38, 1.5f, 7, 3, SupportPolicy::DrySoil,      PlacementScope::ChunkHalo, CompetitionMode::MaternTypeII},    // MatureRedwood
    {-4, 5, -4, 5, -1, 12, 2.0f, 5, 2, SupportPolicy::DrySoil,      PlacementScope::ChunkHalo, CompetitionMode::MaternTypeII},    // DarkOak
    {-6, 7, -6, 7, -1, 18, 1.5f, 7, 3, SupportPolicy::DrySoil,      PlacementScope::ChunkHalo, CompetitionMode::MaternTypeII},    // MatureDarkOak
    {-5, 5, -5, 5, -1, 11, 2.5f, 4, 1, SupportPolicy::DrySoil,      PlacementScope::ChunkHalo, CompetitionMode::MaternTypeII},    // Cherry
    {-6, 6, -6, 6, -1, 16, 1.5f, 6, 3, SupportPolicy::DrySoil,      PlacementScope::ChunkHalo, CompetitionMode::MaternTypeII},    // MatureCherry
    {-5, 5, -5, 5, -1, 10, 2.5f, 4, 1, SupportPolicy::DrySoil,      PlacementScope::ChunkHalo, CompetitionMode::MaternTypeII},    // Acacia
    {-7, 7, -7, 7, -1, 16, 1.5f, 7, 3, SupportPolicy::DrySoil,      PlacementScope::ChunkHalo, CompetitionMode::MaternTypeII},    // MatureAcacia
    {-5, 5, -5, 5, -1, 19, 2.5f, 4, 2, SupportPolicy::DrySoil,      PlacementScope::ChunkHalo, CompetitionMode::MaternTypeII},    // Jungle
    {-7, 8, -7, 8, -1, 31, 1.5f, 7, 3, SupportPolicy::DrySoil,      PlacementScope::ChunkHalo, CompetitionMode::MaternTypeII},    // MatureJungle
    {-5, 5, -5, 5, -5, 16, 2.0f, 5, 2, SupportPolicy::ShallowWater, PlacementScope::ChunkHalo, CompetitionMode::MaternTypeII},    // Mangrove
    {-6, 6, -6, 6, -6, 20, 1.5f, 6, 3, SupportPolicy::ShallowWater, PlacementScope::ChunkHalo, CompetitionMode::MaternTypeII},    // MatureMangrove
    {-5, 5, -5, 5, -1, 14, 2.0f, 4, 1, SupportPolicy::OasisSand,    PlacementScope::ChunkHalo, CompetitionMode::MaternTypeII},    // Palm
    {-1, 1, -1, 1,  0, 15, 2.5f, 2, 0, SupportPolicy::DrySoil,      PlacementScope::ChunkHalo, CompetitionMode::MaternTypeII},    // Bamboo
    {-4, 4, -4, 4, -1, 12, 2.0f, 5, 2, SupportPolicy::FungalGround, PlacementScope::ChunkHalo, CompetitionMode::MaternTypeII},    // GiantMushroom
    {-2, 2, -2, 2,  0, 25, 1.5f, 0, 0, SupportPolicy::GlacialIce,   PlacementScope::ChunkHalo, CompetitionMode::LocalGroundPass}, // IceSpike
    {-1, 1, -1, 1,  0,  4, 2.5f, 0, 0, SupportPolicy::SubmergedBed, PlacementScope::ChunkHalo, CompetitionMode::LocalGroundPass}, // CoralCluster
    {-2, 2, -2, 2, -1,  3, 1.5f, 0, 0, SupportPolicy::DrySoil,      PlacementScope::ChunkHalo, CompetitionMode::LocalGroundPass}, // Boulder
    { 0, 3,  0, 3,  0,  0, 1.5f, 0, 0, SupportPolicy::DrySoil,      PlacementScope::ChunkHalo, CompetitionMode::LocalGroundPass}, // FallenLog
    {-1, 1, -1, 1,  0,  0, 1.5f, 0, 0, SupportPolicy::DrySoil,      PlacementScope::ChunkHalo, CompetitionMode::LocalGroundPass}, // Bush
    { 0, 0,  0, 0,  0,  4, 1.5f, 0, 0, SupportPolicy::AridSand,     PlacementScope::ChunkHalo, CompetitionMode::LocalGroundPass}, // Cactus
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
            if (s.competition == CompetitionMode::MaternTypeII &&
                (s.minSpacing <= 0 || s.minSpacing > kMaxCompetitionRadius))
                return false;
            if (s.competition == CompetitionMode::LocalGroundPass && s.minSpacing != 0)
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

inline constexpr bool hasTwoByTwoTrunk(FeatureFamily family)
{
    switch (family)
    {
    case FeatureFamily::MatureOak:
    case FeatureFamily::MatureSpruce:
    case FeatureFamily::Redwood:
    case FeatureFamily::MatureRedwood:
    case FeatureFamily::DarkOak:
    case FeatureFamily::MatureDarkOak:
    case FeatureFamily::MatureJungle:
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

// ============================================================================
// Physical 5x5 support descriptor decoupled from FeatureSpec bounds (P2-01).
// Stores true unclamped signed (supportY - anchorY) per column, explicit
// missing-support sentinel, material compatibility flags, submersion and river flags.
// ============================================================================
struct SupportCell
{
    static constexpr int16_t kNoSupport = std::numeric_limits<int16_t>::min();

    static constexpr uint8_t kValid        = 1u << 0;
    static constexpr uint8_t kDrySoil      = 1u << 1;
    static constexpr uint8_t kOasisSand    = 1u << 2;
    static constexpr uint8_t kShallowBed   = 1u << 3;
    static constexpr uint8_t kFungalGround = 1u << 4;
    static constexpr uint8_t kSubmerged    = 1u << 5;
    static constexpr uint8_t kTouchesRiver = 1u << 6;

    int16_t deltaY{kNoSupport}; // True signed (supportY - anchorY); never clamped to FeatureSpec::minY
    uint8_t flags{0};

    constexpr bool valid() const { return (flags & kValid) != 0 && deltaY != kNoSupport; }
    constexpr bool submerged() const { return (flags & kSubmerged) != 0; }
    constexpr bool touchesRiver() const { return (flags & kTouchesRiver) != 0; }

    constexpr bool compatibleWith(SupportPolicy policy) const
    {
        if (!valid())
            return false;
        switch (policy)
        {
        case SupportPolicy::DrySoil:
            return !submerged() && (flags & kDrySoil) != 0;
        case SupportPolicy::OasisSand:
            return !submerged() && (flags & kOasisSand) != 0;
        case SupportPolicy::FungalGround:
            return !submerged() && (flags & kFungalGround) != 0;
        case SupportPolicy::ShallowWater:
            return !touchesRiver() && ((flags & kShallowBed) != 0);
        default:
            return false;
        }
    }

    // True iff a vertical column resting directly on this support (lowest placed
    // voxel at anchorY + deltaY + 1) fits inside [minAllowedY, maxAllowedTop].
    constexpr bool canSeatWithin(int minAllowedY, int maxAllowedDelta = 0) const
    {
        return valid() && (deltaY + 1 >= minAllowedY) && (deltaY <= maxAllowedDelta);
    }
};

struct SupportGrid5x5
{
    std::array<SupportCell, 25> cells{};

    constexpr const SupportCell &at(int dx, int dz) const
    {
        return cells[static_cast<size_t>((dz + 2) * 5 + (dx + 2))];
    }
    constexpr SupportCell &at(int dx, int dz)
    {
        return cells[static_cast<size_t>((dz + 2) * 5 + (dx + 2))];
    }

    static constexpr SupportGrid5x5 flatDry(int16_t deltaY = -1)
    {
        SupportGrid5x5 g{};
        for (auto &c : g.cells)
        {
            c.deltaY = deltaY;
            c.flags = SupportCell::kValid | SupportCell::kDrySoil | SupportCell::kOasisSand |
                      SupportCell::kShallowBed | SupportCell::kFungalGround;
        }
        return g;
    }

    static constexpr SupportGrid5x5 flatShallowWater(int16_t deltaY = -3)
    {
        SupportGrid5x5 g{};
        for (auto &c : g.cells)
        {
            c.deltaY = deltaY;
            c.flags = SupportCell::kValid | SupportCell::kShallowBed | SupportCell::kSubmerged;
        }
        return g;
    }
};

// Symmetric minimum horizontal center-to-center spacing between two Matern Type II candidates.
inline constexpr int pairMinSpacing(FeatureFamily a, FeatureFamily b)
{
    const int sa = featureSpec(a).minSpacing;
    const int sb = featureSpec(b).minSpacing;
    return sa > sb ? sa : sb;
}

// ============================================================================
// Deterministic 1-hop Matern Type II competition helper (shared by runtime & tests).
// ============================================================================
struct MaternCandidate
{
    int worldX{0};
    int worldZ{0};
    FeatureFamily family{FeatureFamily::Oak};
    uint32_t hash{0};
};

inline constexpr bool higherMaternPriority(const MaternCandidate &a, const MaternCandidate &b)
{
    const uint8_t ta = featureSpec(a.family).priorityTier;
    const uint8_t tb = featureSpec(b.family).priorityTier;
    if (ta != tb) return ta > tb;
    if (a.hash != b.hash) return a.hash > b.hash;
    if (a.worldZ != b.worldZ) return a.worldZ > b.worldZ;
    return a.worldX > b.worldX;
}

// Returns true iff `target` survives 1-hop Matern Type II thinning against `pool[0..poolCount)`.
// Evaluation order of `pool` does not affect the result; no transitive chains exist.
inline bool survivesMaternThinning(const MaternCandidate &target,
                                   const MaternCandidate *pool, size_t poolCount)
{
    for (size_t i = 0; i < poolCount; ++i)
    {
        const auto &other = pool[i];
        if (other.worldX == target.worldX && other.worldZ == target.worldZ &&
            other.family == target.family && other.hash == target.hash)
            continue;
        if (!higherMaternPriority(other, target))
            continue;
        const int minDist = pairMinSpacing(target.family, other.family);
        const int dx = other.worldX - target.worldX;
        const int dz = other.worldZ - target.worldZ;
        if (dx * dx + dz * dz < minDist * minDist)
            return false;
    }
    return true;
}

// CPU-only diagnostic record for accepted tree anchors (P3-01 / P3-02).
// Populated only when a caller opts in via TerrainGenerator::collectChunkTreeAnchors().
struct AcceptedTreeAnchor
{
    int worldX{0};
    int worldZ{0};
    int anchorY{0};
    FeatureFamily family{FeatureFamily::Oak};
    TreeAgeClass age{TreeAgeClass::Standard};
    BiomeType biome{BIOME_PLAINS};
    bool submerged{false};
};

// ============================================================================
// Multi-scale forest stand composition fields (stateless, zero worker cache).
// ============================================================================
struct ForestStandSample
{
    float macroCanopy{0.f};       // [-1, 1], ~224-block regional forest character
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
    const float clearingEdge = 4.f * clearing * (1.f - clearing);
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
// boreal affinity, and candidate hash.
inline FeatureFamily selectTreeSpecies(BiomeType biome, const ForestStandSample &stand,
                                       float spruceBias, uint32_t speciesHash, bool mature)
{
    const float u = static_cast<float>(speciesHash & 65535u) / 65536.f;
    const float mix = stand.speciesMix;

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
        if (mix < -0.45f && u < 0.25f && !mature)
            return FeatureFamily::Spruce;
        return mature ? FeatureFamily::MatureRedwood : FeatureFamily::Redwood;

    case BIOME_CHERRY_GROVE:
        if (mix < -0.55f && u < 0.14f && !mature)
            return FeatureFamily::Birch;
        return mature ? FeatureFamily::MatureCherry : FeatureFamily::Cherry;

    case BIOME_MOUNTAINS:
        if (u < std::clamp(0.68f - 0.22f * mix, 0.35f, 0.90f))
            return mature ? FeatureFamily::MatureSpruce : FeatureFamily::Spruce;
        return mature ? FeatureFamily::MatureOak : FeatureFamily::Oak;

    case BIOME_BIRCH_FOREST:
    {
        const float birchShare = std::clamp(0.80f + 0.14f * mix, 0.62f, 0.94f);
        if (u < birchShare)
            return mature ? FeatureFamily::MatureBirch : FeatureFamily::Birch;
        return mature ? FeatureFamily::MatureOak : FeatureFamily::Oak;
    }

    case BIOME_DARK_FOREST:
    case BIOME_AUTUMN_FOREST:
    {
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
        if (mix > 0.35f && u < 0.12f)
            return mature ? FeatureFamily::MatureJungle : FeatureFamily::Jungle;
        return FeatureFamily::Bamboo;

    case BIOME_SAVANNA:
        return mature ? FeatureFamily::MatureAcacia : FeatureFamily::Acacia;

    case BIOME_OASIS:
        return FeatureFamily::Palm;

    case BIOME_SWAMP:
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

inline TreeAgeClass selectTreeAgeClass(const ForestStandSample &stand, bool mature, uint32_t ageHash,
                                       float edgeTaper = 0.f)
{
    if (mature)
        return TreeAgeClass::OldGrowth;
    const float u = static_cast<float>(ageHash & 65535u) / 65536.f;
    // Clearing edges and forest-meadow ecotones produce more young trees; old-growth stands skew tall.
    const float youngThreshold = std::clamp(
        0.32f - 0.22f * stand.ageBias + 0.25f * stand.clearingFactor + 0.24f * edgeTaper,
        0.08f, 0.65f);
    const float tallThreshold = std::clamp(
        0.74f - 0.24f * stand.oldGrowthFactor - 0.12f * stand.ageBias + 0.15f * edgeTaper,
        0.40f, 0.92f);
    if (u < youngThreshold)
        return TreeAgeClass::Young;
    if (u >= tallThreshold)
        return TreeAgeClass::Tall;
    return TreeAgeClass::Standard;
}

} // namespace worldgen
