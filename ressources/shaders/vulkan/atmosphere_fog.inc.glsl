#ifndef FT_VOX_ATMOSPHERE_FOG_INC
#define FT_VOX_ATMOSPHERE_FOG_INC
#include "sky_radiance.inc.glsl"

// Shared camera-to-surface aerial perspective / air-fog contract (issue #159, #354).
//
// One documented source for the AIR medium between the camera and any
// world-space surface: composite.frag.glsl (tagged opaque surfaces — terrain,
// mobs and dropped items, which write untransported radiance) and
// water.frag.glsl (water interface, after sampling pre-air scene history).
// Material responsibilities stay separate — terrain material lighting, the
// Beer-Lambert water column (water_optics.inc.glsl) and entity local-light
// sampling are NOT part of this contract; only the camera-to-surface air term
// is shared here.
//
// The model:
// - Exponential density fog integrated analytically across the height layer
//   above frame.lightingParams.z (fogBaseY) with falloff frame.fogParams.w,
//   plus a linear smoothstep term over frame.fogParams.xy.
// - Manual mode (frame.fogColor.w <= 0.5): linearFog carries full weight (1.0)
//   so fogEnd reaches full fog, while the residency fade `edge` still dissolves
//   chunks over 65..95% of frame.lightParams.z (streaming range) so manual
//   settings cannot expose a hard terrain cutoff. Haze color blends
//   frame.fogColor.rgb with the day/sunset/night aerial sky.
// - Automatic mode (frame.fogColor.w > 0.5): regional haze blends densityFog
//   with 0.42 * linearFog so short regional ranges preserve distant silhouettes;
//   the same residency fade `edge` dissolves geometry into the horizon. Haze
//   color uses the CPU-resolved frame.fogColor.rgb plus a solar
//   forward-scattering aureole, blending toward analyticSkyRadiance (floored
//   by nightAerial * nightFactor so midnight never swallows distant geometry)
//   only where edge > 0.
// - Amount is clamped to kAtmosphereFogCap (1.0, full extinction at the
//   horizon) and gated by the stronger of surface skylight and eye skylight
//   faded in over 4..48 blocks (sealed caves get no outdoor haze).
//
// The camera-underwater composite (composite.frag.glsl) remains the sole
// authority for the medium seen by a submerged perspective camera: the contract
// self-gates to zero via frame.lightingParams.w (1.0 when submerged in
// perspective view; orthographic overview early-outs on projection[3][3] == 1).
//
// Requires frame_ubo.inc.glsl to be included first. Keep in sync with
// src/Renderer/Lighting.hpp (kAtmosphereFog* constants and
// ungatedAtmosphereFogAmount / atmosphereFogAmount / atmosphereHazeColor /
// applyAerialPerspective); the numeric contract is unit-tested in
// test_render_helpers.cpp.

// Cap must match lighting::kAtmosphereFogAmountCap
const float kAtmosphereFogCap = 1.0;
// Density scale of the exponential height term — matches
// lighting::kAtmosphereFogDensityScale
const float kAtmosphereFogDensityScale = 0.0009;
// Desaturation floor at full haze: the shared aerial-perspective grade.
// Surface chroma fades toward the surface's own luminance as the atmosphere
// thickens; 1.0 at amount 0 means untouched near-field color.
const float kAtmosphereDesatMin = 0.72;

struct AtmosphereFog
{
    float amount;       // 0..kAtmosphereFogCap, already skylight-gated
    vec3 color;         // horizon-matched haze color (linear light)
    float desaturation; // 1 = untouched chroma, lower = desaturated
};

// Pure function of the world-space surface position, the frame atmosphere
// inputs (frame.fogParams / lightingParams.z / skyParams / fogColor) and the
// caller's local skylight gate. `skyReach` is the standard enclosure gate
// smoothstep(0.05, 0.45, skyLight) (lighting::sunShadowWeight) that every
// caller already computes for lighting; passing it keeps one evaluation per
// fragment and pins the shared gating policy.
//
// Air-medium gate: frame.lightingParams.w is the camera-underwater flag
// (Engine samples the voxel medium at the eye; WorldRenderer packs it and the
// camera-underwater composite consumes the same state). When the camera is
// submerged, the WATER medium owns camera-to-surface transport for every
// material family — weighting the amount to zero here makes it impossible for
// any caller (current or future) to layer outdoor air haze on top of the
// underwater composite, instead of trusting each call site to remember.
AtmosphereFog evaluateAtmosphereFog(vec3 worldPos, float skyReach)
{
    // The overview eye arm is unrelated to atmospheric travel.
    if (frame.projection[3][3] == 1.0) return AtmosphereFog(0.0, vec3(0.0), 1.0);
    AtmosphereFog f;
    float fogStart = frame.fogParams.x;
    float fogEnd = frame.fogParams.y;
    float fogDensity = frame.fogParams.z;
    float heightFalloff = frame.fogParams.w;
    float fogBaseY = frame.lightingParams.z;
    float dist = length(worldPos - frame.viewPos.xyz);
    float linearFog = smoothstep(fogStart, max(fogStart + 1.0, fogEnd), dist);
    // Integrate exp(-k * max(y-base,0)) along the segment, splitting
    // where it crosses the layer. The horizontal limit avoids cancellation.
    float low = min(worldPos.y, frame.viewPos.y) - fogBaseY;
    float high = max(worldPos.y, frame.viewPos.y) - fogBaseY;
    float span = high - low;
    float above = max(high, 0.0) - max(low, 0.0);
    float k = max(heightFalloff, 0.0);
    float x = k * above;
    float mean = exp(-k * max(low, 0.0)) *
        (x < 0.001 ? 1.0 - 0.5 * x : (1.0 - exp(-x)) / x);
    float heightTerm = mix(1.0, mean, span > 0.0 ? above / span : 1.0);
    float densityFog = 1.0 - exp(-max(0.0, dist - fogStart * 0.25) * fogDensity *
                                 kAtmosphereFogDensityScale * heightTerm);
    float airMediumWeight = 1.0 - clamp(frame.lightingParams.w, 0.0, 1.0);
    // A black cave wall still has outdoor air in front of it. Fade in the
    // eye's contribution over three chunks, keeping nearby recesses dark.
    // Take the maximum so open terrain receives the original curve once.
    float outdoorPath = frame.waterSurfaceParams.z * smoothstep(4.0, 48.0, dist);
    float airReach = max(clamp(skyReach, 0.0, 1.0), outdoorPath);
    bool autoAtmo = frame.fogColor.w > 0.5;
    // Streaming-boundary fade (65..95% of frame.lightParams.z) applies in both
    // modes so manual settings never expose a hard terrain cutoff. Manual mode
    // gives linearFog full weight (1.0) so fogEnd reaches full fog; automatic
    // mode keeps regional haze at 42% so short biome ranges preserve silhouettes.
    float range = max(frame.lightParams.z, 1.0);
    float edge = smoothstep(0.65 * range, 0.95 * range, dist);
    float regional = mix(densityFog, 1.0, (autoAtmo ? 0.42 : 1.0) * linearFog);
    f.amount = clamp(mix(regional, 1.0, edge), 0.0, kAtmosphereFogCap) *
               airReach * airMediumWeight;

    // Lifted from near-black so night fog doesn't swallow distant silhouettes.
    vec3 nightAerial = vec3(0.014, 0.022, 0.048);
    float sunsetFactor = frame.skyParams.z;
    float nightFactor = frame.skyParams.w;

    if (autoAtmo) {
        // Forward scattering is strongest looking into a low sun. The CPU
        // already resolved the local biome and time of day in linear light.
        vec3 viewRay = (worldPos - frame.viewPos.xyz) / max(dist, 0.001);
        float forward = max(dot(viewRay, frame.sunDir.xyz), 0.0);
        float f2 = forward * forward;
        float aureole = (f2 * f2 * f2) * (0.10 * frame.skyParams.y + 0.42 * sunsetFactor);
        vec3 regionalColor = frame.fogColor.rgb + vec3(1.0, 0.61, 0.29) * aureole;
        if (edge > 0.0) {
            vec3 horizon = analyticSkyRadiance(viewRay, frame.skyParams.y, sunsetFactor, nightFactor);
            horizon = max(horizon, nightAerial * nightFactor);
            f.color = mix(regionalColor, horizon, edge);
        } else {
            f.color = regionalColor;
        }
    } else {
        // Sky aerial color: cool blue day → warm sunset → dark-blue night
        vec3 dayAerial = vec3(0.40, 0.60, 0.90);
        vec3 sunsetAerial = vec3(0.95, 0.55, 0.32);
        vec3 aerialSky = mix(dayAerial, sunsetAerial, sunsetFactor);
        aerialSky = mix(aerialSky, nightAerial, nightFactor);
        // Blend engine fogColor with aerial sky for horizon-matched haze
        vec3 fogCol = mix(frame.fogColor.rgb, aerialSky, 0.55);
        f.color = mix(fogCol, vec3(1.0, 0.72, 0.42), sunsetFactor * 0.25);
    }
    f.desaturation = mix(1.0, kAtmosphereDesatMin, f.amount);
    return f;
}

// At the streaming boundary no surface radiance remains.
const float kAtmosphereSelfRetention = 0.0;

float airTransmissionFactor(AtmosphereFog fog)
{
    return mix(1.0, kAtmosphereSelfRetention, fog.amount);
}

vec3 airTransmittedContribution(vec3 radiance, AtmosphereFog fog)
{
    float lum = dot(radiance, vec3(0.2126, 0.7152, 0.0722));
    return mix(vec3(lum), radiance, fog.desaturation) * airTransmissionFactor(fog);
}

vec3 applyAtmosphereFog(vec3 color, AtmosphereFog fog)
{
    return airTransmittedContribution(color, fog) + fog.color * (fog.amount * (1.0 - kAtmosphereSelfRetention));
}

#endif
