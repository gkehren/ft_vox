# Benchmarks

This directory holds **methodology syntheses only** — one `README.md` (or
`issue-*.md`) per effort, containing hardware, commit, settings, mean/p95,
before/after numbers and the conclusion.

## Retention policy

- **Commit:** synthesis documents (`.md`) like the ones linked below.
- **Do not commit:** raw console dumps (`bench_*.txt`, `ctest.txt`,
  `benchmark.txt`, profiler `.csv` traces, validation logs). They are
  development artifacts: keep them local (gitignored `benchmark-results/`) or
  attach them to the GitHub issue/PR as evidence.

The in-game benchmark (`ft_vox --benchmark <seconds>`, or *Save summary* in
the Graphics panel) writes `bench_<timestamp>_<rev>_s<seed>_sc<score>.txt`
into `benchmark-results/` (gitignored), not here.

**Exception — machine-checked raw data sources:** `worldgen-v4-cpu/` and
`worldgen-v4-wg-j6/` intentionally commit raw console/perf dumps
(`console_seed_*.txt`, `perf_seed_*.json`, `pass*.txt`). The published tables
in `docs/worldgen-v4-benchmarks.md` (the generated tables of
`docs/worldgen-v4-final.md` §7) are generated from these files by
`tests/worldgen_benchmark_summary.py`, whose `--check` mode fails when a
published block stops matching a raw report — the raw files are the
maintained source of truth, not development artifacts.

## Index

- [issue-80-profiler-reset.md](issue-80-profiler-reset.md)
- [issue-88-biome-map-scheduling.md](issue-88-biome-map-scheduling.md)
- [issue-93-pooled-reset.md](issue-93-pooled-reset.md)
- [issue101/](issue101/README.md) — telemetry vs reporting
- [issue108/](issue108/README.md) — MeshArena allocator
- [issue110/](issue110/README.md) — StagingRing
- [issue112-ab/](issue112-ab/README.md) — VoxelPool A/B
- [issue122/](issue122/README.md) · [issue122b/](issue122b/README.md) — water meshing
- [issue139-water/](issue139-water/README.md) — water optics
- [issue144-underwater/](issue144-underwater/README.md) — underwater post
- [issue98-validation/](issue98-validation/README.md) · [issue99-validation/](issue99-validation/README.md) — validation overhead
- [mobs/](mobs/README.md) — passive entities CPU/GPU profile · [issue-130 A/B](mobs/issue-130-instancing.md) — instanced batch submission
- [player-physics/](player-physics/README.md) — physics cost
- [issue-205-pre-refactor.md](issue-205-pre-refactor.md) — Epic #204 Phase A pre-refactor baselines
- [issue-206-phase-b.md](issue-206-phase-b.md) — Epic #204 Phase B authoritative-world verification (A/B + acceptance)
- [issue-207-phase-c.md](issue-207-phase-c.md) — Epic #204 Phase C render-bridge verification (acceptance + review fixes)
- [issue-208-phase-d.md](issue-208-phase-d.md) — Epic #204 Phase D GameSimulation verification (acceptance + host rewiring)
- [issue-209-phase-e.md](issue-209-phase-e.md) — Epic #204 Phase E graphical-host verification (epoch barrier + parity)
- [issue-210-phase-f.md](issue-210-phase-f.md) — Epic #204 Phase F headless runner verification (CPU-only + determinism)
- [issue-211-phase-g.md](issue-211-phase-g.md) — Epic #204 Phase G closure gate (enforcement + parity protocol + cleanup)
- [issue-211-parity.md](issue-211-parity.md) — Phase G interleaved in-game benchmark parity (5 trials, per-trial appendix)
- [issue-219-event-boundary.md](issue-219-event-boundary.md) — event-boundary CPU streaming-scope cost reduction (halo-fill indirection + drain-buffer reuse)
- [issue-230-closure.md](issue-230-closure.md) — Epic #223 Phase G closure gate (headless gameplay + final verification)
- [issue-230-parity.md](issue-230-parity.md) — Epic #223 closure parity vs the pre-epic baseline (interleaved trials, #211 protocol driver)
- [275-cold-chunk-delivery.md](275-cold-chunk-delivery.md) — cold chunk delivery for issue #275
- [pr145/validation/](pr145/validation/README.md) — VSync pacing
- [pr157-water/](pr157-water/README.md) — water rendering
- [worldgen-rework/](worldgen-rework/README.md) — terrain generator rework
- [worldgen-distance-windows.md](worldgen-distance-windows.md) — WG-J6 follow-up: distance and CPU windows (#374, partial)
- [worldgen-v4-cpu/](worldgen-v4-cpu/README.md) — CPU micro-benchmark campaign on the validated revision (incl. #378/#379 repeats)
- [worldgen-v4-wg-j6/](worldgen-v4-wg-j6/README.md) — WG-J6 twelve-pass benchmark campaign on revision `a087248`
- [issue-339-worldgen-v3-baseline.md](issue-339-worldgen-v3-baseline.md) — Epic #338 Phase A v3 CPU/GPU worldgen baseline and v4 performance budgets
- [rendering-v2-campaigns.md](rendering-v2-campaigns.md) — Rendering V2 campaign result tables and provenance records (generated from `../benchmarks/results/` by `benchmarks/rendering_summary.py`; archive of the historical sections moved out of `docs/rendering-v2.md`)

Historical raw reports removed by the retention policy remain reachable in
Git history (files deleted under `docs/benchmarks/**`). Syntheses that cited
raw runs link them via permalinks to the pre-retention revision
(`d7a2c9345cb8406efc6022d4d3ff462c4995b231`); those removed files no longer
exist in the working tree — the machine-checked exceptions above are the only
raw files kept.
