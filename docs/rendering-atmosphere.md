# Regional atmosphere

Rendering V2 Phase E (#354) keeps the world and network formats unchanged.
The input to each frame is a camera-local estimate. Two regions in the same
vista share the camera's palette. Surface height and skylight still vary per
pixel.

## Environment inputs

`RenderWorldBridge::sampleEnvironment` takes a nonblocking shared lock
(`try_to_lock`, defensive against any future off-thread exclusive writer;
current exclusive writers run on the main thread) and reads at most 36
published columns on the existing eight-block lattice. The
24-block kernel weights each point by the square of one minus normalized
squared distance. Unknown chunks contribute no weight. Contention, an empty
neighborhood and zero-height columns use the plains fallback at 64 blocks.
The latter matters on clients with voxel-only backing because biome ordinal
zero means frozen ocean. No noise graph, hydrology query or chunk request runs
in this path.

| Component | Domain | Source and consumer |
| --- | --- | --- |
| x | −1 to 1 | Signed biome warmth, for ochre dust and violet frost tint |
| y | 0 to 1 | Biome moisture, for mist strength and height falloff |
| z | 48 to 144 blocks | Smoothed terrain elevation, for the local layer base |
| w | 0 to 1 | Fraction of nearby ocean, beach, reef and river biomes, for maritime humidity and tint |

Engine filters the vector with a 200 ms exponential response, clearing it
on world reset or manual mode. Each application starts with the freshly
derived time and distance parameters. The visual harness samples the spatial
field directly so fixed views have no history dependency. The current column
contract does not publish v4 climate, relief or hydrologic distance. The
height field approximates relief and a water biome approximates proximity.
The worldgen v4 climate/hydrology phases (#342/#343) have since shipped and
the #358 integration review is complete (see
[Rendering V2 integration review](rendering-integration.md)), but replacing
these inputs at this seam remains open — `sampleEnvironment` still consumes
the biome + height approximation (`atmosphere::environment(biome, height)`).
A player-built pond does not change climate.

Day time, sun direction and the existing sky clock remain the shared creative
inputs. There is no separate wind clock, simulated weather or cloud shadow
map. Phase F (#355, shipped — see [Sky, cloud light and wind](rendering-weather.md))
uses this same field and clock: cloud cover now modulates the direct sunlight
term via `cloudSunlight()` (`weather.inc.glsl`, up to 39% removal) in
`surface_lighting.inc.glsl` (terrain/mobs/items), `water.frag.glsl`,
`composite.frag.glsl` and `shafts.frag.glsl` (one midpoint estimate).
Automatic mode follows the regional palette and
scales fog start/end/density with view distance. Manual mode uses the
authored fog controls (`fogStart`, `fogEnd`, `fogDensity`, `fogColor`) with
full linear weight; both modes always publish `atmosphereRange`
(`lightParams.z`) so the streaming boundary stays dissolved.

## Linear HDR and medium order

1. Terrain, mobs and drops write untransported surface radiance. The diffuse
   attachment stores vertex-occluded indirect light and vertex visibility.
   Alpha in the scene image is `tag + round(255 * skyReach) / 512`. Zero
   identifies sky, clear, and debug output; completed water writes
   `kSurfaceWater = 3` (carrying its stored haze for composite). Read the
   integer part at level zero without filtering. Overlay blending preserves alpha.
2. Water samples that pre-air history for refraction and SSR. It applies
   column transport, reflections and foam, then air to the interface once.
   The `kSurfaceWater = 3` tag excludes it from later opaque SSAO and duplicate
   air transport. #356 owns the
   secondary reflected path and improvements to the interface transition.
3. Exposure and bloom sample scene HDR before opaque air. This means bright
   distant surfaces can still meter or bloom through haze. #357 should
   review that ordering during post integration. Composite subtracts the
   additional diffuse occlusion, reconstructs the surface from live depth
   and applies air only to diffuse and lava tags. It adds bloom and the
   optional shaft term before tone mapping.
4. Submersion suppresses camera air and the shaft pass. Underwater composite
   owns attenuation and caustics along the eye path. The current medium
   switch is binary. Orthographic overview bypasses aerial transport.

The analytic model integrates a constant-density layer below the base and
an exponential profile above it. A crossing ray splits at the base. The
upper segment uses the integral mean of the exponential with a short series
near zero to avoid cancellation.

* **Automatic mode (`automaticAtmosphere == true`):** density and a smooth
  42% regional linear haze term combine through transmission so short
  biome ranges preserve distant silhouettes. Over 65–95% of the view range
  (`lightParams.z`) the remaining surface contribution fades to zero and
  the palette blends toward `analyticSkyRadiance` (evaluated only where
  `edge > 0`), floored by `nightAerial * nightFactor` so midnight horizons
  retain their readability lift.
* **Manual mode (`automaticAtmosphere == false`):** `linearFog` carries
  full weight (`1.0`) so `fogEnd` reaches full fog, while the same 65–95%
  residency fade over `lightParams.z` (`atmosphereRange`) prevents manual
  defaults from exposing a hard terrain cutoff at the streaming edge.

The stronger of surface skylight and eye skylight faded in over 4–48 blocks
gates the result. A sealed cave has zero reach at both ends.

## Shafts and controls

The Post panel offers opaque haze and shaft energy (4×) diagnostics. Light
shafts use the existing half-resolution target and live nearest depth, frame
set and scene shadow array. The scene set is borrowed for the lifetime of
PostStack. The shadow descriptor follows the same resize and resource-pack
updates as opaque shading. No new image, per-frame descriptor rewrite,
readback, history or synchronization point is required by this feature.

Shaft step counts per preset (Low off, Medium 4, High 6, Cinematic 8) are owned
by the master preset table in
[rendering-v2.md](rendering-v2.md#what-the-timestamps-cover). Each step spans a
2×2 half-res block across 4 Bayer phases, so samples across the block are 4× the
step count (Medium: 4 steps = 16 samples).

Low retains analytical directional haze. Explicitly enabling shafts on Low
uses four steps. Half-resolution depth is reconstructed from the minimum of
the 2×2 full-resolution footprint via one hardware `textureGather`, keeping
silhouette edges conservative. Each step applies a deterministic 2×2 Bayer
sub-step offset (mean 0.5) so a 2×2 half-resolution block (4×4 full-res
pixels) spans four depth phases — each full-res pixel bilinearly blends
adjacent half-res texels (0.75/0.25 per axis) without temporal flicker —
and takes one hardware shadow comparison via the shared `csmSamplePointLit`
helper (`csm.inc.glsl`) within the shorter of the visible segment, cascade
range and 96 blocks. The forward lobe uses the view and solar directions in
world space. Only the solar half of the directional shadow cycle contributes.
Eye skylight, extinction and scattering exposure scale the contribution. No
time boost, screen-edge cutoff or frame accumulation is involved.
Half-resolution linear reconstruction can soften thin occluders and sparse
steps (4–8 real samples per half-resolution pixel) may miss very narrow
shafts. The legacy radial comparison replaces the volume exclusively for A/B
inspection and the #158 projection test. Its boost controls apply only in
that mode.

Where the four half-resolution samples around a pixel stop at clearly different
distances, composite keeps those whose ray length (stored in alpha) matches the
pixel (issue #578). Light no longer crosses silhouettes. Everywhere else the
plain linear filter still averages the Bayer phases.

## Evidence on Windows

The [paired measurements](../benchmarks/results/rendering-phase-e.csv)
record every available GPU interval, CPU record time and device-local bytes.
Release MSVC 19.52, Ryzen 7 9800X3D, RTX 4070 Ti, Vulkan driver 2605432832,
default pack CRC32 3008251139. Each capture used 30 warmup and 200 measured
frames, manual exposure, one offscreen frame in flight, no validation or
timed readback. The harness also rendered a repeat still and nine camera
positions at 1/16-block increments. Only the 1080p series retained paired
PNGs for both builds at every step. Fixture hashes, eye poses, geometry
counts, tier settings and exposure matched. The initial control binary was
4c450a3, which differs from main b17be18 only in documentation and evidence.
The three repeats used a fresh build of an archive of b17be18.

Pair 0 is a **pre-fix exploratory sweep** (recorded on the initial commit
`884531e`, before the `edge > 0` gate, `textureGather` min-depth and 4/6/8
Bayer-dithered shaft pass) of mountains, forest, dry, fog_frost_dawn,
sunset, midnight, water_shore, underwater_deep and cave_emissive, all four
tiers. Some builds overlapped these captures. The following numbers are
medians across nine scenes of each per-scene GPU frame percentile in ms.
The CSV retains the individual results, including spikes.

| Extent | Preset | Before p50 / p95 / p99 | After (pre-fix `884531e`) p50 / p95 / p99 |
| --- | --- | --- | --- |
| 1920×1080 | Low | 0.939 / 2.050 / 2.404 | 0.682 / 1.722 / 2.542 |
| 1920×1080 | High | 1.186 / 1.915 / 3.177 | 1.256 / 2.499 / 2.808 |
| 2560×1440 | Low | 1.009 / 2.366 / 2.542 | 1.142 / 2.490 / 2.605 |
| 2560×1440 | High | 1.743 / 2.493 / 3.416 | 1.684 / 2.873 / 3.120 |
| 3440×1440 | Low | 1.365 / 2.431 / 2.605 | 1.516 / 2.861 / 2.964 |
| 3440×1440 | High | 2.456 / 3.823 / 4.986 | 2.716 / 3.707 / 3.837 |

Pre-fix Pair 0 flagged 38/108 GPU frame p50, 52/108 p95 and 42/108 p99
comparisons.

Pairs 1–3 repeat 1080p mountains, forest and dry on the **revised build** in
D/E, E/D, D/E order, without concurrent builds. The aggregated CSV is
reproduced and manifest-validated by
[`benchmarks/phase_e_report.py`](../benchmarks/phase_e_report.py) against
each run's `baseline_manifest.json`.

After skipping `analyticSkyRadiance` when `edge == 0`, replacing the four
depth fetches with `textureGather`, and pairing 2×2 Bayer sub-step dithering
with 4/6/8 real samples per half-resolution pixel, all three Cinematic Post
p50 medians sit below the 0.050 ms budget floor (no performance exception
requested). Median-of-run Cinematic (Tier 3) results follow.

| Scene | Metric | Before p50 (ms) | After p50 (ms) | Delta (ms) | Floor (ms) |
| --- | --- | ---: | ---: | ---: | ---: |
| Mountains | Post | 0.244736 | 0.285696 | +0.040960 | 0.050 |
| Forest | Post | 0.309248 | 0.353280 | +0.044032 | 0.050 |
| Dry | Post | 0.311296 | 0.354304 | +0.043008 | 0.050 |
| Mountains | Composite | 0.035840 | 0.044032 | +0.008192 | 0.050 |
| Forest | Composite | 0.044032 | 0.054272 | +0.010240 | 0.050 |
| Dry | Composite | 0.045056 | 0.054272 | +0.009216 | 0.050 |
| Mountains | GPU Frame | 1.338080 | 1.343420 | +0.005340 | 0.100 |
| Forest | GPU Frame | 1.564190 | 1.571840 | +0.007650 | 0.100 |
| Dry | GPU Frame | 1.188000 | 1.229470 | +0.041470 | 0.100 |

Opaque p50 dropped by 0.015–0.037 ms across the three scenes because camera
air moved out of the opaque shaders into composite. The device-local
allocation delta was zero for every matched row. Across all 12 scene×tier
combinations in Pairs 1–3, zero `Post` or `Composite` p50 flags remain; 30
individual scope flags persist (27 p95/p99 tail flags plus 3 `dry` Low p50
flags on untouched `Shadow`/`Opaque`/`GPU Frame` where shafts are disabled),
with discrete ~0.25–0.55 ms jumps (e.g. `mountains` Cinematic `Composite`
p95 `0.0461 → 0.5468 ms` on a 0.044 ms p50 scope, `dry` Low `Water` p99
`0.1434 → 0.7680 ms`, `dry` Low `Shadow` p95 `0.4491 → 1.0470 ms`) consistent
with GPU boost-clock / timestamp quantization noise. The remaining matrix,
live streaming, tail latency and cross-platform checks were taken up in the
#358 integration review — see
[Rendering V2 integration review](rendering-integration.md), which records
the live-streaming cross-check and the Windows-only platform coverage
limitation.

## Visual review

The initial full extinction at authored fog end obscured short-range
fixtures. The separate range fade restored the treeline and the cave-mouth
luma invariant. The updated references were generated into a staging
directory with `--update-references` and compared against the old images.
Only 15 images outside existing thresholds were promoted.

* Noon, automatic exposure, cascade and both silhouette views show more
  mid-distance structure, particularly in the trees below the camera.
* Frost dawn and dry sunset retain different violet and peach horizons.
  The sunset and mob/item scenes lose the old radial glare and inherit
  the new background contrast.
* Shore, grazing water and river confluence reflect the new regional
  grading and pre-air water history. The underwater, cave, midnight and
  remaining river references stay unchanged.

Run `ft_vox_visual_tests --strict --scene godray_alignment --out build/shaft-check`
for the legacy projection comparison and the production rotation probe.
The latter writes 17 views of isolated shaft energy and checks continuity
at the viewport boundary. Use `--rendering-baseline --scene forest --out
build/forest` for the four-preset motion and timing capture. Add
`--audit-1440` or `--ultrawide` for the larger targets.

The validation-enabled strict suite passed all 35 scenes, motion checks
and the legacy alignment test. A subsequent targeted run added an overhead
caster above a horizontal ray at a synthetic operating point
(`fogDensity = 2.0`, ~33× derived, with `fxaaEnabled` restored afterward)
to isolate shaft contribution in the 4× diagnostic view. The 9×9 center
patch measured 1851 red code values summed in open air, 908 in shade and
zero with the camera submerged. A five-step camera translation probe
(0.25-block increments under the caster) measured `maxRelDelta = 0.0099`
(bound `< 0.08`), confirming frame-to-frame stability without flicker.
The same GPU probe also exercises the live `WorldChunk::biomeTypes →
RenderWorldBridge::sampleEnvironment → atmosphere::applyEnvironment → GPU`
path: contrasting `BIOME_GLACIER` vs. `BIOME_DESERT` shifts the horizon-band
`R−B` balance from `−36.2` to `+7.1` (bound `> 8.0`), and stepping across a
hard glacier/desert chunk boundary in 0.5-block increments measures
`maxStepDiff = 0.55/255` (bound `< 6.0/255`).
These are isolated contribution images, before grading the full scene.

| [Open](images/rendering-atmosphere/open.png) | [Shaded](images/rendering-atmosphere/shaded.png) | [Submerged](images/rendering-atmosphere/submerged.png) |
| --- | --- | --- |
| ![Open](images/rendering-atmosphere/open.png) | ![Shaded](images/rendering-atmosphere/shaded.png) | ![Submerged](images/rendering-atmosphere/submerged.png) |

[Start](images/rendering-atmosphere/0.png), [midpoint](images/rendering-atmosphere/8.png)
and [end](images/rendering-atmosphere/16.png) of the yaw sweep retain
scattering outside the viewport. The probe checks the energy change at the
horizontal crossing against a 35% bound per two-degree step.

PostResizeFormats (now covering the shadow-aware shaft pipeline with a
stand-in shadow array descriptor set) and the focused CTest checks passed
with zero validation errors. The visual harness validation run reported
seven device and swapchain startup errors under the existing RTSS harness
baseline and zero additional errors from renderer initialization through
the scene checks. Linux and MoltenVK were not tested.
