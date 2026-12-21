#pragma once

#include <Chunk/TerrainProfiles.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

namespace worldgen
{
// One jittered junction per cell. Each link descends to one of eight
// neighbors. Endpoints are block coordinates, including at x,z < 0.
inline constexpr int drainageStep = 320;
inline constexpr int junctionInset = 120;
inline constexpr int catchmentCap = 24;
inline constexpr int dischargeCap = 24;
// Prefer a reachable saddle over a deeper but obstructed destination.
// A steep, already descending valley pays no excavation penalty.
inline float passageCost(int source, int target, float middle)
{
  const float cut = std::max(0.f, middle - source - 3.f);
  const float fill = std::max(0.f, target - middle);
  return cut * 3.f + fill * 4.f + std::abs(middle - (source + target) * 0.5f) * 0.35f
      + (source - target) * 0.24f;
}

struct DrainageSample
{
  float height, humidity;
};
struct DrainageNode
{
  int x, z, elevation, level, rank, dx, dz, flow;
  uint32_t hash;
  int runoff{}, discharge{};
  float bend{}, midGrade{}, firstGrade{}, lastGrade{};

  bool active(int sea) const { return elevation > sea && (discharge >= 3 || (discharge == 2 && (hash & 1u) == 0)); }
  int order() const { return discharge >= 19 ? 4 : discharge >= 11 ? 3 : discharge >= 7 ? 2 : 1; }
  bool tarn() const { return !terminal() && flow == 1 && level > 124 && (hash & 1u) == 0; }
  float radius() const
  {
    if (terminal()) return std::min(59.f, 4.f + discharge * 1.8f + flow * 0.6f);
    return 1.65f + 0.52f * discharge;
  }
  bool terminal() const { return dx == 0 && dz == 0; }
};

inline int drainageCell(int x)
{
  return x / drainageStep - int(x % drainageStep < 0);
}

// Fixed storage per worker. Entries are valid only for the fixed terrain profile.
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

template<class Relief, class Height>
class Drainage
{
  using Entry = DrainageCacheEntry;
  static constexpr std::array<std::array<int, 2>, 8> offsets{{
      {1, 0}, {-1, 0}, {0, 1}, {0, -1},
      {1, 1}, {-1, 1}, {1, -1}, {-1, -1}}};
  int seed, sea;
  Relief relief;
  Height height;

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
    constexpr int64_t kDrainageCoordLimit = std::numeric_limits<int>::max() - 1024;
    const int x = static_cast<int>(std::clamp<int64_t>(
        int64_t(cx) * drainageStep + junctionInset + int64_t(h % 81),
        -kDrainageCoordLimit, kDrainageCoordLimit));
    const int z = static_cast<int>(std::clamp<int64_t>(
        int64_t(cz) * drainageStep + junctionInset + int64_t((h >> 8) % 81),
        -kDrainageCoordLimit, kDrainageCoordLimit));
    const auto terrain = relief(x, z);
    const int elevation = int(std::round(terrain.height));
    const int runoff = std::clamp(int(3.f + 4.f * terrain.humidity), 1, 5);
    const int level = std::max(elevation - 3, sea);
    e = {seed, cx, cz, true, false,
         {x, z, elevation, level, elevation * 8 + int(h >> 29), 0, 0, 0, h, runoff}};
    return e;
  }

  DrainageNode route(int cx, int cz) const
  {
    auto &e = sample(cx, cz);
    if (e.routed) return e.node;
    auto &n = e.node;
    // Shortlist the lowest receiver and the gentlest descending
    // alternative. Only these two require an extra relief query.
    int low = -1, gentle = -1;
    std::array<int, 8> ranks{};
    uint8_t validMask = 0;
    int validCount = 0;
    if (n.elevation > sea)
      for (int i = 0; i < 8; ++i)
      {
        const auto [dx, dz] = offsets[i];
        const int nx = static_cast<int>(std::clamp<int64_t>(
            int64_t(cx) + dx, std::numeric_limits<int>::min(), std::numeric_limits<int>::max()));
        const int nz = static_cast<int>(std::clamp<int64_t>(
            int64_t(cz) + dz, std::numeric_limits<int>::min(), std::numeric_limits<int>::max()));
        const int rank = ranks[i] = sample(nx, nz).node.rank;
        if (rank >= n.rank) continue;
        // Opposite diagonals must never cross inside a square.
        if (dx && dz && rank >= std::min(ranks[dx < 0], ranks[2 + (dz < 0)])) continue;
        validMask |= uint8_t(1u << i);
        ++validCount;
        if (low < 0 || rank < ranks[low]) low = i;
        if (gentle < 0 || rank > ranks[gentle]) gentle = i;
      }
    if (low >= 0)
    {
      const auto score = [&](int i) {
        const auto [dx, dz] = offsets[i];
        const int nx = static_cast<int>(std::clamp<int64_t>(
            int64_t(cx) + dx, std::numeric_limits<int>::min(), std::numeric_limits<int>::max()));
        const int nz = static_cast<int>(std::clamp<int64_t>(
            int64_t(cz) + dz, std::numeric_limits<int>::min(), std::numeric_limits<int>::max()));
        const auto &d = sample(nx, nz).node;
        return passageCost(n.level, d.level, height(n.x + (d.x - n.x) / 2, n.z + (d.z - n.z) / 2));
      };
      int chosen = low;
      float bestCost = score(low);
      if (gentle != low)
      {
        const float gentleCost = score(gentle);
        if (gentleCost < bestCost)
        {
          bestCost = gentleCost;
          chosen = gentle;
        }
      }
      // Only probe remaining valid neighbors when both shortlisted exits
      // carry an unfavorable passage cost.
      if (validCount > 2 && bestCost > 35.f)
      {
        for (int i = 0; i < 8; ++i)
        {
          if (!(validMask & (1u << i)) || i == low || i == gentle) continue;
          const float candidateCost = score(i);
          if (candidateCost < bestCost)
          {
            bestCost = candidateCost;
            chosen = i;
          }
        }
      }
      n.dx = offsets[chosen][0];
      n.dz = offsets[chosen][1];
    }
    e.routed = true;
    return n;
  }

  // Every cell contributes at least one unit, even without a visible
  // spring. At 24 visited cells both independent sums have saturated.
  void accumulate(int cx, int cz, DrainageNode &sum) const
  {
    const int rank = sample(cx, cz).node.rank;
    ++sum.flow;
    sum.discharge = std::min(dischargeCap, sum.discharge + sample(cx, cz).node.runoff);
    for (const auto &[dx, dz] : offsets)
    {
      if (sum.flow == catchmentCap) break;
      if (sample(cx + dx, cz + dz).node.rank <= rank) continue;
      const auto n = route(cx + dx, cz + dz);
      if (n.dx == -dx && n.dz == -dz)
        accumulate(cx + dx, cz + dz, sum);
    }
  }

  // Follow the least costly saddle near the halfway point. Prefer a
  // valley over a cut through a ridge, but penalize elevated aqueducts.
  void fitReach(DrainageNode &a, const DrainageNode &d) const
  {
    const float vx = float(d.x - a.x), vz = float(d.z - a.z);
    const float span = std::sqrt(vx * vx + vz * vz);
    float best = 1e6f;
    for (float bend : {0.f, -20.f, 20.f})
    {
      const int x = a.x + int(std::round(vx * 0.5f - bend * vz / span));
      const int z = a.z + int(std::round(vz * 0.5f + bend * vx / span));
      const float bed = height(x, z);
      const float cost = bed + 2.f * std::max(0.f, d.level - bed) + std::abs(bend) * 0.055f;
      if (cost >= best) continue;
      best = cost;
      a.bend = bend;
      a.midGrade = std::clamp((a.level - bed + 2.f) / std::max(1, a.level - d.level), 0.15f, d.level == sea ? 1.f : 0.85f);
    }
    // Fit the two shoulders to local relief, clamped to a monotone
    // profile even when an intermediate ridge or depression intervenes.
    const auto grade = [&](float t) {
      const float offset = 0.5625f * a.bend;
      const int x = a.x + int(std::round(vx * t - offset * vz / span));
      const int z = a.z + int(std::round(vz * t + offset * vx / span));
      return (a.level - height(x, z) + 2.f) / std::max(1, a.level - d.level);
    };
    const float first = grade(0.25f);
    if (d.level == sea && first >= 1.f) a.midGrade = 1.f;
    a.firstGrade = std::clamp(first, 0.f, a.midGrade);
    a.lastGrade = std::clamp(grade(0.75f), a.midGrade, 1.f);
  }

public:
  Drainage(int seedValue, int seaLevel, Relief sampleRelief, Height sampleHeight)
      : seed(seedValue), sea(seaLevel), relief(sampleRelief), height(sampleHeight) {}

  DrainageNode link(int cx, int cz) const { return route(cx, cz); }

  DrainageNode node(int cx, int cz) const
  {
    auto n = route(cx, cz);
    if (!n.flow)
    {
      accumulate(cx, cz, n);
      if (n.active(sea) && !n.terminal())
        fitReach(n, route(cx + n.dx, cz + n.dz));
      sample(cx, cz).node = n;
    }
    return n;
  }
};

// Shared geometric description of a drainage reach (used by both production
// channel rasterization and connectivity verification without duplicating
// channel constants or coupling tests to voxel emission).
struct ReachCorridor
{
  float vx{}, vz{}, span{}, ux{}, uz{};
  float meander{}, sway{}, width{};
  int drop{};
  uint32_t hash{};
  float bend{};
  bool split{};

  static ReachCorridor from(const DrainageNode &a, const DrainageNode &d, int sea)
  {
    ReachCorridor r;
    const bool lake = a.terminal();
    r.drop = a.level - d.level;
    r.vx = float(d.x - a.x);
    r.vz = float(d.z - a.z);
    r.span = lake ? 1.f : std::sqrt(r.vx * r.vx + r.vz * r.vz);
    r.ux = lake ? 1.f : r.vx / r.span;
    r.uz = lake ? 0.f : r.vz / r.span;
    r.meander = float(int((a.hash >> 20) % 25) - 12) * (r.drop > 12 ? 0.3f : 1.f);
    r.width = a.radius();
    r.split = !lake && d.elevation <= sea && a.order() >= 2;
    r.sway = lake || r.drop > 12 ? 0.f : 6.f + float((a.hash >> 6) % 5);
    r.hash = a.hash;
    r.bend = a.bend;
    return r;
  }

  float centerOffset(float t) const
  {
    const float envelope = 4.f * t * (1.f - t);
    const float wave = sway > 0.f
        ? sway * std::sin(((hash & 4u) ? 25.132741f : 12.566371f) * t) : 0.f;
    return (bend + meander * (2.f * t - 1.f) + wave) * envelope * envelope;
  }

  float estuaryFan(float t) const
  {
    return split ? blend(0.38f, 0.68f, t) * (1.f - blend(0.82f, 1.f, t)) : 0.f;
  }

  float estuaryDrift(float fan, float t, float erosion) const
  {
    return split ? fan * (7.f * std::sin(15.f * t) + 5.f * std::clamp(erosion, -1.f, 1.f)) : 0.f;
  }

  float armRadius(float fan, bool positiveSide) const
  {
    const float narrowing = (positiveSide == bool(hash & 1u)) ? 0.14f : 0.46f;
    return width * (1.f - narrowing * fan);
  }

  bool armsSeparated(float fan) const
  {
    return split && fan * (width + 3.f) > width * (1.f - 0.14f * fan) + 0.45f;
  }
};
}
