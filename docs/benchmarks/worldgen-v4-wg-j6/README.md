# WG-J6 — benchmark campaign on revision `a087248`

Twelve passes of `ft_vox`, one process each, executed back to back on the validated
revision. Files are verbatim stdout, including the failing scenarios; every table in
[`docs/worldgen-v4-final.md` §7.2.1–7.2.4](../../worldgen-v4-final.md#721-twelve-benchmark-passes-on-the-validated-revision-wg-j6)
is generated from them by
[`tests/worldgen_benchmark_summary.py`](../../../tests/worldgen_benchmark_summary.py), so
the report cannot drift from the raw files:

```bash
python tests/worldgen_benchmark_summary.py --check     # registry + LOD totals
python tests/worldgen_benchmark_summary.py             # every Markdown table
python tests/worldgen_benchmark_summary.py --json      # machine-readable
python tests/test_worldgen_benchmark_summary.py        # the tool's own tests
```

The tool fails on a missing metric, a missing pass, a duplicated pass or an
unregistered `.txt` in this directory; it never substitutes a zero.

## Provenance

The reports print `Revision: 658f948f3b70`, not `a087248`. Both commits carry the
same tree, so the numbers belong to the validated revision:

```bash
git rev-parse 658f948f3b70^{tree}   # a380c4e6975cec32c17b9dbeb6c89a1bc1de72ba
git rev-parse a087248^{tree}        # a380c4e6975cec32c17b9dbeb6c89a1bc1de72ba
git diff --exit-code 658f948f3b70 a087248   # exit 0, no output
```

`658f948` is the last commit on the PR #368 branch before the squash merge;
`a087248` is that merge on `main`. The two differ only by the squash, so a binary built
from either has identical source content. The raw reports are **not** rewritten to hide
their SHA.

Build: `cmake --build build --config Release` — MSVC 19.52.37029.0 (Visual Studio 18
2026), 16-worker ThreadPool. Machine: Windows 11 Pro 10.0.26300, AMD Ryzen 7 9800X3D,
NVIDIA GeForce RTX 4070 Ti, driver 621.47, Vulkan 1.4.357.

## Passes and exact commands

Run from the repository root with the Release binary, e.g.
`build/Release/ft_vox --seed 42 --benchmark 15` (Windows: `build\Release\ft_vox.exe`).

| File | Pass | Seed | Regime | Command |
| --- | ---: | ---: | --- | --- |
| `pass1_seed42_first_process.txt` | 1 | 42 | contract (15 s, 2 s warmup), first process after the capture run | `ft_vox --seed 42 --benchmark 15` |
| `pass2_seed42_warm.txt` | 2 | 42 | contract, subsequent process run | `ft_vox --seed 42 --benchmark 15` |
| `pass3_seed42_warm.txt` | 3 | 42 | contract, subsequent process run | `ft_vox --seed 42 --benchmark 15` |
| `pass4_seed42_view_switch_1024.txt` | 4 | 42 | dynamic 1024 switch at 25 % | `ft_vox --seed 42 --benchmark 15 --benchmark-view-switch 1024` |
| `pass5_seed1337_control.txt` | 5 | 1337 | contract, control | `ft_vox --seed 1337 --benchmark 15` |
| `pass6_seed863251_control.txt` | 6 | 863251 | contract, control | `ft_vox --seed 863251 --benchmark 15` |
| `pass7_seed42_settled_512.txt` | 7 | 42 | settled (60 s, 30 s warmup) | `ft_vox --seed 42 --benchmark 60 --benchmark-warmup 30` |
| `pass8_seed42_settled_512_repeat.txt` | 8 | 42 | settled, subsequent process run | `ft_vox --seed 42 --benchmark 60 --benchmark-warmup 30` |
| `pass9_seed42_initial_load_512.txt` | 9 | 42 | initial load (15 s, 0 s warmup) | `ft_vox --seed 42 --benchmark 15 --benchmark-warmup 0` |
| `pass10_seed42_view_switch_1024_60s.txt` | 10 | 42 | dynamic 1024 switch, 60 s | `ft_vox --seed 42 --benchmark 60 --benchmark-warmup 2 --benchmark-view-switch 1024` |
| `pass11_seed1337_settled_512.txt` | 11 | 1337 | settled, control | `ft_vox --seed 1337 --benchmark 60 --benchmark-warmup 30` |
| `pass12_seed863251_settled_512.txt` | 12 | 863251 | settled, control | `ft_vox --seed 863251 --benchmark 60 --benchmark-warmup 30` |

Warmup and measurement duration: `--benchmark-warmup` cannot exceed `--benchmark`
(the engine refuses: "requires --benchmark and cannot exceed its duration"), which is
why the settled passes use `--benchmark 60` rather than a 30 s warmup on a 15 s run, and
why pass 10 keeps the 2 s default warmup. Each report prints its own
`Duration: …s Warmup: …s Measured: …s Frames: …` line; those lines, not this table, are
what the audit tool reads.

## Fixed settings that the flags do not express

| Setting | Value | How it is set |
| --- | --- | --- |
| Resolution | 1920×1080 | engine default |
| Initial view distance | 512 blocks | engine default; **no `--view-distance` flag exists**, only the one-shot `--benchmark-view-switch` (applied at 25 % of the measurement) |
| Near render distance | 192 blocks | `Engine.cpp` (`renderSettings.minRenderDistance = 192`) |
| LOD threshold | 384 blocks (`2 × minRenderDistance`) | `RenderWorldBridge.cpp`; reached only when the stream queue drains, i.e. in the settled and long-switch passes |
| Stream front bias | 0.3 | engine default |
| VSync / present mode | off / IMMEDIATE | the benchmark recreates the swapchain at start; the `Swapchain present mode: FIFO` line printed before that describes the menu, and the settings snapshot (`VSync: off PresentMode: IMMEDIATE`) describes the measured window |
| Warmup | 2 s unless `--benchmark-warmup` | CLI |
| Worker pool | 16 threads | engine default |
| Graphics preset, resource pack | default | engine default |

## What the campaign does and does not measure

| Element | Status | Basis |
| --- | --- | --- |
| LOD job activity | measured | 118,041 jobs in passes 7, 8, 10, 11, 12 (`MeshLOD` / `mesh.LOD` counters) |
| LOD CPU cost | measured | 0.0142–0.0209 ms per job, 1,932 ms total worker time |
| Triangle reduction achieved by LOD | **not measured** | no per-job triangle counter in the reports |
| Isolated GPU impact of LOD | **not measured** | no A/B run with LOD disabled |
| Visual quality of LOD transitions | **not measured** | no capture of a LOD boundary |
| Static 256 / 512 / 1024 distances | **not measurable** | 512 is only the engine default and cannot be pinned; no `--view-distance` flag, so 256 and static 1024 would need an engine change |
| Resident vs submitted geometry | **not measured** | the `mesh.*` counters are cumulative over the window, not resident or per-frame |

Budget verdicts follow the Phase A protocol: only the contract passes (`--benchmark 15`,
2 s warmup) are graded `PASS` / `SOFT_CAP_EXCEEDED` / `HARD_CAP_EXCEEDED`. The settled,
initial-load and 1024 passes are `NOT_APPLICABLE` for the contract and are compared with
the reference thresholds separately. No threshold is changed by this campaign, and no
derogation is granted.

## Terminology

Every pass is a **separate process**. The repeats (`pass2`, `pass3`, `pass8`) are
therefore *subsequent process runs*, not warm caches: only the OS page cache and the
GPU driver's shader cache persist between them. The generator's own caches never carry
over, and the in-process warmup is the only thing that settles the stream queue. The
settled passes end with 0–10 pending loads (0, 0, 10 and 2 for passes 7, 8, 11 and 12),
the 15 s contract passes end with 827–1,583, and the 60 s switch pass reaches 0 after
its switch — a drained queue at the end is necessary, not sufficient, evidence of a
steady window.
