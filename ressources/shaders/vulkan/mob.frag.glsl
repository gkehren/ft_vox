#version 450
#extension GL_GOOGLE_include_directive : require
#include "frame_ubo.inc.glsl"
#include "csm.inc.glsl"
#include "surface_ambient.inc.glsl"
#include "colorspace.inc.glsl"
#include "atmosphere_fog.inc.glsl"
#include "cutout.inc.glsl"

layout(location=0) in vec3 worldPosition;
layout(location=1) in vec3 worldNormal;
layout(location=2) in vec2 texCoord;
layout(location=3) in float vSkyLight;
layout(location=4) in vec3 vBlockLightRGB;

layout(set=1, binding=0) uniform sampler2D mobTexture;
layout(location=0) out vec4 outColor;

void main() {
    vec4 texel = texture(mobTexture, texCoord);
    if (texel.a < kAlphaCutoutThreshold) discard;

    vec3 norm = normalize(worldNormal);
    vec3 lightDir = normalize(frame.lightDirection.xyz);
    float diffuseIntensity = frame.lightParams.y;
    float colorBoost = frame.lightParams.w;
    float saturationLevel = frame.visualParams.x;
    float contrastLevel = frame.visualParams.y;
    float dayFactor = frame.skyParams.y;
    float nightFactor = frame.skyParams.w;
    float sunsetFactor = frame.skyParams.z;
    float blockLightScale = frame.lightingParams.x;

    // Local skylight describes enclosure.
    float sky = clamp(vSkyLight, 0.0, 1.0);
    float sunReach = smoothstep(0.05, 0.45, sky);

    vec3 lightTint = mix(vec3(1.06, 0.98, 0.88), vec3(1.12, 0.78, 0.48), sunsetFactor * 0.72);
    lightTint = mix(lightTint, vec3(0.55, 0.68, 1.0), nightFactor);
    float dayLightFactor = clamp(dayFactor + sunsetFactor * 0.3 + nightFactor * 0.20, 0.0, 1.0);
    float diff = max(dot(norm, lightDir), 0.0) * diffuseIntensity;
    float shadow = 0.0;
    if (diff * dayLightFactor * sunReach != 0.0) {
        float viewDepth = -(frame.view * vec4(worldPosition, 1.0)).z;
        shadow = sampleDirectionalShadow(worldPosition, norm, lightDir, viewDepth) * sunReach;
    }
    vec3 ambient = surfaceAmbient(norm, sky);
    vec3 direct = lightTint * diff * dayLightFactor * sunReach * (1.0 - shadow);

    vec3 blockFill = max(vBlockLightRGB, vec3(0.0));
    float blockPeak = max(blockFill.r, max(blockFill.g, blockFill.b));
    blockFill *= blockPeak * blockLightScale;
    vec3 result = texel.rgb * (ambient + direct + blockFill) * colorBoost;

    result = gradeContrast(result, contrastLevel);

    float nightLum = dot(result, kRec709Luma);
    result = mix(result, vec3(nightLum) * vec3(0.62, 0.74, 1.05), nightFactor * 0.38);

    // Aerial perspective via the shared camera-to-surface air contract
    // (issue #159): same amount, haze color and composition as terrain at the
    // same world position, gated by the same local-skylight enclosure term.
    AtmosphereFog atmo = evaluateAtmosphereFog(worldPosition, sunReach);

    result = gradeSaturation(result, saturationLevel);
    result = applyAtmosphereFog(result, atmo);

    outColor = vec4(result, 1.0);
}

