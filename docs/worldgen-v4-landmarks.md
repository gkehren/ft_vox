# Regional landmarks · Phase H (#346)

Generator **10** changes generated voxels and vegetation eligibility. Existing
version checks reject v9 worlds and dedicated checkpoints before applying
sparse edits. Use a fresh world. No new block, item, wire field or save
format is required. World height remains 256.

## Finding a formation

Run `test_terrain --landmarks` to enumerate 32 × 32 owner cells per seed,
from −16 through 15 on each axis. Rows contain seed, family (0 arch,
1 basalt, 2 tor), center X, ground Y, center Z and axis swap (1 runs along Z).
Each seed covers 9,216 × 9,216 blocks. The catalog counts accepted plans.

| Seed | Sandstone arches | Basalt ridges | Granite tors |
|---:|---:|---:|---:|
| 1337 | 34 | 19 | 58 |
| 42 | 31 | 17 | 50 |
| −54321 | 40 | 48 | 40 |
| 202607 | 53 | 51 | 53 |
| Total | 158 | 135 | 201 |

494 of 4,096 regions qualify (12.06%), about one site per 688,000
square blocks. Even counting every cell in each reserved footprint,
the sample covers less than 0.21% of the land and water area combined.

## Shape and placement

* **Sedimentary** sites with humidity ≤ 0.1 and no surface perturbation
  host striped sandstone arches. The bent spine has an independent
  parabolic underside. Air below the span remains open to traversal.
* **Volcanic** sites expose staggered basalt joints. Each cluster shares
  a sloping crest with independently fractured column tops.
* **Granitic** uplands at Y ≥ 80 expose three interlocking domes.
  Their different heights and offsets give the tor an asymmetric profile.

The seed and signed owner coordinates select an axis, reflection, lift
and a jittered point inside a 288-block square. One quarter of proposals
fail the hash gate. A 64-block inset guarantees at least 129 blocks
of separation on one axis between adjacent centers. The unrotated
inclusive X/Z bounds are ±24/±10 for arches and ±24/±16 otherwise.
A formation can intersect at most 5 × 4 chunk cores. The maximum added
height is 39 above center ground. Centers must have 40 blocks of headroom,
four blocks of dry clearance and slope ≤ 3. Eight flank and pier samples
must be dry, free of sediment, and within seven blocks of center height.
The canonical surface sampler supplies these tests. Biome, relief and
surface material queries still describe the substrate. Use
`landmarkAtCell` for ownership and generated voxels for collision.

The volume pass runs after caves, ores, decoration and shell generation.
It skips wet columns and ground deviations above 12 blocks, scans down
from above the perturbation band and adds rock only in the air above
the existing surface. Missing support skips the column. No bed, cave,
fluid or ore is carved or replaced. Snow-covered ground produces a snow cap.
The same world-space equations write the core and its one-cell shell.
The core height map follows the new highest solid. Trees are excluded
before competition with eight blocks of clearance. Logs, bushes and
multi-column props use three blocks, single-column decoration zero.

Only one region can influence a chunk. The farthest relevant center is
24 + 1 (shell) + 8 (canopy) + 6 (competition) + 8 (exclusion) = 47
blocks from the core. Even adding the 15-block origin offset fits inside
the inset. A compile-time assertion protects this bound. A distant proposal
costs one hash and a bounds test. Nearby proposals require at most nine
7 × 7 surface queries, one at a time. No retained plan cache, neighbor
fetch, or increase to the 56 × 56 vegetation window is needed.

## In-engine review

Run `ft_vox_visual_tests --worldgen-landmarks --out <directory>`.
All four fixed cameras passed on an RTX 4070 Ti. The first prototypes
showed an abrupt basalt edge and bare granite in snow. The final pass
tapers the outer joints and carries snow onto exposed tops.
[Camera coordinates and timings](images/worldgen-v4-landmarks/views_manifest.json)
are captured from the harness. These are unedited generated scenes.

| Badlands, seed 1337 (−391, 83, 1045) | Same arch from the valley floor |
|---|---|
| ![Arch and surrounding valley](images/worldgen-v4-landmarks/arch_valley.png) | ![Open span](images/worldgen-v4-landmarks/arch_window.png) |

| Basalt, seed −54321 (1016, 83, 715) | Granite, seed 202607 (−493, 110, −434) |
|---|---|
| ![Basalt ridge](images/worldgen-v4-landmarks/basalt_ridge.png) | ![Snow on granite](images/worldgen-v4-landmarks/granite_tor.png) |

## Verification

`TerrainGeneration` compares 25 chunks per site across independent workers
in opposite orders, including a rotated negative-coordinate arch. It checks
core bytes, height maps, complete shell replay, elevated edge and corner
parity, the open window and solid crown. Existing sealed-bed and cave-lake
checks remain enabled. `ChunkLifecycle` compares full-range and
occupancy-bounded greedy and LOD outputs at each family. The existing
far LOD emits top faces only. The opening is visible in the full mesh.
The v9 analyzer anchors remain unchanged outside the sampled formations.

## Windows Release measurements

MSVC, seed 1337, `test_terrain --analyze-perf`, default sample sizes.
Nearest-rank quantiles are in milliseconds except for point queries (µs).
Map p99 has only 20 samples. See the [v3 budgets](benchmarks/issue-339-worldgen-v3-baseline.md).

| Case | N | p50 | p95 | p99 |
|---|---:|---:|---:|---:|
| Chunk cold | 100 | 1.741 | 2.373 | 2.983 |
| Chunk warm | 100 | 1.679 | 2.399 | 2.911 |
| Adjacent empty | 256 | 1.514 | 1.665 | 2.174 |
| Adjacent reused | 256 | 1.521 | 1.757 | 2.680 |
| Dispersed empty | 256 | 1.874 | 2.379 | 2.866 |
| Dispersed reused | 256 | 1.834 | 2.402 | 2.724 |
| Biome point cold | 500 | 32.7 | 52.5 | 75.0 |
| Biome point warm | 500 | 4.6 | 5.9 | 6.7 |
| Biome map 256² dense cold | 20 | 9.962 | 10.200 | 10.218 |
| Biome map 256² dense warm | 20 | 10.038 | 10.585 | 12.962 |
| Biome map 256² zoom 0.1 cold | 20 | 846.414 | 895.560 | 939.052 |
| Biome map 256² zoom 0.1 warm | 20 | 854.118 | 905.845 | 971.663 |
| Accepted centers only | 494 | 1.965 | 2.696 | 3.368 |

The last row comes from `test_terrain --landmark-perf`. It times the owning
chunk allocation and generation after catalog lookup across all four seeds.
It intentionally stresses the maximum one-plan density. Catalog lookup may
warm regional caches. Its p95/p99 exceed the ordinary dispersed soft
targets of 2.50/3.00 ms. Both representative dispersed traversals remain
below them. The distance rejection keeps the nine support queries off
the common path. Generation scratch is 1,157,624 bytes per worker and
retained worker caches total 78,604 bytes. The analyzer measured 16.69 MiB
peak working set. Dense and tiled scratch caps remain 10,650,240 and
696,960 bytes respectively.

### Streaming flights

Release on RTX 4070 Ti, 1920 × 1080, 512-block view distance, VSync off,
2 s warmup and 15 s measured per seed. Times in milliseconds.

| Seed | Frame p95 / p99 | GPU mean / p95 | Terrain / mesh worker means | Arena peak bytes | Frames >33.3 ms |
|---:|---:|---:|---:|---:|---:|
| 1337 | 2.499 / 3.003 | 0.902 / 1.225 | 1.410 / 1.571 | 140,180,320 | 2 |
| 42 | 3.657 / 4.015 | 1.369 / 1.656 | 2.770 / 2.531 | 231,614,960 | 0 |
| 863251 | 2.450 / 2.763 | 0.811 / 1.074 | 1.500 / 1.870 | 100,272,552 | 0 |

All flights recorded zero staging failures and zero pool rejections.
These are ordinary streaming routes. The separate center-only CPU sample
and fixed views exercise known landmarks. First playable frame latency
was not instrumented for this run.
