#include "weather.inc.glsl"
#include "csm.inc.glsl"
#include "colorspace.inc.glsl"
#include "surface_ambient.inc.glsl"
#include "surface_tags.inc.glsl"

// Full-resolution screen-space AO of this frame, computed from the depth
// prepass. Unused, and possibly undefined, while frame.moonDir.w is zero.
layout(set = 0, binding = 3) uniform sampler2D screenAo;

struct SurfaceLight {
    vec3 direction;
    vec3 tint;
    vec3 indirect;
    vec3 local;
    float incident;
    float visibility;
};

SurfaceLight evaluateSurfaceLight(vec3 position, vec3 stablePosition, vec3 face, vec3 normal, float viewDepth,
                                  float sky, vec3 voxelLight, float transmission)
{
    SurfaceLight light;
    light.direction = normalize(frame.lightDirection.xyz);
    float day = frame.skyParams.y;
    float dusk = frame.skyParams.z;
    float night = frame.skyParams.w;
    light.tint = mix(vec3(1.06, 0.98, 0.88), vec3(1.12, 0.78, 0.48), dusk * 0.72);
    light.tint = mix(light.tint, vec3(0.55, 0.68, 1.0), night);
    float reach = smoothstep(0.05, 0.45, sky);
    float shadow = 0.0;
    light.incident = max(dot(normal, light.direction), 0.0);
    float energy = clamp(day + dusk * 0.3 + night * 0.20, 0.0, 1.0);
    if (reach * frame.lightParams.y > 0.0 &&
        (light.incident * energy > 0.0 || transmission * (day + dusk) > 0.0))
        shadow = sampleDirectionalShadow(position, stablePosition, face, light.direction, viewDepth) * reach;
    light.visibility = frame.lightParams.y * reach * (1.0 - shadow);
    light.indirect = surfaceAmbient(face, sky, position);
    light.local = max(voxelLight, vec3(0.0));
    light.local *= max(light.local.r, max(light.local.g, light.local.b)) * frame.lightingParams.x;
    light.visibility *= energy;
    if (light.visibility > 0.0)
        light.visibility *= cloudSunlight(position);
    return light;
}

SurfaceLight evaluateSurfaceLight(vec3 position, vec3 face, vec3 normal, float viewDepth,
                                  float sky, vec3 voxelLight, float transmission)
{
    return evaluateSurfaceLight(position, position, face, normal, viewDepth, sky, voxelLight, transmission);
}

vec3 directDiffuse(SurfaceLight light)
{
    return light.tint * light.incident * light.visibility;
}

vec3 nightAdapt(vec3 radiance)
{
    return mix(radiance, dot(radiance, kRec709Luma) * vec3(0.62, 0.74, 1.05), frame.skyParams.w * 0.38);
}

float screenVisibility()
{
    float intensity = frame.moonDir.w;
    if (intensity <= 0.0)
        return 1.0;
    // Safety-only floor. Must match lighting::kSsaoAoFloor (Lighting.hpp).
    return max(mix(1.0, texelFetch(screenAo, ivec2(gl_FragCoord.xy), 0).r, intensity), 0.10);
}

vec4 composeSurface(float sky, vec3 indirect, vec3 other, float vertexVisibility, float tag)
{
    // The strongest visibility constraint wins on indirect diffuse. Applying
    // both masks multiplicatively would double-darken it.
    float visibility = min(vertexVisibility, screenVisibility());
    // Keep camera air out of the history sampled by water.
    return vec4(indirect * visibility + other, packSurface(tag, smoothstep(0.05, 0.45, sky)));
}
