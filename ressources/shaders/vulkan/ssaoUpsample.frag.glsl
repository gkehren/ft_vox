#version 450
#extension GL_GOOGLE_include_directive : require
#include "depth.inc.glsl"
// Joint bilateral upsample of the half-res SSAO target (raw AO + encoded
// normal) to the full-res AO buffer consumed by composite.frag.
//
// The four TRUE half-res texels straddling the output pixel are combined
// (texelFetch — no sampler filtering, so each tap is exactly one texel)
// with a joint bilateral weight: bilinear spatial weight x depth weight
// (bounded view-depth sigma, view-space meters via invProj, sampled at
// each tap's texel CENTER so depth and AO describe the same surface patch).
// Sky taps get zero weight.
//
// Fallback when every depth weight underflows: the valid (non-sky) tap with
// the smallest |ΔviewZ| — not merely the spatially-nearest one — and only if
// it is genuinely depth-compatible (within 3 sigma); otherwise output 1.
// Background AO can therefore never land on thin foreground.
//
// Output (full-res R8 UNORM target): r = upsampled AO (only r is stored;
// the encoded half-res normal is re-read directly from the half-res RGBA
// target by composite.frag debug views).

layout(location = 0) in vec2 vUV;
layout(location = 0) out vec4 outColor;

layout(set = 0, binding = 0) uniform sampler2D ssaoHalfRes; // half-res RGBA8: r = AO, gba = encoded normal
layout(set = 0, binding = 1) uniform sampler2D depthBuffer; // full-res scene depth (nearest)

layout(push_constant) uniform PC {
    vec4 p0; // xy = inv full-res resolution, zw unused
    mat4 invProj;
} pc;

void main()
{
    const vec2 halfSize = vec2(textureSize(ssaoHalfRes, 0));
    const ivec2 halfSizeI = ivec2(halfSize);

    float zc = texture(depthBuffer, vUV).r;
    if (isSkyDepth(zc))
    {
        // Sky: unoccluded, neutral encoded (0,0,1) normal.
        outColor = vec4(1.0, 0.5, 0.5, 1.0);
        return;
    }
    float zvC = viewPosFromDepth(vUV, zc, pc.invProj).z;
    const float depthSigma = clamp(0.02 * abs(zvC), 0.025, 0.15); // bounded view-depth sigma (meters)

    // Continuous half-res texel coordinate (textureSize — not
    // 2/resolution — so odd full-res sizes are handled exactly). The four
    // taps are the true texels surrounding the output pixel.
    vec2 pHalf = vUV * halfSize - 0.5;
    ivec2 base = ivec2(floor(pHalf));
    vec2 f = fract(pHalf);
#if defined(FT_VOX_SSAO_GATHER_EXPERIMENT)
    // Sample the middle of the *chosen* 2x2 footprint, not its original
    // interpolation coordinate. Address rounding cannot move its base by a
    // texel even when vUV * halfSize - 0.5 lands close to an integer.
    // GLSL gather components are (0,1), (1,1), (1,0), (0,0). Reorder them
    // to the existing dy-major loop. The linear sampler clamps to edge.
    vec4 aoTaps = textureGather(ssaoHalfRes, (vec2(base) + 1.0) / halfSize, 0).wzxy;
#endif

    float aoAcc = 0.0;
    float wAcc = 0.0;
    float bestAo = 1.0;
    float bestDepthDiff = 3.4e38;

    for (int dy = 0; dy < 2; ++dy)
    {
        for (int dx = 0; dx < 2; ++dx)
        {
            ivec2 tc = clamp(base + ivec2(dx, dy), ivec2(0), halfSizeI - 1);
            vec2 w2 = mix(vec2(1.0) - f, f, vec2(float(dx), float(dy)));
            float spatial = w2.x * w2.y;

#if defined(FT_VOX_SSAO_GATHER_EXPERIMENT)
            float tap = aoTaps[dy * 2 + dx];
#else
            float tap = texelFetch(ssaoHalfRes, tc, 0).r;
#endif

            // Representative full-res depth at this half-res texel's CENTER,
            // so the depth weight and the fetched AO describe the same patch.
            ivec2 pixel = halfDepthPixel(tc, textureSize(depthBuffer, 0));
            vec2 centerUV = (vec2(pixel) + 0.5) * pc.p0.xy;
            float td = texelFetch(depthBuffer, pixel, 0).r;

            float w = 0.0;
            if (!isSkyDepth(td)) // sky tap -> weight 0
            {
                float tapZ = viewPosFromDepth(centerUV, td, pc.invProj).z;
                float depthDiff = abs(tapZ - zvC);
                if (depthDiff >= 3.0 * depthSigma) continue;
                w = spatial * exp(-depthDiff / depthSigma);
                if (depthDiff < bestDepthDiff)
                {
                    bestDepthDiff = depthDiff;
                    bestAo = tap;
                }
            }

            aoAcc += w * tap;
            wAcc += w;
        }
    }

    // Only compatible taps entered the reduction. With none, bestAo
    // remains white and a thin foreground never inherits background AO.
    float ao = wAcc > 1e-4 ? aoAcc / wAcc : bestAo;

    outColor = vec4(ao); // R8 target: only r is stored
}
