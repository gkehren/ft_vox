# World Generation v4 generated benchmark tables

<!--
  GENERATED FILE - do not edit by hand.
  Every table in this file is delimited by BEGIN GENERATED / END GENERATED
  marker comments (one pair per block, each pair exactly once in this file):
  cpu, cpu-exceedances, cpu-repeats (7.1); passes (7.2.1); contract,
  reference, gaps (7.2.2); lod, geometry (7.2.3).
  Regenerate from the raw reports under docs/benchmarks/:
      python tests/worldgen_benchmark_summary.py --update-doc
  Verify against the raw reports:
      python tests/worldgen_benchmark_summary.py --check
  --check exits 2 with "STALE:" on drift; the CTest test
  WorldgenBenchmarkSummary runs the same verification
  (tests/test_worldgen_benchmark_summary.py).
-->

All tables in this file are generated from the raw reports under
[docs/benchmarks/](benchmarks/) by `tests/worldgen_benchmark_summary.py`.
The narrative that interprets them, the hand-maintained 7.2 historical
Phase J table and the 7.2.4 provenance notes live in
[worldgen-v4-final.md §7](worldgen-v4-final.md#7-performance-and-resources-against-the-phase-a-budgets).
Section numbering below mirrors that §7.

> **Historical regime note (pre-`a087248` sparse-diamond optimization):** the
> generated tables below preserve the Phase A/J baseline captures as evidence.
> In particular, the tiled `zoom = 0.10` cap-exceeded verdicts (~1,019–1,275.8 ms)
> reflect the pre-sparse dense-tile regime; post-`a087248` Halo=2 sparse-diamond
> results (~126–130 ms) are documented in
> [worldgen-v4-final.md](worldgen-v4-final.md).

## 7.1 CPU

Raw reports: [docs/benchmarks/worldgen-v4-cpu/](benchmarks/worldgen-v4-cpu/). Budgets: Phase A, unchanged.

### Median verdicts against the Phase A caps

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

### Per-seed values above a cap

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

### Repeat campaign on a087248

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

## 7.2.1 Twelve benchmark passes (WG-J6)

Raw reports: [docs/benchmarks/worldgen-v4-wg-j6/](benchmarks/worldgen-v4-wg-j6/), committed verbatim.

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

## 7.2.2 Budget audit

Budgets from docs/benchmarks/issue-339-worldgen-v3-baseline.md, unchanged.

### Phase A contract verdicts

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

### Non-protocol passes against the reference thresholds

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

### Reference-threshold exceedances outside the contract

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

## 7.2.3 LOD activity and cumulative geometry

### LOD activity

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

### Cumulative geometry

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
