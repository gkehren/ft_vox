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

The opaque pass stores vertex-occluded, pre-air diffuse RGB and
vertex visibility in one linear RGBA16F attachment. Composite reads the pixel
and subtracts only the extra diffuse occlusion before camera air. Translucent overlays preserve
the visibility lane and attenuate underlying diffuse RGB by their coverage.
Opaque developer avatars replace underlying diffuse with zero.

Since [Phase E](rendering-atmosphere.md), scene HDR alpha carries a tag in
its integer part and quantized sky reach in its fractional part. Code 0 is clear, sky or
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
footprint edges. The fallback derived from albedo instead retains nearest
sampling to preserve pixel-art edges, which means the fallback grid is only
identical to the albedo grid at or below 32². An albedo above 32² is point
sampled down to 32², so the derived gradient follows a coarser grid than the
authored pixels. A pack in that range that wants faithful relief should ship
`*_surface.png` companions rather than rely on the fallback. At runtime, nearest
lookup selects a cell of the bounded detail grid and its strength fades as
fragments span multiple cells. Lava and the separate water pass use their
optical models.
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
on the Windows Vulkan reference machine. That probe cannot isolate the lava
branch of the composite tag gate, because outdoor ambient is exactly the
term lava sees reduced: with it disabled, lava has no diffuse left for SSAO
to subtract and would stay stable even without the tag. A shader source
contract pins `kSurfaceLava` in the gate instead.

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

GPU Frame **p50 is the only timing gate** quoted here. The repeatability study in
[the Rendering V2 contract](rendering-v2.md#measurement-contract-and-review-budgets)
measured 54 p95 and 30 p99 flags across 84 cases on re-runs of a single build,
and concluded that no single-run p95/p99 gate is justified. The p95 and p99
columns stay in this table and in the CSV for tail inspection, not as pass/fail.

| Resolution | High preset scene | Phase C p50 / p95 / p99 (ms) | Phase D p50 / p95 / p99 (ms) | p50 delta, bound ≤ 10 % |
| --- | --- | --- | --- | --- |
| 1920×1080 | Forest (3-pair median) | 1.424 / 1.715 / 2.001 | 1.502 / 2.027 / 2.254 | pass, +5.5 %, bound 1.566 |
| 1920×1080 | Dry (3-pair median) | 1.097 / 1.533 / 1.731 | 1.166 / 1.611 / 1.967 | pass, +6.3 %, bound 1.207 |
| 1920×1080 | Midnight | 0.652 / 0.660 / 0.667 | 0.649 / 0.658 / 0.659 | pass, −0.5 %, bound 0.752 |
| 1920×1080 | Cave lava | 0.765 / 0.778 / 0.781 | 0.809 / 0.816 / 0.820 | pass, +5.8 %, bound 0.865 |
| 2560×1440 | Forest | 1.943 / 1.961 / 2.210 | 2.092 / 2.351 / 2.430 | pass, +7.7 %, bound 2.137 |
| 2560×1440 | Dry | 1.508 / 1.519 / 1.752 | 1.626 / 1.807 / 1.891 | pass, +7.8 %, bound 1.659 |
| 3440×1440 | Forest | 2.453 / 2.487 / 2.717 | 2.665 / 2.928 / 3.002 | pass, +8.6 %, bound 2.698 |
| 3440×1440 | Dry | 1.896 / 1.912 / 2.143 | 2.063 / 2.270 / 2.340 | pass, +8.8 %, bound 2.086 |

Every p50 above passes. The 1080p forest and dry rows are medians of three
pairs; the remaining rows are single-pair samples and carry that caveat.

One cell did not pass in that campaign: ultrawide Dry at tier 1 measured
1.533 → 1.705 ms against a bound of 1.686 ms. The contract's three-pair repeat
was run twice. A first attempt on a contended host is kept in
[the aborted capture](../benchmarks/results/rendering-phase-d-ultrawide-repeat.csv):
the same binary ranged 1.998 → 3.087 ms on one cell, a 54 % spread from clock
state, with the control drifting 43 % across the session at 2805 of 3120 MHz and
55 °C. It could not separate the patch from the host and is recorded so the
attempt is auditable rather than silently retried.

A second attempt on a quiet host settled it. Six alternating runs of both
revisions, intra-configuration spread 4.8 %, in
[the quiet-host capture](../benchmarks/results/rendering-phase-d-ultrawide-quiet-host.csv):

| Tier | Phase C p50 (ms) | Material V2 p50 (ms) | Delta | Bound | p50 |
| --- | --- | --- | --- | --- | --- |
| Low | 1.182 | 1.268 | +7.3 % | 1.300 | pass |
| Medium | 1.596 | 1.749 | +9.6 % | 1.756 | **pass** |
| High | 1.960 | 2.140 | +9.2 % | 2.156 | pass |
| Cinematic | 2.061 | 2.347 | +13.9 % | 2.267 | **over** |

Medium, the cell under review, passes by 0.36 %. Cinematic crosses its bound by
3.5 % — and it is the noisiest cell of the session at 4.8 % spread, with its
lowest candidate run at 2.249 ms, which would pass. The honest reading is that
the attachment costs about +10 % p50 at ultrawide, which sits on the 10 % margin
rather than clearly inside or outside it. The timing side is therefore recorded
as an accepted overrun in the section below rather than as a pass, and #385 is
the way to remove it: at half resolution the attachment's bandwidth falls by 4×,
which is worth roughly 0.16 ms of the ultrawide delta.

The added cost is bandwidth, not shading. The attachment writes 8 bytes per
pixel in the opaque pass and reads them again in composite, so per-frame traffic
is 16 bytes per pixel: 33.2 MB at 1080p and 79.3 MB at 3440×1440. The measured
+0.078 ms and +0.212 ms imply an effective 425 GB/s and 374 GB/s. Cost therefore
scales with resolution and no shader optimisation removes it; only bytes per
pixel or display resolution do. At High ultrawide the 0.212 ms splits into
0.119 ms in Opaque and 0.086 ms in Post. The first 1080p forest candidate had a
p99 of 5.736 ms; the two alternating reruns measured 2.254 and 2.209 ms, and the
CSV retains all runs including that spike. QHD and ultrawide use one pair each.
The matched captures cover fixed-camera recording and GPU cost. Live streaming
and cross-platform GPU cost still need measurement.

### Accepted overruns

Two gates cross their margin: allocations at every extent, and GPU Frame p50 on
the ultrawide Cinematic tier. Both are explicit reviewer exceptions under
[the measurement contract](rendering-v2.md#measurement-contract-and-review-budgets),
not passing gates.

#### Allocations

The VMA device-local delta was 16.98 MiB, 30.11 MiB and 40.42 MiB, which crosses
the 16 MiB delta margin at every measured extent.

| Field | Value |
| --- | --- |
| Scene | all 12 paired captures: forest, dry, midnight and water_cave_lava |
| Preset | tiers 0–3 at 1920×1080, 2560×1440 and 3440×1440 |
| Metric | VMA device-local allocations, `local_bytes` |
| Before → after | 559.2 → 576.2 MiB, 636.3 → 666.4 MiB, 698.2 → 738.6 MiB (+16.98 / +30.11 / +40.42 MiB) |
| Visible benefit | Exact separation of vertex and screen-space occlusion on sky and ground diffuse, with direct light, specular, emission and air in-scatter excluded from both masks; borne out by the matched gallery comparison and the tagged AO probe |
| Fallback | Phase C at `2c417ae`: negative HDR alpha for lava, vertex AO folded into albedo, SSAO on all composed HDR |
| Owner | @gkehren |
| Follow-up | #385 — half-resolution RGBA16F diffuse-plus-visibility attachment with a bilateral upsample |

Render targets, summed from the formats in `PostStack::createTargets`:

| Extent | Before | After | Growth | Share of total device-local |
| --- | --- | --- | --- | --- |
| 1920×1080 | 63.3 MiB | 79.1 MiB | +25 % | +3.0 % |
| 2560×1440 | 112.5 MiB | 140.6 MiB | +25 % | +4.7 % |
| 3440×1440 | 151.2 MiB | 189.0 MiB | +25 % | +5.8 % |

Every extent stays under the 256 MiB render-target ceiling, with 67 MiB of
headroom at ultrawide. A cheaper attachment is rejected here rather than
deferred silently. Full-resolution RGBA8 would still cross the delta margin at
3440×1440 at 18.9 MiB and would band in the dark ambient the term exists to
darken. A half-resolution attachment would move a new tag-boundary bleeding risk
into the exact feature under review, because the composite still classifies the
surface tag at full resolution. The memory figures above measure the original
comparison; the review moved the small detail buffer to device-preferred memory
without changing the diffuse attachment or its 8-byte-per-pixel cost.

#### GPU Frame p50

| Field | Value |
| --- | --- |
| Scene | dry |
| Preset | Cinematic (tier 3) at 3440×1440 |
| Metric | GPU Frame p50, median of three alternating paired runs |
| Before → after | 2.061 → 2.347 ms (+13.9 %, bound 2.267 ms) |
| Visible benefit | Shared surface radiance across terrain, mobs and drops with exact AO/SSAO separation; same cause as the allocation above |
| Fallback | Phase C at `2c417ae` |
| Owner | @gkehren |
| Follow-up | #385 — a 4× cut in attachment bandwidth removes roughly 0.16 ms of it |

The ultrawide table in the measurement section shows Medium, the cell under
review, passing at +9.6 % against the 10 % bound. Three of the four ultrawide
tiers pass; the fourth crosses by 3.5 % on the noisiest cell of the session. The
cost is bandwidth — 16 bytes per pixel per frame — so it scales with resolution
and no shader change removes it. Only the half-resolution follow-up does.

### Atlas reload budget

Terrain albedo tiles normalize to the largest selected first frame, rounded
up to a power of two. Reload rejects a normalized tile above 512×512 (or the
device's lower limit), or more than 128 MiB of accumulated decoded albedo
pixels, including animation strips. An oversized replacement does not replace
the live atlas. For 107 layers at the cap, nominal base and mapped mip
payloads are 107 and 142.67 MiB. Upload builds one scratch layer chain at a
time rather than another 142.67 MiB CPU vector. These are payload estimates,
not RSS or device heap measurements; decoded images, companions, mip scratch,
allocator overhead, and the previous live atlas can add to peak usage.
