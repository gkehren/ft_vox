#version 450
layout(location = 0) in vec4 vColor;
layout(location = 0) out vec4 outColor;

layout(location = 1) out vec4 outIndirect;

void main()
{
    outColor = vColor;
    outIndirect = vec4(0.0, 0.0, 0.0, vColor.a);
}
