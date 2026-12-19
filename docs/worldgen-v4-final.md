# World Generation v4 — Final integration, calibration and sign-off

Authoritative **Phase J** closure report for Epic #338 (issue #348). It records what
was measured on the final generator, against which reference, and what is still
open. Phases A–I describe how each layer works; this document is the evidence that
the composed world is better than v3 **and** that the technical contracts survived.

- **Generator:** `TerrainGenerator::kGeneratorVersion = 11`
- **Diagnostic schema:** summary 2 · window 3 · performance 2 (nearest-rank quantiles)
- **Reference summary:** [`tests/fixtures/worldgen-v4-baseline.json`](../tests/fixtures/worldgen-v4-baseline.json) (2.1 MB, 32 windows + 3 perf seeds)
- **Reference agreement:** [`tests/fixtures/worldgen-v4-targets.json`](../tests/fixtures/worldgen-v4-targets.json) — executable form of §4 of [the Phase A baseline](worldgen-v4-baseline.md#4-target-ranges-for-world-generation-v4)
- **Baseline it is compared against:** [`tests/fixtures/worldgen-v3-baseline.json`](../tests/fixtures/worldgen-v3-baseline.json) (v3, main `07c6063`)
- **Machine:** Windows 11 x64, MSVC 14.52 Release, 16-worker ThreadPool, NVIDIA GeForce RTX 4070 Ti (Vulkan 1.4.357)

Related: [Phase A baseline & rubric](worldgen-v4-baseline.md) · [performance budgets](benchmarks/issue-339-worldgen-v3-baseline.md) · [compatibility ADR](adr/worldgen-v4-compatibility.md) · [terrain generation reference](terrain-generation.md) · per-phase documents [B](worldgen-v4-geography.md) [C](worldgen-v4-relief.md) [D](worldgen-v4-ecology.md) [E](worldgen-v4-hydrology.md) [F](worldgen-v4-geology.md) [G](worldgen-v4-vegetation.md) [H](worldgen-v4-landmarks.md) [I](worldgen-v4-underground.md).

---

## 0. Validated revision and evidence status

**Validated revision:** `a087248` on `main` (tree `a380c4e`), the squash-merge of
PR #368. Generator `11`, save/wire formats and ordinals unchanged. This report was
assembled across Phases B–J, so every claim below is tagged with the state of its
evidence instead of being presented as equally fresh:

| Status | Meaning |
| --- | --- |
| `DEMONSTRATED` | Requirement backed by evidence produced on the validated revision: the analyzer fixtures, the gate verdicts, the §6.1 v11 recapture and exploration samples, the §7.1 CPU re-run, the §7.2.1 benchmark repetitions and the §9 suites. |
| `PARTIALLY_COVERED` | Evidence exists but covers only part of the requirement; what is missing is named in the same row (§10.2, §10.3). |
| `HISTORICAL` | Evidence from an earlier campaign, kept unchanged for the record: the phase galleries (v6–v10, §6.1) and the §7.2 in-game campaign of Phase J. It supports the phase narrative and is **not** evidence about version 11. |
| `NOT_MEASURED` | The protocol has no measurement at all; a follow-up issue is attached (§10.2). |
| `PENDING_APPROVAL` | Measured and argued, never self-approved: the settled-regime GPU and arena overruns (§7.2.2) and the tiled-map median of §7.1, **temporarily accepted** on `2026-12-16` with their follow-ups (#374, #378); the two original seed-42 hard crossings did not reproduce in the `2026-12-19` repeat campaign (#379, decisions **I1–I2** in §10.5). The ten relaxed thresholds, the four methodological deferrals, the flythrough routes, the human visual sign-off and the `VisualRegression` reference set all left this list on `2026-12-16` (§10.5). |
| `APPROVED_DEVIATION` | A deviation the maintainer explicitly approved, with the date, the scope and the reference recorded in `tests/fixtures/worldgen-v4-targets.json` and in §10.1. **Ten are recorded**, all decided on `2026-12-16`; the three flythrough routes are an approved deferral (§6.5, [#381](https://github.com/gkehren/ft_vox/issues/381)). An approval keeps the original bar and the measured value: it is a recorded decision, never a deletion, and the numeric gate is unchanged. |

Environment for every number measured on this revision:

| Item | Value |
| --- | --- |
| Engine revision | `a087248` (`main`), tree `a380c4e` — the generator, renderer and simulation sources every number above comes from |
| Generator | `TerrainGenerator::kGeneratorVersion = 11` (`src/Chunk/TerrainGenerator.hpp`) |
| Build | Release, Visual Studio 18 2026, MSVC 19.52.37029.0, 16-worker ThreadPool |
| OS | Windows 11 Pro 10.0.26300 |
| CPU | AMD Ryzen 7 9800X3D (8 cores / 16 threads) |
| GPU / driver | NVIDIA GeForce RTX 4070 Ti, driver 621.47, Vulkan 1.4.357 |
| Capture settings | `ft_vox_visual_tests --worldgen-<series>`, 640×360. The 45 anchor views use `--camera-mode fixed` (hand-placed cameras); the 15 exploration samples use `--camera-mode adaptive` (surface-relative, §6.1). The two modes are not interchangeable and each manifest records which one produced the frame. |
| Benchmark settings | `ft_vox --seed <s> --benchmark 15`: 1920×1080, view 512, front bias 0.3, VSync off, IMMEDIATE, 2 s warmup |

If generation **or** rendering changes after `a087248`, every row tagged "measured on
the validated revision" must be replayed: the fixtures, the v11 captures and the
benchmark reports are all stamped with that revision. A doc-only or test-only change
does not invalidate them. The one case where that distinction matters is the
`VisualRegression` reference set: it was regenerated on `a087248` **with** a harness-only
edit (the two re-anchored scenes of §6.4.1), so the frames come from the same engine
sources, and the harness change is committed next to them.

**Capture harness provenance — engine revision and harness revision are different
commits.** The exploration series was captured from the `a01b051` worktree (tree
`6194a4a`) **plus an uncommitted edit** to `tests/test_visual_regression.cpp` that added
`--worldgen-exploration`. That edit landed afterwards as commit `ab437c8` (tree
`e46a230`), which did not exist at capture time. What is verified:
`git diff --name-only a01b051 ab437c8 -- src/ shaders/ ressources/` is empty, so the
engine sources are identical; and the committed harness matches the manifest's 16 view
names, seeds, camera mode and adaptive offset. What is **not** verified: byte-equality
between the compiled harness and the committed one, because the local patch was never
saved. `docs/images/worldgen-v4-v11/exploration/capture_provenance.json` records both
revisions, the SHA-256 of the committed harness file and this limitation. The 45 anchor
views do not have this problem: their harness path existed before the capture.

---

## 1. What v4 is

v4 replaces v3's independent height/climate/biome noise fields with a layered
geographic model. The layers are strictly ordered; each consumes only the layers
above it and never reads neighbors, renderer state or simulation timing.

| Version | Phase | Adds |
| ---: | --- | --- |
| 3 | A / #339 | v3 reference baseline, analyzer, budgets, theory of the rework |
| 4 | B / #340 | Continentality, ocean basins and shelves, 1,536-block provinces |
| 5 | C / #341 | Regional relief archetypes, ridge range axis, canonical erosion |
| 6 | D / #342 | Geographic climate, biome affinities, ecological transitions, snow fix |
| 7 | E / #343 | 320-block drainage graph, multi-order rivers, lakes, coasts, estuaries |
| 8 | F / #344 | Five geological provinces, coherent strata, surface/substrate rock |
| 9 | G / #345 | Forest stands, clearings, species/age diversity, Matérn spacing, mangroves |
| 10 | H / #346 | Rare regional arches, basalt ridges and granite tors |
| 11 | I / #347 | Jittered gallery junctions, cave lakes, cross-chunk mineral veins |

Every bump is **fail-closed**: `WorldPersistence::openOrCreate` and
`WorldCheckpoint` refuse a mismatched `world.meta`, `WireProtocol` +
`ClientTransport` refuse a mismatched handshake, and `SimDigest` hashes the version
into `FTVHDIG2`. No migration or dual-generation path exists (§8).

Phase J itself changes **no voxel output**: `kGeneratorVersion` stays 11. Its
deliverables are the measurement protocol re-run, the executable target agreement,
the re-anchored visual gallery, the calibration fixes listed in §4, and this report.

---

## 2. Method and reproduction

### 2.1 Protocol identity

The Phase A protocol is preserved exactly so every number below is comparable with
the v3 fixture: 5 fixed seeds (`1337`, `42`, `4217`, `863251`, `9001`), 3 held-out
seeds (`202607`, `733199`, `-54321`) never tuned against, **32 windows**: 9 macro
(`256×256` @ `step 64` = 268.4 km² — 8 origins + one negative-quadrant origin),
12 regional (`256×256` @ `step 8` = 4.19 km² — 8 origins + 4 off-origin), and 11
exact local (`256×256` @ `step 1` — 7 core + 4 supplementary confluence windows),
plus 12×12 stride-31 exact chunk voxel audits and three `--analyze-perf` seeds
(`1337`, `42`, `863251`).

```bash
# Configure + build the CPU tooling (Release, MSVC)
cmake --build build --config Release --target test_terrain test_worldgen_analyzer ft_vox ft_vox_visual_tests

# Full multi-scale baseline (32 windows + 11 chunk audits + 3 perf seeds)
python tests/worldgen_analyzer.py baseline --exe build/tests/Release/test_terrain.exe --out-dir out/v4-final

# Strict A/B against the frozen v3 reference (v3 windows predate the Phase E
# water metrics, so the cross-version run is explicitly partial)
python tests/worldgen_analyzer.py compare tests/fixtures/worldgen-v3-baseline.json \
    out/v4-final/baseline_summary.json --allow-partial --out out/ab-v3-v4.md

# Executable target agreement (CI gate, runs off committed JSON only)
python tests/worldgen_analyzer.py targets tests/fixtures/worldgen-v4-baseline.json

# In-engine evidence
./build/tests/Release/ft_vox_visual_tests.exe --worldgen-baseline --camera-mode fixed --out out/views/baseline
./build/tests/Release/ft_vox_visual_tests.exe --worldgen-hydrology --camera-mode fixed --out out/views/hydrology
./build/Release/ft_vox.exe --seed 1337 --benchmark 15   # and seeds 42, 863251
```

Contact sheets for review come from the analyzer itself:

```bash
python tests/worldgen_analyzer.py pack-sheet out/v4-final/windows/macro_s1337_origin out/macro_1337.png
python tests/worldgen_analyzer.py pack-sheet out/v4-final/windows/regional_s1337_origin out/regional_1337.png
```

### 2.2 Determinism and repeatability of the measurement itself

The full baseline was run twice and the two `baseline_summary.json` files were
compared: **0 differing aggregate values** across all 10 buckets (only the timing
section differs, as expected). The generator is deterministic; the harness does not
drift. `-DFT_VOX_PORTABLE_FP` remains the canonical-FP switch for cross-compiler
comparisons.

---

## 3. A/B evidence, v3 → v4

Medians of per-window statistics; `fix` = 5 fixed seeds, `ho` = 3 held-out seeds.
Every window uses identical center, size, step and sampling as the v3 run.

### 3.1 Geography, fragmentation and relief

| Metric (macro `step 64`) | v3 fix | v4 fix | v3 ho | v4 ho | Direction |
| --- | ---: | ---: | ---: | ---: | --- |
| Land / ocean % | 78.37 / 18.80 | 76.34 / 20.80 | 77.52 / 19.67 | 79.59 / 16.89 | kept (see §4) |
| Terrestrial components per km² | 75.70 | **25.94** | 74.63 | **25.44** | −66 % |
| Interior patch p90 (blocks²) | 24,576 | **61,440** | 28,672 | **61,440** | ×2.5 |
| Single-sample interior specks | 59.3 % | 53.0 % | 59.4 % | 54.1 % | −10 % |
| 4-neighbour biome edge rate | 55.8 % | **30.9 %** | 55.6 % | **31.3 %** | −45 % |
| Effective biome count | 17.53 | 18.04 | 17.48 | 19.20 | neutral |
| Land height p50 / p95 / p99 / max | 86 / 120 / 140 / 208 | 80 / 122 / **161** / 200 | 87 / 121 / 141 / 213 | 80 / 123 / **166** / 201 | taller tail |
| Land ≥ Y160 | 0.29 % | **1.09 %** | 0.32 % | **1.31 %** | ×3.8 |
| Local relief amplitude p95 | 85 | 95 | 86 | 101 | +12 % |
| Peaks ≥ 30 b per km² | 2.59 | 1.35 | 2.67 | 1.51 | fewer, larger |

At regional scale (`step 8`, 2.05 km windows) the same protocol now measures a
different regime — the patch-area rows below are group medians over *all* windows,
while §4 evaluates them on land-dominated windows: the fixed origins land inside v4's larger ocean basins or
continents instead of the v3 confetti (`land` median 75.1 % → **23.6 %**). The
regime-independent parts still move the right way:

| Metric (regional) | v3 fix | v4 fix | v3 ho | v4 ho |
| --- | ---: | ---: | ---: | ---: |
| Terrestrial components per km² | 691.4 | **101.1** | 700.2 | **132.1** |
| Interior patch p50 / p90 (blocks²) | 64 / 1,216 | 128 / 3,328 | 64 / 1,408 | 128 / 1,792 |
| 4-neighbour biome edge rate | 17.6 % | 5.9 % | 18.9 % | 7.5 % |
| Effective biomes (land-dominated windows) | 15.19 | **8.53** | 16.37 | 10.30 |
| Slope p95 (regional) | 2.25 | 1.25 | 2.25 | 1.25 |

### 3.2 Hydrology

| Metric (macro) | v3 fix | v4 fix | v3 ho | v4 ho |
| --- | ---: | ---: | ---: | ---: |
| Chain length p50 / p90 / max (blocks) | 130 / 339 / 872 | **698 / 1,436 / 2,988** | 130 / 340 / 893 | **735 / 1,491 / 2,578** |
| Chains reaching ocean | 41.3 % | 52.5 % | 41.7 % | 49.9 % |
| Chains reaching ocean **or connected lake** | not measured | **93.6 %** | not measured | **95.0 %** |
| Inland terminal lakes per 268 km² | 1,876 | **115** | 1,872 | 123 |
| Confluences per 268 km² | 2,526 | 226 | 2,530 | 244 |
| Active nodes at the flow cap | 19.41 % | **0.13 %** | 19.39 % | **0.07 %** |
| River / elevated-water coverage | 3.44 % / 2.87 % | 1.89 % / 1.55 % | 3.49 % / 2.93 % | 2.15 % / 1.70 % |
| Rasterized local link connectivity | 30/30 links | see §5.4 | — | — |

The v3 world died in ~1,876 micro-sinks per 268 km² after 1–2 cells; v4 routes
93.6–95.0 % of chains into the ocean or a connected lake, and the remaining sinks
are measured closed basins (2.8–4.0 per 2 km window).

### 3.3 Exact chunk voxel audit (12×12 stride-31 dispersed chunks)

| Metric | v3 fix | v4 fix | v3 ho | v4 ho |
| --- | ---: | ---: | ---: | ---: |
| Canopy column coverage | 23.82 % | 19.27 % | 22.43 % | 19.46 % |
| Logs / foliage / props per chunk | 45.2 / 275.3 / 22.5 | 24.4 / 163.3 / 16.3 | 43.7 / 267.2 / 21.4 | 21.9 / 171.8 / 18.1 |
| Underground cave air | 14.65 % | 18.29 % | 15.37 % | 17.58 % |
| Surface `heightMap` vs 2D height | 0.97 b | 0.92 b | 0.85 b | 0.97 b |

### 3.4 Biome distribution (macro, 268 km² per seed, median coverage)

| Biome | v3 fix | v4 fix | v3 ho | v4 ho |
| --- | ---: | ---: | ---: | ---: |
| Ocean / Frozen Ocean / Coral Reef | 18.80 / 2.76 / 0.17 | 20.80 / 3.47 / 0.34 | 19.67 / 2.79 / 0.22 | 16.89 / 3.16 / 0.19 |
| Beach | 3.74 | 5.09 | 3.64 | 5.17 |
| Plains / Forest / Dark Forest | 8.24 / 13.97 / 5.14 | 10.96 / 2.22 / 2.66 | 8.16 / 13.47 / 5.05 | 11.43 / 2.52 / 3.11 |
| Birch Forest / Flower Meadow | 2.57 / 2.14 | 1.64 / 3.31 | 2.45 / 2.15 | 1.70 / 3.09 |
| Redwood / Autumn / Cherry Grove | 1.98 / 1.88 / 1.82 | 1.98 / 1.16 / 1.61 | 1.86 / 1.94 / 1.80 | 2.20 / 1.18 / 1.36 |
| Snowy Taiga / Snowy Tundra | 4.96 / 3.43 | 8.63 / 7.23 | 4.79 / 3.25 | 9.55 / 9.39 |
| Mountains / Snowy Mountains | 7.97 / 3.30 | 1.64 / 1.94 | 7.93 / 3.75 | 1.53 / 2.22 |
| Swamp / Mangrove Swamp | 3.23 / 1.09 | 2.91 / 1.40 | 3.28 / 0.99 | 3.04 / 1.74 |
| Savanna / Badlands / Jungle / Bamboo / Moor | 2.79 / 1.87 / 1.27 / 1.06 / 0.97 | 2.00 / 1.65 / 1.99 / 1.58 / 4.17 | 2.79 / 1.96 / 1.21 / 0.95 / 0.97 | 2.27 / 1.31 / 3.20 / 1.63 / 4.21 |
| Desert | 0.62 | **3.69** | 0.54 | **2.83** |
| River / Frozen River | 2.85 / 0.60 | 1.18 / 0.66 | 2.92 / 0.57 | 1.32 / 0.77 |
| Volcanic / Mushroom / Glacier / Ice Spikes / Oasis | 0.54 / 0.19 / 0.16 / 0.09 / 0.05 | 0.18 / 0.61 / 0.41 / 0.40 / 0.44 | 0.50 / 0.19 / 0.17 / 0.10 / 0.05 | 0.18 / 0.46 / 0.50 / 0.84 / 0.35 |

Two changes are intentional and visible in the table: **Desert** moved from a
sub-1 % curiosity to a real warm-dry region (×5.9 / ×5.2), and the cold biomes
(Snowy Taiga/Tundra) and Moor grew while the generic `Forest`/`Mountains` labels
shrank because biome identity is now decided by continuous climate plus relief
(Phase D) rather than a height threshold. Every ordinary biome stays above 1 %;
every intentionally rare biome stays inside 0.05–1.0 %.

---

## 4. Target-range verdicts

`python tests/worldgen_analyzer.py targets` turns §4 of the Phase A baseline into an
executable gate. The shipped document
([`tests/fixtures/worldgen-v4-targets.json`](../tests/fixtures/worldgen-v4-targets.json),
schema 2) now keeps three things apart that earlier drafts conflated:

| Concept | Field | Meaning |
| --- | --- | --- |
| Original objective | `original` (on every documented change) | The bar agreed in §4 of the Phase A baseline. Kept verbatim, never rewritten. |
| Measured at closure | `measured_at_closure` | The value this report quotes, frozen per bucket next to the bar. |
| Temporary non-regression band | `min` / `max` | What the gate enforces today, so a later candidate cannot drift further. |

The two roles of the document do not share a verdict rule:

- **`role: target`** (10 of the 12 documented changes). A measurement inside
  `original` passes as `PASS_ORIGINAL_TARGET`, so **moving back towards the agreed
  objective can never fail the gate**. Outside `original` but inside the accepted
  band it passes as `PASS_DOCUMENTED_DEVIATION`. Outside both it fails. The band
  must also *touch* `original` (closed intervals): a band with a gap in between
  would reject the intermediate improvement that closes it, so the gate reports
  that as a document error instead of silently widening the band. `ocean_share`
  was the one case with such a gap (14–26 % against a 28–45 % objective); it is
  now 14–28 %.
- **`role: regression_guard`** (2 boundary-censored regional patch-area metrics ×
  2 cohorts). These metrics cannot express the §4 objective at all, so they never
  return `PASS_ORIGINAL_TARGET`, not even when the number happens to reach the bar:
  the gate reports `PASS_NON_REGRESSION` against their one-sided guard (`≥ 32 b²`,
  `≥ 1,000 b²`) or a failure below it. The original bar stays in the document for
  the record, and the requirement itself stays open in the closure audit (4.4)
  until the uncensored metric of **WG-J4** exists.

The gate evaluates the **reference population only**: the 32 windows of
`PROTOCOL_WINDOWS` (5 fixed + 3 held-out seeds), with every aggregate recomputed
from those windows rather than read from the submitted summary. Extra windows are
still accepted and still structurally validated, but they are counted on their own
line of the report and never enter a verdict — a favourable extra window cannot
mask a regression of the historical ones, and an unfavourable one cannot fake a
failure.

Current state of the committed reference summary (generator 11):

- **36 required targets → 71 bucket evaluations, all `PASS_ORIGINAL_TARGET`.**
- **12 documented changes → 23 evaluations:** 3 `PASS_ORIGINAL_TARGET`,
  16 `PASS_DOCUMENTED_DEVIATION`, 4 `PASS_NON_REGRESSION`, 0 failed.
- **10 relaxed thresholds were approved by the maintainer on `2026-12-16`** (4.2);
  each keeps its original bar and measured value. At that point the gate still reported
  `Closure contract: NOT satisfied`, for the four deferrals that were then unapproved and
  the four visual-rubric requirements that still needed a human verdict — not for the
  thresholds. Both are decided now (§6.2, §10.5), so the line reads `satisfied`
  (§10.2). The numeric gate passing never was an approval, and an approval never
  rewrites a measurement.
- The v3 reference fixture does **not** pass this gate: it predates the Phase E/J
  aggregates, so the gate refuses it (`exit 2`, incomplete summary) instead of
  pretending the historical baseline met the v4 agreement.

### 4.1 Met as written (original §4 bar)

| Target | v4 fixed | v4 held-out |
| --- | ---: | ---: |
| Macro 4-neighbour edge rate ≤ 32 % | 30.9 % | 31.3 % |
| Regional components ≤ 180/km² | 101.1 | 132.1 |
| Effective biomes 5–10 per 2 km (regional fixed, land-dominated windows) | 8.53 (2 win) | held-out is a documented change, 4.2 |
| Land height p50 76–92 | 80 | 80 |
| Chain p50 ≥ 400 / p90 ≥ 1,200 / max ≥ 2,500 blocks | 698 / 1,436 / 2,988 | 735 / 1,491 / 2,578 |
| Chains reaching ocean or connected lake ≥ 65 % | 93.6 % | 95.0 % |
| Active flow-cap saturation ≤ 5 % | 0.13 % | 0.07 % |
| Canopy coverage 18–32 % | 19.27 % | 19.46 % |
| Ordinary biomes ≥ 1 % (20 biomes × 2 cohorts) | all pass | all pass |
| Intentionally rare biomes 0.05–1.0 % (6 biomes × 2 cohorts) | all pass | all pass |

### 4.2 Relaxed thresholds — approved on 2026-12-16

Each row keeps the original §4 bar, the value measured at closure and the band the
gate enforces. The ten relaxations are **approved by the maintainer on `2026-12-16`**,
with the scope (keep the v4 band for generator 11) and the reference recorded on each
`documented_changes` entry and audited as `approved_deviation`; §10.1 carries the
decision sheet. The approvals do not restore the original objective, and the follow-up
that would close each one is unchanged.

| Id | Original bar | At closure (fixed / held-out) | Band | Why it moved |
| --- | --- | --- | --- | --- |
| `land_ocean_share` / `ocean_share` | 55–72 % land / 28–45 % ocean | 76.3 / 79.6 % land, 20.8 / 16.9 % ocean | 72–82 % / 14–28 % | v4 consolidated basins (largest sea 12–40 km² vs 3–4 km²) without re-balancing the total; raising the ocean share re-seeds every documented anchor (**WG-J2**). The band touches the 28 % objective, so an intermediate improvement is not rejected |
| `macro_components_per_km2` | ≤ 25 | 25.94 / 25.44 | ≤ 27 | +3.8 % on the fixed cohort (v3 75.70). Consistently with the review, this is **no longer presented as a required target** |
| `macro_single_sample_speck` | ≤ 30 % | 53.0 / 54.1 % | ≤ 56 % | Remaining specks are the dithered edge of continuous biome-affinity fields; removing them needs label hysteresis, i.e. a voxel-affecting change (**WG-J3**) |
| `regional_effective_biomes` (held-out) | 5–10 | 10.30 | 4–12 | 0.30 above the bar, from 16.37 in v3 |
| `land_height_p95` | 125–150 | 122 / 123 | 115–130 | 2.4 % low; the tail carries the drama (p99 161 / 166, max 200 / 201) |
| `land_above_160` | 1.5–5.0 % | 1.09 / 1.31 % | 0.8–5.0 | ×3.8 / ×4.1 vs v3; reaching 1.5 % needs an uplift/erosion shift that re-seeds every anchor |
| `local_slope_p95` | 1.5–3.5 b/b | **1.5** / 1.0 | 1.0–3.5 | The fixed cohort is back on the original bar; Phase C's erosion smoothed pedestrian relief, and escarpments live in the regional windows |
| `cave_air_volume` | 12–18 % | 18.29 / **17.58** % | 10–19 | Phase I's galleries raised connected volume on purpose (largest component 198,045 vs 95,451 positions); the held-out cohort is back on the bar |
| `desert_share` | 3–8 % | **3.69** / 2.83 % | 2.5–8.0 | Held-out 0.17 pp low; ×5.9 / ×5.2 vs v3 |

### 4.3 Metric redefinitions (no threshold relaxation requested)

Two §4 requirements are counted in a population whose metric cannot express them,
so the original bar is kept verbatim and only a non-regression guard is enforced
(`role: regression_guard`). Those entries report `PASS_NON_REGRESSION` or a failure
— never `PASS_ORIGINAL_TARGET`, because a censored value that reaches the bar is not
evidence about the uncensored population. The guards are one-sided on purpose: they
reject a *shrinkage* of the censored medians and no longer reject an improvement for
leaving a band built around today's numbers. The audit of 4.4 counts them
`methodology_unresolved`, and the closure contract stays unsatisfied until the
uncensored metric of **WG-J4** exists.

| Id | Original bar | At closure | Guard band | What the metric actually measures |
| --- | --- | --- | --- | --- |
| `regional_patch_area_p50` | ≥ 1,000 b² | 96 / 128 b² | ≥ 32 b² | Boundary-censored interior areas: with 1–3 km fields most field interiors are censored, so the median describes the slivers between fields |
| `regional_patch_area_p90` | ≥ 15,000 b² | 4,032 / 1,792 b² | ≥ 1,000 b² | Same censoring; largest single fields reach 98k–408k b², so this is not a "small regions" statement |

### 4.4 Phase A §4 contract audit

Every numeric requirement of §4 is traced by `contract_audit` to exactly one status,
and the gate rejects a document that leaves an entry untraced. The committed
document carries **32 requirements**:

| Status | Count | Meaning |
| --- | ---: | --- |
| `required` | 12 | Gated automatically against the original bar |
| `approved_deviation` | 10 | Threshold relaxed at closure and approved by the maintainer on `2026-12-16` (4.2, §10.1) |
| `methodology_unresolved` | 2 | Objective documented, **not demonstrable** with the current metric (4.3, **WG-J4**) |
| `external_validation` | 1 | Proven by another named test, not by this protocol |
| `not_measured` | 3 | No measurement exists yet; follow-up recorded |
| `visual_rubric` | 4 | Qualitative, judged by the Phase A §5.1 rubric |

The two §4 requirements that earlier drafts silently dropped are back:

- **R17 lowland median slope ≤ 0.5 b/b** → `not_measured`, follow-up **WG-J9**: the
  analyzer only reports an all-land `slope_max_delta` distribution. A "plains"
  value needs a per-biome slope population (or a lowland selection rule) before it
  can be quoted; land-dominated windows are **not** a proxy for plains.
- **R24 100 % rasterized local link connectivity** → `external_validation`, test
  `TerrainGeneration::testReachConnectivity`. The v4 protocol tests **0** rasterized
  links in every group (v3 tested 30), so `0 connected / 0 tested` would be a false
  100 %; the block-level reach trace is what actually proves connectivity. Restoring
  a rasterized measurement needs river-anchored supplementary windows (**WG-J5**).
- R3/R4 (basins ≥ 1.5 km, continents ≥ 2 km) → `not_measured`, follow-up **WG-J8**:
  only component *area* is emitted, not extent.

`Closure contract: NOT satisfied` therefore reflected the gaps that were open, and
nothing else: 2 requirements whose objective cannot be demonstrated by the metric that
guards them (a passing guard is not a proof — **WG-J4**), 3 unmeasured requirements and
1 externally validated requirement — the six carry a tracked deferral, approved on
`2026-12-16` — plus 4 requirements reserved to the human visual rubric, which now carry
the maintainer's official verdict (§6.2). The ten relaxed thresholds are recorded as
approved and never appeared in that list. With those decisions recorded, and with the one
technical condition met (§6.4.1), the line reads `satisfied`; the gate still prints the
unresolved ids beside the verdict (`R9_PATCH_AREA_P50`, `R10_PATCH_AREA_P90`), so a passing
numeric gate can never be read as closure.

### 4.5 Calibration fixes made in this PR

Phase J intentionally changes **evidence tooling only**; no voxel output moved, so
`kGeneratorVersion` stays 11.

1. **Strict A/B memory gate covered only generator 4.** `WORKER_CACHE_COMPONENTS_BY_VERSION`
   knew a single entry, so from generator 5 on the `sum(caches) == total` check was
   silently skipped. It now covers 4–11 and has `geology_cache_per_worker` (Phase F)
   in the composition from version 8; a missing geology component is a strict
   failure. New test: `test_pj01_v11_worker_cache_composition`.
2. **The §4 agreement was documentation only.** The analyzer gained a `targets`
   subcommand with three metric kinds (`aggregate`, `biome_coverage`, `window_median`
   with a regime filter), fail-closed validation (exit 2 on malformed input, exit 1
   on drift) and a markdown report. New CTest: `WorldgenTargets`,
   `WorldgenV4TargetReport`, `WorldgenV3ToV4AB`.
3. **"Reaching the ocean or a major lake" was not measurable.** `chain_reaching_ocean_or_connected_lake_pct`
   was already emitted by Phase E per window; the aggregator now exposes
   `chain_ocean_or_lake_pct_median`, which is the metric §4 actually specifies.
4. **Contact sheets ignored the v4 layers.** `pack-sheet` now packs geology, surface
   materials and features maps when present (and grows the grid instead of
   overwriting the metrics panel), so a review sheet shows the whole model.
5. **The Phase A in-engine gallery was anchored on the v3 world.** After Phases B–I
   several anchors sat over open ocean or inside raised terrain (`s4217_volcanic_highland`
   anchored over Ocean, `s1337_river_steps` over open sea, two geology views inside
   solid voxels). The gallery is re-anchored on coordinates verified on generator 11
   by the phase that owns each landform (`tests/test_visual_regression.cpp`), and the
   two geology cameras were lifted above the final terrain top.

Review hardening applied on top of the first closure pass:

6. **The gate now validates the summary before trusting it.** It reuses
   `_validate_summary` (structure, completeness, biome sums, aggregate/window
   agreement), then checks the frozen protocol: all 32 windows present with matching
   identity, geometry, group and chunk-audit configuration, plus the fixed and
   held-out seed sets. A dropped window, a moved centre, a changed step or a
   shortened seed list is `exit 2`, never a silent pass. A future generator with a
   compatible protocol and extra windows/seeds is still accepted and reported.
11. **Biome coverage validates every value and keeps a zero.** Non-numeric, boolean,
   `null`, NaN/Inf, out-of-[0, 100] or sample-inconsistent coverage is a structural
   error, and a window where the biome is absent contributes `0.0` instead of being
   dropped from the population. Every targeted biome happens to be present in all 8
   macro windows today, so no measured value moved — the semantics are what changed.
10. **Objective, closure value and tolerance are separated** (4.0–4.3), the
   `macro_components_per_km2` relaxation was reclassified as a documented change, and
   the §4 audit (4.4) makes every requirement traceable. The two patch-area
   requirements are audited `methodology_unresolved`, so a satisfied guard never
   reads as a demonstrated objective.
9. **Contact-sheet geometry is a tested function.** `contact_sheet_layout` owns the
   packing of 1–12 layers, refuses to place the metrics panel over a map and clips
   the panel text to its own cell. New CTest: `WorldgenContactSheet`.

Second review hardening pass on the `targets` gate (same PR, tooling only):

12. **The gate population is the historical protocol.** §4 verdicts are computed on
    the 32 `PROTOCOL_WINDOWS` windows only, with the aggregates recomputed from
    those windows instead of read from the submitted summary. Extra windows stay
    legal and stay structurally validated, but the report counts them on their own
    line (`32 submitted, 32 in the gate population`), so neither a favourable nor
    an unfavourable extension can move a verdict. The caller's summary is never
    mutated.
13. **A `regression_guard` can no longer claim the objective** (4.3). It returns
    `PASS_NON_REGRESSION` or a failure, never `PASS_ORIGINAL_TARGET`, and its band is
    one-sided (`≥ 32 b²`, `≥ 1,000 b²`) instead of the old 32–160 / 1,000–5,000 window
    that rejected intermediate improvements.
14. **A documented band must touch `original`.** For `role: target` entries the gate
    rejects a band that leaves a gap between itself and the objective (the shape
    `ocean_share` had: 14–26 % against 28–45 %), so an improvement cannot be
    rejected for stepping into the hole. Guards are exempt; the whole
    `documented_changes` section was audited and `ocean_share` was the only case.
15. **Malformed JSON is a diagnosis, not a traceback.** `kind`/`role`/`status` are
    type-checked before set membership, every numeric conversion goes through
    `_is_finite_num` (bools and overflowing integers included) and echoed values are
    truncated, so a `10**400` bound prints a bounded message instead of 400 digits.
16. **A satisfied guard cannot close a requirement.** The audit of 4.4 gained the
    `methodology_unresolved` status (follow-up id + missing measurement mandatory);
    it makes `Closure contract` unsatisfied until a disposition is recorded,
    while leaving the numeric gate independent. The two patch-area requirements are the only users.

None of this moved a measured value: the gate still reports 71/71 required and
23/23 documented evaluations, the three §4.2 values that sit back on the original bar
still report `PASS_ORIGINAL_TARGET`, and no threshold was silently widened.

---

## 5. Outliers and regime investigation

The protocol mixes three window scales. v4 changed *what* a fixed coordinate shows,
so per-window inspection — not only group medians — is part of the evidence.

### 5.1 The same 2 km window, v3 → v4 (land %)

| Window | v3 land | v4 land | Consequence |
| --- | ---: | ---: | --- |
| `regional_s1337_origin` | 79.1 | 19.1 | now a coastline through the window (see the contact sheet) |
| `regional_s42_origin` | 84.9 | 100.0 | inland forest/taiga interior |
| `regional_s4217_origin` | 74.8 | 23.6 | ocean basin + shore |
| `regional_s863251_origin` | 65.0 | 6.6 | open basin |
| `regional_s9001_origin` | 75.1 | 100.0 | inland |
| `regional_s-54321_origin` | 83.1 | 100.0 | inland |
| `regional_s202607_origin` (held-out) | 66.8 | 92.4 | inland |
| `regional_s733199_origin` (held-out) | 79.5 | 65.3 | mixed |
| `local_s1337_river_steps` | 100.0 | 0.0 | the v3 river valley is now open ocean |
| `local_s1337_river_lake` | 100.0 | 41.1 | shoreline moved |
| `local_s1337_river_mouth` | 100.0 | 100.0 | still land |
| `local_s42_origin` | 100.0 | 100.0 | unchanged regime |

This is why several §4 bands are evaluated on **land-dominated windows**
(`window_median` + `where: land_pct ≥ 50`): an ocean window reports 1–3 biomes by
definition. It is also why the legacy local "river" anchors no longer carry river
evidence; rivers are evidenced by the exact reach traces in `test_terrain`
(33 reaches / 5 mouths / 100 % continuity), the E review's 13/13 raster paths on
1,024² windows, and the hydrology gallery.

### 5.2 Patch-size statistics are boundary-censored

`terrestrial_interior_area_blocks2` excludes components that touch the window
border. With 1–3 km fields inside a 2 km window, most field interiors are censored,
so the surviving population is dominated by the slivers between fields: `p50` is
128 b² while `mean` is 2,000–3,700 b² and the largest uncensored components reach
98k–408k b². The metric is still gated (its accepted bands are in §4.2) but a
future revision should report an **area-weighted, uncensored** distribution
(**WG-J4**) — the p50/p90 of a censored population is not an area statement.

### 5.3 Cohort medians, not per-seed guarantees

The gate's verdicts are **cohort medians over the frozen protocol**, not statements
about every seed and every window. Concretely: `macro_fixed` is the median of 5
macro windows, `macro_held_out` of 3, `regional_fixed` of 5 regional windows of
which only 2 are land-dominated, and `regional_held_out` of 3 land-dominated
windows. A median can sit inside a band while an individual member does not, and
this section records that rather than claiming uniform conformance.

Macro geography per seed (every value from the committed reference summary):

| Seed | Cohort | Land % | Ocean % | Components/km² |
| --- | --- | ---: | ---: | ---: |
| `1337` | fixed | 78.20 | 17.97 | 25.96 |
| `42` | fixed | **68.04** | **26.11** | **26.72** |
| `4217` | fixed | 76.34 | 20.80 | 24.91 |
| `863251` | fixed | 73.82 | 20.94 | 24.66 |
| `9001` | fixed | 80.45 | 16.97 | 25.94 |
| `202607` | held-out | 78.37 | 18.09 | 25.19 |
| `733199` | held-out | 79.59 | 16.89 | 25.44 |
| `-54321` | held-out | 80.73 | 15.94 | 25.91 |
| `1337 @ (-12288, -12288)` | fixed extra | 79.22 | 14.76 | 26.12 |

- **Fixed cohort median:** 76.34 % land (inside the accepted 72–82 % band, outside
  the original 55–72 % objective).
- **Held-out cohort median:** 79.59 % land (same verdict).
- **Seed `42` is the one individual outlier**: 68.04 % land / 26.11 % ocean is below
  the accepted 72–82 % band and above its 14–28 % ocean counterpart. Note what that
  means for the objective: `42` is the seed **closest to the original §4 bar**
  (55–72 % land), because the relaxation moved the band *up*, not down. It also
  carries the highest macro component count (26.72/km², band ≤ 27). It is not
  dropped, and it is the seed a WG-J2 ocean re-balance would move most.
- No other seed leaves the accepted bands.

Effective biome count on land-dominated regional windows:

| Window | Cohort | Land % | Effective biomes |
| --- | --- | ---: | ---: |
| `regional_s42_origin` | fixed | 100.0 | 10.07 |
| `regional_s9001_origin` | fixed | 99.95 | 6.98 |
| `regional_s-54321_origin` | held-out | 100.0 | 7.70 |
| `regional_s733199_origin` | held-out | 65.31 | 10.30 |
| `regional_s202607_origin` | held-out | 92.43 | **13.11** |
| `regional_s1337_river_mouth` | fixed extra | 93.70 | 12.34 |

- **`regional_fixed` median:** 8.53 (5–10, i.e. `PASS_ORIGINAL_TARGET`).
- **`regional_held_out` median:** 10.30 (documented change, band 4–12).
- **`regional_s202607_origin` (13.11) is the one window outside its band** (held-out
  max 12) and above the original 5–10 ceiling. It is a *diversity* overshoot in an
  inland window, not a fragmentation regression: its patch p90 is 3,008 b² (guard ≥ 1,000 b²) and its land share is 92.4 %. It is kept as measured; WG-J4's
  uncensored area metric is what would say whether 13 biomes in 2 km is good or bad.

Both cohorts are reported separately everywhere in this document, and the gate
prints the number of windows behind each `window_median` value so a thin population
(2 windows) is visible instead of implied. Nothing is removed from the protocol to
make a band fit.

### 5.4 Rasterized link connectivity is no longer exercised by the protocol

With 320-block drainage cells and a 24-block junction inset, a 256-block local
window rarely contains both endpoints of a link, so `raster_links_tested` is 0 in
every group (v3 tested 30 links). **`0 connected / 0 tested` is not 100 %**, and the
target document says so: R24 is audited as `external_validation`, not as a measured
pass. Connectivity is instead proven by executed checks: `TerrainGeneration` traces
every reach of ten source paths across 141² neighbourhoods (33 reaches, 5 mouths,
28 unique links, 8 basin arrivals, 100 % continuity), and `test_terrain` also
asserts vertical-waterfall continuity and rejects isolated pockets. Follow-up
**WG-J5**: enlarge the protocol's local windows (or add a dedicated, river-anchored
connectivity window) at the next schema revision, keeping the historical 28 windows
untouched.

---

## 6. Visual review

### 6.1 Evidence provenance

The galleries were captured while five generation versions landed, so this section
separates **what was recaptured on version 11** from **historical captures kept for
the record**. The provenance audit found that of the 45 views the earlier draft of
this section counted, only 14 had a version-11 artifact behind them (`baseline` 8,
`underground` 6): `vegetation` carried a manifest stamped **9** and `landmarks` one
stamped **10**, and `hydrology`, `ecology` and `geology` had no manifest at all. The
whole set was therefore recaptured on the validated revision, one process per series,
each manifest written by the capture binary itself.

**Recaptured on generator 11** — [directory](images/worldgen-v4-v11/):

| Series | Views | Manifest `generator_version` | Failures | In solid voxel | Occupancy verified |
| --- | ---: | ---: | ---: | ---: | ---: |
| baseline | 8 | 11 | 0 | 0 | 8/8 |
| hydrology | 12 | 11 | 0 | 0 | 12/12 |
| vegetation | 6 | 11 | 0 | 0 | 6/6 |
| ecology | 5 | 11 | 0 | 0 | 5/5 |
| geology | 4 | 11 | 0 | 0 | 4/4 |
| landmarks | 4 | 11 | 0 | 0 | 4/4 |
| underground | 6 | 11 | 0 | 0 | 6/6 (all below terrain) |
| **Total** | **45** | — | **0** | **0** | **45/45** |

Each `views_manifest.json` records, per view, the seed, the requested and actual eye,
the camera voxel, the occupancy check, the medium, yaw/pitch, day time, radius, the
surface biome and the GPU frame time;
[`capture_provenance.json`](images/worldgen-v4-v11/capture_provenance.json) adds the
revision SHA, the tree SHA, the build, OS, CPU, GPU and driver, and the SHA-256 of
every manifest. Review sheet:
[v11 recapture sheet](images/worldgen-v4-v11/v11_recapture_sheet.png) (45 tiles).

**Exploration samples (ordinary landscapes)** — added in PR #373 because the
recapture above, like the phase galleries, is built from hand-picked anchor points and
therefore says little about ordinary terrain. `--worldgen-exploration` captures four
**deterministic spatial samples** per seed, derived from the seed alone and fixed before
any capture: W0 `(0, 0)` — the geographic origin of the coordinate system, which is
where generation starts, **not** necessarily a spawn point — yaw 0; W1 `(+512, 0)` yaw
90; W2 `(0, +1024)` yaw 180; W3 `(-1088, -1088)` yaw 0. The seeds are the four Epic #338
seeds the phase galleries never used: **4217, 863251 and 9001 (fixed)** and **733199
(held-out)**. The camera is requested at `y = 0` in **adaptive** mode, which lifts it to
the sampled surface **+ 8 blocks** — a raised vantage point chosen so the camera is not
buried in terrain, *not* a standing eye height — with a −8° pitch.
[Directory](images/worldgen-v4-v11/exploration/) ·
[provenance](images/worldgen-v4-v11/exploration/capture_provenance.json) ·
[review sheet](images/worldgen-v4-v11/exploration/exploration_sheet.png).

| Result | Count | Detail |
| --- | ---: | --- |
| Captured | 15/16 | seeds 4217, 863251, 9001, 733199; manifest `generator_version` 11, `camera_mode` adaptive |
| Refused | 1 | `s863251_transect_sw1536`: camera inside a solid voxel at `(-1088, 78, -1088)` (a tree at the requested height). Kept as a recorded failure, not silently moved. |
| Camera in water | 7 of 15 | `camera_medium = water` on 4217 W0/W1/W3, 863251 W0/W1/W2 and 733199 W0 — the same seven anchors whose `anchor_biome` is `Ocean`; the other 8 are `air` |
| Biomes at the anchors | — | 7 of 16 anchors are `Ocean`, the rest Forest / Redwood Forest / Desert / Badlands / Jungle / Oasis |

What these samples show, and what they do not:

- **Observation:** at this height the contour terracing of §6.3 is far more visible than
  in the elevated vistas. `s4217_spawn_origin` shows large regular staircases across a
  sand flat with shallow pools behind. This is the strongest argument so far that WG-J1
  is a real polish item.
- **Observation:** the seven anchors whose camera voxel is water are exactly the seven
  `Ocean` anchors (4217 W0/W1/W3, 863251 W0/W1/W2, 733199 W0). They are **wet-anchor
  observations**, not land observations, and must not be read as "what a player sees
  walking here". Some of those frames still show dry terrain (the camera sits at the top
  of a water voxel next to a flat), so read the manifest's `camera_medium` before
  concluding anything about the surface.
- **Observation:** the unmodified rule lands in vegetation once (the refused view) — a
  fair sign that a surface-relative camera needs an occupancy doctrine before it is used
  at scale.
- **Not proven:** traversability, and **not** continuity. Each sample is an independent
  scene: the harness rebuilds the world around each waypoint, so a sequence of these
  frames is not a walk, a flight or a transect. The three official flythrough routes
  remain unexecuted (§6.5, blocking for closure). The earlier draft's phrase
  "no cliff-locked spawn" was justified by camera occupancy only, which proves nothing
  about walking; it is withdrawn in §6.2.
- These captures do **not** replace the 45 anchor views; the two sets answer different
  questions and both are kept.

**Historical captures, unchanged** — they support the phase narratives and are not
evidence about version 11:

| Gallery | Views | Version at capture | Note |
| --- | ---: | ---: | --- |
| [hydrology](images/worldgen-v4-hydrology/) | 12 (+ review pairs) | 6–7 | no manifest |
| [vegetation](images/worldgen-v4-vegetation/) | 6 | **9** | manifest says 9 |
| [ecology](images/worldgen-v4-ecology/) | 5 (+10 variants) | 6 | no manifest |
| [geology](images/worldgen-v4-geology/) | 4 (+4 `_v7` twins, 4 atlases) | 7–8 | no manifest |
| [landmarks](images/worldgen-v4-landmarks/) | 4 | **10** | manifest says 10 |
| [baseline sheet](images/worldgen-v4-final/baseline_gallery_v4.png) | 8 | 11 | sheet only, no per-view PNG |
| [underground](images/worldgen-v4-underground/) | 6 | 11 | manifest says 11 |

The v3 → v4 comparison galleries stay labelled by landscape type, not presented as
pixel-to-pixel diffs: several cameras moved between versions (§4.5), and the terrain
these cameras look at changed with the generator.

CPU atlases for the record: [macro 268 km²](images/worldgen-v4-final/macro_s1337_origin.png),
[regional coast](images/worldgen-v4-final/regional_s1337_coast.png).

### 6.2 Rubric (Phase A §5.1, 1–5) — human evaluation of 2026-12-16

> **Status: official human evaluation.** The maintainer reviewed the version-11
> captures and the running world in game on 2026-12-16 and scored the six axes below.
> The result closes the aesthetic bar of Phase A §5.1 (**mean 4.17/5, minimum 4/5**)
> and the four `visual_rubric` requirements of §4.4 are recorded as approved. The
> known finishing defects of §6.3 are accepted; this is **not** presented as an
> exhaustive check of every possible disqualifying case.

**Official human scores (maintainer, 2026-12-16)**

| Axis | Score |
| --- | ---: |
| 1 · Silhouettes and horizons | **4.5** |
| 2 · Regional identity and transitions | **4.0** |
| 3 · Mountains, valleys and cliffs | **4.5** |
| 4 · Hydrology and coasts | **4.0** |
| 5 · Flora, geology and surfaces | **4.0** |
| 6 · Exploration and wonder | **4.0** |
| **Mean** | **4.17 / 5** |
| **Minimum** | **4.0 / 5** |

The maintainer also ran the world directly in game and considers the overall result
satisfactory (decision G1–G4, §10.5). The in-game run is what turns the galleries
into a functional acceptance of the world; it is not a scripted protocol, so no
measurement is derived from it (§6.5).

**Agent self-assessment, kept as a historical record only** — the scores below were
the proposal that preceded the human review, and they are no longer a status of this
dossier:

| Axis | Score | Evidence for the score |
| --- | ---: | --- |
| 1 · Macro silhouette & horizon | **4** | Broad basins and long coastlines (regional coast sheet), distant glacier/volcanic ranges (`s1337_glacier_torrent`, `s42_volcanic_region`). Not 5: the fixed origins are polarised (100 % land or ≤ 25 % land), so few vistas show both a range and a coast. |
| 2 · Regional identity & transitions | **4** | One or two biome fields dominate a 2 km window (components 691 → 101/km², edge rate 17.6 % → 5.9 %), multi-minute regions. Not 5: transition bands are dithered (53 % single-sample patches) and read as speckle at close range. |
| 3 · Mountain, valley & cliff form | **3.5** | Connected ridges and plateaus (high-ground span 176 → 776 blocks on seed 1337), escarpments at regional scale (slope p95 1.25/1.38), several canyon-like river trenches. Penalised by **regular contour terracing** visible on grass and sand slopes (`s1337_rocky_coast`, `s42_badlands_cliff`) and by the absence of a dramatic exposed cliff face in the gallery. |
| 4 · Hydrology & coasts | **5** | Multi-order rivers widening downstream (`tributaries`, `meanders`), confluences, an estuary splitting around a bar with both arms at one stage (`s202607_estuary`), sealed lakes (`s42_regional_lake`), frozen channels, rocky coast, tarns. No floating, leaking or severed water observed in any view. |
| 5 · Flora, geology & surface | **3.5** | Composed stands with clearings, age/species variation and mangroves; coherent terracotta strata and five rock provinces. Penalised by **uniformly scattered rock/soil props** on snow and sand (they read as sprinkles) and by sharp snow↔volcanic/desert boundaries. |
| 6 · Exploration & wonder | **4** | Arches with continuous strata (`landmarks/arch_window`), basalt ridges, granite tors, giant lava chambers, cave lakes and ore veins; rare by construction (10.28 % of 4,096 regions carry a landmark). Not 5: the arch's banding reads slightly constructed and the underground evidence rests on six anchors. |

**Historical agent reading: mean 4.0, minimum 3.5.** It was the proposal, not the
verdict; the human scores above supersede it and are the ones recorded in the
contract. On the regenerated v11 evidence the agent observes no chunk/region seam, no
grid pattern and no generation-induced water leak in the 45 anchor views or the 15
exploration captures. Two claims that an earlier draft made stay **withdrawn as
unproven**: "no cliff-locked spawn" (camera occupancy is not traversability — nothing
here walks a player) and "no red-flag disqualifier" as a verdict. The artefacts to
watch — contour terracing, prop speckle, snow ↔ volcanic/desert transitions (§6.3) —
are **accepted as known finishing defects** (decision E1) and remain tracked in
[#375](https://github.com/gkehren/ft_vox/issues/375) for a v4.x polish pass.

**What the human review does not establish.** No one walked the three official
traversals of §6.5, no one scored every one of the 31 stale `VisualRegression` frames
against a specification, and the in-game session was not a scripted protocol. Those
limits are recorded as decisions G1–G4 and D7 (§10.5), not presented as evidence.

### 6.3 Artifacts worth fixing in a v4.x polish pass

1. Contour terracing on grass/sand slopes (large regular staircases).
2. Uniform speckle of exposed soil/rock/boulder props on snow and sand.
3. Bare-soil patches scattered across high summits.
4. Abrupt snow ↔ volcanic/desert boundaries (intentional in Phase D, but the most
   visible discontinuity in the gallery).

Whether any of these disqualifies the world is **not** decided here: they are the
candidates a v4.x polish pass would address (WG-J1,
[#375](https://github.com/gkehren/ft_vox/issues/375)), and the human reviewer rules on
whether one is a blocking defect. Item 1 is the one with the most visible evidence
(§6.1, `s4217_spawn_origin`); items 2–4 rest on the agent's reading of the galleries.

---

### 6.4 `VisualRegression` — 31 mismatches investigated, references regenerated

The suite failed on 31 of 35 scenes **before the references were regenerated** (the
resolution is in §6.4.1). This section is the investigation that failure was made of, and
it stays as the record of what the old references showed. The committed goldens were last
refreshed in
`6db6387` (2026-12-12 04:11), so they predate the v9, v10 and v11 generator bumps — but
also **two renderer commits** made the same day: `d7682d9` (water optics: the
transmitted-radiance alpha moves to a single-texel fetch; `composite.frag.glsl`
underwater path; `ssao`, `ssaoUpsample`, `godRays`; cross-chunk skylight in
`ChunkLighting.cpp`) and `07c6063` (light invalidation on chunk unload). A mismatch is
therefore **terrain change and/or a deliberate renderer fix**, and none of the 31 rows
can be called "terrain only" from the image alone. That limit is stated rather than
hidden; it is also why the classification stays preliminary.

**The original artefacts are published** in
[`docs/images/worldgen-v4-vr/`](images/worldgen-v4-vr/) (≈30 MB, no Vulkan machine
needed to read them):

- `scenes/<scene>/expected.png`, `actual.png`, `diff.png` — the full-resolution triplet
  of each failing scene, `expected.png` being byte-identical to the committed reference;
- `scenes/<scene>/metrics.txt` and `errors.txt` — the numbers the comparison used and
  **every error string the scene produced**;
- `sheets/sheet1.png` … `sheet4.png` — the four composite review sheets for a quick
  visual pass;
- `scenes.csv` — per scene: the observed mismatch, the unverified cause, the scene
  function, the invariant result, the approval state, the metrics and the SHA-256
  prefix of `expected.png` / `actual.png`;
- `README.md` — run mode, renderer provenance, reproduction and regeneration procedures.

| Item | Value |
| --- | --- |
| Mode | **smoke** — `FT_VOX_VISUAL_SMOKE=1` is what ctest sets; it multiplies `maxMeanAbsError` and `maxRmsError` by 5 and widens the hot-pixel ratio to 0.10. The 31 scenes fail **with those widened tolerances**. |
| Resolution | 640×360 (`VisualHarness` offscreen size) |
| Determinism | A rerun of the three investigated scenes reproduced `actual.png` and `diff.png` bit-identically (SHA-256 equal) and printed the same metrics |
| Failure kind | **All 31 fail on the reference comparison only**: each `errors.txt` holds a single `reference mismatch` line, so `invariant_errors = 0` for every scene. The scene invariants and the non-golden checks of the same run (`resize-check`, `item-rendering-checks`, `underwater-optics`, `underwater-exposure`, `water-surface-terms`, `godray-alignment`, `auto-exposure-*`) all pass. |

The previous taxonomy called 30 scenes `EXPECTED_TERRAIN_CHANGE`. That is withdrawn:
it named a **cause** the available evidence cannot establish. Cause, function,
invariants and approval are now four separate axes, and no scene carries a cause
stronger than "unverified".

| Axis | Result | Meaning |
| --- | --- | --- |
| Cause of the mismatch | `TERRAIN_OR_RENDERER_CHANGE_UNVERIFIED` — **31 / 31** | The reference predates two renderer commits, so neither terrain nor renderer can be excluded. `scenes.csv` records this token for every row, with a `cause_note` where a mechanism is plausible (the two underwater anchors, the `cave_basin` cavity). |
| Scene function | `PRESERVED` 2 · `PRESERVED_PROVISIONAL` 28 · `LOST` 1 (`cave_basin`) | Whether the frame still exercises what the scene exists to test. Only the three scenes re-run and inspected at full resolution this round carry a settled value (`underwater`, `underwater_deep`, `cave_basin`); the other 28 rest on a reading of the 640×360 sheets and stay `PRESERVED_PROVISIONAL` until someone inspects them the same way. `cave_basin` is `LOST`: an open cavity plus a fixed exposure of 6.0 saturates the frame. This axis is the state **at capture time**; both open scenes were re-anchored afterwards (§6.4.1). |
| Scene invariants | `PASS` 31 · `FAIL` 0 | Every `errors.txt` holds one `reference mismatch` line and nothing else: no functional invariant fired, and the non-golden checks of the run all pass. |
| Approval (at capture time) | `PENDING_APPROVAL` — **31 / 31** | This classification approves nothing. The maintainer then took decisions F1/F2 (§10.5); §6.4.1 records the regeneration and its result. |

`POTENTIAL_RENDERING_REGRESSION` is **not** claimed to be zero as a finding: no
rendering artefact is *visible* in the 31 frames, which is weaker than a clearance.
No scene is called a terrain change either, for the same reason.

**The three scenes that were open in the previous round**, now re-run and inspected at
full resolution:

| Scene | Finding (observation) | Function | Cause |
| --- | --- | --- | --- |
| `underwater` | Reference: a shallow, flooded forest with trees at the eye line. Actual: open deep water, the surface visible from below, seafloor in the bottom-left corner. The anchor column (`findDeepWaterColumn(gen, 40)`) no longer holds the shallow shelf the frame was built on, so the trees left the frame; the red-channel loss (mean R 86.7 → 38.1) follows from the longer water column and is consistent with the `d7682d9` optical-alpha change. | `PRESERVED` — surface from below still visible, but the flooded forest the frame was built on had left it; re-anchored on a vegetated shelf (§6.4.1). | `TERRAIN_OR_RENDERER_CHANGE_UNVERIFIED` (anchor geometry and water optics both changed) |
| `underwater_deep` | Open water over a sloping floor, caustics on the lit floor, surface above: the extinction-and-caustics function is still exercised. | `PRESERVED` | `TERRAIN_OR_RENDERER_CHANGE_UNVERIFIED` |
| `cave_basin` | The cavity at `(504.5, 36.5, 14.5)`, seed 863251, is now open to the sky. With the scene's fixed `post().exposure = 6.0`, any sky-lit surface saturates: 19.5 % of pixels exceed luma 252 and the frame mean rises from 41.7 to 158.2. The dark, enclosed basin the scene was built to test no longer exists at that position. | `LOST` at that anchor — re-anchored to a sealed flooded pocket before regeneration (§6.4.1). | `TERRAIN_OR_RENDERER_CHANGE_UNVERIFIED` (cavity geometry and the `ChunkLighting` skylight fix are both in the window) |

**An independent harness reproduced the same divergences (PR #380).** Rendering V2's
baseline PR rebuilt this harness from `a087248` and re-ran it: **31 of 35 scenes mismatch in
smoke mode and 34 in strict mode, and every `actual.png` is pixel-identical to the control
harness** it was compared against. Two conclusions follow, and one does not. The mismatch
predates PR #380 and is not introduced by it; the frames are deterministic across two
independent builds; but identical images do not tell us whether a reference is *acceptable* —
only that both harnesses see the same world. That is why the classification above stays
`TERRAIN_OR_RENDERER_CHANGE_UNVERIFIED` and why the references are regenerated rather than
declared correct.

**What this section does not say.** It does not clear the renderer, and it does not
certify a terrain change. Regenerating the references would **not** settle it either:
rendering the current revision and comparing it against a reference taken from the same
revision measures reproducibility, not causality. Separating terrain from shading needs a controlled experiment — old geometry
through new shaders, or a per-commit shader A/B on a fixed terrain fixture — which the
harness does not offer today. Until such a run exists, every row stays "terrain
change and/or renderer change". Nor did it accept any of the 31 scenes by itself: the
visual judgement behind each row is a reading of a 640×360 composite, so the maintainer
decided — re-anchor the two scenes that had lost their function and regenerate, rather
than bless the old frames (§6.4.1).

#### 6.4.1 Resolution — re-anchored, regenerated, green (2026-12-16)

The maintainer reviewed the published frames and took two decisions (§10.5): **F1**, the
affected scenes may be re-anchored, and **F2**, the stale references may then be
regenerated. Only the **test harness** was touched — `TerrainGenerator::kGeneratorVersion`
stays 11, and no shader, production renderer file, tolerance, invariant or scene
registration changed.

| Scene | Change (harness only) | Why |
| --- | --- | --- |
| `cave_basin` | New anchor `(-1654, 22, -1082)`, seed 863251: a sealed flooded pocket picked by a `WorldCollisionView` scan of the same cavern system. The fixture now **throws** when the anchor stops being swimmable air, loses its floor, opens its roof or loses its water. | The v2 anchor `(504.5, 36.5, 14.5)` is open to the sky since generator 11; with the scene's fixed `post().exposure = 6.0` the frame saturated (19.5 % of pixels above luma 252, mean 41.7 → 158.2) and showed no cave. |
| `underwater` | New anchor on a shallow vegetated shelf resolved by a new `findSeabedShelf()` (seed 4217, lane 40, `x = 2256`, seabed 9 blocks under the waterline). The fixture now **throws** when the anchor is no longer submerged air or when the surrounding kelp/seagrass disappears. | The old `findDeepWaterColumn(gen, 40)` column is deep open water under generator 11: the flooded forest had left the frame, which kept a near-uniform cyan band and a distant floor corner. |
| `underwater_deep` | None — its finder still resolves a column where the scene exercises per-pixel extinction, caustics and the surface from below. | The function is preserved at the anchor the finder resolves. |

The other 32 scenes keep their cameras. All 35 references were then regenerated in
**strict** mode on the validated revision plus these harness edits, committed in a
dedicated commit that contains nothing else:

| Check | Result |
| --- | --- |
| `ft_vox_visual_tests --strict --update-references` | 35 / 35 scenes rendered and written |
| `ft_vox_visual_tests --strict` against the new references | **35 / 35 within tolerance** — the references are reproduced bit for bit by the same revision |
| `ctest --test-dir build -C Release -R VisualRegression` (smoke mode, what CI runs) | **PASS** — 35 / 35 |
| Reference churn | 35 files of `tests/visual-references/` rewritten, nothing else in that directory |

**What the green suite proves, and what it does not.** It proves that every committed
reference is reproduced by this revision and that all 35 scenes still pass their functional
invariants (blue-shift and luma band for the underwater pair, fog and aperture bands, AA
edge metrics, auto-exposure meter bounds, and the non-golden checks of the same run). It
does **not** attribute the 31 historical divergences to terrain or to the two renderer
commits: the old frames stay published in
[`docs/images/worldgen-v4-vr/`](images/worldgen-v4-vr/) exactly as they were measured
against the references of `6db6387`, and separating terrain from shading would still need a
fixed-geometry shader A/B that the harness does not offer. Regeneration is a dated
re-baseline decision, not a measurement of causality — the honest reading is "the frames
are the accepted baseline of generator 11 on this renderer", not "the renderer is cleared".

The 45 anchor captures and the 15 exploration captures of §6.1 are a different evidence
set: approving them never approved the goldens, and regenerating the goldens does not
validate them.

### 6.5 Official flythrough protocol — `APPROVED_DEFERRAL` (2026-12-16, [#381](https://github.com/gkehren/ft_vox/issues/381))

Phase A §5.2 defines three routes that a continuous traversal must cover. They are
**not executed on this revision**, and no substitute is presented in their place: the 15
exploration captures of §6.1 are independent spatial samples rebuilt around each waypoint,
not a path. The distinction matters because continuity, bank sealing along a river and
ground-level traversability cannot be observed on isolated frames. The maintainer
**approved the deferral on `2026-12-16`** (scope: the routes are not executed, no
traversability claim is made; reference PR #373, issue #348; tracked as
[#381](https://github.com/gkehren/ft_vox/issues/381)), so the routes no longer block epic
closure — they stay a recorded, dated deferral that the follow-up issue has to close.

| Route | Seed | Waypoints | What it must show | Status |
| --- | --- | --- | --- | --- |
| 1 · Continental-to-highland transect | 1337 | `(-2750, 110, -7524)` → `(-1737, 160, -6598)` → `(4864, 260, 3840)` | continental coherence, coast → interior transition, horizon legibility, approach to the mountains | `NOT_EXECUTED` (`APPROVED_DEFERRAL`, #381) |
| 2 · Source-to-outlet river descent | 1337 | `(-1737, -6598)` → `(-2750, -7524)` (from `hydrology.drainage_graph_exact.longest_chain.waypoints`) | water continuity, confluences, banks, waterfalls, no leak or artificial break | `NOT_EXECUTED` (`APPROVED_DEFERRAL`, #381) |
| 2 · Source-to-outlet river descent | 202607 (held-out) | `(-7872, 1753)` → `(-10085, 3348)` | same, on a seed no tuning saw | `NOT_EXECUTED` (`APPROVED_DEFERRAL`, #381) |
| 3 · Ground-level forest and valley walk | 42 | `(0, surface + 2, 0)` → `(896, surface + 2, -1088)` → `(800, surface + 2, -1756)` | traversability, stand composition, clearings, slope legibility, ecological transitions | `NOT_EXECUTED` (`APPROVED_DEFERRAL`, #381) |

**Why it is not executed here.** The harness has no path mode: `--worldgen-*` rebuilds
the world around a single camera per scene, and the flight path of `--benchmark` is a
fixed scripted route that follows none of the three. Executing the protocol needs either
a new continuous-traversal mode (an engine feature, out of scope for a validation PR) or
a human at the controls recording the run. Neither was available for this revision.

**How the maintainer can execute it** (no new code required for route 2 and 3):

```bash
# Paths assume `cmake --build build --config Release`, which puts the binaries in
# build/Release (game) and build/tests/Release (tests); Windows appends .exe.

# Route 1 — transect, seed 1337, view 512, 1920x1080, default resource pack
./build/Release/ft_vox --seed 1337
# then fly to each waypoint in order (V toggles flight), keep 15-30 blocks above the
# surface between waypoints, and capture one frame per waypoint plus one per minute.

# Route 2 — export the ordered chain, then fly it. The analyzer writes
# <out-dir>/baseline_summary.json plus one <out-dir>/windows/<window_id>/report.json
# per window; the chain lives in the macro window of the seed.
python tests/worldgen_analyzer.py baseline --exe build/tests/Release/test_terrain --out-dir out/v4-final
python - <<'PY'
import json
path = 'out/v4-final/windows/macro_s1337_origin/report.json'
chain = json.load(open(path))['hydrology']['drainage_graph_exact']['longest_chain']
print(chain['length_blocks'], 'blocks,', chain['hops'], 'hops')
for wp in chain['waypoints']:
    print(wp['x'], wp['z'], 'level', wp['level'], 'flow', wp['flow'])
PY
# Fly the printed waypoints in order, 15-30 blocks above the water surface, and
# record the descent. For the held-out seed use macro_s202607_origin/report.json
# and `--seed 202607`.

# Route 3 — ground walk on seed 42
./build/Release/ft_vox --seed 42
# walk (no flight) from (0, surface+2, 0) through (896, surface+2, -1088) to
# (800, surface+2, -1756); capture a frame every ~15 s and keep the failures.
```

Capture at 1920×1080, view 512, default resource pack, day time fixed as in §6.1, and
record the frame coordinates with each image.

**In-game session versus formal routes — the distinction that matters.** The maintainer
ran the world directly in game on `2026-12-16` and accepted the result as the **functional
human validation** of the world (decisions G1–G4). That is the acceptance this dossier
records, and it is enough to close the epic. It is **not** the protocol above: nobody walked
the three routes in order with the documented waypoints, so this report does not claim that
route 1, 2 or 3 was executed, measured or is reproducible frame-for-frame. The formal
traversals remain `NOT_EXECUTED`, their deferral is approved, and
[#381](https://github.com/gkehren/ft_vox/issues/381) keeps them as an **optional**
reproducibility follow-up — not a closure condition and not a claim that they happened.

## 7. Performance and resources against the Phase A budgets

Two evidence states share this section and are labelled per subsection:

| Subsection | State | Why |
| --- | --- | --- |
| §7.1 CPU | `DEMONSTRATED` | `test_terrain --analyze-perf` re-run on `a087248`, three seeds, raw JSON committed under `docs/benchmarks/worldgen-v4-cpu/` |
| §7.2 In-game table | `HISTORICAL` | the Phase J `ft_vox --benchmark 15` campaign, kept as the v3 → v4 record |
| §7.2.1–§7.2.4 | `DEMONSTRATED` | twelve passes re-run on `a087248`, raw reports committed verbatim |

### 7.1 CPU (`test_terrain --analyze-perf`, 3 seeds, nearest-rank) — re-measured on `a087248`

Raw reports: [`docs/benchmarks/worldgen-v4-cpu/`](benchmarks/worldgen-v4-cpu/) (one JSON
report and one console capture per seed; commands, flags and environment in the README there).
The budgets are the Phase A ones, unchanged. Every value below is produced from those JSON
files by `tests/worldgen_benchmark_summary.py`, whose `--check` mode fails when a published
block no longer matches a raw report, so no number in this section is transcribed by hand.

**Median verdicts against the Phase A caps**

<!-- BEGIN GENERATED: cpu -->
| Case | v3 baseline | seed 1337 | seed 42 | seed 863251 | 3-seed median | Soft / hard | Median verdict | Scope |
| --- | --- | --- | --- | --- | --- | --- | --- | --- |
| Chunk micro cold p50 | 1.48 ms | 1.74 | 2.05 | 1.47 | 1.74 | 1.85 / 2.25 ms | `PASS` | contract |
| Chunk micro warm p50 | 1.40 ms | 1.65 | 1.99 | 1.45 | 1.65 | 1.75 / 2.10 ms | `PASS` | contract |
| Dispersed p95 (pass 1, empty cache) | 1.87 ms | 2.45 | 2.94 | 2.24 | 2.45 | 2.50 / 3.10 ms | `PASS` | contract |
| Dispersed p99 (pass 1, empty cache) | 2.26 ms | 2.93 | 3.39 | 2.63 | 2.93 | 3.00 / 3.75 ms | `PASS` | contract |
| Dispersed p95 (pass 2, reused cache) | — | 2.18 | 3.13 | 2.25 | 2.25 | 2.50 / 3.10 ms | `PASS` | reference |
| Dispersed p99 (pass 2, reused cache) | — | 2.52 | 3.61 | 2.87 | 2.87 | 3.00 / 3.75 ms | `PASS` | reference |
| Point `getBiomeAt` warm p50 | 3.5 µs | 4.4 | 4.4 | 4.4 | 4.4 | 6.0 / 10.0 µs | `PASS` | contract |
| Point `getBiomeAt` warm p95 | 4.2 µs | 5.8 | 5.9 | 5.2 | 5.8 | 8.0 / 15.0 µs | `PASS` | contract |
| Point `getBiomeAt` cold p95 | 58.7 µs | 50.8 | 52.9 | 46.1 | 50.8 | 90.0 / 150.0 µs | `PASS` | contract |
| Dense biome map zoom 1.0 p95 (cold) | 9.77 ms | 12.79 | 17.42 | 12.97 | 12.97 | 16.00 / 25.00 ms | `PASS` | contract |
| Dense biome map zoom 1.0 p95 (warm) | — | 10.21 | 12.20 | 11.16 | 11.16 | 16.00 / 25.00 ms | `PASS` | contract |
| Tiled biome map zoom 0.10 p95 (cold) | 710.8 ms | 1,053.5 | 1,070.6 | 1,043.8 | 1,053.5 | 950 / 1,250 ms | `SOFT_CAP_EXCEEDED` | contract |
| Tiled biome map zoom 0.10 p95 (warm) | 684.8 ms | 1,019.0 | 1,275.8 | 1,030.8 | 1,030.8 | 950 / 1,250 ms | `SOFT_CAP_EXCEEDED` | contract |
| Worldgen caches per worker | 52 KiB | 76.8 KiB | 76.8 KiB | 76.8 KiB | 76.8 KiB | 256 / 512 KiB | `PASS` | contract |
| Dedicated dense map scratch cap | 10.16 MiB | 10.16 MiB | 10.16 MiB | 10.16 MiB | 10.16 MiB | 14 / 16 MiB | `PASS` | contract |
| Analyzer process peak RSS | 15.56 MiB | 16.61 MiB | 16.66 MiB | 16.66 MiB | 16.66 MiB | — (informational) | `NOT_APPLICABLE` | reference |
| Map fallback pixels (all map cases, total) | 0 | 0 | 0 | 0 | 0 (sum) | must stay 0 | `PASS` | contract |
| Map dense tiles emitted (all map cases, total) | — | 34,640 | 34,640 | 34,640 | 34,640 | — (informational) | `NOT_APPLICABLE` | reference |
| Peak map scratch (max over map cases) | — | 2.58 MiB | 2.58 MiB | 2.58 MiB | 2.58 MiB | — (informational) | `NOT_APPLICABLE` | reference |
<!-- END GENERATED: cpu -->

`contract` rows are rows the Phase A table names. The two `reference` rows carry the same caps
but stay outside the Phase A contract verdict (**decided `2026-12-19`, issue #379**, §10.5):
the Phase A table (`docs/benchmarks/issue-339-worldgen-v3-baseline.md` §4) quotes
**1.87 / 2.26 ms** as its v3 baseline for `Chunk streaming dispersed p95 / p99`, which matches
`stream_chunk_dispersed_pass1_empty_cache` (`1.872 / 2.255 ms`) rather than
`pass2_reused_cache` (`1.843 / 2.143 ms`). Both passes remain visible below. The analyzer peak
RSS row has no Phase A budget and stays informational.

**Per-seed values above a cap** — a median can hide a single seed:

<!-- BEGIN GENERATED: cpu-exceedances -->
| Case | Seed | Value | Soft / hard | Flag | Scope |
| --- | --- | --- | --- | --- | --- |
| Chunk micro cold p50 | 42 | 2.05 | 1.85 / 2.25 ms | `SOFT_CAP_EXCEEDED` | contract |
| Chunk micro warm p50 | 42 | 1.99 | 1.75 / 2.10 ms | `SOFT_CAP_EXCEEDED` | contract |
| Dispersed p95 (pass 1, empty cache) | 42 | 2.94 | 2.50 / 3.10 ms | `SOFT_CAP_EXCEEDED` | contract |
| Dispersed p99 (pass 1, empty cache) | 42 | 3.39 | 3.00 / 3.75 ms | `SOFT_CAP_EXCEEDED` | contract |
| Dispersed p95 (pass 2, reused cache) | 42 | 3.13 | 2.50 / 3.10 ms | `HARD_CAP_EXCEEDED` | reference |
| Dispersed p99 (pass 2, reused cache) | 42 | 3.61 | 3.00 / 3.75 ms | `SOFT_CAP_EXCEEDED` | reference |
| Dense biome map zoom 1.0 p95 (cold) | 42 | 17.42 | 16.00 / 25.00 ms | `SOFT_CAP_EXCEEDED` | contract |
| Tiled biome map zoom 0.10 p95 (cold) | 1337 | 1,053.5 | 950 / 1,250 ms | `SOFT_CAP_EXCEEDED` | contract |
| Tiled biome map zoom 0.10 p95 (cold) | 42 | 1,070.6 | 950 / 1,250 ms | `SOFT_CAP_EXCEEDED` | contract |
| Tiled biome map zoom 0.10 p95 (cold) | 863251 | 1,043.8 | 950 / 1,250 ms | `SOFT_CAP_EXCEEDED` | contract |
| Tiled biome map zoom 0.10 p95 (warm) | 1337 | 1,019.0 | 950 / 1,250 ms | `SOFT_CAP_EXCEEDED` | contract |
| Tiled biome map zoom 0.10 p95 (warm) | 42 | 1,275.8 | 950 / 1,250 ms | `HARD_CAP_EXCEEDED` | contract |
| Tiled biome map zoom 0.10 p95 (warm) | 863251 | 1,030.8 | 950 / 1,250 ms | `SOFT_CAP_EXCEEDED` | contract |
<!-- END GENERATED: cpu-exceedances -->

Eleven of the thirteen crossings are *soft*; two are *hard*, both on seed `42`: the reused-cache
dispersed pass at 3.13 ms against a 3.10 ms hard cap, and the warm tiled map at 1,275.8 ms
against 1,250 ms. They are not the same kind of finding. The dispersed median (2.25 ms) stays inside
its soft cap, so one seed alone leaves the band. The tiled map **already fails on the median**
(1,030.8 ms warm / 1,053.5 ms cold against 950), so seed `42` is not an outlier there: it is the
worst observation of a case that misses its soft cap on all three seeds. Neither crossing is a
reason to change a threshold.

What this re-measurement establishes, and what it does not:

- **The Phase J CPU numbers are superseded.** They were produced before the validated revision
  and are no longer quoted as current anywhere in this report.
- **On the median, the generator meets its budgets.** Seed `42` is the slow seed on almost every
  case and seed `863251` the fastest on most of them; the three-seed median stays inside the soft
  cap everywhere except the tiled map.
- **Margins are uneven, and must be read per case.** On the median, chunk cold p50 sits 6.0 %
  below its soft cap and chunk warm p50 5.7 %; dispersed p95 2.0 % and p99 2.2 %; point warm p95
  27.5 % (5.8 µs against 8.0); point cold p95 43.6 % below its cap; the dense map 30.2 % below on
  the warm pass and 18.9 % below on the cold median. Any statement of the form "all CPU margins
  are thin" is wrong for the point-query and dense-map rows.
- **The run-to-run spread is a preliminary estimate, not an established band.** Seed `1337` was
  measured twice on this machine and its cold chunk p50 moved from 1.54 to 1.74 ms (about 13 %);
  "±10–15 %" is an observation from that small number of repetitions. A soft-cap margin smaller
  than that spread means "inside the budget on this run", not "comfortably inside it".
- **The tiled biome map is the one median that breaches a cap on `a087248`**: 1,053.5 / 1,030.8 ms against a
  950 ms soft cap (+10.9 % / +8.5 %), with seed `42` warm crossing the hard cap as a single
  observation. The cost is measured in the biome-map CPU path of the analyzer
  (`map_biome_256_zoom0.10`, a `256×256` map at zoom `0.10`). The completion conditions of the Phase A protocol are met: every map case reports
  `failed_calls = 0` **and** `region_stats.fallback_pixels_total = 0`, with 34,640 dense tiles emitted
  across the eight cases and a peak map scratch of 2.58 MiB against the 10.16 MiB retention cap. The
  map completes and no pixel falls back, so the overrun costs headroom and responsiveness, not
  correctness. Follow-up and decision: [#378](https://github.com/gkehren/ft_vox/issues/378) and §10, item 12.
  **Resolved in [#378](https://github.com/gkehren/ft_vox/issues/378)** (post-`a087248`, `kGeneratorVersion = 11` unchanged, bit-for-bit identical output): sparse 13-cell Manhattan diamond batched sampling (`TerrainGenerator::sampleSparseDiamondTile`) eliminates the ~93× dense-box oversampling at zoom `0.10`, bringing `map_biome_256_zoom0.10_tiled` p95 down to **127.2 / 129.5 / 126.3 ms** (cold) and **126.0 / 126.2 / 128.5 ms** (warm) across seeds `1337 / 42 / 863251` (all `PASS`, −86.6 % below the 950 ms soft cap, `fallback_pixels_total = 0`, `failed_calls = 0`, tiled peak scratch **133,760 B** vs 625,000 B; raw reports in `docs/benchmarks/worldgen-v4-cpu/perf_seed_*_issue378.json`).
- **Memory is unchanged and inside its caps**: 78,604 B of worldgen caches per worker (76.8 KiB
  against a 256 KiB soft / 512 KiB hard cap) and the 10,650,240 B dense map scratch (10.16 MiB
  against 14 / 16 MiB). The map cases also report their own `peak_scratch_bytes` (2.58 MiB worst
  case), which stays far below that retention cap.
- **Repeat campaign on `a087248` (issue [#379](https://github.com/gkehren/ft_vox/issues/379)):**
  five sequential runs built from detached `a087248` (`-DFT_VOX_GRAPHICS=OFF`, Release, MSVC
  19.52.37029.0, same Ryzen 7 9800X3D) are committed alongside the original reports. **Neither
  seed-42 hard crossing reproduced**:
  - `stream_chunk_dispersed_pass2_reused_cache` p95 (soft 2.50 / hard 3.10 ms): orig `3.13` →
    repeats `2.31 / 2.37 / 2.23` ms (all `PASS`).
  - `map_biome_256_zoom0.10_tiled_warm` p95 (soft 950 / hard 1,250 ms): orig `1,275.8` → repeats
    `898.7 / 917.7 / 911.8` ms (all `PASS`; cold repeats `921.8 / 881.8 / 905.1` ms, also all
    `PASS`; seeds 1337/863251 repeats are `864.9–886.7` / `859.7–865.5` ms).
  - `stream_chunk_dispersed_pass1_empty_cache` p95/p99, `pass2` p99, and `dense_cold` p95 all
    passed in all three seed-42 repeats.
  - Only `micro_chunk_warm` p50 reproduced as a small soft crossing on seed 42 (`1.80 / 1.76 /
    1.77` ms against the `1.75` ms soft cap, exact `1.7956 / 1.7585 / 1.7715`, +0.5 % to +2.6 %,
    well below the `2.10` ms hard cap); `micro_chunk_cold` p50 sat right on its `1.85` ms soft cap
    (`1.8493 / 1.8352 / 1.8605` ms). Conversely, `1337 repeat 1` hit `2.59` ms on
    `dispersed_pass2` p95 (vs orig `2.18` ms), illustrating run-to-run tail noise on both seeds.
  - The per-chunk stage profile explains the original seed-42 outlier: every stage in
    `perf_seed_42.json` was uniformly ~25–30 % slower (`total` `2.3565` ms/chunk vs
    `1.8346 / 1.8339 / 1.9123` ms/chunk in repeats 1–3).
  - *(Informational, outside the `a087248` campaign)*: a single reference run on `HEAD`
    (`76236d5`, which includes PR #394 / `b0672fd` bounding surface perturbation noise and
    PR #419 / `a40edfd`) measured seed 42 at `micro_chunk_cold` `1.79` ms, `micro_chunk_warm`
    `1.70` ms, `dispersed_pass1` p95 `2.23` ms, `dispersed_pass2` p95 `2.21` ms, `dense_cold`
    `11.59` ms, `tiled_cold` `951.7` ms, and `tiled_warm` `909.2` ms (`base3D` dropped from
    `0.183–0.190` to `0.140` ms/chunk). No `a087248` threshold or source file is modified.

<!-- BEGIN GENERATED: cpu-repeats -->
| Case | Soft / hard | Scope | 42 orig | 42 r1 | 42 r2 | 42 r3 | 1337 orig | 1337 r1 | 863251 orig | 863251 r1 |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| Chunk micro cold p50 | 1.85 / 2.25 ms | contract | 2.05 `SOFT` | 1.85 | 1.84 | 1.86 `SOFT` | 1.74 | 1.58 | 1.47 | 1.47 |
| Chunk micro warm p50 | 1.75 / 2.10 ms | contract | 1.99 `SOFT` | 1.80 `SOFT` | 1.76 `SOFT` | 1.77 `SOFT` | 1.65 | 1.48 | 1.45 | 1.41 |
| Dispersed p95 (pass 1, empty cache) | 2.50 / 3.10 ms | contract | 2.94 `SOFT` | 2.27 | 2.29 | 2.23 | 2.45 | 2.47 | 2.24 | 2.20 |
| Dispersed p99 (pass 1, empty cache) | 3.00 / 3.75 ms | contract | 3.39 `SOFT` | 2.43 | 2.61 | 2.47 | 2.93 | 2.98 | 2.63 | 2.36 |
| Dispersed p95 (pass 2, reused cache) | 2.50 / 3.10 ms | reference | 3.13 `HARD` | 2.31 | 2.37 | 2.23 | 2.18 | 2.59 `SOFT` | 2.25 | 2.14 |
| Dispersed p99 (pass 2, reused cache) | 3.00 / 3.75 ms | reference | 3.61 `SOFT` | 2.42 | 2.51 | 2.41 | 2.52 | 2.85 | 2.87 | 2.35 |
| Dense biome map zoom 1.0 p95 (cold) | 16.00 / 25.00 ms | contract | 17.42 `SOFT` | 10.54 | 10.20 | 13.29 | 12.79 | 10.22 | 12.97 | 10.37 |
| Tiled biome map zoom 0.10 p95 (cold) | 950 / 1,250 ms | contract | 1,070.6 `SOFT` | 921.8 | 881.8 | 905.1 | 1,053.5 `SOFT` | 886.7 | 1,043.8 `SOFT` | 859.7 |
| Tiled biome map zoom 0.10 p95 (warm) | 950 / 1,250 ms | contract | 1,275.8 `HARD` | 898.7 | 917.7 | 911.8 | 1,019.0 `SOFT` | 864.9 | 1,030.8 `SOFT` | 865.5 |
| Map fallback pixels (all map cases, total) | must stay 0 | contract | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
<!-- END GENERATED: cpu-repeats -->

Per-chunk stage profile (seed 1337, 256 chunks, `total` field 1.4318 ms/chunk): `noise2D` 0.139,
aquifer 0.051, erosion 0.014, base 3D 0.141, spaghetti 0.017, cavern 0.009, voxel fill 0.376,
ore 0.038, decoration 0.025, vegetation 0.083, border 0.173 ms. The stages listed sum to
1.066 ms; the remainder of the reported total is outside the named stages.

### 7.2 In-game (`ft_vox --benchmark 15`, 1920×1080, view 512, VSync off, IMMEDIATE) — historical Phase J campaign

| Metric | v3 baseline (3-seed median) | v4 1337 | v4 42 | v4 863251 | v4 median | Soft / hard | Verdict |
| --- | ---: | ---: | ---: | ---: | ---: | --- | --- |
| Frame avg | 2.50 ms | 1.32 | 2.55 | 1.52 | 1.52 | — | −39 % |
| Frame p95 / p99 | 5.83 / 9.95 ms | 2.74 / 3.41 | 5.48 / 6.63 | 3.19 / 3.85 | 3.19 / 3.85 | 7.50 / 12.50 (soft), 9.00 / 15.00 (hard) | pass |
| Frames > 33.3 ms | 0 | 0 | 0 (1 in the repeat) | 0 | 0 | ≤ 2 | pass |
| TerrainGen worker | 2.48 ms/job | 1.32 | 2.72 | 1.53 | 1.53 | 3.10 / 3.75 | pass |
| MeshBuild worker | 4.60 ms/job | 1.57 | 2.99 | 2.07 | 2.07 | 5.50 / 6.20 | pass |
| Streaming CPU | 1.54 ms | 0.53 | 0.89 | 0.74 | 0.74 | — | −52 % |
| Record avg / p95 | 0.37 / 0.85 ms | 0.18 / 0.24 | 0.28 / 0.41 | 0.21 / 0.29 | 0.21 / 0.29 | — | faster |
| GPU avg / p95 | 1.15 / 1.73 ms | 0.96 / 1.47 | **1.92 / 2.86** | 0.98 / 1.71 | 0.98 / 1.71 | 1.50 / 2.20 (soft), **1.85 / 2.75 (hard)** | **seed 42 breach** |
| Peak active chunks / draws | 2,114 / 652 | 3,225 / 994 | 2,106 / 627 | 2,783 / 903 | 2,783 / 903 | — | more residency |
| `indirect.commands.peak` | 10,212 | 8,715 | 10,268 | 6,251 | 8,715 | — | parity |
| Arena high-water | 201.3 MB | 174.2 | 254.4 | 115.8 | 174.2 | 300 / 400 MB | pass |
| Staging failures / pool rejections | 0 / 0 | 0 / 0 | 0 / 0 | 0 / 0 | 0 / 0 | 0 | pass |
| Score | 9,758 (S) | 9,928 | 9,857 | 9,917 | 9,917 | — | grade S |

**Seed 42 was the one budget question.** The table above is the **historical** Phase J
campaign, kept as the record of the v3 → v4 comparison: seed `42` measured GPU avg
**1.92 ms** (repeat 1.84) and p95 **2.86 ms** against a hard cap of 1.85 / 2.75 ms,
i.e. **+0.07 ms on the average and +0.11 ms on p95** (an earlier draft said +0.7 ms).
It is not evidence about version 11. §7.2.1 replays the measurement on the validated
revision in four regimes, and the answer depends on the regime: the overrun does
**not** reproduce under the Phase A protocol, but it does reproduce in the settled
60 s flight.

#### 7.2.1 Twelve benchmark passes on the validated revision (WG-J6)

Twelve passes, all `ft_vox` on revision `a087248` (the reports print the tree-equal
pre-squash SHA `658f948f3b70`, §7.2.4), committed verbatim under
[`docs/benchmarks/worldgen-v4-wg-j6/`](benchmarks/worldgen-v4-wg-j6/): passes 1–6 were
committed with the first evidence round, 7–12 were added in the previous review round,
and none of the twelve files was modified afterwards. Settings: 1920×1080, view 512, front
bias 0.3, VSync off, IMMEDIATE, 16-worker pool, default resource pack.

<!-- BEGIN GENERATED: passes -->
| Pass | Seed | Regime | GPU avg / p95 (ms) | Frame p95 / p99 (ms) | >33.3 ms | TerrainGen (ms) | MeshBuild (ms) | Chunks peak / last | indirect peak | Arena peak | MeshLOD jobs | Queue last load/gen/mesh/light |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| 1 | 42 | contract (15 s, 2 s warmup) | 1.499 / 1.821 | 3.734 / 4.093 | 0 | 1.952 | 1.961 | 2561 / 2531 | 11900 | 318 MB | 0 | 1583/1/2/0 |
| 2 | 42 | contract (15 s, 2 s warmup) | 1.468 / 1.825 | 3.744 / 4.221 | 0 | 2.014 | 2.058 | 2566 / 2542 | 11992 | 321 MB | 0 | 1577/1/2/1 |
| 3 | 42 | contract (15 s, 2 s warmup) | 1.459 / 1.807 | 3.631 / 3.961 | 0 | 1.921 | 1.934 | 2614 / 2561 | 11976 | 324 MB | 0 | 1560/2/2/0 |
| 4 | 42 | dynamic 1024 switch | 2.135 / 3.217 | 6.563 / 7.601 | 0 | 1.964 | 1.943 | 9575 / 9127 | 40338 | 1166 MB | 0 | 5117/3/2/1 |
| 5 | 1337 | contract (15 s, 2 s warmup) | 0.932 / 1.223 | 2.426 / 2.695 | 0 | 1.171 | 1.342 | 3445 / 3399 | 9269 | 191 MB | 0 | 920/1/2/1 |
| 6 | 863251 | contract (15 s, 2 s warmup) | 0.793 / 0.994 | 2.127 / 2.390 | 0 | 1.114 | 1.346 | 3766 / 3538 | 7644 | 156 MB | 0 | 827/1/1/1 |
| 7 | 42 | settled (60 s, 30 s warmup) | 2.111 / 2.437 | 5.133 / 5.510 | 0 | 1.983 | 1.994 | 4659 / 4630 | 19177 | 754 MB | 16707 | 0/0/1/0 |
| 8 | 42 | settled (60 s, 30 s warmup) | 2.116 / 2.441 | 5.130 / 5.468 | 0 | 1.981 | 1.993 | 4659 / 4641 | 19177 | 754 MB | 16593 | 0/2/1/1 |
| 9 | 42 | initial load (15 s, 0 s warmup) | 1.367 / 1.695 | 3.416 / 3.805 | 0 | 1.987 | 2.050 | 2129 / 2127 | 11229 | 283 MB | 0 | 1875/2/3/0 |
| 10 | 42 | dynamic 1024 switch | 3.095 / 4.847 | 9.777 / 10.866 | 0 | 2.022 | 2.025 | 18389 / 18313 | 56775 | 1818 MB | 13243 | 0/5/0/1 |
| 11 | 1337 | settled (60 s, 30 s warmup) | 1.146 / 1.399 | 2.868 / 3.173 | 0 | 1.196 | 1.379 | 4647 / 4627 | 13303 | 341 MB | 30615 | 10/2/0/0 |
| 12 | 863251 | settled (60 s, 30 s warmup) | 0.897 / 1.115 | 2.384 / 2.632 | 0 | 1.182 | 1.421 | 4641 / 4625 | 8972 | 218 MB | 40883 | 2/1/1/0 |
<!-- END GENERATED: passes -->


`Chunks peak / last` separates the residency peak from the value printed by the final
`[stream]` line, and `Queue last …` keeps the load, generation, meshing and lighting
queues distinct; `indirect peak` is the peak of `indirect.commands`, not its final value.
Passes 4 (15 s) and 10 (60 s) both switch to view 1024 at 25 % of the measured window;
they are the same scenario at two durations, not two settings.

Regimes are not interchangeable:

- **Contract** (`--benchmark 15`, the Phase A scenario, 2 s warmup; passes 1–3, 5, 6):
  the window ends while ~1,500 loads are still pending, so it describes the transition
  into residency, not a settled flight.
- **Settled** (`--benchmark 60 --benchmark-warmup 30`; passes 7, 8, 11, 12): the load
  queue is drained at the end — 0 pending loads for passes 7 and 8, **10** for pass 11
  and **2** for pass 12 — and residency grows to ~4,650 chunks. "Settled" describes the
  30 s warmup plus a queue that is no longer filling, **not** a window that was steady
  throughout: the scripted flight keeps entering new ground, so terrain, meshing and
  lighting work continues and the arena keeps growing. A drained queue at the end is
  necessary, not sufficient, evidence of a settled regime.
- **Initial load** (`--benchmark-warmup 0`; pass 9): the measured window contains the
  first load, so residency and arena are lower (283 MB) because less world exists yet.
- **Dynamic 1024 switch** (passes 4, 10): the switch happens at 25 %, the queue then
  drains during the remaining 45 s (pass 10) or does not drain at all (pass 4, 5,117
  loads still pending at the end). Neither pass separates the transition from the
  settled-1024 flight, so no steady-state-1024-only number exists (`NOT_MEASURED`).

Every number in this section — and in §7.1 — is regenerated by
`python tests/worldgen_benchmark_summary.py` from the twelve raw reports and the three
`--analyze-perf` reports; the tool refuses a missing metric, a missing pass, a duplicated
pass, an unregistered report, a report whose own
`Seed`/`Duration`/`Warmup`/`Viewport`/`Revision` header disagrees with the registry, and a
mean quoted without a population, instead of substituting a value
(`tests/test_worldgen_benchmark_summary.py`).
The tables below are delimited by `<!-- BEGIN GENERATED: … -->` markers: `--check`
compares them with the reports and fails on drift, `--update-doc` rewrites them.

#### 7.2.2 Budget audit — Phase A contract and reference thresholds

Budgets from `docs/benchmarks/issue-339-worldgen-v3-baseline.md`, unchanged. Only the
five protocol passes receive a contract verdict; the extended, initial-load and 1024
passes are `NOT_APPLICABLE` for conformance and are compared with the reference
thresholds separately. `PASS` / `SOFT_CAP_EXCEEDED` / `HARD_CAP_EXCEEDED` /
`NOT_APPLICABLE` / `NOT_MEASURED` are used as defined in §0.

<!-- BEGIN GENERATED: contract -->
| Metric | Soft / hard | P1 | P2 | P3 | P5 | P6 |
| --- | --- | --- | --- | --- | --- | --- |
| gpu_avg | 1.5 / 1.85 | 1.499 PASS | 1.468 PASS | 1.459 PASS | 0.932 PASS | 0.793 PASS |
| gpu_p95 | 2.2 / 2.75 | 1.821 PASS | 1.825 PASS | 1.807 PASS | 1.223 PASS | 0.994 PASS |
| frame_p95 | 7.5 / 9 | 3.734 PASS | 3.744 PASS | 3.631 PASS | 2.426 PASS | 2.127 PASS |
| frame_p99 | 12.5 / 15 | 4.093 PASS | 4.221 PASS | 3.961 PASS | 2.695 PASS | 2.390 PASS |
| terrain_gen | 3.1 / 3.75 | 1.952 PASS | 2.014 PASS | 1.921 PASS | 1.171 PASS | 1.114 PASS |
| mesh_build | 5.5 / 6.2 | 1.961 PASS | 2.058 PASS | 1.934 PASS | 1.342 PASS | 1.346 PASS |
| arena_peak_mb | 300 / 400 MB | 318 SOFT_CAP_EXCEEDED | 321 SOFT_CAP_EXCEEDED | 324 SOFT_CAP_EXCEEDED | 191 PASS | 156 PASS |
| frames_over_33 | — / 2 | 0 PASS | 0 PASS | 0 PASS | 0 PASS | 0 PASS |
| staging_failures | — / 0 | 0 PASS | 0 PASS | 0 PASS | 0 PASS | 0 PASS |
| pool_rejected | — / 0 | 0 PASS | 0 PASS | 0 PASS | 0 PASS | 0 PASS |
<!-- END GENERATED: contract -->


- **GPU is back inside both caps in the contract regime**, on all three seeds: worst
  average 1.499 ms against 1.85 and worst p95 1.825 ms against 2.75. The historical
  Phase J seed-42 breach (§7.2) does not reproduce here, so the proposal is to keep the
  Phase A budgets as written rather than relax them.
- **Frame time, TerrainGen and MeshBuild pass everywhere in the contract regime**, and
  `frames > 33.3 ms`, staging failures and pool rejections are zero in all twelve passes.
- **The memory soft cap is the one contract-regime exceedance**: seed 42 reaches
  318 / 321 / 324 MB against 300 MB in the three repetitions and stays below the 400 MB
  hard cap; seeds 1337 (191 MB) and 863251 (156 MB) pass. This is a real, reproducible
  soft-cap overrun of +6 % to +8 %, and it is reported as such, not averaged away.

Outside the contract, the same budgets are quoted only as reference thresholds:

<!-- BEGIN GENERATED: reference -->
| Metric | Soft / hard | P4 | P7 | P8 | P9 | P10 | P11 | P12 |
| --- | --- | --- | --- | --- | --- | --- | --- | --- |
| gpu_avg | 1.5 / 1.85 | 2.135 | 2.111 | 2.116 | 1.367 | 3.095 | 1.146 | 0.897 |
| gpu_p95 | 2.2 / 2.75 | 3.217 | 2.437 | 2.441 | 1.695 | 4.847 | 1.399 | 1.115 |
| frame_p95 | 7.5 / 9 | 6.563 | 5.133 | 5.130 | 3.416 | 9.777 | 2.868 | 2.384 |
| frame_p99 | 12.5 / 15 | 7.601 | 5.510 | 5.468 | 3.805 | 10.866 | 3.173 | 2.632 |
| terrain_gen | 3.1 / 3.75 | 1.964 | 1.983 | 1.981 | 1.987 | 2.022 | 1.196 | 1.182 |
| mesh_build | 5.5 / 6.2 | 1.943 | 1.994 | 1.993 | 2.050 | 2.025 | 1.379 | 1.421 |
| arena_peak_mb | 300 / 400 MB | 1166 | 754 | 754 | 283 | 1818 | 341 | 218 |
| frames_over_33 | — / 2 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| staging_failures | — / 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| pool_rejected | — / 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
<!-- END GENERATED: reference -->


Every reference-threshold exceedance outside the contract, listed rather than
summarised:

<!-- BEGIN GENERATED: gaps -->
- P4 `gpu_avg` = 2.13532 > hard cap 1.85
- P4 `gpu_p95` = 3.21722 > hard cap 2.75
- P4 `arena_peak_mb` = 1166.35 > hard cap 400
- P7 `gpu_avg` = 2.11099 > hard cap 1.85
- P7 `gpu_p95` = 2.43706 > soft cap 2.2
- P7 `arena_peak_mb` = 754.279 > hard cap 400
- P8 `gpu_avg` = 2.11572 > hard cap 1.85
- P8 `gpu_p95` = 2.4409 > soft cap 2.2
- P8 `arena_peak_mb` = 754.197 > hard cap 400
- P10 `gpu_avg` = 3.09535 > hard cap 1.85
- P10 `gpu_p95` = 4.8471 > hard cap 2.75
- P10 `frame_p95` = 9.7771 > hard cap 9
- P10 `arena_peak_mb` = 1818.26 > hard cap 400
- P11 `arena_peak_mb` = 341.49 > soft cap 300
<!-- END GENERATED: gaps -->


Each of these carries `NOT_APPLICABLE` as a *contract* verdict: a 60 s run with a 30 s
warmup, an initial-load window or a view-1024 scenario is not the Phase A protocol, so
the thresholds are a scale reference for it, not a pass/fail. What they show:

- **Memory.** Arena high-water is 318–324 MB on seed 42 in the contract regime and
  **754 MB** in the settled regime, i.e. above the 400 MB hard cap; 1337 reaches
  341 MB (soft cap) and 863251 218 MB (inside both caps). At view 1024 the arena reaches
  1,166 MB (15 s pass) and 1,818 MB (60 s pass) — exploratory numbers, outside the
  protocol, reported without a contract verdict. The differences are **not** presented
  as a v3 → v4 regression: no v3 campaign was run at the settled or 1024 regime, and the
  arena follows residency, which those regimes deliberately grow.
- **GPU in the settled regime.** Seed 42 sits at 2.111 / 2.116 ms average and
  2.437 / 2.441 ms p95 against 1.85 / 2.75. The p95 exceedance is a soft-cap one; the
  average exceeds the hard cap by 0.26 ms, reproducibly across both repetitions.
- **Frame time.** Frame p95 is 5.13 ms in the settled seed-42 regime (inside the 7.5 ms
  soft cap) and 9.78 ms in the 60 s view-1024 pass (above the 9 ms hard cap). No frame
  in any pass exceeds 33.3 ms.
- All statistics in this section cover the **whole measured window** (warmup excluded);
  `arena_peak_mb` is the high-water mark reached during that window, not the value at
  its end.

No threshold is changed and no derogation is granted here. The options — accept the
settled-regime GPU and arena overruns as a documented tradeoff, or treat them as a
renderer item — stay with the maintainer (§10.3, §10.4, issue
[#374](https://github.com/gkehren/ft_vox/issues/374)).

#### 7.2.3 LOD activity and cumulative geometry

**LOD activity is real and measured; LOD effectiveness is not.** An earlier draft
claimed that no LOD job ran in any pass. That was false: it read the short passes only.
The table below is generated from the twelve reports: five passes mesh LOD, the
other seven never drain the stream queue far enough to reach the 384-block threshold:

<!-- BEGIN GENERATED: lod -->
| Pass | Seed | Scenario | MeshLOD jobs | avg ms/job | Worker total ms | mesh.LOD stage total ms | Share of worker time |
| --- | --- | --- | --- | --- | --- | --- | --- |
| 1 | 42 | contract (15 s, 2 s warmup) | 0 | — | — | — | — |
| 2 | 42 | contract (15 s, 2 s warmup) | 0 | — | — | — | — |
| 3 | 42 | contract (15 s, 2 s warmup) | 0 | — | — | — | — |
| 4 | 42 | dynamic 1024 switch | 0 | — | — | — | — |
| 5 | 1337 | contract (15 s, 2 s warmup) | 0 | — | — | — | — |
| 6 | 863251 | contract (15 s, 2 s warmup) | 0 | — | — | — | — |
| 7 | 42 | settled (60 s, 30 s warmup) | 16,707 | 0.0190447 | 318.180 | 273.070 | 0.57 % |
| 8 | 42 | settled (60 s, 30 s warmup) | 16,593 | 0.0190500 | 316.096 | 270.206 | 0.57 % |
| 9 | 42 | initial load (15 s, 0 s warmup) | 0 | — | — | — | — |
| 10 | 42 | dynamic 1024 switch | 13,243 | 0.0209197 | 277.039 | 240.323 | 0.34 % |
| 11 | 1337 | settled (60 s, 30 s warmup) | 30,615 | 0.0144199 | 441.465 | 372.446 | 1.20 % |
| 12 | 863251 | settled (60 s, 30 s warmup) | 40,883 | 0.0141773 | 579.611 | 488.512 | 1.55 % |
| **total** |  |  | **118,041** | — | **1932.391** | — | — |
<!-- END GENERATED: lod -->

Passes 1–6 and 9 ran no LOD job. The mechanism is in the bridge, not in the campaign:
`RenderWorldBridge` builds a LOD mesh only for a chunk whose squared distance exceeds
`(2 × settings.minRenderDistance)²`, i.e. beyond **384 blocks** with the engine's
`minRenderDistance = 192` (`src/Renderer/RenderWorldBridge.cpp:503`, `Engine.cpp:140`).
The contract passes end with ~1,500 loads still pending, so the far ring never reaches
`GENERATED` and is never meshed; the settled passes nearly drain it (`Queue last` load =
0 for passes 7 and 8, 10 for pass 11, 2 for pass 12) and mesh what is left. The LOD jobs
therefore appear exactly where the queue evidence says they should.

| Element | Status | Basis |
| --- | --- | --- |
| LOD job activity | `DEMONSTRATED` | 118,041 jobs in passes 7, 8, 10, 11, 12 |
| LOD CPU cost | `MEASURED` | 0.0142–0.0209 ms/job, 1,932 ms total worker time |
| Triangle reduction actually achieved by LOD | `NOT_MEASURED` | no per-LOD-job triangle counter |
| Isolated GPU impact of LOD | `NOT_MEASURED` | no A/B run with LOD disabled |
| Visual quality of LOD transitions | `NOT_MEASURED` | no capture of a LOD boundary |
| Complete multi-distance / LOD validation | `PARTIALLY_COVERED` | one dynamic 512 → 1024 switch; 512 only as the engine default, never pinned; no 256 or static 1024 run; no LOD efficiency metric |

LOD activity is **not** LOD efficiency: each job is cheap (0.014–0.021 ms) and the whole
LOD path accounts for 0.3–1.6 % of the reported worker time, but the triangle saving
those jobs buy was never measured — a small share can mean an efficient path or an
ineffective one, and these reports cannot tell them apart. Instrumentation and the
remaining multi-distance work are tracked in
[#374](https://github.com/gkehren/ft_vox/issues/374).

**Geometry counters are cumulative, not per frame.** `mesh.*` counters accumulate over
the measured window: `WorkloadTelemetry` adds each sample (`data.opaqueVertices +=
s.opaqueVertices`, `src/Core/WorkloadTelemetry.hpp`). They measure how much geometry the
run *generated*, never what is resident or what a frame submitted.

<!-- BEGIN GENERATED: geometry -->
| Pass | Seed | opaqueVertices (cumul.) | opaqueIndices | waterVertices | waterIndices | opaque vertices / measured second |
| --- | --- | --- | --- | --- | --- | --- |
| 1 | 42 | 72,020,072 | 109,555,860 | 286,732 | 430,098 | 4,800,666 |
| 2 | 42 | 72,223,716 | 109,897,914 | 288,548 | 432,822 | 4,813,887 |
| 3 | 42 | 73,405,396 | 111,674,058 | 292,400 | 438,600 | 4,893,367 |
| 4 | 42 | 57,871,472 | 88,045,044 | 226,180 | 339,270 | 3,857,275 |
| 5 | 1337 | 24,884,968 | 38,845,740 | 181,280 | 271,920 | 1,658,766 |
| 6 | 863251 | 23,725,308 | 37,125,054 | 208,324 | 312,486 | 1,581,592 |
| 7 | 42 | 122,854,348 | 187,209,018 | 545,160 | 817,740 | 2,047,497 |
| 8 | 42 | 122,752,732 | 187,056,882 | 536,100 | 804,150 | 2,045,814 |
| 9 | 42 | 75,972,040 | 115,635,348 | 298,868 | 448,302 | 5,064,769 |
| 10 | 42 | 110,612,580 | 168,112,242 | 491,244 | 736,866 | 1,843,454 |
| 11 | 1337 | 29,120,844 | 45,498,234 | 29,244,904 | 43,867,356 | 485,334 |
| 12 | 863251 | 30,542,068 | 47,962,098 | 38,914,724 | 58,372,086 | 509,034 |
<!-- END GENERATED: geometry -->


- The **per-second** column is the only normalisation published here: the reports carry
  no per-job-type split for the geometry counters, so a per-mesh-job ratio cannot be
  computed without inventing a denominator. It still mixes regimes — a contract second
  spends its time filling the stream queue, a settled second refines ground already
  resident, and pass 9 includes the first load — so compare passes **within** a regime.
- Seed 42 generates 2.9–4.9× the opaque geometry of 1337 and 863251 per measured second
  in the same regime (contract: 4.80–4.89 M vs 1.58–1.66 M), which is the quantified
  form of "seed 42 is the dense one".
- Water geometry is concentrated on the wet seeds: 29.2 M and 38.9 M water vertices on
  1337 and 863251 in the settled regime, against 0.5 M on seed 42.
- No causal link between these counters and GPU time is claimed, here or in §10.3.

#### 7.2.4 Benchmark provenance and reproducibility

The raw reports print `Revision: 658f948f3b70`, not `a087248`. Both commits have the
**same tree**, so the metrics belong to the validated revision:

```
$ git rev-parse 658f948f3b70^{tree}   # a380c4e6975cec32c17b9dbeb6c89a1bc1de72ba
$ git rev-parse a087248^{tree}        # a380c4e6975cec32c17b9dbeb6c89a1bc1de72ba
$ git diff --exit-code 658f948f3b70 a087248   # exit 0, no output
```

`658f948` is the last commit of the PR #368 branch before its squash merge; `a087248` is
that merge on `main`. The two revisions differ only by the squash, so a binary built from
either is byte-identical in source content. The binaries were built in Release
(`cmake --build build --config Release`, MSVC 19.52.37029.0, VS 18 2026, 16-worker pool)
and the raw reports are kept byte-for-byte as printed, including their SHA — the reports
are **not** rewritten to show `a087248`.

Reproduction of every pass:

| Pass | Command |
| --- | --- |
| 1 | `ft_vox --seed 42 --benchmark 15` (first process after the capture run) |
| 2, 3 | `ft_vox --seed 42 --benchmark 15` (subsequent process runs) |
| 4 | `ft_vox --seed 42 --benchmark 15 --benchmark-view-switch 1024` |
| 5 | `ft_vox --seed 1337 --benchmark 15` |
| 6 | `ft_vox --seed 863251 --benchmark 15` |
| 7 | `ft_vox --seed 42 --benchmark 60 --benchmark-warmup 30` |
| 8 | `ft_vox --seed 42 --benchmark 60 --benchmark-warmup 30` (subsequent process run) |
| 9 | `ft_vox --seed 42 --benchmark 15 --benchmark-warmup 0` |
| 10 | `ft_vox --seed 42 --benchmark 60 --benchmark-warmup 2 --benchmark-view-switch 1024` |
| 11 | `ft_vox --seed 1337 --benchmark 60 --benchmark-warmup 30` |
| 12 | `ft_vox --seed 863251 --benchmark 60 --benchmark-warmup 30` |

`--benchmark-view-switch <blocks>` is the only flag that changes the view distance: it
applies at 25 % of the measured window. There is **no** `--view-distance` flag, so the
512-block distance every pass starts at is the engine default rather than a documented
setting, and no other static distance (256, 1024) can be selected at all — that needs an
engine change (§10.3, #374).
`--benchmark-warmup` cannot exceed `--benchmark`; pass 10 therefore uses the 2 s default
warmup rather than 30 s.

Parameters fixed by the engine defaults rather than by flags: resolution 1920×1080,
initial view distance 512, front bias 0.3, VSync off, IMMEDIATE present mode, 16-worker
pool, default graphics preset and resource pack, compiled LOD configuration.

The startup banner prints `Swapchain present mode: FIFO (VSync on)` before the
benchmark takes over; the benchmark then recreates the swapchain and records the
measured window in its settings snapshot (`Viewport: 1920x1080 ViewDist: 512
FrontBias: 0.3 VSync: off PresentMode: IMMEDIATE`). The FIFO line describes the
menu, not the measurement.

Terminology: passes 2, 3 and 8 are **subsequent process runs**, not "warm repeats" —
each pass is a fresh process, so only the OS page cache and the GPU driver's shader
cache can carry over; the generator's own caches do not survive a process boundary.
Pass 1 follows the capture run, so its shader cache was already warm.

---

## 8. Compatibility, save/wire and references

| Contract | Evidence on generator 11 |
| --- | --- |
| Solo save version | `WorldPersistence` creates a v3/v4 metadata file, opens it, expects an explicit `"generator version M, this build provides version 11"` failure, and confirms the files are untouched; `WorldSave` and `WorldCheckpoint` cover write/reload/refusal. |
| Checkpoints | `WorldCheckpoint` refuses a manifest whose `generatorVersion` differs from `world.meta` and from the running generator before applying any chunk diff or player state. |
| Multiplayer handshake | `WireProtocol` fingerprints `(generatorVersion, CHUNK_SIZE, WORLD_HEIGHT)`; `ClientTransport` rejects a mismatched `Welcome` before terrain replication (v5 layout unchanged). |
| Headless digests | `FTVHDIG2` hashes the generator version; `ft_vox_headless` prints `generator=11`; save/reload round-trips reproduce the digest (`HeadlessRunner`, `HeadlessSmoke`, `HeadlessMultiplayer`). |
| Ordinals | `BiomeType`, `TextureType`, `items::ItemId` remain append-only and unchanged in v4 (`COUNT == 107`); no save, wire or item layout change in Phases B–I. |
| Node/world sizes | `CHUNK_SIZE = 16`, `WORLD_HEIGHT = 256` unchanged. |
| Visual goldens | `VisualRegression` runs against the committed references. They were regenerated on `a087248` in a **dedicated commit** after the human review (§6.4.1, decisions E2/F2), together with the harness-only re-anchoring of two scenes; no scene, tolerance or invariant changed, and the pre-existing frames stay published in `docs/images/worldgen-v4-vr/`. The worldgen gallery stays opt-in and writes to a caller-chosen directory. |
| Baseline fixtures | The v4 summary is committed **new**; the v3 fixture is untouched, so the A/B stays reproducible. |

---

## 9. Executed validation

Windows 11 / MSVC 14.52 Release, `ctest --test-dir build -C Release -j 4`:
**83 passed, 2 skipped, 0 failed of 85** (128 s wall). One `ctest` entry was added by
this PR series, `WorldgenBenchmarkSummary`, which pins the benchmark parser, the report
identity and population checks, the `§7.1` CPU rows and the `§7.1`–`§7.2` tables against the
twelve raw reports and the three `--analyze-perf` reports (90 tests, including the generated-block
check over this document).

- **Skipped:** `VulkanValidationErrorReporting` (no `VK_LAYER_KHRONOS_validation`
  installed on this machine) and `PostResizeFormats` (harness skip).
- **No failure.** `VisualRegression` was the one red entry of every previous round
  (31 of 35 scenes against goldens last refreshed in `6db6387`); after the two scenes
  were re-anchored and the 35 references regenerated (§6.4.1) it passes in 70.5 s, in
  smoke mode, exactly as CI runs it. Nothing else changed in the suite: same scenes,
  same tolerances, same invariants.

The suites that matter for this phase are:

| Group | Tests |
| --- | --- |
| Worldgen & calibration | `TerrainGeneration`, `WorldgenAnalyzer`, `WorldgenComparator`, `WorldgenGeography`, `WorldgenRelief`, `WorldgenTargets`, `WorldgenContactSheet`, `WorldgenBenchmarkSummary`, `WorldgenV4TargetReport`, `WorldgenV3ToV4AB`, `BiomeMapGeneration`, `CoreIncludeGuard` |
| Simulation, players, items | `GameSimulation`, `PlayerSessions`, `ActorInteractions`, `PlayerStreaming`, `Gameplay`, `GameplayItems`, `Mobs`, `ChunkLifecycle`, `VoxelPool`, `BorderPool` |
| Persistence & compatibility | `WorldPersistence`, `WorldSave`, `WorldCheckpoint`, `WireProtocol`, `ServerMigration`, `ServerRestart` |
| Headless | `HeadlessSmoke`, `HeadlessRunner`, `HeadlessMultiplayer`, `HeadlessDeps` |
| Server / network | `UdpTransport`, `WorldReplication`, `WorldReplicationColdChunks`, `MultiplayerClosure`, `MultiplayerSoak`, `ServerHost`, `ServerLifecycle`, `ServerRoles`, `ServerAdministration` |
| Graphics (opt-in) | `VisualRegression`, `MobVulkanRender`, `MobRealTerrain`, `PostResizeFormats` |

Determinism, negative coordinates, cold/warm caches, cancellation and repeated
generation are asserted inside `TerrainGeneration` (chunk/core/shell parity,
reverse-order and interleaved-seed hashes, cache resets, 4-thread concurrency) and
`WorldgenAnalyzer` (canonical field fingerprints).

### 9.1 Re-executed on the validated revision (`a087248`)

| Command | Result |
| --- | --- |
| `python tests/test_worldgen_targets.py` | 89/89 OK — the 24 new tests pin the approval records, the dispositions, the technical conditions (pending blocks closure, satisfied needs `decided_on` + `evidence`), the closure arithmetic and the approval column of the report |
| `python tests/test_worldgen_contact_sheet.py` | 11/11 OK |
| `python tests/test_worldgen_comparator.py` | 26/26 OK |
| `python tests/test_worldgen_geography.py` | 3/3 OK |
| `python tests/test_worldgen_relief.py` | 6/6 OK |
| `python tests/test_worldgen_benchmark_summary.py` | 94/94 OK — 12 passes, 118,041 LOD jobs, 3 CPU seeds + 5 repeat runs (#379), report identity, workload and population checks, the region counters (including the `fallbackPixels` **sum** aggregation), the CLI error path, and every published `§7.1` and `§7.2` block regenerated and verified |
| `python tests/worldgen_benchmark_summary.py --check` | `OK: 12 passes, 118041 LOD jobs, 3 CPU seeds, 9 published block(s) match worldgen-v4-final.md`, exit 0 |
| `python tests/worldgen_analyzer.py targets tests/fixtures/worldgen-v4-baseline.json` | `exit 0` — 71/71 required, 23/23 documented (74 `PASS_ORIGINAL_TARGET`, 16 `PASS_DOCUMENTED_DEVIATION`, 4 `PASS_NON_REGRESSION`), `Numeric gate: PASS`, `Closure contract: satisfied` (10 deviations approved `2026-12-16`, 0 awaiting approval, 6 requirements on an approved deferral, 4 on the approved visual rubric, 1 approved deferral outside the audit, `technical conditions: 1 satisfied, 0 pending`) |
| `python tests/worldgen_analyzer.py targets tests/fixtures/worldgen-v3-baseline.json` | `exit 2` — refused (incomplete summary), as required |
| `python tests/worldgen_analyzer.py compare …v3… …v4… --allow-partial` | `exit 0`, `PARTIAL`, 536 warnings, all missing Phase E/J aggregate metrics; no window, perf-seed or bucket loss |
| `ctest --test-dir build -C Release -R Worldgen` | 9/9 passed |
| `ctest --test-dir build -C Release -R VisualRegression` | passed (35/35 scenes, smoke mode, 70.5 s) |
| `ctest --test-dir build -C Release -R "Worldgen|TerrainGeneration|CoreIncludeGuard"` | 11/11 passed |
| `ctest --test-dir build -C Release -j 4` | **83 passed, 2 skipped, 0 failed of 85** — `VisualRegression` is green on the regenerated references (§6.4.1) |

Linux and macOS were **not** exercised for this revision.

### 9.2 The gate itself

The gate itself is exercised by `python tests/worldgen_analyzer.py targets` on the
committed reference summary (`exit 0`) and on the v3 summary (`exit 2`, incomplete),
by `python tests/test_worldgen_targets.py` (89 tests: protocol completeness, biome
coverage validation, objective/band semantics, guard/audit mapping, approval and
disposition records, the technical conditions of the closure contract, document
validation, exit codes) and
by `python tests/test_worldgen_contact_sheet.py` (11 tests: 7–12 layer packing). The
v3→v4 A/B run stays available and partial, and a regression test pins that partial
mode reports a lost window, perf seed or aggregate bucket instead of hiding it. Cross-platform: the full matrix
was executed on Windows x64 only for this phase — Linux and macOS were **not** run
here, and that is recorded as a limitation rather than claimed.

---

## 10. Limitations and tracked follow-ups

1. **GPU and memory on the densest seed** (§7.2.1, §7.2.2) — in the contract regime the
   GPU caps hold (worst 1.499 / 1.825 ms against 1.85 / 2.75), but the settled 60 s
   flight on seed 42 sits at 2.111–2.116 ms average and 2.437–2.441 ms p95, and its
   arena reaches **754 MB** against a 400 MB hard cap; seed 1337 reaches 341 MB and
   863251 stays at 218 MB. The contract regime itself exceeds the 300 MB soft cap on
   seed 42 (318–324 MB) while staying under the 400 MB hard cap. At view 1024 the arena
   reaches 1,166 MB (15 s) and 1,818 MB (60 s). Decision requested: keep the budgets and
   schedule the renderer work, or accept a quantified derogation. **WG-J6**,
   [#374](https://github.com/gkehren/ft_vox/issues/374).
2. **Terracing and prop speckle** (§6.3) — the two visual artifacts behind the 3.5
   scores, much more visible from the surface-relative exploration samples than from
   the elevated vistas; a v4.x tuning pass. **WG-J1**,
   [#375](https://github.com/gkehren/ft_vox/issues/375).
3. **Ocean share unchanged** (§4.2) — the world is still ~76–80 % land at macro
   scale. Re-balancing means re-seeding every anchor. **WG-J2**,
   [#376](https://github.com/gkehren/ft_vox/issues/376).
4. **Transition dithering** — 53 % single-sample biome patches at macro scale.
   Needs label hysteresis (voxel-affecting, so generator 12). **WG-J3**,
   [#377](https://github.com/gkehren/ft_vox/issues/377).
5. **Censored patch statistics** — publish an area-weighted, uncensored patch
   distribution before using p50/p90 as a quality statement. **WG-J4**.
6. **Protocol local windows no longer contain drainage links** — connectivity is
   proven by `test_terrain` traces and the Phase E review, not by the analyzer.
   **WG-J5**. The target audit carries this as `external_validation` (R24), never as
   a measured 100 %.
7. **Landform extent is not measured** — §4 asks for basins ≥ 1.5 km across and
   continents ≥ 2 km across; the analyzer emits component *area* only. Needs a
   largest-component extent metric per landform (cross-window), then R3/R4 can leave
   `not_measured`. **WG-J8**.
8. **Lowland slope p50 is not measured** — §4 asks for a 0.5 b/b median on lowlands
   (walkability); only an all-land slope distribution is emitted, and land-dominated
   windows are not a plains proxy. Needs a per-biome (or explicitly lowland-selected)
   slope population. **WG-J9**.
9. **Human visual sign-off (WG-J7)** — **resolved on `2026-12-16`.** The maintainer
   scored the six axes of §6.2 on the version-11 evidence (mean **4.17/5**, minimum
   **4/5**) and accepted the finishing defects of §6.3, so the four `visual_rubric`
   requirements of §4.4 carry an approved verdict instead of the agent
   self-assessment. The stale `VisualRegression` goldens were re-anchored and regenerated
   in their own commit **after** that review (§6.4.1); no other evidence was
   recaptured. The three official flythrough routes remain a separate, **approved**
   deferral (§6.5, [#381](https://github.com/gkehren/ft_vox/issues/381)) and do not
   block closure.
10. **Cross-platform execution** — Linux/macOS were not built or tested for this
   closure; the CPU-only boundary is exercised by CI (`cpu-boundary.yml`).
11. **`--benchmark` comparability** — the scripted flight includes eight merged
    engine changes since the v3 capture; only §7.1 isolates worldgen cost.
12. **CPU budget crossings on the validated revision** (§7.1) — in the original single-run
    campaign on `a087248`, thirteen per-seed values were above a cap (two *hard*, both on seed 42)
    and no median contract verdict changed except the tiled biome map (`map_biome_256_zoom0.10`,
    1,053.5 ms cold / 1,030.8 ms warm against 950 ms soft). In the issue
    [#379](https://github.com/gkehren/ft_vox/issues/379) repeat campaign (three sequential runs
    on seed 42, plus one each on 1337 and 863251, built from detached `a087248`), **neither hard
    crossing reproduced**: `dispersed_pass2` p95 dropped from `3.13` to `2.23–2.37` ms (all
    `PASS`), `tiled_warm` p95 from `1,275.8` to `898.7–917.7` ms (all `PASS`), `tiled_cold` p95
    from `1,070.6` to `881.8–921.8` ms (all `PASS`), and the stage-profile `total` from `2.3565`
    to `1.8339–1.9123` ms/chunk. The only reproducible crossing on `a087248` is a minor soft
    overrun on seed 42's `micro_chunk_warm` p50 (`1.76–1.80` vs `1.75` ms soft / `2.10` ms hard),
    plus borderline `micro_chunk_cold` p50 (`1.84–1.86` vs `1.85` ms soft); `1337 repeat 1`
    showed a single `2.59` ms soft crossing on `dispersed_pass2` p95. `pass2_reused_cache` stays
    tagged `reference` (**maintainer decision `2026-12-19`**, §10.5) because the Phase A §4
    baseline figure (`1.87 / 2.26` ms) matches `pass1_empty_cache` (`1.872 / 2.255` ms), not
    `pass2` (`1.843 / 2.143` ms). The minor seed-42 `micro_chunk_warm` p50 soft overrun on
    `a087248` (`1.76–1.80` vs `1.75` ms soft / `2.10` ms hard) and borderline `micro_chunk_cold`
    p50 (`1.84–1.86` vs `1.85` ms soft) are **accepted as documented deviations for `a087248` on
    `2026-12-19`** (no threshold change, no retroactive engine change on `a087248`).
    `failed_calls = 0` and `region_stats.fallback_pixels_total = 0` across every original and
    repeat run. The tiled map overrun is resolved in
    [#378](https://github.com/gkehren/ft_vox/issues/378) (`map_biome_256_zoom0.10_tiled` p95
    reduced to `126.0–129.5` ms across all three seeds via sparse 13-cell diamond batched sampling,
    bit-for-bit identical output, `perf_seed_*_issue378.json`); the `a087248` repeat record closes
    [#379](https://github.com/gkehren/ft_vox/issues/379). On `HEAD` (`76236d5`), PR #394 already
    brings seed 42's `micro_chunk_cold`/`warm` p50 down to `1.79` / `1.70` ms (both `PASS`).

### 10.1 The ten relaxed thresholds — decision sheet

Each row quotes the Phase A §4 bar, the value measured at closure (fixed / held-out
where both exist) and the band the gate enforces today. **All ten are approved by the
maintainer on `2026-12-16`**, with the scope "keep the v4 band for generator 11" and
the reference PR #373 (review round 7), issue #348, recorded on each
`documented_changes` entry and audited as `approved_deviation`. The original bars and
the measured values are unchanged, and the numeric gate still applies the bands:

| Entry | Original bar | Measured (fixed / ho) | Enforced band | Gap | Proposed |
| --- | --- | --- | --- | --- | --- |
| `land_ocean_share` | 55–72 % | 76.34 / 79.59 % | 72–82 % | +4.3 / +7.6 pp | **identity decision (WG-J2, #376)** |
| `ocean_share` | 28–45 % | 20.80 / 16.89 % | 14–28 % | −7.2 / −11.1 pp | **identity decision (WG-J2, #376)** |
| `macro_components_per_km2` | ≤ 25 | 25.94 / 25.44 | ≤ 27 | +0.94 / +0.44 | accept (inland fragmentation) |
| `macro_single_sample_speck` | ≤ 30 % | 52.99 / 54.10 % | ≤ 56 % | +23 / +24 pp | accept, WG-J3 (#377) to fix labels |
| `regional_effective_biomes_held_out` | 5–10 | 10.30 | 4–12 | +0.30 | accept (diversity overshoot) |
| `land_height_p95` | 125–150 Y | 122 / 123 Y | 115–130 Y | −3 / −2 Y | accept (tail carries the drama) |
| `land_above_160` | 1.5–5.0 % | 1.09 / 1.31 % | 0.8–5.0 | −0.41 / −0.19 pp | accept, revisit with WG-J2 |
| `local_slope_p95` | 1.5–3.5 b/b | **1.50** / 1.00 | 1.0–3.5 | 0 / −0.5 | accept (fixed back on the bar) |
| `cave_air_volume` | 12–18 % | 18.29 / **17.58** % | 10–19 | +0.29 / 0 | accept (connected galleries) |
| `desert_share` | 3–8 % | **3.69** / 2.83 % | 2.5–8.0 | 0 / −0.17 pp | accept (ho slightly low) |

The two land/ocean rows are the ones that change the identity of the world rather
than tune a metric: their approval keeps the v4 band, and the world-identity decision
stays open in **WG-J2** ([#376](https://github.com/gkehren/ft_vox/issues/376)). Every
other row is a metric-level tradeoff whose follow-up would restore the original bar.

### 10.2 The statuses of the §4 requirements and of the deferrals

| Status | Requirements |
| --- | --- |
| **`DEMONSTRATED`** | 12 `required` (71 bucket evaluations) + the 3 documented changes that sit back inside the original bar (`local_slope_p95` fixed, `cave_air_volume` held-out, `desert_share` fixed) |
| **`APPROVED_DEVIATION`** | the 10 rows of §10.1, approved `2026-12-16` — the original bars are kept and the gate keeps enforcing the bands |
| **`APPROVED_DEFERRAL`** | the three official flythrough routes of §6.5, approved `2026-12-16`, tracked as [#381](https://github.com/gkehren/ft_vox/issues/381) |
| **`APPROVED_DEFERRAL`** (methodological) | R3/R4 landform extent, R17 lowland slope p50, R9/R10 patch areas, R24 rasterized connectivity — six requirements carried by four deferrals, approved `2026-12-16`: the gaps stay visible in the audit and stay tracked as [#371](https://github.com/gkehren/ft_vox/issues/371) (WG-J8), [#372](https://github.com/gkehren/ft_vox/issues/372) (WG-J9), [#369](https://github.com/gkehren/ft_vox/issues/369) (WG-J4) and [#370](https://github.com/gkehren/ft_vox/issues/370) (WG-J5) |
| **Approved human validation** | the four `visual_rubric` requirements (R16, R28, R31, R32), scored by the maintainer on `2026-12-16` — mean **4.17/5**, minimum **4/5** (§6.2), with the finishing defects of §6.3 accepted |
| **`VALIDATED`** (technical condition) | the `VisualRegression` reference set (§6.4.1, `VISUAL_REGRESSION_REFERENCES`): `cave_basin` and `underwater` re-anchored, all 35 references regenerated on the validated revision in a dedicated commit, strict **35/35** and ctest smoke **PASS**, green since `2026-12-16`. It is a **technical condition outside the 32 §4 requirements**, recorded as such so that no reading of this dossier can call closure satisfied while a mandatory visual-regression check is red |

**The numeric gate and the closure contract are two different verdicts.** The gate asks
whether the measured buckets meet their bars, and it passes. The closure contract asks
whether every requirement is either demonstrated or covered by a dated decision *and*
every technical condition is green. Since `2026-12-16` it is **`satisfied`**: the single
open technical condition (`VISUAL_REGRESSION_REFERENCES`) recorded its evidence — the
regenerated references and the two green suite runs of §6.4.1. Recording that evidence
changed no bucket, band or tolerance: the gate's verdict would read the same with the
condition open. A deferral stays a deferral after approval: it is a dated, scoped,
referenced decision, never a measurement, and no requirement is ever deleted from the
audit.

### 10.3 Phase G measurements deferred to Phase J

Issue #348 recorded three Phase G deferrals. Their status on the validated revision:

| Deferral | Status | Evidence / gap |
| --- | --- | --- |
| Standalone v8 vs v9 mesh throughput and vertex/index buffers on dense forest windows | **partially covered** | No v8/v9 binary exists in the tree any more; the *absolute* v11 cost is measured instead: MeshBuild 1.93–2.06 ms/job in the contract regime and 4.80–4.89 M cumulative opaque vertices per measured second on seed 42 vs 1.58–1.66 M on 1337 and 863251 (§7.2.1, §7.2.3). A true v8-vs-v9 replay needs both historical commits rebuilt and is **not reproducible from the current tree** — recorded, not inferred. **No replay is proposed**: v9 is two versions behind the released generator, so the absolute v11 number is the one that can inform a decision; rebuilding the pair would cost a full harness run for a comparison that no longer gates anything. |
| Multi-distance GPU draw/triangle/LOD budgets under streaming movement | **partially covered** | Only one dynamic switch (512 → 1024 at 25 %) is measurable, and 512 is only available as the engine default: there is no `--view-distance` flag, so pinning 512 explicitly and running 256 or 1024 statically would need an engine change. The two 1024 passes (15 s and 60 s) bracket a transition and a settled flight without splitting them (`q=0` at the end of the 60 s pass, but no per-phase counters). LOD **activity and CPU cost are measured** — 118,041 jobs in five passes, 0.0142–0.0209 ms/job (§7.2.3) — while the triangle reduction, the isolated GPU impact and the visual quality of LOD transitions stay `NOT_MEASURED`. Steady-state cost at 512 is measured separately (30 s warmup, 0–10 pending loads at the end rather than a fully drained queue): §7.2.1–7.2.2. Follow-up: [#374](https://github.com/gkehren/ft_vox/issues/374). |
| Full cross-version comparative visual calibration across the integrated biome suites | **partially covered** | The v11 recapture (§6.1) gives the integrated suites on the final generator; the cross-version comparison exists only as the historical galleries, labelled by landscape type, and needs the human pass (§6.2) to be scored. |

### 10.4 Decisions — all taken on 2026-12-16

**Nothing is requested from the maintainer any more.** Every item that was open in the
previous round is decided and recorded in §10.5, so none of it is asked again:

| Was open | Decision | Consequence |
| --- | --- | --- |
| The ten relaxed thresholds of §10.1 | **A1–A10**, approved | The v4 band stays for generator 11; the identity rows keep their WG-J2 follow-up. |
| The four methodological deferrals | **B1–B4**, approved | #369, #370, #371 and #372 carry the gaps without blocking the epic. |
| CPU crossings of §7.1 and the §7.2.2 GPU / arena overruns | **C1–C4**, temporarily accepted | No budget, band or threshold moves; #374, #378 and #379 keep the work. |
| The six-axis visual scoring | **E2**, official | Mean **4.17/5**, minimum **4/5** (§6.2); the agent's self-assessment stays history. |
| Regenerating the 31 stale goldens, including re-anchoring `cave_basin` | **F1** then **F2**, authorised | Executed and green in §6.4.1, dedicated commit, harness only. |
| The three official flythrough routes | **G1–G4** plus #381 | The in-game session is the functional acceptance; the formal routes stay `NOT_EXECUTED` and tracked. |
| The engine revision to close on | **H1**, `a087248` | Every number is stamped with it (§0). |

What remains between this revision and closure is therefore not a decision but the act of
closing: merging the PR, then #348 and #338 (§10.6, condition 6 now met). The optional
follow-ups (#369–#379, #381) stay open by design and belong to later cycles —
Worldgen v4.x, Worldgen instrumentation, Rendering V2 and the UI optimisation work.

### 10.5 Decisions register — 2026-12-16 (updated 2026-12-19)

Every decision below was taken by the maintainer on `2026-12-16` (except **I1–I2**, dated
`2026-12-19`) and is recorded here with its scope. **None of them is requested again**, and none
of them rewrites a measurement or deletes a requirement. The machine-readable half lives in
`tests/fixtures/worldgen-v4-targets.json` (`approval`, `disposition`, `deferrals`,
`technical_conditions`); this table is the human-readable index.

| Id | Decision | Scope and where it lives |
| --- | --- | --- |
| **A1–A10** | The ten relaxed thresholds are **approved** | §10.1, one `approval` record per `documented_changes` entry; original bars and measured values unchanged |
| **B1–B4** | The four methodological deferrals are **approved** (WG-J4, WG-J5, WG-J8, WG-J9) | §10.2; the six gap requirements keep their audit status and carry an approved `disposition`; follow-ups #369, #370, #371, #372 stay open |
| **C1–C4** | The performance and memory overruns are **temporarily accepted** | §7.1 (tiled map median, seed-42 crossings) and §7.2.2 (settled GPU / arena). No budget, band or threshold moves; #374 and #378 keep the work (#379 settled by **I1–I2** on `2026-12-19`) |
| **D1** | The v8/v9 historical comparison is **abandoned** | §10.3, first row: no v8/v9 binary exists and the absolute v11 cost is the measurement that can inform a decision |
| **D2–D5** | LOD instrumentation and multi-distance validation are **deferred** | §10.3, second row; activity and CPU cost are measured (118,041 jobs), the triangle reduction / isolated GPU impact / transition quality stay `NOT_MEASURED`, tracked as #374 |
| **D6** | **Windows-only coverage** is accepted for this campaign | §9 and §10 item 10: Linux/macOS were not built or tested; the CPU-only boundary is exercised by CI |
| **D7** | The **capture harness provenance limitation** is accepted | §0: the exploration series was captured from `a01b051` plus an uncommitted edit that landed as `ab437c8`; byte-equality is not claimed |
| **E1** | The **known finishing defects are accepted** | §6.3 (contour terracing, prop speckle, snow ↔ volcanic/desert transitions); they stay a v4.x polish item in #375 |
| **E2** | The **human six-axis evaluation is official** | §6.2: mean **4.17/5**, minimum **4/5**; the agent self-assessment is kept as history only |
| **F1** | **Re-anchoring** the affected `VisualRegression` scenes is authorised | §6.4; harness only, no terrain-generation change |
| **F2** | **Regeneration** of the stale references is authorised after the new images are reviewed | §6.4; both modes, tolerances and invariants unchanged, dedicated commit |
| **G1–G4** | The **global in-game validation** is the functional human acceptance of the world; the exact protocol is **not attested** | §6.2 and §6.5: the session is not a scripted traversal, so no measurement or traversability claim is derived from it |
| **H1** | `a087248` is confirmed as the **engine revision of reference** | §0; every number is stamped with it |
| **H2** | The epic **closes after this finalisation** | §10.6 |
| **I1** (`2026-12-19`) | `stream_chunk_dispersed_pass2_reused_cache` stays tagged **`reference`** | §7.1 and §10 item 12 (issue #379): Phase A §4 calibrated the dispersed budget against `pass1_empty_cache` (`1.872 / 2.255` ms), not `pass2` (`1.843 / 2.143` ms); both passes stay reported |
| **I2** (`2026-12-19`) | Remaining `a087248` seed-42 CPU soft crossing **accepted as a documented deviation** (no threshold change) | §7.1 and §10 item 12 (issue #379): neither hard crossing reproduced in the repeat campaign; `micro_chunk_warm` p50 (`1.76–1.80` vs `1.75` ms soft / `2.10` ms hard) and borderline `micro_chunk_cold` p50 (`1.84–1.86` vs `1.85` ms soft) are accepted for `a087248` without changing thresholds or engine code. On `HEAD` (`76236d5`), PR #394 brings both inside the soft caps (`1.70 / 1.79` ms) |

### 10.6 Closing conditions

The dossier closes when the six conditions below hold. **All six hold** since
`2026-12-16`; the sixth was the last one, and it is a technical condition rather than a new
requirement:

| # | Condition | State |
| ---: | --- | --- |
| 1 | Every decision of §10.5 is recorded with its date, scope and reference | **met** — fixture + §10.5 |
| 2 | The five findings of the final review are fixed without widening the scope | **met** — CPU parser, fallback aggregation, technical-condition states, documentation, and the goldens re-anchored then regenerated (§6.4.1) |
| 3 | `Numeric gate: PASS` with the buckets, bands and tolerances unchanged | **met** |
| 4 | The human six-axis evaluation is official (≥ 4.0 mean, no axis < 3.5) | **met** — 4.17 / 4.0 |
| 5 | Every deferred item is tracked in its own issue and none blocks the epic | **met** — #369–#372, #374–#379, #381 |
| 6 | The `VisualRegression` reference set is green, or its deferral is an explicit recorded derogation | **met** — §6.4.1: two scenes re-anchored, 35 references regenerated on the validated revision in a dedicated commit, strict **35/35**, ctest smoke **PASS**; no tolerance, invariant or scene disabled |

---

## 11. Where things live

| Artifact | Path |
| --- | --- |
| v4 reference summary (32 windows, 3 perf seeds) | `tests/fixtures/worldgen-v4-baseline.json` |
| v4 target agreement (36 targets / 71 evaluations, 12 documented changes / 23 evaluations, 10 pending approvals, 2 methodology-unresolved, 2 regression guards, 32 audited §4 requirements) | `tests/fixtures/worldgen-v4-targets.json` |
| Contact-sheet layout tests (7–12 map layers) | `tests/test_worldgen_contact_sheet.py` |
| Analyzer CLI (`baseline`, `compare`, `targets`, `pack-sheet`) | `tests/worldgen_analyzer.py` |
| Target gate tests | `tests/test_worldgen_targets.py` |
| Re-anchored in-engine gallery | `tests/test_visual_regression.cpp` (`baselineViews`, `geologyViews`) |
| CI gates | `WorldgenTargets`, `WorldgenContactSheet`, `WorldgenV4TargetReport`, `WorldgenV3ToV4AB` in `tests/CMakeLists.txt` |
| v11 recapture (45 views, 7 manifests, provenance) | `docs/images/worldgen-v4-v11/` |
| v11 exploration samples (16 waypoints, 15 captured, 1 refused) | `docs/images/worldgen-v4-v11/exploration/` |
| WG-J6 benchmark campaign (12 raw reports, unchanged) | `docs/benchmarks/worldgen-v4-wg-j6/` |
| CPU campaign (§7.1: 3 JSON reports + 3 console captures) | `docs/benchmarks/worldgen-v4-cpu/` |
| Benchmark audit tool + tests (every §7.1 and §7.2 table is generated; `--check` fails on a stale block) | `tests/worldgen_benchmark_summary.py`, `tests/test_worldgen_benchmark_summary.py` |
| `VisualRegression` evidence (4 sheets, `scenes.csv`, provenance, resolution of §6.4.1) and the live reference set | `docs/images/worldgen-v4-vr/`, `tests/visual-references/` |
| Visual evidence | `docs/images/worldgen-v4-final/` |
| Per-phase galleries | `docs/images/worldgen-v4-{ecology,hydrology,geology,vegetation,landmarks,underground}/` |
