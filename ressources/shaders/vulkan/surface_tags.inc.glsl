#ifndef FT_VOX_SURFACE_TAGS_INC
#define FT_VOX_SURFACE_TAGS_INC

// Exact integer codes in R16G16B16A16_SFLOAT scene alpha. Only fetch at LOD 0.
const float kSurfaceNone = 0.0; // clear, sky and composited water
const float kSurfaceDiffuse = 1.0;
const float kSurfaceLava = 2.0;

float fetchSurfaceTag(sampler2D hdr, vec2 uv)
{
    ivec2 size = textureSize(hdr, 0);
    return texelFetch(hdr, clamp(ivec2(floor(uv * vec2(size))), ivec2(0), size - 1), 0).a;
}

#endif
