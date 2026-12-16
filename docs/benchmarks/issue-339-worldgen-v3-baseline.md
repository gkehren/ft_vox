# Issue #339 — World Generation v3 CPU & GPU Performance Baseline and v4 Budgets

Authoritative performance and memory baseline for **Epic #338 (World Generation v4)** captured on terrain generator **v3** (`kGeneratorVersion = 3`, diagnostic **schema v2**, nearest-rank quantiles).

---

## 1. Environment & Methodology

- **Machine:** Windows 11, x64, 16-worker ThreadPool, **NVIDIA GeForce RTX 4070 Ti** (Vulkan API 1.4.357, VMA, `multiDrawIndirect=yes`)
- **Build:** MSVC 14.52 Release (`/O2 /W4`), vcpkg toolchain
- **Quantile convention (schema v2):** All latency percentiles use the **nearest-rank** method ($\text{idx} = \lceil p \cdot N \rceil - 1$, clamped to $[0, N-1]$), preventing underestimation of high percentiles on small sample counts. Every case exports `count`, `p95_representative` ($N \ge 20$), and `p99_representative` ($N \ge 100$).
- **CPU harness (`test_terrain --analyze-perf`, schema v2):**
  - **A. Strict cache microbenchmarks (`micro_cache`):** Identical seed, identical coordinates, and identical reusable buffers; `TerrainGenerator::resetDiagnosticCaches()` (cold) and pre-warming (warm) happen strictly **outside** timed sections (`N = 100` chunks, `N = 500` point queries -> both `p95` and `p99` representative).
  - **B. Representative streaming passes (`streaming`):** 16×16 (`N = 256` chunks) adjacent and dispersed (stride 31 = 496 blocks) traversals — pass 1 starting from an empty drainage cache, pass 2 with the cache reused.
  - **C. Map / region benchmarks (`map_region`):** `256×256` maps across zooms `1.0` (dense), `0.25` (tiled), and `0.10` (tiled) with **pre-warmed** scratch/output allocations to isolate cache vs allocation costs, `N = 20` iterations (`p95` representative; `p99` flagged as low-N), checking every return status and aggregating `denseTiles` / `fallbackPixels` / `peakScratchBytes` across all iterations.
- **Graphical streaming harness (`ft_vox --seed <S> --benchmark 15`):** `1920×1080`, view distance `512`, VSync off (`IMMEDIATE`), bundled resource pack, validation off, 2 s warmup + 15 s measured flight per seed (`1337`, `42`, `863251`). Raw reports remain local in gitignored `benchmark-results/` per `docs/benchmarks/README.md`.

*(Note: differences vs the initial PR #359 draft numbers reflect the schema v2 methodological fixes — strict identical-coordinate cold/warm isolation, nearest-rank percentiles, and `N = 20` map iterations — not any change to v3 terrain generation.)*

---

## 2. CPU Single-Threaded Baseline (`test_terrain --analyze-perf`, schema v2)

### 2.1 Strict Cache Microbenchmarks (identical coordinates; cold vs warm)

| Case (`N`) | Seed 1337 (p50 / p95 / p99) | Seed 42 (p50 / p95 / p99) | Seed 863251 (p50 / p95 / p99) | Cross-Seed Median p50 / p95 / p99 |
| --- | ---: | ---: | ---: | ---: |
| `micro_chunk_cold` (`N=100`, ms/chunk) | 1.514 / 1.780 / 1.909 | 1.461 / 1.712 / 1.896 | 1.479 / 1.855 / 2.158 | **1.479 / 1.780 / 1.909** |
| `micro_chunk_warm` (`N=100`, ms/chunk) | 1.440 / 1.693 / 1.839 | 1.392 / 1.669 / 1.858 | 1.399 / 1.775 / 1.999 | **1.399 / 1.693 / 1.858** |
| `micro_point_getBiomeAt_cold` (`N=500`, µs) | 45.2 / 58.7 / 64.7 | 47.7 / 61.6 / 67.2 | 46.3 / 58.0 / 125.5 | **46.3 / 58.7 / 67.2** |
| `micro_point_getBiomeAt_warm` (`N=500`, µs) | **3.5 / 4.1 / 4.4** | **3.5 / 4.6 / 5.4** | **3.4 / 4.2 / 5.0** | **3.5 / 4.2 / 5.0** |
| `micro_point_getTerrainSample_cold` (`N=500`, µs) | 45.9 / 59.6 / 66.5 | 46.4 / 58.3 / 65.9 | 46.1 / 56.8 / 62.9 | **46.1 / 58.3 / 65.9** |
| `micro_point_getTerrainSample_warm` (`N=500`, µs) | **3.4 / 4.3 / 5.3** | **3.4 / 4.1 / 4.4** | **3.3 / 4.1 / 4.6** | **3.4 / 4.1 / 4.6** |

**Key finding:** On exact identical coordinates, warm drainage cache accelerates full chunk generation by **~5%** (`1.48 → 1.40 ms` p50) and accelerates point queries by **~13.2×** (`46.3 → 3.5 µs` p50) because cold point queries trigger unbatched `GenSingle2D` relief evaluations over surrounding 80-block drainage cells. Any Phase E regional drainage replacement must bound worst-case cold point fan-out.

### 2.2 Representative Streaming Traversals (`16×16`, `N=256` chunks, ms/chunk)

| Streaming Case | Seed 1337 (p50 / p95 / p99) | Seed 42 (p50 / p95 / p99) | Seed 863251 (p50 / p95 / p99) | Cross-Seed Median p50 / p95 / p99 |
| --- | ---: | ---: | ---: | ---: |
| `stream_chunk_adjacent_pass1_empty_cache` | 1.663 / 2.065 / 2.212 | 1.419 / 2.087 / 2.242 | 1.012 / 1.166 / 1.232 | **1.419 / 2.065 / 2.212** |
| `stream_chunk_adjacent_pass2_reused_cache` | 1.629 / 2.054 / 2.264 | 1.408 / 1.680 / 2.015 | 0.995 / 1.139 / 1.199 | **1.408 / 1.680 / 2.015** |
| `stream_chunk_dispersed_pass1_empty_cache` | 1.493 / 1.872 / 2.255 | 1.481 / 2.085 / 2.372 | 1.458 / 1.793 / 1.862 | **1.481 / 1.872 / 2.255** |
| `stream_chunk_dispersed_pass2_reused_cache` | 1.535 / 2.222 / 2.549 | 1.461 / 1.801 / 1.959 | 1.471 / 1.843 / 2.143 | **1.471 / 1.843 / 2.143** |

*(Seed `863251` around `(0,0)` has substantial ocean cover, lowering adjacent chunk cost to ~1.00 ms/chunk; dispersed stride-31 spans 7.9 km and reflects the true multi-biome median of ~1.47–1.48 ms/chunk.)*

### 2.3 Map / Region Queries (`256×256` maps, `N=20` iterations, ms/map, `fallbackPixels = 0` on all iterations)

| Map Case (`p95` representative; `p99` low-N) | Seed 1337 (p50 / p95 / max) | Seed 42 (p50 / p95 / max) | Seed 863251 (p50 / p95 / max) |
| --- | ---: | ---: | ---: |
| `map_biome_256_zoom1.0_dense` (cold / warm) | 10.67 / 11.00 / 11.06 · 10.28 / 11.17 / 13.27 | 9.56 / 9.77 / 10.01 · 9.46 / 9.60 / 9.72 | 9.19 / 9.53 / 9.82 · 9.15 / 9.56 / 9.86 |
| `map_biome_256_zoom0.25_tiled` (cold / warm) | 116.48 / 122.56 / 126.10 · 116.61 / 120.21 / 121.43 | 119.02 / 126.02 / 128.26 · 124.60 / 139.10 / 142.52 | 113.87 / 118.11 / 118.98 · 116.56 / 129.76 / 132.38 |
| `map_biome_256_zoom0.10_tiled` (cold / warm) | 657.77 / 710.81 / 713.62 · 712.19 / 814.74 / 818.32 | 676.30 / 750.22 / 785.08 · 665.84 / 684.78 / 686.48 | 659.37 / 668.03 / 669.05 · 660.08 / 672.74 / 678.10 |
| `map_sample_256_zoom1.0_dense` (cold / warm) | 11.26 / 13.04 / 13.21 · 11.10 / 11.65 / 11.82 | 10.61 / 10.93 / 11.21 · 10.45 / 10.73 / 10.91 | 10.32 / 11.47 / 12.27 · 10.20 / 10.89 / 11.52 |
| `map_sample_256_zoom0.10_tiled` (cold / warm) | 668.92 / 694.20 / 705.10 · 664.15 / 682.10 / 691.40 | 669.12 / 682.41 / 735.04 · 665.51 / 675.99 / 676.43 | 663.78 / 673.66 / 678.00 · 660.25 / 672.87 / 679.56 |

### 2.4 CPU Memory Footprint (Exact Bounds + OS Peak RSS)

| Structure | Baseline Size |
| --- | ---: |
| Drainage cache per worker (`32×32` entries) | **52 KiB** (53,248 B) |
| `BiomeRegionScratch` tiled retention cap (`132² × 10 × 4 B`) | **680.6 KiB** (696,960 B) |
| `BiomeRegionScratch` dedicated UI dense cap (`516² × 10 × 4 B`) | **10.16 MiB** (10,650,240 B) |
| Reusable `ChunkGenerationTarget` buffers (voxels + borders + columns) | **85 KiB** (87,040 B) |
| Analyzer process peak RSS / working set (`GetProcessMemoryInfo`) | **15.56 MiB** (16.31 MB) |

---

## 3. In-Game Vulkan Streaming, Mesh & Frame Baseline (RTX 4070 Ti)

Captured via `ft_vox.exe --seed <S> --benchmark 15` (`1920×1080`, `ViewDist = 512`, `VSync = off`). Note that the aggregate benchmark score (`9735–9803 / 10000`, Grade S) is near saturation and **must not** be used alone to judge regressions; track the underlying CPU/GPU/worker/memory metrics below.

| Metric | Seed 1337 | Seed 42 | Seed 863251 | 3-Seed Median |
| --- | ---: | ---: | ---: | ---: |
| Frame avg / p50 / p95 / p99 (ms) | 2.29 / 1.77 / 4.98 / 8.32 | 2.50 / 1.89 / 5.83 / 9.95 | 2.56 / 1.91 / 6.15 / 10.75 | **2.50 / 1.89 / 5.83 / 9.95** |
| Frames > 16.7 ms / > 33.3 ms | 10 / 0 | 10 / 2 | 16 / 0 | **10 / 0** |
| Streaming CPU avg (ms) | 1.33 | 1.54 | 1.65 | **1.54** |
| Record CPU avg / p95 / p99 (ms) | 0.34 / 0.70 / 1.47 | 0.37 / 0.85 / 1.88 | 0.38 / 0.96 / 2.08 | **0.37 / 0.85 / 1.88** |
| **TerrainGen worker avg (ms/job)** | **2.48** (n=8,128) | **2.49** (n=7,940) | **2.36** (n=7,960) | **2.48** |
| **MeshBuild worker avg (ms/job)** | **4.54** (n=7,178) | **4.60** (n=6,863) | **4.83** (n=6,863) | **4.60** |
| LightCache worker avg (ms/job) | 2.34 (n=1,402) | 2.43 (n=1,350) | 2.54 (n=1,337) | **2.43** |
| GPU frame avg / p95 / p99 (ms) | 1.26 / 1.80 / 2.18 | 1.15 / 1.73 / 2.06 | 1.06 / 1.62 / 2.03 | **1.15 / 1.73 / 2.06** |
| GPU Shadow / Opaque avg (ms) | 0.25 / 0.55 | 0.22 / 0.49 | 0.18 / 0.40 | **0.22 / 0.49** |
| Peak active chunks / draw chunks | 2,113 / 666 | 2,114 / 652 | 2,120 / 652 | **2,114 / 652** |
| `indirect.commands.peak` | 10,278 | 10,212 | 9,049 | **10,212** |
| Shared arena pages peak / high-water (MB) | 5 / 201.3 MB | 5 / 208.2 MB | 5 / 192.7 MB | **5 / 201.3 MB** |
| `staging.failures` / `pool.rejected` | 0 / 0 | 0 / 0 | 0 / 0 | **0 / 0** |
| *(Informational only)* Aggregate score | 9803 (S) | 9758 (S) | 9735 (S) | 9758 (S) |

---

## 4. Explicit Epic #338 Performance & Memory Budgets (Phases B–J)

Recalibrated to the schema v2 nearest-rank baseline. Crossing a **soft budget** requires an explicit optimization note in the PR; crossing a **hard cap** blocks merge unless justified with A/B visual/architectural evidence and explicitly approved.

| Metric | v3 Baseline (median, nearest_rank) | v4 Soft Budget (warn) | v4 Hard Cap (must justify/approve) |
| --- | ---: | ---: | ---: |
| **Chunk micro cold / warm p50** (`N=100`) | 1.48 / 1.40 ms | $\le 1.85$ / $1.75$ ms (+25%) | $\le 2.25$ / $2.10$ ms (+50%) |
| **Chunk streaming dispersed p95 / p99** (`N=256`) | 1.87 / 2.26 ms | $\le 2.50$ / $3.00$ ms | $\le 3.10$ / $3.75$ ms |
| **Point query `getBiomeAt` micro warm p50 / p95** (`N=500`) | 3.5 / 4.2 µs | $\le 6.0$ / $8.0$ µs | $\le 10.0$ / $15.0$ µs |
| **Point query `getBiomeAt` micro cold p95** (`N=500`) | 58.7 µs | $\le 90.0$ µs | $\le 150.0$ µs |
| **UI Biome map `256×256` zoom `1.0` dense p95** (`N=20`) | 9.77 ms | $\le 16.0$ ms | $\le 25.0$ ms |
| **UI Biome map `256×256` zoom `0.10` tiled p95** (`N=20`) | 710.8 ms (cold) / 684.8 ms (warm) | $\le 950$ ms | $\le 1,250$ ms (`fallbackPixels == 0`, responsive cancel) |
| **Per-worker worldgen cache memory** (drainage + regional) | 52 KiB | $\le 256$ KiB / worker | $\le 512$ KiB / worker (strictly bounded, no unbounded maps) |
| **Dedicated UI map scratch retention cap** | 10.16 MiB | $\le 14$ MiB | $\le 16$ MiB |
| **In-game `TerrainGen` worker avg** (16 workers, RTX 4070 Ti) | 2.48 ms | $\le 3.10$ ms (+25%) | $\le 3.75$ ms (+50%) |
| **In-game `MeshBuild` worker avg** | 4.60 ms | $\le 5.50$ ms (+20%) | $\le 6.20$ ms (+35%) |
| **In-game Frame p95 / p99** (`ViewDist=512`, RTX 4070 Ti) | 5.83 / 9.95 ms | $\le 7.50$ / $12.50$ ms | $\le 9.00$ / $15.00$ ms (`>33.3ms` frames $\le 2$) |
| **In-game GPU avg / p95** | 1.15 / 1.73 ms | $\le 1.50$ / $2.20$ ms | $\le 1.85$ / $2.75$ ms |
| **Shared mesh arena high-water / staging failures** | 201 MB / 0 | $\le 300$ MB / 0 | $\le 400$ MB / **0** (zero staging failures / pool rejections) |

## Phase C follow-up

[Generator 5 resource and startup evidence](../worldgen-v4-relief.md#resource-caps-and-first-playable-frame)
reports arena high-water and both zero-failure counters against the above
limits. Direct solo startup runs from main entry to the first successful
unpaused terrain presentation. This is measured separately from the
streaming flight and has no numerical Phase A threshold.

## Phase J verification (generator 11) — historical record

**The budget table above is the source of truth for the caps and is unchanged. The
numbers in this section are the Phase J record, produced before the validated revision
`a087248`; they are kept for the v3 → v4 narrative and are superseded by the
re-measurements in
[World Generation v4 — final sign-off](../worldgen-v4-final.md#7-performance-and-resources-against-the-phase-a-budgets)
(§7.1 CPU re-run on the frozen revision with raw JSON under
`docs/benchmarks/worldgen-v4-cpu/`, §7.2 in-game campaign).**

**CPU (`test_terrain --analyze-perf`, medians of seeds 1337 / 42 / 863251, Phase J)**

| Metric | v3 | v11 (Phase J) | Soft / hard | Verdict then |
| --- | ---: | ---: | --- | --- |
| Chunk cold / warm p50 | 1.48 / 1.40 ms | 1.68 / 1.63 ms | 1.85 / 1.75 (soft), 2.25 / 2.10 (hard) | pass |
| Dispersed p95 / p99 | 1.87 / 2.26 ms | 2.76 / 3.21 ms | 2.50 / 3.00 (soft), 3.10 / 3.75 (hard) | **soft overrun**, hard pass |
| Biome point warm p50 / p95 | 3.5 / 4.2 µs | 4.4 / 6.2 µs | 6 / 8 (soft), 10 / 15 (hard) | pass |
| Biome point cold p95 | 58.7 µs | 57.6 µs | 90 / 150 µs | pass |
| Dense biome map p95 | 9.8 ms | 12.2 ms | 16 / 25 ms | pass |
| Tiled map zoom 0.10 p95 | 711 / 685 ms | 964 / 983 ms | 950 (soft), 1,250 (hard) | **soft overrun +1.4 %**, hard pass |
| Worker caches per worker | 52 KiB | 78,604 B | 256 / 512 KiB | pass |
| UI dense scratch | 10.16 MiB | 10.16 MiB | 14 / 16 MiB | pass |
| Peak RSS | 15.56 MiB | 16.61 MiB | — | +6.7 % |

`fallbackPixels == 0` on every map iteration, so the tiled soft overrun never
degrades the map — it only misses the tighter target. **Re-measured on `a087248`:
the tiled map is now 1,053.5 / 1,030.8 ms (+10.9 % / +8.5 % over the soft cap, one seed
above the hard cap), the dispersed soft overrun is gone, and the other cases stay
inside their budgets.** See §7.1 and issue
[#378](https://github.com/gkehren/ft_vox/issues/378).

**In-game (`ft_vox --benchmark 15`, Phase J)**

| Metric (3-seed median) | v3 | v11 (Phase J) | Soft / hard | Verdict then |
| --- | ---: | ---: | --- | --- |
| Frame avg | 2.50 ms | 1.52 ms | — | −39 % |
| Frame p95 / p99 | 5.83 / 9.95 ms | 3.19 / 3.85 ms | 7.50 / 12.50 (soft), 9.00 / 15.00 (hard) | pass |
| TerrainGen worker | 2.48 ms | 1.53 ms | 3.10 / 3.75 ms | pass |
| MeshBuild worker | 4.60 ms | 2.07 ms | 5.50 / 6.20 ms | pass |
| GPU avg / p95 | 1.15 / 1.73 ms | 0.98 / 1.71 ms | 1.50 / 2.20 (soft), 1.85 / 2.75 (hard) | pass on median |
| Arena high-water | 201.3 MB | 174.2 MB (max 254.4) | 300 / 400 MB | pass |
| Staging failures / pool rejections | 0 / 0 | 0 / 0 | 0 | pass |

**Open item:** seed `42` (fully inland forest/mountain flight) measures GPU avg
1.92 ms (repeat 1.84) and p95 2.86 ms against the 1.85 / 2.75 ms hard cap, while
frame pacing stays inside every limit (p95 5.48 ms, zero frames > 33.3 ms in the
first run). It is recorded as an unresolved hard-cap breach needing either explicit
acceptance or a renderer-side forest/LOD budget — see WG-J6 in the final report.
No other metric crosses a hard cap, and no staging failure, pool rejection or
`fallbackPixels` regression was observed on any seed.

**Superseded on the validated revision, with a regime caveat:** three repetitions of
the seed-42 flight on `a087248` under the **Phase A protocol** (15 s, 2 s warmup)
measure GPU 1.459-1.499 ms average and 1.807-1.825 ms p95, under the same 1.85 / 2.75
hard cap, so the +0.07 / +0.11 ms overrun above does not reproduce in that window. It
**does** reproduce once the stream queue is allowed to drain: the settled 60 s runs
measure 2.111 / 2.116 ms average and 2.437 / 2.441 ms p95, and their arena reaches
754 MB against the 400 MB hard cap. Both regimes are reported side by side in
[`worldgen-v4-final.md` §7.2.1-§7.2.2](../worldgen-v4-final.md#721-twelve-benchmark-passes-on-the-validated-revision-wg-j6);
the budgets above are unchanged and no derogation is granted by this document.
