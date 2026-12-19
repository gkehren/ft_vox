# Rendering V2 · Camera and screen-space correctness (#351)

## Coordinate contract

The game and streamer keep the existing Camera position. In perspective that is the render eye. In the isometric debug overview it is the focal point. The view and frame UBO use `renderEye()` and `renderFront()`. Orthographic clipping spans the focal plane plus or minus the render range even when the eye arm exceeds that range.

The camera uses right-handed view space, forward along −Z, and Vulkan depth in [0,1]. Scene passes use negative viewport height. Top-down UV maps to NDC as (2u−1, 1−2v). The positive-height shadow map keeps its own direct mapping. The near clip plane is row 2 in both cases. `depth.inc.glsl` owns the shader conversions and clear test. D32 clear is exactly 1.0. Orthographic depth is affine and the clip W for projecting distances is one. The sky and material view vectors are parallel in overview.

The overview intentionally uses analytic water reflections, flat sky direction, no perspective cascades, no observer fog, no underwater camera composite, no god rays and no SSAO. The long eye arm would otherwise drive haze and the focal voxel would classify an entire parallel projection as submerged. Settings remain intact when returning to perspective. Overview still uses projected water footprints, refraction and optical thickness. The shadow attachments retain their normal layout transitions. The overview skips the shadow draws for both terrain and mobs and bypasses volumetric cloud traversal.

## Corrections and bounds

* SSAO chooses a unit direction in view XY and projects that same direction into UV for both horizons. It retains tangent rejection, mid-bin samples, per-sample falloff and empty sky/offscreen behavior. Both passes select the same full-resolution depth texel even at odd sizes. Bilateral rejection applies before normalization, including at a distant silhouette. Debug normals encode XYZ in GBA.
* Receivers fade at the final split. The caster footprint and light-space depth budget are specified in [Vulkan graphics](vulkan-graphics.md#shadowpass-renderershadowpass). The old independent 160-block disk excluded valid casters. The new setting controls additional horizontal reach toward the light. The raster bias stays 1.75 constant and 2.5 slope. Dividing the receiver bias by the new light depth span keeps the world-space offset proportional to the texel footprint. No new residency or draw allocation.
* SSR rejects a whole hit if any of the four level-zero color contributors is clear, in front of water or outside thickness tolerance. Each of four optional roughness samples must independently pass the same test. Distortion retries at most four times and falls back to one exact opaque pixel. Geometric orientation controls interface side, shadow bias and eligibility. Shading normals cannot flip the interface. Caustics choose the smaller valid one-sided derivative on each axis, reject jumps of half a block or more and give zero weight to a missing or degenerate normal.
* The bloom quadratic joins the linear branch at threshold plus knee with matching value and slope. Film grain uses output pixels. Disabling dynamic boost freezes both god-ray gain and reach. Projecting the sun as a direction removes world translation. Depth barriers cover early and late fragment tests, including the synthetic depth clear in the post-resize fixture.

## GPU evidence

Windows, Ryzen 7 9800X3D, RTX 4070 Ti, Vulkan 1.4.357, MSVC 19.52 Release. The strict run passed all 35 reference scenes. The following measurements come from production shaders on the offscreen harness.

| Probe | Result |
|---|---|
| Perspective floor and wall at 640×360, 360×360, 840×360, 641×359 with live output resize | Encoded green 247 and 137 respectively. Flat AO 255, crease minimum 249, 249, 249, 247 |
| Receiver 200 blocks away, 9×9 center region | Cutting range from 280 to 160 raised summed red by 6276 |
| Overview zoom 8, 64, 512 | Eye maps to origin, focus depth 0.5. Explicitly disabled effects and automatic fallback produce identical frames |
| Constant sky, measured HDR luma 0.816709 | Red 199 and 199 at thresholds ±0.2%, 191 at double threshold |
| Frozen AO motion | Mean 1.068/255, p99 12/255, 0.080% above 20/255. Composited motion ratio 1.001 |
| God rays | Centroid distance 0.0127 from projected sun and 0.4096 from mirror |
| Water | Flat zero-displacement equality, submerged floor caustics, optical depth, Fresnel, transmitted sky and edge scenes passed. The 1080p water audit found 168053 SSR hot pixels at default wave strength and 126620 at 0.45 |

Only [sunset](../tests/visual-references/sunset.png) changed reference. [The previous image](https://github.com/gkehren/ft_vox/blob/ba9872f358a8331ec1ed88a64bf3b9da5b6d60bc/tests/visual-references/sunset.png) missed the low-sun shadow on foreground wood and leaves. Restoring only the old 16-block light-facing depth margin made the previous comparison pass. Restoring the old shaders alone still failed. No thresholds changed.

| Image | Mean absolute RGB difference | RMS | Pixels with any channel changing by >20/255 |
|---|---:|---:|---:|
| Sunset, reference | 0.02387 | 0.04491 | 16.964% |
| Mountains, High 1080p frame 0 | 0.00487 | 0.00706 | 0.036% |
| Water shore, High 1080p frame 0 | 0.00344 | 0.00682 | 0.176% |
| Underwater deep, High 1080p frame 0 | 0.00353 | 0.01116 | 0.810% |

Khronos synchronization validation found four clear-after-transition hazards in the standalone resize fixture before its barrier fix. The A→B→A format and extent test then passed cleanly. The strict run reported the [known RTSS startup errors](vulkan-validation.md) (seven reports across two VUIDs) and no validation errors after device/swapchain setup. No overlay configuration was changed. Linux and MoltenVK were not exercised.

## Phase B review retest

The overview water filter now uses world units per output pixel. The small wave octaves retain their existing footprint limits. The base swell fades between 1.25 and 2.5 blocks per pixel and the specular lobe broadens between 0.25 and 2.5 blocks per pixel. The overview skips the perspective distance-based offshore transition. Valid opaque floors still provide optical thickness. Clear depth already gives the deep-water column and no floor color. This keeps the transition tied to the available seabed geometry instead of the artificial eye position.

The overview sky uses analytic radiance and writes a zero god-ray source. It bypasses cloud traversal, stars and discs. Parallel views of the same direction and time produced identical sky bytes when the artificial eye crossed the cloud layer. Full per-pixel orthographic cloud origins are tracked in #355. Perspective cloud traversal retains its existing path.

WorldRenderer builds cascades and prepares shadow instances only when perspective directional shadows are active. It keeps the shadow-map clear and layout transitions through all modes. The test switched perspective → isometric twice in a scene with water and a mob. It observed opaque mob visibility, zero terrain and mob shadow commands in the overview, and restored mob shadow commands upon returning to perspective. Overview water and sky captures were inspected at zoom 8, 64 and 512.

### Semantic tests on the production Vulkan pipeline

| Check | Result |
|---|---|
| Caustics at a fixed High preset | The floor changes when caustics alone are enabled. The middle of the submerged wall stays within one red code value. A 1×1 floor projection with no compatible derivative stays bit-identical. Temporarily skipping normal gating in a separately compiled SPIR-V copy failed both the wall and degenerate probes. |
| Water color footprints at 640×360 and 641×359 | HDR diagnostics observe successful SSR, analytic fallback, excluded roughness taps, successful refraction and exact undistorted fallback. Clear, foreground and excessive depth step reasons all occur. Temporarily disabling the common footprint guard in a separate SPIR-V copy failed at both extents. |
| Low sun caster extrusion | At cascade distance 280, sun direction proportional to (−1, 0.08, 0), changing extra reach from 0/16 to 160 blocks changed center red from 94/94 to 58. The candidate is resident beyond the padded receiver disk. A separate 160/280 cutoff probe and a crossing of the first cascade boundary passed. |
| Regression suite | All 35 strict reference scenes, SSAO motion, water surface terms, god-ray alignment and ten targeted CTests passed. The strict run and extent/format resize used Khronos synchronization validation. Windows and RTX 4070 Ti only. Linux and MoltenVK were unavailable. |

The only strict-run Vulkan reports were the RTSS startup VUIDs 01778 and 02275. They describe transfer/storage usage inherited by the injected sRGB swapchain and image views, and occur before the renderer is initialized. No synchronization hazard was reported. The stand-alone A→B→A format and extent resize test passed without these startup reports.

### Isolated performance campaign

Release builds from clean `ba9872f358a8` (control) and `0fc45c5070f3` (candidate). The earlier experimental campaign included concurrent compilation. This retest supersedes it for the merge decision. The host, pack, GPU, driver, quality settings and capture protocol were held fixed. Runs started after compilation and validation finished. Each workload used three pairs in AB, BA, AB order. The live flight uses seed 42, 512-block distance, 1920×1080, VSync off, 5 s warmup and 15 s sampled. Offscreen numbers use 30 warmup and 200 measured frames per preset. Timings are in milliseconds unless marked as FPS.

The live report gives full Streaming and Record CPU scopes and submitted commands by cascade. Separate selection time and unique retained chunk counts per cascade are unavailable in the shared baseline counters. The offscreen candidate counts measure the broad phase. Live total indirect peak bounds the per-cascade command count and runtime logs were checked for truncation against the 65,536-command shadow limit.

### Live medians

| Metric | Baseline | Candidate |
|---|---:|---:|
| FPS | 466.161 | 412.662 |
| FPS 1% | 199.525 | 183.891 |
| Frame | 1.545 / 4.481 / 5.012 | 1.769 / 4.990 / 5.438 |
| GPU | 1.629 | 1.852 |
| Shadow | 0.438 | 0.789 |
| Streaming | 0.782 | 0.839 |
| Record | 0.306 | 0.361 |
| Record percentiles | 0.299 / 0.400 / 0.444 | 0.356 / 0.465 / 0.514 |
| Indirect peak | 12194.000 | 16764.000 |
| Cascade 0 commands | 1046.500 | 1048.940 |
| Cascade 1 commands | 1999.560 | 2836.560 |
| Cascade 2 commands | 2205.040 | 5125.780 |

The live slowdown was present in all three pairs. Average FPS by pair was 497.659 → 412.662, 466.161 → 412.648 and 465.047 → 412.968. The median fell 11.5%. Shadow mean increased 0.351 ms. Cascade 2 rose by about 2,921 submitted indirect commands per frame, while cascade 0 stayed effectively flat. Maximum combined indirect demand across all candidate live runs was 16,772. No run logged capacity truncation.

The original 1080p High Water Shore p99 shift of 2.579 → 5.132 ms did not reproduce. The isolated retest measured 1.488 → 1.722 ms, within the #350 margin. The nine offscreen comparisons passed the manifest compatibility checks. The table below lists the 23 intervals that still crossed review margins when comparing the median of three runs. Long-tail flags span several passes. They should be investigated independently from the confirmed cost of extra live shadow work.

The isolated campaign is the Phase B performance reference. It measured an 11.5% drop in average FPS, an 80.1% increase in mean Shadow GPU time, a 13.7% increase in mean GPU time, an 8.5% increase in frame p99 and a 132.5% increase in cascade 2 commands. Review recommended accepting this temporary cost to retain the corrected coverage; the maintainer accepted it and Phase B merged on main (`a17b41a`). Phase C then focused on the third cascade, aiming to bring mean Shadow GPU time toward 0.438 ms while preserving the caster coverage and semantic tests — see [Rendering V2 pass work](rendering-pass-work.md) for the completed Phase C campaign. [GPU Optimization #352](https://github.com/gkehren/ft_vox/issues/352)

The static overview captures check appearance at zooms 8, 64 and 512. Wave height (`waveH`) still modulated foam without the same overall attenuation as the wave normals, and the procedural `foamNoise` frequencies were not filtered by projected footprint, so subpixel foam could flicker when zoomed far out. Water V2 (#356, since shipped) filters normals, wave height and foam together and validates deterministic orthographic time sequences at all three zooms while preserving perspective behavior and greedy mesh continuity — see [Water V2](rendering-water.md). [Water V2 #356](https://github.com/gkehren/ft_vox/issues/356)

### Offscreen High tier

| Resolution | Scene | High GPU frame p50 / p95 / p99 | High Shadow p50 | Candidate chunks |
|---|---|---|---|---|
| 1920×1080 | mountains | 1.288 / 1.679 / 1.779 → 1.301 / 1.478 / 1.776 | 0.492 → 0.486 | 305 → 361 |
| 1920×1080 | underwater_deep | 0.559 / 0.563 / 0.771 → 0.566 / 0.570 / 0.786 | 0.066 → 0.066 | 81 → 81 |
| 1920×1080 | water_shore | 1.215 / 1.439 / 1.488 → 1.239 / 1.498 / 1.722 | 0.266 → 0.282 | 169 → 169 |
| 2560×1440 | water_shore | 1.863 / 2.151 / 2.382 → 1.892 / 2.387 / 2.613 | 0.262 → 0.276 | 169 → 169 |
| 3440×1440 | water_shore | 2.430 / 3.026 / 3.320 → 2.461 / 2.926 / 3.059 | 0.247 → 0.263 | 169 → 169 |

### Offscreen review flags across all tiers

| Resolution | Scene | Tier | Metric | Percentile | Before → after (ms) |
|---|---|---|---|---|---|
| 1920×1080 | mountains | Medium | Shadow | p95 | 0.436 → 0.643 |
| 1920×1080 | water_shore | High | Opaque | p95 | 0.417 → 0.633 |
| 2560×1440 | water_shore | Low | Sky | p95 | 0.103 → 0.374 |
| 2560×1440 | water_shore | Low | Sky | p99 | 0.104 → 0.399 |
| 2560×1440 | water_shore | Medium | Sky | p95 | 0.099 → 0.494 |
| 2560×1440 | water_shore | Medium | Sky | p99 | 0.101 → 0.528 |
| 2560×1440 | water_shore | High | Opaque | p95 | 0.673 → 1.105 |
| 2560×1440 | water_shore | High | Opaque | p99 | 0.916 → 1.297 |
| 2560×1440 | water_shore | High | Post | p95 | 0.556 → 0.763 |
| 2560×1440 | water_shore | High | SSAO | p95 | 0.350 → 0.543 |
| 2560×1440 | water_shore | High | SSAO | p99 | 0.557 → 0.748 |
| 2560×1440 | water_shore | High | Sky | p99 | 0.100 → 0.528 |
| 2560×1440 | water_shore | Cinematic | Sky | p95 | 0.298 → 0.358 |
| 3440×1440 | water_shore | Low | CPU Record | p99 | 0.141 → 0.196 |
| 3440×1440 | water_shore | Low | GPU Frame | p95 | 1.583 → 1.939 |
| 3440×1440 | water_shore | Low | Opaque | p95 | 0.893 → 1.281 |
| 3440×1440 | water_shore | Medium | CPU Record | p99 | 0.160 → 0.250 |
| 3440×1440 | water_shore | Medium | Opaque | p95 | 0.879 → 1.166 |
| 3440×1440 | water_shore | Medium | Opaque | p99 | 0.887 → 1.207 |
| 3440×1440 | water_shore | High | Sky | p99 | 0.137 → 0.353 |
| 3440×1440 | water_shore | Cinematic | SSAO | p95 | 0.611 → 0.866 |
| 3440×1440 | water_shore | Cinematic | Sky | p95 | 0.137 → 0.396 |
| 3440×1440 | water_shore | Cinematic | Water | p95 | 0.598 → 0.772 |

### Reproduction

Build Release targets ft_vox, ft_vox_visual_tests, test_render_helpers and test_post_resize. Run from the repository root with the Khronos layer discoverable. Use the same binaries and settings for both revisions.

```powershell
$visual = "build/tests/Release/ft_vox_visual_tests.exe"
$env:FT_VOX_VALIDATION = "1"
$env:VK_LAYER_VALIDATE_SYNC = "1"
& $visual --strict --out build/strict
& $visual --strict --scene screen_space --scene water_surface_terms
ctest --test-dir build -C Release -R "RenderHelpers|PostResizeFormats" --output-on-failure
$env:FT_VOX_VALIDATION = "0"
$env:FT_VOX_GPU_PROFILING = "1"
& $visual --water-audit --out build/water
& $visual --rendering-baseline --scene mountains --scene water_shore --scene underwater_deep --out build/three
& $visual --rendering-baseline --no-png --scene water_shore --out build/shore
& $visual --rendering-baseline --no-png --scene water_shore --audit-1440 --out build/shore1440
& $visual --rendering-baseline --no-png --scene water_shore --ultrawide --out build/shoreWide
& build/Release/ft_vox.exe --seed 42 --benchmark 15 --benchmark-warmup 5 --vsync off
```
