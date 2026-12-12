#pragma once

#include <Chunk/TerrainProfiles.hpp>
#include <utils.hpp>

namespace worldgen
{
struct Climate
{
  float temperature;
  float humidity;
};

// Pre-channel climate for drainage. Elevation is relative to sea level.
inline Climate baseClimate(float regionalAir, float regionalMoisture,
                           float localAir, float localMoisture,
                           float continentality, float elevation)
{
  const float coast = 1.f - blend(kContinentShelfHi, 0.02f, continentality);
  const float rise = std::max(0.f, elevation);
  const float air = 0.78f * regionalAir + 0.24f * localAir;
  return {std::clamp(air * (1.f - 0.19f * coast) - 0.0038f * rise, -1.f, 1.f),
          std::clamp(0.76f * regionalMoisture + 0.24f * localMoisture
                     + 0.16f * coast - 0.0016f * rise - 0.12f * air, -1.f, 1.f)};
}

inline float riparianMoisture(float humidity, float proximity)
{
  return humidity + 0.12f * proximity * (1.f - humidity);
}

// Boreal trees can precede the snow line. Never use this weight for soil.
inline float spruceAffinity(float temperature)
{
  return 1.f - blend(-0.40f, -0.29f, temperature);
}

inline bool canExchangeSurface(Palette owner, bool ownerSnow, Palette other, bool otherSnow)
{
  return !ownerSnow && !otherSnow && owner != Palette::Marine && other != Palette::Marine;
}

inline float woodlandScore(float moisture, float erosion, float flora)
{
  return moisture + 0.20f * flora - 0.18f * erosion;
}

inline BiomeType temperateForest(float moisture, float flora)
{
  if (moisture > 0.25f)
    return flora < -0.22f ? BIOME_REDWOOD_FOREST : BIOME_DARK_FOREST;
  if (flora > 0.56f) return BIOME_CHERRY_GROVE;
  if (flora > 0.23f) return BIOME_BIRCH_FOREST;
  if (flora < -0.30f) return BIOME_AUTUMN_FOREST;
  return BIOME_FOREST;
}

struct Ecotone
{
  BiomeType neighbor;
  float weight;
};

// Evaluate the adjacent community at this column, even when its nearest
// canonical member is beyond the chunk halo. No neighbor chunk queries.
inline Ecotone ecotone(BiomeType owner, float wet, float erosion, float flora, float height)
{
  const float canopy = woodlandScore(wet, erosion, flora);
  switch (owner)
  {
  case BIOME_PLAINS: case BIOME_FLOWER_MEADOW:
    return {temperateForest(wet, flora), blend(-0.15f, 0.15f, canopy)};
  case BIOME_FOREST: case BIOME_BIRCH_FOREST: case BIOME_AUTUMN_FOREST:
  case BIOME_CHERRY_GROVE: case BIOME_DARK_FOREST: case BIOME_REDWOOD_FOREST:
    return {flora > 0.32f ? BIOME_FLOWER_MEADOW : BIOME_PLAINS,
            1.f - blend(-0.15f, 0.15f, canopy)};
  case BIOME_DESERT: case BIOME_BADLANDS:
    return {BIOME_SAVANNA, blend(-0.31f, -0.13f, wet)};
  case BIOME_SAVANNA:
    if (wet < 0.f)
      return {erosion < -0.10f ? BIOME_BADLANDS : BIOME_DESERT,
              1.f - blend(-0.31f, -0.13f, wet)};
    return {flora > 0.18f ? BIOME_BAMBOO_JUNGLE : BIOME_JUNGLE, blend(0.01f, 0.21f, wet)};
  case BIOME_JUNGLE: case BIOME_BAMBOO_JUNGLE:
    return {BIOME_SAVANNA, 1.f - blend(0.01f, 0.21f, wet)};
  case BIOME_MOUNTAINS:
    return {canopy > 0.f ? temperateForest(wet, flora) : BIOME_PLAINS,
            1.f - blend(120.f, 132.f, height)};
  default: return {owner, 0.f};
  }
}
} // namespace worldgen
