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

| State | Meaning |
| --- | --- |
| **Measured on the validated revision** | Produced from `a087248` (tree `a380c4e`): the analyzer fixtures, the gate verdicts, the §6.1 v11 recapture and exploration transect, the §7.2.1 benchmark repetitions, §9 suites. |
| **Historical capture** | Evidence produced by an earlier campaign and kept unchanged for the record: the phase galleries (v6–v10, §6.1), the §7.2 benchmark campaign (Phase J), the Phase J CPU numbers (§7.1). It supports the phase narrative; it is **not** evidence about version 11. |
| **Not measured** | The protocol has no measurement; a follow-up id is attached (§10.2). |
| **Awaiting a maintainer decision** | Measured and argued, never self-approved: relaxed thresholds (§4.2, §10.1), the GPU tradeoff (§7.2.1), the visual sign-off (§6.2) and the deferrals (§10.2). |

Environment for every number measured on this revision:

| Item | Value |
| --- | --- |
| Revision | `a087248` (`main`), tree `a380c4e` — the evidence worktree carried the identical tree |
| Generator | `TerrainGenerator::kGeneratorVersion = 11` (`src/Chunk/TerrainGenerator.hpp`) |
| Build | Release, Visual Studio 18 2026, MSVC 19.52.37029.0, 16-worker ThreadPool |
| OS | Windows 11 Pro 10.0.26300 |
| CPU | AMD Ryzen 7 9800X3D (8 cores / 16 threads) |
| GPU / driver | NVIDIA GeForce RTX 4070 Ti, driver 621.47, Vulkan 1.4.357 |
| Capture settings | `ft_vox_visual_tests --worldgen-<series> --camera-mode fixed`, 640×360, fixed cameras |
| Benchmark settings | `ft_vox --seed <s> --benchmark 15`: 1920×1080, view 512, front bias 0.3, VSync off, IMMEDIATE, 2 s warmup |

If generation **or** rendering changes after `a087248`, every row tagged "measured on
the validated revision" must be replayed: the fixtures, the v11 captures and the
benchmark reports are all stamped with that revision. A doc-only or test-only change
does not invalidate them.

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
- **10 relaxed thresholds await the maintainer** (listed in 4.2); the gate reports
  `Closure contract: NOT satisfied` for exactly that reason. The numeric gate
  passing is **not** an approval of any relaxation.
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

### 4.2 Relaxed thresholds — awaiting maintainer approval

`requires_approval: true` in the target document. Each row keeps the original §4
bar, the value measured at closure and the band the gate enforces until the
maintainer decides. They are **agent-recorded deviations, not approved derogations**;
`docs/worldgen-v4-final.md` §10 tracks the follow-up that would close each one.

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
| `pending_approval` | 10 | Threshold relaxed at closure (4.2) |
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

`Closure contract: NOT satisfied` therefore reflects five independent facts: 10
relaxations awaiting approval, 2 requirements whose objective cannot be demonstrated
by the metric that guards them (a passing guard is not a proof — **WG-J4**), 3
unmeasured requirements, 1 externally validated requirement and 4 requirements
reserved to the human visual rubric. The gate prints the unresolved ids beside that
verdict (`R9_PATCH_AREA_P50`, `R10_PATCH_AREA_P90`), so a passing numeric gate can
never be read as closure.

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
    it makes `Closure contract` unsatisfied while leaving the numeric gate
    independent. The two patch-area requirements are the only users.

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

**Exploration transect (ordinary landscapes)** — added in PR #373 because the
recapture above, like the phase galleries, is built from hand-picked anchor points
and therefore says little about ordinary terrain or about exploration. `--worldgen-exploration`
captures a transect whose positions come from the seed alone, chosen before any
observation: four waypoints per seed — W0 `(0, 0)` yaw 0, W1 `(+512, 0)` yaw 90,
W2 `(0, +1024)` yaw 180, W3 `(-1088, -1088)` yaw 0 — on the four Epic #338 seeds the
phase galleries never used (4217 and 863251 fixed, 9001 and 733199 held-out). The
camera is requested at `y = 0` in **adaptive** mode, which lifts it to the sampled
surface + 8 blocks (a standing eye line) with a −8° pitch: an ordinary landscape, not
a vista. [Directory](images/worldgen-v4-v11/exploration/) ·
[provenance](images/worldgen-v4-v11/exploration/capture_provenance.json) ·
[review sheet](images/worldgen-v4-v11/exploration/exploration_sheet.png).

| Result | Count | Detail |
| --- | ---: | --- |
| Captured | 15/16 | seeds 4217, 863251, 9001, 733199; manifest `generator_version` 11, `camera_mode` adaptive |
| Refused | 1 | `s863251_transect_sw1536`: camera inside a solid voxel at `(-1088, 78, -1088)` (a tree at the eye line). Kept as a recorded failure, not silently moved. |
| Biomes at the anchors | — | 7 of 16 anchors are `Ocean` (three seeds' origin or east waypoint), the rest Forest / Redwood Forest / Desert / Badlands / Jungle / Oasis |

What the transect shows, and what it does not:

- **Observation:** at eye level the contour terracing of §6.3 is far more visible than
  in the elevated vistas (`s4217_spawn_origin` shows regular staircases across a
  beach). This is the strongest argument yet that WG-J1 is a real polish item.
- **Observation:** the unmodified rule lands in vegetation once (the refused view) —
  a fair sign that an eye-line camera needs an occupancy doctrine before it is used
  at scale.
- **Not proven:** traversability. The earlier draft's phrase "no cliff-locked spawn"
  was justified by camera occupancy only, which proves nothing about walking; it is
  withdrawn below (§6.2). A walkability proof needs a headless move test, which is
  not part of this PR.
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

### 6.2 Rubric (Phase A §5.1, 1–5)

> **Status: agent self-assessment, not a human verdict.** The scores below were
> produced by the implementing agent from the committed captures. The Phase A
> closure bar requires a human reviewer; until that review happens the six-axis
> score is a *proposal*, the four `visual_rubric` requirements of §4.4 stay open and
> the closure contract stays unsatisfied. **Blocking for closure (WG-J7).**

| Axis | Score | Evidence for the score |
| --- | ---: | --- |
| 1 · Macro silhouette & horizon | **4** | Broad basins and long coastlines (regional coast sheet), distant glacier/volcanic ranges (`s1337_glacier_torrent`, `s42_volcanic_region`). Not 5: the fixed origins are polarised (100 % land or ≤ 25 % land), so few vistas show both a range and a coast. |
| 2 · Regional identity & transitions | **4** | One or two biome fields dominate a 2 km window (components 691 → 101/km², edge rate 17.6 % → 5.9 %), multi-minute regions. Not 5: transition bands are dithered (53 % single-sample patches) and read as speckle at close range. |
| 3 · Mountain, valley & cliff form | **3.5** | Connected ridges and plateaus (high-ground span 176 → 776 blocks on seed 1337), escarpments at regional scale (slope p95 1.25/1.38), several canyon-like river trenches. Penalised by **regular contour terracing** visible on grass and sand slopes (`s1337_rocky_coast`, `s42_badlands_cliff`) and by the absence of a dramatic exposed cliff face in the gallery. |
| 4 · Hydrology & coasts | **5** | Multi-order rivers widening downstream (`tributaries`, `meanders`), confluences, an estuary splitting around a bar with both arms at one stage (`s202607_estuary`), sealed lakes (`s42_regional_lake`), frozen channels, rocky coast, tarns. No floating, leaking or severed water observed in any view. |
| 5 · Flora, geology & surface | **3.5** | Composed stands with clearings, age/species variation and mangroves; coherent terracotta strata and five rock provinces. Penalised by **uniformly scattered rock/soil props** on snow and sand (they read as sprinkles) and by sharp snow↔volcanic/desert boundaries. |
| 6 · Exploration & wonder | **4** | Arches with continuous strata (`landmarks/arch_window`), basalt ridges, granite tors, giant lava chambers, cave lakes and ore veins; rare by construction (10.28 % of 4,096 regions carry a landmark). Not 5: the arch's banding reads slightly constructed and the underground evidence rests on six anchors. |

**Mean 4.0, minimum 3.5 on the agent's reading** — at the edge, not comfortably.
It is not a human verdict (§6.2 banner) and it does not close the aesthetic goal.
On the regenerated v11 evidence the agent observes no chunk/region seam, no grid
pattern and no generation-induced water leak in the 45 anchor views or the 15
exploration captures. Two claims that an earlier draft made are **withdrawn as
unproven**: "no cliff-locked spawn" (camera occupancy is not traversability — nothing
here walks a player) and "no red-flag disqualifier" as a verdict (only the human
reviewer can rule that out). The artefacts to watch — contour terracing, prop
speckle, snow ↔ volcanic/desert transitions (§6.3) — remain, and the reviewer decides
whether they are disqualifying or a v4.x polish item.

### 6.3 Artifacts worth fixing in a v4.x polish pass

1. Contour terracing on grass/sand slopes (large regular staircases).
2. Uniform speckle of exposed soil/rock/boulder props on snow and sand.
3. Bare-soil patches scattered across high summits.
4. Abrupt snow ↔ volcanic/desert boundaries (intentional in Phase D, but the most
   visible discontinuity in the gallery).

None of these is a contract violation; all are natural next tuning targets (WG-J1,
[#375](https://github.com/gkehren/ft_vox/issues/375)).

---

### 6.4 `VisualRegression` — 31 mismatches prepared for review

The suite fails on 31 of 35 scenes because the committed goldens predate the v9, v10
and v11 generator bumps. Each mismatch has `expected.png`, `actual.png`, `diff.png`,
`metrics.txt` and `errors.txt` under `build/visual-qa/<scene>/`; four composite
review sheets (expected | actual | diff) were inspected to classify them by eye, not
by the numbers alone. **Goldens are not regenerated here** — that waits for the
maintainer's approval, in its own commit.

| Classification | Scenes | Meaning |
| --- | ---: | --- |
| `EXPECTED_TERRAIN_CHANGE` | 28 | The actual frame shows different terrain under the fixed camera (different biome, relief, hydrology or cave cavity), with no shading artefact attributable to the renderer. |
| `POTENTIAL_RENDERING_REGRESSION` | 0 | None: no black frame, no missing water, no broken post chain was visible. |
| `UNDETERMINED` | 3 | `cave_basin`, `underwater`, `underwater_deep`: the actual frame is a large near-uniform region (blown-out cave, uniform cyan underwater), which can be terrain placement or an optic/fog change; needs a full-resolution look by the reviewer. |

<details>
<summary>Per-scene metrics (mean_abs / rms / hot-pixel ratio) and class</summary>

| Scene | mean_abs | rms | hot | Class |
| --- | ---: | ---: | ---: | --- |
| `aa_closeup` | 0.080 | 0.126 | 0.571 | EXPECTED_TERRAIN_CHANGE |
| `aa_closeup_off` | 0.082 | 0.132 | 0.573 | EXPECTED_TERRAIN_CHANGE |
| `aa_silhouette` | 0.203 | 0.302 | 0.709 | EXPECTED_TERRAIN_CHANGE |
| `aa_silhouette_off` | 0.208 | 0.313 | 0.694 | EXPECTED_TERRAIN_CHANGE |
| `auto_exposure_cave` | 0.033 | 0.085 | 0.194 | EXPECTED_TERRAIN_CHANGE |
| `auto_exposure_noon` | 0.182 | 0.263 | 0.674 | EXPECTED_TERRAIN_CHANGE |
| `cascade_transition` | 0.131 | 0.191 | 0.547 | EXPECTED_TERRAIN_CHANGE |
| `cave_basin` | 0.510 | 0.619 | 0.958 | UNDETERMINED |
| `cave_emissive` | 0.080 | 0.131 | 0.756 | EXPECTED_TERRAIN_CHANGE |
| `deep_cave_lake` | 0.036 | 0.077 | 0.203 | EXPECTED_TERRAIN_CHANGE |
| `fog_dry_sunset` | 0.475 | 0.511 | 0.990 | EXPECTED_TERRAIN_CHANGE |
| `fog_frost_dawn` | 0.145 | 0.219 | 0.551 | EXPECTED_TERRAIN_CHANGE |
| `item_entities` | 0.158 | 0.283 | 0.549 | EXPECTED_TERRAIN_CHANGE |
| `item_max_population` | 0.176 | 0.269 | 0.779 | EXPECTED_TERRAIN_CHANGE |
| `item_population` | 0.173 | 0.270 | 0.824 | EXPECTED_TERRAIN_CHANGE |
| `midnight` | 0.048 | 0.080 | 0.395 | EXPECTED_TERRAIN_CHANGE |
| `mob_lighting` | 0.299 | 0.392 | 0.919 | EXPECTED_TERRAIN_CHANGE |
| `noon_terrain` | 0.184 | 0.266 | 0.675 | EXPECTED_TERRAIN_CHANGE |
| `river_confluence` | 0.269 | 0.334 | 0.948 | EXPECTED_TERRAIN_CHANGE |
| `river_lake` | 0.255 | 0.347 | 0.921 | EXPECTED_TERRAIN_CHANGE |
| `river_mouth` | 0.231 | 0.319 | 0.723 | EXPECTED_TERRAIN_CHANGE |
| `river_steps` | 0.350 | 0.433 | 0.982 | EXPECTED_TERRAIN_CHANGE |
| `sunset` | 0.210 | 0.331 | 0.661 | EXPECTED_TERRAIN_CHANGE (frame obstructed by canopy) |
| `underwater` | 0.089 | 0.200 | 0.367 | UNDETERMINED |
| `underwater_deep` | 0.188 | 0.293 | 0.865 | UNDETERMINED |
| `water_cave_lava` | 0.099 | 0.151 | 0.766 | EXPECTED_TERRAIN_CHANGE |
| `water_cave_pool` | 0.071 | 0.103 | 0.495 | EXPECTED_TERRAIN_CHANGE |
| `water_deep_horizon` | 0.089 | 0.147 | 0.559 | EXPECTED_TERRAIN_CHANGE |
| `water_flight` | 0.014 | 0.032 | 0.111 | EXPECTED_TERRAIN_CHANGE |
| `water_shallow_grazing` | 0.149 | 0.235 | 0.693 | EXPECTED_TERRAIN_CHANGE |
| `water_shore` | 0.251 | 0.349 | 0.798 | EXPECTED_TERRAIN_CHANGE |

</details>

**Regeneration procedure, once approved** (not executed here): resolve the three
`UNDETERMINED` scenes first, then run
`ft_vox_visual_tests --update-references tests/visual-references <artifacts>` on the
validated revision, commit only the approved references in a dedicated commit, and
re-run the suite in comparison mode. The 45 anchor captures and the 15 exploration
captures are a different evidence set: approving them does **not** approve the
goldens.

## 7. Performance and resources against the Phase A budgets

### 7.1 CPU (`test_terrain --analyze-perf`, medians of 3 seeds, nearest-rank)

| Case | v3 baseline | v4 | Soft / hard budget | Verdict |
| --- | ---: | ---: | --- | --- |
| Chunk cold p50 | 1.48 ms | 1.68 ms | 1.85 / 2.25 | pass |
| Chunk warm p50 | 1.40 ms | 1.63 ms | 1.75 / 2.10 | pass |
| Dispersed p95 / p99 | 1.87 / 2.26 ms | 2.76 / 3.21 ms | 2.50 / 3.00 (soft), 3.10 / 3.75 (hard) | soft overrun, hard pass |
| Point `getBiomeAt` warm p50 / p95 | 3.5 / 4.2 µs | 4.4 / 6.2 µs | 6.0 / 8.0 (soft), 10 / 15 (hard) | pass |
| Point cold p95 | 58.7 µs | 57.6 µs | 90 / 150 µs | pass |
| Dense biome map p95 | 9.8 ms | 12.16 ms | 16 / 25 ms | pass |
| Tiled map (zoom 0.10) p95 | 710.8 / 684.8 ms | 963.7 / 983.2 ms | 950 (soft), 1,250 (hard) | soft overrun (+1.4 %), hard pass |
| Worker caches per worker | 52 KiB | 78,604 B | 256 / 512 KiB | pass |
| UI dense scratch cap | 10.16 MiB | 10.16 MiB | 14 / 16 MiB | pass |
| Analyzer peak RSS | 15.56 MiB | 16.61 MiB | — | +6.7 % |
| `fallbackPixels` in every map run | 0 | 0 | 0 | pass |

Per-chunk stage profile (seed 1337, 256 chunks): `noise2D` 0.147, aquifer 0.054,
erosion 0.015, base 3D 0.150, spaghetti 0.019, cavern 0.010, voxel fill 0.420,
ore 0.041, decoration 0.027, vegetation 0.089, border 0.186 ms → **1.559 ms/chunk**
(v3 1.48 ms, +5 %). The two soft overruns (dispersed p95/p99, tiled map) have been
carried since Phase E and are accepted tradeoffs: both stay inside the hard caps and
`fallbackPixels` is zero, i.e. the UI map still completes rather than degrading.

### 7.2 In-game (`ft_vox --benchmark 15`, 1920×1080, view 512, VSync off, IMMEDIATE)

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

**Seed 42 was the one budget question, and it is not settled.** The table above is
the historical Phase J campaign: seed `42` measured GPU avg **1.92 ms** (repeat 1.84)
and p95 **2.86 ms** against a hard cap of 1.85 / 2.75 ms, i.e. **+0.07 ms on the
average and +0.11 ms on p95** (an earlier draft said +0.7 ms). §7.2.1 replays the
measurement on the validated revision, in two regimes, and the answer depends on the
regime.

#### 7.2.1 Benchmark repetitions on the validated revision (WG-J6)

Nine passes, all `ft_vox` on revision `a087248` (the benchmarks print the tree-equal
pre-squash SHA `658f948f3b70`, see §7.2.2), reports committed verbatim under
[`docs/benchmarks/worldgen-v4-wg-j6/`](benchmarks/worldgen-v4-wg-j6/). Settings:
1920×1080, view 512, front bias 0.3, VSync off, IMMEDIATE, 16-worker pool.

| Pass | Seed | Regime | GPU avg / p95 | GPU p99 | Frame avg | p95 / p99 | Worst | >33.3 ms | Chunks | `indirect.peak` | Arena | Final queue |
| --- | ---: | --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | --- |
| 1 | 42 | contract (2 s warmup) | 1.499 / 1.821 | 2.039 | 1.838 | 3.734 / 4.093 | 4.63 | 0 | 2,561 | 11,900 | 318 MB | 1,583 |
| 2 | 42 | contract, repeat | 1.468 / 1.825 | 1.909 | 1.831 | 3.744 / 4.221 | 25.28 | 0 | 2,566 | 11,992 | 321 MB | 1,577 |
| 3 | 42 | contract, repeat | 1.459 / 1.807 | 1.869 | 1.787 | 3.631 / 3.961 | 5.07 | 0 | 2,614 | 11,976 | 324 MB | 1,560 |
| 4 | 42 | 1024 switch, 60 s | 3.095 / 4.847 | 4.924 | 3.691 | 9.777 / 10.866 | 13.30 | 0 | 18,313 | 56,775 | 1,818 MB | 0 |
| 5 | 1337 | contract, control | 0.932 / 1.223 | 1.248 | 1.223 | 2.426 / 2.695 | 4.57 | 0 | 3,445 | 9,269 | 191 MB | 920 |
| 6 | 863251 | contract, control | 0.793 / 0.994 | 1.140 | 1.082 | 2.127 / 2.391 | 2.79 | 0 | 3,766 | 7,644 | 156 MB | 827 |
| 7 | 42 | settled (30 s warmup, 60 s) | **2.111 / 2.437** | 2.580 | 2.495 | 5.133 / 5.510 | 6.35 | 0 | 4,659 | 19,177 | **754 MB** | **0** |
| 8 | 42 | settled, repeat | **2.116 / 2.441** | 2.559 | 2.498 | 5.130 / 5.468 | 6.45 | 0 | 4,659 | 19,177 | **754 MB** | 0 |
| 9 | 42 | initial load (0 warmup) | 1.367 / 1.695 | 1.806 | 1.695 | 3.416 / 3.805 | 11.61 | 0 | 2,129 | 11,229 | 283 MB | 1,876 |
| 10 | 1337 | settled, control | 1.146 / 1.399 | 1.440 | 1.397 | 2.868 / 3.173 | 3.91 | 0 | 4,647 | 13,303 | 341 MB | 10 |
| 11 | 863251 | settled, control | 0.897 / 1.115 | 1.215 | 1.126 | 2.384 / 2.632 | 4.66 | 0 | 4,641 | 8,972 | 218 MB | 2 |

Regimes are not interchangeable, and the report now says which one each number
belongs to:

- **Contract regime** (`--benchmark 15`, the Phase A scenario, 2 s warmup): the
  measurement ends while the stream queue still holds ~1,500 pending loads, so it
  describes the *transition*, not a settled flight.
- **Settled regime** (`--benchmark 60 --benchmark-warmup 30`): the queue drains to
  **0** and residency grows to ~4,650 chunks as the flight covers more ground. This
  is the honest steady-state view, and it is reproducible (2.111 vs 2.116 ms).
- **Initial-load regime** (`--benchmark-warmup 0`): the measured window includes the
  first load; residency and arena are *lower* (283 MB) because less world exists yet.
- **1024 switch** (`--benchmark 60 --benchmark-view-switch 1024`): the one-shot
  switch at 25 %; the queue drains during the following 45 s, so the pass brackets a
  transition and a settled 1024 flight **without splitting them** — the report has no
  per-phase counters, so no steady-state-1024-only number exists (`NOT_MEASURED`).

#### 7.2.2 Budget audit — every available metric against the Phase A budgets

Budgets from `docs/benchmarks/issue-339-worldgen-v3-baseline.md`. `PASS` / `SOFT` /
`HARD` = `PASS`, `SOFT_CAP_EXCEEDED`, `HARD_CAP_EXCEEDED`; `N/A` = the budget does not
apply to that scenario; `NOT_MEASURED` = the harness cannot produce it.

| Metric | Soft / hard | 42 contract | 42 settled | 42 @1024 | 1337 settled | 863251 settled | Status |
| --- | --- | ---: | ---: | ---: | ---: | ---: | --- |
| GPU avg | 1.50 / 1.85 ms | 1.459–1.499 | **2.111–2.116** | **3.095** | 1.146 | 0.897 | **HARD at settled 42 and @1024**, PASS on controls |
| GPU p95 | 2.20 / 2.75 ms | 1.807–1.825 | **2.437–2.441** | **4.847** | 1.399 | 1.115 | **SOFT at settled 42**, HARD @1024 |
| Frame p95 | 7.50 / — ms | 3.63–3.74 | 5.13 | 9.78 | 2.87 | 2.38 | **HARD @1024 (9.78 > 7.50)**, soft budget not defined for settled 42 (5.13 < 7.50) |
| Frame p99 | 12.50 / — ms | 3.96–4.22 | 5.47–5.51 | 10.87 | 3.17 | 2.63 | PASS everywhere |
| Frames > 33.3 ms | ≤ 2 | 0 | 0 | 0 | 0 | 0 | PASS |
| TerrainGen worker | 3.10 / 3.75 ms | 1.95–2.01 | 1.95–2.01 | 1.96 | 1.17 | 1.11 | PASS |
| MeshBuild worker | 5.50 / 6.20 ms | 1.93–2.06 | 1.93–2.06 | 1.94 | 1.34 | 1.35 | PASS |
| Arena high-water | 300 / 400 MB | 318–324 | **754** | **1,818** | 341 | 218 | **SOFT everywhere on 42 and 1337, HARD at settled 42 and @1024** |
| Staging failures / pool rejections | 0 | 0 / 0 | 0 / 0 | 0 / 0 | 0 / 0 | 0 / 0 | PASS |
| MeshLOD jobs | — | 0 | 0 | 0 | 0 | 0 | **NOT_MEASURED** (see below) |

- **The memory soft cap is exceeded in every settled pass** (754 MB on seed 42,
  341 MB on 1337, 218 MB on 863251 against 300 MB) and the **hard cap on seed 42**.
  The contract-regime table in §7.2 hid this because its window ends mid-stream.
- **The GPU hard cap on the average is exceeded in the settled seed-42 regime**
  (2.111 / 2.116 against 1.85) but not in the contract regime. Both are reported;
  neither is presented as the other.
- **LOD is not exercised at all**: `MeshLOD n=0` in all eleven passes. The LOD
  threshold is `2 × minRenderDistance` = 384 blocks (`RenderWorldBridge.cpp`), and no
  pass recorded a single LOD job — so this evidence says **nothing** about LOD cost or
  quality, and nothing here is inferred from those zero counters.
- **The 1024 scenario is exploratory**: it is not the Phase A scenario and the
  budgets are quoted only to show the scale, not as a pass/fail for that setting.
- **No threshold is changed and no derogation is granted.** The proposal is to keep
  the Phase A budgets as written and treat the settled-regime exceedance as a
  renderer item tracked in Rendering V2 (§10.3, issue link); the maintainer may
  instead accept a quantified derogation for seed 42 (§10.4).

#### 7.2.3 Geometry counters — what they actually mean

The `mesh.*` counters are **cumulative over the measured window**, not per frame and
not resident: `WorkloadTelemetry` adds them per mesh sample
(`data.opaqueVertices += s.opaqueVertices`). On seed 42 the contract regime generated
**72.0–73.4 M opaque vertices** (72.2 / 73.4 M in the settled runs) against 24.9 M on
1337 and 23.7 M on 863251, with `MeshBuild` at 1.93–2.06 ms/job. That is *geometry
generated during the run*, an indicator of how much terrain was meshed, and it is
normalised by the job count in the table above. It is **not** geometry submitted per
frame and **not** a GPU load figure: no causal link between this counter and the GPU
time is claimed here.

#### 7.2.4 Benchmark provenance and reproducibility

The raw reports print `Revision: 658f948f3b70`, not `a087248`. Both commits have the
**same tree**, so the metrics belong to the validated revision:

```
$ git rev-parse 658f948f3b70^{tree}   # a380c4e6975cec32c17b9dbeb6c89a1bc1de72ba
$ git rev-parse a087248^{tree}        # a380c4e6975cec32c17b9dbeb6c89a1bc1de72ba
$ git diff --exit-code 658f948f3b70 a087248   # exit 0, no output
```

`658f948` is the last commit of the PR-branch before the squash merge; `a087248` is
that merge on `main`. The binaries were built from that tree in Release
(`cmake --build build --config Release`, MSVC 19.52.37029.0, VS 18 2026, 16-worker
pool) and the raw reports are kept byte-for-byte as printed, including their SHA.
Reproduction of any row:

| Pass | Command |
| --- | --- |
| 1–3, 5, 6 | `ft_vox --seed <42\|1337\|863251> --benchmark 15` |
| 7, 8, 10, 11 | `ft_vox --seed <42\|1337\|863251> --benchmark 60 --benchmark-warmup 30` |
| 9 | `ft_vox --seed 42 --benchmark 15 --benchmark-warmup 0` |
| 4 | `ft_vox --seed 42 --benchmark 60 --benchmark-view-switch 1024` |

Parameters that matter and are fixed by the engine defaults rather than by flags:
resolution 1920×1080, **initial** view distance 512 (there is **no** `--view-distance`
flag; only the one-shot `--benchmark-view-switch`), front bias 0.3, VSync off,
IMMEDIATE present mode, warmup 2 s unless overridden, `--benchmark-warmup` cannot
exceed `--benchmark`, 16-worker pool, default graphics preset and resource pack, LOD
configuration as compiled (threshold 384 blocks, never reached in these runs).

Terminology: passes 2, 3, 8 and 11 are **subsequent process runs**, not "warm
repeats" — each pass is a fresh process, so only the OS page cache and the GPU
driver's shader cache carry over; the generator's own caches do not. Pass 1 follows
the capture run, so its shader cache was already warm.


`--benchmark` flies a scripted path, so cross-version deltas also include eight
merged engine changes since the v3 capture; the CPU-side worldgen numbers in §7.1
are the isolated comparison.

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
| Visual goldens | `VisualRegression` runs against the committed references; no golden image changed in this PR (the worldgen gallery is opt-in and writes to a caller-chosen directory). |
| Baseline fixtures | The v4 summary is committed **new**; the v3 fixture is untouched, so the A/B stays reproducible. |

---

## 9. Executed validation

Windows 11 / MSVC 14.52 Release, `ctest --test-dir build -C Release -j 4`:
**81 passed, 2 skipped, 1 failed of 84** (137 s wall). The one new test is
`WorldgenContactSheet`, added with the review hardening.

- **Skipped:** `VulkanValidationErrorReporting` (no `VK_LAYER_KHRONOS_validation`
  installed on this machine) and `PostResizeFormats` (harness skip).
- **Failed:** `VisualRegression` — 31 of 35 scenes mismatch. This is **pre-existing at
  HEAD, not caused by this PR**: the committed goldens were last refreshed in
  `6db6387` (14 commits back), before the v9, v10 and v11 generator bumps, so they
  cannot match terrain generated by version 11. The PR touches neither the goldens
  nor the `VisualRegression` scene path — only the opt-in `--worldgen-*` view arrays.
  Refreshing 31 goldens is a separate, explicitly approved visual pass (WG-J7).

The suites that matter for this phase are:

| Group | Tests |
| --- | --- |
| Worldgen & calibration | `TerrainGeneration`, `WorldgenAnalyzer`, `WorldgenComparator`, `WorldgenGeography`, `WorldgenRelief`, `WorldgenTargets`, `WorldgenContactSheet`, `WorldgenV4TargetReport`, `WorldgenV3ToV4AB`, `BiomeMapGeneration`, `CoreIncludeGuard` |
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
| `python tests/test_worldgen_targets.py` | 65/65 OK |
| `python tests/test_worldgen_contact_sheet.py` | 11/11 OK |
| `python tests/test_worldgen_comparator.py` | 26/26 OK |
| `python tests/test_worldgen_geography.py` | 3/3 OK |
| `python tests/test_worldgen_relief.py` | 6/6 OK |
| `python tests/worldgen_analyzer.py targets tests/fixtures/worldgen-v4-baseline.json` | `exit 0` — 71/71 required, 23/23 documented (74 `PASS_ORIGINAL_TARGET`, 16 `PASS_DOCUMENTED_DEVIATION`, 4 `PASS_NON_REGRESSION`), `Numeric gate: PASS`, `Closure contract: NOT satisfied` |
| `python tests/worldgen_analyzer.py targets tests/fixtures/worldgen-v3-baseline.json` | `exit 2` — refused (incomplete summary), as required |
| `python tests/worldgen_analyzer.py compare …v3… …v4… --allow-partial` | `exit 0`, `PARTIAL`, 536 warnings, all missing Phase E/J aggregate metrics; no window, perf-seed or bucket loss |
| `ctest --test-dir build -C Release -R Worldgen` | 8/8 passed |
| `ctest --test-dir build -C Release -R "Worldgen|TerrainGeneration|CoreIncludeGuard"` | 10/10 passed |
| `ctest --test-dir build -C Release -j 4` | 81 passed, 2 skipped, 1 failed of 84 — the failure is `VisualRegression` (31/35 scenes, stale goldens, §10.2) |

Linux and macOS were **not** exercised for this revision.

### 9.2 The gate itself

The gate itself is exercised by `python tests/worldgen_analyzer.py targets` on the
committed reference summary (`exit 0`) and on the v3 summary (`exit 2`, incomplete),
by `python tests/test_worldgen_targets.py` (65 tests: protocol completeness, biome
coverage validation, objective/band semantics, guard/audit mapping, document
validation, exit codes) and
by `python tests/test_worldgen_contact_sheet.py` (11 tests: 7–12 layer packing). The
v3→v4 A/B run stays available and partial, and a regression test pins that partial
mode reports a lost window, perf seed or aggregate bucket instead of hiding it. Cross-platform: the full matrix
was executed on Windows x64 only for this phase — Linux and macOS were **not** run
here, and that is recorded as a limitation rather than claimed.

---

## 10. Limitations and tracked follow-ups

1. **GPU on the densest seed** (§7.2.1) — the historical +0.07 / +0.11 ms over the
   cap did **not** reproduce in three repetitions on the validated revision; the
   view-distance-switch scenario does exceed it. Decision requested: accept the
   historical tradeoff, or track the switch scenario as a renderer item. **WG-J6**.
2. **Terracing and prop speckle** (§6.3) — the two visual artifacts behind the 3.5
   scores, and much more visible at eye level in the exploration transect; a v4.x
   tuning pass. **WG-J1**, [#375](https://github.com/gkehren/ft_vox/issues/375).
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
9. **Human visual sign-off (WG-J7)** — the rubric in §6.2 is an agent
   self-assessment, not a human verdict. All 45 views have now been recaptured on
   version 11 (§6.1) with machine-written manifests, so the reviewer has version-11
   evidence to score. The four `visual_rubric` requirements of §4.4 stay open until
   that review, and so does the `Closure contract` line. **WG-J7** also owns the 31
   stale `VisualRegression` goldens: they are not regenerated here, and they must be
   regenerated with `--update-references` in one reviewed commit **after** the human
   pass approves the images.
10. **Cross-platform execution** — Linux/macOS were not built or tested for this
   closure; the CPU-only boundary is exercised by CI (`cpu-boundary.yml`).
11. **`--benchmark` comparability** — the scripted flight includes eight merged
    engine changes since the v3 capture; only §7.1 isolates worldgen cost.

### 10.1 The ten relaxed thresholds — decision sheet

Each row quotes the Phase A §4 bar, the value measured at closure (fixed / held-out
where both exist) and the band the gate enforces today. **None of them is approved**;
the numeric gate passing is not an approval. Proposed wording, to be settled by the
maintainer:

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
than tune a metric: they are marked as decisions, not as small gaps. Every other row
is a metric-level tradeoff whose follow-up would restore the original bar.

### 10.2 Four statuses for the §4 requirements

| Status | Requirements |
| --- | --- |
| **Demonstrated** | 12 `required` (71 bucket evaluations) + the 3 documented changes that sit back inside the original bar (`local_slope_p95` fixed, `cave_air_volume` held-out, `desert_share` fixed) |
| **Deviation to accept or reject** | the 10 rows of §10.1 |
| **Deferral to approve** | R3/R4 landform extent (**WG-J8**, [#371](https://github.com/gkehren/ft_vox/issues/371)), R17 lowland slope p50 (**WG-J9**, [#372](https://github.com/gkehren/ft_vox/issues/372)), R9/R10 patch areas (**WG-J4**, [#369](https://github.com/gkehren/ft_vox/issues/369), guarded by one-sided floors only), R24 rasterized connectivity (**WG-J5**, [#370](https://github.com/gkehren/ft_vox/issues/370), proven by `TerrainGeneration::testReachConnectivity`, never by the protocol's 0 tested links) |
| **Blocking** | the human six-axis visual verdict (§6.2, **WG-J7**), and the `VisualRegression` goldens until that verdict approves them |

The gate and this table must agree: `Numeric gate: PASS` with
`Closure contract: NOT satisfied` is the expected state until the deviations and the
deferrals are decided and the human verdict exists. Nothing in this report upgrades a
deferral to a demonstration.

### 10.3 Phase G measurements deferred to Phase J

Issue #348 recorded three Phase G deferrals. Their status on the validated revision:

| Deferral | Status | Evidence / gap |
| --- | --- | --- |
| Standalone v8 vs v9 mesh throughput and vertex/index buffers on dense forest windows | **partially covered** | No v8/v9 binary exists in the tree any more; the *absolute* v11 cost is measured instead: MeshBuild 1.93–2.06 ms/job and 72.0–73.4 M cumulative opaque vertices on seed 42 vs 1.34–1.35 ms and ~25 M on 1337 (§7.2.1, §7.2.3). A true v8-vs-v9 replay needs both historical commits rebuilt and is **not reproducible from the current tree** — recorded, not inferred. **No replay is proposed**: v9 is two versions behind the released generator, so the absolute v11 number is the one that can inform a decision; rebuilding the pair would cost a full harness run for a comparison that no longer gates anything. |
| Multi-distance GPU draw/triangle/LOD budgets under streaming movement | **partially covered** | Only one dynamic switch (512 → 1024 at 25 %) and only the 512 static distance are measurable: there is no `--view-distance` flag, so static 256 and static 1024 runs would need an engine change. The 1024 pass brackets a transition and a settled flight without splitting them (`q=0` at the end, but no per-phase counters), and **no LOD job ran in any pass**, so LOD cost and quality are `NOT_MEASURED`. Steady-state cost at 512 is measured separately (30 s warmup, queue drained): §7.2.1–7.2.2. Follow-up: [#374](https://github.com/gkehren/ft_vox/issues/374). |
| Full cross-version comparative visual calibration across the integrated biome suites | **partially covered** | The v11 recapture (§6.1) gives the integrated suites on the final generator; the cross-version comparison exists only as the historical galleries, labelled by landscape type, and needs the human pass (§6.2) to be scored. |

### 10.4 Decision requested from the maintainer

One block, in this order: (1) accept or reject the ten thresholds of §10.1, naming
the two identity rows separately; (2) approve or reject the four deferrals of §10.2,
now tracked as #369 (WG-J4), #370 (WG-J5), #371 (WG-J8) and #372 (WG-J9) with their
expected outcomes and acceptance criteria; (3) rule on the steady-state GPU and memory item of
§7.2.2: the settled seed-42 flight exceeds the GPU-average hard cap (2.111 vs 1.85 ms)
and the arena hard cap (754 vs 400 MB) while the contract-regime window stays inside
them — choose between keeping the budgets and scheduling the renderer work, or
accepting a quantified derogation for seed 42 (no threshold is changed either way); (4) score the six axes of §6.2 on the v11 captures and
decide whether the 31 stale `VisualRegression` goldens may be regenerated, in which
case that regeneration lands as its own commit after the approval; (5) confirm the
validated SHA `a087248` is the one to close on. Until (1)–(4) are answered, #348
stays open and this report intentionally does not say the contract is satisfied.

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
| v11 exploration transect (16 waypoints, 15 captured, 1 refused) | `docs/images/worldgen-v4-v11/exploration/` |
| WG-J6 seed-42 repetitions (6 reports) | `docs/benchmarks/worldgen-v4-wg-j6/` |
| Visual evidence | `docs/images/worldgen-v4-final/` |
| Per-phase galleries | `docs/images/worldgen-v4-{ecology,hydrology,geology,vegetation,landmarks,underground}/` |
