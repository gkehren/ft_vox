# Visual regression testing

Authoritative doc for the deterministic visual-regression harness (issue #142):
what it catches, how scenes are made reproducible, how frames are compared, and
how the committed reference images are maintained.

---

For matched motion across revisions, use the [integration capture](rendering-integration.md#reproduce-the-review). It runs separately from strict comparisons and never updates references.

## 1. Purpose

Unit tests prove code is *correct*; they cannot prove a frame *looks right*. A
renderer change can be technically valid — every Vulkan call legal, every
assertion green — and still visibly wrong: a double gamma application, shadow
acne across a cliff face, ambient-occlusion haloing around block corners, bloom
clipping to flat white, an exposure regression that washes out night scenes.

`ft_vox_visual_tests` renders fixed scenes through the production renderer and
compares the resulting pixels against committed golden images, catching exactly
this class of regression. It **complements** the existing coverage and replaces
nothing: Vulkan validation still guards API misuse, and functional tests still
guard logic.

## 2. Harness

- Executable: `ft_vox_visual_tests`; ctest test name: `VisualRegression`.
- Each scene renders **offscreen at 640×360** through the **production
  `WorldRenderer` pass graph** — Shadow → Opaque → Water → Sky → Post — into a
  caller-owned composite target. No ImGui, no present transition.
- The offscreen entry point is `WorldRenderer::recordFrameToImage`. The runtime
  renderer stays asynchronous; the test performs a **test-only synchronous GPU
  readback** of the composite target after the pass graph completes.
- **Golden-image contract**: the harness requires the surface to deliver
  exactly 640×360 and an 8-bit sRGB composite format
  (`R8G8B8A8_SRGB`/`B8G8R8A8_SRGB`). Anything else would compare frames
  against references produced under a different resolution/encoding, so the
  harness **skips (exit 77)** with an explicit message instead of rendering.
- **Validation gating**: initialization is split — device/swapchain creation
  may carry errors from injected overlays (RTSS, see
  [vulkan-validation.md](vulkan-validation.md)) and is only a warned baseline. Everything from
  `WorldRenderer::init` onward (descriptors, pipelines, internal images, the
  offscreen target) and every scene render must be **validation-clean**;
  any error there fails the run.

## 3. Determinism levers

Every scene is a closed inputs → pixels function:

- **Fixed world seed** per scene; the world bootstrap uses the synchronous
  `generateInitialArea` path, so no worker-thread scheduling is involved.
- **Fixed camera**: position, yaw, pitch, 80° FOV.
- **Pinned `dayTime`** (sun/moon direction, light color).
- **Pinned animation `time`**: water waves, foliage wind, star twinkle and film
  grain all derive from it.
- **Fixed `ShaderParameters` / `PostProcessSettings`** — no UI knobs, no
  per-run autotuning; golden scenes additionally pin auto exposure off
  (`autoExposureEnabled = false`, see §4).
- **Voxel fixtures** (carved caves, shorelines, emissive blocks…) are applied
  after bootstrap and remeshed synchronously, so geometry is identical run to run.

Each scene is rendered **twice** per invocation and must produce bit-identical
output — a self-determinism check that fails independently of any reference
comparison. (Auto-exposure scenes keep this contract via the off→on re-seed
toggle described in §4.)

## 4. Scenes

| Scene | Covers |
|-------|--------|
| `noon_terrain` | Color space, mips/filtering, fog, CSM shadows, base post |
| `cascade_transition` | CSM split seam across a cascade boundary |
| `cave_emissive` | Block light, emissive blocks, bloom, dark-scene exposure |
| `water_shore` | Refraction, absorption, foam and the deep → shallow → shoreline → terrain transition (camera stands in the water looking back at a low beach) |
| `sunset` | Low sun angle, god rays, fog/horizon gradient |
| `fog_frost_dawn` | Cold morning haze over snowy terrain at 128 blocks of view distance |
| `fog_cave_entrance` | Outdoor view into a 22-block tunnel, checking that the unlit back wall receives distance fog |
| `skylight_overhang` | Roof on posts across chunk borders: skylight falls off smoothly toward the center of the floor |
| `fog_dry_sunset` | Warm forward scattering toward sunset in a dry biome at the same distance |
| `midnight` | Moon/stars, night exposure |
| `mob_lighting` | Entity vs terrain lighting consistency |
| `item_entities` | Dropped-item mini-cubes (issue #229): per-instance block-atlas layers, derived local light, presentation spin on a flattened grass pad; an entity-free base frame proves the items contribute pixels |
| `item_population` | 128 dropped items (stabilization Phase 6): mixed atlas layers on a 16×8 grid over a large pad, camera pulled back — the instanced draw at a normal-heavy population; hot-pixel floor far above `item_entities` |
| `item_max_population` | 1024 dropped items (stabilization Phase 6) — the sim/renderer population cap: 32×32 grid, elevated camera; the single instanced draw stays validation-clean at the cap |
| `underwater` | Fully submerged camera |
| `underwater_deep` | Distance-based extinction falloff and world-anchored caustics at noon (submerged camera looking horizontally across open water) |
| `water_shallow_top` | Vertical view over the audit-lake shelf ladder (104/102/98): floor readable at the shallow end, absorption monotone with depth (water surface rework) |
| `water_shallow_grazing` | Natural shoreline from 0.4 m above the surface looking along the coast: contact foam band, readable floor at the rives, continuous surface (water surface rework) |
| `water_deep_horizon` | Open water to the horizon from just above the surface: far field stays water (never overwritten sky) and the field is continuous toward the horizon (water surface rework) |
| `water_flight` | Night flight above the ocean on seed 863251. Checks distant seabed continuity, screen edges and the transition to surface-only water. The optical diagnostic also compares a fixed lake column from 40 and 120 blocks above it. |
| `water_reflect_edge` | The audit-lake cliff + oak reflected at grazing incidence with the mirrored geometry running off the frame edge: SSR edge confidence fades without black bands (water surface rework) |
| `lod_relief` | Wooded slope with LOD meshes from 48 blocks on: trunks, canopies and steps have no holes |
| `water_sky_gap` | A wall floating over a pool on High: its reflection survives the open sky below it |
| `deep_cave_lake` | Natural v2 cavern in seed 863251 with an elevated lake, ore-lit terraces and a dry lower gallery at fixed exposure 4 |
| `cave_basin` | Generated pool and moss bank near (504, 36, 14) on seed 863251 at fixed exposure 6, without fixture edits |
| `river_steps` | Elevated stepped channel and plunge pool viewed upstream on seed 1337 |
| `river_lake` | Inland lake with eroded banks on seed 1337 |
| `river_confluence` | Two reaches sharing a pool, with distinct banks and changes of level |
| `river_mouth` | Coastline and channel connection to open water at Y=64 |
| `cave_submerged_lava` | A sealed shaft with lava below twenty metres of water. At least three quarters of its central 16×16 pixels must remain visibly warm |
| `water_cave_pool` | Sealed cave room with a water puddle under an emissive magma strip: the surface mirrors the dark cave, never a fake bright sky (water surface rework) |
| `water_cave_lava` | The same room with the puddle split into water (near) and lava (far): emissive lava stays visible in the water reflection under shared local lighting (water surface rework) |
| `auto_exposure_noon` | The `noon_terrain` inputs (same seed/viewpoint/atmosphere) through the live auto-exposure path: metering, adaptation, composite consumption |
| `auto_exposure_cave` | Auto exposure in a sealed, unlit carved room; the adapted exposure climbs toward the max-EV clamp |
| `aa_silhouette` | Spatial AA on (dedicated FXAA 3.11 pass, issue #143): a 32-step diagonal stone staircase with attached leaf clusters against the noon sky — diagonal voxel edges, foliage borders, hard sky contrast |
| `aa_silhouette_off` | The identical `aa_silhouette` scene with the spatial AA pass disabled (issue #143): A/B pair locking the composite-straight-to-swapchain bypass path from the same camera |
| `aa_closeup` | Spatial AA on at close range (issue #143): a 13×7 stone wall with an oak-leaf parapet 3–4 m from the camera on seed 4217 — nearest-magnified stone texels and the organic leaf border must stay crisp; FXAA's edge work must not bleed into interior texel borders |
| `aa_closeup_off` | The identical `aa_closeup` scene with the spatial AA pass disabled (issue #143): A/B pair locking the close-range bypass path from the same camera |

On top of the whole-frame comparison, each scene carries **targeted numeric
invariants**: the HDR scene target is scanned **pre-tonemap** for non-finite
fp16 samples (NaN/Inf — compositing quantizes them into undefined bytes, so
they must be caught before it runs), shadowed terrain darker than lit terrain,
emissive peaks present in dark caves, night readability bounds, and water /
underwater blue-shift checks. Invariants catch direction-of-change errors that
averaged pixel metrics would smooth over.

**Exposure pinning policy (issue #140).** Every golden scene renders with
`PostProcessSettings::autoExposureEnabled = false`: the committed references
were captured with the fixed manual exposure, so pinning it keeps every
existing reference valid — none had to be regenerated. The live auto path gets
the dedicated `auto_exposure_*` scenes above, which opt in via their scene
spec and ship committed references of their own.

**Auto-scene self-determinism (off→on re-seed toggle).** Every recorded frame
advances the adaptation state that the composite consumes in the same frame,
so back-to-back auto frames can never be bit-identical while adapting. The
harness exploits the mode-transition rule instead: `PostStack::recordExposure`
re-seeds the adaptation from the manual exposure on the auto-mode **rising
edge**, and a seeded frame's output depends only on its push constants and the
static scene meter. Each compared frame of an auto scene is therefore rendered
immediately after an off→on toggle of `autoExposureEnabled`; the off frames in
between run the manual composite and are discarded, and the two-renders
bit-identical contract stays intact.

**Synthetic meter check (`auto-exposure-meter`).** A standalone GPU-exercised
run — always part of the suite, also selectable via
`--scene auto_exposure_meter` — injects known HDR values directly into the
metering chain through a tooling probe (`PostStack::recordExposureProbe`, no
world rendering) and validates exact meter readings: uniform greys must read
0 / +2 / −2 EV, and a block-aligned 25/75 vertical split (+4 EV quarter over
−4 EV) must average to exactly −2 EV (the historical central-2×2 sampling
bias would read −4 EV). Validation errors are judged as a before/after delta
of the probe only (device/swapchain baseline excluded).

The meter probe also checks the GPU target against the CPU exposure policy,
including a uniform −6 EV frame: the default 0.18 key must respect the +1 EV
(2x) gain ceiling. This catches correct metering paired with an excessively
bright target. Golden auto scenes sample a seeded transition, so their image
comparison alone is not a check of fully adapted brightness; the target and
temporal checks cover that state without regenerating references.

**Gameplay item rendering checks (`item_rendering_checks`).** A standalone
GPU-exercised semantic check — always part of the suite, also selectable via
`--scene item_rendering_checks` (stabilization Phase 6; see
[gpu-validation.md](gpu-validation.md)). No goldens are read or updated. On a lit pad with
a 16-item cluster it asserts:

- **Interpolation**: rendering the population at previous vs current
  snapshot positions (plus a spin delta) must change pixels — a renderer
  ignoring the interpolated state would render identical frames.
- **Frustum culling**: the whole population placed behind the camera renders
  **bit-identical** to the entity-free base and reports `visibleItems() == 0`.
- **Atlas / resource-pack reload**: the production failure-atomic
  `WorldRenderer::reloadResourcePack` (set-1 rebind) keeps the same item state
  bit-identical — items sample the shared atlas descriptors.
- **Population cap**: 1024 instances prepare/record cleanly; `visibleItems()`
  never exceeds the cap.
- **Epoch reset / world reload**: after `beginScene` (the reload-world
  ordering) an empty item list renders bit-identical to a fresh empty frame —
  no stale instance slice survives the world transition.
- Zero new Vulkan validation errors and zero non-finite HDR samples across
  all of the above.

**Temporal adaptation check (`auto-exposure-adaptation`).** A standalone
GPU-exercised run — always part of the suite, also selectable via
`--scene auto_exposure_adaptation` — drives the production metering +
adaptation passes over many consecutive frames in a sealed dark room and
validates the CPU debug readout (`WorldRenderer::exposureReadout`). The
render path performs no per-frame readback: each sample refreshes the
readout explicitly after its (synchronous) render, so it observes exactly
the state that frame produced. It asserts:

- **Monotonic, overshoot-free adaptation:** 40 observed states climbing toward
  the target never decrease (1e-5 log2 jitter allowed per step) and never
  overshoot the target (1e-3 log2 at the end state).
- **Frame-split independence:** 30×1/30 s vs 60×1/60 s of identical simulated
  time land within **5e-3 relative error** — the per-step alpha
  `1 − exp(−speed·dt)` is the exact exponential integral, so only fp32
  rounding may separate the two splits.
- **Clamp-state reporting:** with `autoExposureMaxEv` forced to +1, the dark
  room must report `clampState = 2` (max clamp); a vacuity guard requires the
  room's metered luminance to be ≤ −1 EV first.
- **Frame-in-flight slot alternation:** two runs with identical dt sequences —
  one on a fixed frame slot, one alternating slots 0/1 like the runtime — must
  land on the same adaptation (1e-3 relative). The temporal state is a single
  logical history, not per-slot; per-slot independent state would diverge here.
- **`dt ≤ 0` is a strict no-op:** consecutive zero-dt frames must observe
  identical readouts — a zero step can never snap the exposure to the target
  (the exact-settle rule fires only on arrival within 1e-4 EV).
- No non-finite HDR samples in any of the dark-room frames.

## 5. Comparison policy

Comparison is **not bit-exact** — GPUs and drivers differ in rounding, and
chasing bit-exactness across vendors is a losing game. Metrics are computed
per channel (alpha ignored) and **normalized to [0,1]** (1.0 = full-scale 255
delta), so the thresholds below read directly as LSB budgets. Metrics per
scene:

- per-channel **mean absolute error**
- **RMS** error
- **max** channel delta
- **hot-pixel ratio**: fraction of pixels with any channel delta > 20

Default tolerances (strict mode):

| Metric | Threshold |
|--------|-----------|
| Mean abs error | ≤ 3/255 |
| RMS | ≤ 5/255 |
| Hot-pixel ratio | ≤ 2% |

The metric units themselves are unit-tested (`ctest -R VisualImageMetrics`):
identical images, one-LSB shifts, at-threshold/failing deltas, hot-pixel
counting, size mismatches and the PNG round-trip.

## 6. Reference policy

- Reference PNGs live in `tests/visual-references/<scene>.png` and are
  **committed to git** — one 640×360 PNG per scene.
- References are generated on a **canonical developer GPU** (initial set:
NVIDIA GeForce RTX 4070 Ti, Windows, Vulkan).
- Normal runs **never** write references.
- A **missing reference is a test failure** with instructions on how to
  generate it — never a silent pass, never a silent overwrite.

Update references explicitly (run from the repo root so `./ressources/`
resolves):

```bash
# Windows (multi-config build)
./build/tests/Release/ft_vox_visual_tests.exe --update-references
./build/tests/Debug/ft_vox_visual_tests.exe --update-references   # Debug config

# Linux / macOS (make, single-config)
./build-vk/tests/ft_vox_visual_tests --update-references
```

A reference-update PR must include the PNG diff and an explanation of *why*
the pixels changed. "The image changed" is not a reviewable justification;
"mip LOD bias off by one, fixed" is. Update runs also write review artifacts
under the artifacts dir: `expected.png` holds the **previous** golden,
`diff.png` amplifies the shift, and `metrics.txt` quantifies it — the PR
reviewer sees exactly what moved without re-running anything.

### Reference refresh log

- **Issues #481 and #485 (stale references)** refreshed only `water_shore`,
  `river_lake`, `cave_emissive`, `water_cave_lava`, `cave_submerged_lava`,
  `deep_cave_lake` and `cave_basin`. These changes were intended, but their
  references were not refreshed when they landed. Rendering the scenes commit
  by commit on one machine and driver gives the cause:
  - #481 (`5706fa7`) breaks `water_shore` and `river_lake`. The sides of grass
    blocks show dirt with a grass fringe instead of the top texture.
  - #485 (`dc551b8`) breaks the five cave scenes. Block light now fades from
    its first step and no longer crosses solid blocks. In `cave_basin`, the red
    glow on the left wall came from a redstone ore buried behind it, so it is
    gone.
  - The refresh also takes in later intended changes: shadows (#565, the
    largest part of the `river_lake` difference), AO (#566), corner sky light
    (#567), output dither (#568) and bloom (#570).

  Tolerances are unchanged.
- **Issue #572 (LOD side faces)** added `lod_relief`, the first scene with LOD
  meshes. No other reference changed.
- **Issue #571 (reflections behind a sky gap)** added `water_sky_gap`.
- **Issue #568 (output dither)** refreshed only `midnight`, whose sky no
  longer shows bands.
- **Issue #567 (corner sky light)** added `skylight_overhang` and refreshed
  only `sunset` and `water_cave_pool`. Cave walls lose their one-block light
  steps. In `sunset`, a leaf face seen edge-on bends differently in the wind
  because it merges differently; without wind the two meshers match. The
  harness now remeshes edited chunks with the light of all eight neighbors,
  as the game does.
- **Issue #566 (AO on merged quads)** refreshed only `aa_silhouette_off`,
  `aa_closeup`, `aa_closeup_off` and `water_shallow_top`. AO no longer
  stretches over merged quads, which removes false gradients on the wall and
  floor, and hard-edged dark panels on the shallow bed.
- **Issue #565 (shadow bias and penumbra)** refreshed only `river_confluence`,
  `river_steps`, `river_mouth` and `water_shallow_top`. Tree and bank shadows
  now reach the water and ground next to their casters, and distant shadows are
  narrower and darker. `water_shallow_top` also gains a thin contact shadow at
  the foot of its underwater step. Tolerances are unchanged.
- **Phase H (#357)** refreshed only `sunset`, `item_entities`, `item_population`,
  `water_shallow_top` and `river_steps`. See the [previous, new and amplified
  difference sheet](images/rendering-post/references.png) in that order.
  The spatial filter changes leaf gaps, distant trees and dropped-item edges.
  Highlights change in clouds and shallow water with the new shoulder,
  neutral bloom and filtered glitter. The sheet includes accumulated drift
  since the last reference generation. The [motion comparison](rendering-post.md)
  isolates this phase. Tolerances stay fixed.


- **`cave_emissive` — issue #213 (driver refresh).** The golden committed in
  `99c05d5` (2026-09-08, issue #141, blob `4b80cd0a`) was captured on an older
  NVIDIA driver; on the canonical RTX 4070 Ti at driver `32.0.16.2114` /
  Vulkan `1.4.357` the scene renders a stable bloom/emissive shift vs that
  golden (blob `86b4dd9e` after refresh). This is a **driver-vs-golden FP
  difference, not a code regression**, evidenced by:
  - the scene's **self-determinism check passes** (two renders bit-identical)
    and its **emissive-peak invariant passes**; the render is validation-clean;
  - the geometry is identical — the amplified `diff.png` follows the
    **bloom-lit wall/ceiling surfaces and the emissive magma cores**, while
    dark unlit areas match exactly (no structural/edge difference);
  - the mismatch metrics (`mean_abs=0.0419435`, `rms=0.0705545`,
    `max_abs=0.690196`, hot-pixel ratio `0.800885`) were **stable across every
    Epic #204 phase (A–G) and the #219 streaming optimization** — a code
    regression would have moved them at the offending change.
  Resolution: option 1 of #213 — explicit `--update-references --scene
  cave_emissive` on the canonical GPU. The **strict gate** (§7) was run before
  (only `cave_emissive` failed; all other scenes/checks passed strict) and
  after (all 21 scenes + standalone checks pass strict — 21 was the suite size at the time of #213; it has since grown, see §4; `ctest -R
  VisualRegression` green). **Only `cave_emissive.png` changed**; every other
  reference is untouched. No renderer/shader/code change accompanied the
  refresh.

## 7. Cross-vendor and CI policy

Committed references come from the canonical GPU. Other GPUs or drivers may
legitimately exceed the strict thresholds through FP rounding alone. Therefore:

- `--smoke` multiplies tolerances (5× mean/RMS, hot-pixel ratio to 10%) for
  heterogeneous machines. The per-scene numeric invariants stay strict in
  smoke mode — a direction-of-change regression still fails.
- **ctest runs in smoke mode by default** (the test environment sets
  `FT_VOX_VISUAL_SMOKE=1`) so a full `ctest` on a non-canonical GPU does not
  go false-red. The **strict gate** is a direct run without `--smoke` on the
  canonical GPU — mandatory before committing reference updates. `--strict`
  forces strict mode from the CLI (overriding the environment), and setting
  `FT_VOX_VISUAL_SMOKE=0` in the environment enables strict ctest runs on the
  canonical machine.
- CI split (stabilization Phase 6, PR #244 trust correction):
  `cpu-boundary.yml` runs the CPU suite on every push/PR and COMPILES the
  graphical stack (no GPU, no device tests). `gpu-validation.yml` is the
  **optional** runtime gate — **manual dispatch on the protected `main`
  branch only**, on the self-hosted `gpu` runner; no PR trigger (untrusted
  PR code never reaches the persistent runner). PR GPU validation is manual
  on the canonical machine before merge. Without a suitable runner the
  device tests are **not executed**, never reported as passed. The trust
  contract is CI-enforced (`GpuWorkflowTrustGuard`); the canonical reference
  environment and commands: [gpu-validation.md](gpu-validation.md).
- A software rasterizer (`lavapipe`) can run the harness in smoke mode on a
  GPU-less runner; strict goldens remain canonical-GPU-only.

## 8. Failure artifacts

On mismatch — and always kept for `--update-references` runs — the harness
writes under the artifacts dir (default `build/visual-qa/<scene>/`):

| File | Contents |
|------|----------|
| `actual.png` | This run's frame (also written when a scene invariant fails) |
| `expected.png` | The committed reference |
| `diff.png` | Per-pixel error ×8 amplified |
| `metrics.txt` | All numeric metrics, thresholds, verdict |
| `errors.txt` | Invariant / determinism failure messages |

CI uploads this directory as a workflow artifact: `gpu-validation.yml` (manual dispatch on the protected `main` branch, self-hosted GPU runner) publishes `build-g/visual-qa/` via `actions/upload-artifact@v4` with 14-day retention.

## 9. Running

Via ctest (the invocation sets `FT_VOX_VALIDATION=1` and `FT_VOX_VISUAL_SMOKE=1`
— see §7 — and the working directory to the repo root so `./ressources/`
resolves):

```bash
cd build && ctest -R VisualRegression --output-on-failure -C Release   # Windows
cd build-vk && ctest -R VisualRegression --output-on-failure           # Linux/macOS
```

Or directly from the repo root:

```bash
./build/tests/Release/ft_vox_visual_tests.exe [options]
```

CLI reference (positional args `<refs-dir> <out-dir>` are how ctest passes the
paths):

```
ft_vox_visual_tests [--update-references] [--smoke] [--strict]
                    [--scene NAME ...] [--refs DIR] [--out DIR] [<refs-dir> [<out-dir>]]
```

- `--strict` forces strict tolerances even when `FT_VOX_VISUAL_SMOKE=1`.
- A `--scene` filter matching no scene reports an error and exits 1 (validated
  after filtering/run aggregation), never a vacuous pass.
- Artifacts dir defaults to `build/visual-qa` (relative to the working
  directory).

| Option | Effect |
|--------|--------|
| `--update-references` | Render and write reference PNGs instead of comparing |
| `--smoke` | Relaxed tolerances (5× mean/RMS, 10% hot ratio); invariants stay strict |
| `--scene NAME ...` | Run only the named scenes |
| `--refs DIR` | Reference directory (default `tests/visual-references`) |
| `--out DIR` | Artifacts directory (default `build/visual-qa`) |

Exit codes:

| Code | Meaning |
|------|---------|
| 0 | Pass |
| 1 | Failure (metrics, invariant, self-determinism, or missing reference) |
| 77 | Environment skip — no Vulkan device / surface, SDL/loader/window init failure, or swapchain extent/format contract mismatch (`VisualHarness.cpp`); ctest reports SKIP (`SKIP_RETURN_CODE 77`) |

## 10. Adding a scene

1. Extend the scene table in `tests/test_visual_regression.cpp`: name, seed,
   camera (position/yaw/pitch), `dayTime`, animation `time`, world fixture
   lambda, invariants, optional mob states.
2. Regenerate the reference:
   `./build/tests/Release/ft_vox_visual_tests.exe --update-references --scene <name>`
3. Commit code and PNG together — a scene without its reference fails.

## 11. Out of scope

The harness intentionally does **not**:

- chase bit-exact goldens across vendors;
- exercise the window/surface present path;
- measure performance (the existing `--benchmark` mode covers that);
- accept interactive input.

## Water audit (issue #139)

The explicit `--water-audit` mode is separate from golden comparisons. It creates
an edited lake with a shallow shore, cliff, tree, overhang and water-filled
kelp/seagrass. Nine camera/time variants write twelve consecutive PNG frames
each (lake, edge, bridge, shore, foreground, sunset, moon, surface crossing,
kelp). It checks finite HDR output, SSR contribution, identical-frame SSR
determinism and directional-shadow contribution with other post settings held
fixed. Renderer validation errors fail the audit. Device-init overlay errors
remain separately reported under the existing baseline policy.

Two stability probes complement the still-frame checks. Both freeze the water
animation time and strafe the camera by 0.125 world units, comparing the frame
pair with SSR (High) against the parallax baseline without SSR (Medium; water
shadows stay on in both). The SSR-on motion must stay within a generous
multiple of the baseline (mean absolute error and hot-pixel ratio are printed
for calibration). The sequence runs at the default wave strength and again at
`waterWaveStrength` 0.25 for stability only. A separate gating probe at 0.45
— the slider reaches 0.5 — asserts the contributions survive: the SSR delta
must keep at least 40% of the default-wave delta and shadow reception at
least 50%; gating keys on the geometric face normal, so wave strength must
not toggle scene reflections (regression probe for gating on the
wave-animated shading normal).

```
./build/tests/Release/ft_vox_visual_tests.exe --water-audit --out build/issue-139-qa/1080
./build/tests/Release/ft_vox_visual_tests.exe --water-audit --audit-1440 --out build/issue-139-qa/1440
```

Only this mode requests 1920x1080 or 2560x1440. Normal golden runs retain the
640x360 contract. Timings run three interleaved preset sweeps (ascending /
descending / ascending; 8 synchronous GPU samples per tier and sweep after 4
warmup frames) so clock ramp and thermal drift cannot order the tiers;
`timings.csv` publishes the median sweep means for Water, the production
pass graph GPU frame (excluding test readback) and the per-pass Shadow /
Opaque / Sky / SSAO / Post intervals. These are fixed-fixture costs, not
streaming or presentation benchmarks. No golden files are read or updated in
this mode. Setting `FT_VOX_WATER_DEBUG=1|2|3|4` renders the same audit poses
through the water pass diagnostic views (wave normal / optical path / Fresnel /
SSR confidence) instead of the shaded surface. Scene-level runs accept a wider diagnostic range, `FT_VOX_WATER_DEBUG=1..11`, over the same water-pass diagnostic views.

The underwater composite path (issue #144) gets its own timing artifact: a
camera fixed fully below the lake surface (underwater post enabled with a
known surface height) renders the same three interleaved preset sweeps, and
each tier records the Post pass together with the nested Composite pass that
implements the depth-aware underwater model. `underwater.csv` publishes the
median sweep means and sample counts per tier, so the underwater path cost is
reported separately from the water pass and the whole-frame time.

**Water surface-term diagnostics (`water-surface-terms`).** A standalone
GPU-exercised numeric check — always part of the suite, also selectable via
`--scene water_surface_terms` — renders the audit lake through the water
pass's dedicated diagnostic views and asserts the reconstructed surface terms
directly (water surface rework): the wave-normal view must read as mostly-up on
top faces with bounded local gradients (fragment-level world-anchored waves
stay continuous across greedy mesh rectangles), the optical-path view must
grow from the steep near field toward grazing (the absorption input is a true
reconstructed distance) and stay finite, and the Fresnel view must stay near
F0 in the steep near field while growing monotonically toward grazing.

## AA slow-pan capture (issue #143)

The spatial-AA pass's core criterion — less stair-stepping/crawling during
camera motion — cannot be judged from a still golden, so the explicit
`--capture-pan` mode renders the `aa_silhouette` fixture through a slow
deterministic yaw sweep (48 steps over 6°, fixed time, manual exposure) with
the AA pass OFF and ON rendered back-to-back per step. It writes side-by-side
PNG frame sequences plus `summary.txt` containing the mean inter-frame luma
delta overall and restricted to an edge ROI rebuilt per transition from the
FXAA-off reference pair only, alongside per-pass GPU averages (Composite /
AA / Post).

```
./build/tests/Release/ft_vox_visual_tests.exe --capture-pan --out build/visual-qa
./build/tests/Release/ft_vox_visual_tests.exe --capture-pan --audit-1440 --out build/visual-qa
```

Both resolutions share the 640x360 golden contract's policy: new Vulkan
validation errors and non-finite HDR samples fail the capture. With
`--strict`, the capture additionally FAILS when the AA pass does not reduce
the edge-band temporal delta by at least 10% versus the bypass path — the
temporal gate for #143's central acceptance criterion (calibrated on the
canonical GPU; heterogeneous machines run without `--strict`, like the
golden smoke mode). Memory use is constant: only the previous OFF/ON frame
pair is held. No golden files are read or updated in this mode.

### SSAO slice normalization reference

`ctest -R '^SsaoSliceReference$'` (or
`python3 tests/test_ssao_reference.py`) checks the horizon integral against
independent numerical quadrature. For a camera-facing normal the projected
elevation is non-negative. The two side frames mirror only the horizontal
term, so the limiting side integrals are `m*(1+cosN)` and
`m*(1-cosN)`, where `m` is the projected normal length. Taking a maximum
**after** distance weighting cannot raise these ceilings. The pair sums
to at most 2, yielding an ideal raw AO lower bound of 0.5 (128 for nearest
R8 quantization), before upsampling and the composite intensity transfer.
A real depth fixture need not reach this limiting case.

This documents the shipped normalization, not an instruction to double
AO gain. Review any gain change together with vertex visibility, comparing
isolated AO and composed corner, cutout/silhouette, and moving-camera tests.
The reference is CPU-side; use `--strict --scene screen_space` on a supported
driver for the production shader fixture.
