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
* Each 16-block source cell (`ORE_SOURCE_CELL_SIZE = 16`, `ORE_SOURCE_CELL_SHIFT = 7`)
  is offset seven blocks on both axes. Replay walks in ore, source Z, source X,
  candidate order. Compile-time `static_assert` and Release-mode `validateOreDefs`
  enforce `ore.clusterSize > 0` and `ore.clusterSize - 1 <= EXT_CORE_OFFSET - 2`
  (`16 <= 18` for the 20-block halo minus the 2-block outer non-canonical
  thermal-erosion margin). Manhattan rejection precedes biome reads inside the
  canonical `[2, EXT_SIZE - 3]` band. Each walk advances through world
  coordinates even when outside the target or in unsuitable rock, breaking early
  once remaining steps cannot reach `[0, CHUNK_SIZE - 1]^2`. Only valid core
  hosts change; the shell keeps the existing core-only write exception.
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

## Traversability validation (P2-02)

Spatial 6-connected clearance inflates connectivity through vertical shafts,
steep ledges and fluid gaps. Both `tests/test_terrain.cpp` and
`tests/underground.py` therefore evaluate a complementary player traversal model
derived from `physics::Body` (`0.6 × 1.8 × 0.6`) and `PlayerController`
(`jumpSpeed = 8.5`, `gravity = 24.0` => `1.505` block jump apex):

* **Walkable stance:** dry `AIR` at `(y, y + 1)` above solid non-fluid support at `y - 1` (`WATER`/`LAVA` excluded for dry routes).
* **Round-trip graph:** 4-neighbor cardinal horizontal moves with `|dy| <= 1` and dry `AIR` headroom at `y + 2` for 1-block climb-ups.
* **Directed descent graph (entrances -> deep `Y <= 24`):** starts from dry sky-open walkable positions at `Y >= 46` and allows `dy in [-3, +1]` with clear air along 1–3 block drops.
* **Vertical reach (P3-01):** the accessibility band is no longer capped at `Y = 96`. `entrance_y_max=None` derives it from the exported volume (highest occupied sample plus two rows, clamped to the volume), so natural openings above `Y96` count while empty sky is still never scanned. An explicit value remains available for fixed-band diagnostics.
* **Model approximations:** operates on integer voxel centers (no sub-block AABB edge-standing or diagonal corner-cutting), omits sprint-jumping horizontal gaps, and excludes digging/block placement.

Twelve synthetic fixtures pass in Python (`tests/underground.py --self-test`):
flat gallery, 1-block stepped gallery, vertical shaft, 1-block crawlspace,
lava-interrupted passage, solid-wall separation, entrance above `Y96` with a
descending staircase (and the same volume rejected under an explicit `Y96`
band), 3-block drop that is downhill-only, continuous 1-block staircase below
`Y96`, 40-block well without ledges, descent interrupted by a wall, and a lava
column cutting the only step down. The first six are also pinned in C++
(`testWalkabilityFixtures`, 6/6). On seed 1337, `testUndergroundNetwork` also
verifies a continuous round-trip walkable corridor spanning >100 blocks across
28 chunks (`cx in [-96..-32)`, `cz in [-80..32)`) while confirming mid-air shaft
voxels are non-walkable.

| Median across 18 windows (`Y = 12..46`) | v10 | v11 |
|---|---:|---:|
| Walkable positions | 20,256 | **24,069.5** |
| Walkable round-trip components (`\|dy\| <= 1`) | 2,151 | **2,093** |
| Largest walkable component | 1,028.5 | **2,209** |
| Share of walkable positions in largest | 6.4% | **14.1%** |
| Largest walkable horizontal span (blocks) | 69.1 | **149.4** (max **228.9**) |
| Deep walkable (`Y <= 24`) reachable from entrances (`dy in [-3, +1]`) | 0 (8/18 windows, max 1,162) | **617.5** (10/18 windows, max **6,582**) |
| Deep walkable reachable round-trip (`\|dy\| <= 1`) | 0 (max 401) | **0** (max **779**) |
| Spatial vs walkable share gap (`spatial - walkable`) | 47.5 pp | **73.3 pp** |

The two deep rows were recomputed after P3-01: the previous table used a fixed
`entrance_y_max = 96`, which discarded every natural opening above `Y96`. Void,
stance, component, largest-share and span medians are unchanged, and so are the
`593 -> 614` sky-column counts reported above. Only the entrance-driven rows
move, for v10 and v11 alike, so the comparison stays like-for-like.

## Large-scale structure and regional diversity (P2-03)

To evaluate periodicity beyond two 96-block periods, `--underground-large`
streams 1024×1024 windows (~10.7 periods of the 96-block grid) at `Y = 20, 28, 36, 48`
plus a `Z = 0` vertical cross-section (`Y = 0..79`), and `--underground-provinces`
captures 15 cover-controlled dry-land 192×192 windows (centered on a >80 %
province-weight site whose four corners clear `minH` for the first `minH` in
`66/62/56`, 3 seeds × 5 provinces = 2,160 chunks).

Every regional metric shares one domain: `height >= 66` **and** dominant rock
equal to the province under test, so no value can borrow a neighbouring
province's columns or an under-covered column. A window needs at least `500`
such columns; below that it is reported as insufficient and left out of the
aggregates instead of relaxing the geological filter. All 15 windows qualify
(34,367–36,864 columns each, 543,494 in total). Masked columns act as walls
for the topology metrics, so a room straddling a province boundary yields one
core and one component per side, and `Drops >= 4 %` also requires the
dropped-into column to stay in the domain.

| Seed 1337 (1024×1024, coastal) | Seed 42 (1024×1024, continental) |
|---|---|
| ![Large atlas 1337](images/worldgen-v4-underground/atlas-large_0.png) | ![Large atlas 42](images/worldgen-v4-underground/atlas-large_1.png) |

* **Periodicity and isotropy (1024×1024, `height >= 66`):** `void_band` 2D autocorrelation at lag `96` is `-0.0275` (X) / `-0.0023` (Z) on seed `1337` and `-0.0141` (X) / `+0.0562` (Z) on seed `42`; `Y = 28` dry-air adjacency isotropy `Diag / (H + V)` is `0.961` (`1337`) and `0.960` (`42`).
* **Regional metrics (regional domain, 2,160 dry-land chunks across seeds `1337`, `42`, `863251`; `Win` = windows kept of 3):**

| Province | Win | Cols | Void % | Width p50 / p90 | Clear H p50 / p90 / max | Chambers 9³ / 7³ | Spatial share | Walkable pos / comps / largest | Walk share / span | Lakes / 256 cols | Shafts >= 10 % | Drops >= 4 % |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| Sedimentary | 3/3 | 107,859 | 22.46% | 5.09 / 28.82 | 4.0 / 14.3 / 49 | 11.3 / 44.7 | 0.871 | 24,076 / 2,071 / 4,003 | 0.165 / 207.5 | 59.1 | 20.72% | 12.58% |
| Granitic | 3/3 | 109,991 | 18.95% | 4.55 / 18.28 | 4.0 / 12.7 / 49 | 16.0 / 33.0 | 0.916 | 22,470 / 2,159 / 2,773 | 0.118 / 136.8 | 56.6 | 15.27% | 12.79% |
| Metamorphic | 3/3 | 110,414 | 21.14% | 4.67 / 18.12 | 4.0 / 13.3 / 49 | 16.7 / 46.0 | 0.952 | 24,835 / 2,021 / 2,644 | 0.106 / 158.8 | 64.5 | 19.08% | 12.31% |
| Volcanic | 3/3 | 108,019 | 19.61% | 3.61 / 14.49 | 4.3 / 13.3 / 49 | 11.0 / 44.3 | 0.921 | 25,233 / 2,214 / 3,397 | 0.130 / 154.7 | 55.1 | 19.78% | 13.54% |
| Karst | 3/3 | 107,211 | 26.96% | 5.57 / 24.47 | 4.7 / 16.0 / 49 | 12.0 / 42.0 | 0.972 | 25,794 / 2,193 / 5,657 | 0.220 / 185.9 | 76.3 | 23.46% | 13.60% |

* **Window-wide connectivity, kept separate (no column mask, so paths may cross neighbouring provinces or under-covered columns; not a regional metric):**

| Province | Win | Walkable pos | Comps | Largest | Walk share | Span |
|---|---:|---:|---:|---:|---:|---:|
| Sedimentary | 3/3 | 24,771 | 2,108 | 4,890 | 0.195 | 219.8 |
| Granitic | 3/3 | 22,561 | 2,163 | 2,798 | 0.119 | 138.0 |
| Metamorphic | 3/3 | 24,882 | 2,018 | 2,677 | 0.107 | 162.6 |
| Volcanic | 3/3 | 25,848 | 2,259 | 3,429 | 0.128 | 155.3 |
| Karst | 3/3 | 26,656 | 2,224 | 6,164 | 0.233 | 192.1 |

* **Topological evaluation (regional domain):** the differentiation survives the corrected domain. Karst keeps the highest void (`26.96 %`), the widest passages (`5.57 / 24.47`), the deepest clearance (`16.0` p90), the highest lake density (`76.3` per 256 columns), the largest shaft share (`23.46 %`) and the largest regional spatial share (`0.972`). Granitic keeps the lowest void (`18.95 %`), the smallest walkable span (`136.8`) and the fewest `7³` cores (`33.0`). Volcanic keeps the narrowest median rifts (`3.61`) with the highest drop rate (`13.54 %`) and, once neighbouring columns are excluded, the fewest `9³` cores (`11.0`). Metamorphic leads both core counts (`16.7` / `46.0`).
* **What the domain correction changed:** every non-topological column (void, width, clearance, lakes, shafts) is unchanged, because those metrics were already masked; the window-wide table reproduces the previous walk columns exactly, which isolates the mask as the only difference. On the regional domain each province loses walkable positions and largest-component size (Sedimentary `4,890 → 4,003`, Karst `6,164 → 5,657`), components move by a handful of units in either direction (a seam splits a component, while components living entirely outside the domain disappear), and the largest share drops wherever the province is narrowest in the sample (Sedimentary `0.195 → 0.165` walk and `0.949 → 0.871` spatial). Volcanic is the single share that rises (`0.128 → 0.130`) because its masked denominator shrinks slightly faster than its largest component. Chamber cores shift for the expected masking reason (a province boundary becomes a wall): Sedimentary `10.0 → 11.3` (`9³`), Volcanic `13.3 → 11.0`, Karst `11.0 → 12.0`, Metamorphic `17.0 → 16.7`; the `7³` counts move by at most `4.7` (Karst `46.0 → 42.0`).
* **Periodicity:** because lag-96 periodicity is low (`<= 0.056`) and orientation isotropy is `0.960`, no algorithmic rewrite is applied in v11, preserving the verified views and fingerprints. A subtle visual residual—rectilinear gallery spokes and 4-way junction nodes visible in the 1024×1024 void-density heatmap (`atlas-large_1.png`)—remains documented as a candidate for Phase J (#348) calibration if stronger meandering or edge-pruning is desired.

## Reproduction

Run the following with Release binaries on PATH. Use the same `--underground`
exporter on the v10 parent (`46280d1`) to produce the `a`-prefixed files. The
optional report uses NumPy, SciPy and Pillow. No Python dependencies enter the engine.

~~~powershell
foreach ($seed in 1337,42,863251) {
  test_terrain --underground $seed build/b$seed.bin
}
test_terrain --underground-large 1337 build/large1337.bin 1024
test_terrain --underground-large 42 build/large42.bin 1024
test_terrain --underground-provinces build/provinces_dry.bin
python tests/underground.py --self-test --before build/a1337.bin build/a42.bin build/a863251.bin --after build/b1337.bin build/b42.bin build/b863251.bin --large build/large1337.bin build/large42.bin --large-out docs/images/worldgen-v4-underground/atlas-large --provinces build/provinces_dry.bin
ft_vox_visual_tests --worldgen-underground --out build/views347
test_terrain --analyze-perf --map-iters 3
ft_vox --seed 1337 --benchmark 30
~~~

## Execution and performance

Release builds of the game, headless runner, visual harness and targeted tests
succeeded. `CoreIncludeGuard`, `TerrainGeneration` (including the new ore-reach,
trilinear, 96-cell boundary, and walkability fixture tests), `WorldgenAnalyzer`,
`WorldPersistence`, `WorldSave`, `HeadlessSmoke`, `HeadlessRunner`,
`HeadlessMultiplayer` and `HeadlessDeps` all passed (`9/9`). All eight v11
Release chunk fingerprints and all six Vulkan underground renders (`0` max pixel
difference) remained unchanged after P2-01 optimizations; sample, drainage,
geography and geology pins stayed fixed.

### Diagnostics-only pass (P3-01, P2-01, P3-02)

This pass touched `tests/underground.py`, `tests/test_terrain.cpp` and this file
only: no generator, engine, material, save or wire code changed, so
`kGeneratorVersion` stays `11` and the performance results below still apply.
MSVC x64 Release, run on the same machine and exports as the table above:

* `TerrainGeneration` (full `tests/test_terrain.exe`) passed, `2m29s`, i.e. within
  `0.5 s` of the previous binary. `ctest -C Release -j4` also passed
  `WorldgenAnalyzer`, `WorldgenComparator`, `WorldgenGeography`,
  `WorldgenRelief`, `CoreIncludeGuard`, `WorldPersistence` and
  `BiomeMapGeneration` (`7/7`). `WorldgenAnalyzer` is the test that pins all
  eight v11 chunk fingerprints plus the `TerrainSample`, drainage, geography and
  geology pins, so the unchanged fingerprints are verified, not assumed.
* `python tests/underground.py --self-test` passed `12/12` walkability fixtures and
  `4/4` regional-mask fixtures.
* `python tests/underground.py --provinces build/provinces_dry.bin` regenerated the
  regional table from the existing binary export (`10 s`);
  `--before/--after` regenerated the global table from `build/a*.bin` and
  `build/b*.bin`.

### Ore vein overlap diagnostics (P3-02)

`testMultiChunkOreVeins` no longer selects an overlap because the generated
material already matches the expected ore. Owner lists are deduplicated per
candidate (a random walk revisiting a voxel used to look like a second claimant),
placement is evaluated on the walk prefix the generator really executes in each
chunk, and the canonical order is ore catalog order then source `Z`, source `X`
and candidate index. Two checks now run on that basis:

* An exact replay over a structurally complete `96×96` region (every source cell
  that can reach it lies inside the enumerated `10×10` cell window): `17,574`
  claimed voxels must not keep their ore host, and may only hold the winning
  candidate's ore. Nothing is skipped because the chunk already agrees, so a
  missing write or a lower-priority winner fails.
* Two located fixtures (same ore and cross ore) chosen from geometry plus the
  neutral question "did any candidate write here", never from which candidate
  won. They assert distinct candidates, the shared voxel staying on the earlier
  catalog ore, the loser never rewriting it, and the loser still placing the
  steps no earlier candidate claims. The fixture ore types are asserted to be
  distinguishable so the material names the winner unambiguously.

Temporarily reversing the canonical ore order in the expectation turned the run
red with `20` failed checks (for example `found Coal Ore for Iron Ore` at a shared
voxel), which is the regression this finding asked to catch.

### CPU optimization before/after (P2-01)

P2-01 unified carving across core, shell, and lake-floor search through
`resolveColumnVoxel` and `shouldCarveUnderground` with lazy coarse-field and
`undergroundAt` reconstruction, deferred `sampleGeologyUnderground` / `bedSeal`
past cheap rejections in `prepareCaveLakes`, hoisted `ColumnVoxelContext`
invariants out of `getVoxelTypeAt`, used `sampleGeologyTraits` (skipping the 6
surface patch/fold fields) in the ore pass, and pruned ore source cells and
walks early once remaining steps cannot reach `[0, CHUNK_SIZE - 1]^2`.

Seed 1337 isolated paired runs (`--analyze-perf --map-iters 3`, p50 / p95 / p99 in ms except where marked):

| Case | v10 | v11 initial | v11 corrected |
|---|---:|---:|---:|
| `micro_chunk_cold` | 1.775 / 2.827 / 3.217 | 2.017 / 2.783 / 3.794 | **1.581 / 2.111 / 2.305** |
| `micro_chunk_warm` | 1.745 / 2.737 / 3.070 | 1.909 / 2.645 / 3.124 | **1.508 / 2.005 / 2.241** |
| `stream_chunk_adjacent_pass1` | 1.538 / 2.297 / 2.390 | 1.765 / 2.313 / 2.418 | **1.407 / 1.511 / 1.649** |
| `stream_chunk_adjacent_pass2` | 1.533 / 2.411 / 2.519 | 1.758 / 2.479 / 2.578 | **1.416 / 1.624 / 1.913** |
| `stream_chunk_dispersed_pass1` | 1.922 / 2.880 / 3.298 | 2.087 / 2.639 / 2.967 | **1.735 / 2.212 / 2.490** |
| `stream_chunk_dispersed_pass2` | 1.850 / 2.610 / 3.051 | 2.090 / 2.621 / 2.930 | **1.705 / 2.162 / 2.446** |
| `micro_point_getBiomeAt_cold` µs | 34.4 / 57.1 / 93.2 | 31.6 / 50.0 / 72.0 | **30.9 / 48.2 / 63.5** |
| `micro_point_getBiomeAt_warm` µs | 5.5 / 6.5 / 7.7 | 4.4 / 5.8 / 6.6 | **4.4 / 5.4 / 6.1** |

Sequential isolated 3-seed runs (`--analyze-perf --map-iters 1`):

| Seed | Initial v11 Cold / warm p50 | Corrected v11 Cold / warm p50 | Corrected Dispersed empty p95 / p99 | Corrected Reused p95 / p99 |
|---|---|---|---|---|
| 1337 | 2.017 / 1.909 | **1.621 / 1.578** | 2.501 / 2.740 | 2.330 / 3.079 |
| 42 | 2.235 / 2.157 | **1.923 / 1.801** | 2.244 / 2.417 | 2.319 / 2.716 |
| 863251 | 1.775 / 1.725 | **1.522 / 1.446** | 2.246 / 2.651 | 2.269 / 2.815 |
| **3-seed median** | 2.017 / 1.909 | **1.621 / 1.578** | **2.246 / 2.651** | **2.319 / 2.815** |

The [Phase A](benchmarks/issue-339-worldgen-v3-baseline.md) cross-seed medians
(`1.621 / 1.578 ms` cold/warm p50, `2.246–2.319 / 2.651–2.815 ms` dispersed
p95/p99) satisfy **both** the soft budgets (`1.85 / 1.75` and `2.50 / 3.00 ms`)
and the hard caps (`2.25 / 2.10` and `3.10 / 3.75 ms`). Seed `42` alone is now
well inside the `2.25 / 2.10 ms` hard caps (`1.923 / 1.801 ms`), with its
residual `+0.073 / +0.051 ms` above the cross-seed soft target driven by denser
Phase G forest vegetation (`0.263 ms/chunk` vs `0.088 ms` on `1337`) and higher
surface elevation (`base3DNoiseMs = 0.190 ms` vs `0.140 ms` on `1337`).

Profiling `12×12` chunks at seed `1337` (`test_terrain --profile 12 1337`) shows
`1.736 → 1.428 ms/chunk` (`-17.8%`), including `aquifer+lakes 0.073 → 0.051`,
`voxel fill 0.590 → 0.382`, `ores 0.056 → 0.037`, and `border 0.227 → 0.171`;
`32×32` shows `1.687 → 1.438 ms/chunk` (`-14.8%`). Fixed TLS remains `1,157,624`
bytes, worker caches `78,604` bytes, and process working set `16.08–16.18 MiB`.

A 30-second seed `1337` flight (`ft_vox --seed 1337 --benchmark 30`) on RTX 4070 Ti,
1080p, distance 512, recorded `17,031` frames (568.6 avg FPS). Frame p50/p95/p99
was `1.282 / 3.558 / 3.999 ms` with zero frames over `16.7 ms` or `33.3 ms`.
GPU mean/p95/p99 was `1.318 / 1.810 / 2.019 ms`, mean `TerrainGen` worker job
`1.582 ms` (`n=19,300`, down from `1.797 ms`), mean `MeshBuild` job `1.963 ms`
(`n=17,246`), `arena.highWaterBytes` `321.48 MB`, `0` staging failures and `0`
pool rejections. First-playable startup timing and non-Windows runs were not
instrumented here.
