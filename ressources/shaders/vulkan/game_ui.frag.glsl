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

vec3 applyFoliageTint(vec3 texLinear, float mode) {
    // Only tint grayscale pack layers (e.g. default grass_block_top / leaves);
    // custom resource packs that author colored grass/leaves keep their hues.
    float maxC = max(texLinear.r, max(texLinear.g, texLinear.b));
    float minC = min(texLinear.r, min(texLinear.g, texLinear.b));
    float grayscale = 1.0 - smoothstep(0.04, 0.22, maxC - minC);
    float luma = dot(texLinear, vec3(0.2126, 0.7152, 0.0722));
    // Lush meadow green for grass/foliage in linear space.
    vec3 meadow = mode > 1.5 ? srgbToLinear(vec3(0.42, 0.70, 0.28))
                             : srgbToLinear(vec3(0.49, 0.77, 0.31));
    return mix(texLinear, luma * meadow * 2.15, grayscale);
}

void main() {
    int mode = int(effectParams.w + 0.5);
    float aa = max(max(fwidth(localPos.x), fwidth(localPos.y)), 0.001);

    // Mode 1: Soft outer drop shadow around a rounded box.
    if (mode == 1) {
        vec2 halfSize = quadSize * 0.5;
        float spread = max(effectParams.y, 1.0);
        vec2 innerHalf = max(halfSize - vec2(spread), vec2(0.0));
        float r = clamp(effectParams.x, 0.0, min(innerHalf.x, innerHalf.y));
        float d = sdRoundedBox(localPos - halfSize, innerHalf, r);
        float falloff = smoothstep(spread, 0.0, max(d, 0.0));
        // Smooth cubic-quadratic decay avoids muddy wide halos.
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
        // Normalized quad coords p in [-1, 1], slightly shifted up for a ground shadow.
        vec2 norm = (localPos / max(quadSize, vec2(1.0))) * 2.0 - 1.0;
        vec2 p = vec2(norm.x, norm.y + 0.04);
        const float W = 0.78;
        const float H = 0.45; // W / H ~= sqrt(3) -> true 30-degree isometric cube
        float nx = p.x / W;
        float ny = p.y / H;

        // Soft contact shadow directly under the cube base.
        vec2 shadowP = vec2(norm.x / 0.76, (norm.y - 0.76) / 0.24);
        float shadowDist = length(shadowP);
        float shadowA = smoothstep(1.0, 0.15, shadowDist) * 0.34 * tint.a;

        // Outer hexagon silhouette signed distance for smooth anti-aliased diagonal edges.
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

            // Top face diamond: T=(0,-2H), UR=(W,-H), C=(0,0), UL=(-W,-H)
            float topU = 0.5 * ((ny + 2.0) + nx);
            float topV = 0.5 * ((ny + 2.0) - nx);
            if (topU >= -0.001 && topU <= 1.001 && topV >= -0.001 && topV <= 1.001) {
                faceUv = clamp(vec2(topU, topV), vec2(0.001), vec2(0.999));
                sampleLayer = topLayer;
                faceLight = vec3(1.06, 1.05, 1.02);
                isTop = true;
                // Crisp subtle specular rim along the front-facing top edges.
                float rim = max(smoothstep(0.86, 1.0, topU), smoothstep(0.86, 1.0, topV));
                edgeGlow = rim * 0.07;
            } else if (nx < 0.0) {
                // Left face: UL=(-W,-H), C=(0,0), B=(0,2H), LL=(-W,H)
                float lu = nx + 1.0;
                float lv = 0.5 * ((ny + 1.0) - lu);
                faceUv = clamp(vec2(lu, lv), vec2(0.001), vec2(0.999));
                sampleLayer = sideLayer;
                faceLight = vec3(0.82, 0.83, 0.85);
            } else {
                // Right face: C=(0,0), UR=(W,-H), LR=(W,H), B=(0,2H)
                float ru = nx;
                float rv = 0.5 * (ny + ru);
                faceUv = clamp(vec2(ru, rv), vec2(0.001), vec2(0.999));
                sampleLayer = sideLayer;
                faceLight = vec3(0.58, 0.61, 0.67);
            }

            // Use mip 0 with crisp nearest magnification from the block atlas.
            vec4 tex = textureLod(atlas, vec3(faceUv, sampleLayer), 0.0);
            vec3 rgb = tex.rgb;
            if ((tintFlags & 2) != 0)
                rgb = applyFoliageTint(rgb, 2.0);
            else if ((tintFlags & 1) != 0 && isTop)
                rgb = applyFoliageTint(rgb, 1.0);

            rgb = rgb * faceLight + vec3(edgeGlow);
            if ((tintFlags & 4) != 0) {
                // Subtle glass/ice/water sheen so transparent cubes remain legible on dark slots.
                float sheen = smoothstep(0.6, 1.0, 1.0 - abs(faceUv.x - faceUv.y));
                rgb += vec3(0.10, 0.14, 0.18) * sheen;
                tex.a = max(tex.a, 0.58);
            }
            float a = tex.a * tint.a * cov;
            cubeOut = vec4(srgbToLinear(tint.rgb) * rgb * a, a);
        }

        // Composite cube over contact shadow (premultiplied source-over).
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

    // Flat block-atlas sprite icon (e.g. flowers, grass blades, or raw atlas preview).
    if (textureLayer >= 0) {
        vec4 art = textureLayer < textureSize(atlas, 0).z ? texture(atlas, vec3(uv, textureLayer)) : vec4(0.0);
        if (effectParams.z > 0.5)
            art.rgb = applyFoliageTint(art.rgb, effectParams.z);
        float alpha = art.a * tint.a;
        outColor = vec4(srgbToLinear(tint.rgb) * art.rgb * alpha, alpha);
        return;
    }

    // Solid / SDF rounded, gradient, beveled, bordered panel (layer == -1).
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
    vec3 fillLin = srgbToLinear(fillSrgb.rgb);
    float fillAlpha = fillSrgb.a;

    float clampedBw = (bw > 0.001 && borderTint.a > 0.001) ? min(bw, min(halfSize.x, halfSize.y)) : 0.0;

    // Tactile bevel (>0: raised stone/metal highlight + bottom shadow; <0: sunken carved well).
    if (fillAlpha > 0.001 && abs(bevel) > 0.001) {
        float topEdge = max(localPos.y - clampedBw, 0.0);
        float bottomEdge = max(quadSize.y - localPos.y - clampedBw, 0.0);
        float leftEdge = max(localPos.x - clampedBw, 0.0);
        if (bevel > 0.0) {
            float topHighlight = (1.0 - smoothstep(0.0, 1.6, topEdge)) * bevel;
            float botShade = (1.0 - smoothstep(0.0, 2.0, bottomEdge)) * bevel;
            // Subtle warm specular catch along the upper lip, gentle shade on the lower lip.
            fillLin += vec3(0.09, 0.085, 0.075) * topHighlight;
            fillLin *= (1.0 - 0.28 * botShade);
        } else {
            float s = -bevel;
            float innerTop = exp(-topEdge / 3.6) * s;
            float innerLeft = exp(-leftEdge / 4.2) * s * 0.55;
            float botRim = (1.0 - smoothstep(0.0, 1.3, bottomEdge)) * s;
            fillLin *= (1.0 - min(0.45, 0.36 * innerTop + 0.22 * innerLeft));
            fillLin += vec3(0.035, 0.038, 0.045) * botRim;
        }
    }

    // Premultiplied fill, then composite crisp SDF border on top.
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
