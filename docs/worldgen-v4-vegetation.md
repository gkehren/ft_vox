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
  `SupportPolicy`, `PlacementScope`, and `CompetitionMode`.
  Compile-time `static_assert`s enforce every `ChunkHalo` family fits within
  `maxFeatureRadius` (`8`) and `kMaxCompetitionRadius` (`7`), and
  `testForestCompositionAndVegetationContract()` verifies unclipped bounds
  across shifted anchors (`(8,8)`, `(6,6)`, `(10,10)`) and flat, asymmetric
  sloped, and submerged `SupportGrid5x5` profiles.
- **`worldgen::SupportGrid5x5` & `SupportCell`:** physical 5×5 support
  descriptor decoupled from `FeatureSpec::minY`. Stores true unclamped signed
  `deltaY = supportY - anchorY` (including positive rises), an explicit
  `kNoSupport` sentinel for cavities/missing columns, material compatibility
  flags per `SupportPolicy`, submersion state, and active-river flags. Full
  trunk footprints (all 4 columns of 2×2 trunks, center + ≥2 reachable cardinal
  stilt roots for mangroves, river-free 5×5 envelope) are validated **before**
  candidates enter Matérn competition.
- **Voxel replacement contract:** leaves only replace `AIR` or leaves; dry
  wood/roots only replace `AIR`, leaves, or non-solid ground plants (never
  solid terrain or water); `ShallowWater` mangrove roots may additionally
  replace `WATER`/`SEAGRASS`/`KELP` in non-river columns, always seated on a
  verified solid bed without breaching bed seals; ground props run after trees
  and never overwrite tree trunks or canopies.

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
  candidates are enumerated in `[-16, 31]` (12×12 = 144 fixed stack cells, zero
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

Measured with `test_terrain --analyze` (v9, MSVC x64 Release) using exact
Matérn-accepted tree anchors (`generateChunkIntoWithAnchors`) and an `O(N)`
spatial hash grid for contiguous nearest-neighbor spacing (all post-processing
included in `auditMs`):

| Window (seed, center, chunks) | Canopy % | Accepted Trees (per chunk) | Age Mix (Young / Std / Tall / OldGrowth) | Tree Height p50 / p90 / max | Nearest-Neighbor Spacing p25 / p50 / p90 |
|---|---:|---:|---|---:|---:|
| Seed `42`, `(0,0)`, 16×16 contiguous (`stride=1`, dense forest) | `49.75%` | `810` (`3.16`) | `171 / 308 / 277 / 54` (`6.7%` mature) | `12.0 / 16.0 / 28.0` | `4.47 / 5.39 / 7.28` (`308` stands / `327` clearings) |
| Seed `42`, `(0,0)`, 16×16 dispersed (`stride=11`, global) | `25.77%` | `392` (`1.53`) | `81 / 144 / 124 / 43` (`11.0%` mature) | `11.0 / 22.0 / 37.0` | `N/A` (dispersed stride) |
| Seed `1337`, `(0,0)`, 16×16 dispersed (`stride=11`, ~81% ocean) | `4.11%` | `68` (`0.27`) | `15 / 27 / 22 / 4` (`5.9%` mature) | `10.0 / 18.0 / 27.0` | `N/A` (dispersed stride) |
| Seed `863251` (held-out), `(0,0)`, 16×16 dispersed (`stride=11`) | `2.84%` | `35` (`0.14`) | `10 / 14 / 7 / 4` (`11.4%` mature) | `10.0 / 22.0 / 25.0` | `N/A` (dispersed stride) |

## Performance & memory budgets

Measured with `test_terrain --profile 32 <seed>` and `test_terrain --analyze-perf --seed <seed>` (MSVC x64 Release):

| Benchmark | v8 Baseline (`seed 1337`) | v9 (`seed 1337`) | v9 Dense Forest (`seed 42`, 100% land) |
|---|---:|---:|---:|
| `--profile 32` Vegetation stage | `0.101 ms/chunk` | `0.107 ms/chunk` (`6.5%`) | `0.372 ms/chunk` (`15.6%`) |
| `--profile 32` Total chunk gen | `1.762 ms/chunk` | `1.655 ms/chunk` | `2.387 ms/chunk` |
| `stream_chunk_adjacent_pass2_reused_cache` p50 / p95 / p99 | — | `1.640 / 2.211 / 2.362 ms` | `2.208 / 3.114 / 3.453 ms` |
| Worker cache footprint | `78,604 bytes` (`76 KiB`) | `78,604 bytes` (`0` added) | `78,604 bytes` (`0` added) |
| Process peak RSS (`--analyze-perf`) | `~16.5 MiB` | `16.52 MiB` | `16.52 MiB` |
| Offscreen Vulkan render (`361` chunks, RTX 4070 Ti) | — | `0.46–1.31 ms/frame` | `0.46–1.31 ms/frame` |

**Measurement limitations:** v8 lacked `AcceptedTreeAnchor` diagnostics and
contiguous stand/clearing metrics, so v8/v9 direct numerical deltas are reported
for `--profile 32 1337` and memory/cache accounting, while v9 ecological
distributions (exact anchor counts, age classes, heights, spatial NN spacing,
stands/clearings) are measured across both fixed (`42`, `1337`) and held-out
(`863251`) seeds. Standalone chunk meshing / GPU LOD deltas are deferred to
Phase J (#348) full-pipeline integration calibration; offscreen Vulkan frame
times across 361 chunks remain well under 1.5 ms on RTX 4070 Ti.

## Visual evidence

Captured via `ft_vox_visual_tests --worldgen-vegetation`:

| Mixed forest & clearing (seed `42`) | Old-growth boreal/temperate stands (seed `-54321`) |
|---|---|
| ![Mixed forest & clearing](images/worldgen-v4-vegetation/mixed_forest_clearing.png) | ![Old-growth stands](images/worldgen-v4-vegetation/old_growth_stands.png) |

| Forest edge & meadow (seed `-54321`) | Dryland savanna & bamboo transition (held-out seed `202607`) |
|---|---|
| ![Forest edge & meadow](images/worldgen-v4-vegetation/forest_edge_meadow.png) | ![Dryland savanna](images/worldgen-v4-vegetation/dryland_savanna.png) |

| Riparian meadow & understory (held-out seed `202607`) |
|---|
| ![Riparian wetland](images/worldgen-v4-vegetation/riparian_wetland.png) |
