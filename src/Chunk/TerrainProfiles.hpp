#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

namespace worldgen
{
enum class Relief : uint8_t { Rolling, Plateau, Massif, Canyon, Cliffs, Basin, Count };
enum class Palette : uint8_t { Temperate, Cold, Arid, Wet, Alpine, Volcanic, Marine, Fungal };
enum class Decoration : uint8_t { Meadow, Woodland, Conifer, Tropical, Wetland, Desert, Alpine, Marine, Fungal };

inline float blend(float lo, float hi, float value)
{
    const float t = std::clamp((value - lo) / (hi - lo), 0.f, 1.f);
    return t * t * (3.f - 2.f * t);
}

// Canonical continental-transition thresholds in composed continentality noise space.
// Shared across geography sampling, height generation, and biome classification.
inline constexpr float kContinentOceanLo = -0.50f;
inline constexpr float kContinentCoastHi = -0.18f;
inline constexpr float kContinentInlandHi = 0.12f;
inline constexpr float kContinentShelfLo = -0.70f;
inline constexpr float kContinentShelfHi = -0.45f;

// Smooth ocean -> land transition in [0, 1].
inline float landFactor(float continentality)
{
    return blend(kContinentOceanLo, kContinentCoastHi, continentality);
}

// Smooth coast -> interior transition in [0, 1] used to attenuate relief near shores.
inline float inlandFactor(float continentality)
{
    return blend(kContinentCoastHi, kContinentInlandHi, continentality);
}

// Continental-shelf influence in [0, 1] in *continentality noise space*,
// NOT a physical block distance to the coastline.
inline float shelfFactor(float continentality)
{
    const float land = landFactor(continentality);
    return blend(kContinentShelfLo, kContinentShelfHi, continentality) * (1.f - land);
}

// Independent continuous masks. Allocate the remaining area after each
// landform so all six weights are nonnegative and sum to one.
inline std::array<float, 6> reliefWeights(float uplift, float fragmentation,
                                          float erosion, float weirdness)
{
    const float mountain = blend(-0.15f, 0.62f, uplift - 1.15f * erosion);
    const float table = (1.f - mountain) * blend(-0.12f, 0.38f, 1.6f * erosion - weirdness);
    const float canyon = table * blend(-0.15f, 0.53f, fragmentation + erosion);
    const float remaining = 1.f - mountain - table;
    const float cliffs = remaining * blend(0.18f, 0.70f, weirdness + 0.45f * fragmentation);
    const float basin = (remaining - cliffs) * blend(0.18f, 0.75f, -uplift + erosion);
    return {remaining - cliffs - basin, table - canyon, mountain, canyon, cliffs, basin};
}

struct FeatureBounds
{
    int radius;
    int height;
    float maxSlope;
};
inline constexpr FeatureBounds smallTree{4, 20, 2.5f};
inline constexpr FeatureBounds matureTree{8, 38, 1.5f};
inline constexpr FeatureBounds groundProp{3, 4, 1.5f};
inline constexpr int maxFeatureRadius = matureTree.radius;
inline constexpr int candidateCellSize = 4;

// Mathematical floor division, including negative world coordinates.
inline int cellAt(int coordinate)
{
    const int q = coordinate / candidateCellSize;
    return q - (coordinate % candidateCellSize < 0 ? 1 : 0);
}
} // namespace worldgen
