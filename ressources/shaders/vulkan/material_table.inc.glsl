// CPU mirror: materials::MaterialTableUBO.
layout(set = 0, binding = 1, std140) uniform MaterialTable {
    vec4 mats[256];     // wind, emission, ice glint, flags
    vec4 surfaces[256]; // roughness, relief, F0, transmission
    vec4 variation[256]; // block tone, patina, dampness, indirect rebound
} materialTable;
