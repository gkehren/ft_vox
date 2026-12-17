#version 450
layout(location = 0) in vec2 vUV;
layout(location = 0) out vec4 outColor;
layout(set = 0, binding = 0) uniform sampler2D hdrBuffer;
layout(push_constant) uniform PC { float bloomThreshold; } pc;

void main()
{
    // A single channel can carry a saturated emitter. Use the same
    // continuous knee for every hue, with no chromatic gain or suppression.
    vec3 color = max(texture(hdrBuffer, vUV).rgb, vec3(0.0));
    float peak = max(color.r, max(color.g, color.b));
    float thr = max(pc.bloomThreshold, 0.5);
    float soft = thr * 0.35;
    float x = clamp(peak - thr + soft, 0.0, 2.0 * soft);
    float contribution = max(peak - thr, x * x / (4.0 * soft));
    outColor = vec4(color * (contribution / max(peak, 1e-4)), 1.0);
}
