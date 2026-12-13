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

// Explicit support policy per feature family (WG-26, P2-01, P2-03, P2-04).
enum class SupportPolicy : uint8_t
{
    DrySoil = 0,      // Dry land above waterLevel, plantable non-sand/non-ice soil
    OasisSand = 1,    // Dry land above waterLevel, allows SAND + plantable soil (not RED_SAND/PACKED_ICE)
    ShallowWater = 2, // Non-river dry wetland soil OR submerged 1..3 blocks under WATER over seated bed
    FungalGround = 3, // Dry land above waterLevel, plantable non-sand/non-ice soil
    AridSand = 4,     // Dry land above waterLevel, blockIsCactusGround
    GlacialIce = 5,   // Dry land above waterLevel, SNOW / PACKED_ICE / BLUE_ICE / ICE
    SubmergedBed = 6, // Underwater solid bed below waterLevel - 2
    RockyGround = 7,  // Dry natural soils, gravel, sand, and mineral/rock surfaces (Boulders)
};

// Age / stature class selected by multi-scale stand composition + candidate hash.
enum class TreeAgeClass : uint8_t
{
    Young = 0,
    Standard = 1,
    Tall = 2,
    OldGrowth = 3,
};

// Explicit domain voxel-replacement policies (P2-02).
// Kept distinct from spatial chunk/border clipping in setVoxelSafe().
enum class VoxelReplacePolicy : uint8_t
{
    Leaves = 0,       // AIR or existing leaves
    DryWood = 1,      // AIR, leaves, or low non-solid plants
    MangroveWood = 2, // DryWood + WATER / SEAGRASS / KELP / KELP_TOP
    MushroomCap = 3,  // AIR, leaves, or low non-solid plants (never logs/solid terrain/fluid)
    IceSpike = 4,     // AIR, SNOW, ICE/PACKED_ICE/BLUE_ICE, or low non-solid plants (never trees/water/rock)
    BoulderTop = 5,   // AIR, SNOW, or low non-solid plants (never trees/water/solid terrain)
    BoulderBase = 6,  // BoulderTop + natural erodible soils/gravel/sand (never rock/ores/water/bedrock/trees)
    Coral = 7,        // WATER only
    AirOnly = 8,      // AIR only (grass, ferns, flowers, bushes, fallen logs, lily pads, cacti)
};

inline constexpr bool isLowGroundPlant(TextureType t)
{
    return t == SHORT_GRASS || t == FERN || t == WILDFLOWER ||
           t == DRY_SHRUB || t == LILY_PAD;
}

inline constexpr bool canReplaceVoxel(TextureType existing, VoxelReplacePolicy policy)
{
    switch (policy)
    {
    case VoxelReplacePolicy::Leaves:
        return existing == AIR || blockIsLeaves(existing);
    case VoxelReplacePolicy::DryWood:
        return existing == AIR || blockIsLeaves(existing) || isLowGroundPlant(existing);
    case VoxelReplacePolicy::MangroveWood:
        return existing == AIR || blockIsLeaves(existing) || isLowGroundPlant(existing) ||
               existing == WATER || existing == SEAGRASS || existing == KELP || existing == KELP_TOP;
    case VoxelReplacePolicy::MushroomCap:
        return existing == AIR || blockIsLeaves(existing) || isLowGroundPlant(existing);
    case VoxelReplacePolicy::IceSpike:
        return existing == AIR || existing == SNOW || blockIsIce(existing) || isLowGroundPlant(existing);
    case VoxelReplacePolicy::BoulderTop:
        return existing == AIR || existing == SNOW || isLowGroundPlant(existing);
    case VoxelReplacePolicy::BoulderBase:
        switch (existing)
        {
        case AIR:
        case SNOW:
        case GRASS_TOP:
        case DIRT:
        case COARSE_DIRT:
        case PODZOL:
        case MUD:
        case MOSS_BLOCK:
        case CLAY:
        case SAND:
        case RED_SAND:
        case GRAVEL:
            return true;
        default:
            return isLowGroundPlant(existing);
        }
    case VoxelReplacePolicy::Coral:
        return existing == WATER;
    case VoxelReplacePolicy::AirOnly:
        return existing == AIR;
    default:
        return false;
    }
}

// Solid rocky/mineral substrate that BoulderBase intentionally preserves at k=0 while
// still supporting BoulderTop blocks directly above at k >= 1 (avoids floating boulders on logs/air/roots).
inline constexpr bool isSolidBoulderFoundation(TextureType existing)
{
    if (canReplaceVoxel(existing, VoxelReplacePolicy::BoulderBase))
        return existing != AIR;
    return blockIsOreHost(existing) ||
           existing == SANDSTONE || existing == RED_SANDSTONE ||
           existing == BASALT || existing == BLACKSTONE ||
           existing == DRIPSTONE_BLOCK;
}

// Lightweight optional hook invoked BEFORE spatial core/shell clipping (P3-02).
// Null in normal generation paths (zero overhead); populated only by tests verifying pre-clipping bounds.
struct VoxelAttemptRecorder
{
    const void *ctx{nullptr};
    void (*onAttempt)(const void *ctx, int localX, int worldY, int localZ, TextureType type){nullptr};
};

// Explicit structural occupancy sink decoupled from VoxelAttemptRecorder (Pass 4 P2-03).
// Receives ONLY canonically validated structural placements (never leaves, never refused writes,
// never lost to [-1, 16] shell clipping). When `dryRun` is true, setVoxelWithPolicy() validates
// and records structural occupancy without mutating chunk voxels or borders.
struct StructuralReservationSink
{
    const void *ctx{nullptr};
    bool (*record)(const void *ctx, int localX, int worldY, int localZ,
                   TextureType type, VoxelReplacePolicy policy){nullptr};
    bool dryRun{false};
};

// Diagnostic telemetry for StructuralOccupancyMap (Pass 4 P2-01).
struct StructuralOccupancyStats
{
    uint32_t entries{0};
    uint32_t maxFill{0};
    uint32_t maxProbes{0};
    uint32_t hashCollisions{0};
    uint32_t saturations{0};
    uint32_t insertFailures{0};
};

enum class OccupancyInsertResult : uint8_t
{
    Inserted = 0,
    UpdatedHigherPriority = 1,
    KeptHigherPriority = 2,
    SameOwner = 3,
    OutOfDomain = 4,
    Saturated = 5,
};

// Zero-heap-allocation, full-avalanche, priority-aware structural occupancy map (Pass 4 P2-01).
//
// Guarantees:
// - All three coordinates (x, y, z) mix through a 32-bit avalanche finalizer before indexing.
// - Supports signed x, z in [-2048, 2047] and y in [0, CHUNK_HEIGHT - 1] with zero logical key aliasing.
// - Full open-addressing linear probing up to Cap: zero silent drops while entries < Cap.
// - Priority-idempotent conflict resolution: when two distinct owners target the same voxel,
//   higher `priority` always wins regardless of insertion order.
// - Explicit deterministic saturation: if entries == Cap, insert() returns Saturated, sets
//   isSaturated() == true, and records the event in stats() so callers apply a conservative fallback.
template <size_t Cap = 8192>
class StructuralOccupancyMap
{
    static_assert(Cap >= 8 && (Cap & (Cap - 1)) == 0,
                  "StructuralOccupancyMap capacity must be a power of two >= 8");

public:
    static constexpr size_t kCapacity = Cap;
    static constexpr int kMinXZ = -2048;
    static constexpr int kMaxXZ = 2047;
    static constexpr uint16_t kMaxOwnerId = 0x0FFFu;
    static constexpr uint16_t kMaxPriority = 0x0FFFu;

    struct Entry
    {
        TextureType block{AIR};
        uint16_t ownerId{0};
        uint16_t priority{0};
    };

    void clear()
    {
        m_slots.fill(0);
        m_stats = {};
        m_saturated = false;
    }

    static constexpr bool inDomain(int x, int y, int z)
    {
        return x >= kMinXZ && x <= kMaxXZ &&
               z >= kMinXZ && z <= kMaxXZ &&
               y >= 0 && y < CHUNK_HEIGHT;
    }

    static constexpr uint32_t packCoord(int x, int y, int z)
    {
        const uint32_t ux = static_cast<uint32_t>(x - kMinXZ) & 0x0FFFu;
        const uint32_t uz = static_cast<uint32_t>(z - kMinXZ) & 0x0FFFu;
        const uint32_t uy = static_cast<uint32_t>(y) & 0x00FFu;
        return (ux << 20) | (uz << 8) | uy;
    }

    static constexpr uint32_t hashCoord(uint32_t coordKey)
    {
        uint32_t h = coordKey;
        h ^= h >> 16;
        h *= 0x7feb352du;
        h ^= h >> 15;
        h *= 0x846ca68bu;
        h ^= h >> 16;
        return h;
    }

    OccupancyInsertResult insert(int x, int y, int z, TextureType block,
                                 uint16_t ownerId, uint16_t priority)
    {
        if (!inDomain(x, y, z) || block == AIR)
        {
            ++m_stats.insertFailures;
            return OccupancyInsertResult::OutOfDomain;
        }
        const uint32_t coord = packCoord(x, y, z);
        const uint16_t clampedOwner = static_cast<uint16_t>(ownerId & kMaxOwnerId);
        const uint16_t clampedPrio = static_cast<uint16_t>(priority & kMaxPriority);
        const uint64_t packed = packSlot(coord, clampedPrio, clampedOwner, block);

        size_t idx = static_cast<size_t>(hashCoord(coord)) & (Cap - 1);
        for (size_t probe = 0; probe < Cap; ++probe)
        {
            const uint64_t cur = m_slots[idx];
            if (cur == 0)
            {
                m_slots[idx] = packed;
                ++m_stats.entries;
                if (m_stats.entries > m_stats.maxFill)
                    m_stats.maxFill = m_stats.entries;
                const uint32_t probesUsed = static_cast<uint32_t>(probe + 1);
                if (probesUsed > m_stats.maxProbes)
                    m_stats.maxProbes = probesUsed;
                if (probe > 0)
                    ++m_stats.hashCollisions;
                return OccupancyInsertResult::Inserted;
            }
            if (unpackCoord(cur) == coord)
            {
                const uint32_t probesUsed = static_cast<uint32_t>(probe + 1);
                if (probesUsed > m_stats.maxProbes)
                    m_stats.maxProbes = probesUsed;
                const uint16_t curOwner = unpackOwner(cur);
                const uint16_t curPrio = unpackPriority(cur);
                if (curOwner == clampedOwner)
                {
                    if (clampedPrio >= curPrio)
                        m_slots[idx] = packed;
                    return OccupancyInsertResult::SameOwner;
                }
                if (clampedPrio > curPrio)
                {
                    m_slots[idx] = packed;
                    return OccupancyInsertResult::UpdatedHigherPriority;
                }
                return OccupancyInsertResult::KeptHigherPriority;
            }
            idx = (idx + 1) & (Cap - 1);
        }

        m_saturated = true;
        ++m_stats.saturations;
        ++m_stats.insertFailures;
        if (Cap > m_stats.maxProbes)
            m_stats.maxProbes = static_cast<uint32_t>(Cap);
        return OccupancyInsertResult::Saturated;
    }

    bool find(int x, int y, int z, Entry &out) const
    {
        if (!inDomain(x, y, z))
            return false;
        const uint32_t coord = packCoord(x, y, z);
        size_t idx = static_cast<size_t>(hashCoord(coord)) & (Cap - 1);
        for (size_t probe = 0; probe < Cap; ++probe)
        {
            const uint64_t cur = m_slots[idx];
            if (cur == 0)
                return false;
            if (unpackCoord(cur) == coord)
            {
                out.block = unpackBlock(cur);
                out.ownerId = unpackOwner(cur);
                out.priority = unpackPriority(cur);
                return true;
            }
            idx = (idx + 1) & (Cap - 1);
        }
        return false;
    }

    TextureType findBlock(int x, int y, int z) const
    {
        Entry e{};
        return find(x, y, z, e) ? e.block : AIR;
    }

    bool isOwnedBy(int x, int y, int z, uint16_t ownerId, TextureType expectedBlock) const
    {
        if (ownerId == 0)
            return false;
        Entry e{};
        return find(x, y, z, e) && e.ownerId == ownerId && e.block == expectedBlock;
    }

    bool isSaturated() const { return m_saturated; }
    uint32_t size() const { return m_stats.entries; }
    const StructuralOccupancyStats &stats() const { return m_stats; }

private:
    static constexpr uint64_t packSlot(uint32_t coord, uint16_t prio,
                                       uint16_t owner, TextureType block)
    {
        return (static_cast<uint64_t>(coord) << 32) |
               (static_cast<uint64_t>(prio & kMaxPriority) << 20) |
               (static_cast<uint64_t>(owner & kMaxOwnerId) << 8) |
               static_cast<uint64_t>(static_cast<uint8_t>(block));
    }

    static constexpr uint32_t unpackCoord(uint64_t slot)
    {
        return static_cast<uint32_t>(slot >> 32);
    }

    static constexpr uint16_t unpackPriority(uint64_t slot)
    {
        return static_cast<uint16_t>((slot >> 20) & kMaxPriority);
    }

    static constexpr uint16_t unpackOwner(uint64_t slot)
    {
        return static_cast<uint16_t>((slot >> 8) & kMaxOwnerId);
    }

    static constexpr TextureType unpackBlock(uint64_t slot)
    {
        return static_cast<TextureType>(slot & 0xFFu);
    }

    std::array<uint64_t, Cap> m_slots{};
    StructuralOccupancyStats m_stats{};
    bool m_saturated{false};
};

// Chunk-independent world-halo occupancy probe for structural planning & collision resolution (P2-01).
// Must return the identical answer regardless of whether (localX, worldY, localZ) lies inside [-1, 16]
// or outside the local chunk+shell write buffer.
struct HaloQueryFn
{
    const void *ctx{nullptr};
    bool (*canOccupy)(const void *ctx, int localX, int worldY, int localZ, VoxelReplacePolicy policy){nullptr};
    bool (*isSameBlock)(const void *ctx, int localX, int worldY, int localZ, TextureType type){nullptr};

    inline bool available(int localX, int worldY, int localZ, VoxelReplacePolicy policy) const
    {
        if (worldY < 0 || worldY >= CHUNK_HEIGHT)
            return false;
        return canOccupy ? canOccupy(ctx, localX, worldY, localZ, policy) : true;
    }

    inline bool matchesBlock(int localX, int worldY, int localZ, TextureType type) const
    {
        if (worldY < 0 || worldY >= CHUNK_HEIGHT)
            return false;
        return isSameBlock ? isSameBlock(ctx, localX, worldY, localZ, type) : false;
    }
};

// Complete per-family feature catalog (27 families) with declared anchor-relative
// horizontal/vertical reach, slope limit, competition mode & spacing, priority
// tier, support policy and scope.
//
// Uniform anchor convention:
// - Trees & vertical dry features: anchorY = supportY + 1 (first air voxel above ground).
// - Submerged mangroves: anchorY = waterLevel + 1 (first air voxel above water surface);
//   stilt roots descend down to supportY + 1 within [minY, 0].
// - Ground props: Boulder & CoralCluster use anchorY = supportY (buried base);
//   FallenLog, Bush, Cactus, IceSpike use anchorY = supportY + 1 (IceSpike allows minY = -1
//   when thick variants seat onto 1-block lower neighbors).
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
    {-2, 2, -2, 2, -1, 25, 1.5f, 0, 0, SupportPolicy::GlacialIce,   PlacementScope::ChunkHalo, CompetitionMode::LocalGroundPass}, // IceSpike
    {-1, 1, -1, 1,  0,  4, 2.5f, 0, 0, SupportPolicy::SubmergedBed, PlacementScope::ChunkHalo, CompetitionMode::LocalGroundPass}, // CoralCluster
    {-2, 2, -2, 2, -1,  3, 1.5f, 0, 0, SupportPolicy::RockyGround,  PlacementScope::ChunkHalo, CompetitionMode::LocalGroundPass}, // Boulder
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

// Shared deterministic world-coordinate feature hash (matches TerrainGenerator::treeHash).
inline uint32_t featureHash(int worldX, int worldZ, int seed)
{
    uint32_t h = (static_cast<uint32_t>(worldX) * 374761393u +
                  static_cast<uint32_t>(worldZ) * 668265263u) ^
                 static_cast<uint32_t>(seed);
    h ^= h >> 16;
    h *= 0x45d9f3bu;
    h ^= h >> 16;
    return h;
}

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

// Exact trunk-footprint width predicate shared by validation and placement (P3-02).
inline bool treeUsesTwoByTwoTrunk(FeatureFamily family, TreeAgeClass age,
                                  int worldX, int worldZ, int seed)
{
    switch (family)
    {
    case FeatureFamily::MatureOak:
    case FeatureFamily::MatureSpruce:
    case FeatureFamily::Redwood:
    case FeatureFamily::MatureRedwood:
    case FeatureFamily::MatureDarkOak:
    case FeatureFamily::MatureJungle:
        return true;
    case FeatureFamily::DarkOak:
        return (age != TreeAgeClass::Young) &&
               ((featureHash(worldX, worldZ, seed + 480) & 3u) != 0u);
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

// Explicit substrate/surface material compatibility per SupportPolicy (P2-03, P2-04).
inline bool isShallowWaterBedCompatible(TextureType bed)
{
    return bed == MUD || bed == CLAY || bed == SAND || bed == GRAVEL ||
           bed == DIRT || bed == MOSS_BLOCK || bed == GRASS_TOP;
}

inline bool isSubmergedBedCompatible(TextureType bed)
{
    return isShallowWaterBedCompatible(bed) || blockIsOreHost(bed) ||
           bed == SANDSTONE || bed == RED_SANDSTONE ||
           (bed >= TUBE_CORAL_BLOCK && bed <= HORN_CORAL_BLOCK);
}

inline bool isMaterialCompatibleWithPolicy(TextureType ground, SupportPolicy policy)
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
        return isSubmergedBedCompatible(ground);
    case SupportPolicy::RockyGround:
        return blockIsPlantableSurface(ground) || blockIsOreHost(ground) ||
               ground == GRAVEL || ground == CLAY || ground == SANDSTONE ||
               ground == RED_SANDSTONE || ground == BASALT || ground == BLACKSTONE ||
               ground == DRIPSTONE_BLOCK;
    default:
        return false;
    }
}

inline bool isDrySoilCompatible(TextureType ground, SupportPolicy policy)
{
    return isMaterialCompatibleWithPolicy(ground, policy);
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
    static constexpr uint8_t kGlacialIce   = 1u << 4;
    static constexpr uint8_t kRockyGround  = 1u << 5;
    static constexpr uint8_t kSubmerged    = 1u << 6;
    static constexpr uint8_t kTouchesRiver = 1u << 7;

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
        case SupportPolicy::FungalGround:
            return !submerged() && (flags & kDrySoil) != 0;
        case SupportPolicy::OasisSand:
            return !submerged() && (flags & kOasisSand) != 0;
        case SupportPolicy::ShallowWater:
            return !touchesRiver() && ((flags & kShallowBed) != 0);
        case SupportPolicy::GlacialIce:
            return !submerged() && (flags & kGlacialIce) != 0;
        case SupportPolicy::RockyGround:
            return !submerged() && (flags & kRockyGround) != 0;
        default:
            return false;
        }
    }

    // True iff a vertical column resting directly on this support (lowest placed
    // voxel at anchorY + deltaY + 1) fits inside [minAllowedY, maxAllowedDelta + 1].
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
                      SupportCell::kShallowBed | SupportCell::kRockyGround;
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

    static constexpr SupportGrid5x5 flatGlacial(int16_t deltaY = -1)
    {
        SupportGrid5x5 g{};
        for (auto &c : g.cells)
        {
            c.deltaY = deltaY;
            c.flags = SupportCell::kValid | SupportCell::kGlacialIce | SupportCell::kRockyGround;
        }
        return g;
    }
};

// Shared mangrove root geometry planner used identically by pre-competition
// validation and tree placement (P2-01). Guarantees zero divergence between
// validated root count/reach and actually placed 6-connected arches.
struct MangroveRootPlan
{
    static constexpr size_t kMaxRoots = 6;
    struct Root
    {
        int8_t dx{0}, dz{0};     // Step-1 shoulder offset
        int8_t rx{0}, rz{0};     // Grounded descent column offset
        int8_t archY{1};         // Arch height relative to anchorY
        int8_t groundStartY{0};  // Lowest placed root voxel offset relative to anchorY (deltaY + 1)
        bool isDiag{false};
        bool valid{false};
    };
    std::array<Root, kMaxRoots> roots{};
    size_t count{0};
    size_t validCardinalCount{0};
};

inline MangroveRootPlan planMangroveRoots(bool mature, int worldX, int worldZ, int seed,
                                          uint32_t candidateHash, const SupportGrid5x5 &sg,
                                          int localX = 0, int localZ = 0, int anchorY = 0,
                                          const HaloQueryFn *halo = nullptr)
{
    MangroveRootPlan plan{};
    const auto &spec = featureSpec(mature ? FeatureFamily::MatureMangrove : FeatureFamily::Mangrove);
    const uint32_t h = mature ? (featureHash(worldX, worldZ, seed + 720) ^ candidateHash)
                              : featureHash(worldX, worldZ, seed + 580);

    static constexpr int8_t kDirections[6][2] = {
        {1, 0}, {-1, 0}, {0, 1}, {0, -1}, {1, 1}, {-1, -1},
    };
    const size_t loopCount = mature ? 6u : 4u;

    auto haloRootClear = [&](int ox, int relY, int oz) -> bool {
        if (!halo)
            return true;
        if (halo->matchesBlock(localX + ox, anchorY + relY, localZ + oz, MANGROVE_ROOTS))
            return true;
        return halo->available(localX + ox, anchorY + relY, localZ + oz, VoxelReplacePolicy::MangroveWood);
    };

    auto shoulderClear = [&](int sx, int sz, int archY) -> bool {
        const auto &sc = sg.at(sx, sz);
        if (sc.touchesRiver())
            return false;
        // Solid terrain at or above archY would block the horizontal arch voxel and break 6-connectivity.
        if (sc.valid() && sc.deltaY >= archY)
            return false;
        return haloRootClear(sx, archY, sz);
    };

    auto descentClear = [&](int rx, int rz, int archY, int groundStartY) -> bool {
        for (int y = archY; y >= groundStartY; --y)
        {
            if (!haloRootClear(rx, y, rz))
                return false;
        }
        return true;
    };

    for (size_t i = 0; i < loopCount; ++i)
    {
        const int8_t dx = kDirections[i][0];
        const int8_t dz = kDirections[i][1];
        const bool isDiag = (i >= 4);
        const int archY = isDiag ? 1
                                 : (mature ? (2 + static_cast<int>((h >> i) & 1u))
                                           : (1 + static_cast<int>((h >> (i * 2)) & 1u)));
        const bool wantWide = !isDiag && (mature || (((h >> (8 + i)) & 1u) != 0u));

        int rx = wantWide ? dx * 2 : dx;
        int rz = wantWide ? dz * 2 : dz;
        int startY = 0;
        bool ok = false;

        if (wantWide)
        {
            const auto &cWide = sg.at(rx, rz);
            if (cWide.compatibleWith(SupportPolicy::ShallowWater) &&
                cWide.canSeatWithin(spec.minY, archY - 1))
            {
                const int candStart = std::max(spec.minY, static_cast<int>(cWide.deltaY) + 1);
                if (shoulderClear(dx, dz, archY) && descentClear(rx, rz, archY, candStart))
                {
                    startY = candStart;
                    ok = true;
                }
            }
            if (!ok)
            {
                // Fallback to distance-1 column when outer column, shoulder, or descent is blocked.
                rx = dx;
                rz = dz;
            }
        }

        if (!ok)
        {
            if (isDiag)
            {
                // L-shoulder via (dx, 0) -> (dx, dz) must be unobstructed at archY.
                const auto &cDiag = sg.at(rx, rz);
                if (cDiag.compatibleWith(SupportPolicy::ShallowWater) &&
                    cDiag.canSeatWithin(spec.minY, archY - 1))
                {
                    const int candStart = std::max(spec.minY, static_cast<int>(cDiag.deltaY) + 1);
                    if (shoulderClear(dx, 0, archY) && descentClear(rx, rz, archY, candStart))
                    {
                        startY = candStart;
                        ok = true;
                    }
                }
            }
            else
            {
                const auto &cNear = sg.at(rx, rz);
                if (cNear.compatibleWith(SupportPolicy::ShallowWater) &&
                    cNear.canSeatWithin(spec.minY, archY - 1))
                {
                    const int candStart = std::max(spec.minY, static_cast<int>(cNear.deltaY) + 1);
                    if (descentClear(rx, rz, archY, candStart))
                    {
                        startY = candStart;
                        ok = true;
                    }
                }
            }
        }

        if (!ok)
            continue;

        MangroveRootPlan::Root r{};
        r.dx = dx;
        r.dz = dz;
        r.rx = static_cast<int8_t>(rx);
        r.rz = static_cast<int8_t>(rz);
        r.archY = static_cast<int8_t>(archY);
        r.groundStartY = static_cast<int8_t>(startY);
        r.isDiag = isDiag;
        r.valid = true;
        plan.roots[plan.count++] = r;
        if (!isDiag)
            ++plan.validCardinalCount;
    }

    return plan;
}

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
// Populated only when a caller opts in via TerrainGenerator::generateChunkIntoWithAnchors().
struct AcceptedTreeAnchor
{
    int worldX{0};
    int worldZ{0};
    int anchorY{0};
    int nominalHeight{0}; // Nominal geometric height above anchorY of the selected tree geometry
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

    const float macro = veg_detail::rotatedValueNoise(
        worldX, worldZ, 1.0 / 224.0, 0.28, 0.96, s ^ 0x51a7c311u);
    const float meso = veg_detail::rotatedValueNoise(
        worldX, worldZ, 1.0 / 68.0, 20.0 / 29.0, 21.0 / 29.0, s ^ 0x9b3e174du);
    const float fine = veg_detail::rotatedValueNoise(
        worldX, worldZ, 1.0 / 22.0, 8.0 / 17.0, -15.0 / 17.0, s ^ 0x2c6f8a93u);
    const float speciesMacro = veg_detail::rotatedValueNoise(
        worldX, worldZ, 1.0 / 96.0, 9.0 / 41.0, 40.0 / 41.0, s ^ 0x7d4b5e29u);
    const float speciesDetail = veg_detail::rotatedValueNoise(
        worldX, worldZ, 1.0 / 32.0, 15.0 / 17.0, 8.0 / 17.0, s ^ 0xe194a26bu);

    const float clearingRaw = -meso - 0.30f * macro + 0.22f * fine;
    const float clearing = blend(0.28f, 0.72f, clearingRaw);

    const float rawVigor = 0.50f + 0.32f * macro + 0.36f * meso + 0.10f * fine;
    const float standDensity = std::clamp(rawVigor, 0.f, 1.f) * (1.f - 0.88f * clearing);

    const float oldGrowthRaw = 0.55f * macro + 0.45f * meso - 0.40f * clearing;
    const float oldGrowth = blend(0.18f, 0.68f, oldGrowthRaw);

    const float ageBias = std::clamp(0.42f + 0.38f * oldGrowth + 0.20f * standDensity - 0.35f * clearing,
                                     0.f, 1.f);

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
