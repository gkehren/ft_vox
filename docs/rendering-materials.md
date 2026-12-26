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

Since #575 screen-space AO is known before lighting. `OpaquePass::recordDepth`
writes the scene depth, `PostStack::recordSsao` computes AO from it, and
`composeSurface` (`surface_lighting.inc.glsl`) scales indirect diffuse by
`min(vertexVisibility, screenVisibility)` at full resolution. `moonDir.w`
carries the intensity and is zero when SSAO is off, in the parallel overview
and in the material and shadow debug views. See
[Depth prepass and AO before lighting](#depth-prepass-and-ao-before-lighting-575).

Since [Phase E](rendering-atmosphere.md), scene HDR alpha carries a tag in
its integer part and quantized sky reach in its fractional part. Code 0 is clear, sky or
debug output, 1 is ordinary opaque surface, 2 is lava, and 3 (`kSurfaceWater`)
is composited water (defined in `surface_tags.inc.glsl`). Cutout coverage
still uses source texture alpha. Source-over overlays preserve destination scene
alpha, and water refraction and underwater composite choose optical behavior
with an unfiltered level-zero tag fetch. Background RGB can be filtered
independently. Water reflections, water body and sky receive no screen-space
AO. Water history carries occluded, pre-air opaque radiance and preserves the tag.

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
and snow have separate roughness and relief. Snow reflects 80% of its texture
color (issue #573): the texture is nearly pure white, so sunlit slopes sat on
the shoulder of the tone curve and their steps merged. A dampness field darkens and
smooths moisture-sensitive materials. Stable block tone uses the world-space
owning voxel and fades with footprint. Foliage uses the existing biome tint and
the undisplaced world position for surface variation.

The regional field is a bounded presentation fallback for solo, legacy and
remote worlds. Elevation and broad world-space patches tint diffuse skylight
and ground bounce. Cave reach falls back to dim neutral fill with local
emissive bounce. The current field needs no world traversal or save or wire
field. Its material families follow #344 and #345 through the blocks they
place. A climate/hydrology feed for physically located wetness and evaluation
of a voxel-derived ground-color cache were deferred beyond the now-completed
#353/#354 phases (this document and [Regional atmosphere](rendering-atmosphere.md)
record their shipped state) and remain open follow-up work.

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
follow their existing contracts. From #385 to #575, the half-resolution diffuse
pair (`RGBA16F` color + `D32F` depth) allocated 5.93 MiB at 1080p
(3.96 + 1.98), 10.55 MiB at 1440p (7.03 + 3.52) and 14.17 MiB at 3440×1440
(9.45 + 4.72) before alignment — saving 9.89 / 17.58 / 23.62 MiB relative
to Phase D's full-resolution `RGBA16F` attachment (8 bytes per pixel:
15.82 / 28.13 / 37.79 MiB). The full-resolution opaque pass writes a single
HDR attachment.

The material regression captures day, backlit, night and the dampness/patina
debug view. It checks optical tags including a blended highlight over lava,
checks AO isolation and exercises a partial pack with an authored map and a
return to the bundled atlas. With outdoor ambient disabled, the AO on/off
probe measures the maximum delta on tagged lava and the 99.9th percentile
on diffuse pixels, excluding FXAA at material boundaries. Both were 0 LSB
on the Windows Vulkan reference machine. Because outdoor ambient is exactly
the term lava sees reduced, that probe cannot isolate the lava branch of the
lava path on its own. Two runtime probes, added by #385, cover it alongside
the shader source contract. The values in parentheses date from #385:

- **`tag-boundary`** (floating `STONE` canopy at `y=223` keeping `vAO = 1.0`
  above a `STONE`/`WATER`/`LAVA` seam, `ambientStrength = 3.0`,
  `exposure = 0.55`, `ssaoRadius = 4.0`): confirms no occlusion leaks
  across a tag change (`water border 429 max delta 0, lava border 598 max
  drop 8 vs interior 4572 max drop 10, diffuse max drop 12`). With #575 the
  water delta is 1, through refraction of the occluded floor, and the diffuse
  drop is 8.
- **`low-sky lava`** (sealed `STONE` room with `sky = 0`, floating `STONE`
  canopy at `y=222`, `ambientStrength = 0`, `moonAmbientStrength = 0`,
  `emissiveScale = 0`, `exposure = 60.0`, `ssaoRadius = 4.0`): leaves cave
  ambient non-zero in `indirect`, so AO on lava
  is exercised at runtime (`pixels 30505 max drop 18 max rise 1`).
  With #575 the maximum drop is 8 and the mean drop is unchanged (0.27 → 0.26
  of 255): the old peaks came from upsampling light across texels.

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
The [matched close-up comparison](images/rendering-materials/gallery-comparison.png)
pairs Phase C and Material V2 renders of the same block close-ups (oak bark,
stone, sand, snow, ice, mud, oak leaves, copper ore, lava) under day and
oblique sun. Twenty-four existing references exceeded image tolerances and were reviewed in
pairs before regeneration. The shoreline test now samples separate water and
sand regions because whole-row luminance mixed both surfaces. Numeric water
optics, cave emission, SSAO motion and exposure probes remain in the suite.

### GPU measurements (Phase D historical — full-resolution attachment)

The tables below retain the original Phase C (`2c417ae`) → Phase D (full-res
`m_indirectDiffuse`) evidence linked to the committed CSVs. For the
#385 half-resolution measurements against Phase A (`ba9872f`) and `main`
(`91f96d0`), see [Half-resolution follow-up (#385)](#half-resolution-follow-up-385).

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
rather than clearly inside or outside it. The timing side was therefore
recorded as an accepted overrun in Phase D; #385 subsequently moved the
attachment to half resolution (see
[Half-resolution follow-up (#385)](#half-resolution-follow-up-385) for the
measured VRAM savings and second-pass cost trade-off).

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

### Accepted overruns (Phase D historical)

In Phase D, two gates crossed their margin under explicit reviewer exceptions
([measurement contract](rendering-v2.md#measurement-contract-and-review-budgets)).
The **allocation overrun is resolved by #385** (see below); the **timing
trade-off is updated by #385** and recorded transparently in the following
section.

#### Allocations (resolved by #385)

The Phase D VMA device-local delta was 16.98 MiB, 30.11 MiB and 40.42 MiB,
which crossed the 16 MiB delta margin at every measured extent.

| Field | Value |
| --- | --- |
| Scene | all 12 paired captures: forest, dry, midnight and water_cave_lava |
| Preset | tiers 0–3 at 1920×1080, 2560×1440 and 3440×1440 |
| Metric | VMA device-local allocations, `local_bytes` |
| Before → after (Phase D) | 559.2 → 576.2 MiB, 636.3 → 666.4 MiB, 698.2 → 738.6 MiB (+16.98 / +30.11 / +40.42 MiB) |
| Visible benefit | Exact separation of vertex and screen-space occlusion on sky and ground diffuse, with direct light, specular, emission and air in-scatter excluded from both masks; borne out by the [matched gallery comparison](images/rendering-materials/gallery-comparison.png) and the tagged AO probe |
| Fallback | Phase C at `2c417ae`: negative HDR alpha for lava, vertex AO folded into albedo, SSAO on all composed HDR |
| Owner | @gkehren |
| Resolution | **Resolved by #385** — half-resolution `RGBA16F` + `D32F` ROP pass with FP16 sign-bit tagging and bilateral upsample (`+3.87 / +5.74 / +7.71 MiB` vs Phase A) |

Render targets, summed from the formats in `PostStack::createTargets` (Phase C → Phase D):

| Extent | Before | After | Growth | Share of total device-local |
| --- | --- | --- | --- | --- |
| 1920×1080 | 63.3 MiB | 79.1 MiB | +25 % | +3.0 % |
| 2560×1440 | 112.5 MiB | 140.6 MiB | +25 % | +4.7 % |
| 3440×1440 | 151.2 MiB | 189.0 MiB | +25 % | +5.8 % |

Every extent stays under the 256 MiB render-target ceiling, with 67 MiB of
headroom at ultrawide. Full-resolution RGBA8 was rejected because it still
crossed the delta margin at 3440×1440 at 18.9 MiB (prior to Phase H shrinking
`m_bloom[1]` to quarter resolution) and risked banding in dark ambient. The
memory figures above measure the original Phase C → D comparison; the review
moved the small detail buffer to device-preferred memory without changing the
diffuse attachment or its 8-byte-per-pixel cost.

#### GPU Frame p50 (Phase D historical; see #385 below)

| Field | Value |
| --- | --- |
| Scene | dry |
| Preset | Cinematic (tier 3) at 3440×1440 |
| Metric | GPU Frame p50, median of three alternating paired runs |
| Before → after (Phase D) | 2.061 → 2.347 ms (+13.9 %, bound 2.267 ms) |
| Visible benefit | Shared surface radiance across terrain, mobs and drops with exact AO/SSAO separation; same cause as the allocation above |
| Fallback | Phase C at `2c417ae` |
| Owner | @gkehren |
| Follow-up | Evaluated in **#385** below (improves `dry` Cinematic to `2.229 ms`, inside the Phase C `2.267 ms` bound; see note on Phase A comparison and `dry` Medium) |

### Depth prepass and AO before lighting (#575)

#385 drew all opaque geometry twice: once at half resolution for the indirect
diffuse that composite needed to remove light under AO, once in full. The
opaque pass now has one depth prepass and one lit pass:

- The prepass draws solid block faces without a fragment shader, then cutout
  faces, plants, mobs and items with the alpha test. A resource pack with holes
  in a solid layer sends every face through the alpha test.
- The lit terrain pass tests `EQUAL` without depth writes, so each visible
  pixel is shaded once. The vertex shaders declare `gl_Position` invariant.
  `terrain.frag` keeps its `discard` for coplanar cutouts; without depth writes
  it does not prevent early depth tests.
- Both half-resolution targets, the three `*_indirect` shaders and the
  bilateral subtraction in composite are gone.

The visible result differs in three ways. Indirect light under AO is exact
instead of upsampled. Bloom, exposure and water refraction see occluded
radiance. AO ignores the water surface, and applies to ground seen through it.
Without AO, the images match except where two faces share an edge at equal
depth: the last one drawn now wins (at most 0.021% of pixels above 8/255).

Median p50 in ms of three alternating runs per build, RTX 4070 Ti, tiers Low /
Medium / High / Cinematic. "Geometry" sums Depth prepass, SSAO, Opaque and Mobs.

| Extent | Scene | Geometry before | Geometry after | GPU Frame change |
|---|---|---|---|---|
| 1080p | `forest` | 0.442 / 0.608 / 0.670 / 0.696 | 0.379 / 0.461 / 0.507 / 0.534 | −8 / −15 / −14 / −13% |
| 1080p | `dry` | 0.273 / 0.454 / 0.497 / 0.513 | 0.293 / 0.378 / 0.424 / 0.444 | +2 / −12 / −9 / −9% |
| 1080p | `midnight` | 0.083 / 0.181 / 0.234 / 0.260 | 0.069 / 0.151 / 0.203 / 0.228 | −5 / −9 / −8 / −8% |
| 1080p | `water_cave_lava` | 0.116 / 0.289 / 0.401 / 0.476 | 0.114 / 0.261 / 0.373 / 0.445 | −1 / −8 / −6 / −6% |
| 3440×1440 | `forest` | 0.842 / 1.178 / 1.306 / 1.406 | 0.682 / 0.863 / 0.976 / 1.055 | −9 / −17 / −15 / −15% |
| 3440×1440 | `dry` | 0.546 / 0.825 / 0.935 / 1.008 | 0.523 / 0.696 / 0.799 / 0.868 | −2 / −11 / −10 / −17% |
| 3440×1440 | `midnight` | 0.195 / 0.434 / 0.574 / 0.654 | 0.163 / 0.369 / 0.509 / 0.581 | −6 / −9 / −8 / −8% |
| 3440×1440 | `water_cave_lava` | 0.258 / 0.717 / 1.039 / 1.241 | 0.250 / 0.652 / 0.967 / 1.171 | −1 / −7 / −6 / −6% |

Composite falls by 21–37% on Medium and above. CPU Record rises by at most
0.011 ms. Device-local memory falls by 7.0 MiB at 1080p and 15.1 MiB at
3440×1440. Other GPUs and MoltenVK were not measured. Tile-based GPUs already
reject hidden fragments, so their gain may differ.

Skipping the fragment shader's `discard` for solid terrain without a prepass
was measured first (#574) and rejected. The median Opaque time changed by
−5% to −3% in `mountains`, but by +6% to +7% in `plains` and +8% to +9% in
`forest`, because of the extra commands and pipeline changes.

### Half-resolution follow-up (#385)

Superseded by [#575](#depth-prepass-and-ao-before-lighting-575). Kept as the
measurement record of that design.

Measured on Windows 11 x64, NVIDIA GeForce RTX 4070 Ti, Vulkan 1.4.357, MSVC
14.52 Release (`FT_VOX_GPU_PROFILING=1`, `FT_VOX_VALIDATION=0`), across **3
interleaved rounds** (`1920×1080`, `2560×1440`, `3440×1440` × `forest`, `dry`,
`midnight`, `water_cave_lava` × tiers 0–3), comparing Phase A (`ba9872f`),
pre-#385 `main` (`91f96d0`, which already includes Phase H's quarter-resolution
`m_bloom[1]`), and the #385 half-resolution ROP pass.

An initial full-resolution depth prepass + `EQUAL` + `imageStore` prototype
passed 33/35 `--strict` scenes, even with `layout(early_fragment_tests) in;`,
but exhibited intermittent equal-depth `imageStore` races (`1–7` px, `d=1..2`)
on double-sided cutout vegetation in `river_confluence`. It was replaced with
the deterministic half-resolution `RGBA16F` + `D32F` ROP pass described under
[Diffuse visibility and optical metadata](#diffuse-visibility-and-optical-metadata).

#### Memory results (all 3 extents pass ≤ +16 MiB vs Phase A)

| Extent | Phase A `local_bytes` | `main` (`91f96d0`) | #385 | vs `main` | vs Phase A (≤ +16 MiB) |
| --- | ---: | ---: | ---: | ---: | ---: |
| 1920×1080 | 523.19–559.19 MiB | 536.90–572.90 MiB | **527.05–563.05 MiB** | **−9.84 MiB** | **+3.87 MiB** (pass) |
| 2560×1440 | 600.30–636.30 MiB | 624.79–660.79 MiB | **606.04–642.04 MiB** | **−18.75 MiB** | **+5.74 MiB** (pass) |
| 3440×1440 | 662.22–698.22 MiB | 695.10–731.10 MiB | **669.93–705.93 MiB** | **−25.17 MiB** | **+7.71 MiB** (pass) |

Combined `PostStack::createTargets` allocation (excluding the fixed ~0.02 MiB
`m_lum*` chain):

| Extent | Phase A | `main` | #385 (`ind` + `depth` half) | Headroom vs 256 MiB |
| --- | ---: | ---: | ---: | ---: |
| 1920×1080 | 63.28 MiB | 76.14 MiB | **66.25 MiB** (−9.89 MiB) | 189.75 MiB |
| 2560×1440 | 112.50 MiB | 135.35 MiB | **117.77 MiB** (−17.58 MiB) | 138.23 MiB |
| 3440×1440 | 151.17 MiB | 181.88 MiB | **158.26 MiB** (−23.62 MiB) | **97.74 MiB** |

#### Frame-time results and trade-off

`3440×1440 dry` tiers 0–3 (`GPU Frame` p50 / p95 / p99 ms, 3-round medians):

| Tier | Phase A (`ba9872f`) | `main` (`91f96d0`) | #385 | vs Phase A (bound) | vs `main` |
| --- | ---: | ---: | ---: | ---: | ---: |
| Low (t0) | 1.190 / 2.042 / 2.298 | 1.267 / 1.664 / 1.701 | **1.247 / 1.540 / 1.663** | **+4.8 %** (1.309, pass) | **−1.6 %** |
| Medium (t1) | 1.528 / 1.924 / 1.943 | 1.720 / 2.134 / 2.279 | **1.820 / 2.252 / 2.401** | +19.1 % (1.680, **over**) | +5.8 % |
| High (t2) | 1.829 / 2.254 / 2.358 | 2.053 / 2.476 / 2.607 | **2.149 / 2.574 / 2.854** | +17.5 % (2.012, **over**) | +4.7 % |
| Cinematic (t3) | 1.932 / 2.372 / 2.507 | 2.137 / 2.569 / 2.687 | **2.229 / 2.652 / 2.845** | +15.3 % (2.126, **over**) | +4.3 % |

Across the 4 scenes × 4 tiers matrix, median `GPU Frame` p50 is `0.830`
(`+0.029 ms` vs `main`) at 1080p, `1.307` (`+0.005 ms`) at 1440p and `1.744`
(`+0.024 ms`) at 3440×1440. `Composite` sits within `+0.006..+0.012 ms` of
`main` (`0.072 / 0.124 / 0.165 ms` vs `0.062 / 0.113 / 0.159 ms`), and all
12/12 `Low` (`t0`) cells run faster than `main` (`−0.2 %` to `−8.1 %`) because
Pass 1 is skipped when SSAO is off. Peak `GPU Frame` p50 is `2.881 ms`
(`3440×1440 forest` Cinematic).

Note the baseline difference between #385 and earlier reports: the Phase D
table above flagged `dry` Cinematic (`2.061 → 2.347 ms`, bound `2.267 ms`)
while `dry` Medium passed (`1.596 → 1.749 ms`, bound `1.756 ms`), whereas
`benchmarks/results/rendering-phase-i.csv` flagged tiers 1–3 against Phase A.
In the #385 3-round run, `dry` Cinematic (`2.229 ms`) improves on Phase D's
`2.347 ms` (−0.118 ms) and falls inside Phase C's `2.267 ms` bound, while
`dry` Medium (`1.820 ms`) stays `+0.100 ms` above `main` (`1.720 ms`) and
`+0.140 ms` above Phase A's bound (`1.680 ms`), leaving `18/48` cells above
Phase A's 10 % p50 bound (vs `9/48` on `main`). The residual cost is the
second half-resolution geometry pass required in Vulkan 1.2+ to avoid both
full-resolution MRT memory and `imageStore` races. Max inter-round p50 spreads
were `48.96 % / 77.02 % / 0.83 %` (1080p), `49.86 % / 5.80 % / 3.91 %` (1440p)
and `1.04 % / 1.87 % / 9.08 %` (3440×1440); 1080p medians matched an earlier
independent run within `0.003 ms`.

#### Validation and visual pairs

On Windows with `FT_VOX_VALIDATION=1`, `test_render_helpers`,
`test_post_resize`, `test_mob_render` and `ft_vox_visual_tests --strict`
(35/35 scenes, `river_confluence` 3×, `ao_motion` ratio `1.000`, `641×359`
odd-extent checks) passed with zero renderer or synchronization validation
errors (only the 7 known RTSS swapchain hook VUIDs documented in
[vulkan-validation.md](vulkan-validation.md)). Matched-pair captures of 11
scenes against `main` (`91f96d0`) measured `MAE = 0.0001–0.0455 / 255` with no
golden reference updates required and no shoreline, sky or tag-boundary bleed.
Linux Vulkan and macOS/MoltenVK runtime verification remains unverified in this
environment.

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
Additionally, raw compressed pack entries are allocated before checking the
decoded pixel budget (unlimited default in `ResourcePackReader.hpp`), and mob
reloads do not enforce a single aggregate old+new CPU/GPU memory cap.
