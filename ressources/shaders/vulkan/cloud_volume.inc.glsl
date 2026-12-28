#ifndef FT_VOX_CLOUD_VOLUME
#define FT_VOX_CLOUD_VOLUME
#include "weather.inc.glsl"

struct CloudVolume {
    vec3 radiance; // premultiplied in-scattered light
    float transmission;
};

// A single continuous sample just inside the exposed surface drives
// lighting and transmission. Internal grid planes have no optical effect.
void shadeBank(inout CloudVolume result, vec3 origin, vec3 ray, float first, float path,
               vec3 fill, vec3 beam, float rim, float lunar) {
    float sampleT = first + min(0.5 * path, 6.0);
    vec3 pos = origin + ray * sampleT;
    vec2 grid = cloudGrid(pos.xz);
    float density = bankDensity(grid);
    float core = smoothstep(bankThreshold() - 0.07, 0.91, density);
    float altitude = smoothstep(cloudLayerBottom, cloudLayerTop, pos.y);
    float thin = 1.0 - core;
    // Broad, advected variations break up the underside without
    // introducing another cell-aligned pattern.
    float billow = bankDensity(grid * 2.3 + vec2(17.3, -9.1)) - 0.5;
    vec3 light = fill * (0.74 + 0.32 * altitude + 0.10 * thin + 0.19 * billow)
               + beam * (0.16 + 0.34 * altitude + (0.10 + 0.36 * rim) * thin)
               + vec3(0.06, 0.08, 0.13) * lunar * altitude * altitude;
    float opacity = mix(0.72, 0.995, core) * smoothstep(0.0, 12.0, path)
                  * smoothstep(-0.09, 0.045, density - bankThreshold()) * cloudFade(sampleT);
    result.radiance += result.transmission * opacity * light;
    result.transmission *= 1.0 - opacity;
}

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

    // DDA determines the stepped outline only. Adjacent columns that
    // touch along the ray form one interval, even across a corner tie.
    float first = 0.0;
    float path = 0.0;
    // About four cells share the same density anchors: hash them once.
    ivec2 owner = ivec2(0);
    vec4 anchors = vec4(-1.0);
    for (int i = 0; i < 48; ++i) {
        float end = min(leave, min(next.x, next.y));
        float hit = enter;
        float exitT = enter;
        float excess = 0.0;
        if (end > enter) {
            vec2 p = bankLattice(cell + 0.5);
            ivec2 lattice = ivec2(floor(p));
            if (anchors.x < 0.0 || lattice != owner) {
                owner = lattice;
                anchors = bankAnchors(owner);
            }
            float density = bankBlend(anchors, p);
            excess = density - threshold;
            if (excess > 0.0) {
                float core = smoothstep(0.51, 0.92, density);
                const float bottom = 264.0;
                float top = bottom + 12.0 + 8.0 * floor(core * 8.0);
                if (invY != 0.0) {
                    float tBottom = (bottom - origin.y) * invY;
                    float tTop = (top - origin.y) * invY;
                    hit = max(hit, min(tBottom, tTop));
                    exitT = min(end, max(tBottom, tTop));
                } else if (origin.y >= bottom && origin.y <= top) {
                    exitT = end;
                }
            }
        }
        // A stepped roof can briefly dip below the ray within a bank.
        // Count only the covered length, without adding a second bright
        // surface when the ray re-enters the neighbouring column.
        if (exitT > hit) {
            if (path == 0.0) first = hit;
            // Dissolve newly forming columns at the regional threshold.
            path += (exitT - hit) * smoothstep(0.0, 0.035, excess);
        }
        if (path > 0.0 && ((excess <= 0.0 && end > enter) || end >= leave || i == 47)) {
            shadeBank(result, origin, ray, first, path, fill, beam, rim, lunar);
            if (result.transmission < 0.01) break;
            path = 0.0;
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
