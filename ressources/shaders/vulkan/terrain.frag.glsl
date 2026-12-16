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
#include "csm.inc.glsl"
#include "sky_radiance.inc.glsl"
#include "surface_ambient.inc.glsl"
#include "colorspace.inc.glsl"
#include "cutout.inc.glsl"
#include "atmosphere_fog.inc.glsl"

// x=wind, y=emissive, z=iceSpec, w=flags — materials::MaterialTableUBO
layout(set = 0, binding = 1) uniform MaterialTable {
    vec4 mats[256];
    vec4 surfaces[256];
} materialTable;

layout(set = 1, binding = 0) uniform sampler2DArray textureArray;

layout(location = 0) out vec4 outColor;

// Estimate height from perceptual brightness. Sampling texel centres at
// level zero retains pixel-art edges. Fade out before the mip transition.
float texelHeight(vec2 uv, float layer)
{
    return sqrt(dot(textureLod(textureArray, vec3(uv, layer), 0.0).rgb, kRec709Luma));
}

vec3 detailNormal(vec3 face, vec2 uv, float strength, vec2 texel)
{
    vec2 centre = (floor(uv / texel) + 0.5) * texel;
    float dx = texelHeight(centre + vec2(texel.x, 0), vTextureIndex)
             - texelHeight(centre - vec2(texel.x, 0), vTextureIndex);
    float dy = texelHeight(centre + vec2(0, texel.y), vTextureIndex)
             - texelHeight(centre - vec2(0, texel.y), vTextureIndex);
    // Match the greedy mesher's UV axes on both signs of each face.
    vec3 u = abs(face.x) > 0.5 ? vec3(0,0,1) : vec3(1,0,0);
    vec3 v = abs(face.y) > 0.5 ? vec3(0,0,1) : vec3(0,1,0);
    return normalize(face - strength * (u * dx + v * dy));
}

// Direct dielectric response: GGX distribution with Smith visibility and
// Schlick Fresnel. Return the specular BRDF times incident cosine.
float sunSpecular(vec3 n, vec3 l, vec3 v, float roughness, float f0)
{
    float nl = clamp(dot(n, l), 0.0, 1.0);
    float nv = clamp(dot(n, v), 0.0, 1.0);
    if (nl <= 0.0 || nv <= 0.0 || f0 <= 0.0) return 0.0;
    vec3 h = normalize(l + v);
    float nh = clamp(dot(n, h), 0.0, 1.0);
    float alpha = roughness * roughness;
    float a2 = alpha * alpha;
    float d = nh * nh * (a2 - 1.0) + 1.0;
    float distribution = a2 / (3.14159265 * d * d);
    float visibility = 0.5 / max(0.001, nl * sqrt(nv * nv * (1.0 - a2) + a2)
                                      + nv * sqrt(nl * nl * (1.0 - a2) + a2));
    float fresnel = f0 + (1.0 - f0) * pow(clamp(1.0 - dot(v, h), 0.0, 1.0), 5.0);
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
    vec2 texel = 1.0 / vec2(textureSize(textureArray, 0).xy);
    vec2 footprint = fwidth(surfaceUV) / texel;
    float resolved = 1.0 - smoothstep(0.5, 1.5, max(footprint.x, footprint.y));
    if (texColor.a < kAlphaCutoutThreshold)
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

    if (abs(vTextureIndex - 13.0) < 0.5) {
        color *= mix(0.72, 1.15, vAO);
    } else {
        color *= mix(0.58, 1.0, vAO);
    }

    vec3 norm = normalize(vNormal);
    vec3 lightDir = normalize(frame.lightDirection.xyz);
    float diffuseIntensity = frame.lightParams.y;
    float colorBoost = frame.lightParams.w;
    float saturationLevel = frame.visualParams.x;
    float contrastLevel = frame.visualParams.y;
    float dayFactor = frame.skyParams.y;
    float nightFactor = frame.skyParams.w;
    float sunsetFactor = frame.skyParams.z;
    float blockLightScale = frame.lightingParams.x;
    float emissiveScale = frame.lightingParams.y;

    // Raw skylight describes enclosure, independent of the time of day.
    // Only direct celestial light uses the CSM; sky bounce remains in shade.
    float sky = clamp(vSkyLight, 0.0, 1.0);
    float sunReach = smoothstep(0.05, 0.45, sky);

    // Shadow debug visualization (issue #137): frame.visualParams.w selects
    // the mode. 1 = cascade index color, 2 = cascade blend band (only
    // cascades 0/1 blend — cascade 2 has no next), 3 = shadow texel density
    // (relative footprint, non-periodic), 4 = receiver light-space depth.
    // Terrain-only tool; mobs share the sampling path but not the output.
    int shadowDebugMode = int(frame.visualParams.w + 0.5);
    if (shadowDebugMode > 0)
    {
        float s0 = frame.cascadeSplits.x, s1 = frame.cascadeSplits.y, s2 = frame.cascadeSplits.z;
        if (frame.projection[3][3] == 1.0 || receiverRange(vFragPos, vViewDepth) >= s2)
        {
            outColor = vec4(0.0, 0.0, 0.0, 1.0);
            return;
        }
        int cascade = vViewDepth < s0 ? 0 : (vViewDepth < s1 ? 1 : 2);
        if (shadowDebugMode == 1)
        {
            outColor = vec4(cascade == 0 ? vec3(1.0, 0.25, 0.25)
                          : cascade == 1 ? vec3(0.25, 1.0, 0.25)
                                         : vec3(0.30, 0.45, 1.0),
                            1.0);
            return;
        }
        if (shadowDebugMode == 2)
        {
            float bandW = 0.0;
            if (cascade < 2)
            {
                float splitEnd = cascade == 0 ? s0 : s1;
                float splitStart = cascade == 0 ? 0.1 : s0;
                float band = max(splitEnd - splitStart, 1.0) * 0.12;
                bandW = clamp((vViewDepth - (splitEnd - band)) / max(band, 1e-3), 0.0, 1.0);
            }
            outColor = vec4(mix(vec3(0.05), vec3(1.0, 0.6, 0.1), bandW), 1.0);
            return;
        }
        if (shadowDebugMode == 3)
        {
            // Real world-units-per-texel relative to cascade 0, on a log
            // scale: 0 = same texel density as cascade 0, 1 = 16x coarser.
            float density = frame.cascadeTexelWorldSizes[cascade] /
                            max(frame.cascadeTexelWorldSizes.x, 1e-8);
            float t = clamp(log2(max(density, 1.0)) / 4.0, 0.0, 1.0);
            outColor = vec4(vec3(t), 1.0);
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
            outColor = vec4(vec3(clamp(p.z, 0.0, 1.0)), 1.0);
            return;
        }
    }
    vec3 lightTint = mix(vec3(1.06, 0.98, 0.88), vec3(1.12, 0.78, 0.48), sunsetFactor * 0.72);
    lightTint = mix(lightTint, vec3(0.55, 0.68, 1.0), nightFactor);
    float dayLightFactor = clamp(dayFactor + sunsetFactor * 0.3 + nightFactor * 0.20, 0.0, 1.0);
    vec3 V = towardEye(vFragPos, frame.viewPos.xyz, frame.view, frame.projection);
    vec3 shadingNormal = norm;
    if (resolved * surface.y > 0.001 && sunReach > 0.0)
        shadingNormal = detailNormal(norm, surfaceUV, resolved * surface.y, texel);
    if (surface.w > 0.0) {
        // Tilt the leaf response with the actual branch displacement. A
        // broad stationary tint breaks up repeated canopy tiles.
        vec3 rest = vFragPos - vWindOffset;
        float canopyTone = sin(dot(rest, vec3(0.65, 0.94, 0.38))) *
                      sin(dot(rest, vec3(-0.49, 0.37, 0.82)));
        vec3 tilt = vec3(vWindOffset.x, vWindOffset.z, -vWindOffset.y) * 1.65;
        shadingNormal = normalize(norm + tilt + vec3(0.0, 0.20 + canopyTone * 0.15, 0.0));
        color *= vec3(1.0) + vec3(0.22, 0.09, -0.07) * canopyTone * surface.w;
    }
    float diff = max(dot(shadingNormal, lightDir), 0.0) * diffuseIntensity;
    float shadow = 0.0;
    // Backlit foliage still receives shadows through its transmission lobe.
    if (sunReach > 0.0 && diffuseIntensity != 0.0 &&
        ((dayLightFactor > 0.0 && dot(shadingNormal, lightDir) > 0.0) ||
         (surface.w > 0.0 && dayFactor + sunsetFactor * 0.65 > 0.0)))
        shadow = sampleDirectionalShadow(vFragPos, norm, lightDir, vViewDepth) * sunReach;
    vec3 ambient = surfaceAmbient(norm, sky);
    vec3 direct = lightTint * diff * dayLightFactor * sunReach * (1.0 - shadow);
    if (surface.w > 0.0) {
        // Thin leaves scatter light through the crown. Dark veins transmit
        // less than the paler leaf tissue, including in custom packs.
        float tissue = smoothstep(0.025, 0.48, dot(texColor.rgb, kRec709Luma));
        float scatter = pow(max(dot(-V, lightDir), 0.0), 3.0);
        float back = 0.5 - 0.5 * dot(norm, lightDir);
        float transmission = surface.w * (0.32 + tissue) * (0.22 + 0.96 * scatter);
        direct += vec3(1.34, 1.05, 0.53) * transmission * back * sunReach
                * (1.0 - shadow) * diffuseIntensity * (dayFactor + sunsetFactor * 0.65);
        ambient += vec3(0.075, 0.094, 0.032) * surface.w * sky * dayFactor;
    }
    // Colored block light (issue #141): per-source linear RGB propagated by
    // the voxel BFS, illuminating albedo in place of the fixed warm scalar
    // tint. Sky/sun/moon terms above stay untouched.
    vec3 blockFill = max(vBlockLightRGB, vec3(0.0));
    // The flood stores linearly decremented levels, not irradiance. A
    // quadratic falloff localizes the bounce while preserving its RGB hue.
    float blockPeak = max(blockFill.r, max(blockFill.g, blockFill.b));
    blockFill *= blockPeak * blockLightScale;
    vec3 result = color * (ambient + direct + blockFill) * colorBoost;

    float em = mat.y * emissiveScale;
    float blockLuma = max(vBlockLightRGB.r, max(vBlockLightRGB.g, vBlockLightRGB.b));
    if (lavaSurface) {
        // Self emission is independent of AO and its own propagated light.
        // Avoid adding that light a second time: it bleaches the hot texels.
        float heat = smoothstep(0.15, 0.85, max(texColor.r, max(texColor.g, texColor.b)));
        float pulse = 0.96 + 0.04 * sin(frame.skyParams.x * 0.8 + vFragPos.x * 0.7 + vFragPos.z * 0.5);
        result = texColor.rgb * (ambient + direct) * 0.15
               + texColor.rgb * em * mix(1.0, 1.8, heat) * pulse;
    } else {
        result += color * em * (1.2 + blockLuma);
    }

    float roughness = mix(max(surface.x, 0.45), surface.x, resolved);
    float spec = sunSpecular(shadingNormal, lightDir, V, roughness, surface.z);
    float visibility = dayLightFactor * sunReach * (1.0 - shadow) * diffuseIntensity;
    float specScale = (uint(mat.w + 0.5) & 4u) != 0u ? mat.z : 1.0;
    result += lightTint * specScale * visibility * min(spec, 0.8) * vAO;

    // Smooth dielectrics pick up the same sky gradient as water. Fade the
    // environment reflection toward rough materials and enclosed surfaces.
    if (surface.x < 0.5 && sky > 0.0) {
        vec3 reflected = reflect(-V, shadingNormal);
        float grazing = 1.0 - clamp(dot(shadingNormal, V), 0.0, 1.0);
        float fresnel = surface.z + (1.0 - surface.z) * pow(grazing, 5.0);
        float skyWeight = smoothstep(-0.05, 0.35, reflected.y) * sky * sky * vAO;
        vec3 radiance = analyticSkyRadiance(reflected, dayFactor, sunsetFactor, nightFactor);
        result = mix(result, radiance, fresnel * skyWeight * (1.0 - roughness));
    }

    result = gradeContrast(result, contrastLevel);

    // Scotopic night vision: mild desat toward cool blue — kept light so the
    // night stays colorful enough to navigate (playability-first baseline)
    float nightLum = dot(result, kRec709Luma);
    result = mix(result, vec3(nightLum) * vec3(0.62, 0.74, 1.05),
                 nightFactor * 0.38 * (lavaSurface ? 0.0 : 1.0));

    // Aerial perspective via the shared camera-to-surface air contract
    // (issue #159): distance desat toward sky-tinted haze, gated by sunReach.
    AtmosphereFog atmo = evaluateAtmosphereFog(vFragPos, sunReach);

    result = gradeSaturation(result, saturationLevel);
    result = applyAtmosphereFog(result, atmo);

    // The HDR attachment is opaque after cutout. Negative alpha tags lava
    // radiance for water transport without another render target.
    outColor = vec4(result, lavaSurface ? -1.0 : texColor.a);
}
