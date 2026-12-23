#version 450
#extension GL_GOOGLE_include_directive : require

// Runs only for pixels where the box is in front of the depth prepass: enable
// the section's draws. Every invocation writes the same values.

#include "occlusion_box.inc.glsl"

layout(early_fragment_tests) in;
layout(location = 0) flat in uint vBox;

layout(std430, set = 1, binding = 0) readonly buffer Boxes {
    SectionBox boxes[];
};
// VkDrawIndexedIndirectCommand: five words, the instance count is the second.
layout(std430, set = 1, binding = 1) writeonly buffer Commands {
    uint commandWords[];
};
layout(std430, set = 1, binding = 2) buffer Visible {
    uint visible[];
};

void main()
{
    if (visible[vBox] != 0u)
        return;
    visible[vBox] = 1u;
    uint solid = boxes[vBox].solidCommand;
    uint cutout = boxes[vBox].cutoutCommand;
    if (solid != 0xFFFFFFFFu)
        commandWords[solid * 5u + 1u] = 1u;
    if (cutout != 0xFFFFFFFFu)
        commandWords[cutout * 5u + 1u] = 1u;
}
