#version 450
#extension GL_GOOGLE_include_directive : require
// Lightweight upscaler with contrast-adaptive sharpening (CAS-style 5-tap cross)
// for internal render resolution scaling when spatial AA (FXAA) is disabled.
//
// Color-space contract matches fxaa.frag.glsl: ldrBuffer stores tone-mapped,
// graded, sRGB-encoded values. Sharpening runs in perceptual space; when
// outputting to a hardware-sRGB attachment (pc.p0.z > 0.5) the result is
// decoded back to display-linear so fixed-function encode round-trips cleanly.

layout(location = 0) in vec2 vUV;
layout(location = 0) out vec4 outColor;

layout(set = 0, binding = 0) uniform sampler2D ldrBuffer;

layout(push_constant) uniform PC {
    vec4 p0; // xy = 1/sceneSize, z = decodeSrgbOut (1.0 = hardware-sRGB target), w = sharpenStrength [0..1]
} pc;

#include "colorspace.inc.glsl"
#include "output_dither.inc.glsl"

void main()
{
    vec3 c = textureLod(ldrBuffer, vUV, 0.0).rgb;
    vec3 result = c;

    if (pc.p0.w > 0.001)
    {
        vec2 rcp = pc.p0.xy;
        vec3 n = textureLod(ldrBuffer, vUV + vec2(0.0, -rcp.y), 0.0).rgb;
        vec3 s = textureLod(ldrBuffer, vUV + vec2(0.0,  rcp.y), 0.0).rgb;
        vec3 w = textureLod(ldrBuffer, vUV + vec2(-rcp.x, 0.0), 0.0).rgb;
        vec3 e = textureLod(ldrBuffer, vUV + vec2( rcp.x, 0.0), 0.0).rgb;

        vec3 mn = min(c, min(min(n, s), min(w, e)));
        vec3 mx = max(c, max(max(n, s), max(w, e)));

        // Anti-ringing contrast-adaptive weight: approaches 0 near high-contrast
        // clipping boundaries (black/white), preserving crisp voxel silhouettes.
        vec3 amp = clamp(min(mn, 1.0 - mx) / max(mx, vec3(1e-4)), 0.0, 1.0);
        amp = sqrt(amp);
        float peak = mix(-0.08, -0.18, clamp(pc.p0.w, 0.0, 1.0));
        vec3 w3 = amp * peak;
        result = clamp((c + (n + s + w + e) * w3) / (1.0 + 4.0 * w3), 0.0, 1.0);
        // Diagnostic views disable sharpening and keep their exact values.
        result = ditherOutput(result);
    }

    if (pc.p0.z > 0.5)
        result = srgbToLinear(result);
    outColor = vec4(result, 1.0);
}
