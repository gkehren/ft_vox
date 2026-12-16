#version 450
#extension GL_GOOGLE_include_directive : require
layout(location = 0) in vec3 aPos;

#include "frame_ubo.inc.glsl"

layout(location = 0) out vec3 vTexCoords;

void main()
{
    if (frame.projection[3][3] == 1.0)
    {
        // Parallel rays. Project the cube directly across the background.
        vTexCoords = -transpose(mat3(frame.view))[2];
        gl_Position = vec4(sign(aPos.xy), 1.0, 1.0);
        return;
    }
    vTexCoords = aPos;
    mat4 viewNoTrans = mat4(mat3(frame.view));
    vec4 pos = frame.projection * viewNoTrans * vec4(aPos, 1.0);
    gl_Position = pos.xyww;
}
