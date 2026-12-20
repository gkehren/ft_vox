# Rendering V2 · Voxel Naturalism

Phase A of #349, proposed for art and performance review in #350. Use
[main a087248](https://github.com/gkehren/ft_vox/commit/a087248) as the
control after World Generation v4. The capture adapter changes only test
code. Keep the existing golden images throughout baseline review.

Phase F records [sky, cloud lighting and wind evidence](rendering-weather.md) for #355.

Phase H records [post-processing, motion and GPU comparisons](rendering-post.md) for #357.

Phase I compares the integrated renderer to Phase A in the [review report](rendering-integration.md).
The settings and timings below describe the historical control.

Follow-up [#385](rendering-materials.md#half-resolution-follow-up-385) moves
the diffuse-plus-visibility attachment to half resolution (`RGBA16F` + `D32F`
ROP pass), bringing all three measured extents back under the 16 MiB
device-local delta margin vs Phase A (`+3.87 / +5.74 / +7.71 MiB`).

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

## Rendering V2 capture gallery

These sheets use frame 0 from the actual 1080p campaigns. Read each
from top left to bottom right as **Low, Medium, High, Cinematic**.
The JPEG previews are reduced for review. Use the original PNGs for
pixel-level comparisons. The historical regression references, #373's
worldgen captures and these measurements serve different purposes.
None establishes an approved artistic target.

![Open western sky and the low sun across all four presets](images/rendering-v2/sheets/sunset_open.jpg)

The unobstructed view reveals the small sun, flat cloud bases and long
peach band above the treeline. Compare the glow around the disk and the
leaf silhouettes on the right before approving any atmosphere changes.

| | | | |
|---|---|---|---|
| [meadow](images/rendering-v2/sheets/meadow.jpg) | [mountains](images/rendering-v2/sheets/mountains.jpg) | [forest](images/rendering-v2/sheets/forest.jpg) | [dry](images/rendering-v2/sheets/dry.jpg) |
| [sky](images/rendering-v2/sheets/sky.jpg) | [fog_frost_dawn](images/rendering-v2/sheets/fog_frost_dawn.jpg) | [sunset](images/rendering-v2/sheets/sunset.jpg) | [sunset_open](images/rendering-v2/sheets/sunset_open.jpg) |
| [midnight](images/rendering-v2/sheets/midnight.jpg) | [water_shore](images/rendering-v2/sheets/water_shore.jpg) | [river_lake](images/rendering-v2/sheets/river_lake.jpg) | [water_cave_lava](images/rendering-v2/sheets/water_cave_lava.jpg) |
| [underwater_deep](images/rendering-v2/sheets/underwater_deep.jpg) | [water_shallow_top](images/rendering-v2/sheets/water_shallow_top.jpg) | [cave_emissive](images/rendering-v2/sheets/cave_emissive.jpg) | [plains](images/rendering-v2/sheets/plains.jpg) |

The [capture index](images/rendering-v2/captures.csv) records extent, scene,
tier, frame, source run, ZIP entry and SHA-256. The
[maintainer archive](https://github.com/gkehren/ft_vox/releases/tag/untagged-3a6d3acaffde9d624597)
is an unpublished GitHub draft attached to this repository. It requires
maintainer access and has no CI artifact expiry. Keep it unpublished.
Extract the ZIP and open [gallery.html](images/rendering-v2/gallery.html)
inside it. Choose a scene, compare tiers or extents, or step the High
motion frames. The player slows the nine frames to five per second.
Download the archive to verify with

```sh
python benchmarks/verify_rendering_archive.py rendering-v2-captures.zip
```

Archive SHA-256 is `53239568f962707124804efeb8ab5fd9724621c0eda8e2a6d09a0c95750ab2d2`.
There are 168 unmodified PNGs. The original matrix contributes 60 stills
at 1080p and 15 High stills at each larger extent. The additional
sunset_open campaign contributes six stills. Motion adds frames 1–8
at 1080p High for forest, mountains, sky, sunset, sunset_open, river_lake,
water_shallow_top, underwater_deep and cave_emissive.

## Reproduce the evidence

Use an idle machine, bundled pack, Release graphics build, no overlays or
debug overrides. From the repository root on the Windows reference host:

```powershell
cmake -B build -DCMAKE_TOOLCHAIN_FILE=C:/vcpkg/scripts/buildsystems/vcpkg.cmake
cmake --build build --config Release --target ft_vox_visual_tests ft_vox
$visual = "build/tests/Release/ft_vox_visual_tests.exe"
$env:FT_VOX_GPU_PROFILING = "1"
$env:FT_VOX_VALIDATION = "0"
& $visual --rendering-baseline --no-png --out build/rendering-reference/1080
& $visual --rendering-baseline --audit-1440 --no-png --out build/rendering-reference/1440
& $visual --rendering-baseline --ultrawide --no-png --out build/rendering-reference/3440
& build/Release/ft_vox.exe --seed 42 --benchmark 15 --benchmark-warmup 5 --vsync off
$env:FT_VOX_VALIDATION = "1"
& $visual --strict --out build/strict
```

On single-config builds drop Release/ and .exe. Use a fresh directory per
run. Exit 77 means unavailable device or incompatible extent/format. Reject
partial CSVs, validation errors after device setup, missing timestamps, or
anything short of **64 GPU Frame rows of 200 samples** per resolution.
For a focused retake append e.g. `--scene forest --scene sky` to a baseline
command with a separate output directory. Keep the same warmup and order.
Use the explicit --partial checker flag for a selection. See
[visual regression](visual-regression.md) for smoke vs strict comparison
and [timestamps](gpu-profiling.md) for query semantics. These are opt-in
measurements and add no GPU requirement to CPU builders.

### Mode selection

The baseline accepts repeated `--scene NAME`, one output directory and one
extent (default 1080p, `--audit-1440` or `--ultrawide`). Selection follows
matrix order. `--reverse-presets` runs Cinematic first. `--no-png` retains
the exact same nine readbacks and repeated still but omits file encoding.
Use the same mode on both sides. Never reuse an output directory for
a different campaign. Only a successful exit completes a campaign.

The parser rejects conflicting modes before SDL initialization, including
water audit, pan, reference update, comparison flags, positional reference
paths, explicit `--refs`, camera mode and all worldgen captures. The smoke
environment default applies only to the ordinary visual suite. Fixed and
adaptive worldgen modes remain independent. Check `--help` for syntax.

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
| sunset | 4217 | backlit foliage, partly obstructed | .77 / 21 |
| midnight | 4217 | moonlight | 0 / 33 |
| water_shore | 4217 | shoreline search | .35 / 11 |
| river_lake | 42 | 797,164,-610 · 90/-43, check lake columns | .38 / 7 |
| water_cave_lava | 9001 | carved pool and emissive source | .25 / 3 |
| underwater_deep | 4217 | submerged ocean | .5 / 11 |
| water_shallow_top | 4217 | edited stepped lake, near vertical | .35 / 11 |
| cave_emissive | 9001 | sealed room, lava and magma, no visible water | .25 / 3 |
| plains | 1337 | -1664,111,-4128 · 110/-31, 49 plains samples | .37 / 11 |
| sunset_open | 1337 | -1664,150,-4128 · 180/+5, western horizon | .77 / 21 |

Matrix 2 adds sunset_open. It leaves the old sunset composition intact.
The captured camera is the actual post-fixture eye. No camera corrections
are performed. Failed preconditions invalidate the campaign.

* A 17×17 grid at six-block intervals samples a 96-block square around
  the eye. Meadow requires ≥30 canopy columns and ≥60 open prairie or
  flower meadow columns. Forest needs ≥90 canopy columns. Dry needs
  ≥50 savanna, desert or badlands samples. Mountains require elevation
  ≥160 and a span of ≥40. Plains retains its separate 7×7 check with
  all columns within six blocks of 79.
* The existing frost, coastal and ocean searches must still find their
  pinned locations. The cold search requires snowy tundra or taiga.
  Shore tests low land and progressively deeper water. The lake keeps
  the basin checks. Underwater requires six blocks of overhead water.
  The shelf checks shallow water, sand and the deep side. The mixed
  cave probes both fluids. All four surface fixtures must supply eligible
  water draws on every captured frame.
* Midnight and sunset retain their day fractions and original eye cells.
  The additional sunset checks an unobstructed horizontal fan of air
  samples out to 94 blocks west. The sky eye must be above the world
  looking up. The enclosed cave requires nine roof probes and central lava.
* **Use sky as the zero-water-command control for #352.** It checks
  WaterPass's eligibility predicate and cached indirect counts on the
  actual draw list. This establishes zero eligible draws, not zero pass
  cost. The sealed cave has hidden water geometry (15 eligible commands
  in the 1080p probe). Counting commands after capacity clipping or timing
  the copies separately belongs to #352.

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
| OpaquePass / terrain, terrain_indirect, mob, mob_indirect, item, item_indirect and OverlayRenderer / overlay | packed mesh, atlas, material table, local light, fog, CSM → half-res indirect diffuse/visibility (Pass 1, skipped when SSAO is inactive) and full-res HDR + depth (Pass 2) | Opaque includes Pass 1 (when active) plus terrain in Pass 2; Mobs covers mobs and items in Pass 2 |
| WaterPass / water | HDR and depth snapshots, normals, light and sky radiance → surface color and depth | includes copies even in the dry room |
| SkyPass / skybox | view, day, procedural clouds and celestial bodies, depth test → background | sky fill stress |
| PostStack / fullscreen | luminance_downsample and exposure_adapt history when automatic, ssao and ssaoUpsample from depth, bloomExtract and bloomBlur, godRays, composite including indirect-diffuse bilateral upsample, underwater and tone map, fxaa → sRGB | SSAO, Exposure, Composite and AA are children of Post. Bloom and shafts share the remaining work, with no isolated timing |
| Game UI / game_ui, game_ui_encode and ImGui | post output and UI atlases → display | live only, smoke shaders are test-only |

Preset IDs follow [applyPresetBody](../src/Engine/EngineDefs.hpp) and
[the frame UBO](../src/Renderer/WorldRenderer.cpp). **This table is the single
source of truth for preset work limits** — other docs point here instead of
copying values. Column owners in code: shadow map, FXAA, bloom iterations,
SSAO fields and god-ray enable in `applyPresetBody`
([EngineDefs.hpp](../src/Engine/EngineDefs.hpp)); receiver taps and the Water
SSR steps/range in `WorldRenderer::updateFrameUBO`
([WorldRenderer.cpp](../src/Renderer/WorldRenderer.cpp), `cascadeTexelWorldSizes.w`
and `waterQuality`); shaft steps in `PostStack`
([PostStack.cpp](../src/Renderer/PostStack.cpp)). SSR range: High 14 steps over
40 blocks, Cinematic 26 over 64, 0 below High (sky fallback).

| ID | Preset | Shadow map | Receiver taps | Water SSR steps / range | SSAO directions × steps | SSAO radius (m) / intensity | Bloom blur iterations | Shaft steps | FXAA |
|---|---|---:|---:|---|---|---:|---:|---|---|
| 0 | Low | 1024 | 4 | 0 — sky fallback | off (4 × 2 skipped) | 0.4 / 0.25 | 1 | off | off |
| 1 | Medium | 1024 | 8 | 0 — sky fallback | 4 × 3 | 0.6 / 0.40 | 3 | 4 | on |
| 2 | High | 2048 | 12 | 14 / 40 blocks | 6 × 4 | 0.8 / 0.55 | 4 | 6 | on |
| 3 | Cinematic | 2048 | 12 | 26 / 64 blocks | 8 × 4 | 1.0 / 0.62 | 5 | 8 | on |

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
Only scopes excluded by the interval contract may be absent. Zero-length scopes can occur for empty work or
timer quantization. **Never add pass times**. Children overlap parents and
pipeline work can overlap even across siblings.

```powershell
python benchmarks/check_rendering.py benchmarks/results/rendering-v2-1080.csv
foreach ($size in 1080,1440,3440) {
    $reference = "benchmarks/results/reference/$size/baseline.csv"
    python benchmarks/check_rendering.py $reference
    python benchmarks/check_rendering.py $reference "build/rendering-reference/$size/baseline.csv"
}
python benchmarks/check_rendering.py --partial benchmarks/results/repeat/1080-1/baseline.csv
python benchmarks/test_check_rendering.py
python benchmarks/test_rendering_summary.py
python benchmarks/test_rendering_cli.py build/tests/Release/ft_vox_visual_tests.exe
python benchmarks/rendering_summary.py --check
```

* Flag a GPU Frame increase larger than the greater of 0.10 ms and
  10% at p50, 15% at p95 or 25% at p99. For individual scopes and CPU
  Record use the same percentages with a 0.05 ms floor. Flag allocation
  growth over 16 MiB per matched view. These are proposed review margins
  for small absolute costs and noisy tails. They are not confidence bounds.
* The delta margin has no absolute anchor and cannot bound an O(pixels)
  cost: at 3440×1440 a fixed 16 MiB admits roughly 4 bytes per pixel of new
  full-resolution surface, which no forward renderer can live within. Render
  targets therefore also carry an absolute ceiling of **256 MiB combined at
  3440×1440**, summed from the formats in `PostStack::createTargets`. The
  phase document that adds or removes a target records the before/after sum
  in its own evidence section, so the ceiling stays auditable in text. A
  delta exception authorises the measured growth; it never authorises
  crossing the ceiling. As of #385, combined `PostStack::createTargets`
  allocation at `3440×1440` is `158.26 MiB` (excluding the fixed ~0.02 MiB
  `m_lum*` chain; down from `181.88 MiB` on `91f96d0`, `97.74 MiB` below the
  ceiling; see [Material System V2](rendering-materials.md#half-resolution-follow-up-385)).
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

### Comparability and interval contracts

Keep the CSV and its sibling `<stem>_manifest.json` together. The test
writes binary LF CSV and a CRC32 of the exact bytes. This detects file
mixups, with no authenticity guarantee. The pack fingerprint covers the
bundled ZIP loaded by the fixture. The generator version comes from
TerrainGenerator. The GPU driver is Vulkan's numeric driverVersion. The
OS is the SDL platform name. Both source revisions use the same build
checkout since the harness and engine are built together. Unknown source
information on builds without Git cannot establish a trusted control.

| Metadata class | Comparison policy |
|---|---|
| Workload and environment | Match extent, CPU, target architecture, compiler ID/version, flags, GPU, driver, OS, build configuration, format, validation, profiling, generator, pack, submission, readback and sampling protocol, scene and preset order, fixture ID, eye, angles, FOV, radius, distances, effective fog, seed, day, time, medium, exposure and resident chunk count. Reject differences. |
| Renderer work | Show changes in eligible opaque chunks, opaque/water draw and index counts and shadow-list size. Culling and mesh changes alone do not invalidate a comparison. |
| Intentional quality change | List each changed graphics key by scene and tier. Require a nonempty `--quality-reason "…"` and label the comparison a quality tradeoff. This does not bypass incompatible workload or interval schemas. |
| Provenance | Record campaign ID, revision, dirty flag, build time and CSV checksum. Revision changes alone never block a comparison. Dirty builds, unknown Git IDs or unavailable build identity require an explicit experimental reason. They are ineligible for official references. |

Schema 0 describes the historical 15-scene matrix only. Its source map
binds each scene and all four tiers to a run. Unknown build-time harness
metadata stays null. Validate historical files individually. Schema 1 retains the
16-scene repeatability study and original targeted retakes. It cannot
establish hardware or voxel parity with schema 2. Compare like versions
only. Use schema 2 for new performance claims. A targeted manifest explicitly records partial coverage. Even
with `--partial`, all tiers and all required metrics must be present.

Interval contract 1 requires GPU Frame, Uploads, Shadow, Opaque, Overlays,
Water, Sky, Post, Exposure, Mobs, Mob shadow 0/1/2, Composite and CPU Record
for every preset. SSAO and AA (FXAA) are required above Low and forbidden
on Low. Empty intervals may be zero except for an entirely zero GPU Frame.
The checker derives 990 historical or 1,056 current rows from the schema.
For future profiling changes add an explicit version and tests to both
producer and reader. Never silently intersect the two metric sets.

### Schema 2 source identity

The fixture ID is `<scene>-vox1-<CRC32>`. After all edits and remeshing,
the harness sorts resident chunks by X then Z. For each it hashes the
decimal X,Z origin with a colon delimiter and every material byte in
storage order. Only changes affecting that scene change its fingerprint.
The CRC is a drift detector, not a cryptographic proof. Version the vox1
encoding if order or serialization changes. Extend the fingerprint and
schema before adding non-voxel fixtures such as moving entities. No mesh
or GPU buffer participates in source identity.

After timing, counters use CPU draw caches before command capacity limits.
Opaque chunks are entries with renderable opaque draws. Shadow chunks are
candidate list entries. The counts measure eligibility, not rasterization.
They leave room for future culling optimizations without weakening the
source comparison. The checker validates the full graphics field set,
finite camera and fog inputs, vertical FOV in (0,180), pitch within ±89°,
positive exposure, legal tiers and the single-slot submission protocol.
The frost fixture intentionally caps visibility at 128 inside its 192-block
full mesh radius. Only that specific near/far inversion is accepted.

The CPU brand is queried on the execution host. Target ISA, compiler and
configuration-specific options come from the compiled harness and CMake.
When identity is unavailable the manifest states this explicitly. A local
run may supply `--provenance-reason "local uncommitted profiling probe"`.
This warns and labels the experiment, without waiving hardware mismatches
or granting a graphics exception. Different valid Git revisions are allowed.

## Official comparison baseline · schema 2

Use [1080p](../benchmarks/results/reference/1080/baseline.csv),
[1440p](../benchmarks/results/reference/1440/baseline.csv) and
[ultrawide](../benchmarks/results/reference/3440/baseline.csv) with their
adjacent manifests as the controls. All three are from clean revision
`eabec75b04e1`, MSVC 19.52.37029.0 x86_64 Release, Ryzen 7 9800X3D,
RTX 4070 Ti, validation off. Each new process recorded 16 scenes × four
presets in forward order, with manual exposure 1.25, 30 discarded frames
and 200 timed frames per view. No concurrent builds or benchmark runs,
no PNG encoding and no change to the original art archive.

The manifests retain the original commit IDs from before the rebase on
ea1633a. To reconstruct the measured source, apply the diff of the schema
commit aa6de30 to the prior PR tip cbe54a0. A separate Git index reproduced
the exact capture tree `d861fad30ab4c44140e3783f982e6c14d9531502`.
The rebase incorporated #373's worldgen galleries and regression suite.
The renderer and Rendering V2 workloads stayed unchanged.

The first table reports the median of 16 scene percentiles, the worst
individual scene p95 in milliseconds and maximum device-local allocation.
Use the matched **scene row** for alerts. Confirm with three paired runs
as described above. No single result establishes a regression.

<!-- rendering:reference -->
| Extent | Preset | p50 | p95 | p99 | Largest scene p95 | Max local MiB |
| --- | --- | --- | --- | --- | --- | --- |
| 1920×1080 | Low | 0.725 | 0.946 | 1.108 | river_lake 3.233 | 523.2 |
| 1920×1080 | Medium | 0.869 | 1.187 | 1.346 | mountains 1.439 | 523.2 |
| 1920×1080 | High | 1.055 | 1.319 | 1.516 | river_lake 1.887 | 559.2 |
| 1920×1080 | Cinematic | 1.124 | 1.424 | 1.624 | river_lake 1.955 | 559.2 |
| 2560×1440 | Low | 1.003 | 1.405 | 1.594 | river_lake 3.915 | 600.3 |
| 2560×1440 | Medium | 1.258 | 1.687 | 1.859 | mountains 2.051 | 600.3 |
| 2560×1440 | High | 1.597 | 1.969 | 2.114 | river_lake 2.481 | 636.3 |
| 2560×1440 | Cinematic | 1.726 | 2.164 | 2.256 | river_lake 2.563 | 636.3 |
| 3440×1440 | Low | 1.251 | 1.839 | 1.943 | forest 2.902 | 662.2 |
| 3440×1440 | Medium | 1.625 | 1.901 | 2.019 | forest 2.393 | 662.2 |
| 3440×1440 | High | 2.010 | 2.313 | 2.452 | water_shore 2.867 | 698.2 |
| 3440×1440 | Cinematic | 2.104 | 2.527 | 2.555 | water_shore 3.170 | 698.2 |
<!-- /rendering:reference -->

Median of scene p50 values in milliseconds. Post includes SSAO. CPU
Record is separate from GPU time.

<!-- rendering:passes -->
| Width | Preset | Shadow | Opaque | Water | Sky | Post | SSAO | CPU Record |
| --- | --- | --- | --- | --- | --- | --- | --- | --- |
| 1920 | Low | 0.245 | 0.292 | 0.051 | 0.057 | 0.049 | off | 0.096 |
| 1920 | Medium | 0.239 | 0.284 | 0.052 | 0.057 | 0.208 | 0.083 | 0.115 |
| 1920 | High | 0.288 | 0.289 | 0.071 | 0.057 | 0.263 | 0.129 | 0.122 |
| 1920 | Cinematic | 0.289 | 0.289 | 0.079 | 0.056 | 0.302 | 0.158 | 0.121 |
| 2560 | Low | 0.249 | 0.474 | 0.097 | 0.093 | 0.086 | off | 0.096 |
| 2560 | Medium | 0.240 | 0.439 | 0.095 | 0.090 | 0.367 | 0.145 | 0.114 |
| 2560 | High | 0.292 | 0.445 | 0.106 | 0.090 | 0.466 | 0.223 | 0.117 |
| 2560 | Cinematic | 0.292 | 0.445 | 0.109 | 0.090 | 0.541 | 0.280 | 0.121 |
| 3440 | Low | 0.239 | 0.579 | 0.175 | 0.117 | 0.126 | off | 0.097 |
| 3440 | Medium | 0.246 | 0.580 | 0.173 | 0.116 | 0.493 | 0.187 | 0.116 |
| 3440 | High | 0.305 | 0.587 | 0.182 | 0.116 | 0.612 | 0.289 | 0.121 |
| 3440 | Cinematic | 0.306 | 0.587 | 0.184 | 0.116 | 0.719 | 0.371 | 0.122 |
<!-- /rendering:passes -->

## Historical GPU results · schema 0 · 16 December 2026

Windows 11 Pro build 26300. The [1080p](../benchmarks/results/rendering-v2-1080.csv),
[1440p](../benchmarks/results/rendering-v2-1440.csv) and
[ultrawide](../benchmarks/results/rendering-v2-3440.csv) CSVs contain the
per-view evidence. The summary gives the median of 15 scene percentiles
per tier, in milliseconds. Each scene has equal weight. These are separate
percentiles per scene, not pooled frame distributions.

<!-- rendering:overview -->
| Extent | Preset | p50 | p95 | p99 | Largest scene p95 | Max local MiB |
| --- | --- | --- | --- | --- | --- | --- |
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
<!-- /rendering:overview -->

### Where time goes

High preset, 3440×1440, p50 milliseconds. AO is nested inside Post.
The CPU column is independent wall time.

<!-- rendering:detail -->
| Scene | GPU Frame | Shadow | Opaque | Water | Sky | Post | SSAO | CPU Record |
| --- | --- | --- | --- | --- | --- | --- | --- | --- |
| meadow | 2.173 | 0.562 | 0.674 | 0.208 | 0.144 | 0.583 | 0.269 | 0.136 |
| mountains | 2.569 | 0.522 | 0.683 | 0.150 | 0.244 | 0.438 | 0.191 | 0.133 |
| forest | 3.034 | 0.602 | 0.831 | 0.184 | 0.099 | 0.644 | 0.292 | 0.131 |
| dry | 2.156 | 0.398 | 0.756 | 0.184 | 0.084 | 0.608 | 0.287 | 0.140 |
| sky | 1.707 | 0.356 | 0.011 | 0.098 | 0.725 | 0.509 | 0.035 | 0.116 |
| fog_frost_dawn | 2.155 | 0.325 | 0.663 | 0.171 | 0.252 | 0.739 | 0.280 | 0.127 |
| sunset | 2.122 | 0.176 | 0.639 | 0.172 | 0.143 | 0.988 | 0.601 | 0.119 |
| midnight | 1.546 | 0.167 | 0.307 | 0.166 | 0.310 | 0.595 | 0.348 | 0.111 |
| water_shore | 2.419 | 0.246 | 0.864 | 0.456 | 0.134 | 0.720 | 0.454 | 0.115 |
| river_lake | 2.366 | 0.561 | 0.843 | 0.296 | 0.056 | 0.609 | 0.283 | 0.131 |
| water_cave_lava | 1.923 | 0.111 | 0.382 | 0.262 | 0.005 | 1.156 | 0.767 | 0.107 |
| underwater_deep | 1.237 | 0.063 | 0.159 | 0.314 | 0.063 | 0.636 | 0.323 | 0.102 |
| water_shallow_top | 2.212 | 0.054 | 0.354 | 0.687 | 0.005 | 1.086 | 0.839 | 0.105 |
| cave_emissive | 1.767 | 0.106 | 0.351 | 0.129 | 0.005 | 1.156 | 0.769 | 0.108 |
| plains | 2.005 | 0.491 | 0.620 | 0.209 | 0.083 | 0.601 | 0.286 | 0.126 |
<!-- /rendering:detail -->

Start terrain investigations in forest and river_lake, where Opaque leads
and shadow work remains substantial. Sky becomes the largest interval when
the view points up. Post leads in the sealed room and over the shallow
shelf, with a large AO child. Water rises from 0.129 ms in the sealed room
to 0.687 ms above the shelf. At 2560×1440 the same pair measures 0.062
and 0.450 ms. Those are complete Water intervals. The cave contains hidden water draws. Use the sky control and an explicit
A/B skip experiment to measure removable work.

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

### Historical retake provenance

The historical sidecars map final scenes (all four tiers) back to the
capture directories. Directory names are retrospective run IDs, not
fabricated timestamps. [Original interval files](../benchmarks/results/rendering-history)
remain available. The generator verifies each retained source row against
its published metrics and allocation.

| Original run | Decision and reason |
|---|---|
| 1080 | Replaced the entire run after overlapping compilation. final1080 is the published file, with meadow renamed and the guarded plains added. |
| spot | Plains scouting only, lower eye and obstructed composition. Excluded from the historical matrix. |
| 1440 | Replaced the first three views after compilation and scouting. extra1440 contains meadow (formerly plains), mountains, forest and the added open plains. |
| 3440 | Kept the original rows. The old plains label became meadow. extra3440 supplies the new open plains only. |

Historical PNGs belong to the selected source per sidecar. Retakes for
the repeatability study are separate runs and never overwrite these rows.
Only this Windows GPU was measured. Linux, MoltenVK, integrated GPUs and
different drivers need their own paired controls.

### Historical repeatability study · schema 1

[Nine independent campaigns](../benchmarks/results/repeat) cover dry,
mountains, forest, river_lake, water_shallow_top, sky and cave_emissive
at each extent with all four presets. Each fresh process used the same
clean 0a41920 Release binary, hardware, driver, profiling, fixed manual
exposure and readbacks. No concurrent builds or GPU benchmarks. No
clock lock or thermal telemetry was available. Background OS activity
was uncontrolled. The order was forward, reverse, forward. Only this
analysis allows reversed tiers, after verifying the prescribed order.
The main comparison tool treats order as a protocol input.

To reproduce, use the three resolution commands above with these
additional arguments, a new output directory per invocation, and
`--reverse-presets` on the second round only. Run extents in order
1080, 1440, 3440 within each round.

```text
--no-png --scene dry --scene mountains --scene forest --scene river_lake --scene water_shallow_top --scene sky --scene cave_emissive
```

[Per-case results](../benchmarks/results/rendering-variation.csv) give
each run, median, min, max and relative range (100 × range / median).
A positive range at zero median has undefined relative spread. The
absolute floor still applies. Use `--write-data` on the summary script
to regenerate the CSV, then `--update-doc` to replace only marked
sections. `--check` verifies the data and document without writing.
The study preserves all samples, including tails.

Each row below counts review flags across 28 matched scene/tier cases per
extent. Other intervals have 434 cases per extent. A flag means the range
of three runs exceeds the original margin at the median. No frames removed.

<!-- rendering:repeats -->
| Width | Frame p50 | Frame p95 | Frame p99 | Other p50 | Other p95 | Other p99 | Memory |
| --- | --- | --- | --- | --- | --- | --- | --- |
| 1920 | 2 | 23 | 13 | 14 | 72 | 99 | 0 |
| 2560 | 3 | 14 | 8 | 9 | 81 | 87 | 0 |
| 3440 | 6 | 17 | 9 | 11 | 82 | 86 | 0 |

Selected tails in milliseconds

| Width | View | Tier | Metric | Stat | Run 1 | Run 2 | Run 3 | Median | Range % | Decision |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| 1920 | mountains | Low | GPU Frame | p99 | 1.890 | 1.478 | 1.312 | 1.478 | 39.11 | review |
| 1920 | river_lake | High | GPU Frame | p95 | 1.464 | 1.841 | 1.445 | 1.464 | 27.05 | review |
| 1920 | river_lake | Cinematic | GPU Frame | p95 | 1.541 | 2.048 | 1.531 | 1.541 | 33.53 | review |
| 2560 | dry | Low | GPU Frame | p99 | 1.443 | 1.421 | 1.941 | 1.443 | 36.04 | review |
| 2560 | dry | Low | Opaque | p99 | 0.726 | 0.784 | 0.897 | 0.784 | 21.80 | within |

Median across the seven repeated scenes in milliseconds

| Width | Tier | Stat | Run 1 | Run 2 | Run 3 |
| --- | --- | --- | --- | --- | --- |
| 1920 | High | p95 | 1.057 | 1.270 | 1.276 |
| 1920 | Cinematic | p95 | 1.349 | 1.561 | 1.267 |
| 2560 | Low | p99 | 1.985 | 1.421 | 2.035 |
| 2560 | Medium | p99 | 1.585 | 1.636 | 1.520 |
<!-- /rendering:repeats -->

**Interpretation for review.** Of 84 frame cases, 11 exceeded the p50
margin, 54 the p95 margin and 30 the p99 margin. None crossed the memory
margin. The original 1440p Low dry spike (10.388 ms frame, 9.707 ms
Opaque p99) did not recur at that magnitude. The frame still varied
by 36% of its median. The High/Cinematic p95 and Low/Medium p99 rankings
also changed across runs of this subset. The seven-view medians cannot
replace the historical 15-view medians. These samples do not isolate
clock scaling, preset order or scheduling effects.

Keep the proposed percentages and floors unchanged as alerts. Subject to
maintainer approval, prioritize paired p50 and memory comparisons. For
unstable cells, require paired repeats and inspection of the underlying
passes before attributing a tail increase to a patch. A spike merits
investigation regardless of whether the three-run median moves. No
single-run p95/p99 gate is justified by this data.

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

All 180 historical scene/tier/extent combinations completed with repeatable stills
and nine-frame captures. The CSV checker accepted each 990-row report.
The [matrix 2 verification](../benchmarks/results/repeat/all16/baseline.csv)
covered 64 views at 1080p without PNG encoding. Separate open1080, open1440
and open3440 runs retained sunset_open at all tiers. The 252 repeated
views use the same seven-scene selection at three extents. They are
independent from the older controls.

Release builds of ft_vox, ft_vox_visual_tests and ft_vox_headless
succeeded. CoreIncludeGuard, HeadlessDeps, VisualLookDefaults, GpuProfile
and VisualImageMetrics passed. The Python suites cover 15 checker tests,
six report tests and two CLI tests including 22 rejected invocations.
The private draft asset and local archive share the SHA-256 above.
The archive verifier checked the original PNG dimensions, IDs and hashes.

### Vulkan validation on Windows

The registered SDK path was stale. For these processes only, `VK_LAYER_PATH`
pointed to the x64 Khronos layer extracted from LunarG SDK 1.4.370.0.
With RTSS present, the initial probe reproduced the two known swapchain
and image-view VUIDs in [Vulkan validation](vulkan-validation.md).
With RTSS stopped, each [targeted run](../benchmarks/results/validation/)
reported `validation=yes` and completed `sky` and `water_shallow_top`
at all four presets. Each extent produced eight views and 132 intervals.
No VUID or validation error appeared during initialization, preset and
shadow-size changes, readback, timing, scene reset or shutdown. The loader
still warned about three GalaxyOverlay layer names. These logs cover this
Windows device only. Validation timings are excluded from the controls.

### Integration with #373

After rebasing onto ea1633a, the fixed baseline and six specialist galleries
(ecology, hydrology, geology, vegetation, landmarks and underground) produced
45/45 images. Adaptive exploration reproduced [the published refusal](worldgen-v4-final.md)
at `s863251_transect_sw1536`, where a solid voxel at (−1088, 78, −1088)
prevents capture. Exit 1 and 15/16 captures match #373. All 60 successful
PNGs matched the published files byte for byte. Only `gpu_frame_ms`
differed in their per-view manifest records.

An additional adaptive probe of the specialist galleries refused `entrance`
at (6074, 92, −6185). Lifting this underground camera above the surface
changes the requested view. Keep the published fixed camera for this gallery.
The worldgen capture function matches main. The CLI test requires the
incompatibility diagnostic for each worldgen mode combined with Rendering V2.

Water audit and the FXAA pan completed. A separate `sky` probe combined
`--ultrawide --reverse-presets --no-png` and produced four views and 66
intervals. Its build included pending report edits, so the checker required
an explicit experimental provenance reason. No probe timing enters the tables.

Before the rebase, 34 strict and 31 smoke mismatches matched the a087248
control outputs byte for byte. Main incorporated the approved #373 references
and cave adjustment. This branch changes neither goldens nor tolerances.
After integration, all 35 strict scenes were within tolerance and all seven selected CTest checks passed, including VisualRegression smoke and WorldgenBenchmarkSummary.
