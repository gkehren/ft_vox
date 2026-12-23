#version 450
#extension GL_GOOGLE_include_directive : require

// Half-resolution indirect-diffuse + vertex-visibility pass (issue #385).
// Matches terrain.frag.glsl's exact indirect diffuse and vertexVisibility math
// without shadows, relief normals, specular, reflections, or emission.
layout(location = 0) in vec3 vFragPos;
layout(location = 1) in vec3 vNormal;
layout(location = 2) in vec2 vTexCoord;
layout(location = 3) in float vTextureIndex;
layout(location = 4) in float vUseBiomeColor;
layout(location = 5) in vec3 vBiomeColor;
layout(location = 6) in float vAO;
layout(location = 7) in float vSkyLight;
layout(location = 8) in vec3 vBlockLightRGB;
layout(location = 9) in float vViewDepth;
layout(location = 10) in vec3 vWindOffset;

#include "frame_ubo.inc.glsl"
#include "surface_ambient.inc.glsl"
#include "colorspace.inc.glsl"
#include "material_grade.inc.glsl"
#include "cutout.inc.glsl"
#include "material_table.inc.glsl"

layout(set = 1, binding = 0) uniform sampler2DArray textureArray;
layout(location = 0) out vec4 outIndirect;

void main()
{
    uint layer = uint(vTextureIndex + 0.5);
    vec4 mat = materialTable.mats[layer];
    vec4 surface = materialTable.surfaces[layer];
    bool lavaSurface = (uint(mat.w + 0.5) & 16u) != 0u;
    vec2 surfaceUV = vTexCoord;
    if (lavaSurface) {
        float t = frame.skyParams.x;
        surfaceUV += vec2(t * 0.018, t * -0.012);
        surfaceUV += 0.025 * sin(vTexCoord.yx * 3.0 + vec2(t * 0.35, -t * 0.28));
    }
    vec4 texColor = texture(textureArray, vec3(surfaceUV, vTextureIndex));
    bool cutout = lavaSurface
        ? authoredTerrainCutout(textureArray, vTexCoord, vTextureIndex)
        : texColor.a < kAlphaCutoutThreshold;
    if (cutout)
        discard;

    int shadowDebugMode = int(frame.visualParams.w + 0.5);
    int debugMode = int(frame.visualParams.z + 0.5);
    if (shadowDebugMode > 0 || debugMode > 0) {
        outIndirect = vec4(0.0, 0.0, 0.0, 0.0);
        return;
    }

    vec3 color = texColor.rgb;
    if (vUseBiomeColor > 0.5) {
        float luminance = dot(texColor.rgb, kRec709Luma);
        float hi = max(texColor.r, max(texColor.g, texColor.b));
        float lo = min(texColor.r, min(texColor.g, texColor.b));
        float grayscaleFactor = 1.0 - clamp((hi - lo) / max(hi, 0.001) * 4.0, 0.0, 1.0);
        vec3 tint = mix(vec3(dot(vBiomeColor, kRec709Luma)), vBiomeColor, 0.85);
        color = mix(texColor.rgb, luminance * tint * 1.65, grayscaleFactor);
    }

    vec3 norm = normalize(vNormal);
    vec3 rest = vFragPos - vWindOffset;
    float footprint = max(length(dFdx(rest)), length(dFdy(rest)));
    uvec3 cell = uvec3(ivec3(floor(rest - norm * 0.005)));
    uint h = cell.x * 1597334677u ^ cell.y * 3812015801u ^ cell.z * 2798796415u;
    h = (h ^ (h >> 16u)) * 0x7feb352du;
    float voxelTone = (float((h ^ (h >> 15u)) & 255u) / 255.0 - 0.5) *
                      (1.0 - smoothstep(0.3, 0.9, footprint));

    float sky = clamp(vSkyLight, 0.0, 1.0);
    float dayFactor = frame.skyParams.y;
    vec4 variation = materialTable.variation[layer];
    float patchField = 0.0;
    if (any(notEqual(variation.xyz, vec3(0.0))) || surface.w > 0.0) {
        float strata = sin(dot(rest, vec3(0.047, 0.28, 0.031)) +
                           0.8 * sin(dot(rest.xz, vec2(0.042, -0.057))));
        patchField = sin(dot(rest.xz, vec2(0.12, 0.09))) *
                     sin(dot(rest, vec3(-0.081, 0.061, 0.15)));
        float damp = smoothstep(0.03, 0.55, patchField) * mix(0.70, 0.30, sky) * variation.z;
        float patina = smoothstep(0.28, 0.74, patchField - 0.18 * strata) * variation.y;
        color *= (1.0 + variation.x * (voxelTone + 0.35 * strata)) *
                 mix(vec3(1.0), vec3(0.80, 0.94, 0.73), patina) * (1.0 - 0.18 * damp);
    }
    if (surface.w > 0.0) {
        float crown = sin(dot(rest, vec3(0.39, 0.24, -0.31)) + 1.6 * patchField);
        color *= vec3(1.0) + vec3(0.19, 0.085, -0.09) * crown * surface.w;
    }

    vec3 ambient = surfaceAmbient(norm, sky, vFragPos);
    if (surface.w > 0.0)
        ambient += vec3(0.075, 0.094, 0.032) * surface.w * sky * dayFactor;

    vec3 albedo = gradeSurfaceAlbedo(snowAlbedo(color, mat.w));
    vec3 rebound = mix(vec3(1.0), mix(vec3(1.0), color, 0.35), variation.w * sky);
    vec3 indirect = lavaSurface
        ? texColor.rgb * ambient * 0.15
        : mix(albedo * ambient * rebound,
              dot(albedo * ambient * rebound, kRec709Luma) * vec3(0.62, 0.74, 1.05),
              frame.skyParams.w * 0.38);
    float vertexVisibility = mix(0.58, 1.0, vAO);
    // Pack the opaque surface class into the fp16 sign bit with full precision:
    // +visibility = kSurfaceDiffuse, -visibility = kSurfaceLava, 0 = sky/empty.
    outIndirect = vec4(indirect * vertexVisibility, lavaSurface ? -vertexVisibility : vertexVisibility);
}
