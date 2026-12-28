# Rendering V2 pass work

The control for this Phase C comparison is the Phase B merge on main, `a17b41a`. [Rendering V2 #349](https://github.com/gkehren/ft_vox/issues/349) · [Phase B correctness campaign](rendering-correctness.md#isolated-performance-campaign)

## Changes under test

- The water pass gathers eligible committed draws in near-to-far distance buckets and applies the indirect limit before recording image commands. The first matching bucket has priority when the buffer fills. Water writes the composed color and depth with early fragment tests. Sky establishes attachment dependencies from whichever pass last wrote them. The sky-only capture checks for zero history copies at each tier, and water captures check for the HDR and depth copies.
- SSR and refraction reuse already-fetched depth at the water pixel and the accepted hit. Refraction and SSR still validate the entire bilinear footprint. A wave experiment reused the four center cell hashes and evaluated two additional corners per crossed edge. In isolated shader swaps on the RTX 4070 Ti it failed strict image comparisons for `water_shallow_grazing` (mean absolute error 0.008434, RMS 0.023195) and `water_deep_horizon` (0.010454, 0.024340). Removing just the wave experiment restored both comparisons. The production variant retains the original hash and gradients.
- Shadow receivers skip sampling when their light term is zero or the point is outside coverage. The per-cascade tap count is 4/8/12/12 across the four tiers. The original 12-tap order remains at High and Cinematic. The blend band, receiver bias, final fade, cascade matrices, and residency sweep follow Phase B. A second caster cull rejects clipped section ranges after the existing chunk test using a one-block margin for wind and precision. LOD ranges still use whole-chunk bounds. The benchmark reports candidate commands before section culling and submitted commands after it.
- The sky shader evaluates lunar surface noise only inside the disc. The halo still contributes around the disc and the star washout keeps the original angular falloff. Water and shadow drop unused GLSL stage interfaces.

## Attachment and pipeline audit

| Area | Finding and decision |
|---|---|
| Live HDR and history | RGBA16F stores radiance and the opaque optical coefficient in alpha. The two water history targets remain allocated so captures can start or stop drawing water without reallocation or descriptor mutation. A skipped 1080p pass avoids copying 23.73 MiB of image payload, or 47.46 MiB of nominal read plus write traffic before compression. |
| Bloom and god rays | The two bloom targets and the half-size ray target use RGBA16F. The full-size sky ray source is allocated only while the legacy radial comparison is enabled (issue #576). Consumers read RGB. A 32-bit RGB float format could save 13.84 MiB at 1080p across these images, counting the ray source. A format trial needs color-attachment, sampled-image and linear-filter support with RGBA16F fallback, as well as comparison of bright halos and low-intensity gradients. The current attachment formats and shader interfaces remain the tested path. |
| Fullscreen geometry | Post uses six vertices from a shared immutable VBO. A fullscreen triangle would save one primitive per pass and remove its shared diagonal. The candidate retains the existing overscan and UV behavior while testing the water and shadow changes. |
| SPIR-V | The configured Windows glslang 16.4 tool refuses `-Os` because its optimizer is absent. Applying the flag globally would break the configured Release build. An optimized artifact comparison needs an optimizer-enabled toolchain before changing Release defaults. |
| Caster variants | The shadow fragment shader still alpha-tests the active atlas. A depth-only batch needs an opacity guarantee for every selected texture mip, including after a custom resource pack reload. A section can contain both kinds of faces, so partitioning could add indirect commands or require more mesh ranges. This change keeps the same uploaded mesh and front-face culling and measures conservative section rejection first. |
| Frames in flight | Scene attachments, shadow maps and history are shared. Duplicating only the scene HDR, scene depth and both history targets costs another 47.46 MiB at 1080p per extra slot and leaves other shared producer/consumer hazards. The existing synchronization stays in place. A slot-local proposal needs measurements that isolate the remaining waits and budget the required images and descriptors. |

## Experimental overview shadow-map reuse (#420)

Set `FT_VOX_REUSE_NEUTRAL_SHADOW_MAP=1` to skip repeated clears in
isometric overview after all shadow layers have been cleared to neutral
depth and transitioned to shader-read layout. Shadow resource recreation or
a perspective shadow pass invalidates that neutral state. The default,
perspective caster path, descriptor contents and meaning of the draw counters
are unchanged. This opt-in assumes the existing frame-chain/submit-and-wait
ordering of the shared shadow map.

Compare the same Release binary with the switch unset and set, including
consecutive overview frames, repeated overview/perspective switches, output
resize and shadow quality changes. Report CPU record and Shadow/frame GPU
timing under Vulkan validation and compare captures before making it default.

## Shadow receiver culling (#393, #610)

Shadow work follows what the frame can sample, in two steps
([ShadowReceivers.hpp](../src/Renderer/ShadowReceivers.hpp)).

1. `ReceiverSlices` finds, for each cascade, the range of view depth that holds
   receivers: the sections of visible chunks (terrain and water), mobs, dropped
   items, and the air up to 96 blocks when light shafts run. It includes the
   12% blend band the shader samples from the previous cascade. A cascade
   without receivers draws no caster. Its layer is still cleared to 1.0 and
   moved to the shader-read layout, so it reads as lit.
2. `ShadowReceiverCull` rejects the chunks and sections that cannot shadow the
   remaining range. The accepted volume is that part of the view swept toward
   the light, expanded for the normal offset, the filter disk and moving
   foliage. A caster behind or beside the camera stays when it stands between
   a receiver and the light.

Both steps use the camera of the current frame only. Matrices, splits and the
mob caster lists do not change, so an image with the culling matches one
without it byte for byte and nothing pops when a cascade starts or stops being
drawn. The `shadow_receivers` check of the visual harness compares both for
forest, sky, ground and entity views from dawn to night. `ShadowReceivers`
tests the geometry on the CPU.

A new shader that samples the shadow map must register its receivers in
`WorldRenderer::collectShadowReceivers`. Unsupported projections keep every
cascade and caster. `FT_VOX_CULL_FAR_SHADOW_RECEIVERS=0` disables both steps
for diagnostics.

## Experimental opaque camera culling (#387)

The default still submits every live opaque section of each visible column.
Set `FT_VOX_CULL_OPAQUE_SECTIONS=1` before launch to clip the committed
section ranges against the frame camera before direct or indirect submission.
This does not cull water, overlays, or shadow casters. Full-height LOD draws
stay column-culled. The one-block expansion matches the shadow test; revisit
both bounds if vertex displacement grows. The opaque command demand counter
is measured **after** clipping and before capacity truncation.

For a matched A/B use the same Release binary with the switch unset and
set, alternating as below. Compare ground/flight, cave, forest, and a
mostly visible control; repeat visual comparisons with `FT_VOX_DRAW_DIRECT=1`.
Include seam edits during remeshing, negative coordinates, and both camera
projections. Check draw and index counts, CPU Visibility/Record, GPU Opaque
and total frame percentiles before considering a default change.

## Hidden-section culling (#577)

Hidden share of the sections inside the camera frustum, measured with one
occlusion query per draw:

| View | Sections | Hidden sections | Hidden triangles |
|---|---:|---:|---:|
| Live, plains at eye level | 3,548 | 75% | 74% |
| Live, mountains | 3,709 | 72% | 69% |
| Live, cave | 3,320 | 99% | 99% |
| Harness `plains` | 908 | 73% | 72% |
| Harness `mountains` | 1,041 | 87% | 84% |
| Harness `water_cave_lava` | 107 | 95% | 91% |

Live views use the High preset at a view distance of 512 blocks. Two designs
were built:

- **Section connectivity.** A flood fill through air links the faces of each
  section, and a CPU sweep outward from the camera keeps what a line of sight
  can reach. It was rejected: it saved 0.06 to 0.41 ms of GPU time for 0.06 to
  0.12 ms of CPU time, because open caves connect most of the underground.
- **Box test in the depth prepass**, adopted. The first pass draws the sections
  seen a few frames ago. The box of every candidate is then tested against that
  depth, and the visible ones are drawn before AO and lighting. A box encloses
  its geometry, so the test can only keep too much.

Medians of a fixed live view that alternates the culling every 40 frames,
RTX 4070 Ti, High preset, default window, no VSync. Times in ms:

| Live view | Depth prepass | Opaque | GPU Frame | CPU draw collection |
|---|---|---|---|---|
| Plains | 0.340 → 0.179 | 0.639 → 0.228 | 2.369 → 1.906 (−20%) | 0.046 → 0.094 |
| Mountains | 0.337 → 0.185 | 0.604 → 0.202 | 2.361 → 1.935 (−18%) | 0.056 → 0.107 |
| Cave | 0.454 → 0.091 | 0.437 → 0.094 | 2.382 → 1.724 (−28%) | 0.054 → 0.104 |
| Ground, seed 42 | 0.416 → 0.233 | 0.593 → 0.286 | 3.231 → 2.399 (−26%) | 0.059 → 0.118 |

The harness has four to thirty times fewer sections. At 1080p on Medium,
median GPU Frame p50 of three alternating runs changes from 0.988 to 0.889 ms
in `mountains`, 0.949 to 0.907 in `plains` and 0.547 to 0.544 in
`water_cave_lava`. CPU Record rises by 0.012 to 0.028 ms. Device-local memory
rises by 3.6 MiB.

All 576 images of the rendering baseline (16 scenes, four tiers, nine frames)
are identical to `main`. The `hidden_sections` check of the visual harness
compares culled and complete frames after sharp turns, teleports and an edit
that opens a cave to the sky.

### Apple M1 Pro: no activation threshold (#612)

The test stays on for every candidate count. Same method as above: a fixed
camera alternates the culling every 30 frames, High preset, 3456×2104, MoltenVK,
no VSync. Median change of the time between completed frames over three runs,
in ms. Negative means that culling is faster.

| View | Distance 64 | 128 | 256 | 512 |
|---|---:|---:|---:|---:|
| Plains | +0.14 | −0.01 | −2.24 | −2.23 |
| Mountains | +0.07 | −0.49 | −3.73 | −3.63 |
| Cave | +0.10 | +0.40 | −0.71 | −0.69 |
| Ground, seed 42 | +0.16 | −0.14 | −3.73 | −3.67 |
| Looking down, seed 42 | −0.11 | −0.68 | −3.57 | −3.59 |

At render scale 0.5, plains and cave gain 1.8 to 2.6 ms from 256 blocks up and
0.26 to 0.42 ms at 128, and lose 0.06 to 0.07 ms at 64.

- **The candidate count does not predict the loss.** At native resolution the
  test loses 0.40 ms in the cave with 599 candidates and gains 0.11 ms looking
  down with 525. At half resolution the same cave view gains. A threshold would
  save at most 0.4 ms, and only at view distances of 128 or less.
- **The loss reported in #612 came from a world that was still loading.** A
  5-second benchmark at 512 blocks reaches about 700 of 3,300 chunks. With 369
  candidates the test costs 0.13 to 0.18 ms, close to the 0.09 to 0.13 ms
  reported.
- **Water does not slow down.** Its time changes by less than 0.1 ms in the
  median of every view at 512 blocks.

These runs drew terrain up to 384 blocks: with a still camera, chunks beyond the
LOD distance were loaded but not meshed. One run each with those chunks drawn
still gains at 512 blocks: 3.31 ms for ground, 1.57 for plains, 1.05 for cave.

To measure a loaded world, give the benchmark a long warmup, for example
`--benchmark 55 --benchmark-warmup 45`, and check the chunk peak in the report.

## Reproduce the comparison

Build both revisions in Release. Keep each executable with its matching shader binaries and resource pack. Run the default seed-42 stream at 512 blocks, 1920×1080 with VSync off. Repeat using control/candidate, candidate/control, then control/candidate. Run the offscreen comparisons with the same alternation. Validation was run separately from timed captures.

```powershell
ft_vox.exe --seed 42 --benchmark 15 --benchmark-warmup 5 --vsync off
ft_vox_visual_tests.exe --rendering-baseline --scene sky --scene mountains --scene water_shore --scene underwater_deep --out captures/1080
ft_vox_visual_tests.exe --rendering-baseline --scene water_shore --audit-1440 --out captures/1440
ft_vox_visual_tests.exe --rendering-baseline --scene water_shore --ultrawide --out captures/3440
```

The offscreen harness uses 30 warmup and 200 measured frames at each tier, and captures nine images over a fixed sub-block camera and animation sequence. It waits for readback between frames. Live and offscreen timings represent different workloads. GPU pass intervals can overlap.

## Live seed-42 results

Windows, RTX 4070 Ti, NVIDIA driver 621.47, 1920×1080 with immediate presentation. Each run warmed up for 5 seconds and sampled for 15 seconds. The table gives the median of three runs on each revision. Times are milliseconds. The candidate binaries were built from the implementation diff published as `b8eb84c`, before review changes.

| Metric | Phase B control | Candidate |
|---|---:|---:|
| Average FPS | 448.913 | 475.981 |
| Frame p50 / p95 / p99 | 1.809 / 4.516 / 4.936 | 1.743 / 4.189 / 4.599 |
| GPU mean / p95 / p99 | 1.817 / 2.204 / 2.378 | 1.718 / 2.082 / 2.279 |
| Shadow GPU mean | 0.712 | 0.568 |
| Opaque GPU mean | 0.680 | 0.746 |
| Water GPU mean | 0.060 | 0.058 |
| Sky GPU mean | 0.144 | 0.128 |
| Post GPU mean | 0.211 | 0.210 |
| CPU Streaming mean | 0.553 | 0.477 |
| CPU Record mean | 0.312 | 0.334 |
| Peak indirect demand after culling, all passes | 17,784 | 16,023 |
| Peak live GPU mesh bytes | 603,979,776 | 603,979,776 |

| Cascade | Control submitted/frame | Candidate eligible/frame before section test | Candidate submitted/frame |
|---|---:|---:|---:|
| 0 | 1,049 | 1,049 | 129 |
| 1 | 3,000 | 3,068 | 1,639 |
| 2 | 5,571 | 5,769 | 5,762 |

The section test removes 88% of cascade 0 candidates and 47% in cascade 1. Cascade 2 rejects about 6 draws per frame. The broader volume still dominates command demand, and the 0.568 ms Shadow result is above the historical 0.438 ms Phase A target. The current rerun control also differs from the older 0.789 ms Phase B report. Use the matched 0.712 ms control for this change. The increased Opaque and CPU Record times offset part of the Shadow and Sky savings. Separate CPU timings for caster selection are unavailable in the control. Live water was eligible every sampled frame and recorded two history copies per frame. All-pass indirect demand peaked below a single pass's 65,536-command limit. The benchmark counts demand before capacity truncation. For the control, that was after chunk culling. For the candidate, it is after chunk and section culling. The peak values describe each renderer's remaining demand and do not compare pre-section pressure.

The three live Opaque means were 0.680836, 0.678854 and 0.680077 ms in the control, and 0.747305, 0.743260 and 0.746074 ms in the original candidate. The +0.066 ms median difference exceeds the within-arm spreads of 0.002 and 0.004 ms. Its magnitude is roughly 46% of the Shadow interval reduction. The independently measured GPU frame interval fell by 0.099 ms.

The review rerun used the revised candidate executable and the same live workload in both arms. One arm substituted only the Phase B `terrain.frag.spv`. The table lists the three runs per arm in pair order, using AB, BA, AB execution order.

| Terrain fragment shader | Opaque GPU mean by run (ms) | Median Opaque GPU (ms) | Median GPU frame mean (ms) |
|---|---|---:|---:|
| Revised Phase C | 0.716432 / 0.733424 / 0.736002 | 0.733424 | 1.69391 |
| Phase B substitution | 0.698573 / 0.693760 / 0.693226 | 0.693760 | 1.65861 |

The Phase B substitution lowered Opaque GPU time in all three pairs, by 0.018–0.043 ms. That attributes a reproducible part of the live cost to the terrain fragment changes as a group. The experiment leaves the contributions of receiver gating and tiered PCF unresolved, as well as the separate ultrawide tail. The shipped shader keeps the tier budgets and receiver guards.

## Offscreen results

The capture table contains median p50, p95 and p99 for each measured pass, GPU frame time, CPU recording and device-local bytes across all four tiers. The nine control/candidate pairs passed the existing manifest compatibility checks with local-build provenance. Allocation bytes were identical in every matched case, including 586,348,704 at 1080p, 667,203,744 at QHD and 732,133,536 at ultrawide on High. The section index grows each cached draw record by four CPU bytes, or 128 bytes across the two 16-entry caches per render chunk. [Capture table](../benchmarks/results/rendering-phase-c.csv)

| High-tier fixture | GPU frame p50 / p95 / p99, control → candidate | Shadow p50 | Water p50 |
|---|---|---|---|
| 1080p mountains | 1.305 / 1.576 / 1.801 → 1.229 / 1.590 / 1.703 | 0.490 → 0.363 | 0.046 → 0.045 |
| 1080p sky | 0.716 / 0.728 / 0.984 → 0.503 / 0.837 / 0.927 | 0.149 → 0.013 | 0.038 → 0.000 |
| 1080p water shore | 1.234 / 1.500 / 1.752 → 1.238 / 1.635 / 1.793 | 0.281 → 0.274 | 0.168 → 0.178 |
| 1080p underwater deep | 0.569 / 0.580 / 0.894 → 0.570 / 0.741 / 0.865 | 0.066 → 0.066 | 0.115 → 0.122 |
| QHD water shore | 1.889 / 2.166 / 2.323 → 1.866 / 2.108 / 2.144 | 0.276 → 0.274 | 0.267 → 0.281 |
| Ultrawide water shore | 2.463 / 2.793 / 3.048 → 2.439 / 3.137 / 5.683 | 0.265 → 0.263 | 0.425 → 0.450 |

The sky fixture recorded zero history copies at every tier in all three candidate captures. The water fixtures recorded two. In the matched High runs, Water p50 increased by about 5–7% when water fills much of the view. Near-to-far order guarantees nearer bucket priority at capacity. The timings give no evidence of a general visible-water speedup from ordering and shader changes together. Ultrawide High water shore passed the frame p50 margin and crossed the frame p99 margin. Underwater deep at 1080p also crossed the p95 frame margin on Medium, High and Cinematic. There were 62 pass and frame interval crossings against this campaign's control, concentrated in tails. These measurements leave a visible-water and frame-tail follow-up.

Across the 24 offscreen scene/tier combinations, the median of Opaque p50 values was 0.433 → 0.435 ms. The ratio of their sums was 0.935. Ultrawide High shore Opaque p99 had the largest measured pass-tail increase in that fixture (1.241 → 3.640 ms). Water p99 moved from 0.677 to 0.873 ms. Pass percentiles refer to separate distributions and cannot apportion the frame p99 by subtraction.

The receiver tap tier is visible in the same capture table. Each entry divides the sum of candidate p50 values by the sum of control p50 values over that tier's six offscreen captures:

| Tier | Receiver taps | Shadow | Opaque | GPU frame |
|---|---:|---:|---:|---:|
| Low | 4 | 0.622 | 0.805 | 0.796 |
| Medium | 8 | 0.690 | 0.904 | 0.897 |
| High | 12 | 0.821 | 1.015 | 0.960 |
| Cinematic | 12 | 0.818 | 1.015 | 0.965 |

Shadow and frame savings grow as the tap budget falls, and the Opaque ratio moves from 0.805 at Low to 1.015 at High. The tiers also change the shadow map resolution and the post chain, so this table does not isolate the tap count.

Across each nine-frame 1080p sequence and all four tiers, the largest mean RGB difference was 0.107% of full scale (Low mountains). The largest mean difference between corresponding frame-to-frame changes was 0.077% (Low water shore). High and Cinematic differences rounded to 0.000% on both measures. These short captures exercise a particular fixed path and phase of animation. [Four paired High-tier frames](../benchmarks/results/rendering-phase-c-pairs.jpg)

### Phase B margin follow-up

Of the 23 intervals flagged by Phase B, 20 are within the original Phase A margins in this campaign. The remaining three are High 1080p shore Opaque p95, and Cinematic ultrawide shore SSAO and Water p95. The final column below applies the #350 margin rule to the original Phase A measurement. The matched Phase B rerun is shown separately because the runs have different timing distributions.

| Resolution and fixture | Tier | Metric | Phase A | Phase B original | Phase B rerun | Candidate | Margin |
|---|---|---|---:|---:|---:|---:|---|
| 1080p mountains | Medium | Shadow p95 | 0.436 | 0.643 | 0.468 | 0.284 | Within |
| 1080p shore | High | Opaque p95 | 0.417 | 0.633 | 0.451 | 0.749 | Over |
| QHD shore | Low | Sky p95 | 0.103 | 0.374 | 0.432 | 0.090 | Within |
| QHD shore | Low | Sky p99 | 0.104 | 0.399 | 0.542 | 0.091 | Within |
| QHD shore | Medium | Sky p95 | 0.099 | 0.494 | 0.517 | 0.086 | Within |
| QHD shore | Medium | Sky p99 | 0.101 | 0.528 | 0.546 | 0.086 | Within |
| QHD shore | High | Opaque p95 | 0.673 | 1.105 | 0.715 | 0.690 | Within |
| QHD shore | High | Opaque p99 | 0.916 | 1.297 | 0.730 | 0.713 | Within |
| QHD shore | High | Post p95 | 0.556 | 0.763 | 0.548 | 0.547 | Within |
| QHD shore | High | SSAO p95 | 0.350 | 0.543 | 0.346 | 0.346 | Within |
| QHD shore | High | SSAO p99 | 0.557 | 0.748 | 0.351 | 0.347 | Within |
| QHD shore | High | Sky p99 | 0.100 | 0.528 | 0.365 | 0.087 | Within |
| QHD shore | Cinematic | Sky p95 | 0.298 | 0.358 | 0.335 | 0.326 | Within |
| Ultrawide shore | Low | CPU Record p99 | 0.141 | 0.196 | 0.109 | 0.120 | Within |
| Ultrawide shore | Low | GPU Frame p95 | 1.583 | 1.939 | 1.949 | 1.757 | Within |
| Ultrawide shore | Low | Opaque p95 | 0.893 | 1.281 | 1.265 | 0.758 | Within |
| Ultrawide shore | Medium | CPU Record p99 | 0.160 | 0.250 | 0.185 | 0.138 | Within |
| Ultrawide shore | Medium | Opaque p95 | 0.879 | 1.166 | 1.172 | 0.798 | Within |
| Ultrawide shore | Medium | Opaque p99 | 0.887 | 1.207 | 1.223 | 0.803 | Within |
| Ultrawide shore | High | Sky p99 | 0.137 | 0.353 | 0.138 | 0.120 | Within |
| Ultrawide shore | Cinematic | SSAO p95 | 0.611 | 0.866 | 0.762 | 0.748 | Over |
| Ultrawide shore | Cinematic | Sky p95 | 0.137 | 0.396 | 0.137 | 0.119 | Within |
| Ultrawide shore | Cinematic | Water p95 | 0.598 | 0.772 | 0.703 | 0.708 | Over |

## Isolated experiments

The depth-only trial replaced the shadow fragment shader with an empty body. Both arms used the same mesh and draw selection at 1080p. Forest kept 1,274 opaque draws, 2,508,030 opaque indices and 361 broad-phase caster chunks. Sunset kept 369 opaque draws, 727,296 opaque indices and 169 caster chunks. Mesh generation and arena allocation were common to both arms. Three alternating pairs measured High Shadow p50/p95/p99 of 0.550/0.784/1.750 → 0.536/1.094/1.122 ms in forest, and 0.192/0.194/0.201 → 0.207/0.209/0.210 ms at sunset. The small forest median saving came with a higher p95. The depth-only shader failed `aa_closeup` on leaf silhouettes (mean absolute 0.008546, RMS 0.028797, hot pixel ratio 0.055938). Keep alpha testing. A real opaque/cutout mesh split remains unmeasured.

An SDK SPIR-V Tools 1.4.309 `spirv-opt -O` pass reduced the working shader set from 363,268 to 260,052 bytes. Each module passed `spirv-val --target-env vulkan1.2`, and the optimized variant passed the same 35 strict scenes. This shows an artifact-size reduction. GPU benefit and cross-platform toolchain support remain unverified. Release uses the existing compiler flags.

Removing only the explicit early-fragment-test qualifier left the water ordering and cached depth reads in place. Across three alternating ultrawide shore pairs, High Water p50/p95/p99 was 0.449/0.827/1.018 ms with the qualifier and 0.450/0.990/1.021 ms with implicit scheduling. Frame p50 was 2.437 versus 2.436 ms, with p99 at 4.952 versus 4.710 ms. The frame tail remained elevated in both arms. This isolated switch does not establish a general overdraw speedup or explain the ultrawide tail. Keep explicit early testing for the depth-writing water pass and near-first admission for the command budget.

## Verification

- Release game, visual harness, renderer helpers, mob rendering and post-resize targets compiled with MSVC.
- All 35 strict scenes and standalone checks passed, including screen-space shadow cutoff, low-sun extrusion, cascade transitions, underwater optics and water continuity. The reference images and tolerances stayed as committed.
- `CoreIncludeGuard`, `HeadlessDeps`, `RenderHelpers`, `MobVulkanRender` and `PostResizeFormats` passed. The post resize check exercised A→B→A output format/color-space changes, extent resize, and full post frames under Khronos synchronization validation.
- `RenderHelpers` exercises the production caster cull for partial and fully clipped sections, the foliage margin, full-height LOD, and tall sunward casters across cascade overlaps. `MobVulkanRender` uses an unset receiver tap budget. The rendering capture derives expected water history copies from the renderer's emitted command count.
- The Windows strict run reported the seven known RTSS startup messages for VUIDs 01778 and 02275. It reported no synchronization hazards. A second synchronization-validation capture exercised the sky-only path and visible water at all four tiers, with zero and two copies respectively and no synchronization hazards. Physical GPU checks covered Windows and NVIDIA. Linux and MoltenVK remain unverified. [Overlay validation notes](vulkan-validation.md)

## Incremental SPIR-V builds (#389)

On Ninja or CMake ≥3.20 Makefile generators, the shader target uses the
chosen compiler's depfile when available. `glslc` uses `-MD -MF`, and
`glslangValidator` must advertise `--depfile`. Other configurations and
`-DFT_VOX_SHADER_DEPFILES=OFF` retain the conservative all-include rule.
The generated FrameUBO is ordered ahead of the shader commands on first
build, then tracked per shader alongside other transitive includes.

Measure build time, not FPS. In a disposable checkout, build
`ft_vox_shaders` twice, touch only `water_optics.inc.glsl`, and build again.
The first build should compile 32 modules, the no-op none, and the leaf
touch only `water.frag` and `composite.frag` with depfiles enabled. Test a
touch of the generated block's input `src/Renderer/FrameUBO.hpp` as well.
Repeat with each available compiler and a clean build for byte parity.

## Fixed PCF receiver experiment (#410 — promoted to default)

The straight-line 4-, 8-, and 12-tap receiver PCF paths in `csm.inc.glsl`
(plus the 1-tap hardware PCF path for Performance) are now the default
implementation; the former `FT_VOX_FIXED_PCF_EXPERIMENT` CMake toggle has been
removed. Custom tap counts still fall back to the generic loop. Samplers,
biases, stencil/depth behavior and cascade splits remain unchanged.

## Bilateral SSAO gather experiment (#407 — promoted to default)

The single `textureGather` AO lookup in `ssaoUpsample.frag.glsl` (together with
scalar `viewZFromInvProj` depth reconstruction) is now the default
implementation; the former `FT_VOX_SSAO_GATHER_EXPERIMENT` CMake toggle has
been removed. Depth acceptance, weighting, fallback, and AO/normal production
remain unchanged.
