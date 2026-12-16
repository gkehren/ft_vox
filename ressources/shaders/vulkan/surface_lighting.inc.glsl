#include "csm.inc.glsl"
#include "colorspace.inc.glsl"
#include "atmosphere_fog.inc.glsl"
#include "surface_ambient.inc.glsl"
#include "surface_tags.inc.glsl"

struct SurfaceLight {
    vec3 direction;
    vec3 tint;
    vec3 indirect;
    vec3 local;
    float incident;
    float visibility;
};

SurfaceLight evaluateSurfaceLight(vec3 position, vec3 face, vec3 normal, float viewDepth,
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
        shadow = sampleDirectionalShadow(position, face, light.direction, viewDepth) * reach;
    light.visibility = frame.lightParams.y * reach * (1.0 - shadow);
    light.indirect = surfaceAmbient(face, sky, position);
    light.local = max(voxelLight, vec3(0.0));
    light.local *= max(light.local.r, max(light.local.g, light.local.b)) * frame.lightingParams.x;
    light.visibility *= energy;
    return light;
}

vec3 directDiffuse(SurfaceLight light)
{
    return light.tint * light.incident * light.visibility;
}

vec3 nightAdapt(vec3 radiance)
{
    return mix(radiance, dot(radiance, kRec709Luma) * vec3(0.62, 0.74, 1.05), frame.skyParams.w * 0.38);
}

// Air uses a linear transform of surface RGB plus additive in-scatter.
// This is the transform alone so SSAO can subtract the transmitted part
// of diffuse irradiance without also subtracting air in-scatter.
vec3 airTransmittedContribution(vec3 radiance, AtmosphereFog fog)
{
    return mix(vec3(dot(radiance, kRec709Luma)), radiance, fog.desaturation) *
           mix(1.0, 0.22 * 0.40, fog.amount);
}

void composeSurface(vec3 position, float sky, vec3 indirect, vec3 other, float vertexVisibility, float tag,
                    out vec4 hdr, out vec4 aoDiffuse)
{
    AtmosphereFog fog = evaluateAtmosphereFog(position, smoothstep(0.05, 0.45, sky));
    vec3 visibleDiffuse = indirect * vertexVisibility;
    hdr = vec4(applyAtmosphereFog(visibleDiffuse + other, fog), tag);
    aoDiffuse = vec4(airTransmittedContribution(visibleDiffuse, fog), vertexVisibility);
}
