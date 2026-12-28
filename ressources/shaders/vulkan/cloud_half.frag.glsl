#version 450
#extension GL_GOOGLE_include_directive : require
layout(location = 0) in vec2 vUV;
layout(location = 0) out vec4 outClouds; // rgb = in-scattered light, a = transmission

#include "frame_ubo.inc.glsl"
#include "depth.inc.glsl"
#include "cloud_volume.inc.glsl"

// One cloud ray per 2x2 block of sky pixels, through their shared corner.
// skybox.frag interpolates these where they agree (issue #611).
layout(push_constant) uniform PC { vec4 texel; } pc; // xy = 1 / scene size

void main()
{
    vec3 view = viewPosAt(2.0 * gl_FragCoord.xy * pc.texel.xy, 1.0, frame.projection);
    CloudVolume clouds = traceCloudVolume(frame.viewPos.xyz, normalize(transpose(mat3(frame.view)) * view), cloudRange);
    outClouds = vec4(clouds.radiance, clouds.transmission);
}
