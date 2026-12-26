// Shared cascaded-shadow-map receiver sampling (terrain + mobs) — issue #137.
//
// BIAS POLICY (issue #565)
// ------------------------
// Three terms keep a lit surface from shadowing itself, all proportional to
// the cascade texel so resolution and cascade changes flow through:
// 1. NORMAL OFFSET: the receiver moves along its geometric normal by
//    (filter radius + pad) * sin(light angle) texels. That is the height a
//    tilted plane needs to clear every tap of the filter disk, so the depth
//    bias no longer has to grow at grazing light.
// 2. DEPTH BIAS: CSM_BIAS_TEXELS times frame.cascadeBiasScales[c], where
//    cascadeBiasScales[c] = (2*halfExtent(c)/mapSize) / lightDepthSpan(c)
//    is the normalized depth of one world texel. It only covers rounding.
// 3. The SENDER raster depth bias (constant 1.75, slope 2.5, front-face
//    culling) handles caster-side precision. Tune the three as ONE system.
// A receiver facing away from the light only matters for translucent
// foliage. CSM_TRANSMISSION_DEPTH lets light cross its own leaf block.
//
// FILTER POLICY: the disk radius targets CSM_PENUMBRA_RADIUS world units in
// every cascade. The texel clamp keeps enough blur to hide texels when the
// cascade is coarse, and avoids gaps between taps when it is fine.
//
// Sampling goes through the hardware COMPARISON sampler
// (LESS_OR_EQUAL, CLAMP_TO_BORDER with an opaque-white border = lit):
// texture() returns the 2x2 hardware-PCF-filtered lit fraction directly —
// accumulate it as-is, never re-binarize. Out-of-frustum UV/z reads the
// opaque-white border, so out-of-frustum is lit — one unified
// no-special-case policy.

layout(set = 1, binding = 1) uniform sampler2DArrayShadow shadowMap;

// Keep in sync with the shadow::k* constants in ShadowCascades.hpp
// (test_render_helpers compares them).
const float CSM_BIAS_TEXELS = 0.5;        // depth bias, in texel footprints
const float CSM_NORMAL_OFFSET_PAD = 1.0;  // texels: hardware 2x2 PCF support
const float CSM_PENUMBRA_RADIUS = 0.25;   // world units
const float CSM_MIN_FILTER_TEXELS = 1.5;
const float CSM_MAX_FILTER_TEXELS = 4.0;
const float CSM_TRANSMISSION_DEPTH = 1.5; // world units, back-lit foliage

// 12-tap Poisson disk (unit radius)
const vec2 CSM_POISSON[12] = vec2[](
    vec2(-0.326, -0.406), vec2(-0.840, -0.074), vec2(-0.696,  0.457),
    vec2(-0.203,  0.621), vec2( 0.962, -0.195), vec2( 0.473, -0.480),
    vec2( 0.519,  0.767), vec2( 0.185, -0.893), vec2( 0.507,  0.064),
    vec2( 0.896,  0.412), vec2(-0.322, -0.932), vec2(-0.792, -0.598)
);

// Stable per-world-cell rotation angle in [0, 2π): hashed from the world-space
// surface position (nudged slightly inward along the geometric normal to stay
// away from integer voxel boundaries), NOT light-space texel or gl_FragCoord.
// This keeps the disk orientation invariant under camera motion AND sun motion
// (day-night cycle), eliminating 60 Hz Poisson rotation strobing.
float csmWorldRotationAngle(vec3 worldPos, vec3 normal, float cellSize, int cascade)
{
    ivec3 cell = ivec3(floor((worldPos - normal * (0.25 * cellSize)) / cellSize));
    // Mask to 24 non-negative bits before int->uint conversion so negative
    // world coordinates stay strictly well-defined per the GLSL spec.
    uvec3 u = uvec3(cell & ivec3(0xFFFFFF));
    uint h = u.x * 73856093u ^ u.y * 19349663u ^
             u.z * 83492791u ^ uint(cascade) * 2654435761u;
    h = (h ^ (h >> 16u)) * 0x45d9f3bu;
    h = (h ^ (h >> 16u)) * 0x45d9f3bu;
    h ^= h >> 16u;
    return 6.2831853 * float(h & 0xFFFFFFu) / float(0xFFFFFFu);
}

mat4 csmCascadeMatrix(int c)
{
    if (c == 0) return frame.cascadeMatrix0;
    if (c == 1) return frame.cascadeMatrix1;
    return frame.cascadeMatrix2;
}

// Single hardware-PCF shadow comparison for volumetric air samples (no surface
// normal or slope bias; shares projection and out-of-frustum bounds policy
// with csmSampleCascadeLit).
float csmSamplePointLit(vec3 worldPos, float viewDepth)
{
    int cascade = viewDepth < frame.cascadeSplits.x ? 0
                : ((viewDepth < frame.cascadeSplits.y || frame.cascadeSplits.w < 2.5) ? 1 : 2);
    vec4 fragPosLS = csmCascadeMatrix(cascade) * vec4(worldPos, 1.0);
    vec3 projCoords = fragPosLS.xyz / max(fragPosLS.w, 1e-6);
    projCoords.xy = projCoords.xy * 0.5 + 0.5;
    if (projCoords.z < 0.0 || projCoords.z > 1.0 ||
        projCoords.x < 0.0 || projCoords.x > 1.0 ||
        projCoords.y < 0.0 || projCoords.y > 1.0)
        return 1.0;
    return texture(shadowMap, vec4(projCoords.xy, float(cascade), projCoords.z));
}

// LIT fraction (0.0 = fully shadowed, 1.0 = fully lit) for one cascade.
// stablePos anchors the PCF rotation hash (rest position on wind-animated
// foliage, worldPos on static surfaces) so neither sun movement nor foliage
// sway scrambles the filter orientation.
float csmSampleCascadeLit(vec3 worldPos, vec3 stablePos, vec3 normal, vec3 lightDir, int cascade)
{
    // Unset counts use the original filter. Cap before conversion so the
    // loop and divisor stay valid even with malformed frame data.
    float requestedTaps = frame.cascadeTexelWorldSizes.w;
    int taps = requestedTaps >= 1.0 ? int(min(requestedTaps, 12.0)) : 12;

    // See BIAS POLICY and FILTER POLICY. A single tap has no disk.
    float texel = max(frame.cascadeTexelWorldSizes[cascade], 1e-3);
    float filterTexels = taps == 1 ? 0.0
        : clamp(CSM_PENUMBRA_RADIUS / texel, CSM_MIN_FILTER_TEXELS, CSM_MAX_FILTER_TEXELS);
    float facing = clamp(dot(normal, lightDir), -1.0, 1.0);
    float sinLight = facing > 0.0 ? sqrt(1.0 - facing * facing) : 1.0;
    vec3 receiver = worldPos + normal * (texel * (filterTexels + CSM_NORMAL_OFFSET_PAD) * sinLight);

    vec4 fragPosLS = csmCascadeMatrix(cascade) * vec4(receiver, 1.0);
    vec3 projCoords = fragPosLS.xyz / max(fragPosLS.w, 1e-6);
    projCoords.xy = projCoords.xy * 0.5 + 0.5;

    // Outside the cascade frustum or depth range => lit (border is opaque
    // white); unified no-leak special-case policy.
    if (projCoords.z < 0.0 || projCoords.z > 1.0 ||
        projCoords.x < 0.0 || projCoords.x > 1.0 ||
        projCoords.y < 0.0 || projCoords.y > 1.0)
        return 1.0;

    float currentDepth = projCoords.z;
    // cascadeBiasScales / texel converts world units to normalized depth.
    float biasWorld = CSM_BIAS_TEXELS * texel
                    + CSM_TRANSMISSION_DEPTH * smoothstep(0.0, 0.25, -facing);
    float bias = biasWorld * frame.cascadeBiasScales[cascade] / texel;

    float layer = float(cascade);
    float cmpDepth = currentDepth - bias;
    if (taps == 1)
        return texture(shadowMap, vec4(projCoords.xy, layer, cmpDepth));

    // cascadeBiasScales.w reports the map resolution used to pack the bias.
    // Avoid textureSize() when the UBO already carries it.
    float mapRes = frame.cascadeBiasScales.w > 0.5
        ? frame.cascadeBiasScales.w
        : float(textureSize(shadowMap, 0).x);
    float filterScale = filterTexels / mapRes;

    // Rotation keyed on the WORLD-SPACE cell at the cascade's texel scale so
    // the Poisson orientation stays fixed across camera motion, continuous sun
    // movement (day/night cycle), and foliage sway.
    float angle = csmWorldRotationAngle(stablePos, normal, texel, cascade);
    float s = sin(angle) * filterScale;
    float c = cos(angle) * filterScale;
    mat2 rotR = mat2(c, -s, s, c);

    // Hardware comparison PCF: texture() already returns the 2x2-filtered
    // lit fraction — accumulate directly (review P1: < 0.5 re-binarization
    // would discard it). Constant-index straight-line paths let SPIRV-Cross /
    // Metal unroll cleanly without local index-array spills.
    float lit = 0.0;
#define CSM_ACCUMULATE_TAP(i) lit += texture(shadowMap, vec4(projCoords.xy + rotR * CSM_POISSON[i], layer, cmpDepth))
    if (taps == 4 || taps == 8)
    {
        CSM_ACCUMULATE_TAP(1);
        CSM_ACCUMULATE_TAP(3);
        CSM_ACCUMULATE_TAP(4);
        CSM_ACCUMULATE_TAP(7);
        if (taps == 4)
            return lit * 0.25;
        CSM_ACCUMULATE_TAP(2);
        CSM_ACCUMULATE_TAP(5);
        CSM_ACCUMULATE_TAP(6);
        CSM_ACCUMULATE_TAP(10);
        return lit * 0.125;
    }
    if (taps == 12)
    {
        CSM_ACCUMULATE_TAP(0);
        CSM_ACCUMULATE_TAP(1);
        CSM_ACCUMULATE_TAP(2);
        CSM_ACCUMULATE_TAP(3);
        CSM_ACCUMULATE_TAP(4);
        CSM_ACCUMULATE_TAP(5);
        CSM_ACCUMULATE_TAP(6);
        CSM_ACCUMULATE_TAP(7);
        CSM_ACCUMULATE_TAP(8);
        CSM_ACCUMULATE_TAP(9);
        CSM_ACCUMULATE_TAP(10);
        CSM_ACCUMULATE_TAP(11);
        return lit * (1.0 / 12.0);
    }
#undef CSM_ACCUMULATE_TAP
    // Keep each prefix distributed across the disk for custom tap counts.
    const int tapOrder[12] = int[](1, 3, 4, 7, 2, 5, 6, 10, 0, 8, 9, 11);
    for (int i = 0; i < taps; ++i)
    {
        int tap = tapOrder[i];
        vec2 uv = projCoords.xy + rotR * CSM_POISSON[tap];
        lit += texture(shadowMap, vec4(uv, layer, cmpDepth));
    }
    return lit / float(taps);
}

// SHADOW amount (0.0 = fully lit, 1.0 = fully shadowed) — same semantics as
// the legacy terrain ShadowCalculation. Cascade select + 0.12-gap blend band
// at the top of cascades 0 and 1.
// Limit both axial and lateral reach. A wide frustum at the last
// split can otherwise receive from well beyond the caster budget.
float receiverRange(vec3 worldPos, float viewDepth)
{
    return max(viewDepth, length(worldPos.xz - frame.viewPos.xz));
}

float sampleDirectionalShadow(vec3 worldPos, vec3 stablePos, vec3 normal, vec3 lightDir, float viewDepth)
{
    if (frame.cascadeSplits.w <= 0.0 || frame.projection[3][3] == 1.0 ||
        viewDepth >= frame.cascadeSplits.z) return 0.0;
    float reach = receiverRange(worldPos, viewDepth);
    if (reach >= frame.cascadeSplits.z) return 0.0;
    float s0 = frame.cascadeSplits.x;
    float s1 = frame.cascadeSplits.y;
    float s2 = frame.cascadeSplits.z;

    int maxCascade = clamp(int(frame.cascadeSplits.w) - 1, 0, 2);
    int cascade = maxCascade;
    float splitStart = maxCascade == 2 ? s1 : (maxCascade == 1 ? s0 : 0.1);
    float splitEnd = maxCascade == 2 ? s2 : (maxCascade == 1 ? s1 : s0);
    if (viewDepth < s0) {
        cascade = 0;
        splitStart = 0.1;
        splitEnd = s0;
    } else if (viewDepth < s1 && maxCascade >= 1) {
        cascade = 1;
        splitStart = s0;
        splitEnd = s1;
    }

    float lit = csmSampleCascadeLit(worldPos, stablePos, normal, lightDir, cascade);

    if (cascade < maxCascade) {
        float gap = max(splitEnd - splitStart, 1.0);
        float band = gap * 0.12;
        float edge = splitEnd - band;
        if (viewDepth > edge) {
            float w = clamp((viewDepth - edge) / max(band, 1e-3), 0.0, 1.0);
            float litNext = csmSampleCascadeLit(worldPos, stablePos, normal, lightDir, cascade + 1);
            lit = mix(lit, litNext, w);
        }
    }
    return (1.0 - lit) * (1.0 - smoothstep(0.9 * s2, s2, reach));
}

float sampleDirectionalShadow(vec3 worldPos, vec3 normal, vec3 lightDir, float viewDepth)
{
    return sampleDirectionalShadow(worldPos, worldPos, normal, lightDir, viewDepth);
}
