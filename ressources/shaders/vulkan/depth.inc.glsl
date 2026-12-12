// The scene depth buffer is cleared to 1. Geometry writes with LESS.
bool isSkyDepth(float raw) { return raw >= 1.0; }

vec3 viewPosFromDepth(vec2 uv, float depth, mat4 invProj)
{
    vec4 clip = vec4(uv * 2.0 - 1.0, depth, 1.0);
    vec4 view = invProj * clip;
    return view.xyz / max(view.w, 1e-5);
}
