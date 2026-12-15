# WG-J6 — benchmark repetitions on revision `a087248`

Eleven passes of `ft_vox`, one process each, executed back to back on the validated
revision. Files are verbatim stdout, including the failing scenarios; they are
summarised in [`docs/worldgen-v4-final.md` §7.2.1–7.2.4](../../worldgen-v4-final.md#721-benchmark-repetitions-on-the-validated-revision-wg-j6).

## Provenance

The reports print `Revision: 658f948f3b70`, not `a087248`. Both commits carry the
same tree, so the numbers belong to the validated revision:

```bash
git rev-parse 658f948f3b70^{tree}   # a380c4e6975cec32c17b9dbeb6c89a1bc1de72ba
git rev-parse a087248^{tree}        # a380c4e6975cec32c17b9dbeb6c89a1bc1de72ba
git diff --exit-code 658f948f3b70 a087248   # exit 0, no output
```

`658f948` is the last commit on the PR #368 branch before the squash merge;
`a087248` is that merge on `main`. The raw reports are **not** rewritten to hide
their SHA.

Build: `cmake --build build --config Release` — MSVC 19.52.37029.0 (Visual Studio 18
2026), 16-worker ThreadPool. Machine: Windows 11 Pro 10.0.26300, AMD Ryzen 7 9800X3D,
NVIDIA GeForce RTX 4070 Ti, driver 621.47, Vulkan 1.4.357.

## Passes and exact commands

| File | Seed | Regime | Command |
| --- | ---: | --- | --- |
| `pass1_seed42_first_process.txt` | 42 | contract (2 s warmup) | `ft_vox --seed 42 --benchmark 15` |
| `pass2_seed42_warm.txt` | 42 | subsequent process run | `ft_vox --seed 42 --benchmark 15` |
| `pass3_seed42_warm.txt` | 42 | subsequent process run | `ft_vox --seed 42 --benchmark 15` |
| `pass4_seed42_view_switch_1024.txt` | 42 | dynamic switch at 25 % | `ft_vox --seed 42 --benchmark 15 --benchmark-view-switch 1024` |
| `pass5_seed1337_control.txt` | 1337 | contract, control | `ft_vox --seed 1337 --benchmark 15` |
| `pass6_seed863251_control.txt` | 863251 | contract, control | `ft_vox --seed 863251 --benchmark 15` |
| `pass7_seed42_settled_512.txt` | 42 | settled (30 s warmup) | `ft_vox --seed 42 --benchmark 60 --benchmark-warmup 30` |
| `pass8_seed42_settled_512_repeat.txt` | 42 | settled, repeat | `ft_vox --seed 42 --benchmark 60 --benchmark-warmup 30` |
| `pass9_seed42_initial_load_512.txt` | 42 | initial load | `ft_vox --seed 42 --benchmark 15 --benchmark-warmup 0` |
| `pass10_seed42_view_switch_1024_60s.txt` | 42 | switch, 45 s after it | `ft_vox --seed 42 --benchmark 60 --benchmark-view-switch 1024` |
| `pass11_seed1337_settled_512.txt` | 1337 | settled, control | `ft_vox --seed 1337 --benchmark 60 --benchmark-warmup 30` |
| `pass12_seed863251_settled_512.txt` | 863251 | settled, control | `ft_vox --seed 863251 --benchmark 60 --benchmark-warmup 30` |

Warmup and measurement duration: `--benchmark-warmup` cannot exceed `--benchmark`
(the engine refuses: "requires --benchmark and cannot exceed its duration"), which is
why the settled passes use `--benchmark 60` rather than a 30 s warmup on a 15 s run.

## Fixed settings that the flags do not express

| Setting | Value | How it is set |
| --- | --- | --- |
| Resolution | 1920×1080 | engine default |
| Initial view distance | 512 blocks | engine default; **no `--view-distance` flag exists**, only the one-shot `--benchmark-view-switch` (at 25 % of the measurement) |
| Near render distance / LOD threshold | 192 / 384 blocks | `EngineDefs.hpp` default, `RenderWorldBridge.cpp` (`2 × minRenderDistance`); LOD never reached in these passes (`MeshLOD n=0`) |
| Stream front bias | 0.3 | engine default |
| VSync / present mode | off / IMMEDIATE | benchmark path |
| Warmup | 2 s unless `--benchmark-warmup` | CLI |
| Worker pool | 16 threads | engine default |
| Graphics preset, resource pack | default | engine default |

## Terminology

Every pass is a **separate process**. The repeats (`pass2`, `pass3`, `pass8`) are
therefore *subsequent process runs*, not warm caches: only the OS page cache and the
GPU driver's shader cache persist between them. The generator's own caches never carry over, and the in-process
warmup is the only thing that settles the stream queue — which is why the "settled"
passes drain it to zero and the 15 s contract passes end with ~1,500 pending loads.
