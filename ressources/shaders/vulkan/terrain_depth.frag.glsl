#version 450
#extension GL_GOOGLE_include_directive : require
// Depth prepass for block-atlas surfaces with holes: cutout terrain, plants
// and dropped items. Solid terrain has no fragment shader in this pass.
#include "cutout.inc.glsl"
layout(location = 2) in vec2 vTexCoord;
layout(location = 3) in float vTextureIndex;
layout(set = 1, binding = 0) uniform sampler2DArray textureArray;

void main()
{
    if (authoredTerrainCutout(textureArray, vTexCoord, vTextureIndex))
        discard;
}
