#ifndef FT_VOX_CLOUD_VOLUME
#define FT_VOX_CLOUD_VOLUME
#include "weather.inc.glsl"

struct CloudVolume {
    vec3 radiance; // premultiplied in-scattered light
    float transmission;
};

// The sky and scene composite use the same world-space, stepped volume.
// A finite maxDistance clips the final cell at the first scene-depth hit.
CloudVolume traceCloudVolume(vec3 origin, vec3 ray, float maxDistance) {
    CloudVolume result = CloudVolume(vec3(0.0), 1.0);
    float enter = 0.0;
    float leave = min(maxDistance, cloudRange);
    float invY = abs(ray.y) > 1e-8 ? 1.0 / ray.y : 0.0;
    if (invY != 0.0) {
        float a = (cloudLayerBottom - origin.y) * invY;
        float b = (cloudLayerTop - origin.y) * invY;
        enter = max(enter, min(a, b));
        leave = min(leave, max(a, b));
    } else if (origin.y < cloudLayerBottom || origin.y > cloudLayerTop) {
        return result;
    }
    if (enter >= leave)
        return result;

    vec3 w = frame.skyParams.yzw;
    w /= max(dot(w, vec3(1.0)), 0.001);
    vec3 fill = cloudFill(frame.skyParams.yzw);
    vec3 beam = vec3(0.60, 0.55, 0.44) * w.x + vec3(1.05, 0.54, 0.24) * w.y;
    float rim = pow(max(dot(ray, frame.sunDir.xyz), 0.0), 10.0);
    float lunar = max(dot(ray, frame.moonDir.xyz), 0.0) * w.z;
    float threshold = bankThreshold();

    vec2 start = cloudGrid(origin.xz) + ray.xz * (enter / cloudCell);
    vec2 cell = floor(start);
    vec2 stepDir = sign(ray.xz);
    vec2 stride = cloudCell / max(abs(ray.xz), vec2(1e-8));
    vec2 edge = mix(fract(start), 1.0 - fract(start), greaterThan(ray.xz, vec2(0.0)));
    vec2 next = mix(vec2(1e20), enter + edge * stride, notEqual(stepDir, vec2(0.0)));

    // The existing 48-cell bound covers the diagonal at cloudRange. A
    // corner tie advances both axes and cannot contribute a phantom wall.
    for (int i = 0; i < 48; ++i) {
        float end = min(leave, min(next.x, next.y));
        if (end > enter) {
            float density = bankDensity(cell + 0.5);
            float excess = density - threshold;
            if (excess > 0.0) {
                float core = smoothstep(0.51, 0.92, density);
                float bottom = 272.0 - 4.0 * floor(core * 4.0);
                float top = bottom + 12.0 + 8.0 * floor(core * 9.0);
                float hit = enter;
                float exitT = end;
                if (invY != 0.0) {
                    float tBottom = (bottom - origin.y) * invY;
                    float tTop = (top - origin.y) * invY;
                    hit = max(hit, min(tBottom, tTop));
                    exitT = min(exitT, max(tBottom, tTop));
                } else if (origin.y < bottom || origin.y > top) {
                    exitT = hit;
                }
                if (exitT > hit) {
                    float path = exitT - hit;
                    float center = hit + 0.5 * path;
                    // Shade the moving bank, not the DDA cell face. A shared
                    // altitude gradient replaces a fresh highlight on each wall.
                    float altitude = smoothstep(cloudLayerBottom, cloudLayerTop, origin.y + ray.y * center);
                    float thin = 1.0 - core;
                    vec3 light = fill * (0.74 + 0.32 * altitude + 0.10 * thin)
                               + beam * (0.16 + 0.34 * altitude + (0.10 + 0.36 * rim) * thin)
                               + vec3(0.06, 0.08, 0.13) * lunar * altitude * altitude;
                    // Optical depth adds across neighbouring cells; splitting
                    // one interval cannot restart its opacity at a grid face.
                    float extinction = mix(0.055, 0.11, core)
                                     * smoothstep(0.0, 0.055, excess) * cloudFade(center);
                    float through = exp2(-extinction * path);
                    result.radiance += result.transmission * (1.0 - through) * light;
                    result.transmission *= through;
                    if (result.transmission < 0.08) break;
                }
            }
        }
        if (end >= leave) break;
        enter = end;
        bool crossX = next.x <= next.y;
        bool crossZ = next.y <= next.x;
        if (crossX) {
            next.x += stride.x;
            cell.x += stepDir.x;
        }
        if (crossZ) {
            next.y += stride.y;
            cell.y += stepDir.y;
        }
    }
    return result;
}
#endif
