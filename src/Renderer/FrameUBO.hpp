#pragma once

#include <glm/glm.hpp>
#include <cstdint>

/// Single std140 FrameUBO contract shared by C++ and GLSL (terrain/water/sky/overlay).
/// GLSL layout is AUTO-GENERATED from this struct by cmake/GenerateFrameUboGlsl.cmake
/// → frame_ubo.inc.glsl (included by shaders). Do not hand-edit the generated file.
struct FrameUBO
{
	glm::mat4 view;
	glm::mat4 projection;
	glm::mat4 cascadeMatrix0;
	glm::mat4 cascadeMatrix1;
	glm::mat4 cascadeMatrix2;
	glm::vec4 viewPos;
	glm::vec4 lightDirection;
	glm::vec4 fogColor; // linear haze RGB, w = automatic biome atmosphere
	glm::vec4 fogParams;	 // start, end, density, heightFalloff
	glm::vec4 lightParams;	 // ambient, diffuse, air horizon range, colorBoost
	glm::vec4 visualParams;	 // material saturation, contrast, materialDebug, shadowDebug
	glm::vec4 sunDir; // xyz direction, w regional cloud moisture [0,1]
	glm::vec4 moonDir; // xyz direction, w screen-space AO intensity (0 = no AO this frame)
	glm::vec4 skyParams;	 // time, day, sunset, night
	glm::vec4 cascadeSplits; // xyz ends, w = count
	glm::vec4 moonAmbient;	 // rgb + strength
	glm::vec4 lightingParams;	 // blockLightScale, emissiveScale, fogBaseY, underwater
	glm::vec4 waterParams;	 // wave, refraction, specular, foam
	glm::vec4 cascadeBiasScales; // xyz = normalized-depth units per world texel (worldUnitsPerTexel/depthSpan), w = map resolution
	glm::vec4 cascadeTexelWorldSizes; // xyz = world units per texel XY per cascade (debug density), w = receiver PCF taps
	glm::vec4 cascadeGridOffsets01;   // xy = cascade0 snapped light-grid offset, zw = cascade1 (unused by shader; kept for layout)
	glm::vec4 cascadeGridOffsets2;	  // xy = cascade2 snapped light-grid offset (unused), zw = water lattice center XZ (also in overview)
	glm::vec4 waterGrid[289]; // XZ current, ocean minus basin, ice minus marsh
	glm::vec4 waterQuality; // SSR steps, range, view thickness, signed tier (negative disables caustics)
	glm::vec4 waterSurfaceParams; // roughness, debug view, camera skylight reach, full seabed range in blocks
};

// 624 bytes of frame parameters plus a 17 x 17 std140 water lattice.
static_assert(sizeof(FrameUBO) == 5248, "FrameUBO std140 size must match GLSL (no dead postParams)");
