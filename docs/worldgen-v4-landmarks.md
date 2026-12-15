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
| 1337 | 18 | 19 | 58 |
| 42 | 20 | 17 | 50 |
| −54321 | 22 | 48 | 40 |
| 202607 | 25 | 51 | 53 |
| Total | 85 | 135 | 201 |

421 of 4,096 regions qualify (10.28%), about one site per 807,000
square blocks. Even counting every cell in each reserved footprint,
the sample covers less than 0.19% of the land and water area combined.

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
These nine samples are a cheap screen. For arches, a second test validates
the whole load-bearing rectangle before any chunk writes. A 33 × 21
canonical grid follows the selected axis, with the half-block offset
needed for odd grids. Perturbed terrain in this rectangle rejects the
plan. Each prospective rock column and the through route must have dry
support within the height tolerance. The surface cave and ravine noises
are evaluated at zero cover, where deep cave fields cannot contribute.
Conservative rejection can also exclude a viable sealed site.

The same function computes the inclusive rock interval for validation and
placement. Two neighboring intervals share a face if they overlap in Y.
A bounded flood fill from the first pier must visit every nonempty
structural interval, including the opposite pier. The center line of the
span cannot have gaps. Both end sections at ±16 and all outer columns grow
from the substrate. Across the opening a one-block-wide, 21-block-long
route has at least three clear voxels per column and at most one block
of rise or fall per step. This allows room for the 0.6 × 1.8 player to
jump. This is a geometric test, not a pathfinding guarantee beyond the
reserved area.

### Diagnostics and height semantics

| Value | Meaning | Consumers |
|---|---|---|
| `postErosionHeight` | Rounded 2D terrain after erosion and channels | Geography, canonical material query, landmark center |
| `substrateHeights` | Physical v9 column top after density and caves, before regional rock | Analyzer cave ceiling and dry clearing eligibility |
| `heightMap` | Physical terrain top including regional rock, before plants | Generated chunk storage and physical vs 2D height delta |

The Analyzer retains the v9 envelope `BEDROCK_LEVEL < y <= min(95, substrate − 8)`.
The 256 heights are copied only for callers requesting them. The generator's
ore and cave-decoration passes already read heights before rock placement.
`WorldChunk` stores and resets the final map. Its layout and the format of
saved worlds do not change. The Phase G occupancy check runs immediately
before composition, including the reserved cells. The optional before/after
voxel arrays belong to test callers.

Use `test_terrain --analyze --seed 1337 --center -391 1045 --size 64 --step 1 --chunks 1 --out-dir build/arch-report`.
The JSON `landmarks` layer uses `landmarkAtCell` for each intersecting owner
and reports family, center and inclusive reservation bounds. It counts
intersections even when the center falls outside the window. Above 4096
cells the layer is unavailable and `landmarks_complete` is false. See the
[regional query decision](adr/worldgen-v4-compatibility.md). The point
mask stays zero and no plan evaluation runs per biome-map pixel.

The volume pass runs after caves, ores, decoration and shell generation.
It skips wet columns and ground deviations above 12 blocks, scans down
from above the perturbation band and adds rock only in the air above
the existing surface. A missing support or exposed cave mouth skips a grounded column. No bed, cave,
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
7 × 7 screening queries, one at a time. Only surviving arch candidates
add one dense query of 693 contexts with a three-column erosion/slope halo
and three fixed arrays of 693 entries (intervals, visited flags and queue).
The 693 contexts and the three arrays are transient: they are released when
the screen returns. The ten dense float fields behind the query are not.
They come from the internal thread-local region scratch, which is reused
across calls and bounded by the retention contract above.
There is no retained plan cache, neighbor fetch or increase to the
56 × 56 vegetation window.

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

## Review evidence against c167e2e

The original four-seed voxel scan found three unrooted components on
two arches. Seed 42 at (−1355, 2202) had two detached columns. Seed
202607 at (3247, 3647) had an isolated voxel at Y=111. Both owners now
reject the proposal. Structural checks rejected 73 of 158 original arches,
including the old rotated test site (−3819, −4483). It remains a rejection
test. The rotated positive case now uses (−3295, −4526), also seed 1337.
All 135 basalt and 201 granite sites remain in the catalog.

* `test_terrain --landmark-audit` compares voxel bytes immediately before
  and after placement for every accepted site. The 421 sites added 3,915,680
  voxels. Independent 3D six-neighbor searches found no unrooted component
  or disconnected pair of piers. The audit checks the through route, height
  map, materials and exclusion of vegetation from the reservation.
* `TerrainGeneration` also exercises an artificial crown cut, prohibited
  changes to water, cave air and solids, and a real elevated frozen river
  at (143, 4478) on the margin of the seed 202607 basalt site (127, 4472).
  It compares concurrent reverse-order 9 × 9 chunk grids at four sites,
  including shell corners from substrate through the sky and the extra
  23-block vegetation/competition margin. The historical ore exception
  applies only to a core ore over a shell ore host at or below substrate.
  It never masks a change to added rock.
* `ChunkLifecycle` compares occupancy-bounded greedy and LOD output with
  full-range scans at the three families, both piers, the outer competition
  ring and the rotated span. Far LOD continues to emit top faces only.
* `WorldgenAnalyzer` independently counts cave candidates and air from
  pre-composition data, checks the regional layer at two sampling steps
  and preserves all unaffected v9 fingerprints.

For one central chunk per family, separate v9 and v10 Analyzer binaries
reported identical cave counts and percentages. The corresponding water,
lava and decoration counts matched too.

| Site | Candidate voxels in both builds | Cave air |
|---|---:|---:|
| Arch (−391, 1045) | 17,933 | 7.1600% |
| Basalt (1016, 715) | 17,980 | 12.3749% |
| Tor (−493, −434) | 23,040 | 11.3976% |

All four original cameras passed again. Against the [reviewed valley
capture](https://github.com/gkehren/ft_vox/blob/c167e2e/docs/images/worldgen-v4-landmarks/arch_valley.png)
the grounded end sections change five RGB pixels in the distance view.
The window, ridge and tor match pixel for pixel. Only the changed evidence
image and measured manifest were refreshed. No regression goldens changed.

## Windows Release performance

### Paired CPU comparison

The v9 generator and test sources came from `99a2d2a` and were built
separately with the same MSVC Release flags and FastNoise library.
Both binaries ran `test_terrain --analyze-perf` with defaults, seed 1337.
Values are nearest-rank p50 / p95 / p99, in ms except for point queries
(µs). Only 20 iterations contribute to each map p99.

| Scenario | N | v9 | v10 |
|---|---:|---:|---:|
| Cold chunk | 100 | 1.656 / 2.251 / 2.497 | 1.725 / 2.326 / 2.659 |
| Warm chunk | 100 | 1.643 / 2.198 / 2.439 | 1.675 / 2.192 / 2.425 |
| Adjacent, empty | 256 | 1.511 / 1.613 / 1.703 | 1.514 / 1.629 / 1.694 |
| Adjacent, reused | 256 | 1.510 / 1.603 / 1.635 | 1.523 / 2.236 / 2.306 |
| Dispersed, empty | 256 | 1.826 / 2.308 / 2.655 | 1.864 / 2.665 / 3.350 |
| Dispersed, reused | 256 | 1.850 / 2.329 / 2.851 | 1.812 / 2.365 / 2.619 |
| Biome point, cold | 500 | 30.700 / 47.500 / 67.500 | 30.700 / 47.400 / 63.600 |
| Biome point, warm | 500 | 4.400 / 5.100 / 5.600 | 4.400 / 5.100 / 5.700 |
| Dense map, cold | 20 | 9.925 / 10.077 / 10.249 | 9.963 / 10.474 / 13.368 |
| Dense map, warm | 20 | 9.903 / 10.007 / 10.045 | 9.908 / 12.922 / 13.264 |
| Tiled zoom 0.1, cold | 20 | 826.338 / 879.762 / 1005.115 | 818.964 / 873.091 / 885.761 |
| Tiled zoom 0.1, warm | 20 | 819.117 / 872.870 / 901.393 | 816.156 / 855.089 / 855.349 |

The first empty-cache dispersed run exceeded the Phase A soft p95/p99
targets (2.50/3.00 ms) and stayed below the hard caps (3.10/3.75 ms).
The reused pass met both targets. The cold median moved by 0.038 ms.
A single run cannot isolate the cause of the higher tail. Repeated
resolution near proposals adds work, particularly for structurally rejected
arches, while the point and interactive map paths bypass the new code.

To examine the tail, five additional pairs alternated v9-first and
v10-first, keeping chunk settings constant with `--map-size 16 --map-iters 1`
to shorten the unrelated map phase. Median of the five per-run p50 / p95 /
p99 values, in ms per chunk.

| Case | v9 | v10 |
|---|---:|---:|
| Adjacent, empty | 1.527 / 1.699 / 1.871 | 1.516 / 1.624 / 1.705 |
| Adjacent, reused | 1.522 / 1.786 / 2.174 | 1.522 / 1.788 / 2.020 |
| Dispersed, empty | 1.854 / 2.413 / 2.707 | 1.839 / 2.353 / 2.686 |
| Dispersed, reused | 1.875 / 2.675 / 3.181 | 1.833 / 2.366 / 2.634 |

The analyzer reports unchanged worker caches (78,604 bytes), fixed TLS
scratch (1,157,624 bytes) and reusable chunk buffers (87,040 bytes). Peak
process working set was 16.71 MiB for v9 and 16.68 MiB for v10. This process
measurement is not an allocation trace of individual validations.

### Per-worker memory of the arch screen

`generationScratchBytes()` deliberately keeps reporting `sizeof(GenBuffers)`
alone, so the figures above stay comparable across phases. It does not cover
the dynamic region scratch the structural screen grows, so the worker balance
is reported in three separate classes:

| Class | Reported by | Lifetime | One arch screen |
|---|---|---|---:|
| Fixed TLS | `generationScratchBytes()` | thread lifetime | 1,157,624 B (unchanged) |
| Retained | `threadRegionScratchBytes()` | reused across calls, bounded | +42,120 B |
| Transient | `landmarkTransientBytes()` | released on return | 83,853 B |
| Plan cache | — | none | 0 B |

The retained growth is the dense side of the query: 39 × 27 = 1,053 points
on the ten float fields, i.e. the 33 × 21 grid plus the 3-block
surface-context halo, at 1,053 × 10 × 4 = 42,120 B. The scratch keeps that
capacity instead of returning it to the allocator, so a worker thread that
ran no other region query holds 1,157,624 + 42,120 = 1,199,744 B of scratch
after validating an arch. The retention contract still caps that scratch at
132² points per field, i.e. 132² × 10 × 4 = 696,960 B in total, the tiled
bound of the [Phase A budget](benchmarks/issue-339-worldgen-v3-baseline.md).
The worst case is therefore 1,157,624 + 696,960 = 1,854,584 B plus the
transient peak, and the Epic #338 budgets are unchanged.

The transient side is per call and never retained: 693 `SurfaceContext`
entries at 108 B (74,844 B), 693 intervals at 8 B (5,544 B), 693 visited
flags (693 B) and the 693-entry flood-fill queue at 4 B (2,772 B), for
83,853 B. Vector capacity can exceed the element count on a recycled vector;
`validateArch()` builds a fresh one per call, so the figure is exact there.
Neither class is a lookaside cache: nothing is keyed and no plan survives
the call.

### Targeted stress cases

`test_terrain --landmark-perf` runs the four catalog seeds using reusable
targets. It resets diagnostic caches after discovery and before each cold
sample. A warm sample immediately repeats the same chunk. The peripheral
chunk contains X + 40, outside the rock but within the exclusion lookup.
Late samples passed all nine screens and failed structural validation.
Concentrated traversal visits 5 × 5 chunks around the first twelve sites
per seed after one reset per site. Ordinary traversal uses 16 × 16 chunks
with a stride of 496 blocks per seed.

Two runs, nearest-rank p50 / p95 / p99 in ms per chunk.

| Scenario | N per run | First | Repeat |
|---|---:|---:|---:|
| center-cold | 421 | 2.083 / 2.822 / 3.331 | 2.086 / 2.644 / 3.091 |
| center-warm | 421 | 2.035 / 2.808 / 3.297 | 2.027 / 2.610 / 3.286 |
| concentrated | 1200 | 2.051 / 2.915 / 3.559 | 2.070 / 2.635 / 2.861 |
| late-cold | 73 | 2.163 / 2.928 / 3.781 | 2.161 / 2.619 / 3.291 |
| late-warm | 73 | 2.135 / 3.460 / 3.937 | 2.104 / 2.498 / 2.638 |
| ordinary | 1024 | 1.866 / 2.625 / 3.162 | 1.885 / 2.588 / 3.161 |
| periphery-cold | 421 | 2.136 / 2.935 / 3.492 | 2.137 / 2.762 / 3.150 |
| periphery-warm | 421 | 2.067 / 2.915 / 3.321 | 2.089 / 2.695 / 3.143 |

The five-pair v10 medians meet both dispersed targets. The separate
four-seed ordinary traversal exceeds the soft targets on both runs but
stays within the hard caps. It includes more varied terrain and does not
isolate landmark cost. The paired measurements show no sustained slowdown
on the matched seed 1337 route. The first late-rejection stress run
exceeded the ordinary hard-cap reference at p99. Its repeat fell below
that reference. The strict dispersed limits do not apply to a sequence
made exclusively of late rejections.

The dispersed targets apply to ordinary streaming. The concentrated,
center, margin and late samples deliberately force expensive lookups.
Each intersecting chunk revalidates the same plan without a retained
cache. This explains why warming the noise caches cannot remove the
structural work. With 73 late rejections, nearest-rank p99 is the maximum.
The original PR measured only 494 prequeried centers including allocation
(1.965 / 2.696 / 3.368 ms). That workload and the new catalog differ.

### Rendering, streaming and startup

Three `ft_vox --seed <seed> --benchmark 15` flights on RTX 4070 Ti,
1920 × 1080, 512-block distance, immediate presentation, 2 s warmup.
Times in milliseconds. Each flight had zero staging failures, pool
rejections and frames over 33.3 ms.

| Seed | Frame p95 / p99 | GPU mean / p95 | Terrain / mesh means | Arena peak bytes |
|---:|---:|---:|---:|---:|
| 1337 | 2.685 / 3.059 | 0.929 / 1.237 | 1.589 / 1.845 | 128,464,176 |
| 42 | 3.278 / 3.793 | 1.295 / 1.562 | 2.133 / 1.841 | 251,938,896 |
| 863251 | 2.433 / 2.717 | 0.808 / 1.064 | 1.496 / 1.833 | 100,399,000 |

All three stayed below the [Phase A graphical budgets](benchmarks/issue-339-worldgen-v3-baseline.md).
Compared with the original PR flights, worst frame p95/p99 went from
3.657/4.015 to 3.278/3.793 ms, worst GPU mean/p95 from 1.369/1.656 to
1.295/1.562 ms and largest arena from 231.6 to 251.9 MB. These are
independent flights and do not establish a causal speedup.

A local instrumented executable linked the final Release generator.
A steady clock started on entry to main and stopped after a successful
unpaused solo presentation with nonzero indirect command count. The
probe exited after this frame. Three fresh launches per seed used no
benchmark warmup and no OS or driver cache flush. Other tests ran on
the machine. The measurement includes initialization and submission,
excludes scanout, and has no Phase A numerical threshold.

| Seed | First playable ms, all launches | Median | Indirect commands |
|---:|---|---:|---:|
| 1337 | 1616.270, 723.854, 731.231 | 731.231 | 376 |
| 42 | 767.976, 697.974, 747.515 | 747.515 | 525 |
| 863251 | 667.709, 662.414, 735.272 | 667.709 | 183 |

The reviewed PR had no startup measurement. There is no comparable v9
startup or GPU run here. The temporary launch probe is excluded from
the product.
