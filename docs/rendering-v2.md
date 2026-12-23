# Rendering V2 · Voxel Naturalism

Phase A of #349, proposed for art and performance review in #350. Use
[main a087248](https://github.com/gkehren/ft_vox/commit/a087248) as the
control after World Generation v4. The capture adapter changes only test
code. Keep the existing golden images throughout baseline review.

Phase F records [sky, cloud lighting and wind evidence](rendering-weather.md) for #355.

Phase H records [post-processing, motion and GPU comparisons](rendering-post.md) for #357.

Phase I compares the integrated renderer to Phase A in the [review report](rendering-integration.md).
The campaign result tables moved to [the historical records archive](benchmarks/rendering-v2-campaigns.md); the sections below are the normative direction, measurement rules and budgets.

Follow-up [#385](rendering-materials.md#half-resolution-follow-up-385) moves
the diffuse-plus-visibility attachment to half resolution (`RGBA16F` + `D32F`
ROP pass), bringing all three measured extents back under the 16 MiB
device-local delta margin vs Phase A (`+3.87 / +5.74 / +7.71 MiB`).
[#575](rendering-materials.md#depth-prepass-and-ao-before-lighting-575) then
removes both targets by computing AO before lighting.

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
| OpaquePass / terrain, terrain_depth, mob, mob_shadow, item and OverlayRenderer / overlay | packed mesh, atlas, material table, local light, fog, CSM, AO → scene depth, then full-res HDR | Depth prepass covers terrain, mobs and items; Opaque covers lit terrain; Mobs covers lit mobs and items |
| WaterPass / water | HDR and depth snapshots, normals, light and sky radiance → surface color and depth | includes copies even in the dry room |
| SkyPass / skybox | view, day, procedural clouds and celestial bodies, depth test → background | sky fill stress |
| PostStack / fullscreen | ssao and ssaoUpsample from the prepass depth, before lighting; then luminance_downsample and exposure_adapt history when automatic, bloomExtract and bloomBlur, godRays, composite including underwater and tone map, fxaa → sRGB | SSAO runs between Depth prepass and Opaque. Exposure, Composite and AA are children of Post. Bloom and shafts share the remaining work, with no isolated timing |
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

| ID | Preset | Shadow map | Receiver taps | Water SSR steps / range | SSAO directions × steps | SSAO radius (m) / intensity | Bloom levels below half size | Shaft steps | FXAA |
|---|---|---:|---:|---|---|---:|---:|---|---|
| 0 | Low | 1024 | 4 | 0 — sky fallback | off (4 × 2 skipped) | 0.4 / 0.25 | 3 | off | off |
| 1 | Medium | 1024 | 8 | 0 — sky fallback | 4 × 3 | 0.6 / 0.40 | 4 | 4 | on |
| 2 | High | 2048 | 12 | 14 / 40 blocks | 6 × 4 | 0.8 / 0.55 | 5 | 6 | on |
| 3 | Cinematic | 2048 | 12 | 26 / 64 blocks | 8 × 4 | 1.0 / 0.62 | 5 | 8 | on |
| 4 | Performance | 512 | 1 | 0 — sky fallback | off | off | 0 | off | off |

Performance (ID 4) also uses `renderScale = 0.67`, two shadow cascades, and
disables auto-exposure (manual exposure only). Low also disables directional shadow sampling on water. These are work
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

(`rendering_summary.py --check` verifies the generated tables in the
[campaign records archive](benchmarks/rendering-v2-campaigns.md) against the
committed CSVs.)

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
  #575 removes two of its targets, `14.17 MiB` at this extent.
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
binds each scene and the original four tiers (Low–Cinematic) to a run. Unknown build-time harness
metadata stays null. Validate historical files individually. Schema 1 retains the
16-scene repeatability study and original targeted retakes. It cannot
establish hardware or voxel parity with schema 2. Compare like versions
only. Use schema 2 for new performance claims. A targeted manifest explicitly records partial coverage. Even
with `--partial`, all tiers and all required metrics must be present.

Interval contract 1 requires GPU Frame, Uploads, Shadow, Opaque, Overlays,
Water, Sky, Post, Exposure, Mobs, Mob shadow 0/1/2, Composite and CPU Record
for every preset. SSAO and AA (FXAA) are required on Medium–Cinematic and
forbidden on Low and Performance (ID 4). Contract 2 (#575) adds Depth prepass
for every preset; SSAO is no longer part of Post there. Empty intervals may be zero except for an entirely zero GPU Frame.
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

## Historical campaign records

The campaign result tables and provenance records moved out of this reference
doc into [rendering-v2-campaigns.md](benchmarks/rendering-v2-campaigns.md)
(docs/benchmarks/). The tables are generated from the committed CSVs in
[benchmarks/results](../benchmarks/results/) and verified by
`python benchmarks/rendering_summary.py --check`:

| Record | Location |
| --- | --- |
| Official schema-2 baseline summary tables (reference, pass costs) | [archive](benchmarks/rendering-v2-campaigns.md#official-comparison-baseline--schema-2) |
| Historical schema-0 GPU results, per-scene detail, retake provenance | [archive](benchmarks/rendering-v2-campaigns.md#historical-gpu-results--schema-0--16-december-2026) |
| Schema-1 repeatability study, streaming cross-check, validation and #373 integration records | [archive](benchmarks/rendering-v2-campaigns.md) |
| Raw campaign data (CSVs, manifests, streaming report, validation logs) | [benchmarks/results](../benchmarks/results/) |
