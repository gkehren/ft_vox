#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

namespace worldgen
{
// One jittered junction per cell. Each link targets the lowest of eight
// neighbors. Endpoints are block coordinates, including at x,z < 0.
inline constexpr int drainageStep = 80;
struct DrainageNode
{
  int x, z, elevation, level, rank, dx, dz, flow;
  uint32_t hash;
  bool terminal() const { return dx == 0 && dz == 0; }
};

inline int drainageCell(int x)
{
  return x / drainageStep - int(x % drainageStep < 0);
}

// Fixed storage per worker. Only relief and downstream links are cached.
// Accumulation is a bounded upstream walk and never depends on cache residency.
// For a given Relief type and seed, the relief profile and sea level must
// stay fixed across instances that share this thread-local cache. TerrainGenerator
// satisfies this with its fixed noise profile and SEA_LEVEL.
struct DrainageCacheEntry
{
  int seed{}, cx{}, cz{};
  bool valid{}, routed{};
  DrainageNode node{};
};

inline constexpr size_t kDrainageCacheEntries = 32 * 32;
inline constexpr size_t kDrainageCacheBytes = sizeof(DrainageCacheEntry) * kDrainageCacheEntries;
inline thread_local std::array<DrainageCacheEntry, kDrainageCacheEntries> g_drainageCache{};

// Diagnostic helper for cold-cache performance measurements. Never changes
// deterministic drainage output (accumulation does not depend on residency).
inline void resetDrainageCache()
{
  g_drainageCache.fill(DrainageCacheEntry{});
}

template<class Relief>
class Drainage
{
  using Entry = DrainageCacheEntry;
  static constexpr std::array<std::array<int, 2>, 8> offsets{{
      {1, 0}, {-1, 0}, {0, 1}, {0, -1},
      {1, 1}, {-1, 1}, {1, -1}, {-1, -1}}};
  int seed, sea;
  Relief relief;

  Entry &sample(int cx, int cz) const
  {
    auto &e = g_drainageCache[(uint32_t(cz) & 31u) * 32 + (uint32_t(cx) & 31u)];
    if (e.valid && e.cx == cx && e.cz == cz && e.seed == seed) return e;
    uint32_t h = uint32_t(cx) * 0x9e3779b9u ^ uint32_t(cz) * 0x85ebca6bu ^ uint32_t(seed);
    h ^= h >> 16;
    h *= 0x7feb352du;
    h ^= h >> 15;
    h *= 0x846ca68bu;
    h ^= h >> 16;
    const int x = int(int64_t(cx) * drainageStep + 28 + int(h % 25));
    const int z = int(int64_t(cz) * drainageStep + 28 + int((h >> 8) % 25));
    const int elevation = int(std::round(relief(x, z)));
    const int level = std::clamp(elevation - 3, sea, sea + 60);
    e = {seed, cx, cz, true, false,
         {x, z, elevation, level, elevation * 8 + int(h >> 29), 0, 0, 0, h}};
    return e;
  }

  DrainageNode route(int cx, int cz) const
  {
    auto &e = sample(cx, cz);
    if (e.routed) return e.node;
    auto &n = e.node;
    int best = n.rank;
    if (n.elevation > sea)
      for (const auto &[dx, dz] : offsets)
      {
        const auto rank = sample(cx + dx, cz + dz).node.rank;
        if (rank >= best) continue;
        best = rank;
        n.dx = dx;
        n.dz = dz;
      }
    e.routed = true;
    return n;
  }

  // Saturate at six contributing cells. A longer path already has
  // six contributors, so this computes the exact capped catchment.
  int accumulate(int cx, int cz, int budget) const
  {
    int flow = 1;
    for (const auto &[dx, dz] : offsets)
    {
      if (flow == budget) break;
      const auto n = route(cx + dx, cz + dz);
      if (n.dx == -dx && n.dz == -dz)
        flow += accumulate(cx + dx, cz + dz, budget - flow);
    }
    return flow;
  }

public:
  Drainage(int seedValue, int seaLevel, Relief sampleRelief)
      : seed(seedValue), sea(seaLevel), relief(sampleRelief) {}

  DrainageNode node(int cx, int cz) const
  {
    auto n = route(cx, cz);
    if (!n.flow)
    {
      n.flow = accumulate(cx, cz, 6);
      sample(cx, cz).node.flow = n.flow;
    }
    return n;
  }
};
}
