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
    if (rooted) wind *= 1.0 - uv.y;

    // A travelling gust moves neighbouring crowns together. Evaluate the
    // short ripple in world space too, so shared vertices agree across chunks.
    const vec2 downwind = vec2(0.8, 0.6);
    float along = dot(pos.xz, downwind);
    float across = dot(pos.xz, vec2(-0.6, 0.8));
    float gust = sin(0.31 * along - time * 1.32 + sin(across * 0.23));
    float branch = sin(along * 0.64 + pos.y * 0.46 - time * 2.10);
    float tremor = sin(across * 2.21 + pos.y * 1.72 - time * 4.8);
    float sway = 0.35 + 0.50 * gust + 0.23 * branch;
    float ripple = (0.08 + 0.05 * gust) * tremor;
    pos.xz += wind * (downwind * sway + vec2(-0.6, 0.8) * (0.18 * branch + ripple));
    pos.y -= wind * (rooted ? 0.08 * sway * sway : 0.14 * branch + ripple);
    return pos;
}
