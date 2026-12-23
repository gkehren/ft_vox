#version 450
layout(location = 0) in vec2 vUV;
layout(location = 0) out vec4 outColor;
layout(set = 0, binding = 0) uniform sampler2D hdrBuffer;
layout(push_constant) uniform PC { float bloomThreshold; } pc;

// rgb = weighted light above the knee, a = weight.
vec4 extractLight(vec2 uv)
{
    // A single channel can carry a saturated emitter. Use the same
    // continuous knee for every hue, with no chromatic gain or suppression.
    vec3 color = max(texture(hdrBuffer, uv).rgb, vec3(0.0));
    float peak = max(color.r, max(color.g, color.b));
    float thr = max(pc.bloomThreshold, 0.5);
    float soft = thr * 0.35;
    float x = clamp(peak - thr + soft, 0.0, 2.0 * soft);
    float contribution = max(peak - thr, x * x / (4.0 * soft));
    vec3 light = color * (contribution / max(peak, 1e-4));
    // Bright samples weigh less, so an emitter smaller than a pixel does not
    // flicker as it moves. Uniform areas keep their value.
    float weight = 1.0 / (1.0 + dot(light, vec3(0.2126, 0.7152, 0.0722)));
    return vec4(light * weight, weight);
}

void main()
{
    vec2 texel = 1.0 / vec2(textureSize(hdrBuffer, 0));
    vec4 sum = extractLight(vUV - texel) + extractLight(vUV + texel)
             + extractLight(vUV + vec2(texel.x, -texel.y))
             + extractLight(vUV + vec2(-texel.x, texel.y));
    outColor = vec4(sum.rgb / sum.a, 1.0);
}
