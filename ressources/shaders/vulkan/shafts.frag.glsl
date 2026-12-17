#version 450
#extension GL_GOOGLE_include_directive : require
#include "frame_ubo.inc.glsl"
#include "depth.inc.glsl"
#include "csm.inc.glsl"

layout(location = 0) in vec2 vUV;
layout(location = 0) out vec4 outColor;
layout(set = 2, binding = 1) uniform sampler2D depthBuffer;
layout(push_constant) uniform PC { vec4 budget; } pc;

// One hardware comparison per midpoint. No surface normal or slope bias
// applies to air. The shadow pass uses a positive viewport.
float sunlight(vec3 p, float depth)
{
    int c = depth < frame.cascadeSplits.x ? 0 : (depth < frame.cascadeSplits.y ? 1 : 2);
    vec3 q = (csmCascadeMatrix(c) * vec4(p, 1.0)).xyz;
    if (q.z < 0.0 || q.z > 1.0) return 1.0;
    return texture(shadowMap, vec4(q.xy * 0.5 + 0.5, float(c), q.z));
}

void main()
{
    vec3 ray = normalize(viewPosAt(vUV, 1.0, frame.projection));
    float raw = texture(depthBuffer, vUV).r;
    float limit = min(96.0, frame.cascadeSplits.z);
    float path = isSkyDepth(raw) ? limit : min(limit, viewDepth(raw, frame.projection) / -ray.z);
    vec3 direction = transpose(mat3(frame.view)) * ray;
    float mu = clamp(dot(direction, frame.sunDir.xyz), -1.0, 1.0);
    // Normalized forward lobe (g=0.55), continuous through the screen edge.
    float phase = pow(0.2025 / (1.3025 - 1.1 * mu), 1.5);
    int steps = clamp(int(pc.budget.x), 1, 16);
    float stride = path / float(steps);
    float scatter = 0.0;
    float throughput = 1.0;
    for (int i = 0; i < steps; ++i)
    {
        float t = (float(i) + 0.5) * stride;
        vec3 p = frame.viewPos.xyz + direction * t;
        float layer = exp(-max(p.y - frame.lightingParams.z, 0.0) * max(frame.fogParams.w, 0.0));
        float opacity = 1.0 - exp(-stride * clamp(frame.fogParams.z, 0.0, 4.0) * 0.006 * layer);
        scatter += throughput * opacity * sunlight(p, -ray.z * t);
        throughput *= 1.0 - opacity;
    }
    vec3 tint = mix(vec3(1.0, 0.94, 0.82), vec3(1.0, 0.52, 0.23), frame.skyParams.z);
    outColor = vec4(tint * scatter * phase * pc.budget.y * pc.budget.z, path);
}
