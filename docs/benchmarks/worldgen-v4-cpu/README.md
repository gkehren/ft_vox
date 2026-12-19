# CPU micro-benchmark campaign on the validated revision

Raw output of `test_terrain --analyze-perf` re-run on `a087248` (tree `a380c4e`), the
revision every other number in [`docs/worldgen-v4-final.md` §7.1](../../worldgen-v4-final.md)
comes from. This replaces the Phase J numbers that were previously marked historical.

| File | Content |
| --- | --- |
| `perf_seed_1337.json`, `perf_seed_42.json`, `perf_seed_863251.json` | The original per-seed campaign reports: quantile method, workload configuration, per-case `stats` (nearest-rank percentiles), `region_stats` counters, memory gauges and the per-chunk stage profile. Kept unchanged as the source of the §7.1 median and exceedance tables. |
| `console_seed_<seed>.txt` | The console summary the binary printed for the same original run. |
| `perf_seed_42_repeat{1,2,3}.json`, `perf_seed_1337_repeat1.json`, `perf_seed_863251_repeat1.json` | The repeat campaign for issue [#379](https://github.com/gkehren/ft_vox/issues/379), built from detached `a087248` (`-DFT_VOX_GRAPHICS=OFF`, Release, same MSVC 19.52.37029.0) and run sequentially on the same Ryzen 7 9800X3D machine. |
| `console_seed_<seed>_repeat<n>.txt` | The console summary printed for each repeat run. |
| `perf_seed_{1337,42,863251}_issue378.json` | Post-fix CPU benchmark reports for issue [#378](https://github.com/gkehren/ft_vox/issues/378) (sparse 13-cell Manhattan diamond batched sampling for `Halo = 2` tiled regions), Release MSVC 19.52.37029.0 on the same Ryzen 7 9800X3D machine. `map_biome_256_zoom0.10_tiled` p95 drops to **127.2 / 129.5 / 126.3 ms** (cold) and **126.0 / 126.2 / 128.5 ms** (warm) against the 950 ms soft budget, with `fallback_pixels_total = 0`, `failed_calls = 0`, and tiled peak scratch reduced from 625,000 B to 133,760 B. |
| `console_seed_<seed>_issue378.txt` | The console summary printed for each issue #378 run. |

The audit tool pins the workload (`chunk_grid 16`, `dispersed_stride 31`, `micro_chunk_samples 100`, `point_samples 500`, `map_iterations 20`, `map_size 256`), the population of every case, the `p95`/`p99` representativeness flags, `failed_calls = 0` and finite positive values: a report produced with another workload, a short population or a `NaN` is refused instead of being compared with the budgets. Nothing here is edited by hand. The report's §7.1 tables are generated from these
files by `python tests/worldgen_benchmark_summary.py --update-doc`, and
`--check` fails when a published block stops matching a raw report. The median table
uses the three-seed nearest-rank median; the second table lists every per-seed value
above a Phase A cap, so a single slow seed cannot hide behind the median.

## Exact commands

```bash
# Windows layout; on Linux the binaries live in build/tests/ without .exe
for seed in 1337 42 863251; do
  build/tests/Release/test_terrain.exe --analyze-perf \
      --seed $seed --chunk-grid 16 --micro-chunks 100 \
      --point-samples 500 --map-iters 20 \
      --out-json docs/benchmarks/worldgen-v4-cpu/perf_seed_$seed.json
done
```

```bash
# Repeat campaign for issue #379 (detached worktree at a087248, CPU-only Release build)
git worktree add --detach build/379-a087248-src a087248
cmake -S build/379-a087248-src -B build/379-a087248-build -G "Visual Studio 18 2026" -DFT_VOX_GRAPHICS=OFF
cmake --build build/379-a087248-build --config Release --target test_terrain

# Run order: 42 repeat1, 42 repeat2, 42 repeat3, 1337 repeat1, 863251 repeat1 (sequential)
build/379-a087248-build/tests/Release/test_terrain.exe --analyze-perf \
    --seed $seed --chunk-grid 16 --micro-chunks 100 \
    --point-samples 500 --map-iters 20 \
    --out-json docs/benchmarks/worldgen-v4-cpu/perf_seed_${seed}_repeat${n}.json
```

```bash
# Post-fix campaign for issue #378 (sparse 13-cell diamond tiled sampling, Release MSVC)
for seed in 1337 42 863251; do
  build/tests/Release/test_terrain.exe --analyze-perf \
      --seed $seed --chunk-grid 16 --micro-chunks 100 \
      --point-samples 500 --map-iters 20 \
      --out-json docs/benchmarks/worldgen-v4-cpu/perf_seed_${seed}_issue378.json
done
```

The flags match the analyzer defaults (`PERF_SEEDS`, `--perf-chunk-grid 16`,
`--perf-micro-chunks 100`, `--perf-point-samples 500`, `--perf-map-iters 20`), so
`python tests/worldgen_analyzer.py baseline …` produces the same numbers.

## Environment

| Item | Value |
| --- | --- |
| Revision | `a087248`, tree `a380c4e`; no `src/`, `shaders/` or `ressources/` change after it |
| Generator | `kGeneratorVersion = 11` (stamped in every JSON) |
| Build | Release, MSVC 19.52.37029.0 (Visual Studio 18 2026) |
| Machine | Windows 11 Pro 10.0.26300, AMD Ryzen 7 9800X3D (8C/16T) |
| Run order | 1337, 42, 863251; one process per seed; other work load on the machine kept to a minimum but not isolated |
| Determinism | The metrics are **not** bit-reproducible: seed 1337 was measured twice before committing the original run and its chunk cold p50 moved from 1.54 to 1.74 ms (+13 %). In the issue #379 repeat campaign on the same `a087248` source and compiler, the original `perf_seed_42.json` run was ~25–30 % slower across every stage of `chunk_stage_profile_ms_per_chunk` (`total` 2.3565 ms/chunk vs 1.8339–1.9123 ms/chunk in repeats 1–3), so neither seed-42 hard crossing reproduced (dispersed pass 2 p95: 3.13 → 2.23–2.37 ms; tiled zoom 0.10 warm p95: 1,275.8 → 898.7–917.7 ms). |

## What this campaign does not cover

- No CPU pinning, no frequency locking, no isolated core: the numbers are
  "same machine, quiet desktop" measurements, comparable to each other but not to a
  different machine.
- `map_*` cases run 20 iterations, so their p95 is the 19th of 20 samples; the tiled
  zoom-0.10 case is the noisiest of the set (per-seed 1,019–1,276 ms warm).
- Linux and macOS were not measured; the Phase A budgets are platform-independent but
  only Windows numbers exist.
