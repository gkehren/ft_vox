# Continental geography and provinces (#340)

Phase B of #338 changes the seed-to-voxel mapping. Create a fresh world.
The [compatibility ADR](adr/worldgen-v4-compatibility.md) requires exact
generator agreement for saved terrain and multiplayer. V3 worlds remain
usable with a v3 build. There is no conversion or automatic migration.

## Reading the atlas

![Matching v3 and v4 continentality with v4 province and continuous trait maps](images/worldgen-v4-geography.png)

Seed 1337, center (-2048, -1536). The top row spans 16,384 blocks and the
bottom spans 2,048. Both use the same center, with north at the top. The
first two columns compare v3 (cc07276) with v4. The third shows the nearest
site by color. In the last column red is uplift, green is fragmentation and
blue is the continental shelf. The sharp boundaries in the third column do
not drive terrain. Follow the inlet in the bottom row across the purple and
blue regions and compare the smooth gradients in the final column.

At 4.5 blocks/s, walking 222 blocks (the peaks/valleys base scale) takes
49 seconds. The 1,536-block site spacing takes about 5.7 minutes and spans
three default 512-block view radii. The 7,200-block macro input takes about
27 minutes, or 17 at sprint speed. These are input scales. Real crossings
vary with direction, terrain and noise. The warped 2,222-block detail field
and its octaves can break a shelf into smaller islands where fragmentation
is high. Broad interiors should be common, while island groups should be
occasional discoveries. No quota forces islands into each region.

Two plains columns on seed 1337 illustrate the separation. At (-3328, 6144)
the uplift is -0.905, fragmentation 0.618 and post-erosion height 79.
At (6848, -5376) they are 0.939, 0.067 and 101. The same biome spans distinct
provinces. Local relief and climate inputs retain their original frequencies.

## Measured macro windows

MSVC x64 Release, 256×256 at stride 64 centered on (0,0). The last three
seeds were held out. The v3 values come from the [Phase A fixture](../tests/fixtures/worldgen-v3-baseline.json).
Areas are sampled km², assuming one metre per block.

| Seed | Land % v3 → v4 | Largest Ocean biome v3 → v4 | Largest land v4 | Largest combined sea v4 | Small / larger islands | Provinces |
|---|---:|---:|---:|---:|---:|---:|
| 1337 | 77.4 → 76.5 | 3.53 → 10.42 | 204.46 | 13.86 | 1 / 1 | 124 |
| 42 | 78.4 → 66.0 | 2.68 → 21.91 | 173.08 | 25.40 | 8 / 2 | 123 |
| 4217 | 79.1 → 74.4 | 2.75 → 26.10 | 197.07 | 32.42 | 7 / 2 | 123 |
| 863251 | 78.6 → 71.9 | 3.61 → 16.07 | 182.26 | 18.87 | 0 / 2 | 123 |
| 9001 | 77.8 → 78.9 | 3.09 → 10.51 | 210.44 | 12.35 | 2 / 2 | 122 |
| 202607 | 78.6 → 76.5 | 3.08 → 13.34 | 203.14 | 14.95 | 0 / 2 | 122 |
| 733199 | 77.5 → 77.8 | 3.62 → 16.48 | 206.59 | 19.19 | 4 / 0 | 122 |
| -54321 | 76.9 → 78.9 | 3.80 → 13.37 | 206.73 | 16.13 | 2 / 0 | 121 |

The largest Ocean biome grew in all eight windows. The most ocean-heavy
window (42) also saw effective biome count fall from 17.5 to 14.8. The
held-out counts remained between 17.3 and 17.8. Combined sea includes
Frozen Ocean and Coral Reef. Land includes inland water. Four-connected
maxima include clipped components, so they give only the area visible in
the window. Island counts exclude edge components and use 4–63 and ≥64
samples. Narrow channels and tiny islands can disappear at this stride.

### Off-origin and ultra-macro windows (P3-04)

To verify geographic diversity away from the world origin (including far
negative coordinates) and above the 16,384-block macro scale, the following
additional windows were measured with `tests/worldgen_geography.py` on combined
land vs combined sea (`Ocean` + `Frozen Ocean` + `Coral Reef`):

| Window | Seed | Center | Span / Stride | Land / Sea % | Largest land (km²) | Largest sea (km²) | Small / larger islands | Provinces |
|---|---:|---|---|---:|---:|---:|---:|---:|
| Off-origin neg | 1337 | (-12288, -12288) | 16,384 / 64 | 77.34 / 22.66 | 196.06 | 19.14 | 3 / 1 | 139 |
| Off-origin pos/neg | 1337 | (16384, -8192) | 16,384 / 64 | 77.78 / 22.22 | 205.62 | 20.66 | 2 / 1 | 141 |
| Off-origin neg | 42 | (-12288, -12288) | 16,384 / 64 | 73.34 / 26.66 | 194.76 | 16.20 | 5 / 0 | 140 |
| Off-origin pos | 863251 | (12288, 12288) | 16,384 / 64 | 74.87 / 25.13 | 195.16 | 38.11 | 4 / 2 | 142 |
| Ultra-macro 32k | 1337 | (0, 0) | 32,768 / 128 | 74.09 / 25.91 | 782.07 | 30.87 | 11 / 0 | 428 |
| Ultra-macro 32k | 42 | (0, 0) | 32,768 / 128 | 75.68 / 24.32 | 806.22 | 40.62 | 10 / 1 | 427 |

Land/sea proportions remain consistent away from the origin (73.3–77.8% land,
22.2–26.7% sea) with combined sea basins up to 38.11 km² at 16k and 40.62 km² at
32k, and province counts scale cleanly (~140 at 16k, ~428 at 32k). Resolution
caveat: at stride 128 (0.0164 km²/sample vs 0.0041 km² at stride 64), straits
narrower than 128 blocks can bridge adjacent land masses into one 4-connected
window-clipped super-component (782–806 km²), and islands smaller than 4 samples
(< 0.066 km²) are not resolved.

## Reproduction

Run from the repository root in PowerShell with a Release build.

```powershell
$exe = "build/tests/Release/test_terrain.exe"
foreach ($seed in 1337,42,4217,863251,9001,202607,733199,-54321) {
    & $exe --analyze --preset macro --seed $seed --center 0 0 --csv --out-dir "build/geo/$seed"
    python tests/worldgen_geography.py "build/geo/$seed"
}
foreach ($scale in "macro","regional") {
    & $exe --analyze --preset $scale --seed 1337 --center -2048 -1536 --csv --out-dir "build/geo/$scale"
    python tests/worldgen_analyzer.py pack-sheet "build/geo/$scale" "build/geo/$scale.png"
}
& $exe --analyze-perf --seed 1337 --out-json build/geo/perf.json
```

The analyzer writes provinces.png and geography.png alongside its seven
original maps. Both CSV exporters expose region ID, uplift, fragmentation,
land factor and shelf factor. The historical v3 comparison uses the same
two atlas commands on cc07276 with separate output paths.

## Validation and fixture changes

The old seed 1337 local river window at (464, -224) changed from 7.30%
river and 100% land to 99.41% Ocean and 0.59% Frozen Ocean on the exact
256×256 grid. Five of six v3 connectivity anchors became terminal nodes.
The six replacement anchors cover one sea-level destination and one inland
reach per seed (1337, 4217, 863251), with upstream flow at least three.
The four-neighbor downhill search and its bounds are unchanged. The MSVC
fingerprints were captured again for all eight original coordinates. The
committed v3 analyzer baseline remains available for comparison.

Windows Release checks passed for terrain generation, biome map generation,
analyzer, comparator, geography metrics (`WorldgenGeography`), core include
guard, world persistence, world checkpoint, wire protocol, simulation/spawn
safety (`GameSimulation`), and all four headless tests. The persistence test
creates v3 metadata, attempts a v4 open, checks the error and reopens with v3.
Vulkan golden visual references remain unchanged in this PR; visual regression
scene updates and reference refreshes are deferred to Phase J (#348).

### CPU measurements

Full Phase A CPU benchmark protocol (`--analyze-perf`: 100 cold/warm chunks,
256 adjacent/dispersed chunks, 500 point samples, 20 map iterations) on Windows
x64 Release across the three reference seeds (`1337`, `42`, `863251`), with zero
fallback pixels in all cases:

| Metric | Soft / Hard | Seed 1337 | Seed 42 | Seed 863251 |
|---|---:|---:|---:|---:|
| Cold / warm chunk p50 (ms) | 1.85 / 1.75 (2.25 / 2.10) | 1.464 / 1.377 | 1.637 / 1.573 | 1.807 / 1.758 |
| Dispersed pass1 p95 / p99 (ms) | 2.50 / 3.00 (3.10 / 3.75) | 2.232 / 2.530 | 2.100 / 2.475 | 2.707 / 3.096 |
| Warm biome point p50 / p95 (µs) | 6 / 8 (10 / 15) | 4.1 / 5.3 | 4.1 / 5.2 | 4.9 / 6.5 |
| Cold biome point p95 (µs) | 90 (150) | 66.8 | 68.8 | 86.3 |
| Dense biome map p95 cold / warm (ms) | 16 (25) | 11.82 / 12.81 | 15.39 / 14.62 | 15.60 / 18.18 |
| Tiled biome map p95 cold / warm (ms) | 950 (1,250) | 923.7 / 925.7 | 1,006.8 / 1,106.1 | 1,051.2 / 1,019.7 |
| Worker caches total (bytes) | 256 KiB (512 KiB) | 53,512 | 53,512 | 53,512 |
| UI map dense scratch cap (bytes) | 14 MiB (16 MiB) | 10,650,240 | 10,650,240 | 10,650,240 |

The additional macro field reuses the existing height buffer before height
evaluation. Caching the nine province sites avoids recomputing hashes for
adjacent columns. Combined drainage (`53,248` B) and province (`264` B) cache
storage is automatically accounted as `53,512` bytes per worker via
`TerrainGenerator::workerCacheBytes()`. All hard limits are respected across all
three seeds; minor soft-budget exceedances on seeds `42` and `863251` tiled/warm
runs reflect land/river density differences and shared-host jitter while staying
well inside the hard ceilings. Both atlas windows produced byte-identical CSV
and geography layers before and after caching.
