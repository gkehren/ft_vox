#ifndef FT_VOX_SURFACE_TAGS_INC
#define FT_VOX_SURFACE_TAGS_INC

// Integer part is the tag, fractional part stores 8-bit sky reach in R16G16B16A16_SFLOAT scene alpha. Only fetch at LOD 0.
const float kSurfaceNone = 0.0; // clear, sky and composited water
const float kSurfaceDiffuse = 1.0;
const float kSurfaceLava = 2.0;

float packSurface(float tag, float reach)
{
    // Multiples of 1/512 are exact through tag 2 in binary16.
    return tag + round(clamp(reach, 0.0, 1.0) * 255.0) / 512.0;
}

float fetchSurfaceTag(sampler2D hdr, vec2 uv)
{
    ivec2 size = textureSize(hdr, 0);
    return floor(texelFetch(hdr, clamp(ivec2(floor(uv * vec2(size))), ivec2(0), size - 1), 0).a);
}

#endif
