#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>

#include <Chunk/TerrainProfiles.hpp>
#include <utils.hpp>

namespace worldgen
{

// Regional geological regimes (Epic #338 Phase F / #344).
// Independent of climate and continental province boundaries; shared by
// surface/subsurface materials, landmarks (Phase H), caves and ores (Phase I).
enum class GeologyProvince : uint8_t
{
    Sedimentary = 0, // Sandstone, red-bed terracotta strata, siltstone/shale
    Granitic    = 1, // Plutonic granite/diorite batholiths and bright alpine faces
    Metamorphic = 2, // Folded andesite/stone/tuff/deepslate alpine belts
    Volcanic    = 3, // Basalt/blackstone igneous shields, flows, and volcanic tuff
    Karst       = 4, // Pale fractured carbonate/diorite strata with travertine seams
    Count
};

inline constexpr size_t kGeologyProvinceCount = static_cast<size_t>(GeologyProvince::Count);

inline const char *geologyProvinceName(GeologyProvince p)
{
    switch (p)
    {
    case GeologyProvince::Sedimentary: return "Sedimentary";
    case GeologyProvince::Granitic:    return "Granitic";
    case GeologyProvince::Metamorphic: return "Metamorphic";
    case GeologyProvince::Volcanic:    return "Volcanic";
    case GeologyProvince::Karst:       return "Karst";
    default:                           return "Unknown";
    }
}

// Continuous regional geology and stratigraphic fields at (worldX, worldZ).
// Deterministic from (seed, worldX, worldZ) only; no chunk/neighbor state.
struct GeologySample
{
    // Nearest rotated Voronoi site hash (nonzero, diagnostic identity only;
    // sharp site boundaries never drive rock or soil selection directly).
    uint32_t provinceId{0};
    // Highest smoothly-weighted geological province at this column.
    GeologyProvince dominant{GeologyProvince::Sedimentary};
    // Smooth C^2-blended province weights across the 9-site stencil (sum == 1).
    std::array<float, kGeologyProvinceCount> weights{};

    // Smoothly blended regional geological traits:
    float strataDipX{0.f};        // Regional bedding tilt in X, [-0.16, +0.16]
    float strataDipZ{0.f};        // Regional bedding tilt in Z, [-0.16, +0.16]
    float strataWarp{0.f};        // Regional folding amplitude in [0, 1]
    float hardness{0.5f};         // Rock hardness / erosion resistance in [0, 1]
    float karstPotential{0.f};    // Carbonate dissolution potential in [0, 1] (Phase I caves)
    float volcanicPotential{0.f}; // Igneous/basaltic activity in [0, 1] (Phase H/I)
    float mineralRichness{0.f};   // Regional ore-favorability in [-1, 1] (Phase I veins)

    // Continuous spatial fields at (worldX, worldZ):
    // strataOffset shifts vertical bedding planes smoothly across cliffs & chunks.
    float strataOffset{0.f};
    // Multi-scale C^2 continuous patch fields in [-1, 1] replacing 4x4 grids & salt-and-pepper.
    float macroPatch{0.f}; // ~56-block regional soil/lithology belts
    float mesoPatch{0.f};  // ~16-block natural scree, moss, podzol, clay/gravel bars
    float finePatch{0.f};  // ~6-block organic edge breakup
};

namespace detail
{

inline uint32_t mixGeologyHash(uint32_t h)
{
    h ^= h >> 16;
    h *= 0x7feb352du;
    h ^= h >> 15;
    h *= 0x846ca68bu;
    h ^= h >> 16;
    return h;
}

inline uint32_t hashLattice2D(int ix, int iz, uint32_t salt)
{
    return mixGeologyHash(salt ^ (static_cast<uint32_t>(ix) * 0x9e3779b9u)
                               ^ (static_cast<uint32_t>(iz) * 0x85ebca6bu));
}

inline float latticeSignedUnit(int ix, int iz, uint32_t salt)
{
    const uint32_t h = hashLattice2D(ix, iz, salt);
    return static_cast<float>(h & 0xFFFFu) * (2.f / 65535.f) - 1.f;
}

// Quintic-smoothed rotated 2D value noise in [-1, 1].
// Exact floor division handles negative coordinates without mirroring or seams.
inline float smoothValue2D(double x, double z, double invWavelength,
                           double cosA, double sinA, uint32_t salt)
{
    const double u = (cosA * x + sinA * z) * invWavelength;
    const double v = (cosA * z - sinA * x) * invWavelength;
    const int ix = static_cast<int>(std::floor(u));
    const int iz = static_cast<int>(std::floor(v));
    const float fx = static_cast<float>(u - ix);
    const float fz = static_cast<float>(v - iz);
    const float sx = fx * fx * fx * (fx * (fx * 6.f - 15.f) + 10.f);
    const float sz = fz * fz * fz * (fz * (fz * 6.f - 15.f) + 10.f);

    const float v00 = latticeSignedUnit(ix, iz, salt);
    const float v10 = latticeSignedUnit(ix + 1, iz, salt);
    const float v01 = latticeSignedUnit(ix, iz + 1, salt);
    const float v11 = latticeSignedUnit(ix + 1, iz + 1, salt);

    const float a = v00 + (v10 - v00) * sx;
    const float b = v01 + (v11 - v01) * sx;
    return a + (b - a) * sz;
}

struct GeologySite
{
    float x, z;
    float jitterX, jitterZ;
    float dipX, dipZ;
    float phase;
    float warp;
    float hardness;
    float karst;
    float volcanic;
    float mineral;
    uint32_t id;
    GeologyProvince primary;
};

struct GeologyStencil
{
    int seed{0};
    int x{std::numeric_limits<int>::max()};
    int z{0};
    std::array<GeologySite, 9> sites{};
};

inline thread_local GeologyStencil t_geologyStencil{};

inline GeologyProvince provinceFromRoll(uint32_t roll)
{
    if (roll < 25u) return GeologyProvince::Sedimentary;
    if (roll < 47u) return GeologyProvince::Granitic;
    if (roll < 70u) return GeologyProvince::Metamorphic;
    if (roll < 85u) return GeologyProvince::Volcanic;
    return GeologyProvince::Karst;
}

inline void provinceBaseTraits(GeologyProvince p, float &hardness, float &karst, float &volcanic)
{
    switch (p)
    {
    case GeologyProvince::Sedimentary: hardness = 0.35f; karst = 0.25f; volcanic = 0.05f; break;
    case GeologyProvince::Granitic:    hardness = 0.85f; karst = 0.05f; volcanic = 0.15f; break;
    case GeologyProvince::Metamorphic: hardness = 0.75f; karst = 0.10f; volcanic = 0.10f; break;
    case GeologyProvince::Volcanic:    hardness = 0.70f; karst = 0.02f; volcanic = 0.92f; break;
    case GeologyProvince::Karst:       hardness = 0.45f; karst = 0.92f; volcanic = 0.02f; break;
    default:                           hardness = 0.50f; karst = 0.10f; volcanic = 0.10f; break;
    }
}

} // namespace detail

inline void resetGeologyCache()
{
    detail::t_geologyStencil = detail::GeologyStencil{};
}

inline constexpr size_t geologyCacheBytes()
{
    return sizeof(detail::GeologyStencil);
}

inline detail::GeologyStencil &ensureGeologyStencil(int ix, int iz, int seed)
{
    auto &last = detail::t_geologyStencil;
    if (last.seed != seed || last.x != ix || last.z != iz)
    {
        last.seed = seed;
        last.x = ix;
        last.z = iz;
        const uint32_t baseSalt = static_cast<uint32_t>(seed) ^ 0x51f29a3du;
        int index = 0;
        for (int j = -1; j <= 1; ++j)
        {
            for (int i = -1; i <= 1; ++i)
            {
                const uint32_t h1 = detail::hashLattice2D(ix + i, iz + j, baseSalt);
                const uint32_t h2 = detail::mixGeologyHash(h1 ^ 0xa3c59ac3u);
                const uint32_t h3 = detail::mixGeologyHash(h2 ^ 0x6c8e9cf5u);
                const uint32_t h4 = detail::mixGeologyHash(h3 ^ 0x94d049bbu);
                auto sbyte = [](uint32_t h, int shift) {
                    return static_cast<float>((h >> shift) & 255u) * (2.f / 255.f) - 1.f;
                };
                auto ubyte = [](uint32_t h, int shift) {
                    return static_cast<float>((h >> shift) & 255u) * (1.f / 255.f);
                };
                // Full 32-bit multiply-high into [0, 100) from an independent hash
                // avoids 8-bit modulo bias and bit overlap with site traits.
                const uint32_t roll = static_cast<uint32_t>((static_cast<uint64_t>(h3) * 100ull) >> 32);
                const GeologyProvince primary = detail::provinceFromRoll(roll);
                float baseHard = 0.5f, baseKarst = 0.1f, baseVolc = 0.1f;
                detail::provinceBaseTraits(primary, baseHard, baseKarst, baseVolc);

                const float hard = std::clamp(baseHard + 0.12f * sbyte(h2, 0), 0.f, 1.f);
                const float karst = std::clamp(baseKarst + 0.08f * sbyte(h2, 8), 0.f, 1.f);
                const float volc = std::clamp(baseVolc + 0.08f * sbyte(h2, 16), 0.f, 1.f);

                last.sites[index++] = {
                    static_cast<float>(i),
                    static_cast<float>(j),
                    0.22f * sbyte(h1, 0),
                    0.22f * sbyte(h1, 8),
                    0.16f * sbyte(h1, 16),
                    0.16f * sbyte(h2, 24),
                    6.0f * sbyte(h4, 0),
                    ubyte(h4, 8),
                    hard,
                    karst,
                    volc,
                    sbyte(h4, 16),
                    h1 ? h1 : 1u,
                    primary
                };
            }
        }
    }
    return last;
}

namespace detail
{

inline const GeologyStencil &geologyStencilAt(int worldX, int worldZ, int seed,
                                              float &fx, float &fz)
{
    // Rotated (12/13, 5/13) at 1,280-block spacing: deliberately unaligned
    // with continental provinces ((0.8, 0.6) @ 1,536b), drainage (320b), and chunks (16b).
    constexpr double kCellSpacing = 1280.0;
    constexpr double kInvDenom = 1.0 / (13.0 * kCellSpacing);
    const double u = (12.0 * worldX + 5.0 * worldZ) * kInvDenom;
    const double v = (12.0 * worldZ - 5.0 * worldX) * kInvDenom;
    const int ix = static_cast<int>(std::floor(u));
    const int iz = static_cast<int>(std::floor(v));
    fx = static_cast<float>(u - ix);
    fz = static_cast<float>(v - iz);
    return ensureGeologyStencil(ix, iz, seed);
}

} // namespace detail

// Lightweight province-id lookup sharing the exact 9-site stencil cache without
// evaluating the 6 multi-scale noise fields (used by batch TerrainSample queries).
inline uint32_t geologyProvinceId(int worldX, int worldZ, int seed)
{
    float fx = 0.f, fz = 0.f;
    const auto &last = detail::geologyStencilAt(worldX, worldZ, seed, fx, fz);
    uint32_t id = 1u;
    float nearest = 2.f;
    for (const detail::GeologySite &site : last.sites)
    {
        const float dx = fx - site.x - 0.5f - site.jitterX;
        const float dz = fz - site.z - 0.5f - site.jitterZ;
        const float d2 = dx * dx + dz * dz;
        if (d2 < nearest)
        {
            nearest = d2;
            id = site.id;
        }
    }
    return id;
}

// Lightweight traits lookup (hardness, karst, volcanic, mineral richness)
// sharing the exact 9-site stencil blend without evaluating the 6 patch/fold fields.
inline GeologySample sampleGeologyTraits(int worldX, int worldZ, int seed)
{
    float fx = 0.f, fz = 0.f;
    const auto &last = detail::geologyStencilAt(worldX, worldZ, seed, fx, fz);
    GeologySample out{};
    out.hardness = 0.f;
    float total = 0.f;
    for (const detail::GeologySite &site : last.sites)
    {
        const float dx = fx - site.x - 0.5f - site.jitterX;
        const float dz = fz - site.z - 0.5f - site.jitterZ;
        const float t = std::max(0.f, 1.5625f - (dx * dx + dz * dz));
        const float w = t * t * t;
        total += w;
        out.hardness += w * site.hardness;
        out.karstPotential += w * site.karst;
        out.volcanicPotential += w * site.volcanic;
        out.mineralRichness += w * site.mineral;
    }
    const float invTotal = total > 0.f ? (1.f / total) : 1.f;
    out.hardness *= invTotal;
    out.karstPotential *= invTotal;
    out.volcanicPotential *= invTotal;
    out.mineralRichness *= invTotal;
    return out;
}

// Underground traits + mesoPatch only (used by cave/lake regional carving without
// evaluating the remaining 5 surface stratigraphic/patch noise fields).
inline GeologySample sampleGeologyUnderground(int worldX, int worldZ, int seed)
{
    GeologySample out = sampleGeologyTraits(worldX, worldZ, seed);
    out.mesoPatch = detail::smoothValue2D(static_cast<double>(worldX),
                                          static_cast<double>(worldZ),
                                          1.0 / 16.0, 8.0 / 17.0, 15.0 / 17.0,
                                          static_cast<uint32_t>(seed) ^ 0x2c1b3c6du);
    return out;
}

// Evaluate regional geological identity, smooth province weights, and
// continuous stratigraphic / multi-scale material fields at (worldX, worldZ).
inline GeologySample sampleGeology(int worldX, int worldZ, int seed)
{
    float fx = 0.f, fz = 0.f;
    const auto &last = detail::geologyStencilAt(worldX, worldZ, seed, fx, fz);

    GeologySample out{};
    out.hardness = 0.f;
    float total = 0.f;
    float nearest = 2.f;
    float regionalDip = 0.f;
    for (const detail::GeologySite &site : last.sites)
    {
        const float dx = fx - site.x - 0.5f - site.jitterX;
        const float dz = fz - site.z - 0.5f - site.jitterZ;
        const float d2 = dx * dx + dz * dz;
        if (d2 < nearest)
        {
            nearest = d2;
            out.provinceId = site.id;
        }
        const float t = std::max(0.f, 1.5625f - d2);
        const float w = t * t * t;
        total += w;
        out.weights[static_cast<size_t>(site.primary)] += w;
        out.strataDipX += w * site.dipX;
        out.strataDipZ += w * site.dipZ;
        out.strataWarp += w * site.warp;
        out.hardness += w * site.hardness;
        out.karstPotential += w * site.karst;
        out.volcanicPotential += w * site.volcanic;
        out.mineralRichness += w * site.mineral;
        // Translation-invariant bounded local bedding tilt (~12 blocks across one cell).
        regionalDip += w * (site.phase + 12.0f * (site.dipX * dx + site.dipZ * dz));
    }

    const float invTotal = total > 0.f ? (1.f / total) : 1.f;
    float bestWeight = -1.f;
    for (size_t p = 0; p < kGeologyProvinceCount; ++p)
    {
        out.weights[p] *= invTotal;
        if (out.weights[p] > bestWeight)
        {
            bestWeight = out.weights[p];
            out.dominant = static_cast<GeologyProvince>(p);
        }
    }
    out.strataDipX *= invTotal;
    out.strataDipZ *= invTotal;
    out.strataWarp *= invTotal;
    out.hardness *= invTotal;
    out.karstPotential *= invTotal;
    out.volcanicPotential *= invTotal;
    out.mineralRichness *= invTotal;
    regionalDip *= invTotal;

    const uint32_t s = static_cast<uint32_t>(seed);
    const double wx = static_cast<double>(worldX);
    const double wz = static_cast<double>(worldZ);

    // Multi-scale continuous patch fields on distinct non-axis-aligned rotations.
    out.macroPatch = detail::smoothValue2D(wx, wz, 1.0 / 56.0, 3.0 / 5.0, 4.0 / 5.0, s ^ 0x1b873593u);
    out.mesoPatch  = detail::smoothValue2D(wx, wz, 1.0 / 16.0, 8.0 / 17.0, 15.0 / 17.0, s ^ 0x2c1b3c6du);
    out.finePatch  = detail::smoothValue2D(wx, wz, 1.0 / 6.0,  7.0 / 25.0, 24.0 / 25.0, s ^ 0x6b43a9b5u);

    // Continuous stratigraphic vertical offset (max horizontal gradient ~0.25 blocks/block).
    const float broadFold = detail::smoothValue2D(wx, wz, 1.0 / 128.0, 20.0 / 29.0, 21.0 / 29.0, s ^ 0x4cf5ad43u);
    const float medFold   = detail::smoothValue2D(wx, wz, 1.0 / 36.0,  9.0 / 41.0,  40.0 / 41.0, s ^ 0x85ebca6bu);
    const float fineRipple = detail::smoothValue2D(wx, wz, 1.0 / 11.0, 11.0 / 61.0, 60.0 / 61.0, s ^ 0xc2b2ae35u);
    out.strataOffset = regionalDip
                     + 4.5f * broadFold
                     + (0.8f + 1.1f * out.strataWarp) * medFold
                     + 0.45f * fineRipple;

    return out;
}

// Coherent badlands stratigraphic sequence (replaces column-hashed band phase).
// Adjacent cliff columns share unbroken multi-block terracotta and red-sandstone
// strata with gentle regional dip and folding.
inline TextureType badlandsStrataAt(int worldY, const GeologySample &geo)
{
    static constexpr TextureType kBands[24] = {
        TERRACOTTA,        TERRACOTTA,        ORANGE_TERRACOTTA, ORANGE_TERRACOTTA,
        YELLOW_TERRACOTTA, TERRACOTTA,        RED_SANDSTONE,     RED_SANDSTONE,
        RED_TERRACOTTA,    RED_TERRACOTTA,    ORANGE_TERRACOTTA, WHITE_TERRACOTTA,
        TERRACOTTA,        TERRACOTTA,        BROWN_TERRACOTTA,  BROWN_TERRACOTTA,
        ORANGE_TERRACOTTA, YELLOW_TERRACOTTA, TERRACOTTA,        RED_TERRACOTTA,
        RED_SANDSTONE,     BROWN_TERRACOTTA,  WHITE_TERRACOTTA,  ORANGE_TERRACOTTA,
    };
    const float bedY = static_cast<float>(worldY) + 0.65f * geo.strataOffset + 0.12f * geo.finePatch;
    const int band = static_cast<int>(std::floor(bedY));
    const int idx = ((band % 24) + 24) % 24;
    return kBands[idx];
}

// Smoothly interfingered lithology province at (worldY, geo): pure inside a
// province core, organically interleaved beds across ~300-block transition zones.
inline GeologyProvince effectiveProvinceAt(int worldY, const GeologySample &geo)
{
    if (geo.weights[static_cast<size_t>(geo.dominant)] >= 0.72f)
        return geo.dominant;

    const float bedWave = std::sin((static_cast<float>(worldY) + geo.strataOffset) * 0.22f);
    GeologyProvince best = geo.dominant;
    float bestScore = -1.f;
    for (size_t p = 0; p < kGeologyProvinceCount; ++p)
    {
        const float w = geo.weights[p];
        if (w <= 0.01f) continue;
        // Distinct continuous modulation per province so transitions form natural beds/lenses.
        float mod = 0.f;
        switch (static_cast<GeologyProvince>(p))
        {
        case GeologyProvince::Sedimentary: mod =  0.14f * geo.macroPatch + 0.06f * bedWave; break;
        case GeologyProvince::Granitic:    mod = -0.14f * geo.macroPatch + 0.07f * geo.mesoPatch; break;
        case GeologyProvince::Metamorphic: mod =  0.12f * geo.mesoPatch  - 0.06f * bedWave; break;
        case GeologyProvince::Volcanic:    mod = -0.12f * geo.mesoPatch  + 0.08f * geo.macroPatch; break;
        case GeologyProvince::Karst:       mod =  0.10f * bedWave        - 0.08f * geo.mesoPatch; break;
        default: break;
        }
        const float score = w + mod;
        if (score > bestScore)
        {
            bestScore = score;
            best = static_cast<GeologyProvince>(p);
        }
    }
    return best;
}

// Coherent regional bedrock and exposed-cliff lithology.
// Preserves the deepslate/tuff deep basement contract (strictly y < 24) and
// deep ore-host blocks (STONE, ANDESITE, DIORITE, GRANITE, TUFF, DEEPSLATE)
// at ore-bearing underground depths while giving cliffs, mountain faces, and
// volcanic/sedimentary regions unmistakable geological character.
inline TextureType rockStrataAt(int worldY, const GeologySample &geo,
                                BiomeType biome, float density, bool exposedCliff)
{
    // Deep basement (strictly y < 24): smooth undulating deepslate contact with
    // coherent tuff lenses, preserving the y < 24 deepslate & deep-ore contract.
    if (worldY < 24)
    {
        const float deepslateTop = std::clamp(15.5f + 0.25f * geo.strataOffset + 1.8f * geo.mesoPatch, 12.0f, 18.0f);
        if (static_cast<float>(worldY) < deepslateTop)
        {
            const float tuffWave = std::sin((static_cast<float>(worldY) + geo.strataOffset) * 0.45f);
            if (tuffWave + 0.65f * geo.mesoPatch > 0.78f)
                return TUFF;
            return DEEPSLATE;
        }
        const float t = (static_cast<float>(worldY) - deepslateTop) / std::max(1.0f, 24.0f - deepslateTop);
        const float mix = t + 0.28f * geo.mesoPatch + 0.12f * geo.finePatch;
        if (mix < 0.42f) return DEEPSLATE;
        if (mix < 0.72f) return TUFF;
    }

    // Explicitly separate exposed surface/cliff skin from deep ore-hosting substrate.
    // Altitude (e.g. worldY >= 72) is never treated as exposure, and steep columns
    // only expose non-ore-host lithology within a bounded cliff-face depth.
    const bool surfaceSkin = density < 4.5f;
    const bool cliffFace = exposedCliff && density < 10.0f;
    const bool nearExposure = surfaceSkin || cliffFace;

    // Volcanic biome expresses igneous basalt/blackstone flows on the surface and
    // exposed cliff faces; deeper crust stays ore-hosting andesite/stone.
    if (biome == BIOME_VOLCANIC)
    {
        const float bedY = static_cast<float>(worldY) + 0.85f * geo.strataOffset;
        if (nearExposure)
        {
            const int band = ((static_cast<int>(std::floor(bedY * 0.35f)) % 8) + 8) % 8;
            if (band == 2 || band == 6) return BLACKSTONE;
            if (band == 4 && geo.mesoPatch > 0.15f) return ANDESITE;
            return (geo.macroPatch < -0.25f) ? BLACKSTONE : BASALT;
        }
        const int band = ((static_cast<int>(std::floor(bedY * 0.35f)) % 8) + 8) % 8;
        if (band == 2 || band == 6) return STONE;
        return ANDESITE;
    }

    const GeologyProvince prov = effectiveProvinceAt(worldY, geo);
    const float bedY = static_cast<float>(worldY) + geo.strataOffset;

    switch (prov)
    {
    case GeologyProvince::Sedimentary:
    {
        // Coherent horizontal/gently-dipping sedimentary beds.
        const int band = ((static_cast<int>(std::floor(bedY * 0.40f)) % 12) + 12) % 12;
        if (nearExposure && (band == 2 || band == 3 || band == 8))
        {
            if (biome == BIOME_BADLANDS) return badlandsStrataAt(worldY, geo);
            if (biome == BIOME_DESERT || biome == BIOME_SAVANNA || geo.macroPatch > 0.10f)
                return SANDSTONE;
        }
        if (band == 5 || band == 10) return ANDESITE;
        if (band == 7 && geo.mesoPatch > 0.20f) return DIORITE;
        return STONE;
    }
    case GeologyProvince::Granitic:
    {
        // Broad crystalline batholiths of granite, diorite, and stone (all ore hosts).
        const float batholith = 0.72f * geo.macroPatch + 0.28f * std::sin(bedY * 0.11f);
        if (batholith > 0.20f) return GRANITE;
        if (batholith < -0.24f) return DIORITE;
        if (geo.mesoPatch > 0.48f) return GRANITE;
        return STONE;
    }
    case GeologyProvince::Metamorphic:
    {
        // Folded alpine gneiss/slate bands (all ore hosts; dark basaltic bands only on high exposed cliff faces).
        const float foldedY = static_cast<float>(worldY) + 1.35f * geo.strataOffset;
        const int band = ((static_cast<int>(std::floor(foldedY * 0.45f)) % 10) + 10) % 10;
        if (band == 1 || band == 2 || band == 6) return ANDESITE;
        if (band == 4 && geo.mesoPatch > 0.15f) return DIORITE;
        if (band == 8 && cliffFace && worldY > 88 && geo.mesoPatch < -0.10f)
            return BASALT;
        return STONE;
    }
    case GeologyProvince::Volcanic:
    {
        // Exposed/shallow volcanic crust shows dark basalt/blackstone/andesite flows;
        // deep substrate keeps ore-hosting andesite/stone at all altitudes.
        if (nearExposure)
        {
            const int band = ((static_cast<int>(std::floor(bedY * 0.35f)) % 10) + 10) % 10;
            if (band == 2 || band == 7) return BLACKSTONE;
            if (band == 4 || band == 8) return ANDESITE;
            if (geo.macroPatch < -0.30f && (band == 5 || band == 9)) return BLACKSTONE;
            return BASALT;
        }
        const int band = ((static_cast<int>(std::floor(bedY * 0.35f)) % 8) + 8) % 8;
        if (band == 2 || band == 6) return STONE;
        return ANDESITE;
    }
    case GeologyProvince::Karst:
    {
        // Pale fractured carbonate strata: diorite + stone + andesite (all ore hosts),
        // with occasional travertine/dripstone seams on shallow exposed cliff faces.
        const int band = ((static_cast<int>(std::floor(bedY * 0.38f)) % 10) + 10) % 10;
        if (cliffFace && density < 3.0f && band == 5 && geo.mesoPatch > 0.30f)
            return DRIPSTONE_BLOCK;
        if (band == 0 || band == 1 || band == 4 || band == 7) return DIORITE;
        if (band == 8) return ANDESITE;
        return STONE;
    }
    default:
        return STONE;
    }
}

// Geology-aware boulder material for surface rock props.
inline TextureType boulderRockForGeology(const GeologySample &geo, Palette palette)
{
    if (palette == Palette::Wet || palette == Palette::Fungal)
        return MOSSY_COBBLESTONE;
    if (palette == Palette::Volcanic || geo.dominant == GeologyProvince::Volcanic)
        return BASALT;
    if (palette == Palette::Arid)
        return SANDSTONE;
    switch (geo.dominant)
    {
    case GeologyProvince::Granitic:    return (geo.mesoPatch > 0.f) ? GRANITE : DIORITE;
    case GeologyProvince::Metamorphic: return ANDESITE;
    case GeologyProvince::Karst:       return DIORITE;
    case GeologyProvince::Sedimentary: return (geo.macroPatch > 0.25f) ? SANDSTONE : COBBLESTONE;
    default:                           return COBBLESTONE;
    }
}

} // namespace worldgen
