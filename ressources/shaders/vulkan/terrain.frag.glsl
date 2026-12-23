#version 450
#extension GL_GOOGLE_include_directive : require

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
#include "depth.inc.glsl"
#include "sky_radiance.inc.glsl"
#include "surface_lighting.inc.glsl"
#include "material_grade.inc.glsl"
#include "cutout.inc.glsl"
#include "material_table.inc.glsl"

layout(set = 1, binding = 0) uniform sampler2DArray textureArray;

layout(location = 0) out vec4 outColor;

layout(set = 1, binding = 2, std430) readonly buffer SurfaceAtlas {
    uint size;
    uint samples[];
} reliefAtlas;

vec3 detailNormal(vec3 face, vec2 slope)
{
    // Match the greedy mesher's UV axes on both signs of each face.
    vec3 u = abs(face.x) > 0.5 ? vec3(0,0,1) : vec3(1,0,0);
    vec3 v = abs(face.y) > 0.5 ? vec3(0,0,1) : vec3(0,1,0);
    return normalize(face - u * slope.x - v * slope.y);
}

float blockTone(vec3 position, vec3 face)
{
    // The inward half-texel selects the owning voxel on either face sign.
    // Fade as projected fragments span a block to keep distant LOD quiet.
    float footprint = max(length(dFdx(position)), length(dFdy(position)));
    uvec3 cell = uvec3(ivec3(floor(position - face * 0.005)));
    uint h = cell.x * 1597334677u ^ cell.y * 3812015801u ^ cell.z * 2798796415u;
    h = (h ^ (h >> 16u)) * 0x7feb352du;
    return (float((h ^ (h >> 15u)) & 255u) / 255.0 - 0.5) *
           (1.0 - smoothstep(0.3, 0.9, footprint));
}

// Direct dielectric response: GGX distribution with Smith visibility and
// Schlick Fresnel. Return the specular BRDF times incident cosine.
float sunSpecular(vec3 n, vec3 l, vec3 v, float roughness, float f0)
{
    float nl = clamp(dot(n, l), 0.0, 1.0);
    float nv = clamp(dot(n, v), 0.0, 1.0);
    if (nl <= 0.0 || nv <= 0.0 || f0 <= 0.0) return 0.0;
    vec3 halfVector = l + v;
    vec3 h = halfVector * inversesqrt(max(dot(halfVector, halfVector), 1e-8));
    float nh = clamp(dot(n, h), 0.0, 1.0);
    float alpha = roughness * roughness;
    float a2 = alpha * alpha;
    float d = nh * nh * (a2 - 1.0) + 1.0;
    float distribution = a2 / (3.14159265 * d * d);
    float visibility = 0.5 / max(0.001, nl * sqrt(nv * nv * (1.0 - a2) + a2)
                                      + nv * sqrt(nl * nl * (1.0 - a2) + a2));
    float omvh = clamp(1.0 - dot(v, h), 0.0, 1.0);
    float omvh2 = omvh * omvh;
    float fresnel = f0 + (1.0 - f0) * (omvh2 * omvh2 * omvh);
    return nl * distribution * visibility * fresnel;
}

void main()
{
    uint layer = uint(vTextureIndex + 0.5);
    vec4 mat = materialTable.mats[layer];
    vec4 surface = materialTable.surfaces[layer];
    bool lavaSurface = (uint(mat.w + 0.5) & 16u) != 0u;
    vec2 surfaceUV = vTexCoord;
    if (lavaSurface) {
        // Slow coherent advection: molten rock, not water-speed ripples.
        float t = frame.skyParams.x;
        surfaceUV += vec2(t * 0.018, t * -0.012);
        surfaceUV += 0.025 * sin(vTexCoord.yx * 3.0 + vec2(t * 0.35, -t * 0.28));
    }
    vec4 texColor = texture(textureArray, vec3(surfaceUV, vTextureIndex));
    vec2 footprint = fwidth(surfaceUV) * float(reliefAtlas.size);
    float resolved = 1.0 - smoothstep(0.5, 1.5, max(footprint.x, footprint.y));
    vec3 norm = normalize(vNormal);
    vec3 rest = vFragPos - vWindOffset;
    float voxelTone = blockTone(rest, norm);
    // Lava advection affects RGB/detail only. Alpha-cutout resource packs
    // must use the same authored UV as the depth-only shadow caster.
    bool cutout = lavaSurface
        ? authoredTerrainCutout(textureArray, vTexCoord, vTextureIndex)
        : texColor.a < kAlphaCutoutThreshold;
    if (cutout)
        discard;

    vec3 color = texColor.rgb;

    if (vUseBiomeColor > 0.5) {
        // Tint grayscale resource-pack vegetation in linear light. Preserve
        // authored texture contrast; lighting supplies readability, not a
        // per-material gamma lift or a 2.9x chroma multiplier.
        float luminance = dot(texColor.rgb, kRec709Luma);
        float hi = max(texColor.r, max(texColor.g, texColor.b));
        float lo = min(texColor.r, min(texColor.g, texColor.b));
        float grayscaleFactor = 1.0 - clamp((hi - lo) / max(hi, 0.001) * 4.0, 0.0, 1.0);
        vec3 tint = mix(vec3(dot(vBiomeColor, kRec709Luma)), vBiomeColor, 0.85);
        color = mix(texColor.rgb, luminance * tint * 1.65, grayscaleFactor);

    }

    float dayFactor = frame.skyParams.y;
    float nightFactor = frame.skyParams.w;
    float sunsetFactor = frame.skyParams.z;
    float sky = clamp(vSkyLight, 0.0, 1.0);
    // Shadow debug visualization (issue #137): frame.visualParams.w selects
    // the mode. 1 = cascade index color, 2 = cascade blend band (only
    // cascades 0/1 blend — cascade 2 has no next), 3 = shadow texel density
    // (relative footprint, non-periodic), 4 = receiver light-space depth.
    // Terrain-only tool; mobs share the sampling path but not the output.
    int shadowDebugMode = int(frame.visualParams.w + 0.5);
    if (shadowDebugMode > 0)
    {
        // Diagnostics are not scene radiance; do not tag them for opaque haze.
        float s0 = frame.cascadeSplits.x, s1 = frame.cascadeSplits.y, s2 = frame.cascadeSplits.z;
        if (frame.projection[3][3] == 1.0 || receiverRange(vFragPos, vViewDepth) >= s2)
        {
            outColor = vec4(0.0, 0.0, 0.0, kSurfaceNone);
            return;
        }
        int cascade = vViewDepth < s0 ? 0 : (vViewDepth < s1 ? 1 : 2);
        if (shadowDebugMode == 1)
        {
            outColor = vec4(cascade == 0 ? vec3(1.0, 0.25, 0.25)
                          : cascade == 1 ? vec3(0.25, 1.0, 0.25)
                                         : vec3(0.30, 0.45, 1.0),
                            kSurfaceNone);
            return;
        }
        if (shadowDebugMode == 2)
        {
            float bandW = 0.0;
            const int maxCascade = max(int(frame.cascadeSplits.w + 0.5) - 1, 0);
            if (cascade < maxCascade)
            {
                float splitEnd = cascade == 0 ? s0 : s1;
                float splitStart = cascade == 0 ? 0.1 : s0;
                float band = max(splitEnd - splitStart, 1.0) * 0.12;
                bandW = clamp((vViewDepth - (splitEnd - band)) / max(band, 1e-3), 0.0, 1.0);
            }
            outColor = vec4(mix(vec3(0.05), vec3(1.0, 0.6, 0.1), bandW), kSurfaceNone);
            return;
        }
        if (shadowDebugMode == 3)
        {
            // Real world-units-per-texel relative to cascade 0, on a log
            // scale: 0 = same texel density as cascade 0, 1 = 16x coarser.
            float density = frame.cascadeTexelWorldSizes[cascade] /
                            max(frame.cascadeTexelWorldSizes.x, 1e-8);
            float t = clamp(log2(max(density, 1.0)) / 4.0, 0.0, 1.0);
            outColor = vec4(vec3(t), kSurfaceNone);
            return;
        }
        if (shadowDebugMode == 4)
        {
            // Receiver depth in the light-space ortho projection — already
            // [0,1] with GLM_FORCE_DEPTH_ZERO_TO_ONE (this is the receiver's
            // projected depth, not the shadow-map content; reading the map
            // back would need a separate non-comparison debug sampler).
            vec4 ls = csmCascadeMatrix(cascade) * vec4(vFragPos, 1.0);
            vec3 p = ls.xyz / max(ls.w, 1e-6);
            outColor = vec4(vec3(clamp(p.z, 0.0, 1.0)), kSurfaceNone);
            return;
        }
    }
    vec3 V = towardEye(vFragPos, frame.viewPos.xyz, frame.view, frame.projection);
    vec3 shadingNormal = norm;
    float roughness = surface.x;
    if (resolved > 0.001 && !lavaSurface) {
        uint size = reliefAtlas.size;
        uvec2 texel = min(uvec2(fract(surfaceUV) * float(size)), uvec2(size - 1u));
        uint sampleBits = reliefAtlas.samples[(layer * size + texel.y) * size + texel.x];
        vec4 detail = unpackUnorm4x8(sampleBits);
        vec2 slope = (detail.rg * 255.0 - 128.0) / 127.0;
        float relief = mix(surface.y, max(surface.y, 0.35), detail.a);
        shadingNormal = detailNormal(norm, slope * relief * resolved);
        roughness = mix(surface.x, max(detail.b, 0.17), detail.a * resolved);
    }

    vec4 variation = materialTable.variation[layer];
    float damp = 0.0;
    float patina = 0.0;
    float patchField = 0.0;
    if (any(notEqual(variation.xyz, vec3(0.0))) || surface.w > 0.0) {
        // Broad, slanted mineral bands and sparse sheltered patina. The axes
        // and amplitudes follow material family and never depend on chunk UVs.
        float strata = sin(dot(rest, vec3(0.047, 0.28, 0.031)) +
                          0.8 * sin(dot(rest.xz, vec2(0.042, -0.057))));
        patchField = sin(dot(rest.xz, vec2(0.12, 0.09))) *
                     sin(dot(rest, vec3(-0.081, 0.061, 0.15)));
        damp = smoothstep(0.03, 0.55, patchField) * mix(0.70, 0.30, sky) * variation.z;
        patina = smoothstep(0.28, 0.74, patchField - 0.18 * strata) * variation.y;
        color *= (1.0 + variation.x * (voxelTone + 0.35 * strata)) *
                 mix(vec3(1.0), vec3(0.80, 0.94, 0.73), patina) * (1.0 - 0.18 * damp);
        roughness = mix(roughness, roughness * 0.70, damp);
    }
    roughness = mix(max(roughness, 0.45), roughness, resolved);

    if (surface.w > 0.0) {
        // Vary whole sprays in rest space, keeping the pack alpha untouched.
        float crown = sin(dot(rest, vec3(0.39, 0.24, -0.31)) + 1.6 * patchField);
        color *= vec3(1.0) + vec3(0.19, 0.085, -0.09) * crown * surface.w;
        vec3 tilt = vec3(vWindOffset.x, vWindOffset.z, -vWindOffset.y) * 1.65;
        shadingNormal = normalize(shadingNormal + tilt + vec3(0.0, 0.20, 0.0));
    }

    SurfaceLight light = evaluateSurfaceLight(vFragPos, rest, norm, shadingNormal, vViewDepth, sky,
                                              vBlockLightRGB, surface.w);
    vec3 direct = directDiffuse(light);
    if (surface.w > 0.0) {
        float tissue = smoothstep(0.025, 0.48, dot(texColor.rgb, kRec709Luma));
        float vl = max(dot(-V, light.direction), 0.0);
        float scatter = vl * vl * vl;
        float back = 0.5 - 0.5 * dot(norm, light.direction);
        float transmission = surface.w * (0.32 + tissue) * (0.18 + 1.18 * scatter);
        direct += vec3(1.34, 1.05, 0.53) * transmission * back * light.visibility *
                  (1.0 - nightFactor);
        light.indirect += vec3(0.075, 0.094, 0.032) * surface.w * sky * dayFactor;
    }

    vec3 albedo = gradeSurfaceAlbedo(snowAlbedo(color, mat.w));
    vec3 rebound = mix(vec3(1.0), mix(vec3(1.0), color, 0.35), variation.w * sky);
    vec3 indirect = nightAdapt(albedo * light.indirect * rebound);
    // Vertex AO limits indirect diffuse and local bounce. The post pass
    // uses the recorded visibility to add only stronger screen contacts.
    float vertexVisibility = mix(0.58, 1.0, vAO);
    vec3 other = nightAdapt(albedo * (direct + light.local * vertexVisibility));
    float em = mat.y * frame.lightingParams.y;
    if (lavaSurface) {
        float heat = smoothstep(0.15, 0.85, max(texColor.r, max(texColor.g, texColor.b)));
        float pulse = 0.96 + 0.04 * sin(frame.skyParams.x * 0.8 + rest.x * 0.7 + rest.z * 0.5);
        indirect = texColor.rgb * light.indirect * 0.15;
        other = texColor.rgb * direct * 0.15 + texColor.rgb * em * mix(1.0, 1.8, heat) * pulse;
    } else {
        other += texColor.rgb * em * 1.2;
    }

    if (light.visibility > 0.0 && surface.z > 0.0) {
        float spec = sunSpecular(shadingNormal, light.direction, V, roughness, surface.z);
        float specScale = (uint(mat.w + 0.5) & 4u) != 0u ? mat.z : 1.0;
        other += light.tint * specScale * light.visibility * min(spec, 0.8);
    }

    if (roughness < 0.5 && surface.z > 0.0 && sky > 0.0) {
        vec3 reflected = reflect(-V, shadingNormal);
        float grazing = 1.0 - clamp(dot(shadingNormal, V), 0.0, 1.0);
        float g2 = grazing * grazing;
        float fresnel = surface.z + (1.0 - surface.z) * (g2 * g2 * grazing);
        float skyWeight = smoothstep(-0.05, 0.35, reflected.y) * sky * sky;
        vec3 radiance = environmentRadiance(vFragPos, reflected);
        other += radiance * fresnel * skyWeight * (1.0 - roughness) *
                 (1.0 - smoothstep(0.40, 0.50, roughness));
    }

    int debugMode = int(frame.visualParams.z + 0.5);
    if (debugMode > 0) {
        vec3 debugColor = color;
        if (debugMode == 2) debugColor = shadingNormal * 0.5 + 0.5;
        if (debugMode == 3) debugColor = vec3(roughness);
        if (debugMode == 4) debugColor = albedo * direct;
        if (debugMode == 5) debugColor = indirect;
        if (debugMode == 6) debugColor = vec3(vAO);
        if (debugMode == 7) debugColor = texColor.rgb * em;
        if (debugMode == 8) debugColor = vec3(damp, patina, 0.0);
        outColor = vec4(debugColor, kSurfaceNone);
        return;
    }
    vec4 aoDiffuse;
    composeSurface(vFragPos, sky, indirect, other, vertexVisibility,
                   lavaSurface ? kSurfaceLava : kSurfaceDiffuse, outColor, aoDiffuse);
}
