# Rendering V2 · Camera and screen-space correctness (#351)

## Coordinate contract

The game and streamer keep the existing Camera position. In perspective that is the render eye. In the isometric debug overview it is the focal point. The view and frame UBO use `renderEye()` and `renderFront()`. Orthographic clipping spans the focal plane plus or minus the render range even when the eye arm exceeds that range.

The camera uses right-handed view space, forward along −Z, and Vulkan depth in [0,1]. Scene passes use negative viewport height. Top-down UV maps to NDC as (2u−1, 1−2v). The positive-height shadow map keeps its own direct mapping. The near clip plane is row 2 in both cases. `depth.inc.glsl` owns the shader conversions and clear test. D32 clear is exactly 1.0. Orthographic depth is affine and the clip W for projecting distances is one. The sky and material view vectors are parallel in overview.

The overview intentionally uses analytic water reflections, flat sky direction, no perspective cascades, no observer fog, no underwater camera composite, no god rays and no SSAO. The long eye arm would otherwise drive haze and the focal voxel would classify an entire parallel projection as submerged. Settings remain intact when returning to perspective. Overview still uses projected water footprints, refraction and optical thickness. The shadow attachments retain their normal layout transitions.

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

## Cost and review decision

These are **experimental** paired measurements for #351, outside the official #350 references. Same Windows host and driver 2605432832, default pack CRC32 3008251139, generation 11, validation off. The initial 1080p control was built from clean ba9872f. Repeats used the preceding #350 build labeled 25a9269 dirty. Its tracked source, shaders and tests at that revision match ba9872f. Candidate builds report ba9872f dirty. The control binaries and their manifests were retained locally. Some samples overlapped CPU compilation. Tail measurements vary across unrelated passes and cannot establish the cause of an individual spike.

The offscreen runs used 30 warmup and 200 measured frames per preset, alternating control/candidate order across three pairs. Values below are medians of the three per-run percentiles in milliseconds. Each cell gives before → after. Width 1920 means 1080p, widths 2560 and 3440 mean 1440p. The shore rows use the dedicated shore-only repeats. Mountains and underwater use the three-scene repeats. No median per-view device-local allocation increase. The mountain caster list grew from 305 to 361 resident chunks.

No offscreen median p50 crosses the #350 review margins. Several p95 and p99 values do. In particular the 1080p High shore frame p99 rose from 2.579 to 5.132 ms. The tables retain the flags even when a neighboring scope or run moved in the opposite direction. These results call for reviewer assessment before merge. The visible benefit is shadow coverage past the previous cap and at low sun, plus safe filtering at silhouettes. Reducing Cascade far limits the main extra work. Track caster efficiency and isolated timing retests under Rendering V2 #352, with final budget review in #358. No performance exception is assumed.

The live seed-42 flight at 1920×1080 with distance 512, VSync off, 5 s warmup and 15 s measured was repeated in three alternating pairs. Median average FPS fell from 520.3 to 446.3 (−14.2%). The wider caster volume costs measurable time in a streamed world. The fixed-area captures alone understate that cost.

| Live metric, ms | Control | Candidate |
|---|---:|---:|
| Frame p50 / p95 / p99 | 1.625 / 3.917 / 4.229 | 1.803 / 4.513 / 4.942 |
| GPU mean | 1.576 | 1.818 |
| Shadow mean | 0.368 | 0.711 |
| Streaming CPU mean | 0.454 | 0.574 |
| Record CPU mean | 0.269 | 0.312 |

### Reproduction

Build Release targets ft_vox, ft_vox_visual_tests, test_render_helpers and test_post_resize. Run from the repository root with the Khronos layer discoverable. Use the same binaries and settings for both revisions.

```powershell
$visual = "build/tests/Release/ft_vox_visual_tests.exe"
$env:FT_VOX_VALIDATION = "1"
$env:VK_LAYER_ENABLES = "VK_VALIDATION_FEATURE_ENABLE_SYNCHRONIZATION_VALIDATION_EXT"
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

### Offscreen medians

| Scene and width | Tier | GPU frame p50 | p95 | p99 | Shadow p50 | Water p50 | SSAO p50 | CPU record p50 |
|---|---|---:|---:|---:|---:|---:|---:|---:|
| mountains 1920 | Low | 1.073→1.135 | 1.938→2.706 | 2.393→3.276 | 0.415→0.458 | 0.048→0.047 | off | 0.109→0.132 |
| mountains 1920 | Medium | 1.161→1.220 | 1.465→1.772 | 1.524→2.254 | 0.417→0.460 | 0.046→0.046 | 0.062→0.062 | 0.124→0.142 |
| mountains 1920 | High | 1.286→1.300 | 1.576→2.070 | 1.708→2.202 | 0.491→0.486 | 0.047→0.046 | 0.093→0.092 | 0.129→0.148 |
| mountains 1920 | Cinematic | 1.323→1.331 | 1.581→2.168 | 1.612→2.365 | 0.491→0.487 | 0.047→0.046 | 0.116→0.114 | 0.136→0.146 |
| underwater_deep 1920 | Low | 0.302→0.302 | 0.307→0.313 | 0.315→0.329 | 0.033→0.032 | 0.098→0.094 | off | 0.085→0.085 |
| underwater_deep 1920 | Medium | 0.461→0.464 | 0.465→0.719 | 0.468→1.064 | 0.034→0.034 | 0.116→0.112 | 0.085→0.085 | 0.109→0.121 |
| underwater_deep 1920 | High | 0.556→0.565 | 0.563→0.880 | 0.566→1.123 | 0.066→0.066 | 0.117→0.114 | 0.130→0.130 | 0.111→0.125 |
| underwater_deep 1920 | Cinematic | 0.609→0.616 | 0.615→0.884 | 0.621→0.999 | 0.067→0.067 | 0.117→0.114 | 0.165→0.164 | 0.113→0.131 |
| water_shore 1920 | Low | 0.736→0.768 | 0.746→0.777 | 0.757→0.787 | 0.144→0.152 | 0.086→0.086 | off | 0.088→0.089 |
| water_shore 1920 | Medium | 0.914→0.946 | 0.922→0.955 | 0.939→0.958 | 0.145→0.152 | 0.093→0.095 | 0.106→0.109 | 0.108→0.108 |
| water_shore 1920 | High | 1.367→1.224 | 2.398→2.412 | 2.579→5.132 | 0.262→0.277 | 0.183→0.161 | 0.178→0.177 | 0.111→0.113 |
| water_shore 1920 | Cinematic | 1.333→1.326 | 5.748→5.532 | 6.251→6.097 | 0.261→0.276 | 0.242→0.200 | 0.231→0.228 | 0.126→0.123 |
| water_shore 2560 | Low | 1.129→1.228 | 2.315→2.366 | 2.496→2.434 | 0.144→0.153 | 0.142→0.146 | off | 0.090→0.091 |
| water_shore 2560 | Medium | 1.446→1.495 | 2.635→2.687 | 2.809→2.691 | 0.144→0.151 | 0.156→0.160 | 0.207→0.207 | 0.108→0.109 |
| water_shore 2560 | High | 1.867→1.886 | 3.883→4.012 | 4.137→4.334 | 0.261→0.276 | 0.289→0.259 | 0.348→0.344 | 0.128→0.117 |
| water_shore 2560 | Cinematic | 2.081→2.063 | 4.201→4.190 | 4.395→4.482 | 0.261→0.276 | 0.379→0.321 | 0.452→0.443 | 0.128→0.132 |
| water_shore 3440 | Low | 1.552→1.560 | 1.895→1.967 | 2.160→2.085 | 0.142→0.149 | 0.253→0.255 | off | 0.090→0.091 |
| water_shore 3440 | Medium | 1.913→1.978 | 2.285→2.403 | 2.425→2.518 | 0.142→0.149 | 0.267→0.275 | 0.268→0.270 | 0.109→0.109 |
| water_shore 3440 | High | 2.427→2.451 | 3.298→3.381 | 3.448→3.621 | 0.247→0.264 | 0.450→0.412 | 0.458→0.456 | 0.121→0.119 |
| water_shore 3440 | Cinematic | 2.711→2.712 | 3.787→3.775 | 3.903→3.877 | 0.247→0.264 | 0.570→0.499 | 0.594→0.588 | 0.123→0.127 |

### Review flags after repeats

| Scene and width | Tier | Interval | Percentile | Before → after (ms) |
|---|---|---|---|---:|
| mountains 1920 | Low | CPU Record | p99 | 0.166→0.225 |
| mountains 1920 | Low | GPU Frame | p95 | 1.938→2.706 |
| mountains 1920 | Low | GPU Frame | p99 | 2.393→3.276 |
| mountains 1920 | Low | Opaque | p95 | 0.745→0.902 |
| mountains 1920 | Low | Shadow | p99 | 0.875→1.382 |
| mountains 1920 | Low | Sky | p95 | 0.132→0.270 |
| mountains 1920 | Low | Sky | p99 | 0.136→0.419 |
| mountains 1920 | Medium | CPU Record | p99 | 0.197→0.270 |
| mountains 1920 | Medium | GPU Frame | p95 | 1.465→1.772 |
| mountains 1920 | Medium | GPU Frame | p99 | 1.524→2.254 |
| mountains 1920 | Medium | Opaque | p95 | 0.426→0.724 |
| mountains 1920 | Medium | Opaque | p99 | 0.428→1.004 |
| mountains 1920 | Medium | Shadow | p95 | 0.424→0.769 |
| mountains 1920 | Medium | Shadow | p99 | 0.439→0.973 |
| mountains 1920 | High | Composite | p95 | 0.028→0.339 |
| mountains 1920 | High | Composite | p99 | 0.028→0.687 |
| mountains 1920 | High | GPU Frame | p95 | 1.576→2.070 |
| mountains 1920 | High | GPU Frame | p99 | 1.708→2.202 |
| mountains 1920 | High | Opaque | p95 | 0.433→0.884 |
| mountains 1920 | High | Opaque | p99 | 0.461→1.036 |
| mountains 1920 | High | Post | p95 | 0.218→0.554 |
| mountains 1920 | High | Post | p99 | 0.526→0.862 |
| mountains 1920 | High | Shadow | p95 | 0.499→0.896 |
| mountains 1920 | High | Shadow | p99 | 0.521→1.046 |
| mountains 1920 | Cinematic | GPU Frame | p95 | 1.581→2.168 |
| mountains 1920 | Cinematic | GPU Frame | p99 | 1.612→2.365 |
| mountains 1920 | Cinematic | Opaque | p95 | 0.433→0.910 |
| mountains 1920 | Cinematic | Opaque | p99 | 0.447→1.103 |
| mountains 1920 | Cinematic | Post | p95 | 0.251→0.520 |
| mountains 1920 | Cinematic | Post | p99 | 0.523→0.973 |
| mountains 1920 | Cinematic | Shadow | p95 | 0.501→0.971 |
| mountains 1920 | Cinematic | Shadow | p99 | 0.510→1.150 |
| underwater_deep 1920 | Medium | Composite | p95 | 0.051→0.104 |
| underwater_deep 1920 | Medium | Composite | p99 | 0.052→0.105 |
| underwater_deep 1920 | Medium | GPU Frame | p95 | 0.465→0.719 |
| underwater_deep 1920 | Medium | GPU Frame | p99 | 0.468→1.064 |
| underwater_deep 1920 | Medium | Post | p95 | 0.207→0.466 |
| underwater_deep 1920 | Medium | Post | p99 | 0.210→0.808 |
| underwater_deep 1920 | High | GPU Frame | p95 | 0.563→0.880 |
| underwater_deep 1920 | High | GPU Frame | p99 | 0.566→1.123 |
| underwater_deep 1920 | High | Post | p95 | 0.269→0.588 |
| underwater_deep 1920 | High | Post | p99 | 0.271→0.827 |
| underwater_deep 1920 | High | SSAO | p95 | 0.133→0.438 |
| underwater_deep 1920 | High | SSAO | p99 | 0.134→0.673 |
| underwater_deep 1920 | Cinematic | GPU Frame | p95 | 0.615→0.884 |
| underwater_deep 1920 | Cinematic | GPU Frame | p99 | 0.621→0.999 |
| underwater_deep 1920 | Cinematic | Post | p95 | 0.322→0.591 |
| underwater_deep 1920 | Cinematic | Post | p99 | 0.326→0.706 |
| underwater_deep 1920 | Cinematic | SSAO | p95 | 0.168→0.431 |
| underwater_deep 1920 | Cinematic | SSAO | p99 | 0.169→0.546 |
| water_shore 1920 | High | GPU Frame | p99 | 2.579→5.132 |
| water_shore 1920 | High | Opaque | p95 | 0.411→0.719 |
| water_shore 1920 | High | Opaque | p99 | 0.417→1.246 |
| water_shore 1920 | High | Sky | p99 | 0.061→0.432 |
| water_shore 1920 | Cinematic | Post | p95 | 0.830→1.229 |
| water_shore 2560 | Low | Sky | p95 | 0.102→0.383 |
| water_shore 2560 | Low | Sky | p99 | 0.103→1.280 |
| water_shore 2560 | Medium | Sky | p95 | 0.099→1.272 |
| water_shore 2560 | Medium | Sky | p99 | 0.100→1.276 |
| water_shore 2560 | High | Sky | p95 | 0.099→0.361 |
| water_shore 2560 | High | Sky | p99 | 0.100→1.493 |
| water_shore 2560 | High | Water | p95 | 0.294→0.531 |
| water_shore 2560 | High | Water | p99 | 0.298→1.433 |
| water_shore 3440 | Medium | Opaque | p95 | 0.866→1.327 |
| water_shore 3440 | Medium | Opaque | p99 | 0.870→1.436 |
| water_shore 3440 | Cinematic | Sky | p99 | 0.502→0.640 |
