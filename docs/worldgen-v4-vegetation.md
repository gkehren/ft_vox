# Forest stands, species diversity and natural vegetation (#345)

Phase G of #338 changes unmodified vegetation voxels (forest stand structure,
tree silhouettes, deterministic spacing, shallow-water mangrove roots and
understory composition). **Start a new world.** Generator version `9` rejects
earlier saves, checkpoints and mismatched peers under the existing
[compatibility ADR](adr/worldgen-v4-compatibility.md). No block catalog entries
(`COUNT == 107`), item definitions, wire layouts, chunk dimensions or save
encodings change. All 2D `TerrainSample`, `DrainageNode`, `GeographySample` and
`GeologySample` outputs remain bit-for-bit identical to v8.

## Shared feature placement contract (Phase G + Phase H)

[`src/Chunk/Vegetation.hpp`](../src/Chunk/Vegetation.hpp) defines the CPU-only,
render-free feature placement contract shared with Phase H (#346):

- **`worldgen::PlacementScope`:** distinguishes `ChunkHalo` features (whose
  horizontal reach fits inside `maxFeatureRadius == 8` and `EXT_SIZE == 56`)
  from `RegionalVolume` reserved for Phase H rare large landmarks so rare large
  formations never inflate the per-chunk generation halo.
- **`worldgen::CompetitionMode`:** explicitly partitions the 27 declared
  families between `MaternTypeII` (21 tree/vertical families participating in
  1-hop Matérn Type II spacing with `minSpacing` in `2..7`) and
  `LocalGroundPass` (6 ground features — `IceSpike`, `CoralCluster`, `Boulder`,
  `FallenLog`, `Bush`, `Cactus` — declaring `minSpacing == 0` and evaluated
  after trees using deterministic local support & voxel checks).
- **`worldgen::FeatureSpec` & `kFeatureSpecs`:** declares exact anchor-relative
  asymmetric horizontal bounds (`minX..maxX`, `minZ..maxZ`), vertical reach
  (`minY..maxY`, including negative seated-slope/buttress/root depths and tall
  verticals such as `IceSpike` `+25`, `Redwood` `+27`, `MatureJungle` `+31` and
  `MatureRedwood` `+38`), `maxSlope`, `minSpacing`, `priorityTier`,
  `SupportPolicy`, `PlacementScope`, and `CompetitionMode` (`Boulder` uses
  `SupportPolicy::RockyGround`, `IceSpike` uses `SupportPolicy::GlacialIce`,
  `CoralCluster` uses `SupportPolicy::SubmergedBed` with `maxSlope`).
  Shared geometry/support helpers (`treeUsesTwoByTwoTrunk` for 1×1 vs 2×2
  `DarkOak`, `planMangroveRoots` for cardinal/diagonal stilt reach and
  intermediate-shoulder obstacle checks) keep pre-competition validation and
  voxel placement strictly synchronized. Compile-time `static_assert`s enforce
  every `ChunkHalo` family fits within `maxFeatureRadius` (`8`) and
  `kMaxCompetitionRadius` (`7`), and
  `testForestCompositionAndVegetationContract()` verifies unclipped bounds
  across shifted anchors (`(8,8)`, `(6,6)`, `(10,10)`) and flat, asymmetric
  sloped, rocky, glacial, and submerged `SupportGrid5x5` profiles.
- **`worldgen::SupportGrid5x5` & `SupportCell`:** physical 5×5 support
  descriptor decoupled from `FeatureSpec::minY`. Stores true unclamped signed
  `deltaY = supportY - anchorY` (including positive rises), an explicit
  `kNoSupport` sentinel for cavities/missing columns, material compatibility
  flags per `SupportPolicy` (`DrySoil`, `OasisSand`, `ShallowWater`,
  `SubmergedBed`, `AridSand`, `GlacialIce`, `RockyGround`), submersion state, and
  active-river flags. Full trunk footprints (all 4 columns of 2×2 trunks or
  exact 1×1 footprint for 1×1 `DarkOak` variants, optional buttresses/prop roots
  checked for `compatibleWith(spec.support)`, center + ≥2 reachable cardinal
  stilt roots from `planMangroveRoots` for mangroves, peripheral columns for
  `Boulder`/`CoralCluster`/`IceSpike`, river-free envelope) are validated
  **before** candidates commit voxels or enter Matérn competition.
- **`worldgen::VoxelReplacePolicy` contract:** spatial clipping (`inChunkShellBounds` /
  `setVoxelSafe`) is kept distinct from semantic replacement (`canReplaceVoxel` /
  `setVoxelWithPolicy`). Leaves replace only `AIR` or compatible leaves; dry
  wood/roots replace only `AIR`, leaves, or non-solid low ground plants (aborting
  disconnected optional branches/roots on solid hits); `MangroveWood` roots may
  additionally replace non-river `WATER`/aquatic plants above verified bed seats;
  `MushroomCap` preserves trunks and solid terrain; `IceSpike` preserves trees
  and replaces only `AIR`/glacial ice; `BoulderTop`/`BoulderBase` embed into
  compatible natural rock/soil while preserving fluids, bedrock, logs,
  mangrove roots and leaves (natural rocky substrates like `STONE`/`GRANITE`
  are preserved at `k=0` via `isSolidBoulderFoundation` while supporting
  `BoulderTop` above); `Coral` replaces only `WATER`; low ground plants
  (`AirOnly`) never overwrite solids or fluids; `LocalGroundPass` runs after
  `MaternTypeII` trees so ground props never sever or overwrite trees.
- **Structural preflight (`HaloQueryFn`)** uses the exposed terrain band and
  immutable raw tree footprints. Essential trunks, stilt roots and mushroom
  stems are checked before mutation. A stopped limb keeps its connected prefix.
  Nominal heights follow the selected geometry even when a limb stops early.

## Multi-scale forest composition (WG-23)

`worldgen::sampleForestStand(worldX, worldZ, seed)` evaluates stateless,
translation-invariant rotated `C²` quintic value-noise fields (zero worker cache
bytes, double-precision rotated projection valid to ±8M, unaligned with chunks,
continents, drainage and geology):

- **`macroCanopy` (~224b, rotated 7/25, 24/25):** regional forest vigor so
  different regions of the same biome produce distinct forest character.
- **`standDensity` & `clearingFactor` (~68b meso + ~22b fine):** coherent groves
  and open forest clearings (~18–45 blocks across) where canopy density drops
  sharply and glade floor vegetation (short grass, wildflowers, edge shrubs)
  thrives.
- **`oldGrowthFactor`:** concentrates mature/ancient specimens, tall trees,
  fallen logs and fern understory into coherent old-growth pockets (~12–16%
  mature chance vs ~2.5% in ordinary forest, suppressed in clearings and forest
  edges).
- **`speciesMix` (~96b + ~32b):** creates oak-dominant vs birch-rich stands in
  `BIOME_FOREST`, dark-oak vs mixed conifer/birch stands in `BIOME_DARK_FOREST`
  / `BIOME_AUTUMN_FOREST`, and spruce companions in `BIOME_REDWOOD_FOREST`.
- **Ecological transition integration:** `worldgen::ecotone(...)` feathers
  forest edges into plains/meadows/savannas (tapering density, skewing age
  younger via `edgeTaper`, allowing pioneer edge trees across woodland margins),
  `spruceAffinity` blends boreal conifers smoothly before the snow line, and
  riparian bank proximity (`max(0, -river)`) enriches streamside ferns, shrubs
  and dryland riparian margins.

## Species silhouettes, 6-connectivity & age variation (WG-24)

[`src/Chunk/TerrainVegetation.cpp`](../src/Chunk/TerrainVegetation.cpp) provides
age-varied (`Young`, `Standard`, `Tall`) and species-specific `Mature`
silhouettes while preserving the recognizable catalog. All structural wood and
root voxels are **strictly 6-connected** (face-adjacent, verified by BFS across
every tree family in `test_terrain.cpp`):

- **Oak / MatureOak:** asymmetric lobed crowns; ancient oaks have 2×2 buttressed
  trunks and 4 angled 6-connected spreading limbs with multi-lobed domes.
- **Birch / MatureBirch:** slender 1×1 pale trunks even when mature, with high
  airy teardrop tiers and delicate 6-connected upper forks.
- **Spruce / MatureSpruce:** narrow alpine vs broader boreal cones; mature
  spruces taper from 2×2 base trunks to 1×1 spire leaders with continuous upper
  needles and irregular lower whorls.
- **Redwood / MatureRedwood:** clear lower bole, cathedral buttress base,
  high tiered upper-third crown reaching up to +38 blocks.
- **DarkOak / MatureDarkOak:** brooding wide flat-topped interlocking crowns
  with drooping outer fringes and gnarled root knees.
- **Cherry / MatureCherry:** leaning sculptural 1×1 trunks with wide flat
  blossom clouds and delicate hanging edge petals.
- **Acacia / MatureAcacia:** 6-connected leaning diagonal trunks and Y-forked
  multi-stemmed mature silhouettes with staggered flat umbrella discs.
- **Jungle / MatureJungle:** prop-rooted rainforest trunks and towering 2×2
  emergents rising above the main canopy.
- **Mangrove / MatureMangrove:** 6-connected arched stilt/prop roots descending
  continuously to the verified bed (omitting optional roots over cavities or
  excessive drops), plus sprawling wetland canopies.
- **Palm / Bamboo / GiantMushroom / IceSpike:** 6-connected curved palm trunks
  with cardinal+diagonal fronds, level-grounded secondary bamboo culms (reading
  true unclamped `SupportGrid5x5` `deltaY == -1` and compatible dry soil),
  domed red vs parasol brown giant mushrooms, and `GlacialIce`-checked ice
  spikes.

## Deterministic spacing, supports & shallow-water mangroves (WG-25, WG-26)

- **1-hop Matérn Type II thinning (`survivesMaternThinning`):** raw valid
  candidates are enumerated in `[-15, 30]` (12×12 = 144 fixed stack cells, zero
  heap allocation, zero halo inflation inside `EXT_SIZE == 56`). A candidate in
  the placement window `[-9, 24]` survives iff no higher-priority valid raw
  candidate exists within `pairMinSpacing(a, b) <= 7`. Zero transitive chains,
  zero chunk-border seams, permutation-invariant, guaranteed ecological spacing,
  and no 4×4 candidate-grid artifacts.
- **Shallow-water mangroves (WG-26):** `SupportPolicy::ShallowWater` allows
  mangroves to establish on dry wetland soils OR in non-river coastal/tidal
  shallows (`b.river <= 0`, `waterLevel == SEA_LEVEL`, depth `1..3` blocks over
  compatible mud/clay/sand/gravel/dirt/moss beds with verified cardinal root
  support). Trunks start at `waterLevel + 1` while `MANGROVE_ROOTS` descend
  through `WATER` down to the solid bed without obstructing active river
  channels, breaking bed seals, or placing leaves underwater.

## Quantitative evidence (`WorldgenAnalyzer`)

Measured with `test_terrain --analyze` (MSVC x64 Release, same-machine v8 `ec85226` vs v9 Pass 2) using exact
Matérn-accepted tree anchors (`generateChunkIntoWithAnchors`), explicit nominal
geometry height (distinct from the center-column voxel proxy), and a bounded
spatial-hash grid for Hanisch border-censored nearest-neighbor spacing in
contiguous grids (all audit post-processing timed in `auditMs`):

| Window (seed, center, chunks) | Canopy % (v8 → v9) | Logs / Foliage / Trunk-Proxy per chunk (v8 → v9) | Accepted Trees (per chunk) | Age Mix (Young / Std / Tall / OldGrowth) | Nominal Height p50 / p90 / max (center proxy p50) | Nearest-Neighbor Spacing p25 / p50 / p90 |
|---|---:|---:|---:|---|---:|---:|
| Seed `42`, `(0,0)`, 16×16 contiguous (`stride=1`, dense forest) | `46.04% → 49.77%` | `79.20 / 455.00 / 4.73 → 46.85 / 452.48 / 3.80` | `810` (`3.16`) | `171 / 308 / 277 / 54` (`6.7%` mature) | `12.0 / 16.0 / 28.0` (`12.0`) | `4.47 / 5.10 / 7.21` (`n=742` interior, `68` border-excluded; `307` stands / `326` clearings) |
| Seed `42`, `(0,0)`, 16×16 dispersed (`stride=11`, global) | `30.67% → 25.78%` | `65.69 / 362.02 / 4.85 → 30.73 / 224.53 / 2.54` | `392` (`1.53`) | `81 / 144 / 124 / 43` (`11.0%` mature) | `11.0 / 22.0 / 37.0` (`11.0`) | `N/A` (dispersed stride) |
| Seed `1337`, `(0,0)`, 16×16 dispersed (`stride=11`, ~75% ocean) | `4.45% → 4.11%` | `6.18 / 40.52 / 0.52 → 3.89 / 31.39 / 0.40` | `68` (`0.27`) | `15 / 27 / 22 / 4` (`5.9%` mature) | `10.0 / 18.0 / 27.0` (`10.0`) | `N/A` (dispersed stride) |
| Seed `863251` (held-out), `(0,0)`, 16×16 dispersed (`stride=11`) | `2.84%` (v9) | `4.55 / 24.16 / 0.33` (v9) | `35` (`0.14`) | `10 / 14 / 7 / 4` (`11.4%` mature) | `10.0 / 22.0 / 25.0` (`10.0`) | `N/A` (dispersed stride) |

## Placement and spatial bounds (Pass 5)

### Trees

The raw pool is the only reservation store. Each valid candidate reserves a
square in XZ, regardless of height, eventual thinning or rejection. These
squares express exclusion only. They never claim that a material was written.
For a structural query the current tree ignores itself and all lower ranks.
The order is the existing Matérn order (tier, hash, world Z, world X).
Survivors still paint from low to high so overlapping leaves retain their
layering. An earlier solid cannot occupy a higher-ranked tree's footprint.
Leaves are replaceable by wood, roots and caps. The destination voxel is the
only record of a realized material. No nominal placer replay, voxel owner
map or foliage cache is needed.

This deliberately overestimates interference. For example, an unplaced raw
tree can shorten a branch or exclude a log. The rule cannot propagate a
decision from A through B to C. C tests B's raw square even when A blocks B.
The species, age, stand fields and Matérn distance test are unchanged.

| Solid XZ radius | Families and limiting geometry |
|---:|---|
| 0 | Oak, birch and spruce single stems |
| 1 | Mature spruce, redwood, dark oak (2×2), cherry and acacia (lean), jungle (prop roots), bamboo (secondary stalk) |
| 2 | Mature birch forks, mature redwood buttresses, mangrove roots and palm bends |
| 3 | Mature cherry, acacia and mangrove limbs |
| 4 | Mature dark oak (positive trunk offset + 3), giant mushroom cap |
| 5 | Mature oak and jungle (positive trunk offset + 4) |

All distances below are per axis, measured from the output including its
shell `[-1,16]`. Both axes obey the same proof at a corner.

1. Placement uses each family's declared reach, at most 8. Matérn rejects
   distances **strictly below** 7, so its largest integer axis offset is 6.
   The raw interval is therefore `[-15,30]`. The 5×5 support grid adds 2,
   slope and bed seal add 1, giving `[-18,33]`. Erosion reads two more
   cells, exactly the existing `[-20,35]` domain. Raw mangrove validation
   runs against terrain alone before the pool is attached.
2. A mandatory spine or root plan can affect the whole tree. A 2×2 trunk
   needs 1 extra step, a bent palm or mangrove needs 2 but has reach at most
   6. Thus a footprint covering a mandatory query has its owner within
   `max(8+1,6+2)+5 = 14`. No second Matérn test follows this lookup.
3. For an optional solid that reaches the shell, its anchor is within 5,
   but simply adding two solid radii to canopy reach would overcount.
   A missing raw owner would have to be at distance at least 15 and could
   affect only a query at distance at least 10. Such a query is on the
   outward side of an anchor at distance at most 8. Buttresses, secondary
   stalks and cap pixels never control another column. Limbs advance
   monotonically away from the stem on each axis. Even on a refused step
   their previous tip is at distance at least 9. The mature oak lobe clamp
   can move it inward by at most 1, and tip foliage extends at most 4.
   Neither that lobe nor a later step can reach the shell. Mature acacia's
   fallback depends only on the first vertical step at the fork. Decisions
   on remote limb tips therefore cannot change any exported voxel.

### Local ground pass

* Fallen logs have length 2–4 and run along positive X or Z. They check
  every support and raw tree square first, then write dry wood over air or
  foliage. An earlier potential log in world (Z,X) order vetoes an overlap
  even if it later fails. For each segment only the preceding three anchors
  on either axis can cover it. The upper probability bound is
  `0.65 + 1.15 = 1.8`. No acceptance lookup occurs. The log window extends
  3 beyond the shell, endpoints at most 6 and tree owners at most 11.
  Bushes only paint air. The stand query is skipped when both density rolls
  exceed their upper bounds.
* Coral, spikes and rocks follow in ascending world (Z,X) order, in that
  order at an identical anchor. Coral needs water, ice can replace ice,
  and boulder tops preserve leaves, ice and wood. Earlier rock tops win,
  later ice wins over ice. Overlap is resolved in one column, never by
  reading a decorated center to decide whether to place the whole feature.
  A blocked column stops vertically. Even a clipped spike center cannot
  change its skirt through the result of a write. Rocks reach 2, ice and
  coral reach 1, so `[-3,18]` suffices. Cactus and final low plants are
  column-local. No local family inserts a reservation.
* Support scans down to height minus 5. Deep cave noise starts at cover 7.
  Missing support and the subsurface are closed to structural writes.
  Above support a carved positive-density cell can be dry below water level.
  The halo reuses surface density, the bed seal and frozen water rule.
  Only boulder foundations can replace substrate. An ore and its shell
  host are equally solid and both are preserved.

### Regression evidence

On `7d55e0ce` a temporary flat-soil fixture (seed 42, Z=8, ground 80,
radius 2) forced anchors 8, 10, 12, 14 and 16 through the production loop.
Origin 0 accepted 8/12/16 and origin 16 accepted 10/14. At (16,82,8)
the results were rock and air. The current two-window regression exercises
the full boulder placer and overlapping thick ice skirts, including a leaf
obstacle. The old hash table survives only as a test fixture for its original
collision, ownership and overflow checks. Production tests also fill the
144 raw slots, exercise a distinct-anchor Matérn chain and check family
bounds before clipping.

The differential audit compares the core and shell before vegetation over
64 dense chunks and four 5×5 biome fixtures. The initial water-line shortcut
gave 251 differences. The final run covered 51,426 supported columns,
74,581 water voxels, 2,620 ice voxels and 696 unperturbed cavity air voxels
with zero mismatches (ore/host equivalence at the surface). Peak raw count
was 68. Hash saturation and stale-owner risks were identified by inspection,
without an observed naturally saturated chunk.

## Performance and memory

### Worker memory (MSVC x64 Release)

| Storage | Bytes | Lifetime |
|---|---:|---|
| Drainage + province + geology caches | 78,604 | Persistent worker caches |
| `sizeof(GenBuffers)` | 1,157,624 | Reused thread-local generation scratch, reported separately by the analyzer |
| Reusable output buffers | 87,040 | Caller-owned chunk target |
| Support heights | 6,272 | Stack, 56² signed 16-bit cells |
| Raw candidates, Matérn keys and sorted indices | 7,632 | Stack, 144 × (36 + 16 + 1) |
| One `SupportGrid5x5` | 100 | Local stack value per active placement |

Stack rows describe array payloads, excluding call frames, alignment and
placer locals. The scratch figure includes inline storage and the generator
pointer, excluding pointees and separate optional map-query buffers.
Pass 4 added two 32,800-byte hash tables including metadata and 14,400 bytes
of support grids to this scratch. Pass 5 removes all 80,000 bytes. There are
zero additional heap allocations on the normal placement path. Diagnostic
anchor vectors remain opt-in.

The 46-column interval intersects exactly 12 aligned 4-block cells per axis
for a **16-aligned** chunk origin (origin coordinates divisible by 16; this
144-slot bound is conditional on 16-alignment). Each cell proposes at most one anchor.
The 144 slots therefore suffice even with no thinning, including all mature
families, bamboo and giant mushrooms. No number of voxels or local placements
consumes another slot. A 145th insertion is unreachable by construction.
The diagnostic peak counts raw anchors. Hash probes, collisions and failed
insertions stay zero.

MSVC x64 Release, same FastNoise library, three sequential runs per
version and seed. All values are medians in ms/chunk. Vegetation and total
come from `--profile 32 <seed>` (1,024 chunks). Streaming uses
`stream_chunk_adjacent_pass2_reused_cache` (256 chunks, nearest rank).
The repeated `--analyze-perf --seed <seed> --map-iters 1 --map-size 16`
runs shorten only the unrelated map tests after the chunk measurements.
The default analyzer also ran separately on both pass 5 seeds.

| Seed | Version | Vegetation | Total | Streaming p50 | p95 | p99 |
|---:|---|---:|---:|---:|---:|---:|
| 1337 | v8 `ec85226` | 0.104 | 1.784 | 1.756 | 2.545 | 3.207 |
| 1337 | Pass 3 `bf25abe2` | 0.115 | 1.753 | 1.662 | 2.333 | 2.613 |
| 1337 | Pass 4 `7d55e0ce` | 0.151 | 1.804 | 1.704 | 2.426 | 2.821 |
| 1337 | Pass 5 | 0.093 | 1.657 | 1.635 | 2.193 | 2.479 |
| 42 | v8 `ec85226` | 0.222 | 2.217 | 2.047 | 2.911 | 3.531 |
| 42 | Pass 3 `bf25abe2` | 0.387 | 2.346 | 2.235 | 2.914 | 3.216 |
| 42 | Pass 4 `7d55e0ce` | 0.574 | 2.650 | 2.507 | 3.507 | 3.822 |
| 42 | Pass 5 | 0.291 | 2.322 | 2.186 | 2.998 | 3.447 |

Vegetation fell 38.5% and 49.3% relative to pass 4. Total time fell
8.1% and 12.4%. The seed 1337 total narrowly missed 1.65 ms. Both p99
medians exceeded the 2.10/3.30 ms targets, although they improved by
12.1% and 9.8% over pass 4. Individual pass 5 p99 values were
2.479/2.767/2.343 ms (1337) and 16.766/3.118/3.447 ms (42).
The slow seed 42 run also had a cold streaming p99 of 28.058 ms.
All samples are included. These wall times cover the entire chunk pipeline.
The measurements do not isolate the cause of the outlier.

### Validation scope

All 13 selected CTest cases passed locally, including core include isolation,
terrain generation, analyzer, world persistence, save, headless and mob tests.
The eight MSVC x64 Release corpus anchors retained all 32 v8 field hashes
(terrain, drainage, geography, geology). Only these four v9 chunk hashes
changed relative to pass 4.

| Anchor | Pass 5 FNV-1a |
|---|---|
| `s1337_river_mouth` | `0xd0c34898a9af245e` |
| `s42_badlands` | `0x7c063539dfbb8566` |
| `s42_forest` | `0x455cdc0cd5cbdebe` |
| `sneg54321_neg_seed` | `0xae6f65f71c1d5966` |

The audit covers the accessible surface band. Historical deep ore and cave
decoration differences between core and shell remain outside this check.

## Visual evidence

All six fixed `ft_vox_visual_tests --worldgen-vegetation` views passed on
an RTX 4070 Ti. Five images changed. The mangrove capture was byte-identical.
The forest edge shows rocks, fallen timber and understory. The boreal views
retain the mature conifer silhouettes. A separate local inspection in the
Ice Spikes biome used seed 1337, eye (-480,124,-4128), yaw 90°, pitch −32°
and a six-chunk radius. It is outside the committed six-view suite.

| Mixed forest & clearing (seed `42`) | Old-growth boreal/temperate stands (seed `-54321`) |
|---|---|
| ![Mixed forest & clearing](images/worldgen-v4-vegetation/mixed_forest_clearing.png) | ![Old-growth stands](images/worldgen-v4-vegetation/old_growth_stands.png) |

| Forest edge & meadow (seed `-54321`) | Dryland savanna & bamboo transition (held-out seed `202607`) |
|---|---|
| ![Forest edge & meadow](images/worldgen-v4-vegetation/forest_edge_meadow.png) | ![Dryland savanna](images/worldgen-v4-vegetation/dryland_savanna.png) |

| Riparian meadow & understory (held-out seed `202607`) | Submerged mangrove stilt roots (seed `1337`) |
|---|---|
| ![Riparian wetland](images/worldgen-v4-vegetation/riparian_wetland.png) | ![Submerged mangrove stilt roots](images/worldgen-v4-vegetation/mangrove_roots.png) |
