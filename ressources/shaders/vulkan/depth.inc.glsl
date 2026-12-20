// The scene depth buffer is cleared to 1. Geometry writes with LESS.
bool isSkyDepth(float raw) { return raw >= 1.0; }

// RH_ZO scene with a negative-height viewport. Shadow maps use a
// positive viewport and never pass through this conversion.
vec2 framebufferToNdc(vec2 uv) { return (uv - 0.5) * vec2(2.0, -2.0); }
vec2 ndcToFramebuffer(vec2 xy) { return xy * vec2(0.5, -0.5) + 0.5; }

bool orthographic(mat4 proj) { return proj[3][3] == 1.0; }
float clipW(float distanceZ, mat4 proj) { return orthographic(proj) ? 1.0 : distanceZ; }

float viewDepth(float raw, mat4 proj)
{
    if (orthographic(proj)) return (proj[3][2] - raw) / proj[2][2];
    return proj[3][2] / (raw + proj[2][2]);
}

vec3 viewPosAt(vec2 uv, float distanceZ, mat4 proj)
{
    vec2 scale = vec2(proj[0][0], proj[1][1]);
    return vec3(framebufferToNdc(uv) * clipW(distanceZ, proj) / scale, -distanceZ);
}

vec3 towardEye(vec3 position, vec3 eye, mat4 view, mat4 proj)
{
    return orthographic(proj) ? transpose(mat3(view))[2] : normalize(eye - position);
}

// Exact center of a floor-half-size texel in the full depth image.
// Integer arithmetic breaks even-extent ties identically in both passes.
ivec2 halfDepthPixel(ivec2 halfPixel, ivec2 size)
{
    // floor((p + 0.5) * size / floor(size/2)) = 2p + 1 for
    // both even and odd extents. A singleton axis stays at zero.
    return min(2 * halfPixel + 1, size - 1);
}

vec3 viewPosFromDepth(vec2 uv, float depth, mat4 invProj)
{
    vec2 ndc = framebufferToNdc(uv);
    float invW = 1.0 / max(invProj[2][3] * depth + invProj[3][3], 1e-5);
    return vec3(
        (invProj[0][0] * ndc.x + invProj[3][0]) * invW,
        (invProj[1][1] * ndc.y + invProj[3][1]) * invW,
        (invProj[2][2] * depth + invProj[3][2]) * invW);
}

// Scalar view-space Z from depth + invProj (exact for perspective & ortho).
float viewZFromInvProj(float depth, mat4 invProj)
{
    return (invProj[2][2] * depth + invProj[3][2]) / max(invProj[2][3] * depth + invProj[3][3], 1e-5);
}
