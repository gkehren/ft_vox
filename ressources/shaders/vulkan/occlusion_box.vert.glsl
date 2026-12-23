#version 450
#extension GL_GOOGLE_include_directive : require

// Bounding box of a terrain section, tested against the depth prepass.

#include "frame_ubo.inc.glsl"
#include "occlusion_box.inc.glsl"

layout(std430, set = 1, binding = 0) readonly buffer Boxes {
    SectionBox boxes[];
};

layout(location = 0) flat out uint vBox;

void main()
{
    SectionBox box = boxes[gl_InstanceIndex];
    vec3 low = vec3(box.origin) - box.margin;
    vec3 high = vec3(box.origin) + vec3(16.0, box.height, 16.0) + box.margin;

    // Two triangles for each of the three faces turned toward the eye. A face
    // whose slab contains the eye is behind the two others.
    const uint corners[6] = uint[](0u, 1u, 3u, 0u, 3u, 2u);
    int axis = gl_VertexIndex / 6;
    uint corner = corners[gl_VertexIndex % 6];
    vec3 side;
    side[axis] = frame.viewPos[axis] > 0.5 * (low[axis] + high[axis]) ? 1.0 : 0.0;
    side[(axis + 1) % 3] = float(corner & 1u);
    side[(axis + 2) % 3] = float(corner >> 1u);

    gl_Position = frame.projection * (frame.view * vec4(mix(low, high, side), 1.0));
    vBox = gl_InstanceIndex;
}
