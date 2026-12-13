#pragma once

// Frozen reference for the pass-4 collision regressions and table contract.
// No production target includes or instantiates this hash table.
#include <Chunk/Vegetation.hpp>
namespace worldgen
{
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

    [[nodiscard]] OccupancyInsertResult insert(int x, int y, int z, TextureType block,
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
} // namespace worldgen
