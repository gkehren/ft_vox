# Regional hydrology and coasts (#343)

Phase E of #338 changes base voxels. **Start a new world.** Generator 7
rejects earlier saves, checkpoints and mismatched peers under the existing
[compatibility decision](adr/worldgen-v4-compatibility.md). No catalog,
wire layout, chunk dimension or save encoding changes.

The [review measurements](worldgen-v4-hydrology-review.md) supersede the initial calibration and timings below.

## Reading the graph

[Drainage.hpp](../src/Chunk/Drainage.hpp) samples one jittered junction in
each 320 × 320 cell, including negative coordinates. Rank is rounded
structural elevation times eight plus three hash bits. Among strictly descending
neighbors, compare the lowest rank with the gentlest descent. A diagonal
must beat both bordering cardinal ranks to avoid crossing the opposite
diagonal. Fixed offset order breaks rank ties. For distinct candidates,
sample each midpoint once. Charge 3 per block above source stage + 3,
4 per block below receiving stage, 0.35 per block away from linear grade
and 0.24 per block of fall. When `validCount > 2 && bestCost > 35`, routing
probes remaining valid neighbors (up to all eight midpoints). Every cost
comparison uses strict `<`, so exact ties retain the incumbent candidate. This allows
steep torrents in descending valleys without widening the stencil. Local minima and nodes at or
below sea level terminate it. Equal ranks cannot cycle. A source at Y=192
can start at Y=189. Stage is structural elevation minus three with a sea
floor of 64. The existing relief shoulder stays below 216.

* **Potential area** (`flow`) counts cells including dry headwaters.
  **Discharge** sums their runoff. Each contributes 1–5 units from the
  clamped integer part of 3 + 4 × base humidity at the junction, before
  erosion, channel cutting and riparian enrichment. These are indices,
  not cubic meters per second. Both sums saturate exactly at 24 because
  each visited cell supplies at least one unit. The upstream walk visits
  at most 24 contributors with eight neighbor checks apiece. Routing
  uses eight neighboring ranks and two initial midpoint heights, probing
  remaining valid neighbors when `validCount > 2 && bestCost > 35` (up to
  eight midpoints). A 32 × 32 thread-local
  cache stores results by seed and cell. Eviction only changes work.
* **Visibility** starts at three units. Half of two-unit nodes also
  materialize by hash. A single dry cell supplies subsurface runoff.
  A two-unit unmaterialized reach with local runoff one cuts a shallow
  wash above sea level. A wet reach always continues into an active
  node or the sea, even through dry terrain.
* **Order** is a discharge class, independent of traversal order.
  Orders 1–4 start at 2, 7, 11 and 19 units. Nominal diameter is
  3.3 + 1.04 × discharge blocks. Center depth starts at two blocks
  plus 1.5 × order, rounded down, before plunge-pool corrections.

## From graph to columns

[TerrainGenerator.cpp](../src/Chunk/TerrainGenerator.cpp) fits a bend
using three candidate midpoint saddles, penalizing both ridge cuts and
terrain below the receiving stage. Two further quarter samples shape a
monotone profile. The rasterizer eases between these stages, with up to
16 steps or three on selected steep reaches. Lowland bends fade into the
junctions. Large mouths divide around an asymmetric bar. Both arms share
the same stage. Overlaps keep the lower stage and deepest equal-stage bed.

Inland sinks are closed static basins. Their rotated, indented shores have
a nominal radius up to 59 blocks. Some high springs widen into open tarns
that spill into their first reach. Bed depth tapers toward the banks.
The cardinal stencil holds dry banks up to stage and extends a high water
column down to its plunge pool. Existing bed seals, ice and replicated
shells read the same columns. Positive river values carry stage, negative
values carry dry-bank proximity for ecology and vegetation. This final
moisture feedback never enters runoff.

The candidate search includes one neighboring cell plus the maximum
118-block reach relative to the 120-block junction inset. This is a
spatial bound on which links to inspect. The dense erosion halo, chunk
scratch, map cancellation and task priority are unchanged. Stage and
geometry depend only on the seed and coordinates.

Ocean relief now blends a deeper basin with a shelf modulated by regional
fragmentation and the ridge axis. Steep beach faces expose rock. Reef beds
need 4–16 blocks of water, warm moist climate and suitable coastal and
floristic signals. Coral growth checks neighboring reef ownership. Kelp
starts in 5–24 blocks of temperate ocean water. Seagrass is limited to 1–12 blocks above the actual bed,
using the local water stage and excluding frozen water. The river freeze threshold
moves from −0.36 to −0.26 to retain cold-stream coverage at lower channel
density. The ocean threshold stays at −0.40.

## Initial calibration and limits (9e43834)

Windows at (0,0) use seeds 1337, 42, 4217, 863251, 9001, 202607,
733199 and −54321. Macro samples cover 16,384 blocks per side at step 64.
Regional samples cover 2,048 at step 8. The graph includes every cell
intersecting each window and traces beyond the edges. Length sums straight
junction distances, including zero for an isolated active lake. Width
statistics below use the unsplit nominal diameter. Raster spans also
include lakes and are highly resolution dependent.

| Eight macro windows | Phase D, v6 | Phase E, v7 |
|---|---:|---:|
| Median window chain p50 / p90, blocks | 178 / 376 | 463 / 989 |
| Longest chain, blocks | 1,104 | 3,344 |
| Mean river / beach coverage | 3.65% / 4.03% | 1.51% / 5.02% |
| Mean ocean / frozen ocean / reef | 20.96% / 3.91% / 0.46% | 19.21% / 3.53% / 0.31% |
| Regional mean river coverage | 2.90% | 0.80% |

The [v3 baseline](worldgen-v4-baseline.md) recorded 130 / 340 / 872
blocks on fixed seeds. An initial 160-block spacing gave 248 / 640 / 1,455
on seed 1337. At 320 blocks the eight macro windows contain 8,011 / 791 /
484 / 258 links by order. Median nominal width is 7.46 blocks, p90 ranges
from 12.66 to 13.70, maximum 28.26 versus the old 10.5-block nominal cap.
Fewer than 0.1% of active nodes hit the **area** cap in each window.
91.7–94.4% of chains terminate at sea or a lake with nominal radius at
least 32. This is a size proxy for a major basin. Lakes have no names.

**Before review.** The median and maximum exceed the Phase A
targets. The p90 still falls short of 1,200 blocks. The route chooses a
neighbor before fitting its intermediate profile, so steep cuts and
locally raised banks can occur. The sampled paths cannot prove every
possible junction. The macro network still has a directional bias from
eight-neighbor routing. Review this tradeoff before closing #343.

A 256² seed-1337 grid at step 32 compared temperate ocean and reef beds
with v6. Median depth fell from 8 to 5 on the shelf (continentality above
−0.45) and rose from 28 to 42 offshore (below −0.70). Deep samples now
span 34–50 blocks. Both grids contained 2,687 deep samples.

## Initial evidence

[Macro graph](images/worldgen-v4-hydrology/macro-1337.png) ·
[Split mouth](images/worldgen-v4-hydrology/delta.png) ·
[Lake and inflows](images/worldgen-v4-hydrology/lake.png)

Light blue marks rasterized channels. Straight graph links transition from
blue to yellow by order. Pink marks lake terminals and white marks outlets.
The 1,024² step-one windows at 202607 (−2962,1143), 42 (797,−514) and
−54321 (0,0) passed 6/6, 3/3 and 1/1 eligible descending links.

The terrain test follows ten source paths through generated chunks with
four-neighbor searches over contiguous water and ice intervals. All 21
reach traversals connected, including shared downstream segments, four
ocean arrivals and six arrivals at four inland basins. The test scans
141² neighborhoods, counting same-stage columns including tributary
aprons. The footprints and maximum depths were 8,787/16 at 202607
(515,4977), 6,772/15 and 7,719/16 at −54321 (459,443) and (−515,147),
and 5,692/14 at 42 (797,−514). These are local stage footprints, not
polygon areas. The tests also check bank support, cave seals, high
sources, ice, falls, runoff continuity and decreasing order frequencies.

All eight v6 anchor coordinates remain pinned. MSVC Release chunk hashes
changed at five anchors, sample hashes at five and drainage hashes at all
eight. The graph fingerprint now includes runoff, discharge, bend and
grades. Geography hashes stayed identical. Ecology probes moved to
exposed banks, a cliff, frozen water and dry forest/taiga and plain
columns following the channel changes. Their assertions remain in place.

### Fixed Vulkan views

RTX 4070 Ti, Vulkan 1.4.357, 640 × 360, five fixed cameras in air,
zero failed captures. The finite capture radius is visible at the horizon.
Validation layers were off. No visual golden images were regenerated.

| Source and descent | Receiving waters |
|---|---|
| ![Open alpine source](images/worldgen-v4-hydrology/alpine_source.png) | ![Forest lake](images/worldgen-v4-hydrology/regional_lake.png) |
| ![Frozen falls](images/worldgen-v4-hydrology/frozen_falls.png) | ![Split mouth](images/worldgen-v4-hydrology/estuary.png) |
| ![Confluence](images/worldgen-v4-hydrology/tributaries.png) | Dense forest obscures portions of the smaller tributaries. |

### Streaming

Windows Release, 1920 × 1080 immediate presentation, 512-block view,
2 s warmup, 15 s per flight. Times in ms. The terrain suite overlapped
part of the benchmark. This run measures streaming after warmup and
does not measure time to first playable frame.

| Seed | Terrain / mesh mean | Frame p95 / p99 | GPU mean / p95 | Arena peak bytes |
|---|---:|---:|---:|---:|
| 1337 | 1.71 / 2.49 | 2.93 / 4.93 | 0.81 / 1.09 | 136,532,608 |
| 42 | 2.63 / 3.28 | 3.57 / 3.98 | 1.32 / 1.56 | 270,188,032 |
| 863251 | 1.61 / 2.39 | 2.10 / 2.53 | 0.72 / 0.95 | 132,697,896 |

No frames exceeded 33.3 ms. No staging failures or pool rejections.

### CPU cost

Seed 1337, Windows x64 Release. Values are p50 / p95 / p99. Map p99
is the maximum of 20 calls. The table shows two full runs on the same
source, with 100 chunk samples, 500 point samples and 256 chunks per
streaming pass.

| Case | First run | Repeat |
|---|---:|---:|
| Chunk cold ms/chunk | 2.114 / 3.170 / 4.077 | 1.432 / 1.894 / 2.046 |
| Chunk warm ms/chunk | 2.071 / 2.899 / 3.276 | 1.384 / 1.852 / 2.040 |
| Biome point cold us/query | 25.700 / 47.400 / 57.100 | 23.400 / 40.400 / 48.800 |
| Biome point warm us/query | 4.500 / 6.600 / 10.300 | 4.400 / 5.000 / 5.800 |
| Sample point cold us/query | 29.000 / 51.800 / 79.400 | 23.300 / 38.800 / 50.800 |
| Sample point warm us/query | 5.700 / 6.900 / 13.800 | 4.400 / 5.000 / 5.900 |
| Adjacent cold ms/chunk | 1.919 / 2.491 / 2.902 | 1.303 / 1.535 / 1.641 |
| Adjacent warm ms/chunk | 2.008 / 2.688 / 4.389 | 1.299 / 1.504 / 1.628 |
| Dispersed cold ms/chunk | 2.160 / 3.186 / 4.340 | 1.576 / 1.985 / 2.177 |
| Dispersed warm ms/chunk | 2.040 / 2.835 / 3.479 | 1.569 / 2.000 / 2.213 |
| Dense biome map cold ms/map | 13.317 / 14.209 / 14.514 | 10.018 / 10.696 / 11.205 |
| Dense biome map warm ms/map | 12.580 / 14.270 / 15.156 | 10.035 / 10.400 / 10.432 |
| Tiled biome map (zoom 0.10) cold ms/map | 1082.661 / 1125.361 / 1170.954 | 863.765 / 1237.201 / 1258.779 |
| Tiled biome map (zoom 0.10) warm ms/map | 1103.345 / 1153.203 / 1167.038 | 1005.776 / 1057.954 / 1075.260 |

The worker cache is 78,088 bytes including 264 bytes for provinces.
Dense and tiled scratch limits remain 10,650,240 and 696,960 bytes.
For comparison, [Phase D](worldgen-v4-ecology.md) recorded 1.467 / 1.386 ms
cold / warm chunk medians, 64 / 6 µs cold / warm biome point p95 and
835 / 871 ms tiled map p95. Cross-run timing is sensitive to host load.

The first dispersed pass exceeded the 3.10 / 3.75 ms p95 / p99 hard
caps and chunk medians exceeded soft targets. This did not reproduce on
the second run. The profile also showed increased time in unrelated
voxel fill and border work. The cause remains uncertain. Both runs
exceeded the zoom 0.10 biome map soft p95 of 950 ms while remaining
under the 1,250 ms hard cap. The rasterizer rejects columns outside
the lateral support before evaluating the bend and reuses the existing
dense fields. Further profiling should separate the cost of the new
coast blend across the whole dense grid from the smaller fraction of
columns inside reaches. Review the [budget policy](benchmarks/issue-339-worldgen-v3-baseline.md)
before merging.

### Reproduction

The analyzer writes window schema 3 with 25 catchment bins, order
counts, nominal widths, connected lake areas and depths, excavation,
fill and separate discharge saturation. CSV adds runoff,
discharge and visibility. The Python comparator accepts both window
schemas. Summary and performance schemas remain at 2.

```powershell
cmake --build build --config Release --target test_terrain test_worldgen_analyzer ft_vox_visual_tests ft_vox ft_vox_headless ft_vox_server test_game_simulation test_world_persistence
ctest --test-dir build -C Release -R 'TerrainGeneration|Worldgen|GameSimulation|WorldPersistence|HeadlessSmoke|CoreIncludeGuard' --output-on-failure
$terrain = 'build/tests/Release/test_terrain.exe'
foreach ($seed in 1337,42,4217,863251,9001,202607,733199,-54321) {
    foreach ($preset in 'macro','regional') {
        & $terrain --analyze --preset $preset --seed $seed --center 0 0 --out-dir "build/$preset-$seed"
    }
}
& $terrain --analyze --seed 202607 --center -2962 1143 --size 1024 --step 1 --out-dir build/mouth
& $terrain --analyze --seed 42 --center 797 -514 --size 1024 --step 1 --out-dir build/lake
& $terrain --analyze --seed -54321 --center 0 0 --size 1024 --step 1 --out-dir build/ice
& $terrain --analyze --seed 987654 --center 1410 -6690 --size 1024 --step 1 --out-dir build/held-out
& $terrain --analyze --seed 1337 --center 0 0 --size 256 --step 32 --csv --out-dir build/coast
& $terrain --analyze-perf --seed 1337 --out-json build/hydrology-perf.json
build/tests/Release/ft_vox_visual_tests.exe --worldgen-hydrology --camera-mode fixed --out build/hydrology
foreach ($seed in 1337,42,863251) {
    build/Release/ft_vox.exe --seed $seed --benchmark 15
}
```
