#ifndef FT_VOX_WEATHER
#define FT_VOX_WEATHER

// Fixed prevailing flow avoids multiplying elapsed time by a changing
// regional velocity (a camera move must never teleport a cloud).
const vec2 prevailing = vec2(0.8, 0.6);
const float cloudCell = 40.0;
const float cloudRange = 1280.0;
vec2 weatherDirection() {
    float turn = (frame.sunDir.w - 0.5) * 0.48;
    return normalize(prevailing + turn * vec2(-prevailing.y, prevailing.x));
}
float weatherStrength() { return mix(0.78, 1.18, frame.sunDir.w); }
vec2 cloudGrid(vec2 world) {
    return (world - prevailing * (3.4 * frame.skyParams.x)) / cloudCell;
}

// Four unsigned lattice hashes in parallel. Convert signed lattice indices
// through ivec2 so interpolation also straddles zero and negative cells.
float bankDensity(vec2 grid) {
    vec2 p = grid * 0.23 + vec2(6.7, -3.4);
    uvec2 cell = uvec2(ivec2(floor(p)));
    const uint dx = 0x9e3779b9u, dz = 0x85ebca6bu;
    uvec4 h = cell.x * dx + cell.y * dz + uvec4(0u, dx, dz, dx + dz);
    h = (h ^ (h >> 16)) * 0x7feb352du;
    h = (h ^ (h >> 15)) * 0x846ca68bu;
    vec4 v = vec4(h >> 8) * (1.0 / 16777216.0);
    vec2 f = fract(p);
    f = f * f * (3.0 - 2.0 * f);
    return mix(mix(v.x, v.y, f.x), mix(v.z, v.w, f.x), f.y);
}
float bankThreshold() { return mix(0.68, 0.51, frame.sunDir.w); }
float cloudFade(float t) { return 1.0 - smoothstep(550.0, cloudRange, t); }

// Continuous version of the stepped bank, projected to its mean altitude.
// Smooth the threshold to approximate penumbra and glossy filtering.
float projectedBank(vec3 origin, vec3 ray) {
    if (ray.y <= 0.04 || origin.y >= 284.0 || frame.projection[3][3] == 1.0)
        return 0.0;
    float t = (284.0 - origin.y) / ray.y;
    if (t >= cloudRange) return 0.0;
    float d = bankDensity(cloudGrid(origin.xz + ray.xz * t));
    return smoothstep(-0.09, 0.14, d - bankThreshold()) * cloudFade(t)
         * smoothstep(0.04, 0.16, ray.y);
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
