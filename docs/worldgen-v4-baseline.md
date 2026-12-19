# World Generation v4 — Analyzer & v3 Reference Baseline

Authoritative Phase A baseline for **Epic #338** (`issue #339`, baseline `main` terrain generator **v3**). Every subsequent phase (#340–#348) compares against these exact seeds, windows, metrics, performance budgets, and visual rubric.

Phase B moved the generator to 4 and Phases C–I advanced it to 11. The v3 measurements and commands below describe the historical reference that every later phase is compared against.

**Phase J closure (#348):** the final generator (11) was re-measured with this exact protocol. The results, target-range verdicts (36 targets / 71 required evaluations meeting the original §4 bar, 12 documented changes / 23 evaluations inside their recorded bands, 10 of them approved by the maintainer on `2026-12-16` with the original bar kept), visual rubric and performance evidence are in [World Generation v4 — final sign-off](worldgen-v4-final.md). The frozen references are `tests/fixtures/worldgen-v3-baseline.json` (v3) and `tests/fixtures/worldgen-v4-baseline.json` (v4); the executable form of §4 below is `tests/fixtures/worldgen-v4-targets.json`, and every numeric requirement of §4 is traced by its `contract_audit` section.

Related documents:
- Performance baseline & Epic #338 budgets: [`docs/benchmarks/issue-339-worldgen-v3-baseline.md`](benchmarks/issue-339-worldgen-v3-baseline.md)
- Generator versioning, save/wire refusal & integration boundaries: [`docs/adr/worldgen-v4-compatibility.md`](adr/worldgen-v4-compatibility.md)
- Machine-readable v3 reference fixture: [`tests/fixtures/worldgen-v3-baseline.json`](../tests/fixtures/worldgen-v3-baseline.json)
- v3 implementation reference: [`docs/terrain-generation.md`](terrain-generation.md) · [`docs/river-drainage-plan.md`](river-drainage-plan.md)

---

## 1. Reproducible Diagnostic Workflow

All geographic, hydrology, voxel, and CPU-latency diagnostics are **100% CPU-only** (`FT_VOX_GRAPHICS=OFF` supported; zero SDL/Vulkan/GPU/miniz dependencies) and execute the **same canonical pipeline** as chunk generation via `TerrainGenerator::getTerrainSampleRegion`, `getTerrainSample`, `getBiomeRegion`, `drainageNode`, and `generateChunkInto`.

```bash
# Single multi-scale window (macro | regional | local) + optional CSV and exact chunk voxel audit
./build/tests/Release/test_terrain --analyze --preset regional --seed 1337 --center 0 0 --out-dir out/r1337
./build/tests/Release/test_terrain --analyze --preset local --seed 1337 --center 464 -224 --chunks 8 --chunk-stride 1 --csv --out-dir out/l1337

# CPU latency & memory baseline (chunk cold/warm, adjacent/dispersed, point, map)
./build/tests/Release/test_terrain --analyze-perf --seed 1337 --out-json out/perf_1337.json

# Full multi-seed Epic #338 sweep (28 windows + 11 chunk voxel audits + 3 perf seeds)
python tests/worldgen_analyzer.py baseline --exe build/tests/Release/test_terrain.exe --out-dir out/v4

# A/B diff any candidate run against the committed v3 reference fixture (strict by default; --allow-partial for subsets)
python tests/worldgen_analyzer.py compare tests/fixtures/worldgen-v3-baseline.json out/v4/baseline_summary.json --out out/diff.md

# Pack 7 map layers (height, shaded relief, continentality, climate, biome, relief profile, drainage)
python tests/worldgen_analyzer.py pack-sheet out/v4/windows/regional_s1337_origin out/regional_1337.png

# Opt-in GPU fixed camera baseline gallery (--camera-mode fixed|adaptive, default fixed; skips with exit 77 without Vulkan)
./build/tests/Release/ft_vox_visual_tests --worldgen-baseline --camera-mode fixed --out out/views

# Opt-in GPU streaming / mesh / frame benchmark
./build/Release/ft_vox --seed 1337 --benchmark 15
```

### 1.1 Layer Schema & v4 Extensibility

Each `--analyze` run emits `report.json`, `summary.md`, optional `samples.csv`, and seven PNG layers: `height.png`, `shaded_relief.png`, `continentality.png`, `climate.png`, `biome.png`, `relief_profile.png`, and `drainage.png`.

`TerrainGenerator::TerrainSample`, `samples.csv`, and `report.json` reserve explicit v4 slots (`regionId`/`regions`, `geologyId`/`geology`, `featureMask`/`features`) — zeroed and marked `"status": "reserved_v4_phase_*"` in v3 — so Phases B, F, G, and H populate them without changing schema structure.

### 1.2 Measurement Provenance (Sampled Approximations vs Exact Values)

| Domain | Provenance | Notes |
| --- | --- | --- |
| **Macro (`step = 64`) & Regional (`step = 8`) 2D grids** | `sampled_canonical_2d_approximation` | Samples canonical post-erosion 2D height (`TerrainSample::postErosionHeight`), climate, biome, relief weights, and river water surface at explicit stride. Connected-component areas scale by `step²`; components touching the window border are flagged as **boundary-censored** and excluded from uncensored interior area quantiles. Slopes at `step > 1` are macro gradients, not exact 1-block steps. |
| **Local (`step = 1`) 2D grids** | `exact_canonical_block_grid_post_erosion_2d` | Exact 1:1 block resolution over 256×256 blocks: zero sparse aliasing of narrow rivers, exact 1-block neighbor slopes, exact 4-connected rasterized drainage-link connectivity check. Still reflects canonical 2D post-erosion height (before 3D surface perturbation, caves, and trees). |
| **Drainage cell graph** | `exact_80x80_cell_graph_over_window` | Evaluates every `80×80` drainage cell intersecting the window exactly, independent of map `step`. **v3 reference capture only:** v3 used 80×80 cells; the current analyzer (generator 11) emits `exact_320x320_cell_graph_over_window` over 320×320 cells — see [Phase E hydrology](worldgen-v4-hydrology.md). |
| **Chunk voxel audit (`--chunks N`)** | `exact_generated_chunk_voxels` | Runs full `generateChunkInto` on `N×N` chunks (`stride = 31` for dispersed multi-biome coverage, `stride = 1` for contiguous local audits): exact canopy column criterion (`>= 1` leaf block at any Y), trunk-column proxy (`>= 3` vertically contiguous logs), block-type counts for ground props and cave decorations (`DRIPSTONE_BLOCK`/`MOSS_BLOCK`/`MAGMA`, not attributed to distinct objects or cave vs surface origin), cave air volume over explicit candidate voxels (`BEDROCK_LEVEL < y <= min(95, surf-8)`), 8 ores × 5 Y-bands, and sampled `|chunk.heightMap − postErosionHeight|` delta across 4 columns/chunk (`(0,0),(8,8),(15,0),(0,15)` with explicit `columns_compared` count). |

All geographic and latency quantiles in diagnostic **schema v2** use the **nearest-rank** method ($\text{idx} = \lceil p \cdot N \rceil - 1$, clamped to $[0, N-1]$). Diagnostic schema v2 is independent of `TerrainGenerator::kGeneratorVersion` (`3` at the time of the v3 reference capture).

**v3 Non-Regression Proof:** `test_worldgen_analyzer` verifies canonical field-by-field FNV-1a 64-bit fingerprints (voxels, borders, heightmaps, biomes, foliage/grass colors, historical `TerrainSample` fields, and `DrainageNode` fields) captured directly from unmodified base commit `07c60634fbabd1b53c72835c097dee840271ac2f` across 8 diverse anchors (positive & negative seeds, positive & negative coordinates), enforced bit-exactly on MSVC x64 Release (with compiler/FP contraction reproducibility documented) alongside unconditional cache-reset, reverse-order, cross-seed interleaving, and reserved-zero checks on all platforms.

---

## 2. Seed Sets & Multi-Scale Windows

To prevent tuning to a few hand-picked seeds, the protocol splits seeds into two disjoint sets:

- **Fixed calibration seeds (5):** `1337`, `42`, `4217`, `863251`, `9001` — used during active development of Phases B–I.
- **Held-out validation seeds (3):** `202607`, `733199`, `-54321` — **never tuned against directly** during Phases B–I; evaluated at milestone checkpoints and Phase J closure to verify generalization (including negative seed hashing).

**Explicit resolution suite (32 windows total: 28 core + 4 supplementary hydrology):**

1. **Macro (Continental):** `256×256` @ `step = 64` (`16,384 × 16,384` blocks = `268.4 km²`) centered at `(0, 0)` for all 8 seeds, plus an off-origin negative-quadrant window at `(-12288, -12288)` on seed `1337`, plus `12×12` stride-31 dispersed exact chunk voxel audits (`144` chunks/seed = `36,864` columns/seed).
2. **Regional (Landforms / Watersheds):** `256×256` @ `step = 8` (`2,048 × 2,048` blocks = `4.19 km²`) centered at `(0, 0)` for all 8 seeds, plus 4 diverse off-origin windows: `1337 @ (512, -256)` (confluence), `1337 @ (-2048, -1536)` (river mouth/coast), `863251 @ (-3072, 2048)` (west highlands), and `42 @ (2560, -2560)` (southeast massif).
3. **Local Dense (Exact 1-block Hydrology & Transitions):** `256×256` @ `step = 1` (`256 × 256` blocks = `0.0655 km²`) — 7 core windows (`1337 @ (464, -224)`, `1337 @ (-2204, -1594)`, `1337 @ (45, 78)`, `42 @ (0, 0)`, `4217 @ (0, 0)`, `863251 @ (0, 0)`, held-out `202607 @ (0, 0)`) PLUS 4 clearly tagged supplementary multi-seed confluence windows (`supplementary_hydrology`: `42 @ (-594, -997)`, `4217 @ (759, -928)`, `863251 @ (-3079, 993)`; `held_out_hydrology`: `202607 @ (-998, -838)`) so rasterized link connectivity is measured across 5 seeds including a held-out seed.

---

## 3. Captured v3 Reference Baseline

Captured from `test_terrain` (MSVC Release, `kGeneratorVersion = 3`). Fixed and held-out seed medians agree tightly across every scale, confirming the baseline is statistically stable.

### 3.1 Multi-Scale Geography, Fragmentation & Relief (Medians across seeds)

| Metric | Macro Fixed (`step=64`, 5 seeds) | Macro Held-Out (`step=64`, 3 seeds) | Regional Fixed (`step=8`, 5 seeds) | Regional Held-Out (`step=8`, 3 seeds) | Local Fixed (`step=1`, 6 win) |
| --- | ---: | ---: | ---: | ---: | ---: |
| Land / Ocean % | 78.37 / 18.80 | 77.52 / 19.67 | 75.07 / 20.17 | 79.51 / 20.32 | — |
| River / Elevated Water (>Y=64) % | 3.44 / 2.87 | 3.49 / 2.93 | 3.26 / 2.73 | 3.31 / 2.69 | 5.08 / 3.99 |
| Terrestrial components / km² | **75.70** | **74.63** | **691.37** | **700.17** | 953.67 |
| Interior patch area p50 / p90 (blocks²) | 4,096 / 24,576 | 4,096 / 28,672 | **64 / 1,216** | **64 / 1,408** | 8 / 269 |
| Single-sample interior speck fraction | **59.29%** | **59.44%** | **59.14%** | **56.47%** | 27.64% |
| Terrestrial 4-neighbor biome edge rate | **55.82%** | **55.60%** | **17.59%** | **18.85%** | 2.67% |
| Effective biome count $\exp(H)$ | 17.53 | 17.48 | **15.19** | **16.37** | 4.43 |
| Land height p50 / p95 / p99 / max | 86 / 120 / 140 / 208 | 87 / 121 / 141 / 213 | 80 / 117 / 134 / 207 | 87 / 122 / 140 / 220 | 76.5 / 102.5 / 108.5 / 115.5 |
| Land $\ge$ Y=160 (%) | 0.29% | 0.32% | 0.13% | 0.35% | 0.00% |
| Local relief amplitude p95 (blocks) | 103.0 | 103.0 | 88.0 | 99.0 | 38.5 |
| Prominent peaks ($\ge 30$b) / km² | 1.46 | 1.48 | 3.58 | 4.05 | 0.00 |
| Slope p95 (blocks/block) | 0.70 (macro) | 0.72 (macro) | 2.25 (regional) | 2.25 (regional) | **3.00** (exact 1b) |

**Key v3 geographic diagnosis:**
1. **Severe regional fragmentation:** At regional scale (`2.05×2.05 km`), v3 packs ~691 terrestrial biome patches per km² with a median interior area of just **64 blocks²** (a single 8×8 sample), ~59% single-sample specks, and ~15.2 effective biomes inside one 2 km view.
2. **Close continental & climate scales:** Macro continentality creates small ~1–2 km ocean pockets surrounded by land rather than broad continents and oceans (`~78%` land, `~19%` ocean).
3. **Constrained high-elevation terrain:** Only `~0.3%` of land reaches `Y ≥ 160`; mountains tend to form isolated spikes rather than extended ranges with valleys.

### 3.2 Hydrology Baseline (Exact Drainage Graph + Local Exact-Block Channels)

| Metric | Macro Fixed (268 km²) | Macro Held-Out (268 km²) | Regional Fixed (4.19 km²) |
| --- | ---: | ---: | ---: |
| Active chain length p50 / p90 / max (blocks) | **130 / 340 / 872** | **130 / 340 / 893** | 125 / 326 / 552 |
| Chains reaching ocean / terminating inland | **41.3% / 58.7%** | **41.7% / 58.3%** | 43.9% / 56.1% |
| Inland terminal lakes (mean count per window) | **1,876** | **1,872** | 30.0 |
| Active nodes hitting 6-cell flow cap (`saturated_active / active`) | **19.41%** | **19.39%** | 19.11% |

*(Measurement correction in schema v2: active flow saturation is computed strictly as `flow_histogram_active[6] / active_nodes` rather than dividing the all-cells `flow==6` count by `active_nodes`. This is a measurement fix, not a generator change.)*

Across all local exact `step = 1` windows with eligible drainage links (3 core `1337` windows + 4 supplementary multi-seed/held-out confluence windows):
- **Rasterized 4-connected descending link connectivity:** **30 / 30** tested links (**100.0%** unbroken) across 5 seeds: `1337` (`10/10`), `42` (`7/7`), `4217` (`6/6`), `863251` (`4/4`), and held-out `202607` (`3/3`). Windows without eligible links explicitly report `status = "no_eligible_links"` and `pct = null` rather than `0.0%`.
- **Exact river width proxy (p50 / p90 / max blocks):** `8–13` / `20–21` / `23–53` (widest at terminal pools).
- **Exported longest active chains (`longest_chain` waypoints in `report.json`):** e.g. `macro_s1337_origin` (`769.9 b`, 7 hops, `(-4832,-8207) → (-4989,-8769)`, `ocean_outlet`), `macro_s42_origin` (`871.5 b`, 8 hops, `(-4361,2992) → (-4689,3634)`, `ocean_outlet`), and held-out `macro_s202607_origin` (`892.9 b`, 8 hops, `(-3325,1881) → (-3476,2110)`, `inland_terminal_lake`).

**Key v3 hydrology diagnosis:** Nearly **60%** of active rivers die in tiny local depressions after only **1–2 cells (~130 blocks)**, producing ~1,876 micro-sinks per 268 km², while **~19.4%** of active nodes saturate the 6-cell flow cap.

### 3.3 Biome Catalog Coverage (Macro `step = 64`, 268.4 km² per seed)

| Category | Biome | Fixed Median % | Held-Out Median % |
| --- | --- | ---: | ---: |
| Ocean / Coast | Ocean | 18.80% | 19.67% |
| Ocean / Coast | Beach | 3.74% | 3.64% |
| Ocean / Coast | Frozen Ocean | 2.76% | 2.79% |
| Temperate | Forest / Plains / Dark Forest | 13.97% / 8.24% / 5.14% | 13.47% / 8.16% / 5.05% |
| Temperate | Birch Forest / Flower Meadow | 2.57% / 2.14% | 2.45% / 2.15% |
| Seasonal Forests | Redwood / Autumn / Cherry Grove | 1.98% / 1.88% / 1.82% | 1.86% / 1.94% / 1.80% |
| Cold | Snowy Taiga / Snowy Tundra | 4.96% / 3.43% | 4.79% / 3.25% |
| Highlands | Mountains / Snowy Mountains | 7.97% / 3.30% | 7.93% / 3.75% |
| Wetlands | Swamp / Mangrove Swamp | 3.23% / 1.09% | 3.28% / 0.99% |
| Warm / Dry | Savanna / Badlands / Jungle / Bamboo / Moor / **Desert** | 2.79 / 1.87 / 1.27 / 1.06 / 0.97 / **0.62%** | 2.79 / 1.96 / 1.21 / 0.95 / 0.97 / **0.54%** |
| Rivers | River / Frozen River | 2.85% / 0.60% | 2.92% / 0.57% |
| **Intentionally Rare** | Volcanic / Mushroom Fields / Coral Reef / Glacier / Ice Spikes / Oasis | 0.54 / 0.19 / 0.17 / 0.16 / 0.09 / 0.05% | 0.50 / 0.19 / 0.22 / 0.17 / 0.10 / 0.05% |

### 3.4 Exact Chunk Voxel Audit (`12×12` stride-31 dispersed chunks/seed)

| Metric (exact generated voxels) | Fixed Median (5 seeds) | Held-Out Median (3 seeds) |
| --- | ---: | ---: |
| Canopy column coverage | 23.82% | 22.43% |
| Logs / Foliage / Small vegetation per chunk | 45.18 / 275.27 / 22.53 | 43.65 / 267.17 / 21.37 |
| Underground cave air volume (above bedrock, $\le \min(95, h-8)$) | 14.65% | 15.37% |
| Surface `heightMap` vs 2D `postErosionHeight` mean abs delta | 0.97 blocks | 0.85 blocks |
| Ores / chunk (coal / iron / copper / gold / lapis / redstone / diamond / emerald) | 11.0 / 68.9 / 65.9 / 17.8 / 12.4 / 28.3 / 9.5 / 1.5 | — |

### 3.5 Reference Visual Artifacts (CPU Multi-Scale Maps + Physical GPU Views)

Multi-scale contact sheets (7 canonical layers + metrics summary):
- Macro continental (`16.4 km`, `step=64`, seed `1337`): [`macro_s1337_origin.png`](images/worldgen-v3-baseline/macro_s1337_origin.png)
- Macro held-out (`16.4 km`, `step=64`, seed `202607`): [`macro_s202607_heldout.png`](images/worldgen-v3-baseline/macro_s202607_heldout.png)
- Regional (`2.05 km`, `step=8`, seed `1337`): [`regional_s1337_origin.png`](images/worldgen-v3-baseline/regional_s1337_origin.png)
- Local dense (`256 m`, `step=1`, seed `1337` @ `464,-224`): [`local_s1337_river_steps.png`](images/worldgen-v3-baseline/local_s1337_river_steps.png)

In-engine fixed camera baseline gallery (8 deterministic views captured in strict **`--camera-mode fixed`** mode — exact XYZ/yaw/pitch with zero terrain-height relocation — on **NVIDIA GeForce RTX 4070 Ti**, Vulkan 1.4.357, `ft_vox_visual_tests --worldgen-baseline --camera-mode fixed`, 640×360 packed 2×4, valid JSON manifest with 8/8 `status="success"`, `below_terrain=false`, `inside_solid_voxel=false`, `voxel_occupancy_verified=true` via `WorldCollisionView` after `buildArea()`, zero validation errors, zero non-finite HDR samples; `--camera-mode adaptive` remains available for aesthetic inspection if v4 relief shifts):
- [`fixed_camera_views_v3.png`](images/worldgen-v3-baseline/fixed_camera_views_v3.png)

---

## 4. Target Ranges for World Generation v4

Targets are derived from the measured v3 baseline and player traversal scale (walking ~4.3 blocks/s, sprinting ~5.6 blocks/s, default render distance 512 blocks — crossing a meaningful regional biome should take 1–4 minutes on foot rather than 10 seconds). We deliberately **do not** target equal biome frequency.

| Dimension | v3 Measured Baseline | v4 Target Range | Rationale & Primary Phase |
| --- | --- | --- | --- |
| **Land / Ocean balance (macro)** | ~78% land / ~22% ocean+frozen+coral | **55–72% land / 28–45% ocean** with coherent ocean basins ($\ge 1.5$ km across) & continents ($\ge 2$ km across) | Replace Swiss-cheese sea pockets with real landmasses & coastlines (Phase B / #340) |
| **Macro fragmentation (`step=64`)** | 75.7 comp/km², 59% 1-px specks, 55.8% edge rate | **$\le 25$ comp/km²**, **$\le 30\%$ 1-px specks**, **$\le 32\%$ edge rate** | Larger coherent geographic/climatic provinces (Phases B, D / #340, #342) |
| **Regional fragmentation (`step=8`)** | 691 comp/km², p50 area 64b², p90 1,216b², 15.2 eff. biomes/2km | **$\le 180$ comp/km²**, **p50 interior area $\ge 1,000$ b²**, **p90 $\ge 15,000$ b²**, **5–10 effective biomes per 2 km window** | Recognizable regions with natural transition zones instead of confetti (Phases B, D) |
| **Relief & mountain coherence** | Land p50 Y=86, p95 Y=120, $\ge$Y=160 0.3%, isolated peaks | **Land p50 Y=76–92** (traversable lowlands), **p95 Y=125–150**, **$\ge$Y=160 1.5–5.0%**, extended ridge/valley chains rather than isolated cones | Dramatic distant mountain ranges while ordinary terrain stays pleasant to walk (Phase C / #341) |
| **Local walkability vs drama (`step=1`)** | Land slope p50 gentle, p95 2–3 b/b | **Lowland p50 slope $\le 0.5$ b/b** (walkable), **p95 1.5–3.5 b/b** (real cliffs/escarpments in rough regions) | Contrast between peaceful valleys and dramatic cliffs/canyons (Phase C) |
| **River hierarchy & connectivity** | Chain p50 130b / p90 340b / max 872b; 41% reach ocean; 1,876 micro-sinks/268km²; 19.4% active nodes hit 6-cell cap | **Chain p50 $\ge 400$b, p90 $\ge 1,200$b, max $\ge 2,500$b**; **$\ge 65\%$ reach ocean or major named lake**; **$\le 5\%$ active flow-cap saturation**; **100% rasterized local link connectivity** | Followable rivers from highlands through valleys to estuaries or intentional lakes (Phase E / #343) |
| **Biome rarity preservation** | Ordinary $\ge 0.5\%$ (Desert 0.62%); Rare 0.05–0.54% | **Ordinary biomes $\ge 1.0\%$** (Desert raised to ~3–8%); **Intentionally rare biomes stay 0.05–1.0%**; **within-biome variation** driven by regions, geology, and stand structure | Rare finds stay special; variety comes from geography/flora/geology, not equal-area noise (Phases D, F, G, H) |
| **Vegetation & underground balance** | Global canopy ~23.8%, cave air ~14.7% | **Global canopy 18–32%** with strong forest/clearing contrast (dense stands vs open meadows/glaciers/deserts); **cave air 12–18%** with connected regional galleries and coherent veins | Composed forests with clearings and memorable explorable caverns (Phases G, I / #345, #347) |

---

## 5. Qualitative Visual Rubric & Flythrough Protocol

Passing automated tests and hitting numeric ranges is necessary but **not sufficient** for Phase J closure (#348). Every visual milestone and final sign-off requires human/visual inspection scored on the rubric below.

### 5.1 Six-Axis Qualitative Rubric (1–5 per axis)

| Axis | 1 (Fail) | 3 (Acceptable / v3 baseline) | 5 (Target v4) |
| --- | --- | --- | --- |
| **1. Macro Silhouette & Horizon** | Flat horizon or uniform noise humps everywhere | Occasional high peaks visible, mostly uniform mid-level hills | Recognizable distant mountain chains, broad coastal bays, and distinct regional horizons at 512b view distance |
| **2. Regional Identity & Transitions** | Hard tile seams or confetti biome patches every 30 blocks | Smooth material transitions, but 15+ unrelated biomes packed into 2 km | Coherent multi-minute regions with gradual ecological and material transitions |
| **3. Mountain, Valley & Cliff Form** | Isolated vertical cones/spikes or noisy staircases | Varied relief profiles blended smoothly, mostly isolated massifs | Connected ridges, sculpted valleys, plausible plateaus/escarpments, clearable passes |
| **4. Hydrology & Coasts** | Floating/leaking water, dry severed channels, uniform ditches | Clean sealed elevated channels & steps, but short 1–2 cell twigs and tiny circular pools | Multi-order rivers widening downstream, believable confluences, falls, estuaries, varied lakes and coasts |
| **5. Flora, Geology & Surface** | Uniform tree noise, random surface patches | Good biome-specific trees and ground cover, uniform spacing within a biome | Forest stands with clearings, species/age variation, coherent exposed rock strata and surface geology |
| **6. Exploration & Wonder** | Nothing memorable or rare formations spamming every vista | Rare biomes exist but blend into surrounding noise | Pleasant everyday landscapes punctuated by genuinely rare, memorable natural formations and underground discoveries |

**Closure bar (Phase J):** Mean score $\ge 4.0$, no axis $< 3.5$, and **zero red-flag disqualifiers** (chunk/region seams, visible grid patterns, generation-induced water leaks/exposed fluid walls, broken core/shell parity, or unplayable cliff-locked spawn regions).

### 5.2 Reproducible In-Engine Flythrough Protocol

Run at `1920×1080`, default view distance `512`, bundled resource pack, `dayTime = 0.38` (clear afternoon light), flight mode, speed ~25–40 blocks/s:

The routes below are the generator-11 coordinates exported by the final analyzer run (`points_of_interest` in `baseline_summary.json`). The v3 routes are retired with the v3 anchors: their coordinates no longer show the landform they were chosen for (see "Outliers and regime investigation" in [the final report](worldgen-v4-final.md#5-outliers-and-regime-investigation)).

1. **Route 1 — Continental-to-Highland Transect (Seed `1337`):** Start at the v4 ocean outlet `(-2750, 110, -7524)` → fly northeast through the longest-chain headwater `(-1737, 160, -6598)` → toward the highest summit `(4864, 260, 3840)` (~13.6 km, ~6 min at 40 blocks/s). Inspect coast-to-inland transition, regional biome coherence, horizon readability, and mountain approach.
2. **Route 2 — Source-to-Outlet River Descent (Seed `1337` & Held-Out Seed `202607`):** Follow the ordered `hydrology.drainage_graph_exact.longest_chain.waypoints` exported in `report.json` (generator 11: `macro_s1337_origin` `(-1737, -6598)` → `(-2750, -7524)` [3,466 b, 9 hops, ocean outlet]; held-out `macro_s202607_origin` `(-7872, 1753)` → `(-10085, 3348)` [3,209.3 b, 9 hops, ocean outlet]) at 15–30 blocks above surface from headwater to terminal node. Inspect water continuity, banks, waterfalls, confluences, and bed sealing.
3. **Route 3 — Ground-Level Forest & Valley Walk (Seed `42`):** Start near `(0, surface+2, 0)` and walk/sprint toward the seed-42 summit `(896, surface+2, -1088)` (≈ 1.4 km through snowy taiga into the mountain band), then continue southwest to the badlands strata at `(800, surface+2, -1756)`. Inspect traversability, canopy composition, clearings, ground cover, and slope readability at eye level.

### 5.3 Final Comparison Procedure (Phase J / #348)

Executed at Phase J closure; the numbers live in [the final report](worldgen-v4-final.md).

1. Run `python tests/worldgen_analyzer.py baseline --exe <build>/test_terrain --out-dir <v4_out>` (covers all 5 fixed + 3 held-out seeds and CPU perf). Run it twice and diff the aggregates: the generator must reproduce value-for-value.
2. Run `python tests/worldgen_analyzer.py compare tests/fixtures/worldgen-v3-baseline.json <v4_out>/baseline_summary.json --allow-partial --out <v4_out>/ab_diff.md`. The cross-version run is partial by construction: v3 windows predate the Phase E water metrics and the Phase J aggregates.
3. Run `python tests/worldgen_analyzer.py targets <v4_out>/baseline_summary.json --out <v4_out>/targets.md`. The gate first validates the summary (structure, completeness, the 32-window protocol identity and both seed sets) and fails closed (`exit 2`) on anything incomplete; a complete summary that drifts out of a recorded band fails with `exit 1`. Every required target and every documented change must pass, and the verdicts are computed on the 32 protocol windows only — extra windows are validated but reported separately, so they can neither mask a regression nor fake one. The report separates `PASS_ORIGINAL_TARGET` (the §4 bar itself), `PASS_DOCUMENTED_DEVIATION` (the temporary band) and `PASS_NON_REGRESSION` (a metric that cannot express the objective, which therefore never claims the original bar), and it never reports closure while a relaxation awaits approval or while a requirement is `methodology_unresolved`.
4. Pack macro/regional/local contact sheets for seed `1337` and held-out seed `202607` and inspect them side-by-side against `docs/images/worldgen-v3-baseline/`.
5. Run the phase galleries and the final baseline gallery (`ft_vox_visual_tests --worldgen-baseline --camera-mode fixed --out <v4_views>`, plus `--worldgen-{ecology,hydrology,geology,vegetation,landmarks,underground}`) and inspect them against `fixed_camera_views_v3.png`. Record GPU unavailability explicitly when there is none.
6. Run the 3-route flythrough protocol and score the Section 5.1 visual rubric.
7. Run the CPU perf suite + 3-seed `ft_vox --benchmark` and verify all metrics stay within the budgets in [`docs/benchmarks/issue-339-worldgen-v3-baseline.md`](benchmarks/issue-339-worldgen-v3-baseline.md).
