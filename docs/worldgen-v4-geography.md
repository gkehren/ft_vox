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
analyzer, comparator, core include guard, world persistence, world checkpoint,
wire protocol and all four headless tests. The persistence test creates v3
metadata, attempts a v4 open, checks the error and reopens with v3.
No Vulkan captures or reference updates were performed. Old fixed cameras
may now see different terrain or lie underwater.

### CPU measurements

A paired seed 1337 run used 100 chunk samples, 256 dispersed chunks and
500 point samples. Only the map iterations were reduced to two in this pair.

| Metric | v3 | v4 |
|---|---:|---:|
| Cold / warm chunk p50 (ms) | 1.58 / 1.53 | 1.72 / 1.72 |
| Dispersed first pass p95 / p99 (ms) | 2.03 / 2.28 | 2.49 / 2.79 |
| Warm biome point p50 / p95 (µs) | 3.5 / 5.1 | 5.1 / 6.6 |
| Cold biome point p95 (µs) | 69.9 | 81.6 |

The additional field uses the existing height buffer before height evaluation.
Caching the nine sites avoids recomputing hashes for adjacent columns.
Combined drainage and province cache storage is 53,512 bytes per worker.
The dense and tiled scratch limits are unchanged.

The first full v4 timing run under heavy host load exceeded the hard
limits for dispersed generation (9.30 ms p95) and tiled maps (1,387 ms
cold p95). A separate full repeat with 20 iterations per map case measured
1.46 / 1.40 ms cold / warm chunk p50, 2.45 / 2.81 ms dispersed first-pass
p95 / p99, 77.1 µs cold biome point p95 and 4.2 / 6.2 µs warm p50 / p95.
Dense cold / warm p95 was 13.21 / 13.23 ms and tiled zoom 0.10 was
897 / 885 ms, with zero fallback pixels. These repeat values meet the
[CPU soft budgets](benchmarks/issue-339-worldgen-v3-baseline.md).
This is a single-seed check on a shared machine. Both atlas windows
produced byte-identical CSV and geography layers before and after caching.
