// Shared water-medium optical model (issue #144).
// One documented source for the constants used by the surface water
// (water.frag.glsl) and the camera-underwater path (composite.frag.glsl).
// Rates are per metre in linear-light HDR (issue #135 pipeline).

#include "surface_tags.inc.glsl"

// Bilinear world-space lookup. Fade to generic water before the first
// moving lattice edge, including when crossing zero or an eight-block cell.
vec4 waterRegion(vec2 p)
{
    vec2 center = frame.cascadeGridOffsets2.zw;
    vec2 delta = abs(p - center);
    float weight = 1.0 - smoothstep(40.0, 56.0, max(delta.x, delta.y));
    if (weight <= 0.0) return vec4(0.0);
    vec2 q = p / 8.0 - floor(center / 8.0) + 8.0;
    ivec2 cell = clamp(ivec2(floor(q)), ivec2(0), ivec2(15));
    int i = cell.y * 17 + cell.x;
    vec2 f = fract(q);
    return weight * mix(mix(frame.waterGrid[i], frame.waterGrid[i+1], f.x),
                        mix(frame.waterGrid[i+17], frame.waterGrid[i+18], f.x), f.y);
}

struct WaterMedium
{
    vec3 sigma;
    vec3 tint;
    float rate;
};

// Beer-Lambert absorption: red dies first -> teal body.
const vec3 WATER_SIGMA = vec3(0.42, 0.16, 0.10) * 0.35;
// The hot core fades as a warm emitter through water. Applying the full
// RGB extinction to orange emission isolates its green channel at depth.
vec3 transmittedRadiance(vec3 source, float metres, float surfaceTag, WaterMedium medium)
{
    float lava = surfaceTag == kSurfaceLava ? 1.0 : 0.0;
    vec3 transmitted = source * exp(-metres * mix(medium.sigma, vec3(0.095), lava));
    // Warm bounce on nearby rock can also cross from orange to green.
    // Fade those secondary highlights at the red absorption rate once
    // differential extinction would reverse their red/green ordering.
    float warmth = smoothstep(0.18, 0.55, (source.r - max(source.g, source.b)) / max(source.r, 0.001));
    transmitted.g = mix(transmitted.g, min(transmitted.g, transmitted.r * 0.80), warmth);
    return transmitted;
}

// In-scatter tint added back as the optical path grows.
const vec3 WATER_SCATTER_COLOR = vec3(0.015, 0.14, 0.24);
// Rate of the in-scatter buildup toward WATER_SCATTER_COLOR.
const float WATER_SCATTER_RATE = 0.22;
WaterMedium mediumAt(vec4 region, float reach)
{
    float silt = max(-region.w, 0.0), mineral = max(region.w, 0.0);
    float sea = max(region.z, 0.0), lake = max(-region.z, 0.0);
    float current = min(length(region.xy), 1.0);
    vec3 sigma = WATER_SIGMA + vec3(0.04, 0.08, 0.17) * silt
               + vec3(0.016, 0.025, 0.052) * current - vec3(0.035, 0.012, 0.008) * lake;
    vec3 tint = WATER_SCATTER_COLOR + vec3(-0.006, -0.035, 0.018) * sea
              + vec3(0.028, 0.012, -0.082) * current + vec3(0.026, 0.026, -0.035) * lake;
    tint = mix(tint, vec3(0.085, 0.128, 0.063), silt);
    tint = mix(tint, vec3(0.084, 0.235, 0.28), mineral);
    return WaterMedium(mix(WATER_SIGMA, sigma, reach), mix(WATER_SCATTER_COLOR, tint, reach),
                       WATER_SCATTER_RATE * (1.0 + reach * (silt + 0.55 * mineral + 0.25 * current)));
}

// Caustics are light reflected by the floor. Like its base radiance they
// must traverse the water column to the observer; sunCaustics attenuates
// the incoming sun-to-floor leg only.
vec3 waterColumnRadiance(vec3 source, vec3 caustics, float metres, float surfaceTag,
                        WaterMedium medium, vec3 scatterLight)
{
    return transmittedRadiance(source + caustics, metres, surfaceTag, medium) +
           medium.tint * (1.0 - exp(-metres * medium.rate)) * scatterLight;
}

// Column distance used for sky/far-plane pixels so the water surface seen
// from below stays readable instead of collapsing to pure scatter color.
const float WATER_SKY_COLUMN = 28.0;

// Ambient scatter brightness from the day cycle. directVisibility is the
// shadow factor (0 = fully shadowed); the camera-underwater path passes 1.0
// (no CSM sample available in composite — the sun-elevation caustic gate
// plays the same role there).
float waterScatterAmbient(float dayFactor, float sunsetFactor, float directVisibility)
{
    return (dayFactor * 0.9 + sunsetFactor * 0.55) * (0.25 + 0.75 * directVisibility) + 0.03;
}

// --- Value noise shared by water waves and underwater caustics -------------
float whash(vec2 p)
{
    return fract(sin(dot(p, vec2(127.1, 311.7))) * 43758.5453);
}

float wnoise(vec2 p)
{
    vec2 i = floor(p);
    vec2 f = fract(p);
    f = f * f * (3.0 - 2.0 * f);
    return mix(mix(whash(i), whash(i + vec2(1.0, 0.0)), f.x),
               mix(whash(i + vec2(0.0, 1.0)), whash(i + vec2(1.0, 1.0)), f.x), f.y);
}

// Procedural sun caustics: two drifting value-noise octaves interfere into
// bright connected ridges. p is world XZ, t the pinned animation time.
float causticPattern(vec2 p, float t)
{
    float n1 = wnoise(p * 0.55 + vec2(t * 0.16, -t * 0.12));
    float n2 = wnoise(p * 1.30 - vec2(t * 0.10, t * 0.21));
    float v = n1 * 0.6 + n2 * 0.4;
    float ridge = 1.0 - abs(v * 2.0 - 1.0);
    return pow(clamp(ridge, 0.0, 1.0), 3.0) * 1.5;
}

// Gate both derivatives at silhouettes. Missing axes (including a 1px
// extent) have no reliable normal and contribute no caustic light.
vec3 depthTexelViewPosition(ivec2 pixel, ivec2 size, float raw)
{
    return viewPosAt((vec2(pixel) + 0.5) / vec2(size), viewDepth(raw, frame.projection), frame.projection);
}

vec3 floorDelta(sampler2D depths, ivec2 pixel, ivec2 axis, vec3 center)
{
    ivec2 size = textureSize(depths, 0);
    vec3 best = vec3(0.0);
    float limit = 0.5;
    for (int signStep = -1; signStep <= 1; signStep += 2)
    {
        ivec2 q = pixel + signStep * axis;
        if (any(lessThan(q, ivec2(0))) || any(greaterThanEqual(q, size))) continue;
        float raw = texelFetch(depths, q, 0).r;
        if (isSkyDepth(raw)) continue;
        vec3 delta = depthTexelViewPosition(q, size, raw) - center;
        if (abs(delta.z) < limit)
        {
            best = float(signStep) * delta;
            limit = abs(delta.z);
        }
    }
    return best;
}

// Do not accept a position reconstructed at a filtered, sub-texel UV:
// its depth came from this pixel's center, just like its neighbours.
float floorFacing(sampler2D depths, ivec2 pixel, float raw)
{
    vec3 center = depthTexelViewPosition(pixel, textureSize(depths, 0), raw);
    vec3 dx = floorDelta(depths, pixel, ivec2(1, 0), center);
    vec3 dy = floorDelta(depths, pixel, ivec2(0, 1), center);
    vec3 n = cross(dy, dx);
    float area = length(n);
    return area > 1e-12 ? clamp((transpose(mat3(frame.view)) * n).y / area, 0.0, 1.0) : 0.0;
}

vec3 sunCaustics(vec3 p, float depth, float time, float tier, float visibility)
{
    float sun = smoothstep(0.02, 0.18, frame.sunDir.y) * frame.skyParams.y;
    float pattern = causticPattern(p.xz, time);
    if (tier > 2.5)
        pattern = mix(pattern, causticPattern(p.xz * 1.7 + vec2(time * 0.05, -time * 0.04), time), 0.35);
    float depthWindow = smoothstep(0.05, 0.3, depth) * (1.0 - smoothstep(24.0, 32.0, depth));
    return vec3(0.34, 0.36, 0.32) * pattern * sun * visibility * depthWindow * exp(-depth * 0.08);
}
