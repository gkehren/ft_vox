#version 450

layout(push_constant) uniform View { vec2 scale; } view;
layout(location = 0) in vec4 rect;
layout(location = 1) in vec4 uvRect;
layout(location = 2) in vec4 color;
layout(location = 3) in vec4 color2;
layout(location = 4) in vec4 borderColor;
layout(location = 5) in vec4 params;
layout(location = 6) in int layer;

layout(location = 0) out vec2 uv;
layout(location = 1) out vec2 localPos;
layout(location = 2) flat out vec2 quadSize;
layout(location = 3) flat out vec4 tint;
layout(location = 4) flat out vec4 tint2;
layout(location = 5) flat out vec4 borderTint;
layout(location = 6) flat out vec4 effectParams;
layout(location = 7) flat out vec4 rawUv;
layout(location = 8) flat out int textureLayer;

void main() {
    const vec2 corners[6] = vec2[](vec2(0, 0), vec2(1, 0), vec2(0, 1),
                                   vec2(0, 1), vec2(1, 0), vec2(1, 1));
    vec2 corner = corners[gl_VertexIndex];
    vec2 pos = mix(rect.xy, rect.zw, corner);
    gl_Position = vec4(pos * view.scale - 1.0, 0.0, 1.0);
    uv = mix(uvRect.xy, uvRect.zw, corner);
    quadSize = max(rect.zw - rect.xy, vec2(0.0));
    localPos = corner * quadSize;
    tint = color;
    tint2 = color2;
    borderTint = borderColor;
    effectParams = params;
    rawUv = uvRect;
    textureLayer = layer;
}
