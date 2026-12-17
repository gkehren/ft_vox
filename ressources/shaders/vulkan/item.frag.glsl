#version 450
#extension GL_GOOGLE_include_directive : require
// Dropped item shading (issue #229): the mob lighting model (ambient +
// directional + hemisphere + block fill + shared atmosphere fog) sampling
// the BLOCK atlas array per instance layer. Items RECEIVE directional
// shadows like mobs but never CAST them (no shadow-pass pipeline in v1).
#include "frame_ubo.inc.glsl"
#include "surface_lighting.inc.glsl"
#include "cutout.inc.glsl"

layout(location=0) in vec3 worldPosition;
layout(location=1) in vec3 worldNormal;
layout(location=2) in vec2 texCoord;
layout(location=3) flat in float vLayer;
layout(location=4) in float vSkyLight;
layout(location=5) in vec3 vBlockLightRGB;

#include "material_table.inc.glsl"

layout(set=1, binding=0) uniform sampler2DArray blockAtlas;
layout(location=0) out vec4 outColor;
layout(location=1) out vec4 outIndirect;

void main() {
    vec4 texel = texture(blockAtlas, vec3(texCoord, vLayer));
    if (texel.a < kAlphaCutoutThreshold) discard;

    vec3 norm = normalize(worldNormal);
    float sky = clamp(vSkyLight, 0.0, 1.0);
    float viewDepth = -(frame.view * vec4(worldPosition, 1.0)).z;
    SurfaceLight light = evaluateSurfaceLight(worldPosition, norm, norm, viewDepth, sky,
                                              vBlockLightRGB, 0.0);
    // Item icons and drops retain pack color independently of the scene grade.
    vec3 albedo = texel.rgb;
    float emission = materialTable.mats[uint(vLayer + 0.5)].y * frame.lightingParams.y;
    vec3 indirect = nightAdapt(albedo * light.indirect);
    vec3 other = nightAdapt(albedo * (directDiffuse(light) + light.local)) + texel.rgb * emission;
    composeSurface(worldPosition, sky, indirect, other, 1.0, kSurfaceDiffuse, outColor, outIndirect);
}
