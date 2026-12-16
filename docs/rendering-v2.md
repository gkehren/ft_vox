# Rendering V2 · Voxel Naturalism

Phase A of #349, proposed for art and performance review in #350. Use
[main a087248](https://github.com/gkehren/ft_vox/commit/a087248) as the
control after World Generation v4. The capture adapter changes only test
code. Keep the existing golden images throughout baseline review.

## Art review

A distant ridge should read first as a stepped silhouette, then as bands of
rock and snow, then as individual texels as the player approaches. Carry
that hierarchy through the rest of the world. Start with shape, separate
neighboring materials in light and shade, then add atmosphere. A player
should recognize the region before opening the biome map.

These annotated examples use the repository's existing renderer captures.
They illustrate specific qualities to keep or change. No external pack,
concept art, or new license dependency is needed. Open the linked images
at native scale for texture review.

| Reference | Where to look and what to keep | Reject or improve |
|---|---|---|
| [Mountain face](images/worldgen-v4-geology/mountain_rock_face.png) | Trace the stair steps where rock meets sky. Keep sun-facing planes distinct from shaded risers and break long faces with geological bands. | A fog bank masking the nearest ridge, soft edges, or a shiny highlight repeated on every block. |
| [Dry cliffs](images/worldgen-v4-geology/badlands_cliff.png) and [cold dawn](../tests/visual-references/fog_frost_dawn.png) | Compare exposed ochre strata with the cool snow shadow. Preserve pale lit snow detail and warm reflected rock color. | A single orange/teal grade or uniform milky haze that makes both regions interchangeable. |
| [Old growth](images/worldgen-v4-vegetation/old_growth_stands.png) | Follow the darkest trunk into the crown. Separate overlapping tree masses by value and species. Anchor the trunk while tips move together in gusts. | Moving roots, crawling cutouts, neon grass, outlines from AO or a blur that erases leaf holes. |
| [Sky at sunset](../tests/visual-references/sunset.png) | Look above the horizon. Keep a warm low band, cooler zenith and quiet gaps between cloud groups. Build stepped sunlit tops and darker, connected bases. | Flat noise sheets, a white bloom veil, drifting screen-space grain or clouds that slide with the camera. |
| [Lake](../tests/visual-references/river_lake.png), [shelf](../tests/visual-references/water_shallow_top.png) and [submerged](../tests/visual-references/underwater_deep.png) | Follow sand from the shallow step to the deep floor. Preserve warm bottom detail near shore, darker still lake depths and directional highlights on moving rivers. | Uniform teal water, reflections of off-screen land stretching along borders, popping shorelines or double fog below the surface. |
| [Night](../tests/visual-references/midnight.png) and [lava pool](../tests/visual-references/water_cave_lava.png) | Locate a traversable ledge outside the brightest glow. Preserve dark adaptation cues, a small hot core, warm nearby faces and cooler distant shadows. | Crushed exits, daylight-blue caves, lava bleeding through walls or a halo that hides the block boundary. |

For each row, record **pass / revise / unavailable** with the scene, tier,
frame number and a marked location or crop. Check Low and Cinematic against
High at the same camera. Lower sampling may remove detail, but must preserve
the silhouette, regional palette, readable footing and light direction.
Blink paired stills, then step the motion sequence looking for moving seams,
shimmer and unstable cutouts. A generic shader-pack look with wet stone,
bloom and heavy fog everywhere fails even if the numeric comparison passes.
Require maintainer agreement on this direction in the PR before look changes.
Keep fixes, parity optimizations and deliberate art changes reviewable separately.

### Current v4 frames for review

These are unmodified 640×360 captures from the standard visual suite on
this GPU. They show the current state alongside the art targets above.
They are distinct from the preset sweeps and are **not new goldens**.

![Converging channels and a stepped lake](images/rendering-v2/river_lake.png)

**Lake.** Follow the two bright channels at top center into the concentric
shelves. The floor steps make depth legible. The uniformly saturated cyan
across the channels and basin is a target for #356. Preserve the step
edges when adding regional color and flow.

![Lava and the dark bottom edge](images/rendering-v2/water_cave_lava.png)

**Cave.** The ceiling source retains distinct square texels. The hot
lower shelf competes with it, while the near water almost disappears
into the bottom edge. Keep the warm falloff on the right wall and ask
whether a player could distinguish a safe step from the pool.

![Low sun through close foliage](images/rendering-v2/sunset.png)

**Dusk.** The peach-to-violet gradient is visible at upper right. The v4
camera intersects foliage, leaving a broad dark branch across the frame.
Use it to check cutout motion and backlighting. Judge unobstructed cloud
shape in the separate sky view.

## Reproduce the evidence

Use an idle machine, bundled pack, Release graphics build, no overlays or
debug overrides. From the repository root on the Windows reference host:

```powershell
cmake -B build -DCMAKE_TOOLCHAIN_FILE=C:/vcpkg/scripts/buildsystems/vcpkg.cmake
cmake --build build --config Release --target ft_vox_visual_tests ft_vox
$visual = "build/tests/Release/ft_vox_visual_tests.exe"
$env:FT_VOX_GPU_PROFILING = "1"
$env:FT_VOX_VALIDATION = "0"
& $visual --rendering-baseline --out build/1080
& $visual --rendering-baseline --audit-1440 --out build/1440
& $visual --rendering-baseline --ultrawide --out build/3440
& build/Release/ft_vox.exe --seed 42 --benchmark 15 --benchmark-warmup 5 --vsync off
$env:FT_VOX_VALIDATION = "1"
& $visual --strict --out build/strict
```

On single-config builds drop Release/ and .exe. Use a fresh directory per
run. Exit 77 means unavailable device or incompatible extent/format. Reject
partial CSVs, validation errors after device setup, missing timestamps, or
anything short of **60 GPU Frame rows of 200 samples** per resolution.
For a focused retake append e.g. `--scene forest --scene sky` to a baseline
command with a separate output directory. Keep the same warmup and order.
Do not pass partial output to the full matrix checker. See
[visual regression](visual-regression.md) for smoke vs strict comparison
and [timestamps](gpu-profiling.md) for query semantics. These are opt-in
measurements and add no GPU requirement to CPU builders.

### Camera and fixture index

The executable specification is [buildSceneTable and runRenderingBaseline](../tests/test_visual_regression.cpp).
Use the same generator, pack, fixture revision and settings on both sides.
Explicit new views use the default camera, radius 9 chunks, day 0.37 and
animation time 11 s. Angles are yaw/pitch in degrees. Other rows reuse the
named scene's search, orientation, radius, fog, edits and remesh, with preset
AA and manual exposure 1.25 throughout. Freeze the day even during motion.

| Directory | Seed | Eye and angles or existing fixture | Day / seconds |
|---|---:|---|---|
| meadow | -54321 | 400,130,-468 · 90/-28, forest edge | .37 / 11 |
| mountains | 1337 | 6960,221,-5240 · -135/-31 | .37 / 11 |
| forest | -54321 | 496,116,-116 · 90/-30 | .37 / 11 |
| dry | 202607 | 864,102,92 · 90/-30 | .37 / 11 |
| sky | 42 | 0,270,-24 · 35/+38, sky fill | .37 / 11 |
| fog_frost_dawn | 4217 | first matching snow column along z=8 | .25 / 11 |
| sunset | 4217 | land at dusk | .77 / 21 |
| midnight | 4217 | moonlight | 0 / 33 |
| water_shore | 4217 | shoreline search | .35 / 11 |
| river_lake | 42 | 797,164,-610 · 90/-43, check lake columns | .38 / 7 |
| water_cave_lava | 9001 | carved pool and emissive source | .25 / 3 |
| underwater_deep | 4217 | submerged ocean | .5 / 11 |
| water_shallow_top | 4217 | edited stepped lake, near vertical | .35 / 11 |
| cave_emissive | 9001 | sealed room, lava and magma, no visible water | .25 / 3 |
| plains | 1337 | -1664,111,-4128 · 110/-31, 49 plains samples | .37 / 11 |

Compare matching scene/tier/0.png side by side at native size. The harness
requires two identical LDR results at rest and scans HDR for nonfinite
values. Flip through 0.png to 8.png at 60 Hz and step manually. Each frame
advances +1/16 block along world X and 1/60 s of animation. Inspect one
high-contrast edge and one shaded patch across all nine frames. Extend
with existing pan and exposure checks for longer drift. Timing returns to
the original eye and animation time.

### What the timestamps cover

| Owner and shaders | Inputs and output | Interpretation |
|---|---|---|
| WorldRenderer / Upload | frame data, mesh arenas and transfer dependencies | resident scene, no streaming |
| ShadowPass / shadow, mob_shadow | caster geometry, atlas alpha and cascade matrices → depth layers | compare forest against sky |
| OpaquePass / terrain, mob, item and OverlayRenderer / overlay | packed mesh, atlas, material table, local light, fog, CSM → HDR and depth | Opaque approximates terrain in these entity-free views |
| WaterPass / water | HDR and depth snapshots, normals, light and sky radiance → surface color and depth | includes copies even in the dry room |
| SkyPass / skybox | view, day, procedural clouds and celestial bodies, depth test → background | sky fill stress |
| PostStack / fullscreen | luminance_downsample and exposure_adapt history when automatic, ssao and ssaoUpsample from depth, bloomExtract and bloomBlur, godRays, composite including underwater and tone map, fxaa → sRGB | SSAO, Exposure, Composite and AA are children of Post. Bloom and shafts share the remaining work, with no isolated timing |
| Game UI / game_ui, game_ui_encode and ImGui | post output and UI atlases → display | live only, smoke shaders are test-only |

Preset IDs follow [applyPresetBody](../src/Engine/EngineDefs.hpp) and
[the frame UBO](../src/Renderer/WorldRenderer.cpp).

| ID | Preset | Shadow side | Water SSR steps | AO directions × steps | Bloom iterations | Rays / FXAA |
|---|---|---:|---:|---|---:|---|
| 0 | Low | 1024 | 0 | off | 1 | off |
| 1 | Medium | 1024 | 0 | 4 × 3 | 3 | on |
| 2 | High | 2048 | 24 | 6 × 4 | 4 | on |
| 3 | Cinematic | 2048 | 48 | 8 × 4 | 5 | on |

Low also disables directional shadow sampling on water. These are work
limits. Screen coverage, early exits and synchronization affect cost.
Unconditional color/depth copies are visible in WaterPass source. Their
removable fraction requires an A/B skip experiment (#352). Fixed tap counts,
procedural clouds and sky reflection fallback are artistic or scalability
choices. Track suspected projection, SSAO, SSR edge and bloom defects with
isolated repros in #351. A slow interval does not establish a shader bug.

## Measurement contract and review budgets

Windows x64, Ryzen 7 9800X3D, GeForce RTX 4070 Ti, NVIDIA 621.47,
MSVC 19.52.37029 Release, glslangValidator, validation off for timing.
The hidden window creates a FIFO swapchain for format and extent. The test
renders to an offscreen sRGB8 target with **no acquire or present**. One
synchronous harness submission at a time, slot zero. Discard 30 warmup
frames per view after the PNG sequence, then collect 200 fixed frames with
neither test copy. GPU timestamp intervals cover commands and dependencies.
CPU Record measures the wall time of recordFrameToImage only, excluding
visibility setup, submission and waiting. local_bytes is the sum of VMA
device-local allocation sizes after sampling, including harness resources.
It does not measure peak residency, driver overhead or total system VRAM.

Use the CSV row at the exact resolution, scene, preset and metric as its
budget anchor. Each percentile is nearest rank over the available samples.
Missing scopes are absent. Zero-length scopes can occur for empty work or
timer quantization. **Never add pass times**. Children overlap parents and
pipeline work can overlap even across siblings.

```powershell
python benchmarks/check_rendering.py benchmarks/results/rendering-v2-1080.csv build/1080/baseline.csv
python benchmarks/check_rendering.py benchmarks/results/rendering-v2-1440.csv build/1440/baseline.csv
python benchmarks/check_rendering.py benchmarks/results/rendering-v2-3440.csv build/3440/baseline.csv
```

* Flag a GPU Frame increase larger than the greater of 0.10 ms and
  10% at p50, 15% at p95 or 25% at p99. For individual scopes and CPU
  Record use the same percentages with a 0.05 ms floor. Flag allocation
  growth over 16 MiB per matched view. These are proposed review margins
  for small absolute costs and noisy tails. They are not confidence bounds.
* Treat 144 FPS (6.94 ms total) as a stretch target. An offscreen interval
  below it leaves an unknown margin for streaming, UI and presentation.
  Keep a separate eye on live CPU record and streaming averages with the
  same 10% / 0.05 ms warning threshold.
* On a flag, repeat three paired runs on the same host, alternating order
  and matching driver, power state, binary options, seed, camera and pack.
  Compare medians of the three per-run percentiles. Keep all runs and
  investigate individual hitches. For a different device, build both
  revisions locally and establish a new matched control.
* A persistent overrun requires an explicit reviewer exception naming the
  affected scene, preset, metric, before/after values, visible benefit,
  fallback, owner and follow-up issue. Require paired captures for an
  intentional look change. Parity changes retain existing strict thresholds.
  Never waive nonfinite output, validation failures or broken CPU contracts
  through a performance exception.

## Physical GPU results · 16 December 2026

Windows 11 Pro build 26300. The [1080p](../benchmarks/results/rendering-v2-1080.csv),
[1440p](../benchmarks/results/rendering-v2-1440.csv) and
[ultrawide](../benchmarks/results/rendering-v2-3440.csv) CSVs contain the
per-view evidence. The summary gives the median of 15 scene percentiles
per tier, in milliseconds. Each scene has equal weight. These are separate
percentiles per scene, not pooled frame distributions.

| Extent | Preset | p50 | p95 | p99 | Largest scene p95 | Local MiB |
|---|---|---:|---:|---:|---|---:|
| 1920×1080 | Low | 0.758 | 1.153 | 1.750 | mountains 4.018 | 523.2 |
| 1920×1080 | Medium | 0.915 | 1.622 | 1.850 | mountains 4.219 | 523.2 |
| 1920×1080 | High | 1.178 | 2.189 | 2.196 | river_lake 4.737 | 559.2 |
| 1920×1080 | Cinematic | 1.149 | 1.552 | 1.599 | river_lake 3.483 | 559.2 |
| 2560×1440 | Low | 0.991 | 1.739 | 4.212 | mountains 5.391 | 600.3 |
| 2560×1440 | Medium | 1.451 | 1.832 | 2.051 | plains 3.840 | 600.3 |
| 2560×1440 | High | 1.723 | 2.489 | 2.867 | sky 5.565 | 636.3 |
| 2560×1440 | Cinematic | 1.809 | 2.929 | 4.292 | fog_frost_dawn 5.301 | 636.3 |
| 3440×1440 | Low | 1.367 | 1.971 | 2.499 | fog_frost_dawn 4.073 | 662.2 |
| 3440×1440 | Medium | 1.741 | 2.214 | 2.382 | water_cave_lava 4.643 | 662.2 |
| 3440×1440 | High | 2.155 | 2.304 | 2.556 | forest 4.743 | 698.2 |
| 3440×1440 | Cinematic | 2.271 | 2.766 | 3.046 | mountains 5.576 | 698.2 |

### Where time goes

High preset, 3440×1440, p50 milliseconds. AO is nested inside Post.
The CPU column is independent wall time.

| Scene | GPU frame | Shadow | Opaque | Water | Sky | Post | AO | CPU Record |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| forest | 3.034 | .602 | .831 | .184 | .099 | .644 | .292 | .131 |
| mountains | 2.569 | .522 | .683 | .150 | .244 | .438 | .191 | .133 |
| sky | 1.707 | .356 | .011 | .098 | .725 | .509 | .035 | .116 |
| river_lake | 2.366 | .561 | .843 | .296 | .056 | .609 | .283 | .131 |
| water_shallow_top | 2.212 | .054 | .354 | .687 | .005 | 1.086 | .839 | .105 |
| cave_emissive | 1.767 | .106 | .351 | .129 | .005 | 1.156 | .769 | .108 |

Start terrain investigations in forest and river_lake, where Opaque leads
and shadow work remains substantial. Sky becomes the largest interval when
the view points up. Post leads in the sealed room and over the shallow
shelf, with a large AO child. Water rises from 0.129 ms in the sealed room
to 0.687 ms above the shelf. At 2560×1440 the same pair measures 0.062
and 0.450 ms. Those are complete Water intervals. The dry scene provides
a control for a future skip test, not a direct estimate of copy savings.

For example, the ultrawide High forest frame warrants review above
3.337 ms p50 or 5.454 ms p95. For the same tier and resolution the
shallow shelf Water p50 limit is 0.756 ms. Use full precision in the
checker. The uneven tails, including a higher Low than Medium median p99
at 2560×1440, make small cross-tier rankings unreliable.

The 1080p run was repeated after compilation. The original forest-edge
view was relabeled meadow and retained. The final open plain is a separate
capture at both larger sizes. The first three 2560×1440 views were also
retaken to exclude concurrent build and scouting work. All reported
samples use the same production code and settings. No outlier filtering.
Only this Windows GPU was measured. Linux, MoltenVK, integrated GPUs and
different drivers need their own paired controls.

### Live streaming cross-check

The [production benchmark report](../benchmarks/results/rendering-v2-streaming.txt)
uses seed 42, startup defaults, 512-block view distance, front bias 0.3,
1920×1080 IMMEDIATE, 5 s warmup and 15 s measured. The report identifies
the base revision and marks the checkout dirty because of the harness
work. No engine or shader code changed.

* 7,828 CPU frames, wall p50/p95/p99 of 1.636/3.869/4.197 ms. Streaming
  averaged 0.445 ms and mesh upload 0.062 ms. CPU Record averaged 0.265 ms
  with 0.259/0.358/0.406 ms percentiles.
* Acquire averaged 1.132 ms and Present 0.049 ms even with VSync off.
  Keep these separate from GPU time. The 7,826 delayed GPU samples averaged
  1.571 ms with p95/p99 of 1.909/2.093 ms. The live report exposes averages
  for passes and no GPU median. Use the offscreen CSVs for percentile
  comparisons. Opaque led the live pass averages at 0.790 ms.
* 8,239 uploaded chunks, no staging failures, 3,174 peak resident chunks.
  This path exercises the live stream and exposure history. It cannot
  substitute for matched fixed-scene costs at the other two extents.

### Verification and limitations

All 180 scene/tier/extent combinations completed with repeatable stills
and nine-frame captures. The CSV checker accepted each 990-row report.
CoreIncludeGuard, VisualLookDefaults, GpuProfile and VisualImageMetrics
passed. The Vulkan loader reported VK_LAYER_KHRONOS_validation unavailable
when requested. This run cannot establish validation-layer cleanliness.

**The existing visual suite is red.** Strict comparison reported 34
reference mismatches on this branch and on a control rebuilt with the
unmodified a087248 harness and scene source. SHA-256 matched for all 34
pairs of actual.png files. The 31 smoke mismatches were also byte-identical
to their control outputs. This establishes parity for those failures on this
machine. The cause of historical reference drift remains unresolved.
Preserve the reference files and tolerances pending a separate review.
