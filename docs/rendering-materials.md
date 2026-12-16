# Material System V2

Phase D of [Rendering V2](rendering-v2.md) uses the existing forward renderer,
voxel lighting, texture layers and mesh formats. See #353.

## Surface radiance

Terrain, mobs and drops share celestial tint and visibility, indirect hemisphere
lighting, local RGB voxel fill, night adaptation and camera-to-surface air
transport. Sky and ground diffuse use geometric face orientation, local sky
reach, regional tint and elevation. Direct diffuse and specular use the detail
normal. Leaves add a transmission lobe, and smooth materials reflect the
analytic sky. Glow comes from original linear albedo and material emission.
Lava bypasses its own propagated light and retains its hot core. Mobs use
diffuse shading with their own skin textures. Dropped blocks share the emission
table and use geometric normals for stability at pickup scale.

Material color boost, saturation and contrast grade the terrain and mob albedo
before lighting. Drops preserve pack color to match their icons. Post exposure,
tonemapping and display encoding operate on composed HDR.

### Diffuse visibility and optical metadata

Vertex AO limits sky and ground diffuse and local voxel bounce. Entities use
vertex visibility of one. SSAO uses the minimum of baked and screen-space
visibility on sky and ground diffuse. Local bounce retains its vertex mask.
Specular, transmission, direct light, self-emission and air in-scatter are
outside both masks.

The opaque pass stores air-transmitted, already vertex-occluded diffuse RGB and
vertex visibility in one linear RGBA16F attachment. Composite reads the pixel
and subtracts only the extra diffuse occlusion. Translucent overlays preserve
the visibility lane and attenuate underlying diffuse RGB by their coverage.
Opaque developer avatars replace underlying diffuse with zero.

Scene HDR alpha carries exact fp16 integer tags. Code 0 is clear, sky or
composited water, 1 is ordinary opaque surface, and 2 is lava. Cutout coverage
still uses source texture alpha. Source-over overlays preserve destination scene
alpha, and water refraction and underwater composite choose optical behavior
with an unfiltered level-zero tag fetch. Background RGB can be filtered
independently. Water reflections, water body and sky bypass indirect diffuse
subtraction. Water history carries pre-post opaque radiance and preserves the tag.

## Pack authoring

Keep the existing sRGB albedo PNG and its coverage alpha. An optional companion
such as `stone_surface.png` goes next to `stone.png` in the same supported ZIP
or directory layout. Use a single square RGB or RGBA tile, up to 4096 pixels per
side. RGB defaults to full override weight. The companion channels are linear
data bytes and ignore embedded color transfer metadata.

| Channel | Meaning |
| --- | --- |
| R, G | Signed slopes in the greedy UV directions. 128 is neutral. 1 and 255 are approximately −1 and +1. |
| B | Perceptual roughness. Values are mapped from 0–255 and clamped to at least 0.17 in shading. |
| A | Roughness override weight and relief response for smooth materials. 0 retains the descriptor roughness. |

The runtime grid uses the albedo atlas resolution capped at 32² per layer.
Authored channels are averaged by texel coverage when resampled to that grid.
Large maps contribute their area averages, including fractional texels at
footprint edges. The fallback derived from albedo retains nearest sampling to
preserve pixel-art edges. At runtime, nearest lookup selects a cell of the
bounded detail grid and its strength fades as fragments span multiple cells. Lava and the separate water pass use their optical models.
Missing or invalid companions use a deterministic wrapped gradient built once
from the resolved albedo in linear light. The gradient discounts strong chroma
changes and transparent neighbors. Painted slopes supply explicit cues where
assets have pigment boundaries. Albedo mipmaps and cutout semantics remain
independent. Reload uploads the new atlas and detail buffer before replacing
the live descriptors.

## World placement and material families

The visible block layer carries the geology and vegetation selected by world
generation. Rocks use slanted strata and sheltered patina. Wood uses separate
bark and end-grain response. Ores have higher reflectance, and ice, soil, sand
and snow have separate roughness and relief. A dampness field darkens and
smooths moisture-sensitive materials. Stable block tone uses the world-space
owning voxel and fades with footprint. Foliage uses the existing biome tint and
the undisplaced world position for surface variation.

The regional field is a bounded presentation fallback for solo, legacy and
remote worlds. Elevation and broad world-space patches tint diffuse skylight
and ground bounce. Cave reach falls back to dim neutral fill with local
emissive bounce. The current field needs no world traversal or save or wire
field. Its material families follow #344 and #345 through the blocks they
place. A climate/hydrology feed for physically located wetness and evaluation
of a voxel-derived ground-color cache remain follow-up work for #353/#354.

Developer UI **Graphics > Material view** isolates albedo, shading normal,
roughness, direct diffuse, indirect diffuse, vertex AO, emission and dampness
(red) / patina (green). The existing SSAO views isolate the screen-space mask.
Material policies stay enabled across quality tiers.

## Resource costs and evidence

The 107-layer bundled pack adds 109,572 bytes of surface data at 16² samples.
At the 32² cap, the allocation request is 438,276 bytes.
Atlas load and reload copy the detail buffer from staging to device-preferred
memory and synchronize the copy with fragment reads. A resolved detail
fragment can read one 32-bit sample in place of four per-fragment albedo height
taps. Albedo storage, voxel mesh stride, streaming uploads and draw submission
follow their existing contracts. The opaque diffuse attachment adds 8 bytes
per pixel (15.82 MiB at 1080p, 28.13 MiB at 1440p and 37.79 MiB at 3440×1440
before alignment). It uses the same linear, blend-capable format as scene HDR.
Both opaque attachments use identical blend state.

The material regression captures day, backlit, night and the dampness/patina
debug view. It checks optical tags including a blended highlight over lava,
checks AO isolation and exercises a partial pack with an authored map and a
return to the bundled atlas. With outdoor ambient disabled, the AO on/off
probe measures the maximum delta on tagged lava and the 99.9th percentile
on diffuse pixels, excluding FXAA at material boundaries. Both were 0 LSB
on the Windows Vulkan reference machine.

```powershell
$env:FT_VOX_VALIDATION = "1"
$env:FT_VOX_SYNC_VALIDATION = "1"
./build/tests/Release/ft_vox_visual_tests.exe --strict --scene material_surface --out build/material-checks
```

### Capture review

The [material gallery](images/rendering-materials/gallery.png) shows the
block families under day, backlit and night conditions, plus the dampness
and patina field. The [landscape comparisons](images/rendering-materials/landscapes.png)
show stronger canopy face separation and brighter exposed terrain on the
same geometry. The [night and cave comparisons](images/rendering-materials/night-and-cave.png)
show the preserved night sky and warm lava core with separate rock bounce.
Twenty-four existing references exceeded image tolerances and were reviewed in
pairs before regeneration. The shoreline test now samples separate water and
sand regions because whole-row luminance mixed both surfaces. Numeric water
optics, cave emission, SSAO motion and exposure probes remain in the suite.

### GPU measurements

The [paired capture data](../benchmarks/results/rendering-phase-d.csv) compares
clean Phase C at `2c417ae` with the Phase D working tree on Windows Release,
RTX 4070 Ti, Vulkan 1.4.357 and the bundled resource pack. Each selection runs
all four tiers with 30 warmup and 200 measured frames. The compared captures
match fixture checksums, cameras, visible draw counts, index counts and settings.
These are offscreen samples with no readback in the measured interval.

| Resolution | High preset scene | Phase C GPU frame p50 / p95 / p99 (ms) | Phase D GPU frame p50 / p95 / p99 (ms) |
| --- | --- | --- | --- |
| 1920×1080 | Forest (3-pair median) | 1.424 / 1.715 / 2.001 | 1.502 / 2.027 / 2.254 |
| 1920×1080 | Dry (3-pair median) | 1.097 / 1.533 / 1.731 | 1.166 / 1.611 / 1.967 |
| 1920×1080 | Midnight | 0.652 / 0.660 / 0.667 | 0.649 / 0.658 / 0.659 |
| 1920×1080 | Cave lava | 0.765 / 0.778 / 0.781 | 0.809 / 0.816 / 0.820 |
| 2560×1440 | Forest | 1.943 / 1.961 / 2.210 | 2.092 / 2.351 / 2.430 |
| 2560×1440 | Dry | 1.508 / 1.519 / 1.752 | 1.626 / 1.807 / 1.891 |
| 3440×1440 | Forest | 2.453 / 2.487 / 2.717 | 2.665 / 2.928 / 3.002 |
| 3440×1440 | Dry | 1.896 / 1.912 / 2.143 | 2.063 / 2.270 / 2.340 |

The measured VMA device-local allocation delta was 16.98 MiB, 30.11 MiB and
40.42 MiB respectively. The baseline checker flagged the 16 MiB allocation
margin at all three extents. At High ultrawide, the forest median increased
0.212 ms, with 0.119 ms in Opaque and 0.086 ms in Post. The first 1080p
forest candidate had a p99 of 5.736 ms. The two alternating reruns measured
2.254 and 2.209 ms. The CSV retains all runs, including the initial spike.
QHD and ultrawide use one pair each. The matched captures
cover fixed-camera recording and GPU cost. Live streaming and cross-platform
GPU cost still need measurement, and the memory increase needs maintainer
acceptance or a lower-cost attachment. The memory figures above measure the
original comparison. The review moved the small detail buffer to
device-preferred memory without changing the diffuse attachment or its
8-byte-per-pixel cost.
