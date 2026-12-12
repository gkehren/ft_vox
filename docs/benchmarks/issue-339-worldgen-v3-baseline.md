# Issue #339 — World Generation v3 CPU & GPU Performance Baseline and v4 Budgets

Authoritative performance and memory baseline for **Epic #338 (World Generation v4)** captured on terrain generator **v3** (`kGeneratorVersion = 3`, baseline commit `6ea8da0a` + diagnostic-only Phase A instrumentation).

---

## 1. Environment & Methodology

- **Machine:** Windows 11, x64, 16-worker ThreadPool, **NVIDIA GeForce RTX 4070 Ti** (Vulkan API 1.4.357, VMA, `multiDrawIndirect=yes`)
- **Build:** MSVC 14.52 Release (`/O2 /W4`), vcpkg toolchain
- **CPU harness (`test_terrain --analyze-perf`):** Single-threaded `generateChunkInto` (pooled buffers, 16×16 = 256 chunks per pattern), `getBiomeAt` & `getTerrainSample` (2,000 samples each), `getBiomeRegion` & `getTerrainSampleRegion` (256×256 maps across zooms `1.0`, `0.25`, `0.10`, 5 iterations each). Cold cases explicitly reset the thread-local drainage cache (`TerrainGenerator::resetDiagnosticCaches()`) before measurement; warm cases run on the warmed region.
- **Graphical streaming harness (`ft_vox --seed <S> --benchmark 15`):** `1920×1080`, view distance `512`, VSync off (`IMMEDIATE`), bundled resource pack, validation off, 2 s warmup + 15 s measured flight per seed (`1337`, `42`, `863251`). Raw reports remain local in gitignored `benchmark-results/` per `docs/benchmarks/README.md`.

---

## 2. CPU Single-Threaded Baseline (`test_terrain --analyze-perf`)

### 2.1 Chunk Generation (`generateChunkInto`, pooled buffers, ms/chunk)

| Pattern | Seed 1337 (p50 / p95 / p99) | Seed 42 (p50 / p95 / p99) | Seed 863251 (p50 / p95 / p99) | Cross-seed Median p50 / p95 / p99 |
| --- | ---: | ---: | ---: | ---: |
| **Adjacent 16×16 (cold)** | 1.548 / 1.845 / 1.985 | 1.457 / 1.703 / 1.858 | 0.990 / 1.109 / 1.187 | **1.457 / 1.703 / 1.858** |
| **Adjacent 16×16 (warm)** | 1.565 / 1.847 / 1.954 | 1.460 / 1.928 / 2.063 | 0.990 / 1.111 / 1.159 | **1.460 / 1.847 / 1.954** |
| **Dispersed stride-31 (cold)** | 1.444 / 1.756 / 1.877 | 1.528 / 1.969 / 2.268 | 1.441 / 1.761 / 1.824 | **1.444 / 1.761 / 1.877** |
| **Dispersed stride-31 (warm)** | 1.487 / 1.956 / 2.357 | 1.506 / 1.790 / 1.884 | 1.462 / 1.799 / 1.877 | **1.487 / 1.799 / 1.884** |

*(Note: Seed `863251` around `(0,0)` has substantial ocean cover, lowering adjacent chunk cost to ~0.99 ms/chunk; dispersed stride-31 spans 7.9 km and reflects the true multi-biome mean of ~1.45–1.53 ms/chunk.)*

### 2.2 Per-Stage Chunk Profile (`generateChunkProfiled`, 16×16 adjacent, ms/chunk)

| Stage | Seed 1337 | Seed 42 | Seed 863251 | Share (seed 1337) |
| --- | ---: | ---: | ---: | ---: |
| 2D terrain + biome noise | 0.078 | 0.074 | 0.073 | 4.9% |
| Aquifer field | 0.036 | 0.040 | 0.032 | 2.2% |
| Thermal erosion | 0.019 | 0.013 | 0.012 | 1.2% |
| Base cave / ravine / surface 3D | 0.229 | 0.182 | 0.112 | 14.2% |
| Spaghetti 3D + Large cavern 3D | 0.027 | 0.026 | 0.026 | 1.7% |
| Voxel column fill | 0.442 | 0.372 | 0.228 | 27.5% |
| Ore placement + Cave decoration | 0.035 | 0.030 | 0.020 | 2.2% |
| Vegetation + aquatic features | 0.175 | 0.151 | 0.079 | 10.9% |
| Border shell generation | 0.206 | 0.167 | 0.102 | 12.8% |
| **Wall total (incl. river shaping / prep)** | **1.608** | **1.391** | **0.999** | **100%** |

### 2.3 Point Queries (`getBiomeAt` / `getTerrainSample`, µs/query)

| Query | Seed 1337 (p50 / p95 / p99) | Seed 42 (p50 / p95 / p99) | Seed 863251 (p50 / p95 / p99) |
| --- | ---: | ---: | ---: |
| `getBiomeAt` **(cold cache)** | 45.5 / 59.0 / 64.3 | 47.4 / 62.2 / 77.1 | 46.1 / 57.4 / 64.7 |
| `getBiomeAt` **(warm cache)** | **3.6 / 3.9 / 4.0** | **3.6 / 3.9 / 4.1** | **3.1 / 3.2 / 3.7** |
| `getTerrainSample` **(cold cache)** | 45.4 / 59.0 / 64.7 | 47.5 / 60.6 / 67.9 | 46.2 / 57.0 / 64.0 |
| `getTerrainSample` **(warm cache)** | **3.6 / 3.9 / 4.1** | **3.7 / 3.9 / 4.6** | **3.1 / 3.2 / 3.3** |

**Key finding:** Cold point queries are **~12.6× slower** than warm queries (`45.5 µs` vs `3.6 µs`) because missing the thread-local drainage cache triggers unbatched `GenSingle2D` relief evaluations over surrounding 80-block drainage cells. Any Phase E regional drainage replacement must keep worst-case cold point queries bounded and avoid amplifying this fan-out.

### 2.4 Map / Region Queries (`256×256` maps, ms/map, `fallbackPixels = 0` on all cases)

| Map Case | Seed 1337 (p50 / p95) | Seed 42 (p50 / p95) | Seed 863251 (p50 / p95) |
| --- | ---: | ---: | ---: |
| `getBiomeRegion` zoom `1.0` (dense, cold / warm) | 10.42 / 10.67 · 10.10 / 10.10 | 10.23 / 10.34 · 10.20 / 10.23 | 9.41 / 9.61 · 9.23 / 9.39 |
| `getBiomeRegion` zoom `0.25` (tiled, cold / warm) | 116.59 / 119.70 · 119.13 / 120.34 | 130.87 / 132.03 · 130.18 / 131.78 | 112.76 / 113.85 · 113.78 / 113.92 |
| `getBiomeRegion` zoom `0.10` (tiled, cold / warm) | 670.30 / 674.34 · 682.86 / 690.29 | 729.64 / 732.70 · 735.72 / 738.96 | 665.37 / 667.44 · 689.76 / 721.97 |
| `getTerrainSampleRegion` zoom `1.0` (dense, cold / warm) | 11.91 / 12.40 · 11.70 / 11.75 | 11.57 / 11.78 · 11.25 / 11.48 | 14.39 / 14.76 · 11.73 / 12.14 |
| `getTerrainSampleRegion` zoom `0.10` (tiled, cold / warm) | 686.03 / 696.49 · 701.54 / 707.71 | 742.62 / 745.72 · 740.61 / 741.79 | 799.01 / 800.70 · 1113.90 / 1124.16 |

### 2.5 CPU Memory Footprint (Exact Bounds + OS Peak RSS)

| Structure | Baseline Size |
| --- | ---: |
| Drainage cache per worker (`32×32` entries) | **52 KiB** (53,248 B) |
| `BiomeRegionScratch` tiled retention cap (`132² × 10 × 4 B`) | **680.6 KiB** (696,960 B) |
| `BiomeRegionScratch` dedicated UI dense cap (`516² × 10 × 4 B`) | **10.16 MiB** (10,650,240 B) |
| Reusable `ChunkGenerationTarget` buffers (voxels + borders + columns) | **85 KiB** (87,040 B) |
| Analyzer process peak RSS / working set (`GetProcessMemoryInfo`) | **15.60 MiB** (16.35 MB) |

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

Every voxel-changing or pipeline-changing PR in Epic #338 must run `test_terrain --analyze-perf` (and `ft_vox --benchmark` when a GPU is available) and report deltas against these budgets. Crossing a **soft budget** requires an explicit optimization note in the PR; crossing a **hard cap** blocks merge unless justified with A/B visual/architectural evidence and explicitly approved.

| Metric | v3 Baseline (median) | v4 Soft Budget (warn) | v4 Hard Cap (must justify/approve) |
| --- | ---: | ---: | ---: |
| **Chunk gen single-thread p50** (adjacent / dispersed) | 1.46 / 1.49 ms | $\le 1.85$ ms (+25%) | $\le 2.25$ ms (+50%) |
| **Chunk gen single-thread p95 / p99** (dispersed cold) | 1.76 / 1.88 ms | $\le 2.40$ / $2.80$ ms | $\le 3.00$ / $3.60$ ms |
| **Point query `getBiomeAt` warm p50 / p95** | 3.6 / 3.9 µs | $\le 6.0$ / $8.0$ µs | $\le 10.0$ / $15.0$ µs |
| **Point query `getBiomeAt` cold p95** | 59.0 µs | $\le 90.0$ µs | $\le 150.0$ µs |
| **UI Biome map `256×256` zoom `1.0` dense p95** | 10.3 ms | $\le 16.0$ ms | $\le 25.0$ ms |
| **UI Biome map `256×256` zoom `0.10` tiled p95** | 674–739 ms | $\le 900$ ms | $\le 1,200$ ms (`fallbackPixels == 0`, responsive cancel) |
| **Per-worker worldgen cache memory** (drainage + regional) | 52 KiB | $\le 256$ KiB / worker | $\le 512$ KiB / worker (strictly bounded, no unbounded maps) |
| **Dedicated UI map scratch retention cap** | 10.16 MiB | $\le 14$ MiB | $\le 16$ MiB |
| **In-game `TerrainGen` worker avg** (16 workers, RTX 4070 Ti) | 2.48 ms | $\le 3.10$ ms (+25%) | $\le 3.75$ ms (+50%) |
| **In-game `MeshBuild` worker avg** | 4.60 ms | $\le 5.50$ ms (+20%) | $\le 6.20$ ms (+35%) |
| **In-game Frame p95 / p99** (`ViewDist=512`, RTX 4070 Ti) | 5.83 / 9.95 ms | $\le 7.50$ / $12.50$ ms | $\le 9.00$ / $15.00$ ms (`>33.3ms` frames $\le 2$) |
| **In-game GPU avg / p95** | 1.15 / 1.73 ms | $\le 1.50$ / $2.20$ ms | $\le 1.85$ / $2.75$ ms |
| **Shared mesh arena high-water / staging failures** | 201 MB / 0 | $\le 300$ MB / 0 | $\le 400$ MB / **0** (zero staging failures / pool rejections) |
