#ifndef FT_VOX_SURFACE_TAGS_INC
#define FT_VOX_SURFACE_TAGS_INC

// HDR alpha stores an integer surface tag and an exact 8-bit factor.
// The factor is sky reach on opaque surfaces and already-applied air haze
// on water. Read with exact LOD-0 texelFetch, never via filtered alpha.
const float kSurfaceNone = 0.0; // clear, sky and raw diagnostics
const float kSurfaceDiffuse = 1.0;
const float kSurfaceLava = 2.0;
const float kSurfaceWater = 3.0;

float packSurface(float tag, float factor)
{
    // Multiples of 1/512 are exact through tag 3 in binary16.
    return tag + round(clamp(factor, 0.0, 1.0) * 255.0) / 512.0;
}

float unpackSurfaceFactor(float packed)
{
    return fract(packed) * (512.0 / 255.0);
}

float fetchSurfaceTag(sampler2D hdr, vec2 uv)
{
    ivec2 size = textureSize(hdr, 0);
    return floor(texelFetch(hdr, clamp(ivec2(floor(uv * vec2(size))), ivec2(0), size - 1), 0).a);
}

#endif
