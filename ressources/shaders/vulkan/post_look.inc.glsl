#ifndef FT_VOX_POST_LOOK_INC
#define FT_VOX_POST_LOOK_INC

// Canonical linear-light display mapping used by the composite and the
// shader probes. Output transfer and screen-space effects are separate.
#include "colorspace.inc.glsl"

vec3 acesFilm(vec3 x)
{
    float a = 2.51, b = 0.03, c = 2.43, d = 0.59, e = 0.14;
    return clamp((x * (a * x + b)) / (x * (c * x + d) + e), 0.0, 1.0);
}

vec3 reinhard(vec3 x)
{
    return x / (x + vec3(1.0));
}

vec3 mapPostLook(vec3 exposed, int toneMapper)
{
    if (toneMapper != 0)
        return reinhard(exposed);

    vec3 film = acesFilm(exposed);
    float peak = max(exposed.r, max(exposed.g, exposed.b));
    float brightness = dot(film, kRec709Luma);
    float exposedBrightness = dot(exposed, kRec709Luma);
    if (exposedBrightness <= 1e-6) return film;

    // The independently monotone fitted ACES channels establish brightness.
    // Blend only between chromas of that same brightness; otherwise bringing
    // in the common RGB scale can actually darken a strengthening highlight.
    vec3 huePreserved = exposed * (brightness / exposedBrightness);
    return mix(film, huePreserved, 0.65 * smoothstep(1.0, 3.0, peak));
}

vec3 creativePostLook(vec3 mapped, int toneMapper, float gamma, float contrast, float saturation)
{
    if (abs(gamma - 1.0) > 0.001)
    {
        if (toneMapper == 0)
        {
            // With chroma independent of intensity, creative gamma follows
            // the luminance curve too. Keep neutral behavior and avoid
            // feeding a changing RGB ratio into a second per-channel curve.
            float y = dot(mapped, kRec709Luma);
            if (y > 0.0) mapped *= pow(y, 1.0 / gamma) / y;
        }
        else
            mapped = pow(mapped, vec3(1.0 / gamma));
    }
    if (abs(contrast - 1.0) > 0.001) mapped = gradeContrast(mapped, contrast);
    if (abs(saturation - 1.0) > 0.001) mapped = gradeSaturation(mapped, saturation);
    return mapped;
}

vec3 finishPostLook(vec3 rgb, int toneMapper)
{
    if (toneMapper != 0)
        return clamp(rgb, 0.0, 1.0);

    // Gamut compress at constant luminance instead of clipping the brightest
    // channels independently. Clamp the luminance only when no color in the
    // display gamut could represent it. Screen effects run before this.
    float y = dot(rgb, kRec709Luma);
    if (y <= 0.0) return vec3(0.0);
    if (y >= 1.0) return vec3(1.0);
    vec3 chroma = rgb - vec3(y);
    float upper = max(chroma.r, max(chroma.g, chroma.b));
    float lower = min(chroma.r, min(chroma.g, chroma.b));
    float weight = 1.0;
    if (upper > 0.0) weight = min(weight, (1.0 - y) / upper);
    if (lower < 0.0) weight = min(weight, y / -lower);
    return clamp(vec3(y) + chroma * weight, 0.0, 1.0);
}

#endif
