#ifndef FT_VOX_WEATHER
#define FT_VOX_WEATHER

// Fixed prevailing flow avoids multiplying elapsed time by a changing
// regional velocity (a camera move must never teleport a cloud).
const vec2 prevailing = vec2(0.8, 0.6);
const float cloudCell = 40.0;
const float cloudRange = 1280.0;
const float cloudLayerBottom = 256.0;
const float cloudLayerTop = 340.0;
const float cloudProjectionHeight = 284.0;
vec2 weatherDirection() {
    float turn = (frame.sunDir.w - 0.5) * 0.48;
    return normalize(prevailing + turn * vec2(-prevailing.y, prevailing.x));
}
float weatherStrength() { return mix(0.78, 1.18, frame.sunDir.w); }
vec2 cloudGrid(vec2 world) {
    return (world - prevailing * (3.4 * frame.skyParams.x)) / cloudCell;
}

vec2 bankLattice(vec2 grid) { return grid * 0.23 + vec2(6.7, -3.4); }
// Four unsigned lattice hashes in parallel. Convert signed lattice indices
// through ivec2 so interpolation also straddles zero and negative cells.
vec4 bankAnchors(ivec2 owner) {
    uvec2 cell = uvec2(owner);
    const uint dx = 0x9e3779b9u, dz = 0x85ebca6bu;
    uvec4 h = cell.x * dx + cell.y * dz + uvec4(0u, dx, dz, dx + dz);
    h = (h ^ (h >> 16)) * 0x7feb352du;
    h = (h ^ (h >> 15)) * 0x846ca68bu;
    return vec4(h >> 8) * (1.0 / 16777216.0);
}
float bankBlend(vec4 v, vec2 p) {
    vec2 f = fract(p);
    f = f * f * (3.0 - 2.0 * f);
    return mix(mix(v.x, v.y, f.x), mix(v.z, v.w, f.x), f.y);
}
float bankDensity(vec2 grid) {
    vec2 p = bankLattice(grid);
    return bankBlend(bankAnchors(ivec2(floor(p))), p);
}
float bankThreshold() { return mix(0.68, 0.51, frame.sunDir.w); }
float cloudFade(float t) { return 1.0 - smoothstep(550.0, cloudRange, t); }

// Keep the low-altitude footprint, but continue along the vertical
// column inside the bank instead of switching it off at its mean height.
// The smooth analytical roof avoids introducing the visible DDA steps
// into the lighting and reflection approximation.
float projectedBank(vec3 origin, vec3 ray) {
    if (ray.y <= 0.04 || origin.y >= cloudLayerTop || frame.projection[3][3] == 1.0)
        return 0.0;
    float t = max(0.0, cloudProjectionHeight - origin.y) / ray.y;
    if (t >= cloudRange) return 0.0;
    float d = bankDensity(cloudGrid(origin.xz + ray.xz * t));
    float overhead = 1.0;
    // Ground and water below every analytical roof need no vertical fade.
    if (origin.y > cloudProjectionHeight - 12.0) {
        float roof = mix(cloudProjectionHeight, cloudLayerTop, smoothstep(0.51, 0.92, d));
        overhead -= smoothstep(roof - 12.0, roof, origin.y);
    }
    return smoothstep(-0.09, 0.14, d - bankThreshold()) * cloudFade(t)
         * smoothstep(0.04, 0.16, ray.y) * overhead;
}

float cloudSunlight(vec3 position) {
    return 1.0 - 0.39 * projectedBank(position, frame.sunDir.xyz);
}
vec3 cloudFill(vec3 weights) {
    return (vec3(0.55, 0.66, 0.82) * weights.x
          + vec3(0.38, 0.29, 0.47) * weights.y
          + vec3(0.015, 0.024, 0.047) * weights.z)
          / max(dot(weights, vec3(1.0)), 0.001);
}
#endif
