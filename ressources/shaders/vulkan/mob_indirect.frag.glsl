#version 450
#extension GL_GOOGLE_include_directive : require
#include "frame_ubo.inc.glsl"
#include "surface_ambient.inc.glsl"
#include "colorspace.inc.glsl"
#include "material_grade.inc.glsl"
#include "cutout.inc.glsl"

layout(location=0) in vec3 worldPosition;
layout(location=1) in vec3 worldNormal;
layout(location=2) in vec2 texCoord;
layout(location=3) in float vSkyLight;
layout(location=4) in vec3 vBlockLightRGB;

layout(set=1, binding=0) uniform sampler2D mobTexture;
layout(location=0) out vec4 outIndirect;

void main() {
    vec4 texel = texture(mobTexture, texCoord);
    if (texel.a < kAlphaCutoutThreshold) discard;

    vec3 norm = normalize(worldNormal);
    float sky = clamp(vSkyLight, 0.0, 1.0);
    vec3 albedo = gradeSurfaceAlbedo(texel.rgb);
    vec3 indirect = albedo * surfaceAmbient(norm, sky, worldPosition);
    indirect = mix(indirect, dot(indirect, kRec709Luma) * vec3(0.62, 0.74, 1.05), frame.skyParams.w * 0.38);
    outIndirect = vec4(indirect, 1.0);
}
