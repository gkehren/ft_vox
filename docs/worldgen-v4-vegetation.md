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
- **`worldgen::FeatureSpec` & `kFeatureSpecs`:** declares exact asymmetric
  horizontal bounds (`minX..maxX`, `minZ..maxZ`), vertical reach relative to
  anchor `baseY` (`minY..maxY`, including negative root/buttress depths and tall
  verticals such as `IceSpike` `+26`, `Redwood` `+27`, `MatureJungle` `+31` and
  `MatureRedwood` `+38`), `maxSlope`, Matérn Type II `minSpacing` (`<= 7`),
  `priorityTier`, `SupportPolicy`, and `PlacementScope`.
  Compile-time `static_assert`s enforce that every `ChunkHalo` family fits
  within `maxFeatureRadius` (`8`) and `kMaxCompetitionRadius` (`7`), and
  `testForestCompositionAndVegetationContract()` verifies across all 22 tree and
  vertical feature families (36 deterministic hash trials each, including
  negative coordinates and all age classes) that every placed voxel lies
  strictly within its declared `FeatureSpec`.
- **`worldgen::SupportPolicy`:** explicit per-family support rules (`DrySoil`,
  `OasisSand`, `ShallowWater`, `FungalGround`, `AridSand`, `GlacialIce`,
  `SubmergedBed`).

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
  younger, allowing pioneer edge trees across woodland margins), `spruceAffinity`
  blends boreal conifers smoothly before the snow line, and riparian bank
  proximity (`max(0, -river)`) enriches streamside ferns, shrubs and dryland
  riparian margins.

## Species silhouettes & age variation (WG-24)

[`src/Chunk/TerrainVegetation.cpp`](../src/Chunk/TerrainVegetation.cpp) provides
age-varied (`Young`, `Standard`, `Tall`) and species-specific `Mature`
silhouettes while preserving the recognizable catalog:

- **Oak / MatureOak:** asymmetric lobed crowns; ancient oaks have 2×2 buttressed
  trunks and 4 angled spreading limbs with multi-lobed dome canopies.
- **Birch / MatureBirch:** slender 1×1 pale trunks even when mature, with high
  airy teardrop tiers and delicate upper forks.
- **Spruce / MatureSpruce:** narrow alpine vs broader boreal cones; mature
  spruces taper from 2×2 base trunks to 1×1 spire leaders with continuous upper
  needles and irregular lower whorls.
- **Redwood / MatureRedwood:** clear lower bole, cathedral buttress base,
  high tiered upper-third crown reaching up to +38 blocks.
- **DarkOak / MatureDarkOak:** brooding wide flat-topped interlocking crowns
  with drooping outer fringes and gnarled root knees.
- **Cherry / MatureCherry:** leaning sculptural 1×1 trunks with wide flat
  blossom clouds and delicate hanging edge petals.
- **Acacia / MatureAcacia:** leaning diagonal trunks and Y-forked multi-stemmed
  mature silhouettes with staggered flat umbrella discs.
- **Jungle / MatureJungle:** prop-rooted rainforest trunks and towering 2×2
  emergents rising above the main canopy.
- **Mangrove / MatureMangrove:** arched stilt/prop roots descending continuously
  to the seated bed, plus sprawling wetland canopies.
- **Palm / Bamboo / GiantMushroom / IceSpike:** arched cardinal+diagonal palm
  fronds, culm-paired bamboo, domed red vs parasol brown giant mushrooms, and
  bounds-checked ice spikes.

## Deterministic spacing, supports & shallow-water mangroves (WG-25, WG-26)

- **1-hop Matérn Type II thinning:** raw candidates are enumerated in
  `[-16, 31]` (12×12 = 144 fixed stack cells, zero heap allocation, zero halo
  inflation inside `EXT_SIZE == 56`). A candidate in the placement window
  `[-9, 24]` survives iff no higher-priority valid raw candidate exists within
  `pairMinSpacing(a, b) <= 7`. Because competition checks raw candidates only,
  there are zero transitive chains, zero chunk-border seams, guaranteed
  ecological spacing, and no 4×4 candidate-grid artifacts.
- **Seated trunks & roots:** every placer receives a 5×5 local bed-offset grid
  (`bedOffset5x5`) so 2×2 trunks, buttresses and mangrove stilt roots seat flush
  onto the terrain/bed on slopes without floating corners.
- **Shallow-water mangroves (WG-26):** `SupportPolicy::ShallowWater` allows
  mangroves to establish on dry wetland soils OR in non-river coastal/tidal
  shallows (`b.river <= 0`, `waterLevel == SEA_LEVEL`, depth `1..3` blocks over
  compatible mud/clay/sand/gravel/dirt/moss beds with continuous 3×3 bed
  support). Trunks start at `waterLevel + 1` while `MANGROVE_ROOTS` descend
  through `WATER` down to the solid bed without obstructing active river
  channels, breaking bed seals, or placing leaves underwater.

## Quantitative evidence (`WorldgenAnalyzer`)

Measured with `test_terrain --analyze` (v9, MSVC x64 Release):

| Window (seed, center, chunks) | Canopy % | Logs / Foliage / Trunks per chunk | Tree Height p50 / p90 / max | Nearest-Neighbor Spacing p25 / p50 / p90 |
|---|---:|---:|---:|---:|
| Seed `42`, `(0,0)`, 16×16 contiguous (`stride=1`, forested) | `49.54%` | `50.70 / 450.94 / 3.80` | `12.0 / 16.0 / 28.0` (`810` trees) | `4.47 / 5.10 / 7.28` |
| Seed `42`, `(0,0)`, 16×16 dispersed (`stride=11`, global) | `25.69%` | `32.62 / 224.27 / 2.52` | `11.0 / 22.0 / 37.0` (`399` trees) | `5.10 / 6.32 / 15.65` |
| Seed `1337`, `(0,0)`, 16×16 dispersed (`stride=11`, ~81% ocean) | `4.11%` | `4.01 / 31.48 / 0.39` | `10.0 / 18.0 / 27.0` (`71` trees) | `4.12 / 6.32 / 168.30` |
| Seed `863251` (held-out), `(0,0)`, 16×16 dispersed (`stride=11`) | `2.84%` | `4.58 / 24.20 / 0.32` | `11.0 / 23.0 / 26.0` (`40` trees) | `7.07 / 7.81 / 244.25` |

## Performance & memory budgets

Measured with `test_terrain --profile 32 1337` and `test_terrain --analyze-perf --seed 1337`:

- **Vegetation stage cost (v8 → v9):** `0.101 ms/chunk` → `0.106 ms/chunk` (`+0.005 ms/chunk`, ~6.5% of total chunk time; total chunk time `1.619 ms/chunk`).
- **Streaming throughput (`stream_chunk_adjacent_pass2_reused_cache`):** `p50 = 1.640 ms/chunk`, `p95 = 2.211 ms/chunk`, `p99 = 2.362 ms/chunk`.
- **Worker cache footprint:** unchanged at `78,604 bytes` (`76 KiB` — `sampleForestStand` is stateless, `0` extra cache bytes; `EXT_CORE_OFFSET == 20`, `EXT_SIZE == 56` unchanged).
- **Offscreen Vulkan render (`ft_vox_visual_tests --worldgen-vegetation`, RTX 4070 Ti, 361 chunks):** `0.46–1.31 ms/frame`.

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
