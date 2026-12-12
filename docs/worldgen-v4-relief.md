# Regional relief and erosion (#341)

Phase C of #338 changes terrain. **Create a fresh world.** Generator version
5 refuses generator 3 and 4 saves, checkpoints and peers under the
[compatibility ADR](adr/worldgen-v4-compatibility.md). World height, wire
layout and persisted ordinals are unchanged.

![Matched hillshades for fixed and held-out regions, plus a dense summit](images/worldgen-v4-relief.png)

North is up. The top row uses v3 (cc07276). The bottom uses generator 5.
Blue marks wet columns. Green, tan and white show increasing 2D elevation,
with northwest lighting from the height gradient. These are analyzer data
before caves, surface perturbation and vegetation. The left two windows
span 2,048 blocks each. On 1337 follow the diagonal divide west of the lake.
On held-out 202607 the range bends along the south shore. The last column
covers 256 blocks around the 1337 summit at (-2312, -1688). Coast movement
also includes [Phase B](worldgen-v4-geography.md).

## Field contract

- Uplift favors massifs, erosion reduces them and promotes tableland.
  Fragmentation partitions tableland into plateaus and canyons. Weirdness
  and subsidence partition the balance into cliffs, basins and rolling
  ground. Each mask takes a fraction of the remaining weight. Nearest-site
  IDs only identify regions for diagnostics.
- The zero contour of a signed 1,550-block OpenSimplex2 input organizes
  narrow crests and wider foothills. At walking speed (4.5 blocks/s) its
  input scale spans about six minutes. Warped 222-block detail bends the
  spine and varies summit height. A separate weirdness contour cuts passes
  through it. Higher erosion widens and deepens those corridors. Tableland
  has narrower incisions following the range axis. This analytical erosion
  and one local thermal pass require no iterative upstream simulation,
  neighbor reads, larger halos or new caches.
- Continuous temperature and humidity **noise inputs** still shape dunes,
  ponds, wetlands and cones. D must keep these independent of elevation-adjusted
  climate, which can read the finished relief. Neither biome IDs nor channel
  levels feed back. The previous mountain test depended on the old erosion
  ordering. A 120-block mountain threshold now sits above most tableland.
- Above Y=184, excess e maps to 32e/(32+e). This approaches Y=216 smoothly,
  leaving at least 40 blocks above the structural surface for local features.
- `sampleRelief(x,z)` returns floating structural height, the maximum absolute
  cardinal height delta over one block, and inland ridge and valley strengths
  in [0,1]. It makes five bounded evaluations. Strength masks represent
  landform tendencies before climate accents. They do not predict water.
  Drainage uses one center evaluation per uncached elevation. Dense generation
  uses the same composer with temporary uplift and fragmentation in the
  river and thermal scratch arrays. Thermal redistribution and then channel
  carving follow composition. E owns channel paths, beds, levels and banks.
  Use `getTerrainSample` for the rounded result after both stages.

### Structural sampling contract and checks

`sampleRelief` clamps each center coordinate to ±8,000,000 before adding
cardinal offsets. This matches the analyzer's safe domain and leaves room
for ±1 and the 10,000 noise offset within float32 exact integer spacing.
Edge slopes use the actual adjacent columns, including one just outside
the center domain. The biome tile path's ±1 billion clamp protects integer
arithmetic but does not guarantee unit float spacing. This API makes no
claim of full int32 terrain precision. Drainage still uses the internal
center evaluator directly.

The analyzer test uses friend access to call the real uniform field and
height stages, stopping before thermal erosion and channel carving. On
MSVC Release, 5×5, 32×18 and 47×29 grids agreed exactly with scalar height
and maximum four-neighbor rise on all interior samples. The 60 grids span
1337, 42, 202607 and -54321, crossing coasts, negative chunk seams, real
province transitions and the rotated site stencil. No numerical tolerance
or runtime grid allocation was added to the generator. Boundary checks
compare steps with both flanks, allowing steep continuous slopes. The
profile tests cover 6,561 input tuples and allow six float epsilons for
summing six weights. The v5 and geography reference hashes are unchanged.

## Matched windows

MSVC x64 Release. Values below are medians of eight per-window statistics
for 1337, 42, 4217, 863251, 9001 and held-out 202607, 733199, -54321.
All grids contain 256×256 columns centered at (-2048, -1536), except the
separate summit pair. Each cell reads v3 → generator 5.

| Measure | Regional stride 8 | Local stride 1 | Summit stride 1 |
|---|---:|---:|---:|
| Local relief p95 | 115.5 → 105.5 | 28.5 → 13 | 31 → 61 |
| Largest secondary summit prominence | 112 → 92 | 12 → 10.5 | 48 → 27 |
| Longest high-ground span | 188 → 368 | 0 → 0 | 0 → 255 |
| Slope p95 | 1.75 → 0.875 | 1.5 → 1 | 1 → 2 |
| Valley depth p95 | 12.5 → 7 | 1.5 → 1 | 1 → 2 |
| Slope >2 (%) | 3.218 → 0.465 | 1.244 → 1.852 | 1.912 → 2.934 |
| Maximum height | 209.5 → 199 | 121 → 90.5 | 128 → 200 |

[Measurement script](../tests/worldgen_relief.py) uses canonical post-channel
heights including submerged terrain. Relief is the range per non-overlapping
32×32 tile. A descending four-neighbor flood measures the drop from each
secondary summit at the saddle where its component merges into one
with an equal or higher summit. Equal peaks separated by a saddle count
one drop. The existing flood retains the current root on ties, activating
equal cells in row-major order and checking west, east, north, south.
A connected flat top contributes only zero drops. The last summit has no
observed parent. Boundary peaks are included, so a higher summit or a
connecting saddle outside the crop can change the measured prominence. Ridge continuity uses the
largest X or Z span of a four-connected component at Y≥130, above ordinary
plateaus. This proxy includes broad summits and clips at window edges.
Slope uses the larger absolute east/south difference divided by stride.
Valley depth is the positive rise to the lower of two opposite rims eight
samples away, taking the stronger cardinal axis. Percentiles use nearest
rank. Stride 8 misses narrow channels and measures 64-block valley flanks.

High-ground span grew on seven regional seeds (1337 from 176 to 776,
202607 from 184 to 776) and fell on -54321 from 160 to 136. Lower secondary
prominence and shallower typical valleys accompany the broader shoulders.
The local median share of jumps over two blocks **increased** by 0.608
percentage points even as p95 fell. Steep banks and individual cliffs still
need traversal review in E and J. These windows measure combined changes
since v3 and cannot isolate B from C.

### Isolating Phase C

Here v4 means generator 4 (802d8b5), after Phase B. Each triple reads
**v3 / v4 / v5**. All three builds use the above windows and unchanged
flood convention. The middle values come from 17 new CPU Release exports.

| Measure | Regional stride 8 | Local stride 1 | Summit stride 1 |
|---|---:|---:|---:|
| Local relief p95 | 115.5 / 112 / 105.5 | 28.5 / 17 / 13 | 31 / 68 / 61 |
| Secondary prominence | 112 / 119.5 / 92 | 12 / 18 / 10.5 | 48 / 73 / 27 |
| Connected span | 188 / 208 / 368 | 0 / 0 / 0 | 0 / 82 / 255 |
| Slope p95 | 1.75 / 1.4375 / 0.875 | 1.5 / 1 / 1 | 1 / 3 / 2 |
| Valley depth p95 | 12.5 / 12 / 7 | 1.5 / 1.5 / 1 | 1 / 2 / 2 |
| Slope >2 (%) | 3.218 / 2.3485 / 0.465 | 1.244 / 1.666 / 1.852 | 1.912 / 5.146 / 2.934 |
| Maximum height | 209.5 / 211.5 / 199 | 121 / 104 / 90.5 | 128 / 206 / 200 |

Phase C alone added 160 blocks to median regional span. Six seeds gained
span, while 42 fell from 216 to 200 and -54321 from 168 to 136. Regional
valleys lost five blocks of p95 depth and secondary prominence fell 27.5.
Dense local steep steps rose by 0.186 percentage points despite a decline
in the targeted summit window. That window was selected for its v5 crest
and is not an unbiased regional sample.

## Camera guide

Suggested aerial eye positions (X,Y,Z), looking down toward the given X,Z.
Heights are sampled west to east. These are inspection targets.

| Seed | Eye | Target | What to look for |
|---|---|---|---|
| 1337 | -2184,218,-1560 | -2312,-1688 | Crest at 200, steep southeast face |
| 733199 | -2912,185,-1440 | -2912,-1600 | Broad pass, 167 → 116 → 157 across 192 blocks |
| 4217 | -2624,110,-1700 | -2624,-1792 | Rolling ground, 66–75 across 192 blocks |
| 1337 | -3250,152,2440 | -3072,2336 | Plateau rising from 66 to a 117–119 bench |
| 1337 | -2752,145,-1010 | -2752,-1120 | Canyon, 121 → 79 → 116 across 64 blocks |
| 1337 | 1776,150,2880 | 1888,2880 | Escarpment rising 41 in 32 blocks |
| 733199 | -1912,143,-2208 | -1912,-2352 | Basin, 99 → 72 → 119 across 192 blocks |

## Reproduction

Run once per Release binary, with separate output roots for cc07276, 802d8b5 and
this revision. Build each with `cmake --build <build-dir> --config Release --target test_terrain` and use the current Python script on all exports. For plateau and escarpment probes use center 0 0 and stride 32.

```powershell
$exe = "build/tests/Release/test_terrain.exe"
$root = "build/relief5"
foreach ($s in 1337,42,4217,863251,9001,202607,733199,-54321) {
    foreach ($step in 1,8) {
        & $exe --analyze --seed $s --center -2048 -1536 --size 256 --step $step --csv --out-dir "$root/$s-$step"
    }
}
& $exe --analyze --seed 1337 --center -2312 -1688 --size 256 --step 1 --csv --out-dir "$root/summit"
python tests/worldgen_relief.py (Get-ChildItem $root -Recurse -Filter samples.csv).FullName
foreach ($s in 1337,42,863251) {
    & $exe --analyze-perf --seed $s --out-json "$root/perf$s.json"
}
```

## Regression evidence

Six of eight Phase B chunk hashes and six drainage hashes changed. The
submerged river-steps and coast-highland anchors retained both. All eight
sample hashes changed because profile weights are part of the digest.
All eight geography hashes remained identical. Four former connectivity
anchors now carry flow 1, which permits dry headwaters. The new pairs
exercise a mouth and an inland reach on each seed with flow ≥3 and the
original bounded downhill search. The steep divide test checks both shells
across X=-2304 at Z=-1637 (172 → 167), query parity and regeneration.

The dry-spawn test at (8,8) moves from seed 1337 (height 58, water level
64) to 42 (height 77, dry). It retains the flooded-column, lava, voluntary
restore and ocean fallback checks. The persistence test now verifies
refusal and unchanged identity for both v3 and v4.

## Release performance

Windows x64, CPU-only Release, [Phase A protocol](benchmarks/issue-339-worldgen-v3-baseline.md).
100 micro chunks, 500 point queries, 256 streaming chunks per pass and
20 maps per case. Triples show p50 / p95 / p99. Map p99 is the sample
maximum at this N. Point times are µs, everything else is ms.

| Case | 1337 | 42 | 863251 |
|---|---:|---:|---:|
| chunk cold | 1.49 / 1.98 / 2.33 | 1.65 / 2.18 / 2.52 | 1.34 / 1.84 / 2.02 |
| chunk warm | 1.44 / 1.98 / 2.23 | 1.56 / 2.11 / 2.42 | 1.27 / 1.83 / 2.09 |
| point getBiomeAt cold | 48.00 / 61.90 / 68.80 | 49.00 / 74.70 / 147.50 | 47.10 / 66.70 / 74.80 |
| point getBiomeAt warm | 4.20 / 5.20 / 6.20 | 4.30 / 5.80 / 6.50 | 4.10 / 5.60 / 6.80 |
| point getTerrainSample cold | 47.40 / 63.20 / 74.30 | 47.60 / 75.50 / 142.70 | 47.10 / 65.30 / 72.10 |
| point getTerrainSample warm | 4.20 / 5.20 / 6.90 | 4.10 / 5.50 / 24.00 | 4.10 / 5.10 / 6.60 |
| adjacent pass1 | 1.21 / 1.72 / 1.86 | 1.52 / 1.91 / 2.17 | 1.03 / 1.47 / 1.60 |
| adjacent pass2 | 1.24 / 1.62 / 1.82 | 1.52 / 1.92 / 2.26 | 1.03 / 1.40 / 1.52 |
| dispersed pass1 | 1.57 / 2.30 / 2.59 | 1.58 / 2.07 / 2.38 | 1.53 / 2.32 / 2.79 |
| dispersed pass2 | 1.56 / 2.00 / 2.24 | 1.53 / 2.25 / 2.75 | 1.50 / 2.21 / 2.55 |
| dense cold | 10.59 / 13.60 / 14.09 | 11.28 / 11.69 / 11.94 | 10.36 / 11.58 / 13.26 |
| dense warm | 10.51 / 11.50 / 12.21 | 11.24 / 12.47 / 12.94 | 10.29 / 13.84 / 14.21 |
| tiled cold | 854.24 / 923.84 / 926.55 | 1005.65 / 1033.46 / 1034.68 | 858.99 / 945.26 / 950.90 |
| tiled warm | 939.85 / 974.19 / 979.34 | 896.20 / 969.56 / 975.42 | 946.74 / 972.53 / 972.60 |

Zero failed calls and zero fallback pixels. Worker caches remain 53,512 B,
dense scratch 10,650,240 B and tiled scratch 696,960 B. Peak process
working set across the three runs was 15.95 MiB.

The first runs overlapped builds and terrain tests. On 1337 dispersed p95/p99
hit 3.34/4.34 ms and cold tiled p95 hit 1,285 ms. On 42 the latter reached
1,320 ms. Those exceeded the 3.10/3.75 ms and 1,250 ms hard caps. The table
uses sequential runs without competing builds or test suites. The 950 ms
tiled soft target remains sensitive to region and host load. Reusing the
two scratch arrays and reducing the old warped four-octave ridged graph
to one signed octave keeps the grid cost bounded. Map scheduling,
cancellation and tile sizes are unchanged.

The isolated runs passed the CPU hard limits. A separate summit audit
(`--seed 1337 --center -2312 -1688 --size 256 --step 1 --chunks 16 --chunk-stride 1`)
generated 256 adjacent chunks in 587.51 ms including voxel inspection.
The dense map found a nine-block step at (-2189,-1815). Across 1,024
sampled columns, mean absolute difference between chunk surface and
post-channel 2D height was 1.371 blocks, maximum 24. This compares
different stages, including 3D perturbation. Shell checks compare like
stages directly.

The CPU-only Release TerrainGeneration suite passed. The graphical Release
build also completed. WorldgenAnalyzer, WorldgenComparator, WorldgenGeography,
WorldgenRelief, BiomeMapGeneration, CoreIncludeGuard, WorldPersistence,
WorldCheckpoint, WireProtocol, GameSimulation and the four headless tests
exercise the integration boundary. No visual references were regenerated.

### Vulkan streaming

Ran `ft_vox --seed <seed> --benchmark 15` on an RTX 4070 Ti, Vulkan 1.4.357,
1920×1080, 512-block view, 16 workers, bundled pack, validation off,
IMMEDIATE presentation and two seconds of warmup. All times in ms.

| Seed | Terrain avg | Mesh avg | Frame p95 / p99 | GPU avg / p95 | Frames >33.3 ms |
|---|---:|---:|---:|---:|---:|
| 1337 | 1.53 | 2.24 | 2.91 / 3.35 | 1.03 / 1.42 | 0 |
| 42 | 2.42 | 3.23 | 4.07 / 4.89 | 1.47 / 1.92 | 0 |
| 863251 | 1.60 | 2.49 | 2.67 / 3.16 | 0.91 / 1.19 | 0 |

### Resource caps and first playable frame

| Seed | Arena peak (bytes) | Staging failures | Pool rejections | First playable (ms) | Indirect commands |
|---|---:|---:|---:|---:|---:|
| 1337 | 142,036,216 | 0 | 0 | 1,334.207 | 355 |
| 42 | 247,503,712 | 0 | 0 | 1,024.722 | 592 |
| 863251 | 119,389,000 | 0 | 0 | 781.697 | 268 |

The original Phase C flight reports supply `arena.highWaterBytes.peak`,
`staging.failures.total` and `pool.rejected.total`. Even the largest arena
was below both 300 MB soft and 400 MB hard limits. Both zero limits held.
Worst terrain/mesh worker means were 2.42/3.23 ms (caps 3.75/6.20),
frame p95/p99 4.07/4.89 ms (9/15), GPU mean/p95 1.47/1.92 ms (1.85/2.75).
No flight exceeded two frames over 33.3 ms. The review change only guards
the public structural query. The timed streaming and CPU generation paths
are unchanged, so their recorded measurements above are reused.

The last two columns come from separate local Release launches with
`ft_vox --seed <seed>`, one fresh process per seed in table order, without
benchmark mode. A temporary steady-clock probe started on entry to `main`
and stopped after the first successful `submitAndPresent` with an active
solo simulation, neither pause flag set and a positive renderer indirect
command count. By then spawn initialization and the input step had run.
This includes resource, Vulkan and terrain startup, excludes OS process
creation and measures presentation submission, not monitor scanout or
human input latency. No warmup was subtracted. Filesystem and driver
caches were not flushed. Phase A specifies no time cap. The probe was
removed after measurement.

The final in-engine visual review and golden refresh remain with #348.
