#include "weather.inc.glsl"
// Foliage wind from material table (FoliageWind flag bit 0). Keep in sync with shadow.vert.
// Displacement must fit the CPU culling envelope in Renderer/FoliageBounds.hpp.
vec3 applyFoliageWind(vec3 pos, uint texIdx, float time, vec2 uv)
{
    vec4 m = materialTable.mats[texIdx];
    float wind = m.x;
    uint flags = uint(m.w + 0.5);
    if ((flags & 1u) == 0u || wind < 1e-4)
        return pos;

    bool rooted = (flags & 8u) != 0u;
    if (rooted) wind *= clamp(1.0 - uv.y, 0.0, 1.0);

    // A travelling gust moves neighbouring crowns together. Evaluate the
    // short ripple in world space too, so shared vertices agree across chunks.
    float range = distance(frame.viewPos.xyz, pos);
    float detail = 1.0 - smoothstep(25.0, 96.0, range);
    wind *= (1.0 - smoothstep(64.0, 224.0, range)) * weatherStrength();
    vec2 downwind = weatherDirection();
    vec2 crosswind = vec2(-downwind.y, downwind.x);
    // Rotate the displacement, never the phase axes. A humidity change
    // must not be amplified by distance from the world origin.
    float along = dot(pos.xz, prevailing);
    float across = dot(pos.xz, vec2(-prevailing.y, prevailing.x));
    float gust = sin(0.19 * along - time * 0.65 + sin(across * 0.23));
    float branch = sin(along * 0.64 + pos.y * 0.46 - time * 2.10);
    float tremor = sin(across * 2.21 + pos.y * 1.72 - time * 4.8);
    float sway = 0.35 + 0.50 * gust + (rooted ? 0.30 : 0.19) * branch;
    float ripple = (0.08 + 0.05 * gust) * tremor * detail;
    pos.xz += wind * (downwind * sway + crosswind * (0.18 * branch + ripple));
    pos.y -= wind * (rooted ? 0.08 * sway * sway : 0.14 * branch + ripple);
    return pos;
}

// Shadow-caster foliage wind: keep only the slow coherent macro gust so
// high-frequency sub-texel branch/tremor oscillation cannot strobe 16x16
// alpha-cutout holes across shadow-map texels. Strictly within FoliageBounds.hpp.
vec3 applyFoliageWindShadow(vec3 pos, uint texIdx, float time, vec2 uv)
{
    vec4 m = materialTable.mats[texIdx];
    float wind = m.x;
    uint flags = uint(m.w + 0.5);
    if ((flags & 1u) == 0u || wind < 1e-4)
        return pos;

    bool rooted = (flags & 8u) != 0u;
    if (rooted) wind *= clamp(1.0 - uv.y, 0.0, 1.0);

    float range = distance(frame.viewPos.xyz, pos);
    wind *= (1.0 - smoothstep(64.0, 224.0, range)) * weatherStrength();
    vec2 downwind = weatherDirection();
    float along = dot(pos.xz, prevailing);
    float across = dot(pos.xz, vec2(-prevailing.y, prevailing.x));
    float gust = sin(0.19 * along - time * 0.65 + sin(across * 0.23));
    float sway = 0.35 + 0.50 * gust;
    pos.xz += wind * downwind * sway;
    if (rooted)
        pos.y -= wind * 0.08 * sway * sway;
    return pos;
}
