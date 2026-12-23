#pragma once

#include "utils.hpp"
#include "Renderer/Lighting.hpp"
#include "Renderer/MinecraftTextures.hpp"

#include <glm/glm.hpp>
#include <array>
#include <cstdint>

/// CPU material policy (wind / emissive / ice). Shaders use matching helpers via tex index.
namespace materials
{

enum Flags : uint32_t
{
	None = 0,
	FoliageWind = 1u << 0,
	Emissive = 1u << 1,
	IceSpec = 1u << 2,
	RootedWind = 1u << 3,
	LavaSurface = 1u << 4,
	SnowAlbedo = 1u << 5, // see snowAlbedo() in material_table.inc.glsl
};

struct MaterialInfo
{
	uint32_t flags{None};
	float windStrength{0.f};
	float emissive{0.f};
	float iceSpec{0.f};
};

inline MaterialInfo infoFor(TextureType t)
{
	MaterialInfo m{};
	if (t == LAVA)
		m.flags |= LavaSurface;
	if (blockIsFoliage(t))
	{
		m.flags |= FoliageWind;
		// Stiff needles and dense crowns bend less than fine deciduous sprays.
		switch (t)
		{
		case SPRUCE_LEAVES: case DARK_OAK_LEAVES: m.windStrength = 0.095f; break;
		case BIRCH_LEAVES: case CHERRY_LEAVES: m.windStrength = 0.16f; break;
		default: m.windStrength = 0.14f; break;
		}
	}
	else if (blockShape(t) == BlockShape::Cross && t != SEAGRASS)
	{
		m.flags |= FoliageWind | RootedWind;
		m.windStrength = 0.08f;
	}
	if (t == SNOW)
		m.flags |= SnowAlbedo;
	if (t == SNOW || blockIsIce(t))
	{
		m.flags |= IceSpec;
		m.iceSpec = (t == SNOW) ? 0.62f : (t == PACKED_ICE ? 0.72f : 0.85f);
	}
	const float em = lighting::emissiveIntensityForBlock(static_cast<uint8_t>(t));
	if (em > 0.f)
	{
		m.flags |= Emissive;
		m.emissive = em;
	}
	return m;
}

inline MaterialInfo infoForIndex(uint8_t texIdx)
{
	if (texIdx >= static_cast<uint8_t>(TextureType::COUNT))
		return {};
	return infoFor(static_cast<TextureType>(texIdx));
}

inline bool hasFoliageWind(uint8_t texIdx)
{
	return (infoForIndex(texIdx).flags & FoliageWind) != 0;
}

inline float windStrength(uint8_t texIdx)
{
	return infoForIndex(texIdx).windStrength;
}

inline float emissiveStrength(uint8_t texIdx)
{
	return infoForIndex(texIdx).emissive;
}

inline float iceSpecStrength(uint8_t texIdx)
{
	return infoForIndex(texIdx).iceSpec;
}

// Perceptual roughness, texel relief, normal-incidence reflectance and
// diffuse translucency. Ores keep a rough host with stronger reflectance.
inline glm::vec4 surfaceFor(TextureType type)
{
	if (blockIsFoliage(type))
		return {0.53f, 0.12f, 0.028f, 1.f};
	if (blockIsSmallDetail(type))
		return {0.78f, 0.f, 0.018f, 0.55f};
	if (blockIsIce(type) || type == GLASS)
		return {0.27f, 0.f, 0.04f, 0.f};
	switch (type)
	{
	case LAVA:
	case MAGMA:
	case WATER:
		return {1.f, 0.f, 0.f, 0.f};
	case SNOW:
		return {0.59f, 0.10f, 0.025f, 0.f};
	case MUD:
		return {0.42f, 0.28f, 0.035f, 0.f};
	case GRASS_TOP:
	case GRASS_SIDE:
	case MOSS_BLOCK:
	case DIRT:
	case COARSE_DIRT:
	case PODZOL:
	case SAND:
	case RED_SAND:
		return {0.94f, 0.24f, 0.015f, 0.f};
	case BRICKS:
	case STONE_BRICKS:
	case COBBLESTONE:
	case MOSSY_COBBLESTONE:
		return {0.76f, 0.52f, 0.035f, 0.f};
	case OAK_LOG: case BIRCH_LOG: case SPRUCE_LOG: case JUNGLE_LOG:
	case ACACIA_LOG: case DARK_OAK_LOG: case CHERRY_LOG: case MANGROVE_LOG:
		return {0.89f, 0.62f, 0.023f, 0.f};
	case OAK_LOG_TOP: case BIRCH_LOG_TOP: case SPRUCE_LOG_TOP: case JUNGLE_LOG_TOP:
	case ACACIA_LOG_TOP: case DARK_OAK_LOG_TOP: case CHERRY_LOG_TOP: case MANGROVE_LOG_TOP:
		return {0.74f, 0.38f, 0.029f, 0.f};
	case COPPER_ORE: case IRON_ORE: case GOLD_ORE: case DIAMOND_ORE:
	case DEEPSLATE_COPPER_ORE: case DEEPSLATE_IRON_ORE: case DEEPSLATE_GOLD_ORE: case DEEPSLATE_DIAMOND_ORE:
		return {0.65f, 0.42f, 0.064f, 0.f};
	case SANDSTONE: case RED_SANDSTONE:
		return {0.87f, 0.32f, 0.021f, 0.f};
	case CLAY:
		return {0.65f, 0.19f, 0.036f, 0.f};
	case OAK_PLANKS:
		return {0.60f, 0.32f, 0.028f, 0.f};
	default:
		return {0.82f, 0.36f, 0.032f, 0.f};
	}
}

// Block-level contrast, patch patina, dampness sensitivity, diffuse rebound.
inline glm::vec4 variationFor(TextureType type)
{
	if (blockIsFoliage(type) || blockIsSmallDetail(type))
		return {0.14f, 0.24f, 0.10f, 0.42f};
	switch (type)
	{
	case STONE: case DEEPSLATE: case COBBLESTONE: case MOSSY_COBBLESTONE:
		return {0.15f, 0.42f, 0.48f, 0.32f};
	case MUD: case CLAY: case DIRT: case GRAVEL:
		return {0.16f, 0.22f, 0.86f, 0.38f};
	case SAND: case RED_SAND: case SANDSTONE: case RED_SANDSTONE:
		return {0.09f, 0.f, 0.26f, 0.34f};
	case SNOW: case GLASS: case LAVA: case WATER: case MAGMA:
		return {0.f, 0.f, 0.f, 0.f};
	default:
		return {0.07f, 0.f, 0.16f, 0.20f};
	}
}

/// GPU-facing table: one vec4 per TextureType (x=wind, y=emissive, z=ice, w=flags as float).
struct MaterialTableUBO
{
	std::array<glm::vec4, 256> entries{};
	std::array<glm::vec4, 256> surfaces{};
	std::array<glm::vec4, 256> variation{};
};

inline MaterialTableUBO buildGpuTable()
{
	MaterialTableUBO t{};
	for (int i = 0; i < static_cast<int>(TextureType::COUNT); ++i)
	{
		const MaterialInfo m = infoFor(static_cast<TextureType>(i));
		t.surfaces[static_cast<size_t>(i)] = surfaceFor(static_cast<TextureType>(i));
		t.variation[static_cast<size_t>(i)] = variationFor(static_cast<TextureType>(i));
		t.entries[static_cast<size_t>(i)] =
			glm::vec4(m.windStrength, m.emissive, m.iceSpec, static_cast<float>(m.flags));
	}
	return t;
}

} // namespace materials
