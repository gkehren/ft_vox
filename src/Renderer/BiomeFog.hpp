#pragma once

#include <Engine/EngineDefs.hpp>

namespace atmosphere
{
// Signed warmth and moisture. Blend these before evaluating the palette so
// a transition across a biome edge is independent of frame rate and speed.
inline glm::vec2 climate(BiomeType biome)
{
	switch (biome)
	{
	case BIOME_GLACIER:
	case BIOME_ICE_SPIKES:
	case BIOME_SNOWY_MOUNTAINS:
	case BIOME_SNOWY_TUNDRA:
		return {-1.f, 0.32f};
	case BIOME_FROZEN_OCEAN:
	case BIOME_FROZEN_RIVER:
	case BIOME_SNOWY_TAIGA:
		return {-0.9f, 0.65f};
	case BIOME_MOUNTAINS:
		return {-0.62f, 0.15f};
	case BIOME_MOOR:
	case BIOME_DARK_FOREST:
	case BIOME_REDWOOD_FOREST:
		return {-0.36f, 0.82f};
	case BIOME_OCEAN:
	case BIOME_RIVER:
		return {-0.3f, 0.65f};
	case BIOME_SWAMP:
	case BIOME_MANGROVE_SWAMP:
		return {0.12f, 1.f};
	case BIOME_JUNGLE:
	case BIOME_BAMBOO_JUNGLE:
	case BIOME_OASIS:
		return {0.55f, 0.85f};
	case BIOME_DESERT:
	case BIOME_BADLANDS:
		return {1.f, 0.04f};
	case BIOME_SAVANNA:
	case BIOME_VOLCANIC:
	case BIOME_AUTUMN_FOREST:
		return {0.78f, 0.25f};
	case BIOME_CHERRY_GROVE:
	case BIOME_FLOWER_MEADOW:
	case BIOME_BEACH:
	case BIOME_CORAL_REEF:
		return {0.42f, 0.38f};
	case BIOME_FOREST:
	case BIOME_BIRCH_FOREST:
	case BIOME_MUSHROOM_FIELDS:
		return {0.04f, 0.55f};
	default:
		return {0.f, 0.25f};
	}
}

// x signed warmth, y humidity, z local layer altitude, w coastal influence.
// Published biome and height are the only column fields available pre-v4.
inline glm::vec4 environment(BiomeType biome, int height)
{
	// Replicated voxel-only chunks have zero-filled columns. Biome
	// ordinal zero is frozen ocean, so it cannot identify missing data.
	if (height <= 0) return {climate(BIOME_PLAINS), 64.f, 0.f};
	const bool water = biome == BIOME_OCEAN || biome == BIOME_RIVER || biome == BIOME_BEACH ||
		biome == BIOME_FROZEN_OCEAN || biome == BIOME_FROZEN_RIVER || biome == BIOME_CORAL_REEF;
	return {climate(biome), glm::clamp(float(height), 48.f, 144.f), water ? 1.f : 0.f};
}

// Apply once to the freshly derived view-distance envelope.
inline void applyClimate(ShaderParameters &p, glm::vec2 climate)
{
	if (!p.automaticAtmosphere)
		return;

	const float warm = glm::max(climate.x, 0.f);
	const float cold = glm::max(-climate.x, 0.f);
	const float moisture = climate.y;
	// Sunrise and sunset have opposite horizontal solar directions.
	const float morning = glm::smoothstep(-0.4f, 0.4f, p.sunDirection.x);
	const float twilight = 1.f - glm::smoothstep(0.f, 0.38f, std::abs(p.sunDirection.y));
	const glm::vec3 noon = glm::mix(glm::vec3(0.39f, 0.58f, 0.79f),
		glm::vec3(0.85f, 0.56f, 0.30f), warm);
	const glm::vec3 daylight = glm::mix(noon, glm::vec3(0.31f, 0.62f, 0.94f), cold);
	const glm::vec3 peach = glm::mix(glm::vec3(0.92f, 0.34f, 0.15f),
		glm::vec3(0.92f, 0.54f, 0.38f), morning);
	const glm::vec3 dusk = glm::mix(peach, glm::vec3(0.44f, 0.36f, 0.66f), cold * 0.85f);
	const glm::vec3 night = glm::mix(glm::vec3(0.018f, 0.023f, 0.055f),
		glm::vec3(0.016f, 0.047f, 0.094f), cold);
	const glm::vec3 color = glm::mix(glm::mix(daylight, dusk, twilight), night, p.nightFactor);

	// Use the view-scaled envelope as input on every frame. Moist air
	// thickens most at dawn, while dry valleys retain a longer sight line.
	const float mist = moisture * (0.46f + 0.54f * morning * twilight);
	const float reach = 1.f - 0.46f * mist - 0.15f * cold - 0.12f * twilight;
	const float density = 8.f + 19.f * mist + 5.f * cold + 4.f * twilight;
	p.fogColor = color;
	p.fogStart *= 0.47f * reach;
	p.fogEnd *= 0.89f * reach;
	p.fogDensity *= density;
}

inline void applyEnvironment(ShaderParameters &p, glm::vec4 region)
{
	if (!p.automaticAtmosphere) return;
	const float coast = glm::clamp(region.w, 0.f, 1.f);
	const float moisture = glm::mix(region.y, 0.94f, coast);
	p.cloudMoisture = glm::clamp(moisture, 0.f, 1.f);
	applyClimate(p, {region.x, moisture});
	// Damp basins pool mist near the valley floor. Exposed dry slopes
	// carry a thinner, taller dust layer. Preserve the manual base setting.
	p.regionalLayer = glm::vec2(glm::mix(64.f, region.z, 0.65f) - 64.f,
		glm::mix(0.65f, 1.8f, moisture));
	p.fogColor = glm::mix(p.fogColor, glm::vec3(0.29f, 0.59f, 0.69f), 0.24f * coast * p.dayFactor);
}
}
