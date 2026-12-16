#version 450
#extension GL_GOOGLE_include_directive : require
#include "frame_ubo.inc.glsl"
#include "surface_lighting.inc.glsl"
#include "material_grade.inc.glsl"
#include "cutout.inc.glsl"

layout(location=0) in vec3 worldPosition;
layout(location=1) in vec3 worldNormal;
layout(location=2) in vec2 texCoord;
layout(location=3) in float vSkyLight;
layout(location=4) in vec3 vBlockLightRGB;

layout(set=1, binding=0) uniform sampler2D mobTexture;
layout(location=0) out vec4 outColor;
layout(location=1) out vec4 outIndirect;

void main() {
    vec4 texel = texture(mobTexture, texCoord);
    if (texel.a < kAlphaCutoutThreshold) discard;

    vec3 norm = normalize(worldNormal);
    float sky = clamp(vSkyLight, 0.0, 1.0);
    float viewDepth = -(frame.view * vec4(worldPosition, 1.0)).z;
    SurfaceLight light = evaluateSurfaceLight(worldPosition, norm, norm, viewDepth, sky,
                                              vBlockLightRGB, 0.0);
    vec3 albedo = gradeSurfaceAlbedo(texel.rgb);
    float emission = 0.0;
    vec3 indirect = nightAdapt(albedo * light.indirect);
    vec3 other = nightAdapt(albedo * (directDiffuse(light) + light.local)) + texel.rgb * emission;
    composeSurface(worldPosition, sky, indirect, other, 1.0, kSurfaceDiffuse, outColor, outIndirect);
}
