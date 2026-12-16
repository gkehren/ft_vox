// Hemispherical fill in linear light. Vertical faces see both the sky and
// the ground. Twilight still lights exposed surfaces after direct sun fades.
vec3 surfaceAmbient(vec3 normal, float sky, vec3 position)
{
    float up = normal.y * 0.5 + 0.5;
    vec3 dayFill = mix(vec3(0.55, 0.51, 0.46), vec3(0.85, 0.95, 1.10), up);
    vec3 duskFill = mix(vec3(0.32, 0.23, 0.19), vec3(0.55, 0.53, 0.72), up);
    // A bounded presentation field shared by static and moving receivers.
    // Elevation cools sky fill, while valley and upland patches vary the
    // tint of the ground hemisphere using continuous world coordinates.
    float valley = 0.5 + 0.5 * sin(dot(position.xz, vec2(0.0061, -0.0043))) *
                                 sin(dot(position.xz, vec2(0.0029, 0.0083)));
    float upland = smoothstep(92.0, 180.0, position.y);
    vec3 groundTint = mix(vec3(1.13, 0.96, 0.83), vec3(0.92, 1.07, 0.94), valley);
    vec3 regionalTint = mix(groundTint, mix(vec3(1.0), vec3(0.91, 0.99, 1.12), upland), up);
    dayFill *= regionalTint;
    duskFill *= regionalTint;
    // Moon fill keeps a uniform cool palette as the regional daylight fades.
    float hemisphere = mix(0.65, 1.0, up);
    vec3 outdoor = frame.lightParams.x * (dayFill * frame.skyParams.y + duskFill * frame.skyParams.z)
                 + frame.moonAmbient.rgb * frame.moonAmbient.w * frame.skyParams.w * hemisphere;
    return mix(vec3(0.062, 0.063, 0.069) * mix(0.48, 1.0, up), outdoor, sky);
}
