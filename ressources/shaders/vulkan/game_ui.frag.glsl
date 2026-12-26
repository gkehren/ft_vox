#version 450
#extension GL_GOOGLE_include_directive : require
#include "colorspace.inc.glsl"

layout(set = 0, binding = 0) uniform sampler2D font;
layout(set = 0, binding = 1) uniform sampler2DArray atlas;

layout(location = 0) in vec2 uv;
layout(location = 1) in vec2 localPos;
layout(location = 2) flat in vec2 quadSize;
layout(location = 3) flat in vec4 tint;
layout(location = 4) flat in vec4 tint2;
layout(location = 5) flat in vec4 borderTint;
layout(location = 6) flat in vec4 effectParams;
layout(location = 7) flat in vec4 rawUv;
layout(location = 8) flat in int textureLayer;

layout(location = 0) out vec4 outColor;

float sdRoundedBox(vec2 p, vec2 b, float r) {
    vec2 q = abs(p) - b + vec2(r);
    return length(max(q, 0.0)) + min(max(q.x, q.y), 0.0) - r;
}

// Precision-clean matte dither in sRGB space (~0.5/255) — eliminates 8-bit banding with zero visible noise.
float stoneGrainSrgb(vec2 fragCoord) {
    vec2 p = fract(floor(fragCoord) * vec2(0.1031, 0.1030));
    p += dot(p, p.yx + 33.33);
    float h = fract((p.x + p.y) * p.x);
    return (h - 0.5) * 0.0035;
}

vec3 applyFoliageTint(vec3 texLinear, float mode) {
    float maxC = max(texLinear.r, max(texLinear.g, texLinear.b));
    float minC = min(texLinear.r, min(texLinear.g, texLinear.b));
    float grayscale = 1.0 - smoothstep(0.04, 0.22, maxC - minC);
    float luma = dot(texLinear, vec3(0.2126, 0.7152, 0.0722));
    vec3 meadow = mode > 1.5 ? srgbToLinear(vec3(0.42, 0.70, 0.28))
                             : srgbToLinear(vec3(0.49, 0.77, 0.31));
    return mix(texLinear, luma * meadow * 2.15, grayscale);
}

void main() {
    int mode = int(effectParams.w + 0.5);
    float aa = max(max(fwidth(localPos.x), fwidth(localPos.y)), 0.001);

    // Mode 1: Grounded outer drop shadow around a rounded box.
    if (mode == 1) {
        vec2 halfSize = quadSize * 0.5;
        float spread = max(effectParams.y, 1.0);
        vec2 innerHalf = max(halfSize - vec2(spread), vec2(0.0));
        float r = clamp(effectParams.x, 0.0, min(innerHalf.x, innerHalf.y));
        float d = sdRoundedBox(localPos - halfSize, innerHalf, r);
        float falloff = smoothstep(spread, 0.0, max(d, 0.0));
        float alpha = tint.a * falloff * falloff;
        outColor = vec4(srgbToLinear(tint.rgb) * alpha, alpha);
        return;
    }

    // Mode 2: Crisp 3D isometric voxel block icon in a single quad.
    if (mode == 2 && textureLayer >= 0) {
        int layerCount = textureSize(atlas, 0).z;
        int sideLayer = textureLayer;
        int topLayer = int(rawUv.x + 0.5);
        int tintFlags = int(rawUv.y + 0.5);
        if (sideLayer >= layerCount || topLayer < 0 || topLayer >= layerCount) {
            outColor = vec4(0.0);
            return;
        }
        vec2 norm = (localPos / max(quadSize, vec2(1.0))) * 2.0 - 1.0;
        vec2 p = vec2(norm.x, norm.y + 0.03);
        const float W = 0.82;
        const float H = 0.474; // true 30-degree isometric cube
        float nx = p.x / W;
        float ny = p.y / H;

        // Grounding contact shadow directly beneath the cube.
        vec2 shadowP = vec2(norm.x / 0.78, (norm.y - 0.78) / 0.22);
        float shadowA = smoothstep(1.0, 0.15, length(shadowP)) * 0.30 * tint.a;

        float hexDist = max(abs(nx) - 1.0, max(abs(ny + nx) - 2.0, abs(ny - nx) - 2.0) * 0.5);
        float pxScale = max(fwidth(nx), fwidth(ny));
        float cov = 1.0 - smoothstep(-pxScale * 0.6, pxScale * 0.6, hexDist);

        vec4 cubeOut = vec4(0.0);
        if (cov > 0.001) {
            vec2 faceUv = vec2(0.0);
            int sampleLayer = sideLayer;
            vec3 faceLight = vec3(1.0);
            bool isTop = false;
            float edgeGlow = 0.0;

            float topU = 0.5 * ((ny + 2.0) + nx);
            float topV = 0.5 * ((ny + 2.0) - nx);
            if (topU >= -0.001 && topU <= 1.001 && topV >= -0.001 && topV <= 1.001) {
                faceUv = clamp(vec2(topU, topV), vec2(0.001), vec2(0.999));
                sampleLayer = topLayer;
                faceLight = vec3(1.07, 1.05, 1.01);
                isTop = true;
                float rim = max(smoothstep(0.88, 1.0, topU), smoothstep(0.88, 1.0, topV));
                edgeGlow = rim * 0.06;
            } else if (nx < 0.0) {
                float lu = nx + 1.0;
                float lv = 0.5 * ((ny + 1.0) - lu);
                faceUv = clamp(vec2(lu, lv), vec2(0.001), vec2(0.999));
                sampleLayer = sideLayer;
                faceLight = vec3(0.83, 0.82, 0.80);
            } else {
                float ru = nx;
                float rv = 0.5 * (ny + ru);
                faceUv = clamp(vec2(ru, rv), vec2(0.001), vec2(0.999));
                sampleLayer = sideLayer;
                faceLight = vec3(0.60, 0.59, 0.58);
            }

            vec4 tex = textureLod(atlas, vec3(faceUv, sampleLayer), 0.0);
            vec3 rgb = tex.rgb;
            if ((tintFlags & 2) != 0)
                rgb = applyFoliageTint(rgb, 2.0);
            else if ((tintFlags & 1) != 0 && isTop)
                rgb = applyFoliageTint(rgb, 1.0);

            rgb = rgb * faceLight + vec3(edgeGlow);
            if ((tintFlags & 4) != 0) {
                float sheen = smoothstep(0.6, 1.0, 1.0 - abs(faceUv.x - faceUv.y));
                rgb += vec3(0.10, 0.13, 0.15) * sheen;
                tex.a = max(tex.a, 0.60);
            }
            float a = tex.a * tint.a * cov;
            cubeOut = vec4(srgbToLinear(tint.rgb) * rgb * a, a);
        }

        vec4 shadowCol = vec4(0.0, 0.0, 0.0, shadowA);
        outColor = cubeOut + shadowCol * (1.0 - cubeOut.a);
        return;
    }

    // Font glyph (exact linear coverage).
    if (textureLayer == -2) {
        float cov = texture(font, uv).r;
        float alpha = cov * tint.a;
        outColor = vec4(srgbToLinear(tint.rgb) * alpha, alpha);
        return;
    }

    // Flat block-atlas sprite icon.
    if (textureLayer >= 0) {
        vec4 art = textureLayer < textureSize(atlas, 0).z ? texture(atlas, vec3(uv, textureLayer)) : vec4(0.0);
        if (effectParams.z > 0.5)
            art.rgb = applyFoliageTint(art.rgb, effectParams.z);
        float alpha = art.a * tint.a;
        outColor = vec4(srgbToLinear(tint.rgb) * art.rgb * alpha, alpha);
        return;
    }

    // Solid / SDF carved stone & tactile block-button primitive (layer == -1).
    float r = effectParams.x;
    float bw = effectParams.y;
    float bevel = effectParams.z;
    bool simple = (r <= 0.001 && bw <= 0.001 && abs(bevel) <= 0.001 && tint == tint2);
    if (simple) {
        float alpha = tint.a;
        outColor = vec4(srgbToLinear(tint.rgb) * alpha, alpha);
        return;
    }

    vec2 halfSize = quadSize * 0.5;
    float clampedR = clamp(r, 0.0, min(halfSize.x, halfSize.y));
    vec2 p = localPos - halfSize;
    float d = sdRoundedBox(p, halfSize, clampedR);
    float outerCov = clampedR > 0.001 ? (1.0 - smoothstep(-aa * 0.5, aa * 0.5, d)) : 1.0;
    if (outerCov <= 0.001) {
        outColor = vec4(0.0);
        return;
    }

    float ty = clamp(localPos.y / max(quadSize.y, 1.0), 0.0, 1.0);
    vec4 fillSrgb = mix(tint, tint2, ty);
    float fillAlpha = fillSrgb.a;
    // Apply silky micro-grain in sRGB space on architectural panels before linearizing.
    if (fillAlpha > 0.001 && bevel > 0.0 && bevel < 0.65)
        fillSrgb.rgb = clamp(fillSrgb.rgb + vec3(stoneGrainSrgb(gl_FragCoord.xy)), 0.0, 1.0);
    vec3 fillLin = srgbToLinear(fillSrgb.rgb);

    float clampedBw = (bw > 0.001 && borderTint.a > 0.001) ? min(bw, min(halfSize.x, halfSize.y)) : 0.0;

    // Tactile voxel/hardware bevels scaled proportionally across 100%-200% UI zoom:
    //   bevel >= 0.65: pressable 3D block-button (natural top catch-light + solid underside lip)
    //   0 < bevel < 0.65: matte basalt architectural panel (subtle top rim + grounded base)
    //   bevel < 0: carved recessed well (soft inner top/left shadow + faint bottom catch)
    if (fillAlpha > 0.001 && abs(bevel) > 0.001) {
        float topEdge = max(localPos.y - clampedBw, 0.0);
        float bottomEdge = max(quadSize.y - localPos.y - clampedBw, 0.0);
        float leftEdge = max(localPos.x - clampedBw, 0.0);
        if (bevel >= 0.65) {
            float strength = min(bevel, 1.0);
            float lipDepth = clamp(quadSize.y * 0.105, 2.0, 5.5);
            float topWidth = clamp(quadSize.y * 0.045, 1.1, 2.2);
            float topCatch = (1.0 - smoothstep(0.0, topWidth, topEdge)) * strength;
            float bottomLip = (1.0 - smoothstep(lipDepth - 0.6, lipDepth + 0.4, bottomEdge)) * strength;
            fillLin = fillLin * (1.0 + 0.30 * topCatch) + vec3(0.018, 0.017, 0.015) * topCatch;
            fillLin *= mix(1.0, 0.64, bottomLip);
        } else if (bevel > 0.0) {
            float topCatch = (1.0 - smoothstep(0.0, 1.4, topEdge)) * bevel;
            float botWeight = (1.0 - smoothstep(0.0, 2.2, bottomEdge)) * bevel;
            fillLin = fillLin * (1.0 + 0.20 * topCatch) + vec3(0.012, 0.011, 0.010) * topCatch;
            fillLin *= (1.0 - 0.16 * botWeight);
        } else {
            float s = -bevel;
            float innerTop = (1.0 - smoothstep(0.0, 2.6, topEdge)) * s;
            float innerLeft = (1.0 - smoothstep(0.0, 2.0, leftEdge)) * s * 0.42;
            float botRim = (1.0 - smoothstep(0.0, 1.2, bottomEdge)) * s;
            fillLin *= (1.0 - min(0.38, 0.28 * innerTop + 0.12 * innerLeft));
            fillLin += vec3(0.012, 0.011, 0.010) * botRim;
        }
    }

    vec4 res = vec4(fillLin * fillAlpha, fillAlpha);
    if (clampedBw > 0.0) {
        float borderCov = clampedR > 0.001
            ? smoothstep(-clampedBw - aa * 0.5, -clampedBw + aa * 0.5, d)
            : (d >= -clampedBw ? 1.0 : 0.0);
        float ba = borderTint.a * borderCov;
        vec4 bPremul = vec4(srgbToLinear(borderTint.rgb) * ba, ba);
        res = bPremul + res * (1.0 - ba);
    }

    outColor = res * outerCov;
}
