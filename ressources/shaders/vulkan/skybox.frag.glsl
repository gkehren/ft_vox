#version 450
#extension GL_GOOGLE_include_directive : require
layout (location = 0) out vec4 FragColor;
layout (location = 1) out vec4 GodRaysSource;

layout(location = 0) in vec3 TexCoords;

#include "frame_ubo.inc.glsl"
#include "sky_radiance.inc.glsl"
#include "surface_tags.inc.glsl"

#define sunDir frame.sunDir.xyz
#define moonDir frame.moonDir.xyz
#define time frame.skyParams.x
#define fogColor frame.fogColor.rgb
#define cameraPos frame.viewPos.xyz
#define dayFactor frame.skyParams.y
#define sunsetFactor frame.skyParams.z
#define nightFactor frame.skyParams.w

float hash2(vec2 p) {
    p = fract(p * vec2(443.8975, 441.4235));
    p += dot(p, p.yx + 19.19);
    return fract(p.x * p.y);
}

// Named valueNoise2 to avoid clashing with GLSL built-in noise2()
float valueNoise2(vec2 p) {
    vec2 i = floor(p);
    vec2 f = fract(p);
    f = f * f * (3.0 - 2.0 * f);
    
    float a = hash2(i);
    float b = hash2(i + vec2(1.0, 0.0));
    float c = hash2(i + vec2(0.0, 1.0));
    float d = hash2(i + vec2(1.0, 1.0));
    
    return mix(mix(a, b, f.x), mix(c, d, f.x), f.y);
}

float fbm(vec2 p) {
    float v = 0.0;
    float a = 0.5;
    vec2 shift = vec2(100.0);
    mat2 rot = mat2(cos(0.5), sin(0.5), -sin(0.5), cos(0.5));
    for (int i = 0; i < 2; ++i) {
        v += a * valueNoise2(p);
        p = rot * p * 2.0 + shift;
        a *= 0.5;
    }
    return v;
}

float hash3(vec3 p) {
    p = fract(p * vec3(443.8975, 441.4235, 437.1953));
    p += dot(p, p.yzx + 19.19);
    return fract((p.x + p.y) * p.z);
}

void main()
{
    vec3 V = normalize(TexCoords);
    float pixel = max(length(dFdx(V)), length(dFdy(V)));
    float sunHeight = sunDir.y;
    float factorTotal = max(dayFactor + sunsetFactor + nightFactor, 0.001);
    float day = dayFactor / factorTotal;
    float sunset = sunsetFactor / factorTotal;
    float night = nightFactor / factorTotal;

    vec3 skyColor = analyticSkyRadiance(V, day, sunset, night);

    if (frame.projection[3][3] == 1.0)
    {
        FragColor = vec4(skyColor, kSurfaceNone);
        GodRaysSource = vec4(0.0);
        return;
    }

    float sunGlow = max(dot(V, sunDir), 0.0);
    float moonGlow = max(dot(V, moonDir), 0.0);

    // 4. Procedural stars: two layers, per-star tint/brightness/twinkle (night only)
    vec3 starsColor = vec3(0.0);
    if (night > 0.0) {
        float horizonFade = smoothstep(-0.02, 0.12, V.y);

        // Layer 1: bright sparse stars with color variety
        vec3 p1 = (V + vec3(2.0)) * 150.0;
        vec3 g1 = floor(p1);
        vec3 f1 = fract(p1);
        float h1 = hash3(g1);
        if (h1 > 0.992) {
            const float maxWidth = 0.32;
            vec3 jitter = vec3(hash3(g1 + 0.1), hash3(g1 + 0.2), hash3(g1 + 0.3));
            // Only this cell is evaluated. Keep even the widest AA kernel
            // inside it, with a centre independent of the pixel footprint.
            vec3 c1 = mix(vec3(maxWidth), vec3(1.0 - maxWidth), jitter);
            float d = length(f1 - c1);
            float size = 0.07 + 0.09 * hash3(g1 + 0.7);
            float width = min(maxWidth, size + 75.0 * pixel);
            float intensity = (1.0 - smoothstep(0.0, width, d)) * pow(size / width, 2.0);
            float bright = 0.6 + 2.2 * hash3(g1 + 0.5);
            float tw = 0.87 + 0.13 * sin(time * (1.5 + 3.0 * hash3(g1 + 0.9)) + h1 * 62.8);
            float tintSel = hash3(g1 + 1.3);
            vec3 tint = tintSel < 0.33 ? vec3(0.72, 0.82, 1.0)
                      : (tintSel < 0.66 ? vec3(1.0) : vec3(1.0, 0.86, 0.68));
            starsColor += tint * intensity * bright * tw;
        }

        // Layer 2: dense faint background stars
        vec3 p2 = (V + vec3(3.7)) * 320.0;
        vec3 g2 = floor(p2);
        vec3 f2 = fract(p2);
        float h2 = hash3(g2);
        if (h2 > 0.978) {
            const float maxWidth = 0.34;
            vec3 jitter = vec3(hash3(g2 + 0.1), hash3(g2 + 0.2), hash3(g2 + 0.3));
            vec3 c2 = mix(vec3(maxWidth), vec3(1.0 - maxWidth), jitter);
            float d = length(f2 - c2);
            float width = min(maxWidth, 0.07 + 160.0 * pixel);
            float intensity = (1.0 - smoothstep(0.0, width, d)) * pow(0.07 / width, 2.0);
            starsColor += vec3(0.75, 0.82, 1.0) * intensity * (0.15 + 0.35 * hash3(g2 + 0.4));
        }

        starsColor *= night * horizonFade;
        starsColor *= 1.0 - 0.55 * pow(moonGlow, 30.0); // washed out near the moon
    }

    // 5. Draw Sun disc â€” white-yellow high in the sky, deep orange near the horizon
    float sunAA = max(0.00006, 0.024 * pixel);
    float sunDisc = smoothstep(0.99955 - sunAA, 0.99955 + sunAA, sunGlow);
    float sunLow = 1.0 - smoothstep(0.0, 0.35, sunHeight);
    vec3 sunColor = mix(vec3(1.0, 0.96, 0.72), vec3(1.0, 0.45, 0.12), sunLow * sunLow) * 2.6;
    vec3 sunGlowColor = mix(vec3(1.0, 0.55, 0.18), vec3(1.0, 0.30, 0.06), sunLow) * pow(sunGlow, 140.0) * 0.72;
    sunGlowColor += vec3(1.0, 0.48, 0.12) * pow(sunGlow, 14.0) * (0.12 + sunset * 0.35);
    vec3 sunComposite = (sunColor * sunDisc + sunGlowColor * (1.0 - sunDisc)) * smoothstep(-0.04, 0.08, sunHeight);

    // 6. Moon: HDR disc with procedural maria/craters + tight halo (cinematic night)
    vec3 moonComposite = vec3(0.0);
    if (moonDir.y > 0.02) {
        vec3 moonHalo = vec3(0.35, 0.45, 0.70) * pow(moonGlow, 600.0) * 0.35
                      + vec3(0.10, 0.14, 0.28) * pow(moonGlow, 48.0) * 0.05;
        vec3 moonDiscColor = vec3(0.0);
        float moonAA = max(0.00004, 0.018 * pixel);
        if (moonGlow > 0.99974 - moonAA) {
            float moonDisc = smoothstep(0.99974 - moonAA, 0.99974 + moonAA, moonGlow);
            vec3 moonUpRef = abs(moonDir.y) > 0.99 ? vec3(1.0, 0.0, 0.0) : vec3(0.0, 1.0, 0.0);
            vec3 mRight = normalize(cross(moonDir, moonUpRef));
            vec3 mUp = normalize(cross(mRight, moonDir));
            vec2 mUV = vec2(dot(V, mRight), dot(V, mUp)) / 0.019; // ~[-1,1] across the disc
            float maria = fbm(mUV * 2.5 + vec2(41.0, 17.0));
            float craters = fbm(mUV * 6.0 + vec2(13.7, 5.2));
            vec3 moonAlbedo = vec3(0.86, 0.90, 0.98);
            moonAlbedo *= 0.72 + 0.28 * smoothstep(0.30, 0.62, maria);   // large dark seas
            moonAlbedo *= 0.80 + 0.20 * smoothstep(0.35, 0.65, craters); // fine detail
            moonAlbedo *= 1.0 - 0.25 * smoothstep(0.55, 1.0, dot(mUV, mUV)); // limb darkening
            moonDiscColor = moonAlbedo * 3.0 * moonDisc;
        }
        moonComposite = (moonDiscColor + moonHalo) * smoothstep(0.02, 0.28, moonDir.y);
    }

    // Celestial bodies are part of the sky so clouds can occlude them.
    vec3 background = skyColor + starsColor + sunComposite + moonComposite;
    vec3 baseSky = background;
    float sunTransmission = 1.0;

    // Trace a moving layer of stepped cumulus in world space. Neighbours
    // share a base and build upward toward the dense centre of each bank.
    vec2 gridOrigin = cloudGrid(cameraPos.xz);
    float enter = 0.0;
    float leave = cloudRange;
    float invY = abs(V.y) > 1e-8 ? 1.0 / V.y : 0.0;
    if (invY != 0.0) {
        float a = (cloudLayerBottom - cameraPos.y) * invY;
        float b = (cloudLayerTop - cameraPos.y) * invY;
        enter = max(enter, min(a, b));
        leave = min(leave, max(a, b));
    } else if (cameraPos.y < cloudLayerBottom || cameraPos.y > cloudLayerTop) {
        leave = 0.0;
    }

    if (enter < leave) {
        float threshold = bankThreshold();
        vec2 start = gridOrigin + V.xz * (enter / cloudCell);
        vec2 cell = floor(start);
        vec2 stepDir = sign(V.xz);
        vec2 stride = cloudCell / max(abs(V.xz), vec2(1e-8));
        vec2 edge = mix(fract(start), 1.0 - fract(start), greaterThan(V.xz, vec2(0.0)));
        vec2 next = mix(vec2(1e20), enter + edge * stride, notEqual(stepDir, vec2(0.0)));
        vec3 entryNormal = vec3(0.0, -sign(V.y), 0.0);
        // At most ceil(sqrt(2)*1280/40) crossings plus the starting cell
        // and one extra boundary for a corner tie.
        for (int i = 0; i < 48; ++i) {
            float end = min(leave, min(next.x, next.y));
            float density = bankDensity(cell + 0.5);
            float excess = density - threshold;
            if (end > enter && excess > 0.0) {
                // Shape uses density alone so weather dissolves banks in
                // place instead of snapping their roofs between steps.
                float core = smoothstep(0.51, 0.92, density);
                float bottom = 272.0 - 4.0 * floor(core * 4.0);
                float top = bottom + 12.0 + 8.0 * floor(core * 9.0);
                float hit = enter;
                float exitT = end;
                vec3 normal = entryNormal;
                if (invY != 0.0) {
                    float tBottom = (bottom - cameraPos.y) * invY;
                    float tTop = (top - cameraPos.y) * invY;
                    float slabEnter = min(tBottom, tTop);
                    if (slabEnter > hit) {
                        hit = slabEnter;
                        normal = vec3(0.0, -sign(V.y), 0.0);
                    }
                    exitT = min(exitT, max(tBottom, tTop));
                } else if (cameraPos.y < bottom || cameraPos.y > top) {
                    exitT = hit;
                }
                // A corner touch or a vertical graze has no optical path.
                if (exitT > hit) {
                    float lit = max(dot(normal, sunDir), 0.0);
                    float thin = 1.0 - core;
                    vec3 fill = cloudFill(frame.skyParams.yzw);
                    vec3 beam = vec3(0.60, 0.55, 0.44) * day
                              + vec3(1.05, 0.54, 0.24) * sunset;
                    float lining = thin * (0.25 + pow(sunGlow, 10.0));
                    float altitude = clamp((cameraPos.y + V.y * hit - bottom) / (top - bottom), 0.0, 1.0);
                    vec3 cloud = fill * (0.65 + 0.28 * thin + 0.32 * altitude)
                               + beam * (lit + 0.18 * thin + 0.80 * lining)
                               + vec3(0.06, 0.08, 0.13) * night * max(dot(normal, moonDir), 0.0);
                    float alpha = (0.74 + 0.25 * core) * cloudFade(hit) * smoothstep(0.0, 0.055, excess);
                    float nearFace = smoothstep(0.0, 8.0, hit);
                    float path = exitT - hit;
                    alpha *= smoothstep(0.0, mix(8.0, 4.0, nearFace), path);
                    if (hit < 8.0)
                        cloud = mix(fill, cloud, nearFace);
                    baseSky += sunTransmission * alpha * (cloud - background);
                    sunTransmission *= 1.0 - alpha;
                    if (sunTransmission < 0.08) break;
                }
            }
            if (end >= leave) break;
            enter = end;
            // On a tie step into the diagonal cell, not a side cell
            // intersected only at the corner. Use X as the normal tie-break.
            bool crossX = next.x <= next.y;
            bool crossZ = next.y <= next.x;
            if (crossX) {
                next.x += stride.x;
                cell.x += stepDir.x;
                entryNormal = vec3(-stepDir.x, 0.0, 0.0);
            }
            if (crossZ) {
                next.y += stride.y;
                cell.y += stepDir.y;
                if (!crossX)
                    entryNormal = vec3(0.0, 0.0, -stepDir.y);
            }
        }
    }

    float raySource = sunDisc * 2.0;
    raySource += pow(sunGlow, 72.0) * 0.72;
    raySource += pow(sunGlow, 16.0) * sunset * 0.20;
    float rayVisibility = smoothstep(-0.10, 0.04, sunHeight);

    FragColor = vec4(baseSky, kSurfaceNone);
    GodRaysSource = vec4(vec3(1.0, 0.62, 0.28) * raySource * rayVisibility * sunTransmission, 1.0);
}
