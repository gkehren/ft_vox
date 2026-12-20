// Shared cascaded-shadow-map receiver sampling (terrain + mobs) — issue #137.
//
// BIAS POLICY
// -----------
// frame.cascadeBiasScales[c] = (2*halfExtent(c)/mapSize) / lightDepthSpan(c)
// — the receiver's normalized-depth shift per world-unit texel footprint.
// The shader multiplies it by the DIMENSIONLESS factors
// shadow::kReceiverBiasSlope/kReceiverBiasBase (mirrored here): the bias
// therefore halves when the shadow map resolution doubles and grows with
// the cascade footprint. The SENDER raster depth bias (constant 1.75,
// slope 2.5, front-face culling) handles caster-side depth precision and
// aliasing on its own and stays independent of the receiver bias; the two
// are tuned as ONE system — adjust them together, never in isolation.
//
// Sampling goes through the hardware COMPARISON sampler
// (LESS_OR_EQUAL, CLAMP_TO_BORDER with an opaque-white border = lit):
// texture() returns the 2x2 hardware-PCF-filtered lit fraction directly —
// accumulate it as-is, never re-binarize. Out-of-frustum UV/z reads the
// opaque-white border, so out-of-frustum is lit — one unified
// no-special-case policy.

layout(set = 1, binding = 1) uniform sampler2DArrayShadow shadowMap;

// Keep in sync with shadow::kReceiverBiasSlope / kReceiverBiasBase.
const float CSM_BIAS_SLOPE = 22.0; // dimensionless: * normalized-depth-per-texel
const float CSM_BIAS_BASE = 6.5;   // dimensionless floor factor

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
    vec4 fragPosLS = csmCascadeMatrix(cascade) * vec4(worldPos, 1.0);
    vec3 projCoords = fragPosLS.xyz / max(fragPosLS.w, 1e-6);
    projCoords.xy = projCoords.xy * 0.5 + 0.5;

    // Outside the cascade frustum or depth range => lit (border is opaque
    // white); unified no-leak special-case policy.
    if (projCoords.z < 0.0 || projCoords.z > 1.0 ||
        projCoords.x < 0.0 || projCoords.x > 1.0 ||
        projCoords.y < 0.0 || projCoords.y > 1.0)
        return 1.0;

    float currentDepth = projCoords.z;
    float nDotL = max(dot(normal, lightDir), 0.0);
    // Receiver bias scales with the real normalized-depth texel footprint
    // (see BIAS POLICY); resolution changes flow straight through.
    float bias = max(CSM_BIAS_SLOPE * (1.0 - nDotL), CSM_BIAS_BASE)
               * frame.cascadeBiasScales[cascade];

    // Unset counts use the original filter. Cap before conversion so the
    // loop and divisor stay valid even with malformed frame data.
    float requestedTaps = frame.cascadeTexelWorldSizes.w;
    int taps = requestedTaps >= 1.0 ? int(min(requestedTaps, 12.0)) : 12;
    float layer = float(cascade);
    float cmpDepth = currentDepth - bias;
    if (taps == 1)
        return texture(shadowMap, vec4(projCoords.xy, layer, cmpDepth));

    // cascadeBiasScales.w reports the map resolution used to pack the bias.
    // Avoid textureSize() when the UBO already carries it.
    float mapRes = frame.cascadeBiasScales.w > 0.5
        ? frame.cascadeBiasScales.w
        : float(textureSize(shadowMap, 0).x);
    float filterScale = (1.5 + layer) * 2.5 / mapRes;

    // Rotation keyed on the WORLD-SPACE cell at the cascade's texel scale so
    // the Poisson orientation stays fixed across camera motion, continuous sun
    // movement (day/night cycle), and foliage sway.
    float cellSize = max(frame.cascadeTexelWorldSizes[cascade], 1e-3);
    float angle = csmWorldRotationAngle(stablePos, normal, cellSize, cascade);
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
