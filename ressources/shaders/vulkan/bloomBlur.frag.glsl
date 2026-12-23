#version 450
layout(location = 0) in vec2 vUV;
layout(location = 0) out vec4 outColor;
layout(set = 0, binding = 0) uniform sampler2D image;
layout(push_constant) uniform PC {
    vec4 data; // source texel size, unused, upsample flag
} pc;

// Share of the wider level in each upsample. The blend averages, so the chain
// keeps the energy of the extracted light at any level count.
const float kSpread = 0.6;

vec3 tap(float x, float y) { return texture(image, vUV + vec2(x, y) * pc.data.xy).rgb; }

void main()
{
    // Normalized filters preserve constant radiance even at clamped edges.
    vec3 corners = tap(-1.0, -1.0) + tap(1.0, -1.0) + tap(-1.0, 1.0) + tap(1.0, 1.0);
    if (pc.data.w < 0.5)
    {
        // Overlapping tent suppresses phase changes at the lower resolution.
        outColor = vec4(tap(0.0, 0.0) * 0.5 + corners * 0.125, 1.0);
        return;
    }
    // 3x3 tent: hides the texels of the smaller level.
    vec3 sides = tap(-1.0, 0.0) + tap(1.0, 0.0) + tap(0.0, -1.0) + tap(0.0, 1.0);
    outColor = vec4(tap(0.0, 0.0) * 0.25 + sides * 0.125 + corners * 0.0625, kSpread);
}
