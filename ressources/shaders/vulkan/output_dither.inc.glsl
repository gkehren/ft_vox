// Static dither for the pass that writes the final 8-bit image (issue #568).
// Input and output are sRGB-encoded, so one step has the same size at every
// brightness. Callers that write linear values decode the result afterwards.
vec3 ditherOutput(vec3 encoded)
{
    // Interleaved gradient noise, reshaped to a triangular -1..1 distribution:
    // the average of the rounded pixels then follows the input.
    float n = fract(52.9829189 * fract(dot(floor(gl_FragCoord.xy), vec2(0.06711056, 0.00583715))));
    float t = 2.0 * n - 1.0;
    float noise = sign(t) * (1.0 - sqrt(1.0 - abs(t)));
    // Less noise next to black and white, which must stay clean.
    vec3 room = min(encoded, 1.0 - encoded) * 255.0;
    return encoded + noise * clamp(room, 0.0, 1.0) / 255.0;
}
