# Regional climate and ecological transitions (#342)

Phase D of #338 changes generated voxels. **Start a new world.** Generator
6 rejects earlier saves, checkpoints and mismatched peers under the
[compatibility decision](adr/worldgen-v4-compatibility.md). No catalog,
wire layout, HUD or map identity changes.

## Climate and hydrology contract

1. [Phase C](worldgen-v4-relief.md) consumes local noise to shape dunes,
   ponds, cones and relief. After one thermal pass, three independent
   3,100-block OpenSimplex2 inputs supply regional air, moisture and
   floristic variation. The scale describes the input domain. A region can
   be much smaller than a full wavelength.
2. [baseClimate](../src/Chunk/TerrainEcology.hpp) combines regional air
   and local detail. Coastal influence follows continentality and reduces
   temperature extremes by up to 19%, adding up to 0.16 moisture. Every
   100 blocks above sea level lowers temperature by 0.38 and moisture by
   0.16. Warm air dries the ground. These are stylized indices in [-1,1].
3. Phase E (#343) can consume base climate for drainage. Today's bank slope
   reads base humidity. Positive river values are water levels, negative
   values encode dry bank influence and zero is unaffected. Once all reaches
   are rasterized, proximity in [0,1] restores up to 12% of the moisture
   deficit. No water decision reads enriched moisture. The analyzer and
   TerrainSample expose final humidity and elevation-adjusted temperature.
   Neither climate stage reads a biome, carved bed or 3D surface.
4. The canonical classifier keeps water and mountain precedence, then
   combines moisture, erosion and floristic variation for canopy suitability.
   Forest can grow on flat ground. Elevation changes the snow and glacier
   mix. Strong cold, dry air and a floristic extreme select ice spikes.
   Weirdness still connects volcanic and oasis variants with their relief.
   Low inland pond cores retain oasis identity outside cold climates.
   Base climate, submerged outlet detection and the pond signature use
   pre-incision height. Final coasts, mountain and wetland eligibility,
   color and vegetation use the height after channel shaping. Seed 202607
   at (−392, 312) falls from above 120 to 99 and now maps to plains.

The generator reuses the river and erosion scratch grids before channel
rasterization and the spent ridge grid for the floristic field. Query paths
share the same canonical erosion pipeline (dense tiled halos or the Halo=2
13-cell sparse Manhattan diamond / sparse tiling). No new retained
grid, feature radius, cache, loaded neighbor or map scheduling dependency.

## Surface and vegetation contract

The sign of the woodland score selects the map biome. Its smooth transition
from −0.15 to +0.15 mixes prairie and forest. The dry margin spans 0.18
humidity units, the jungle margin 0.20, and exposed mountain terrain takes
over from Y=108 to 132. Both sides of Y=120 use the same lowland
mixture, including desert, savanna and jungle in hot regions. The mountain
fraction reaches 50% at 120. Snow, ice and volcanic terrain retain sharp
boundaries. Width in blocks depends on the local gradient.
The weight interpolates grass and foliage colors before the existing 5×5
filter. A seeded world-column draw selects soil and plant community.
Tree density and species come from that community. On the temperate side
spruce can precede snow. Bank influence increases ground cover and fern
eligibility. Phase G (#345) can reuse these weights for stands and spacing.

Cold and marine palettes cannot exchange soil with land in either direction.
The material query receives the canonical biome, selected community and
an independent sediment flag. Core, shell, tree and ground-prop support
queries use the same order. Wet beds take priority, followed by altitude
snow, cliff exposure, bank sediment and community soil. Both the owner and
the community can trigger rock exposure, including in the subsoil. The
regression fixture combines a desert owner, mountain selection and sediment
at Y=115. A gentle bank takes sand while a cliff retains rock over stone.

Rocks and ice formations use canonical geology. Logs and bushes evaluate
support along their footprint. Arid communities allow dry shrubs on sand
and red sand. Neither accepts grass, flowers or ferns. Only oasis palms can
root on ordinary sand among trees. Sediment never changes species eligibility.
Cacti require actual sand or red sand after rock placement. The seed 202607
surveys around (528, −576) and (416, 128) check desert and badlands shrubs,
their supports across a chunk boundary and cactus rooting.
Aquatic plants and coral use the water owner.
Only frozen river and frozen ocean freeze the top water voxel.

## Local review

North is up on both 256×256 one-block maps. The camera looks across each
site from an offset. Click a screenshot for the 640×360 render. Generator 5
is main at f69e56c. Both versions use the same local centers.

| Transition and seed (X, Z) | Before | After | Generator 6 Vulkan |
|---|---|---|---|
| Forest and prairie<br>−54321 (400, −424) | ![Forest and prairie v5](images/worldgen-v4-ecology/forest_prairie-v5.png) | ![Forest and prairie v6](images/worldgen-v4-ecology/forest_prairie-v6.png) | [![Forest and prairie](images/worldgen-v4-ecology/forest_prairie.png)](images/worldgen-v4-ecology/forest_prairie.png) |
| Taiga and temperate forest<br>−54321 (496, −72) | ![Taiga and temperate forest v5](images/worldgen-v4-ecology/cold_temperate-v5.png) | ![Taiga and temperate forest v6](images/worldgen-v4-ecology/cold_temperate-v6.png) | [![Taiga and temperate forest](images/worldgen-v4-ecology/cold_temperate.png)](images/worldgen-v4-ecology/cold_temperate.png) |
| Savanna and bamboo jungle<br>202607 (864, 136) | ![Savanna and bamboo jungle v5](images/worldgen-v4-ecology/dry_wet-v5.png) | ![Savanna and bamboo jungle v6](images/worldgen-v4-ecology/dry_wet-v6.png) | [![Savanna and bamboo jungle](images/worldgen-v4-ecology/dry_wet.png)](images/worldgen-v4-ecology/dry_wet.png) |
| Mountain and lowland<br>−54321 (760, 776) | ![Mountain and lowland v5](images/worldgen-v4-ecology/mountain_lowland-v5.png) | ![Mountain and lowland v6](images/worldgen-v4-ecology/mountain_lowland-v6.png) | [![Mountain and lowland](images/worldgen-v4-ecology/mountain_lowland.png)](images/worldgen-v4-ecology/mountain_lowland.png) |
| River and meadow<br>202607 (400, 392) | ![River and meadow v5](images/worldgen-v4-ecology/riparian-v5.png) | ![River and meadow v6](images/worldgen-v4-ecology/riparian-v6.png) | [![River and meadow](images/worldgen-v4-ecology/riparian.png)](images/worldgen-v4-ecology/riparian.png) |

The prairie clearing narrows into woodland. Spruce reaches the green side
of the cold boundary while snow stops sharply. Bamboo thins toward the
savanna. The mountain wall stays steep and the river banks are still
sparse in places. Stand composition and wider floodplains remain for G and E.
The five fixed cameras passed occupancy checks on RTX 4070 Ti, Vulkan
1.4.357, validation off. No regression reference images were rewritten.

## Matched analyzer results

MSVC x64 Release. Values read **v3 / v5 / corrected v6**. Each is the median
of per-window statistics for fixed seeds 1337, 42, 4217, 863251, 9001 or
held-out seeds 202607, 733199, −54321. The 48 analyzer runs use origin-centered
256² maps at strides 64 (macro) and 8 (regional). Use the commands below
with --csv on all three builds. Components, terrestrial edge rate, interior
areas (blocks²), singleton fraction and effective diversity use unfiltered
[Phase A definitions](worldgen-v4-baseline.md). River share divides river
plus frozen river component counts by total terrestrial components.
Named adjacencies count unordered right/down pairs per 10,000 grid edges
(130,560 edges per window). Coverage uses all grid samples. Medians need
not sum to 100%. A zero median does not imply absence from every seed.

| Metric | Macro fixed | Macro held out | Regional fixed | Regional held out |
|---|---:|---:|---:|---:|
| Components/km² | 75.70 / 67.26 / 32.74 | 74.63 / 66.82 / 32.72 | 691.37 / 508.55 / 405.31 | 700.17 / 557.18 / 522.49 |
| Edge % | 55.82 / 52.92 / 34.87 | 55.60 / 52.91 / 35.32 | 17.59 / 13.39 / 10.87 | 18.85 / 15.99 / 12.54 |
| Area p50 | 4096.00 / 4096.00 / 4096.00 | 4096.00 / 4096.00 / 4096.00 | 64.00 / 64.00 / 64.00 | 64.00 / 64.00 / 64.00 |
| Area p90 | 24576.00 / 28672.00 / 40960.00 | 28672.00 / 32768.00 / 40960.00 | 1216.00 / 1344.00 / 448.00 | 1408.00 / 1344.00 / 512.00 |
| Singleton % | 59.29 / 57.48 / 60.41 | 59.44 / 57.73 / 60.01 | 59.14 / 62.95 / 68.20 | 56.47 / 61.85 / 66.47 |
| Effective count | 17.53 / 16.51 / 17.92 | 17.48 / 17.08 / 19.11 | 15.19 / 3.33 / 2.52 | 16.37 / 14.80 / 10.26 |
| River share % | 12.18 / 14.58 / 29.80 | 12.40 / 15.10 / 30.49 | 41.57 / 49.68 / 66.24 | 41.22 / 57.88 / 59.90 |
| Plains–Forest | 234.99 / 208.33 / 52.01 | 224.49 / 221.35 / 56.14 | 83.10 / 14.17 / 5.59 | 57.52 / 37.38 / 18.54 |
| Desert–Savanna | 11.41 / 14.86 / 21.68 | 12.48 / 14.09 / 23.82 | 2.68 / 0.00 / 0.00 | 1.30 / 1.30 / 0.00 |
| Savanna–Jungle | 41.74 / 40.21 / 18.00 | 40.75 / 45.50 / 19.76 | 9.34 / 0.00 / 0.00 | 6.20 / 9.42 / 0.00 |
| Plains–River | 69.47 / 80.65 / 99.03 | 71.16 / 84.48 / 101.95 | 70.08 / 12.79 / 15.40 | 41.51 / 57.22 / 39.06 |
| Frozen Ocean (%) | 2.76 / 3.39 / 3.82 | 2.79 / 2.90 / 3.59 | 3.48 / 8.80 / 0.00 | 0.71 / 1.32 / 0.00 |
| Snowy Tundra (%) | 3.43 / 3.42 / 6.64 | 3.25 / 3.77 / 8.73 | 3.77 / 2.53 / 0.58 | 5.30 / 4.01 / 13.99 |
| Snowy Taiga (%) | 4.96 / 5.11 / 8.36 | 4.79 / 5.52 / 9.31 | 3.85 / 0.78 / 0.00 | 5.81 / 4.45 / 7.67 |
| Ice Spikes (%) | 0.09 / 0.11 / 0.38 | 0.10 / 0.13 / 0.79 | 0.06 / 0.00 / 0.00 | 0.05 / 0.01 / 0.04 |
| Ocean (%) | 18.80 / 22.32 / 22.63 | 19.67 / 19.96 / 18.82 | 20.17 / 67.20 / 78.22 | 20.32 / 9.27 / 9.44 |
| Beach (%) | 3.74 / 4.40 / 4.13 | 3.64 / 4.62 / 4.36 | 4.32 / 2.67 / 1.77 | 5.60 / 4.22 / 3.86 |
| Plains (%) | 8.24 / 8.30 / 10.37 | 8.16 / 8.74 / 10.76 | 10.15 / 3.22 / 3.12 | 7.86 / 6.13 / 10.76 |
| Forest (%) | 13.97 / 14.21 / 2.15 | 13.47 / 14.71 / 2.47 | 12.00 / 1.32 / 0.98 | 10.05 / 14.75 / 2.12 |
| Birch Forest (%) | 2.57 / 2.53 / 1.56 | 2.45 / 2.64 / 1.68 | 2.13 / 0.54 / 0.00 | 1.82 / 2.06 / 1.86 |
| Dark Forest (%) | 5.14 / 4.66 / 2.58 | 5.05 / 4.88 / 3.06 | 4.71 / 0.07 / 0.04 | 6.03 / 7.64 / 0.41 |
| Swamp (%) | 3.23 / 3.23 / 2.76 | 3.28 / 3.37 / 2.97 | 3.34 / 0.54 / 0.38 | 4.32 / 4.11 / 0.79 |
| River (%) | 2.85 / 3.06 / 2.61 | 2.92 / 3.21 / 2.65 | 2.69 / 0.52 / 0.52 | 2.89 / 3.76 / 2.02 |
| Desert (%) | 0.62 / 0.60 / 3.45 | 0.54 / 0.60 / 2.59 | 0.43 / 0.07 / 0.00 | 0.20 / 0.20 / 0.38 |
| Savanna (%) | 2.79 / 2.95 / 1.96 | 2.79 / 3.06 / 2.19 | 1.83 / 1.93 / 0.05 | 1.11 / 2.66 / 0.00 |
| Jungle (%) | 1.27 / 1.43 / 1.91 | 1.21 / 1.46 / 3.07 | 1.14 / 0.00 / 0.00 | 0.49 / 1.39 / 0.00 |
| Badlands (%) | 1.87 / 1.97 / 1.51 | 1.96 / 2.07 / 1.26 | 2.30 / 0.26 / 0.00 | 1.15 / 2.13 / 0.02 |
| Mountains (%) | 7.97 / 2.55 / 1.59 | 7.93 / 2.96 / 1.52 | 4.05 / 0.33 / 0.13 | 9.68 / 6.02 / 2.60 |
| Snowy Mountains (%) | 3.30 / 1.03 / 1.94 | 3.75 / 1.17 / 2.17 | 1.01 / 0.11 / 0.00 | 2.64 / 2.05 / 5.69 |
| Flower Meadow (%) | 2.14 / 2.80 / 3.15 | 2.15 / 3.00 / 2.94 | 1.88 / 0.66 / 0.58 | 2.34 / 1.36 / 3.42 |
| Cherry Grove (%) | 1.82 / 1.66 / 1.58 | 1.80 / 1.84 / 1.34 | 1.84 / 0.85 / 0.00 | 1.54 / 0.98 / 0.06 |
| Autumn Forest (%) | 1.88 / 1.81 / 1.13 | 1.94 / 2.14 / 1.11 | 1.77 / 0.10 / 0.00 | 0.58 / 1.05 / 0.19 |
| Redwood Forest (%) | 1.98 / 2.17 / 1.91 | 1.86 / 2.26 / 2.12 | 1.68 / 0.00 / 0.22 | 2.37 / 4.32 / 0.02 |
| Mangrove Swamp (%) | 1.09 / 1.40 / 1.28 | 0.99 / 1.37 / 1.63 | 0.79 / 0.01 / 0.00 | 1.33 / 0.45 / 0.07 |
| Bamboo Jungle (%) | 1.06 / 1.02 / 1.51 | 0.95 / 1.03 / 1.54 | 1.14 / 0.01 / 0.00 | 0.75 / 1.69 / 0.09 |
| Moor (%) | 0.97 / 1.03 / 3.78 | 0.97 / 1.24 / 3.84 | 0.91 / 0.32 / 0.54 | 1.27 / 0.31 / 6.28 |
| Glacier (%) | 0.16 / 0.16 / 0.41 | 0.17 / 0.18 / 0.49 | 0.07 / 0.00 / 0.00 | 0.40 / 0.27 / 0.02 |
| Frozen River (%) | 0.60 / 0.58 / 0.96 | 0.57 / 0.58 / 1.12 | 0.57 / 0.19 / 0.05 | 0.74 / 0.90 / 0.93 |
| Volcanic (%) | 0.54 / 0.23 / 0.17 | 0.50 / 0.26 / 0.17 | 0.34 / 0.00 / 0.00 | 0.34 / 0.29 / 0.13 |
| Oasis (%) | 0.05 / 0.06 / 0.41 | 0.05 / 0.05 / 0.33 | 0.00 / 0.00 / 0.00 | 0.04 / 0.03 / 0.00 |
| Mushroom Fields (%) | 0.19 / 0.20 / 0.59 | 0.19 / 0.22 / 0.44 | 0.07 / 0.00 / 0.00 | 0.49 / 0.26 / 0.00 |
| Coral Reef (%) | 0.17 / 0.20 / 0.48 | 0.22 / 0.18 / 0.38 | 0.06 / 0.01 / 0.00 | 0.11 / 0.00 / 0.00 |

Compared with v5, macro component counts roughly halve and interior p90
grows in both cohorts. Regional edges decrease but p90 falls, singleton
fractions rise and median patch size remains one sample. River classes
supply roughly two thirds of regional components on fixed seeds and three
fifths on held-out seeds. These counts include narrow channels fragmented
by sampling. Reclassifying incised banks raised regional components from
394 / 484 in the initial PR to 405 / 522. Keep the original targets through
#343 and #348. Several ocean-heavy fixed origins still have low diversity.

All 31 IDs appear at macro scale. Desert occurrence improves in both groups
but remains below 3% held out. Volcanic, mushroom, reef, glacier, spikes and
oasis medians stay within the 0.05–1% rarity range. Frozen river is just
below 1% fixed. The savanna–jungle and desert–savanna fixtures exercise
edges that can disappear from the regional median.

## Execution

Run the following from the repository root with Release binaries. Repeat
the analyzer for each protocol seed and local center above. For matched
maps, run the local command with the generator 5 binary as well.

```powershell
build/tests/Release/test_terrain.exe --analyze --preset macro --seed 1337 --center 0 0 --out-dir build/macro
build/tests/Release/test_terrain.exe --analyze --preset regional --seed 1337 --center 0 0 --out-dir build/regional
build/tests/Release/test_terrain.exe --analyze --preset local --seed -54321 --center 496 -72 --out-dir build/local
build/tests/Release/ft_vox_visual_tests.exe --worldgen-ecology --out build/views
build/tests/Release/test_terrain.exe --analyze-perf --seed 1337 --out-json build/perf.json
build/Release/ft_vox.exe --seed 1337 --benchmark 15
```

Against v5, all eight sample hashes changed with the climate fields. Four chunk hashes
changed with local biome, color and vegetation output. Geography and
drainage fingerprints stayed identical. The contrasting plains test now
samples two v6 plains from the 1337 macro map with the same thresholds.
The review corrections required no further anchor changes. The cold gallery test checks 512 generated columns straddling a chunk seam.

## Performance

### Final support and sediment check

Release, seed 1337. Same binary and command twice. Run one followed the
Vulkan captures. Run two ran separately. No concurrent compilation.
Both runs had zero failed calls and zero fallback pixels.

| Measure | 760dab1 | Run one | Run two | Soft target |
|---|---:|---:|---:|---:|
| Chunk cold / warm p50 (ms) | 1.467 / 1.386 | 1.975 / 1.950 | 1.462 / 1.383 | 1.85 / 1.75 |
| Worst dispersed p95 (ms) | 2.197 | 2.802 | 1.972 | 2.50 |
| Biome point warm p95 (µs) | 6.0 | 7.5 | 5.6 | 8 |
| Tiled cold / warm p95 (ms) | 835 / 871 | 999 / 1009 | 837 / 896 | 950 |
| Worker caches (bytes) | 53,512 | 53,512 | 53,512 | 262,144 |

The first run also exceeded the cold point soft target (91.5 vs 90 µs).
The repeat measured 63.7 µs. The slowdown did not reproduce. Neither run
establishes its cause. All seven requested CTests passed. All five Vulkan
images matched the previous captures byte for byte. Climate, classification
and all regression hashes were unchanged, so the atlas comparison still applies.

### Previous review measurements (760dab1)

Release, seed 1337. Triples show p50 / p95 / p99. Map p99 is the maximum
of only 20 samples. The CPU run followed compilation and testing and
finished before the GPU flights. All cases completed without fallback pixels.

| Case | Cold or first pass | Warm or second pass |
|---|---:|---:|
| Chunk, ms (100) | 1.467 / 2.001 / 2.312 | 1.386 / 1.972 / 2.190 |
| Adjacent, ms (256) | 1.260 / 1.741 / 2.001 | 1.244 / 1.560 / 1.786 |
| Dispersed, ms (256) | 1.595 / 2.028 / 2.579 | 1.592 / 2.197 / 2.707 |
| Biome point, µs (500) | 48.300 / 64.000 / 77.200 | 4.500 / 6.000 / 7.300 |
| Sample point, µs (500) | 47.900 / 63.500 / 109.600 | 4.500 / 5.400 / 6.300 |
| Dense biome map, zoom 1, ms | 9.831 / 10.416 / 11.103 | 9.734 / 10.105 / 10.448 |
| Tiled biome map, zoom 0.1, ms | 823.942 / 834.933 / 857.808 | 825.207 / 871.118 / 887.757 |

Tiled p95 was 835 / 871 ms versus 1,015 / 1,062 ms in the initial PR
and 924 / 974 ms in Phase C. The initial run overlapped compilation, so
this is not evidence of a speedup from the corrections alone. Both runs
of the corrected code are below the 950 ms soft target. Worker caches
total 53,512 bytes. Dense/tiled scratch caps remain 10,650,240 / 696,960
bytes and peak working set was 15.94 MiB.

Vulkan, 1920×1080, immediate presentation, 512-block view, two seconds
warmup and 15 seconds per flight. Times in ms. Startup was measured only on the initial
PR (768–830 ms), not repeated for this review.

| Seed | Terrain / mesh mean | Frame p95 / p99 | GPU mean / p95 | Arena peak bytes |
|---|---:|---:|---:|---:|
| 1337 | 1.60 / 2.17 | 2.90 / 4.32 | 0.99 / 1.28 | 145,393,072 |
| 42 | 2.31 / 2.68 | 3.88 / 4.28 | 1.45 / 1.75 | 271,408,408 |
| 863251 | 1.48 / 2.06 | 2.68 / 2.97 | 0.97 / 1.21 | 124,610,784 |

No frames exceeded 33.3 ms. No staging failures or pool rejections.
The worst worker means increased from 1.63 / 1.97 ms and worst frame
p99 from 3.86 ms. All remain within soft budgets. One run per seed
cannot isolate scheduling variance from generation cost. The single-thread
chunk medians stayed near 1.47 / 1.39 ms.
