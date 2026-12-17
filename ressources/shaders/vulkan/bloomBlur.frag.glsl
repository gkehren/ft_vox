#version 450
layout(location = 0) in vec2 vUV;
layout(location = 0) out vec4 outColor;
layout(set = 0, binding = 0) uniform sampler2D image;
layout(push_constant) uniform PC {
    vec4 data; // source texel size, radius setting, upsample flag
} pc;

vec3 diagonals(vec2 d)
{
    return texture(image, vUV + d).rgb + texture(image, vUV - d).rgb
         + texture(image, vUV + vec2(d.x, -d.y)).rgb
         + texture(image, vUV + vec2(-d.x, d.y)).rgb;
}

void main()
{
    // Normalized filters preserve constant radiance even at clamped edges.
    vec2 texel = pc.data.xy;
    if (pc.data.w < 0.5)
    {
        // Overlapping tent suppresses phase changes at quarter resolution.
        outColor = vec4(texture(image, vUV).rgb * 0.5 + diagonals(texel) * 0.125, 1.0);
        return;
    }
    float radius = 0.55 + 0.15 * pc.data.z;
    vec3 fine = diagonals(texel * 0.5) * 0.25;
    vec3 broad = diagonals(texel * radius) * 0.25;
    outColor = vec4(mix(fine, broad, 0.55), 1.0);
}
