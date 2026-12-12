// Hemispherical fill in linear light. Vertical faces see both the sky and
// the ground. Twilight still lights exposed surfaces after direct sun fades.
vec3 surfaceAmbient(vec3 normal, float sky)
{
    float up = normal.y * 0.5 + 0.5;
    vec3 dayFill = mix(vec3(0.55, 0.51, 0.46), vec3(0.85, 0.95, 1.10), up);
    vec3 duskFill = mix(vec3(0.32, 0.23, 0.19), vec3(0.55, 0.53, 0.72), up);
    float hemisphere = mix(0.65, 1.0, up);
    vec3 outdoor = frame.lightParams.x * (dayFill * frame.skyParams.y + duskFill * frame.skyParams.z)
                 + frame.moonAmbient.rgb * frame.moonAmbient.w * frame.skyParams.w * hemisphere;
    return mix(vec3(0.062, 0.063, 0.069) * mix(0.48, 1.0, up), outdoor, sky);
}
