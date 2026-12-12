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

The generator reuses the river and erosion scratch grids before channel
rasterization and the spent ridge grid for the floristic field. All query
paths share the same dense pipeline, including tiled halos. No new retained
grid, feature radius, cache, loaded neighbor or map scheduling dependency.

## Surface and vegetation contract

The sign of the woodland score selects the map biome. Its smooth transition
from −0.15 to +0.15 mixes prairie and forest. The dry margin spans 0.18
humidity units, the jungle margin 0.20, and exposed mountain terrain takes
over from Y=120 to 132. Width in blocks depends on the local gradient.
The weight interpolates grass and foliage colors before the existing 5×5
filter. A seeded world-column draw selects soil and plant community.
Tree density and species come from that community. On the temperate side
spruce can precede snow. Bank influence increases ground cover and fern
eligibility. Phase G (#345) can reuse these weights for stands and spacing.

Cold and marine palettes cannot exchange soil with land in either direction.
The explicit dry bank sediment rule runs after this guard. Underwater floors,
cliff exposure, high-altitude snow, subsoil and ice crusts use the owner.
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

MSVC x64 Release. Medians of the five fixed and three held-out origin
windows from the [Phase A protocol](worldgen-v4-baseline.md), 256² samples
each. Each pair reads v3 → v6, so changes include phases B and C.

| Measure | Macro fixed | Macro held out | Regional fixed | Regional held out |
|---|---:|---:|---:|---:|
| Step in blocks | 64 | 64 | 8 | 8 |
| Terrestrial components/km² | 75.7 → 32.7 | 74.6 → 32.6 | 691 → 394 | 700 → 484 |
| Terrestrial adjacent pairs changing biome (%) | 55.8 → 34.8 | 55.6 → 35.2 | 17.6 → 10.7 | 18.9 → 12.3 |
| Interior area p90 (blocks²) | 24,576 → 40,960 | 28,672 → 45,056 | 1,216 → 448 | 1,408 → 512 |
| Single-sample interior (%) | 59.3 → 60.4 | 59.4 → 60.2 | 59.1 → 67.1 | 56.5 → 65.7 |
| Effective biomes | 17.5 → 17.9 | 17.5 → 19.1 | 15.2 → 2.5 | 16.4 → 10.3 |

All eight macro maps contain all 31 biomes. Median largest connected land
patch excluding ocean, reef, beach and river classes grew from 0.668 to
3.711 km² fixed and 0.573 to 2.744 km² held out. Desert coverage rose from
0.62% to 3.45% fixed and 0.54% to 2.60% held out. Median coverage of each
rare variant (volcanic, mushroom, reef, glacier, spikes, oasis) lies between
0.16% and 0.80% in both cohorts. Frozen river is just below 1% fixed.

**Remaining calibration.** Regional components/km² also fell against
generator 5 (509 fixed and 557 held out). Interior p50 stays at one sample
at both scales. Narrow channels split into many pieces on coarse grids.
River and frozen river account for a median 68% and 62% of regional
terrestrial components. Several fixed origins are dominated by ocean.
Regional p90 regressed and the Phase A fragmentation targets remain open.
Reassess after #343 and at #348 with the same unfiltered metrics.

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

All eight sample hashes changed with the climate fields. Four chunk hashes
changed with local biome, color and vegetation output. Geography and
drainage fingerprints stayed identical. The contrasting plains test now
samples two v6 plains from the 1337 macro map with the same thresholds.
The cold gallery test checks 512 generated columns straddling a chunk seam.

## Performance

Release, seed 1337. Triples show p50 / p95 / p99. Map p99 is the maximum
of only 20 samples. The machine also ran compilation during this CPU run.

| Case | Cold or first pass | Warm or second pass |
|---|---:|---:|
| Chunk, ms (100) | 1.47 / 2.10 / 2.16 | 1.39 / 1.97 / 2.27 |
| Adjacent, ms (256) | 1.23 / 1.70 / 1.79 | 1.30 / 2.29 / 4.12 |
| Dispersed, ms (256) | 1.60 / 2.24 / 2.50 | 1.54 / 2.15 / 2.38 |
| Biome point, µs (500) | 53.3 / 76.4 / 101.6 | 5.3 / 7.0 / 8.7 |
| Sample point, µs (500) | 48.1 / 62.5 / 69 | 4.5 / 5.6 / 6.8 |
| Dense biome map, zoom 1, ms | 10.1 / 12.9 / 13.7 | 10.1 / 10.7 / 10.9 |
| Tiled biome map, zoom 0.1, ms | 979 / 1,015 / 1,035 | 988 / 1,062 / 1,117 |

Tiled p95 rose from [Phase C](worldgen-v4-relief.md)'s 924 / 974 ms.
Both exceed the [950 ms soft budget](benchmarks/issue-339-worldgen-v3-baseline.md)
and remain below 1,250 ms. Three extra noise grids run over dense interiors
even at zoom 0.1. A candidate optimization is to defer flora sampling to
requested columns while retaining dense base humidity for channel slopes
and checking exact FastNoise parity. Existing cancellation and tile sizes
are unchanged. Zero fallback pixels. Worker caches total 53,512 bytes,
dense/tiled scratch caps 10,650,240 / 696,960 bytes. Peak working set 15.94 MiB.

Vulkan, 1920×1080, immediate presentation, 512-block view, two seconds
warmup and 15 seconds per flight. Times in ms. Startup used separate
direct-seed launches, one per seed with warm filesystem caches. A temporary
steady-clock probe ran from main entry to first successful unpaused solo
presentation submission with a positive indirect command count. It was
removed and the game rebuilt before the flights.

| Seed | Startup (commands) | Terrain / mesh mean | Frame p95 / p99 | GPU mean / p95 | Arena peak bytes |
|---|---:|---:|---:|---:|---:|
| 1337 | 830 (355) | 1.19 / 1.59 | 2.54 / 2.75 | 1.01 / 1.29 | 155,696,768 |
| 42 | 769 (603) | 1.63 / 1.97 | 3.51 / 3.86 | 1.41 / 1.78 | 290,237,360 |
| 863251 | 768 (268) | 1.13 / 1.56 | 2.45 / 2.67 | 0.97 / 1.26 | 136,933,552 |

No frames exceeded 33.3 ms. No staging failures or pool rejections.
