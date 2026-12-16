# CPU micro-benchmark campaign on the validated revision

Raw output of `test_terrain --analyze-perf` re-run on `a087248` (tree `a380c4e`), the
revision every other number in [`docs/worldgen-v4-final.md` §7.1](../../worldgen-v4-final.md)
comes from. This replaces the Phase J numbers that were previously marked historical.

| File | Content |
| --- | --- |
| `perf_seed_1337.json`, `perf_seed_42.json`, `perf_seed_863251.json` | The machine-readable report of each seed: quantile method, workload configuration, per-case `stats` (nearest-rank percentiles), `region_stats` counters, memory gauges and the per-chunk stage profile. |
| `console_seed_<seed>.txt` | The console summary the binary printed for the same run. |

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
| Determinism | The metrics are **not** bit-reproducible: seed 1337 was measured twice and its chunk cold p50 moved from 1.54 to 1.74 ms (+13 %). The committed run is the second one. ±10–15 % is a preliminary estimate from that small number of repetitions, not a band established for every case; it applies to the per-chunk cases, which is where the second run exists. |

## What this campaign does not cover

- No CPU pinning, no frequency locking, no isolated core: the numbers are
  "same machine, quiet desktop" measurements, comparable to each other but not to a
  different machine.
- `map_*` cases run 20 iterations, so their p95 is the 19th of 20 samples; the tiled
  zoom-0.10 case is the noisiest of the set (per-seed 1,019–1,276 ms warm).
- Linux and macOS were not measured; the Phase A budgets are platform-independent but
  only Windows numbers exist.
