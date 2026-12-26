// CPU mirror: materials::MaterialTableUBO.
layout(set = 0, binding = 1, std140) uniform MaterialTable {
    vec4 mats[256];     // wind, emission, ice glint, flags
    vec4 surfaces[256]; // roughness, relief, F0, transmission
    vec4 variation[256]; // block tone, patina, dampness, indirect rebound
} materialTable;

// The snow texture is nearly pure white, so a sunlit slope sat on the shoulder
// of the tone curve and its steps merged (issue #573). `flags` is mats[].w.
vec3 snowAlbedo(vec3 albedo, float flags)
{
    return (uint(flags + 0.5) & 32u) != 0u ? albedo * 0.80 : albedo;
}
