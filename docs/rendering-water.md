# Water V2 · Rendering Phase G · #356

[Watch the gallery](images/rendering-water/gallery.mp4) · [Travel and grazing views](images/rendering-water/travel.mp4) · [Orthographic motion](images/rendering-water/overview.mp4) · [Before and after](images/rendering-water/comparison.jpg)

![Lake, torrent, ocean, marsh, glacial water, cave pool, generated reach, reflection edge and underwater floor](images/rendering-water/gallery.jpg)

Read across each row. Five matched profiles use the audit lake under the same camera and light. The harness changes only the published drainage and biome inputs for these profiles. The last four views show a sealed pool, the generated stepped river, the grazing reflection fixture and the underwater floor. The generated reach checks flow direction and water-pixel coverage inside a visible channel ROI against an identical render with a neutral grid. The travel reel follows the shore, flight, grazing and submerged cameras.

![Shore, moonlit flight, grazing and underwater](images/rendering-water/travel.jpg)

## From drainage to radiance

The existing river rasterizer writes the winning reach at four local lattice points per chunk (X and Z each 0 or 8). A terminal node marks still water. Submerged continuations that claim the sea stage clear any earlier inland flow in that cell so the ocean profile owns the mouth. A moving reach carries its normalized downstream axis scaled by clamp(50 + 4 × elevation drop, 50, 127) and rounded into two signed bytes. This approximates flow energy along the reach. It cannot resolve each meander or a channel narrower than the sampling pitch. The three-byte record adds 12 bytes per WorldChunk. It resets on reuse and never affects voxels, simulation, persistence or packets.

RenderWorldBridge reads a 17×17 grid from readable chunks using floor division, including at negative coordinates. Each point combines flow, ocean versus basin and glacial versus marsh weights. Heights missing from legacy or replica columns, absent chunks and ordinary inland columns give a neutral sample. The grid uses the camera center even in isometric mode. Four bilinear taps blend across chunks and mesh LODs. Influence fades between 40 and 56 blocks along the larger horizontal offset, before the grid recenters. Distant water uses the generic model. Newly published data can change an initially neutral sample. The grid costs 289 bounded lookups per frame and 4,624 extra bytes per frame uniform, within a 5,248-byte block.

The surface stays flat. Two travelling components weight fixed phases by signed current, avoiding phase drift when the flow changes. Analytic cubic noise slopes reuse four corner hashes per octave. Lake waves and foam are quieter, sea swell broader, marsh water absorbs blue more strongly and cold mineral water scatters more light. Local skylight suppresses outdoor influences in caves. Block lighting still contributes. Foam follows vertical separation and wave height on top faces. Orthographic height follows the normal fade and both foam frequencies converge to their means as their projected features become subpixel.

The shared medium uses the surface region above water and the eye region below. Both paths clamp optical distance to 64 blocks and preserve warm lava transmission. Opaque history precedes air. The water surface applies air after reflection and transmission for an observer above water. The underside leaves extinction to the submerged composite. Caustics require diffuse material, positive depth below water, sky access, sun and a valid upward normal from unfiltered depth. The depth-derived normal uses consistent texel centers even for a fractional refracted color tap. Above water, caustics use the refracted floor position with cloud and directional visibility. Below water they use the live floor, local surface scan, cloud shade and AO; the composite does not sample directional shadow maps, so a directional-only cast shadow on an otherwise open floor may differ. Both paths add the caustic term to the floor radiance before attenuating the floor-to-eye path. Unknown surface, sky, lava, boundary pixels and degenerate normals receive no submerged caustics.

## Reflection decisions

*Water SSR march step/range values per tier are owned by the master preset
table in [rendering-v2.md](rendering-v2.md#what-the-timestamps-cover); this
table owns the qualitative reflection and caustics behavior per tier (rough
tap counts are water-domain detail, not preset work limits).*

| Tier | Reflection | Caustics |
|---|---|---|
| Low | Shared sky and projected clouds (no SSR march) | Off |
| Medium | Same fallback, directional shadows (no SSR march) | Submerged floor |
| High | SSR march enabled, two rough taps | Both sides |
| Cinematic | SSR march enabled, four rough taps | Both sides with finer ridges |
| Performance | Shared sky and projected clouds (no SSR march, 2 cascades, 1 receiver tap) | Off |

Project the ray once, compare homogeneous depth against current opaque depth, then bisect the first crossing five times. Reject bad crossings immediately. A step that lands on sky is a miss, not the end of the ray, so geometry behind a gap still reflects (issue #571). Cinematic takes every second step while it sees sky. On `water_deep_horizon`, where most rays see only sky, this adds about 0.07 ms to the Water pass on High and Cinematic at 1080p (RTX 4070 Ti). Every bilinear tap checks all four depths for sky, foreground and discontinuities. Reflections also reject points below the water plane. Edge distance, hit thickness, range, horizon angle and missing rough taps reduce confidence. Refraction retains four attempts with exact-texel fallback. The smooth cloud projection is shared with the sky model. Missing offscreen or occluded detail and thin objects skipped between coarse probes remain screen-space limitations.

A full D32 min pyramid would add about one third of the depth image beyond level zero (2.64, 4.69 and 6.30 MiB at the three resolutions), plus generation and barriers before the pass. The measured first-crossing approach keeps a single depth level and adds no image or dispatch. This is a cost estimate for Hi-Z, not a measured implementation. There is no temporal history. Future reuse would require reprojection, depth and surface rejection and reset on cuts, world changes or resize.

Graphics > Water exposes normals, distance, Fresnel, SSR confidence, three footprint diagnostics, current, water type, foam and medium. The same indices 1 through 11 work with `FT_VOX_WATER_DEBUG`. Current encodes signed X/Z in red/green and speed in blue. Type uses red for flow, green for basin, yellow for marsh and blue for sea or ice. Medium shows underside, sky access and scatter buildup.

## Motion and regression evidence

![Fixed, panning and foam views at zoom 8, 64 and 512](images/rendering-water/overview.jpg)

Use `ft_vox_visual_tests --scene water_motion --out build/water-motion`. Each of 20 paths captures 48 frames at 640×360 and 24 fps. The overview columns are zoom 8, 64 and 512. The rows hold position, pan six blocks and isolate fixed-camera foam. Film grain is off for these views. The wide view shows the finite fixture boundary. The near bank breathes with the waves. No persistent line appeared at greedy mesh joins. Mean absolute adjacent-frame grayscale deltas for the full diagnostic frames were 0.0810, 0.0569 and 0.00018 on a 0–255 scale. At 512 only eight pixels varied by more than five levels across the sequence. This includes other animated geometry outside the water mask.

The [review sheet](images/rendering-water/comparison.jpg) pairs previous references on the left with new renders on the right. From the top, shore, grazing, horizon and reflection edge change with the wave slopes and roughness. The two underwater scenes lose bright wash on distant and poorly lit surfaces. The deep cave lake and basin retain local emission with quieter contact foam. Flight shows stronger moon glints. Only these nine references were regenerated. Tolerances are unchanged.

The Windows Release strict run passed 35 scenes and semantic checks. The validation layer logged the seven [known overlay startup messages](vulkan-validation.md) for 01778 and 02275. The validation-enabled A/B/A resize test passed cleanly. All 32 modules passed spirv-val for Vulkan 1.2. The water audit returned zero errors. Frozen strafe mean image error with SSR enabled / disabled was 0.02298 / 0.02185 at default strength and 0.02288 / 0.02208 at 0.25. The audit disables floor caustics for that comparison. Wall red delta was zero. Both 640×360 and 641×359 exercised accepted and rejected footprints.

The gallery, travel and overview reels and all nine comparison pairs were recaptured on the RTX 4070 Ti at 33e7ecd. Only underwater and underwater_deep changed relative to the initial Phase G references. Attenuating the floor contribution along the water path reduces distant highlights while retaining nearby detail. The timing CSV below still records the original Phase G experiment.

The review fixture measured a maximum wall delta of one level at both resolutions. Mean red floor deltas above / below were 6.38 / 6.08 at 640×360 and 6.59 / 6.33 at 641×359. All 1,081 visible channel pixels exhibited flow with the generated grid, and zero did with the neutral grid. Mean XZ current was (0.575, −0.621).

Run `ft_vox_visual_tests --scene water_review` for the targeted semantic check at 640×360 and 641×359. It compares caustics on/off on an obliquely refracted vertical wall and on a horizontal floor from both sides of the waterline, and verifies visible generated downstream flow with a neutral-grid witness. It neither needs nor updates any reference images and also accepts the production SDR UNORM fallback. The full strict golden campaign still requires the canonical sRGB target.

### CPU grid collection

The game's CPU profiler records `Water grid` under `UpdateUBO` and nests `Water grid lock` inside it. The game benchmark's text report prints p50/p95/p99 and collection sample count separately from `Record`; lock acquisition is already included in collection and must not be added again. When the scope was not sampled no grid statistics are printed. Neither the old archive nor the static visual benchmark measures those costs during streaming.

For a fresh comparison record the two clean SHAs, seed, fixed settings (view distance, quality, VSync), hardware and driver. Use disposable worlds, one preset and matched start/camera for both builds: a settled water view, the same view aimed at dry land or sky, and a repeated flight across chunk boundaries. For example, use the generated stepped reach in this document and replay the same path from the same start, then repeat with the camera pointed away from the water. Use the in-game benchmark for CPU scope/tail data and retain the whole report for each run. Alternate runs (A/B, B/A, A/B). Keep warmup and measurement windows identical; record row counts, frames p95/p99, queue activity, and compare the total grid and nested lock scopes where present. The pre-water main has no grid samples; absence is not a measured zero. Review frame tails as well as mean cost before deciding whether to defer collection or cache it by publication.

## GPU measurements

[All tiers and p50/p95/p99](images/rendering-water/timings.csv) include frame, Water, Post, nested Composite, CPU Record and device-local bytes. One targeted experimental pair per resolution used an archive of 89e6965 (unknown Git ID in its manifest) and the working tree, Windows Release MSVC, Ryzen 7 9800X3D, RTX 4070 Ti, validation off. Schema 2 views matched exactly. Each used 30 warmup and 200 measured frames with no timed readback. CPU Record excludes grid collection and world streaming. No separate streaming timing was taken. These runs do not establish new official budgets.

Each cell shows control / Phase G p50 milliseconds. Widths 1920, 2560 and 3440 correspond to heights 1080, 1440 and 1440.

| Width | Scene | Tier | Water | Post | GPU frame |
|---|---|---|---|---|---|
| 1920 | water_shore | High | 0.200 / 0.185 | 0.348 / 0.348 | 1.368 / 1.356 |
| 1920 | water_shore | Cinematic | 0.245 / 0.218 | 0.419 / 0.418 | 1.486 / 1.458 |
| 1920 | water_shallow_top | High | 0.315 / 0.327 | 0.474 / 0.475 | 1.056 / 1.069 |
| 1920 | water_shallow_top | Cinematic | 0.339 / 0.338 | 0.577 / 0.578 | 1.183 / 1.183 |
| 1920 | underwater_deep | High | 0.136 / 0.143 | 0.284 / 0.298 | 0.610 / 0.632 |
| 1920 | underwater_deep | Cinematic | 0.135 / 0.144 | 0.334 / 0.351 | 0.661 / 0.686 |
| 2560 | water_shore | High | 0.312 / 0.292 | 0.642 / 0.641 | 2.098 / 2.076 |
| 2560 | water_shore | Cinematic | 0.387 / 0.342 | 0.772 / 0.770 | 2.304 / 2.254 |
| 2560 | water_shallow_top | High | 0.538 / 0.564 | 0.864 / 0.865 | 1.821 / 1.848 |
| 2560 | water_shallow_top | Cinematic | 0.580 / 0.590 | 1.062 / 1.063 | 2.061 / 2.071 |
| 2560 | underwater_deep | High | 0.227 / 0.240 | 0.500 / 0.527 | 0.995 / 1.032 |
| 2560 | underwater_deep | Cinematic | 0.230 / 0.242 | 0.590 / 0.620 | 1.087 / 1.127 |
| 3440 | water_shore | High | 0.487 / 0.456 | 0.867 / 0.867 | 2.739 / 2.709 |
| 3440 | water_shore | Cinematic | 0.586 / 0.524 | 1.040 / 1.040 | 3.012 / 2.952 |
| 3440 | water_shallow_top | High | 0.782 / 0.818 | 1.158 / 1.161 | 2.454 / 2.492 |
| 3440 | water_shallow_top | Cinematic | 0.838 / 0.854 | 1.424 / 1.431 | 2.776 / 2.798 |
| 3440 | underwater_deep | High | 0.347 / 0.359 | 0.638 / 0.680 | 1.287 / 1.341 |
| 3440 | underwater_deep | Cinematic | 0.348 / 0.360 | 0.756 / 0.807 | 1.406 / 1.468 |

The shore benefits most from fewer reflection probes. The shelf pays for floor evaluation. Ultrawide High shelf Water rose from 0.782 to 0.818 ms, above the historical 0.756 ms review line in both builds. The experimental checker flagged 3, 5 and 8 intervals respectively. All were p99 except ultrawide Medium underwater Post p50 and Composite p50/p95. Medium now validates the floor normal. Ultrawide Medium underwater Composite p50 reached 0.201 ms. Keep these costs visible for #358. Linux and MoltenVK remain unverified.

All selected views issued two history copies. RGBA16F and D32 total 12 bytes per pixel, or 23.73, 42.19 and 56.69 MiB per frame. Read plus write traffic is twice that before compression. Zero eligible water commands still skip both copies. Compared to the pre-Phase-D baseline (where full `w × h` RGBA16F + D32 water histories already existed), the reported device-local allocation delta was 9,216 bytes at every tested tier and resolution. No Hi-Z cost or planar pass is included.
