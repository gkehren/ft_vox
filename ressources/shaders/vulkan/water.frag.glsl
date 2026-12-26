#version 450
#extension GL_GOOGLE_include_directive : require

layout(early_fragment_tests) in;

layout(location = 0) in vec3 vFragPos;
layout(location = 5) flat in vec3 vGeoNormal;
layout(location = 6) in float vSkyLight;
layout(location = 7) in vec3 vBlockLightRGB;

#include "frame_ubo.inc.glsl"
#include "sky_radiance.inc.glsl"
#include "csm.inc.glsl"
#include "depth.inc.glsl"
#include "water_optics.inc.glsl"
#include "atmosphere_fog.inc.glsl"

// Opaque scene history (color) + depth history (real depth, not color)
layout(set = 2, binding = 0) uniform sampler2D sceneColor;
layout(set = 2, binding = 1) uniform sampler2D sceneDepth;

// invScreenSize.xy — matches framebuffer / gl_FragCoord (no manual Y flip)
layout(push_constant) uniform PC {
    vec2 invScreen;
    vec2 pad;
} pc;

layout(location = 0) out vec4 outColor;

// ---------------------------------------------------------------------------
// Fragment-only wave field (world-anchored, mesh-independent).
//
// The vertex stage no longer displaces water or perturbs normals: greedy
// rectangles only share geometry along their edges, so vertex animation made
// different-sized rectangles deform as different waves with visible seams.
// Everything below is evaluated from the interpolated WORLD position, so two
// adjacent rectangles produce exactly the same surface state at the same
// world location. The swell and value-noise derivatives are analytic.
// Amplitudes fade with the pixel footprint derived from the projection,
// resolution and ray incidence (see main), which removes horizon shimmer
// without touching the mesh.
// ---------------------------------------------------------------------------

// Sum of the two smooth directional sines + analytic XZ gradient.
void swellField(vec2 p, float t, float amp, out float h, out vec2 grad)
{
    // Long gentle swell (~14 m wavelength)
    vec2 d1 = prevailing;
    float f1 = 0.45;
    float p1 = dot(p, d1) * f1 - t * 0.55;
    // Cross swell (~5 m wavelength)
    vec2 d2 = vec2(-0.514, 0.858);
    float f2 = 1.25;
    float p2 = dot(p, d2) * f2 + t * -0.42;

    // Change the relative energy of two fixed wave trains. Rotating
    // their phase axes with regional humidity would swim at large XZ.
    float crossWeight = 0.38 + 0.25 * dot(weatherDirection() - prevailing, d2);
    h = mix(sin(p1), sin(p2), crossWeight);
    grad = mix(d1 * (f1 * cos(p1)), d2 * (f2 * cos(p2)), crossWeight) * 2.4;
    h *= amp;
    grad *= amp;
}

// Cubic interpolation and its derivative share the same four corners.
// Return height and both slopes, with no quad or mesh derivatives.
vec3 waveNoise(vec2 q)
{
    vec2 i = floor(q), f = fract(q);
    vec2 u = f * f * (3.0 - 2.0 * f);
    vec2 du = 6.0 * f * (1.0 - f);
    float a = whash(i), b = whash(i + vec2(1, 0));
    float c = whash(i + vec2(0, 1)), d = whash(i + vec2(1, 1));
    float lo = mix(a, b, u.x), hi = mix(c, d, u.x);
    return vec3(mix(lo, hi, u.y), du * vec2(mix(b-a, d-c, u.y), hi-lo));
}

float octaveFade(float featureSize, float foot)
{
    return clamp(featureSize / (foot * 2.0), 0.0, 1.0);
}

// Complete wave state at a world XZ position: height (for foam modulation)
// and the surface normal. waveStr 0 -> strictly geometric normal.
//
vec3 waveSurface(vec2 p, float t, float waveStr, float foot, vec2 flow, float sea, out float h)
{
    // Long analytic swell (sines, exact derivatives)
    float swellH;
    vec2 swellG;
    swellField(p, t, waveStr * (0.9 + 0.45 * sea), swellH, swellG);
    // Signed travelling components keep phase bounded at changing flow
    // directions. Never multiply a varying flow vector by absolute time.
    vec2 phase = p * 2.4 - sign(flow) * t * 2.8;
    vec2 strength = abs(flow) * waveStr * octaveFade(2.6, foot);
    swellH += dot(sin(phase), strength);
    swellG += 2.4 * cos(phase) * strength;
    h = swellH;

    // Detail field: the old three-octave heightfield, now fragment-side.
    const float freqs[3] = float[](0.30, 0.85, 2.10);
    const float amps[3] = float[](0.55, 0.30, 0.15);
    const vec2 drifts[3] = vec2[](vec2(t * 0.10, t * 0.06),
                                  vec2(-t * 0.13, t * 0.11),
                                  vec2(t * 0.20, -t * 0.17));
    float noiseAmp = waveStr * 1.6;
    vec2 grad = swellG;
    for (int i = 0; i < 3; ++i)
    {
        float fade = octaveFade(1.0 / freqs[i], foot);
        if (fade < 0.001 || noiseAmp < 0.0001) continue;
        vec2 q = p * freqs[i] + drifts[i];
        vec3 detail = waveNoise(q);
        float amplitude = amps[i] * noiseAmp * fade;
        grad += detail.yz * (freqs[i] * amplitude);
        h += (detail.x - 0.5) * amplitude;
    }

    return normalize(vec3(-grad.x, 1.0, -grad.y));
}

// ---------------------------------------------------------------------------
float rawOpaqueDepth(vec2 uv)
{
    ivec2 size = textureSize(sceneDepth, 0);
    return texelFetch(sceneDepth, clamp(ivec2(uv * vec2(size)), ivec2(0), size - 1), 0).r;
}


// Clamp-to-edge, level zero, same four texels as the color sampler.
bool colorFootprintSafe(vec2 uv, float surface, float expected, float tolerance, bool reflection, inout uint rejected)
{
    ivec2 size = textureSize(sceneDepth, 0);
    ivec2 base = ivec2(floor(uv * vec2(size) - 0.5));
    for (int y = 0; y < 2; ++y)
        for (int x = 0; x < 2; ++x)
        {
            ivec2 pixel = clamp(base + ivec2(x, y), ivec2(0), size - 1);
            float raw = texelFetch(sceneDepth, pixel, 0).r;
            uint reason = 0u;
            if (isSkyDepth(raw)) reason = 1u;
            else
            {
                float d = viewDepth(raw, frame.projection);
                if (d <= surface + 0.02) reason = 2u;
                else if (abs(d - expected) >= tolerance) reason = 4u;
                else if (reflection)
                {
                    vec3 hit = viewPosAt((vec2(pixel) + 0.5) / vec2(size), d, frame.projection);
                    if (frame.viewPos.y + (transpose(mat3(frame.view)) * hit).y < vFragPos.y)
                        reason = 4u;
                }
            }
            if (reason != 0u)
            {
                rejected |= reason;
                return false;
            }
        }
    return true;
}

bool projectWaterRay(vec4 clip, out vec2 uv)
{
    if (clip.w <= 0.0) return false;
    vec3 ndc = clip.xyz / clip.w;
    // Production uses a negative-height Vulkan viewport.
    uv = ndcToFramebuffer(ndc.xy);
    vec2 margin = pc.invScreen * 1.5;
    return ndc.z > 0.0 && ndc.z < 1.0 &&
           all(greaterThan(uv, margin)) && all(lessThan(uv, 1.0 - margin));
}

// Screen-space reflection with validated hit + roughness-scaled neighbor blur.
// `surfaceDepth` locates the shading point along the view ray; the origin is
// offset along the GEOMETRIC normal (stable gating surface) while the ray
// follows the wave normal (optical direction). Returns the reflected color
// and its 0..1 confidence so failures can fade to the sky fallback without
// black bands or hard switches.
vec3 sceneReflection(vec3 R, float surfaceDepth, float roughness, vec3 fallback, out float confidence, out uint rejected, out bool roughTapRejected)
{
    confidence = 0.0;
    rejected = 0u;
    roughTapRejected = false;
    int steps = int(frame.waterQuality.x);
    // A top surface cannot reflect the submerged floor. Below-horizon rays
    // retain the unmodified direction and use the horizon fallback.
    if (orthographic(frame.projection) || steps == 0 || R.y <= 0.0) return fallback;
    vec3 origin = (frame.view * vec4(vFragPos + vGeoNormal * 0.08, 1.0)).xyz;
    vec3 direction = mat3(frame.view) * R;
    // Coarse pass in homogeneous coordinates. Project the line once.
    // Standard LESS depth lets us bracket a crossing without reconstructing
    // view depth at every step. Refine only the first crossing: looking
    // through a rejected silhouette can reflect an unrelated surface.
    vec4 start = frame.projection * vec4(origin, 1.0);
    vec4 slope = frame.projection * vec4(direction, 0.0);
    float previousT = 0.0;
    float range = frame.waterQuality.y;
    float thickness = frame.waterQuality.z;
    for (int i = 1; i <= steps; ++i)
    {
        float f = float(i) / float(steps);
        float t = 0.12 + range * f * f;
        vec4 ray = start + slope * t;
        vec2 uv;
        if (!projectWaterRay(ray, uv)) break;
        float raw = rawOpaqueDepth(uv);
        if (isSkyDepth(raw))
        {
            // Nothing was hit here, but geometry may follow the gap (issue
            // #571). The dense march halves its samples while it sees sky.
            if (steps > 16) ++i;
            previousT = t;
            continue;
        }
        if (ray.z >= raw * ray.w)
        {
            float lo = previousT, hi = t;
            for (int j = 0; j < 5; ++j)
            {
                float mid = (lo + hi) * 0.5;
                vec4 probe = start + slope * mid;
                vec2 probeUV;
                if (!projectWaterRay(probe, probeUV)) return fallback;
                if (probe.z >= rawOpaqueDepth(probeUV) * probe.w) hi = mid; else lo = mid;
            }
            ray = start + slope * hi;
            if (!projectWaterRay(ray, uv)) return fallback;
            float hitRaw = rawOpaqueDepth(uv);
            if (isSkyDepth(hitRaw)) return fallback;
            float hitDepth = viewDepth(hitRaw, frame.projection);
            float delta = ray.w - hitDepth;
            if (delta >= 0.0 && delta < thickness)
            {
                vec2 edge = min(uv, 1.0 - uv);
                float conf = smoothstep(0.0, 0.08, min(edge.x, edge.y));
                conf *= 1.0 - smoothstep(range * 0.5, range, hi);
                conf *= 1.0 - smoothstep(thickness * 0.5, thickness, delta);
                conf *= smoothstep(0.15, 0.6, hi);
                conf *= smoothstep(0.0, 0.1, R.y);
                // Silhouette guard: the bilinear neighborhood of the hit must
                // be background-continuous. A neighbor pulled in front of the
                // hit (object edge crossing the reflection) smears the
                // reflected content — reject the hit.
                float tolerance = clamp(thickness, 0.1, 0.5);
                if (!colorFootprintSafe(uv, surfaceDepth, hitDepth, tolerance, true, rejected)) return fallback;

                // Roughness-scaled 2/4-tap blur: only depth-validated neighbors
                // join the average, so the blur never leaks foreground content.
                // Reject the bed even when the complete color footprint
                // passes the view-depth thickness test near the horizon.
                vec3 hit = viewPosAt(uv, hitDepth, frame.projection);
                float above = frame.viewPos.y + (transpose(mat3(frame.view)) * hit).y - vFragPos.y;
                conf *= smoothstep(0.0, 0.12, above);
                if (conf <= 0.0) return fallback;
                vec3 result = textureLod(sceneColor, uv, 0.0).rgb;
                float weight = 1.0;
                // Project the reflection cone at its hit distance. Give elongated
                // grazing reflections a soft footprint at the display resolution.
                float cone = roughness * roughness * hi / max(hitDepth, 0.1);
                float radiusTexels = clamp(1.0 + cone * abs(frame.projection[1][1]) /
                                           (2.0 * pc.invScreen.y), 1.0, 8.0);
                vec2 radius = radiusTexels * pc.invScreen;
                vec2 dirs[4] = vec2[](vec2(0.707, 0.707), vec2(-0.707, -0.707),
                                      vec2(0.707, -0.707), vec2(-0.707, 0.707));
                for (int k = 0; k < (steps > 16 ? 4 : 2); ++k)
                {
                    vec2 tuv = clamp(uv + dirs[k] * radius, vec2(0.0), vec2(1.0));
                    if (!colorFootprintSafe(tuv, surfaceDepth, hitDepth, tolerance, true, rejected))
                    {
                        roughTapRejected = true;
                        continue;
                    }
                    result += textureLod(sceneColor, tuv, 0.0).rgb;
                    weight += 1.0;
                }
                // Missing rough taps indicate a disocclusion.
                conf *= mix(0.65, 1.0, weight / (steps > 16 ? 5.0 : 3.0));
                confidence = conf;
                return mix(fallback, result / weight, conf);
            }
            return fallback;
        }
        previousT = t;
    }
    return fallback;
}

// GGX specular lobe with Schlick Fresnel (F0 = water 0.02): ONE roughness-
// controlled lobe per celestial body replaces the old pair of pow() lobes,
// so the highlight width follows the new roughness setting and distance
// filtering instead of two fixed exponents.
float specLobe(vec3 N, vec3 V, vec3 L, float rough)
{
    vec3 h = V + L;
    float h2 = dot(h, h);
    if (h2 < 1e-8) return 0.0; // V ≈ -L: undefined half vector
    vec3 H = h * inversesqrt(h2);
    // Bound the GGX alpha, not the denominator: flooring pi*d² makes the
    // peak intensity NON-monotone at low roughness (the floor dominates the
    // glossy end of the slider and the highlight would first grow with
    // roughness). d >= a2 always, so with a2 >= 2.5e-6 the division stays
    // well inside fp32 range and D_peak = 1/(pi·a2) decays monotonically.
    float a = max(rough * rough, 1e-4);
    float a2 = a * a;
    float ndh = clamp(dot(N, H), 0.0, 1.0);
    float d = ndh * ndh * (a2 - 1.0) + 1.0;
    float D = a2 / (3.14159265 * d * d);
    float f = 0.02 + 0.98 * pow(1.0 - clamp(dot(V, H), 0.0, 1.0), 5.0);
    return D * f;
}

void main()
{
    float time = frame.skyParams.x;
    float waveStr = frame.waterParams.x;
    float refractionStr = frame.waterParams.y;
    float specularStr = frame.waterParams.z;
    float foamStr = frame.waterParams.w;
    float roughness = frame.waterSurfaceParams.x;
    float debugView = frame.waterSurfaceParams.y;
    float dayFactor = frame.skyParams.y;
    float sunsetFactor = frame.skyParams.z;
    float nightFactor = frame.skyParams.w;

    // Geometric face normal, flat from the vertex stage. Gating (top-face
    // classification, SSR origin, CSM receiver bias) must key on this, not on
    // the wave-perturbed shading normal: the shading normal oscillates with
    // wave strength and phase, which would spatially/temporally toggle SSR
    // and shadow reception on true horizontal faces.
    vec3 geoN = normalize(vGeoNormal);
    vec3 V = towardEye(vFragPos, frame.viewPos.xyz, frame.view, frame.projection);
    bool overview = orthographic(frame.projection);
    float dist = overview ? 0.0 : length(vFragPos - frame.viewPos.xyz);

    // Fragment-level wave normals on top faces only (sides stay voxel-flat).
    // The pixel-footprint fade removes the fine octaves before they can alias
    // and the far field flattens toward the geometric normal — continuity
    // across greedy rectangles and a quiet horizon instead of more SSR steps.
    float topMask = smoothstep(0.7, 0.95, geoN.y);
    // World-space footprint of one output pixel on the surface, from the
    // actual projection and resolution (NOT a hardcoded angular size, and NOT
    // dFdx of the world position: that one is constant per primitive and
    // quantizes the fade per greedy triangle — visible as flat-shaded tiles
    // from a submerged camera). Footprint ≈ pixel size at this depth divided
    // by the ray's incidence on the plane (grazing stretch).
    float surfaceDepth = -(frame.view * vec4(vFragPos, 1.0)).z;
    float pixelX = 2.0 * clipW(surfaceDepth, frame.projection) * pc.invScreen.x / abs(frame.projection[0][0]);
    float pixelY = 2.0 * clipW(surfaceDepth, frame.projection) * pc.invScreen.y / abs(frame.projection[1][1]);
    float foot = max(pixelX, pixelY) / max(abs(dot(V, geoN)), 0.06);
    // Underside: a top face whose observer is below it (submerged camera).
    // Refraction and SSR are above-water constructs — from below they sample
    // sky/floor silhouette boundaries in the history and paint reflected
    // patchwork over the surface. The underside renders the transmitted
    // boundary background (analytic sky / opaque history) without medium, and
    // the camera->surface transport belongs to the underwater composite.
    bool underside = dot(geoN, V) < 0.0;
    vec3 N = geoN;
    float skyReach = smoothstep(0.05, 0.45, vSkyLight);
    vec4 region = waterRegion(vFragPos.xz);
    WaterMedium medium = mediumAt(region, skyReach);
    region *= skyReach;
    float current = min(length(region.xy), 1.0);
    float sea = max(region.z, 0.0), lake = max(-region.z, 0.0);
    float marsh = max(-region.w, 0.0);
    waveStr *= 1.0 + 0.36 * sea - 0.53 * lake - 0.56 * marsh + 0.18 * current;
    roughness = clamp(roughness + 0.05 * sea - 0.035 * lake + 0.08 * current + 0.025 * marsh, 0.04, 0.35);
    foamStr *= (1.0 + current + 0.35 * sea - 0.5 * lake - 0.6 * marsh) * skyReach;
    float waveH = 0.0;
    if (topMask > 0.001 && waveStr > 0.0001)
    {
        // Sheltered pools have shorter highlights and less wind-driven
        // distortion than open water. Keep the wave-strength control active.
        float shelter = mix(0.45, 1.0, smoothstep(0.0, 0.5, vSkyLight));
        N = waveSurface(vFragPos.xz, time, waveStr * shelter * weatherStrength(), foot, region.xy, sea, waveH);
        // Overview filtering uses the projected footprint. Fade the base
        // swell as it approaches its shortest wavelength (2*pi/1.25).
        float farFlatten = overview ? smoothstep(1.25, 2.5, foot)
                                    : 0.85 * smoothstep(40.0, 200.0, dist);
        N = normalize(mix(N, geoN, farFlatten));
        if (overview) waveH *= 1.0 - farFlatten;
    }

    // Fresnel against a normal that faces the observer. UNDERSIDE MUST FLIP
    // UNCONDITIONALLY: the per-pixel dot test flips between +N and -N wherever
    // a small wave tilt overcomes the grazing view elevation, which shatters
    // the surface Fresnel into hard-edged regions (plainly visible from a
    // submerged camera looking along the surface).
    // A steep shading wave cannot flip the geometric interface.
    vec3 Nf = underside ? -N : N;
    Nf = normalize(Nf - min(dot(Nf, V), 0.0) * V);
    float F0 = 0.02;
    float fres = F0 + (1.0 - F0) * pow(1.0 - clamp(dot(Nf, V), 0.0, 1.0), 5.0);

    // ---------------------------------------------------------------------------
    // Camera-space refraction + true optical path.
    // ---------------------------------------------------------------------------
    vec2 margin = pc.invScreen * 0.5;
    vec2 screenUV = gl_FragCoord.xy * pc.invScreen;
    vec3 surfaceView = viewPosAt(screenUV, surfaceDepth, frame.projection);

    // Only the wave slope displaces the background. The flat plane's
    // view-space normal would shift the whole seabed and bend it back at
    // the edge of the viewport. Project a bounded lateral displacement
    // with the same pixel scale on both axes (negative-height viewport).
    float rawOpaque = texelFetch(sceneDepth, ivec2(gl_FragCoord.xy), 0).r;
    float linOpaque = viewDepth(rawOpaque, frame.projection);
    float columnGate = clamp(linOpaque - surfaceDepth, 0.0, 64.0);
    vec3 slope = mat3(frame.view) * (N - geoN);
    vec2 projectionScale = vec2(frame.projection[0][0], -frame.projection[1][1]);
    float travel = min(columnGate, 8.0) / max(clipW(linOpaque, frame.projection), 0.001);
    vec2 distort = underside ? vec2(0.0) : slope.xy * projectionScale * (refractionStr * 4.0 * travel);
    vec2 room = max(min(screenUV, 1.0 - screenUV) - margin, vec2(0.0));
    distort *= smoothstep(vec2(0.0), max(3.0 * abs(distort), 2.0 * pc.invScreen), room);
    vec2 refrUV = screenUV;
    bool filtered = false;
    uint refractionRejected = 0u;
    bool canDistort = any(notEqual(distort, vec2(0.0))) && !isSkyDepth(rawOpaque);
    // Reject foreground and disocclusion jumps. A bounded backoff preserves shorelines.
    for (int i = 0; canDistort && i < 4; ++i)
    {
        vec2 candidate = clamp(screenUV + distort, margin, 1.0 - margin);
        if (colorFootprintSafe(candidate, surfaceDepth, linOpaque, clamp(columnGate * 0.25, 0.1, 0.5), false, refractionRejected))
        {
            refrUV = candidate;
            filtered = true;
            break;
        }
        distort *= 0.5;
    }

    // Optical length = distance between the water surface and the ACCEPTED
    // background sample (both reconstructed in camera space) — not a screen-
    // axis depth difference. Pixels with no geometry behind them (sky through
    // the history) get the shared sky column cap so the deep-water body stays
    // stable instead of dividing by garbage.
    float bgRaw = filtered ? rawOpaqueDepth(refrUV) : rawOpaque;
    bool bgSky = isSkyDepth(bgRaw);
    float column;
    float depthBelow;
    vec3 backgroundView = vec3(0.0), backgroundWorld = vec3(0.0);
    vec3 scene = filtered ? textureLod(sceneColor, refrUV, 0.0).rgb
                          : texelFetch(sceneColor, ivec2(gl_FragCoord.xy), 0).rgb;
    vec3 sampledScene = scene;
    if (underside)
    {
        // Seen from below, the boundary background must NOT come from the
        // opaque history: the sky renders AFTER this pass (and can never fill
        // these pixels anymore, since we now write depth), and the medium
        // between the camera and the boundary is the underwater composite's
        // job. Transmit the analytic sky without extra in-water attenuation —
        // otherwise the boundary gets a fake 28 m teal and the composite
        // counts the medium twice. Opaque history content along an up-ray
        // (shore walls above the waterline) is likewise pure boundary.
        column = 0.0;
        depthBelow = WATER_SKY_COLUMN; // no contact foam on the underside
        if (bgSky)
            // -V = camera -> surface -> outside. V points at the camera
            // (downward here); sampling the sky with V would read the
            // sub-horizon half of the gradient for every pixel.
            scene = environmentRadiance(vFragPos, normalize(-V));
    }
    else if (bgSky)
    {
        // Beyond the resident seabed (including surface-only LOD), the
        // opaque clear color is daylight blue even at midnight.
        scene = vec3(0.0);
        column = WATER_SKY_COLUMN;
        depthBelow = WATER_SKY_COLUMN;
    }
    else
    {
        float backgroundDepth = filtered ? viewDepth(bgRaw, frame.projection) : linOpaque;
        backgroundView = viewPosAt(refrUV, backgroundDepth, frame.projection);
        column = clamp(length(backgroundView - surfaceView), 0.0, 64.0);
        // Vertical surface->floor separation (world space) drives the shoreline
        // foam band; the optical path above drives absorption only.
        backgroundWorld = frame.viewPos.xyz + transpose(mat3(frame.view)) * backgroundView;
        depthBelow = vFragPos.y - backgroundWorld.y;
    }
    float directVisibility = 1.0;
    if (topMask > 0.001 && abs(frame.waterQuality.w) > 0.5 && skyReach > 0.0)
        directVisibility -= sampleDirectionalShadow(vFragPos, geoN,
                            normalize(frame.lightDirection.xyz), surfaceDepth);
    directVisibility *= skyReach * cloudSunlight(vFragPos);
    vec3 localLight = max(vBlockLightRGB, vec3(0.0));
    localLight *= max(localLight.r, max(localLight.g, localLight.b)) * frame.lightingParams.x;

    // Beer-Lambert absorption: red dies first -> teal body (shared constants)
    float surfaceTag = bgSky ? kSurfaceNone : fetchSurfaceTag(sceneColor, refrUV);
    float tier = frame.waterQuality.w;
    vec3 caustics = vec3(0.0);
    if (tier > 1.5 && topMask > 0.95 && !underside && surfaceTag == kSurfaceDiffuse &&
        depthBelow > 0.05 && depthBelow < 32.0 && directVisibility > 0.0 && frame.sunDir.y > 0.02)
    {
        ivec2 size = textureSize(sceneDepth, 0);
        ivec2 pixel = clamp(ivec2(refrUV * vec2(size)), ivec2(0), size - 1);
        vec3 floorView = depthTexelViewPosition(pixel, size, bgRaw);
        vec3 floorWorld = frame.viewPos.xyz + transpose(mat3(frame.view)) * floorView;
        float floorDepth = vFragPos.y - floorWorld.y;
        float up = floorFacing(sceneDepth, pixel, bgRaw);
        float reach = unpackSurfaceFactor(texelFetch(sceneColor, pixel, 0).a);
        if (floorDepth > 0.05 && floorDepth < 32.0 && up * reach > 0.0)
            caustics = sunCaustics(floorWorld, floorDepth, time, tier, up * reach * directVisibility);
    }
    float scatterLight = waterScatterAmbient(dayFactor, sunsetFactor, directVisibility);
    scatterLight = mix(0.03, scatterLight, skyReach * vSkyLight);
    vec3 waterBody = waterColumnRadiance(scene, caustics, column, surfaceTag, medium,
                                         vec3(scatterLight) + localLight * 0.2);

    // Distant meshes only retain the top of each water column. Fade the
    // floor into the same deep-water scatter before that chunk boundary.
    // Use horizontal range so climbing vertically preserves the near bed.
    if (!underside && topMask > 0.95)
    {
        float range = max(frame.waterSurfaceParams.w, 1.0);
        float floorRange = length((vFragPos - frame.viewPos.xyz).xz) + column * length(V.xz);
        float offshore = orthographic(frame.projection) ? 0.0 : bgSky ? 1.0 : smoothstep(0.50 * range, 0.86 * range, floorRange);
        float moonFill = 0.075 * nightFactor * skyReach * vSkyLight;
        waterBody = mix(waterBody, medium.tint * (scatterLight + moonFill), offshore);
    }

    // Fresnel + analytic sky reflection
    vec3 R = reflect(-V, Nf);
    vec3 refl = environmentRadiance(vFragPos, R);
    // SSR misses must not reveal a blue outdoor sky inside a sealed cave.
    // A dim local diffuse fallback is not a mirror of offscreen geometry.
    vec3 caveReflection = vec3(0.006, 0.008, 0.012) + localLight * 0.014;
    // Diffuse skylight leaking around a bend is not a view of the sky.
    // Reserve the bright mirror fallback for exposed water.
    float skyView = smoothstep(0.15, 0.96, vSkyLight);
    refl = mix(caveReflection, refl, skyView);

    vec3 analyticReflection = refl;
    float ssrConfidence = 0.0;
    uint reflectionRejected = 0u;
    bool roughTapRejected = false;
    if (topMask > 0.95 && !underside && frame.lightingParams.w < 0.5)
        refl = sceneReflection(R, surfaceDepth, roughness, refl, ssrConfidence, reflectionRejected, roughTapRejected);
    vec3 color = mix(waterBody, refl, fres);

    // Sun glitter: one roughness-controlled GGX lobe (distance-filtered
    // roughness keeps the far-field highlight from breaking up per pixel).
    float broaden = overview ? smoothstep(0.25, 2.5, foot) : smoothstep(40.0, 260.0, dist);
    // Fold unresolved normal variance into GGX width. Bound it at
    // primitive edges and keep resolved, calm reflections unchanged.
    vec3 nx = dFdx(Nf), ny = dFdy(Nf);
    float variance = min(0.012, 0.25 * (dot(nx, nx) + dot(ny, ny)));
    float baseWidth = roughness + 0.30 * broaden;
    float roughEff = min(sqrt(baseWidth * baseWidth + variance), 0.6);
    float sunVis = smoothstep(-0.04, 0.08, frame.sunDir.y);
    float sunLow = 1.0 - smoothstep(0.0, 0.35, frame.sunDir.y);
    vec3 sunTint = mix(vec3(1.0, 0.96, 0.72), vec3(1.0, 0.45, 0.12), sunLow * sunLow);
    color += sunTint * specLobe(Nf, V, frame.sunDir.xyz, roughEff) * specularStr * 0.45 *
             sunVis * directVisibility;

    // Moon glitter (cool tint, night only) — same single-lobe model.
    float moonVis = smoothstep(0.02, 0.28, frame.moonDir.y);
    vec3 moonTint = vec3(0.55, 0.68, 1.0);
    color += moonTint * specLobe(Nf, V, frame.moonDir.xyz, roughEff) * specularStr * 0.28 *
             moonVis * nightFactor * directVisibility;

    // Foam: thin shoreline band from the reconstructed vertical separation
    // (contacts only), modulated lightly by the wave height. Gated on TOP
    // faces: a vertical face rising next to similar-height terrain
    // reconstructs depthBelow ≈ 0 and would otherwise foam. No whitecaps in
    // open water and no foam on the underside — the optical `column` is
    // reserved for absorption.
    float foam = 0.0;
    if (foamStr > 0.001 && topMask > 0.001 && !underside)
    {
        float coarse = wnoise(vFragPos.xz * 1.8 + vec2(time * 0.35, -time * 0.25));
        float fine = wnoise(vFragPos.xz * 3.7 - vec2(time * 0.22, time * 0.30));
        if (overview)
        {
            coarse = mix(coarse, 0.5, smoothstep(0.25, 1.0, foot * 1.8));
            fine = mix(fine, 0.5, smoothstep(0.25, 1.0, foot * 3.7));
        }
        float foamNoise = coarse * fine * 2.0;
        float shoreBand = smoothstep(-0.08, 0.0, depthBelow) * (1.0 - smoothstep(0.10, 0.90, depthBelow));
        float breath = 0.7 + 0.3 * clamp(waveH * 2.0 + 0.5, 0.0, 1.0);
        float shoreFoam = shoreBand * smoothstep(0.25, 0.70, foamNoise + shoreBand * 0.35) * breath;
        foam = clamp(shoreFoam * topMask * foamStr, 0.0, 1.0);
    }
    vec3 foamColor = vec3(0.88, 0.93, 0.96) * (0.22 + 0.78 * dayFactor);
    foamColor = mix(foamColor, vec3(1.0, 0.72, 0.50) * (0.25 + 0.75 * dayFactor), sunsetFactor * 0.45);
    foamColor *= 1.0 - nightFactor * 0.75;
    foamColor = mix(vec3(0.025) + localLight * 0.18, foamColor, skyReach);
    color = mix(color, foamColor, foam * 0.85);

    // Camera-to-surface AIR aerial perspective (shared contract, issue #159),
    // applied to the fully composed surface (refraction + column transport +
    // reflection + foam) so far water hazes toward the same horizon atmosphere
    // as the shoreline at the same world position. The Beer-Lambert column
    // above is the WATER medium and is untouched by this air term. The shared
    // contract self-gates to zero when the camera is submerged
    // (frame.lightingParams.w); the underside test is then a pure early-out —
    // underside transport belongs to the camera-underwater composite either
    // way.
    float airHaze = 0.0;
    if (!underside)
    {
        AtmosphereFog atmo = evaluateAtmosphereFog(vFragPos, skyReach);
        airHaze = atmo.amount;
        color = applyAtmosphereFog(color, atmo);
    }

    // Diagnostic views (Graphics > Water): raw surface terms rendered
    // through the normal pass pipeline.
    if (debugView > 0.5)
    {
        vec3 dbg;
        if (debugView < 1.5)
            dbg = N * 0.5 + 0.5;                          // wave normal (world)
        else if (debugView < 2.5)
            dbg = vec3(clamp(columnGate / 64.0, 0.0, 1.0),   // old Z-axis column
                       clamp(column / 64.0, 0.0, 1.0),       // new 3D optical path
                       clamp(depthBelow / 8.0, 0.0, 1.0));   // vertical separation
        else if (debugView < 3.5)
            dbg = vec3(fres);                             // Fresnel
        else if (debugView < 4.5)
            dbg = mix(vec3(1.0, 0.1, 0.1), vec3(0.1, 1.0, 0.1), ssrConfidence); // SSR confidence
        else if (debugView < 5.5)
            dbg = vec3(reflectionRejected != 0u && ssrConfidence == 0.0 &&
                       all(equal(refl, analyticReflection)), ssrConfidence > 0.0, roughTapRejected);
        else if (debugView < 6.5)
            dbg = vec3(canDistort && !filtered &&
                       all(equal(sampledScene, texelFetch(sceneColor, ivec2(gl_FragCoord.xy), 0).rgb)),
                       filtered, !canDistort);
        else if (debugView < 7.5)
        {
            uint reasons = reflectionRejected | refractionRejected;
            dbg = vec3((reasons & 1u) != 0u, (reasons & 2u) != 0u, (reasons & 4u) != 0u);
        }
        // Values above scene white allow GPU tests to identify water pixels
        // in HDR readback without classifying the surrounding opaque colors.
        else if (debugView < 8.5) dbg = vec3(region.xy * 0.5 + 0.5, current);
        else if (debugView < 9.5) dbg = vec3(current + marsh, lake + marsh, sea + max(region.w, 0.0)) * skyReach;
        else if (debugView < 10.5) dbg = vec3(foam);
        else if (debugView < 11.5) dbg = vec3(underside ? 1.0 : 0.0, skyReach, 1.0 - exp(-column * medium.rate));
        // Fixture-only HDR marker: signed current plus water coverage, no LDR/tonemap dependency.
        else dbg = vec3(8.0 + region.x, 8.0 + region.y, current);
        if (debugView >= 4.5 && debugView < 7.5) dbg += vec3(8.0, 0.0, 0.0);
        outColor = vec4(dbg, kSurfaceNone);
        return;
    }

    // Single composition: the color above already contains the refracted
    // background, absorption, reflection and foam, so the pass writes opaque
    // (blending disabled in WaterPass). Depth write keeps the nearest visible
    // water surface and lets sky/SSAO/underwater paths see the surface.
    outColor = vec4(color, packSurface(kSurfaceWater, airHaze));
}
