# Rendering V2 integration review · #358

The comparison starts at [Phase A](https://github.com/gkehren/ft_vox/commit/ba9872f)
and ends at [integrated A–H](https://github.com/gkehren/ft_vox/commit/b3a6213).
Both use generator 11, the same bundled pack and the v4 landscape. Using
the earlier epic audit commit would change the world under the camera.
Issues #350 through #357 were closed on GitHub at review time. Phase I adds
instrumentation and review evidence. It leaves the player renderer, shaders,
saves, protocol, golden PNGs and tolerances unchanged.

## Current controls and calibration

Choose a preset in player settings or with `--quality low|medium|high|cinematic`.
All use the same material response, regional atmosphere, wind, water categories,
tone mapper, neutral gamma, 1.02 saturation and 1.03 contrast. The High and
Cinematic grade change from Phase A is intentional. The separate automatic
exposure controller remains on in play. Locking exposure to 1.25 in both
offscreen revisions makes differences in radiance visible.

Preset work limits (shadow map, receiver taps, water SSR steps/range, AO
directions × steps, SSAO radius/intensity, bloom iterations, shaft steps, FXAA)
are owned by the master preset table in
[rendering-v2.md](rendering-v2.md#what-the-timestamps-cover), verified against
`applyPresetBody`, `WorldRenderer::updateFrameUBO` and `PostStack`. This section
keeps the integration context only.

The `bloomBlurIterations` field sets how many times the half-size bloom is
halved again, and so the halo width. Per-tier water
shadow and caustics behavior is owned by
[rendering-water.md](rendering-water.md#reflection-decisions)
(Low drops water shadows and caustics; Medium lights the submerged floor; High
and Cinematic also light the refracted floor). See [presets](../src/Engine/EngineDefs.hpp),
[air](rendering-atmosphere.md), [weather](rendering-weather.md),
[water](rendering-water.md) and [post](rendering-post.md).

Open F1 → Render Debug. Compare Material view → Indirect diffuse and Vertex AO
against SSAO view → AO (final). Use Shadow view → Blend bands when a ridge
changes value during flight. At shore, compare Water view → Current, Water type,
Optical distance and SSR confidence. In Graphics, Atmosphere debug isolates
opaque haze or amplifies shafts. Turn diagnostics off before judging color.
The legacy radial comparison replaces the shaft path. It is not a second sun.

### Ownership through one frame

* The simulation publishes voxels, heights, biomes and drainage. The bridge
  reads a local climate neighborhood and a 17×17 water grid without generating
  terrain. The render camera anchors both, including in isometric views.
  A zero-height column suppresses stale climate and flow. A material-only
  replica falls back to plains at height 64 and neutral water. No shoreline
  classification is inferred from a replicated water block alone.
* Terrain, mobs and drops share [surface lighting](rendering-materials.md).
  The full-resolution diffuse attachment lets occlusion leave emission and
  specular light alone. Opaque history precedes air. Water samples that history
  only when commands survive, applies its transport and writes live depth.
  Above water, the surface owns its air path. Below, the composite owns the
  submerged eye segment. Sky and volume work use the resulting depth.
* The [forward HDR path](vulkan-graphics.md) meters scene light before the
  display effects. Tone mapping and optional spatial AA precede Game UI.
  The replay adds no readback or synchronization to gameplay.

## Reproduce the review

Use separate clean Release builds at the two revisions. Keep their respective
SPIR-V next to each executable. Run from the repository root with the bundled
pack. Perform timing before applying the motion adapter. Follow the
[Phase A protocol](rendering-v2.md#measurement-contract-and-review-budgets)
on an idle GPU. With `$a` and `$i` set to the two visual executables, use a
fresh output directory for each run.

~~~powershell
$env:FT_VOX_GPU_PROFILING = 1
$env:FT_VOX_VALIDATION = 0
foreach ($round in 1,2,3) {
    $order = if ($round -eq 2) { 'i','a' } else { 'a','i' }
    foreach ($size in 1080,1440,3440) {
        $flags = @()
        if ($size -eq 1440) { $flags += '--audit-1440' }
        if ($size -eq 3440) { $flags += '--ultrawide' }
        foreach ($side in $order) {
            $exe = if ($side -eq 'a') { $a } else { $i }
            & $exe --rendering-baseline --no-png @flags --out "build/pairs/$size-$round-$side"
            if ($LASTEXITCODE) { throw "Incomplete campaign" }
        }
    }
}
python benchmarks/integration_report.py build/pairs build/intervals.csv
~~~

The [report reader](../benchmarks/integration_report.py) uses the existing
CRC, manifest, sample and interval checks. It rejects duplicate campaign IDs,
dirty or inconsistent builds, incomplete matrices and drift in cameras,
voxels, draw counts, settings or host. Across revisions only effective fog
(including the regional layer), shadow caster counts and the two grade fields
above may differ. All three repeats must agree on each side. Ultrawide sees more geometry,
so visibility counts are matched within each extent.
Keep the raw manifests to inspect these output differences. The standard
single-pair checker still rejects changed fog. Each review flag uses the
median of three per-run percentiles. Memory flags appear on GPU Frame rows
only. Read individual rows even if the median across scenes improves.

For the comparison reel only, copy [IntegrationMotion.inl](../tests/IntegrationMotion.inl)
to the Phase A checkout's tests directory and run `git apply` there with the
absolute path to [phase_a_motion.patch](../benchmarks/phase_a_motion.patch).
This adds a dispatch to the same test-only capture code. Rebuild both
`ft_vox_visual_tests` targets. Enable the Khronos validation layer and run

~~~powershell
$env:FT_VOX_VALIDATION = 1
& $a --scene integration_motion --out build/motion-a
& $i --scene integration_motion --out build/motion-i
python benchmarks/integration_motion.py build/motion-a build/motion-i build/review
& $i --strict --out build/strict
foreach ($check in 'water_review','post_review','weather_coherence','weather_depth_order') {
    & $i --scene $check --out "build/$check"
}
~~~

The review script needs Pillow 10.1+ and FFmpeg with libx264. It compares
route manifests before pairing PNGs. Each path has four preset stills and
96 High frames at 640×360. The camera translates and turns eight degrees.
Day stays fixed. Four seconds of animation play at 24 fps except the accelerated
90-second cloud transit and ten-second ascent. The paths use resident chunks.
The live orbit separately exercises streaming and presentation. All imagery
comes from the project assets. No third-party art or new runtime dependency
is introduced.

## Art review and visual evidence

All 15 matched camera paths (`mountains`, `forest`, `dry`, `dawn`, `clouds`,
`river`, `lake`, `coast`, `underwater_deep`, `water_cave_lava`, `sunset`,
`midnight`, `flight`, plus held-out seeds `held_west` at `718391` and
`held_east` at `-817013`) match voxel checksums and camera poses across both
revisions. The 15 contact sheets (`Low` to `Cinematic`, frame 0) live under
[images/rendering-integration/](images/rendering-integration/mountains.jpg);
the combined 60-second 24 fps `comparison.mp4` reel is reproduced locally by
`benchmarks/integration_motion.py`.

| Phase A row | Status | Scene, tier, frame | Observed Phase A → V2 result |
|---|---|---|---|
| Mountain face | pass | `mountains`, Low–Cinematic, frame 0; [sheet](images/rendering-integration/mountains.jpg) | Stepped snow/rock ridges and sun/shade risers hold across tiers; uniform gray haze replaced by subtle altitude-tuned air and sculpted clouds. |
| Dry cliffs and cold dawn | pass | `dry` and `dawn`, Low–Cinematic, frame 0; [dry](images/rendering-integration/dry.jpg), [dawn](images/rendering-integration/dawn.jpg) | Ochre strata stay warm in `dry`; `dawn` removes Phase A's orange radial blob in Medium–Cinematic in favor of shadowed shafts that respect pine crowns. |
| Old growth | pass | `forest` and `held_east`, Low–Cinematic, frames 0–95; [forest](images/rendering-integration/forest.jpg), [held_east](images/rendering-integration/held_east.jpg) | Trunks anchor cleanly while foliage separates by value; leaf silhouettes and species-aware gust motion remain stable without AO outlines or blur loss. |
| Sky at sunset | pass | `sunset` and `midnight`, Low–Cinematic, frames 0–95; [sunset](images/rendering-integration/sunset.jpg), [midnight](images/rendering-integration/midnight.jpg) | Sculpted multi-layered cloud bases replace flat cutout sheets; warm low horizon band and small solar disc stay distinct without white glare; midnight clouds darken coherently. |
| Lake, shelf and submerged | pass | `river`, `lake`, `coast`, `underwater_deep`, Low–Cinematic, frame 0; [river](images/rendering-integration/river.jpg), [coast](images/rendering-integration/coast.jpg), [underwater_deep](images/rendering-integration/underwater_deep.jpg) | Eliminates Phase A's hard horizontal shoreline reflection seam and chaotic underwater caustic noise; shallow-to-deep floor steps and regional flow read consistently across tiers. |
| Night and lava pool | pass | `water_cave_lava`, Low–Cinematic, frame 0; [sheet](images/rendering-integration/water_cave_lava.jpg) | Emissive ceiling source and lower lava pool retain texel crispness and warm stone falloff while keeping the dark water basin and stepping ledges legible across all presets. |

**Environmental particles evaluation:** Evaluated dust, pollen, spray and spore
emitters during Phase I polish and chose **no generic particle system**. The
existing regional aerial perspective, shadowed light shafts, volumetric cloud
shadows, water current/caustic detail and wind-driven foliage already establish
distinct regional atmosphere without adding a particle simulation pass, new
GPU buffers or alpha-overdraw risk.

## Performance and memory evidence

All timings were collected on Windows 11 x64, NVIDIA GeForce RTX 4070 Ti,
driver 621.47, Release MSVC, with `FT_VOX_GPU_PROFILING=1` and validation off.

### Offscreen paired baseline (3 rounds × 3 extents × 16 scenes × 4 tiers)

The [full 3,168-row report](../benchmarks/results/rendering-phase-i.csv) shows
0 `CPU Record` p50 flags across all 192 views (`0.113 → 0.098 ms` at 1080p,
`0.112 → 0.100 ms` at 1440p, `0.115 → 0.100 ms` at 3440×1440). Peak `GPU Frame`
p50 across the entire matrix is `3.054 ms` (`3440×1440` `river_lake` Cinematic),
leaving >3.8 ms headroom under the `6.94 ms` (144 FPS) stretch target.

| Extent | Metric | Low p50 (A → V2) | Medium p50 (A → V2) | High p50 (A → V2) | Cinematic p50 (A → V2) |
|---|---|---:|---:|---:|---:|
| 1920×1080 | GPU Frame median (ms) | 0.748 → 0.656 | 0.869 → 0.815 | 1.061 → 1.026 | 1.129 → 1.114 |
| 2560×1440 | GPU Frame median (ms) | 1.005 → 0.916 | 1.259 → 1.317 | 1.596 → 1.622 | 1.730 → 1.722 |
| 3440×1440 | GPU Frame median (ms) | 1.275 → 1.239 | 1.639 → 1.700 | 2.065 → 2.047 | 2.159 → 2.174 |

* **Pass attribution:** `Shadow` improved at every extent (`0.263 → 0.205`,
  `0.261 → 0.206`, `0.262 → 0.208 ms`) despite widened caster coverage. `Sky`
  dropped ~40% (`0.056 → 0.035`, `0.091 → 0.053`, `0.116 → 0.066 ms`) via
  grid/analytic reuse. `SSAO` and `AA (FXAA)` stayed flat (0 p50 flags).
  `Opaque` carries the diffuse attachment write (`0.297 → 0.322`,
  `0.456 → 0.487`, `0.622 → 0.627 ms`), and `Composite` carries regional
  atmosphere, tag routing and submerged caustics (`0.027 → 0.057`,
  `0.046 → 0.101`, `0.065 → 0.141 ms`).
* **Prior handoff checks (#356, #357):** `1920` `sunset_open` Low `GPU Frame`
  p50/p95/p99 is `0.638/1.102/1.314 → 0.713/1.033/1.173 ms` (unflagged across
  3 rounds). `3440` `water_shore` High `Water` p50/p95 is `0.456/0.678 →
  0.456/0.470 ms`. `3440` `water_shallow_top` High `Water` p50 is `0.670 →
  0.830 ms` (refracted floor caustics), and `3440` `underwater_deep` Medium
  `GPU Frame` p50 is `1.015 → 1.101 ms` (`+0.086 ms`, under the `0.10 ms` floor).
* **Device-local memory (`local_bytes`):** `+13.71 MiB` at `1920×1080`
  (`523.19..559.19 → 536.90..572.90 MiB`, within the 16 MiB delta margin),
  `+24.49 MiB` at `2560×1440` (`600.30..636.30 → 624.79..660.79 MiB`), and
  `+32.88 MiB` at `3440×1440` (`662.22..698.22 → 695.10..731.10 MiB`). The
  1440p and ultrawide overruns reflect Phase D's full-resolution RGBA16F
  `m_indirectDiffuse` target minus Phase H's quarter-resolution `m_bloom[1]`
  shrink. Combined `PostStack::createTargets` allocation at `3440×1440` is
  `181.90 MiB` (`151.19 MiB` in Phase A), remaining `74.1 MiB` below the
  `256 MiB` ceiling. The half-resolution follow-up in #385 has since reduced
  this to `158.26 MiB` (excluding the fixed ~0.02 MiB `m_lum*` chain) and
  returned all three extents under the 16 MiB delta margin; see
  [Material System V2](rendering-materials.md#half-resolution-follow-up-385).

### Live streaming and view-distance switch (1080p, seed 718391)

Three interleaved rounds per preset (`--benchmark 8 --benchmark-warmup 2 --vsync off --benchmark-view-switch 768`,
switching view distance `512 → 768` at 25% of measurement; see
[live summary CSV](../benchmarks/results/rendering-phase-i-streaming.csv)):

| Preset | GPU avg (A → V2, ms) | GPU p95 / p99 (V2, ms) | Wall p50 (A → V2, ms) | Record p50 (V2, ms) | Frames >16.7 ms |
|---|---:|---:|---:|---:|---:|
| Low | 1.393 → 1.396 | 2.330 / 2.653 | 1.323 → 1.311 | 0.241 | 0 |
| Medium | 1.506 → 1.527 | 2.494 / 2.882 | 1.446 → 1.415 | 0.245 | 0 |
| High | 1.636 → 1.604 | 2.604 / 2.832 | 1.621 → 1.464 | 0.240 | 0 |
| Cinematic | 1.686 → 1.627 | 2.605 / 2.891 | 1.639 → 1.496 | 0.244 | 0 |

## Validation, integration fixes and platform coverage

* **Integration fixes in #358:**
  * [test_mob_render.cpp](../tests/test_mob_render.cpp): `MobVulkanRender`
    offscreen fixture updated during #353/#358. The earlier 2-color-attachment
    `outColor` + `outIndirect` MRT binding (which had triggered
    `VUID-vkCmdDraw-colorAttachmentCount-06179`) was superseded by #385's split
    design: `MobRenderer` now exposes separate `record()` (single HDR color
    attachment, `mob.frag.glsl` `outColor`) and `recordIndirect()` (half-res
    indirect-diffuse attachment, `mob_indirect.frag.glsl` `outIndirect`)
    passes, and the fixture renders the color path with
    `colorAttachmentCount = 1`. Since #575 `recordDepth()` replaces
    `recordIndirect()`.
  * [test_worldgen_analyzer.cpp](../tests/test_worldgen_analyzer.cpp):
    qualified `worldgen::DrainageSample` where `TerrainGenerator.hpp` includes
    `DrainageSamples.hpp` (#356).
  * [test_render_bridge.cpp](../tests/test_render_bridge.cpp): added regression
    check verifying absent heights suppress stale biome and drainage metadata.
* **Physical GPU and Vulkan validation (`FT_VOX_VALIDATION=1` + sync validation):**
  `integration_motion` (Phase A and V2), `--strict` (35/35 scenes within
  tolerance), `water_review`, `post_review`, `weather_coherence`,
  `weather_depth_order`, `MobVulkanRender`, `test_engine_reload --game-ui-present-proof`
  (39 checks) and `--player-hud-proof` (87 checks) all passed with zero
  renderer or synchronization validation errors (only the known 7 / 13 RTSS
  swapchain hook VUIDs documented in [vulkan-validation.md](vulkan-validation.md)).
* **Automated test suites:** `85/85` graphical `ctest` tests pass; `64/64`
  CPU-only `ctest` tests (`-DFT_VOX_GRAPHICS=OFF`) pass; `test_check_rendering.py`
  (17/17), `test_rendering_summary.py` (6/6) and `test_rendering_cli.py` (2/2) pass.
* **Platform coverage limitation:** All physical-GPU captures, timings and
  validation runs were executed on Windows (RTX 4070 Ti); Linux Vulkan and
  macOS/MoltenVK runtime verification remains unverified in this environment.
