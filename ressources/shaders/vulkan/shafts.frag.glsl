#version 450
#extension GL_GOOGLE_include_directive : require
#include "frame_ubo.inc.glsl"
#include "weather.inc.glsl"
#include "depth.inc.glsl"
#include "csm.inc.glsl"

layout(location = 0) in vec2 vUV;
layout(location = 0) out vec4 outColor;
layout(set = 2, binding = 1) uniform sampler2D depthBuffer;
layout(push_constant) uniform PC { vec4 budget; } pc;

void main()
{
    vec3 ray = normalize(viewPosAt(vUV, 1.0, frame.projection));
    // Reconstruct half-resolution depth from the minimum of the 2x2 full-res
    // footprint via one hardware textureGather so silhouette edges stay
    // conservative and avoid background bleed.
    ivec2 depthSize = textureSize(depthBuffer, 0);
    ivec2 first = min(2 * ivec2(gl_FragCoord.xy), depthSize - 1);
    vec2 gatherUv = (vec2(first) + 1.0) / vec2(depthSize);
    vec4 d4 = textureGather(depthBuffer, gatherUv, 0);
    float raw = min(min(d4.x, d4.y), min(d4.z, d4.w));

    // The target stays floor-half-size. The last footprint in an odd axis
    // needs a third sample along that axis to include the final depth pixel.
    // Keep the gathered 2x2 for every other texel and clamp singleton axes.
    bvec2 append = equal(first + 3, depthSize);
    if (append.x) {
        int x = first.x + 2;
        raw = min(raw, texelFetch(depthBuffer, ivec2(x, first.y), 0).r);
        raw = min(raw, texelFetch(depthBuffer, ivec2(x, min(first.y + 1, depthSize.y - 1)), 0).r);
    }
    if (append.y) {
        int y = first.y + 2;
        raw = min(raw, texelFetch(depthBuffer, ivec2(first.x, y), 0).r);
        raw = min(raw, texelFetch(depthBuffer, ivec2(min(first.x + 1, depthSize.x - 1), y), 0).r);
    }
    if (append.x && append.y)
        raw = min(raw, texelFetch(depthBuffer, first + 2, 0).r);
    float limit = min(96.0, frame.cascadeSplits.z);
    float path = isSkyDepth(raw) ? limit : min(limit, viewDepth(raw, frame.projection) / -ray.z);
    vec3 direction = transpose(mat3(frame.view)) * ray;
    float mu = clamp(dot(direction, frame.sunDir.xyz), -1.0, 1.0);
    // Normalized forward lobe (g=0.55), continuous through the screen edge.
    float phaseBase = 0.2025 / (1.3025 - 1.1 * mu);
    float phase = phaseBase * sqrt(phaseBase);
    int steps = clamp(int(pc.budget.x), 1, 16);
    float stride = path / float(steps);
    // Deterministic 2x2 Bayer sub-step offset (mean 0.5) breaks discrete
    // shadow-layer banding without temporal flicker; linear upsample in
    // composite blends the 4 phases smoothly.
    ivec2 gp = ivec2(gl_FragCoord.xy) & 1;
    float jitter = (float(gp.x * 2 + gp.y) + 0.5) * 0.25;
    float densityStep = -stride * clamp(frame.fogParams.z, 0.0, 4.0) * 0.006;
    float falloff = max(frame.fogParams.w, 0.0);
    float baseY = frame.lightingParams.z;
    float scatter = 0.0;
    float throughput = 1.0;
    for (int i = 0; i < steps; ++i)
    {
        float t = (float(i) + jitter) * stride;
        vec3 p = frame.viewPos.xyz + direction * t;
        float layer = exp(-max(p.y - baseY, 0.0) * falloff);
        float opacity = 1.0 - exp(densityStep * layer);
        scatter += throughput * opacity * csmSamplePointLit(p, -ray.z * t);
        throughput *= 1.0 - opacity;
    }
    scatter *= cloudSunlight(frame.viewPos.xyz + direction * (0.5 * path));
    vec3 tint = mix(vec3(1.0, 0.94, 0.82), vec3(1.0, 0.52, 0.23), frame.skyParams.z);
    outColor = vec4(tint * scatter * phase * pc.budget.y * pc.budget.z, path);
}
