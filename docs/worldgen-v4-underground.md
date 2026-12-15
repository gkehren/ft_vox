# Regional underground generation (#347)

Phase I of #338 changes generator 10 to 11. See the [compatibility decision](adr/worldgen-v4-compatibility.md).
All geometry is CPU generated. Point and biome maps still describe the surface.
No new material, inventory, network or save representation is required.

## Generation and bounds

* A seeded junction occupies the inner 49 by 49 positions of each 96-block
  cell at Y19–42. Project each column onto the four incident segments,
  interpolating the center height along the incline. The minimum endpoint
  inset of 24 exceeds the largest chamber and tunnel widths. No diagonal
  owner can contribute. A site has a roughly one-in-five major room chance
  and a half chance of rising to Y60. Existing near-surface fissures make
  daylight connections where they overlap. Seven blocks of cover still
  gate the new work. There is no guarantee of a surface opening per junction.
* Wet carbonate rocks widen galleries and chambers. Hard rocks suppress
  deep rooms. Volcanic rocks favor taller, narrower rifts. Continuous weights
  and the moisture field drive these changes across province boundaries.
  The junction mask fits one 64-bit word per active column. No new retained
  grid, region scan or neighbor generation is involved.
* The lake floor search, core and border use the same deformation and
  trilinearly reconstructed fields. Water retains natural floors and side
  lining. Bed seals override galleries. The global lava table ends at Y11
  with dry volcanic pockets possible through Y24. Fluids are static and
  player excavation can breach a seal.
* Each 16-block source cell is offset seven blocks on both axes. Replay
  walks in ore, source Z, source X, candidate order. A maximum of 16 moves
  bounds the search to 4 by 4 cells. Manhattan rejection precedes biome
  reads inside the existing 20-column halo. Each walk advances through
  world coordinates even when outside the target or in unsuitable rock.
  Only valid core hosts change. The shell keeps the existing host permission.
  One quarter of the ordinary attempts (rounded up) can be lost or added
  according to richness and affinity. Coal favors softer strata, copper
  and gold favor volcanic rocks, other ores favor harder rocks. Badlands
  bonuses and mountain-only emeralds remain separate.

## A/B observations

MSVC x64 Release, v10 at 46280d1 with the diagnostic exporter only, then
v11. For each of 1337, 42 and 863251 sample a 192-square origin window
and one window per geological province, centered on the first >80% weight
site in a fixed 512-step search. This stratified sample gives 2,592 chunks
per version. It includes deep ocean and mountain terrain and does not
estimate global province frequencies.

![Horizontal and vertical slices](images/worldgen-v4-underground/underground.png)

In the left plan the rims advance in conspicuous pairs, especially along
the curved passage below center. In the right plan the rim takes individual
steps and fine links survive. Count air changes across neighboring X, Y
and Z samples in Y12–47, omitting the last pair on each axis for equal
parity counts. Even/odd starts changed from 398,923/1,609,805 to
1,245,797/1,238,077. Interpolation retains the two-block lattice and halo.

| Median across 18 windows | v10 | v11 |
|---|---:|---:|
| Six-connected components with two blocks of dry clearance | 318 | 275.5 |
| Largest component positions | 95,451 | 198,045 |
| Largest share of dry positions | 54.8% | 91.2% |
| Chamber cores with 9×9×9 clear neighborhoods | 7.5 | 8.5 |
| Largest core volume in valid centers | 9,952.5 | 13,594.5 |

The test measures connected space. It allows vertical moves and does
not simulate walking, jumping or climbing. Some rooms remain isolated.
Across all windows, 593 → 614 columns have uninterrupted air from Y46
to sky and a connected route down to Y24. This counts columns, so one
mouth may contribute many. For seed 1337 a focused 24-chunk flood
reaches both junctions 102 blocks apart in X and the upper shaft.
All 2,139,756 v11 water voxels at Y1–36 inside the one-column outer rim
had neither air nor lava underneath or on the four sides, including at
chunk seams. This includes ocean water. The terrain suite separately
checks bedrock, elevated beds, shell equivalence, ore ranges and replay.

### Minerals per 256 columns

Group both depth variants and assign each column by dominant geology.

| Region | Coal | Iron | Copper | Gold | Lapis | Redstone | Diamond | Emerald |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| Sedimentary | 10.39 | 56.33 | 47.30 | 14.66 | 9.79 | 28.74 | 9.75 | 0.15 |
| Granitic | 2.41 | 32.74 | 25.35 | 16.27 | 10.84 | 30.94 | 11.26 | 0 |
| Metamorphic | 10.44 | 42.81 | 28.91 | 13.05 | 7.55 | 27.34 | 9.36 | 2.11 |
| Volcanic | 4.44 | 42.93 | 44.10 | 18.95 | 10.99 | 32.10 | 11.42 | 0 |
| Karst | 6.58 | 60.05 | 53.10 | 15.17 | 12.03 | 27.61 | 8.65 | 0 |
| All v11 | 7.05 | 47.69 | 40.17 | 15.48 | 10.24 | 29.21 | 10.01 | 0.45 |
| All v10 | 7.11 | 44.86 | 42.24 | 16.40 | 10.27 | 28.34 | 9.72 | 0.47 |

The largest aggregate movements are iron (+6.3%) and gold (−5.6%).
Volcanic copper increased from 35.59 to 44.10 while granitic copper
fell from 27.82 to 25.35. Low coal in the granitic sample also reflects
limited high terrain. All non-mountain resources occur in every region.
These are in-place counts, independent of mining cost.

## Fixed Vulkan views

All six cameras were verified in air. Dark interiors use exposure 6 except
the entrance and lava chamber. No visual golden images changed.
The gallery sightline shows a narrow connection beyond the dripstone.
The lake has stepped, mossy shallows. The entrance reveals a steep drop.
The transition view on the seed 42 geological transect shows changes in
wall material with depth. Bright emissive ore and lava can obscure detail.

| Gallery | Chamber | Lake |
|---|---|---|
| ![Gallery](images/worldgen-v4-underground/gallery.png) | ![Chamber](images/worldgen-v4-underground/chamber.png) | ![Lake](images/worldgen-v4-underground/lake.png) |
| Entrance | Transition | Exposed veins |
| ![Mouth](images/worldgen-v4-underground/entrance.png) | ![Transition](images/worldgen-v4-underground/transition.png) | ![Veins](images/worldgen-v4-underground/vein.png) |

## Reproduction

Run the following with Release binaries on PATH. Use the same exporter
on the v10 parent to produce the a-prefixed files. The optional report
uses NumPy, SciPy and Pillow. No Python dependencies enter the engine.

~~~powershell
foreach ($seed in 1337,42,863251) {
  test_terrain --underground $seed build/b$seed.bin
}
python tests/underground.py --before build/a1337.bin build/a42.bin build/a863251.bin --after build/b1337.bin build/b42.bin build/b863251.bin
ft_vox_visual_tests --worldgen-underground --out build/views347
test_terrain --analyze-perf --map-iters 3
ft_vox --seed 1337 --benchmark 30
~~~

## Execution and performance

Release builds of the game, headless runner, visual harness and targeted
tests succeeded. TerrainGeneration and WorldgenAnalyzer passed with the
new fixtures. Only the eight MSVC Release chunk fingerprints changed.
Sample, drainage, geography and geology pins stayed fixed. WorldSave,
WorldPersistence (including v10 refusal and reopen), CoreIncludeGuard,
HeadlessSmoke, HeadlessRunner, HeadlessMultiplayer and HeadlessDeps passed.

Seed 1337 paired runs used the analyzer with three map iterations.
The chunk and point cases keep their full sample counts. Values are
p50 / p95 / p99 in milliseconds except where marked.

| Case | v10 | v11 |
|---|---|---|
| Chunk cold | 1.775 / 2.827 / 3.217 | 1.973 / 2.752 / 3.187 |
| Chunk warm | 1.745 / 2.737 / 3.070 | 1.889 / 2.966 / 3.167 |
| Adjacent empty | 1.538 / 2.297 / 2.390 | 1.758 / 2.555 / 2.628 |
| Adjacent reused | 1.533 / 2.411 / 2.519 | 1.752 / 2.434 / 2.567 |
| Dispersed empty | 1.922 / 2.880 / 3.298 | 2.144 / 2.760 / 3.532 |
| Dispersed reused | 1.850 / 2.610 / 3.051 | 2.083 / 2.631 / 2.915 |
| Biome point cold µs | 34.4 / 57.1 / 93.2 | 30.8 / 50.6 / 71.5 |
| Biome point warm µs | 5.5 / 6.5 / 7.7 | 4.4 / 5.1 / 5.8 |

A full 20-iteration v11 run overlapped TerrainGeneration. Dense map
cold/warm p95 was 13.86/14.70 ms and tiled zoom 0.10 was 1094/1095 ms
(over the 950 ms soft target). Dispersed reused p99 reached 3.991 ms,
above the 3.75 ms cap in that concurrent run. The point/map paths have
no new underground work. To separate contention from generation cost,
repeat the chunk cases sequentially without other tests, using one map
iteration and ignoring those map timings.

| Seed | Cold / warm p50 | Dispersed empty p95 / p99 | Reused p95 / p99 |
|---|---|---|---|
| 1337 | 1.882 / 1.821 | 2.657 / 2.948 | 2.700 / 3.164 |
| 42 | 2.319 / 2.224 | 2.718 / 3.011 | 2.771 / 3.256 |
| 863251 | 1.769 / 1.738 | 2.678 / 3.094 | 2.638 / 3.340 |

The [Phase A](benchmarks/issue-339-worldgen-v3-baseline.md) cross-seed
median exceeds soft budgets but stays inside hard caps. Seed 42 alone
exceeds the 2.25/2.10 ms thresholds. Review these outliers before merge.
Profiling 12×12 chunks at seed 1337 shows 1.54 → 1.75 ms/chunk,
including fill 0.521 → 0.594 and ores 0.010 → 0.056. Keep interpolation
for the measured parity improvement. A further optimization candidate
is skipping coarse reads when shallow cover excludes both fields.
Fixed TLS stays 1,157,624 bytes and worker caches 78,604 bytes.
Paired peak process working set was 16.75 → 16.77 MiB.

A 30-second seed 1337 flight on RTX 4070 Ti, 1080p, distance 512,
recorded 18,607 frames. Frame p95/p99 was 3.304/3.781 ms with zero
frames over 33.3 ms. GPU mean/p95 was 1.193/1.554 ms, mean terrain
job 1.797 ms and mean mesh build 1.829 ms. No first-playable timing
or full multi-platform suite was measured here.
