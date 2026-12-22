# Terrain generation reference

This document is the implementation reference for Worldgen v4, generator version 11.
See the [final calibration and sign-off](worldgen-v4-final.md) for the measured
evidence on this version, [Phase I underground](worldgen-v4-underground.md),
[Phase H landmarks](worldgen-v4-landmarks.md), [Phase G vegetation](worldgen-v4-vegetation.md),
[Phase F geology](worldgen-v4-geology.md), [Phase E hydrology](worldgen-v4-hydrology.md),
[Phase D ecology](worldgen-v4-ecology.md), [Phase C relief](worldgen-v4-relief.md),
[Phase B geography](worldgen-v4-geography.md) and the
[save compatibility policy](adr/worldgen-v4-compatibility.md).
High-level engine ownership remains documented in
[`engine-architecture.md`](engine-architecture.md).

## Invariants

- Generation depends only on the world seed and world coordinates.
- `BiomeType` and `TextureType` are append-only because their ordinals are
  stored in byte-sized world and atlas data.
- Chunk cores and one-block neighbor shells must resolve terrain, caves, and
  fluids identically.
- Local features with horizontal reach are described by `worldgen::FeatureSpec`
  (asymmetric `minX..maxX`/`minY..maxY`/`minZ..maxZ`, `maxSlope`, `minSpacing`,
  `priorityTier`, `SupportPolicy`, `PlacementScope`, `CompetitionMode`) and
  evaluated from world-aligned candidate cells inside the halo covering
  `maxFeatureRadius == 8`. `worldgen::FeatureBounds` survives only as a legacy
  radius preset for callers that do not participate in placement.
  Rare regional formations use a separate inset owner cell (288-block cell with a
  64-block inset; `test_terrain --landmarks` enumerates a 32x32 grid of these owner
  cells) and a clipped volume pass that runs after caves, ores, decoration and the
  neighbor shell.
- Biome queries (point query `getBiomeAt` and region query `getBiomeRegion`)
  return canonical biome samples for every output coordinate independently of
  display sampling step, using the canonical block-resolution erosion-aware
  pipeline with halo >= 2.
- GPU upload and destruction are not part of terrain generation and remain on
  the main thread.
- **Generator version (`TerrainGenerator::kGeneratorVersion`)**: persistent
  worlds store only the seed plus a sparse diff of player edits, so saved-world
  override compatibility depends on the generator reproducing byte-identical
  terrain for an existing seed. Any change that would alter generated voxels
  for a seed must bump `kGeneratorVersion` â€” worlds saved with a different
  version are refused on open (see "World persistence" in
  [`engine-architecture.md`](engine-architecture.md)). Additive biome/block
  entries that leave existing seeds' output untouched do not require a bump.

## Pipeline

1. Batch the 2D terrain and climate graphs over an extended window (halo = 20;
   chunks use 56Ã—56 with `EXT_CORE_OFFSET = 2 * maxFeatureRadius + 4` to cover
   the vegetation candidate ring).
2. Calculate continuous heights and apply one deterministic thermal-erosion
   pass at block resolution. Compute base climate over this eroded relief,
   rasterize the drainage graph and add riparian moisture.
3. Select biomes from climate, floristic variation, erosion, post-channel
   height, geological accents and river values. (Point and region queries share this exact
   canonical pipeline.)
4. Produce the 16Ã—16 core height/color data and bounded 3D noise ranges.
5. Fill voxel columns, carve caves, and assign deterministic aquifer fluids.
6. Place depth- and biome-aware ore veins.
7. Decorate caves with dripstone, wet moss, and volcanic magma.
8. Generate the deterministic neighbor shell (borders) used by greedy meshing.
9. Run `generateVegetation`: apply accepted regional landmark volumes (arches,
   basalt ridges, granite tors) additively into air above the final surface
   (updating `ChunkData::heightMap` only), then place surface and aquatic
   features from the cross-chunk candidate halo (Matérn Type II competition for
   21 tree/vertical families, then six `LocalGroundPass` decorations under
   `VoxelReplacePolicy`).

## FastNoise2 graphs

| Field | Graph | Octaves | Domain scale | Seed offset |
|------|-------|---------|--------------|-------------|
| Macro continent | OpenSimplex2 | 1 | 1/7200 | XOR 0x3175 |
| Coastline detail | OpenSimplex2 FBm + gradient warp | 5 | 0.00045 | 0 |
| Erosion | Perlin FBm | 4 | 0.0008 | 1000 |
| Peaks/valleys | OpenSimplex2 FBm + gradient warp | 6 | 0.0045 | 2000 |
| Range axis | OpenSimplex2 signed zero contour | 1 | 1/1550 | 3000 |
| Regional air / moisture / flora | OpenSimplex2 | 1 | 1/3100 | XOR 0x4791 / 0x53ad / 0x645b |
| Local temperature | OpenSimplex2 FBm | 4 | 0.0007 | 6000 |
| Local humidity | OpenSimplex2 FBm | 4 | 0.0009 | 7000 |
| Weirdness | OpenSimplex2 FBm | 3 | 0.0015 | 8000 |
| Surface density | OpenSimplex2 FBm | 2 | 0.015 | 6000 |
| Cheese cave | OpenSimplex2 FBm | 2 | 0.020 | 4000 |
| Ravine | OpenSimplex2 ridged | 2 | 0.005 | 5000 |
| Spaghetti A/B | OpenSimplex2 ridged | 1 | 0.028 | 7000 / 8000 |
| Large cavern | OpenSimplex2 FBm | 1 | 0.008 | 9000 |
| Aquifer region | OpenSimplex2 FBm, 2D | 2 | 0.006 | 10000 |
| Tree variation | OpenSimplex2 FBm | 2 | 0.050 | 10000 |
| Forest density | OpenSimplex2 FBm | 3 | 0.004 | 11000 |

The spaghetti and cavern fields use a world-aligned half-resolution grid below
y=96. Odd coordinates use trilinear reconstruction. The grid includes a two-block halo and is reused by both core and shell
generation. This reduced the initial dense Phase 4 implementation from roughly
2.80 ms/chunk to about 1.8â€“1.9 ms/chunk on the Apple M1 Pro reference machine.

## World geography (`src/Chunk/TerrainProfiles.hpp`)

The generator composes continentality from independent macro and detail
fields plus the continuous traits of nearby provinces.

```text
continentality = 0.57 * macro + (0.54 + 0.32 * fragmentation) * detail
                 + 0.15 * uplift - 0.065
```

`provinceAt(x,z)` rotates world coordinates using the unit vector (0.8, 0.6)
and places one seed-hashed site inside each 1,536-block cell. The nearest
site supplies a nonzero 32-bit diagnostic ID. Hash collisions are possible
over the infinite domain. Only the weighted traits affect generation. For
distance d in cells, each weight is `max(0, 1.25² - d²)³`, normalized by the
sum. A 3×3 neighborhood covers all contributors. The home site is always
within 1.02 cells. Each worker caches one neighborhood (264 bytes on MSVC
x64), keyed by seed and cell. Diagnostic reset invalidates it.

Drainage samples the same composition as the dense chunk and map paths.
Downstream phases (C: relief, D: climate, E: hydrology, F: geology) consume the
pure geographic contract via `TerrainGenerator::sampleGeography(worldX, worldZ)`
without running the full erosion/river pipeline of `getTerrainSample()`, while
dense chunk and map batches reuse `geographyFrom()` directly with zero extra
noise evaluations. All continental transition thresholds (`kContinentOceanLo =
-0.50`, `kContinentCoastHi = -0.18`, `kContinentInlandHi = 0.12`,
`kContinentShelfLo = -0.70`, `kContinentShelfHi = -0.45`) and factor helpers
(`worldgen::landFactor`, `worldgen::inlandFactor`, `worldgen::shelfFactor`) live
in `src/Chunk/TerrainProfiles.hpp`.

| Field (`GeographySample`) | Range | Semantics |
|---|---|---|
| `continentality` | ~`[-1.2, +1.2]` | Composed v4 macro + warped detail + province continentality (`<= -0.50` ocean, `>= -0.18` inland) |
| `regionId` | nonzero `uint32_t` | Nearest rotated Voronoi site hash (diagnostic identity only; never drives terrain directly) |
| `uplift` | `[-1, 1]` | Smoothly weighted regional uplift across the 9-site stencil |
| `fragmentation` | `[-1, 1]` | Smoothly weighted coastline fragmentation controlling detail-noise weight |
| `landFactor` | `[0, 1]` | `worldgen::landFactor(continentality)` (`blend(-0.50, -0.18, c)`) |
| `shelfFactor` | `[0, 1]` | `worldgen::shelfFactor(continentality)` — influence in **continentality noise space**, NOT a physical block distance to the coastline |

Actual water and biome classification still use the canonical height and
channel rules, with no circular dependencies back into geography.

Land/sea shape and regional relief are two independent inputs to
`composeRelief`; the discrete biome never feeds back into its own
height, so canonical queries cannot develop seams.

- **Continental shelf**: `land = blend(-0.50, -0.18, continental)` drives the
  oceanâ†’land interpolation, and `inland = blend(-0.18, 0.12, continental)`
  attenuates relief amplitude near coasts. Only columns where that blend is
  still active (`continental < -0.18`) may classify as Ocean or Beach; deeper
  water inside continents is an inland pond (oasis), never ocean.
- **Regional relief profiles** use continuous uplift, fragmentation, erosion
  and weirdness to weight rolling ground, plateaus, massifs, canyons, cliffs
  and basins. The signed range axis supplies crests and escarpments. A
  separate erosion corridor cuts passes across them. See the [field contract
  and measurements](worldgen-v4-relief.md). After coastal classification,
  heights above 120 enter the mountain band. Biomes never drive height.
- **Local climate noise** contributes to the regional climate and separately
  drives continuous height modifiers including arid duning + terracing, wetland
  flattening, the oasis pond (saturating lerp toward âˆ’8 so the core keeps a
  real sub-sea water floor), and volcanic cones.
- **Rivers** use `worldgen::Drainage` and `TerrainGenerator::shapeRivers`
  for the same channel floor and water level in chunks, point queries and
  biome maps. [Regional drainage](worldgen-v4-hydrology.md) describes the
  routing rules and diagnostic atlas.
- **Surface palettes**: each `BiomeConfig` carries a `worldgen::Palette` and a
  `worldgen::Decoration` set. Continuous affinities blend color and select the surface
  material and plant community with a world-coordinate hash. Snow and marine
  policies stay local. The canonical biome still owns the subsoil and fluids.
  On exposed rock, alpine regions mix diorite/andesite, volcanic cliffs blackstone.
- **Features**: all 27 `worldgen::FeatureFamily` entries declare explicit
  bounds (`minX..maxX`, `minY..maxY`, `minZ..maxZ`), `maxSlope`,
  `minSpacing`, `priorityTier`, `SupportPolicy`, `PlacementScope` and
  `CompetitionMode` via `worldgen::FeatureSpec` in
  [`src/Chunk/Vegetation.hpp`](../src/Chunk/Vegetation.hpp). `MaternTypeII`
  trees/verticals compete deterministically in 1-hop neighborhoods across the
  halo inside `EXT_SIZE == 56` (`maxFeatureRadius == 8`), while
  `LocalGroundPass` decorations (`IceSpike`, `CoralCluster`, `Boulder`,
  `FallenLog`, `Bush`, `Cactus`) validate physical support and apply explicit
  `VoxelReplacePolicy` rules after trees so placements resolve identically
  regardless of chunk load order.

## Biome catalog

| Family | Biomes | Distinguishing treatment |
|--------|--------|--------------------------|
| Ocean/coast | Frozen Ocean, Ocean, Coral Reef, Beach | Ice, kelp, coral, sand/gravel/clay seabed patches |
| Cold lowlands | Snowy Tundra, Snowy Taiga, Ice Spikes | Snow caps, spruce, packed-ice spikes |
| Temperate lowlands | Plains, Flower Meadow, Forest, Birch Forest, Dark Forest | Distinct density, tint, species, and ground cover |
| Seasonal forests | Cherry Grove, Autumn Forest, Redwood Forest | Cherry crowns, mixed autumn canopy, giant 2Ã—2 redwoods |
| Wetlands | Swamp, Mangrove Swamp | Mud/clay/moss surfaces and mangroves |
| Warm lowlands | Desert, Savanna, Jungle, Bamboo Jungle | Sandstone/cacti, acacia, jungle trees, bamboo |
| Dry/rough variants | Badlands, Moor | Terracotta mesas or coarse open heath |
| Highlands | Mountains, Snowy Mountains, Glacier | Ridges, exposed rock, global snow, packed/blue ice |
| Rivers | River, Frozen River | Variable depth, stepped local level, clay/gravel bed, optional ice |
| Rare variants | Volcanic, Oasis, Mushroom Fields | Basalt/magma, palm pond, giant mushrooms |

Ordinary terrestrial biomes target at least **1.0 %** of a 268 km² macro window
(the Epic #338 agreement, with Desert raised to 3–8 %); Ice Spikes, Glacier,
Volcanic, Oasis, Mushroom Fields and Coral Reef are intentionally rare and stay
inside **0.05–1.0 %**. Both families are gated by
`python tests/worldgen_analyzer.py targets` (see
[the final report](worldgen-v4-final.md#4-target-range-verdicts)).

## Underground

- [Phase I](worldgen-v4-underground.md) adds jittered gallery junctions,
  inclined links, shafts and rooms. One seeded junction sits in the inner 49x49
  positions of each 96-block cell at Y19-42; every column projects onto the four
  incident segments, and the 24-block minimum endpoint inset exceeds the widest
  chamber, so no diagonal owner contributes. Geological traits and moisture
  modulate their shape and the thresholds of the underlying noise fields.
- Ore walks start in shifted world cells (`ORE_SOURCE_CELL_SIZE = 16`,
  `ORE_SOURCE_CELL_SHIFT = 7`, offset 7 blocks on both axes). Chunks replay
  intersecting candidates in canonical order (ore -> source Z -> source X ->
  candidate), reject by Manhattan distance before any biome read inside
  `[2, EXT_SIZE - 3]`, and write only the core. Mineral richness and rock
  affinity vary the count while respecting the original host and depth rules.
- Medium cheese caves and ravines remain the base system.
- Two independently seeded ridged fields are ANDed into winding tunnels.
- Low-frequency rooms occur mainly below y=48.
- Since v2, submerged terrain has 5â€“12 blocks of protective cover depending
  on water depth. The mask includes the four adjacent beds and a margin for
  biome surface perturbation. In v3 this protection also follows elevated
  river and lake beds above sea level.
- `prepareCaveLakes` samples two offset grids of 32-block cells. Each cell has
  a seeded center, eccentricity and flat lake surface (Y=18â€“22 or 29â€“33).
  Regional moisture governs eligibility, radius and depth. The generator
  requires open space over a pool and searches downward for a natural floor
  within its stratum. A two-column halo supplies the neighbor masks needed to
  retain rock below and around water, including across chunk boundaries.
  The generator uses static water blocks. Player edits can breach the lining.
- Dry karst concentrates dripstone along the winding tunnel field. Moist
  galleries grow patches of moss on rock floors and submerged lake beds.
- In v3 the seal follows each local water level, including the upper side
  of a waterfall. The global ocean plane remains at Y=64.
- The global lava table ends at y=11; volcanic pockets may reach y=24.
- Deepslate transitions between stone/tuff/deepslate below y=24.
- Coal is high-biased, iron broad, copper mid-biased, gold deep with badlands
  bonus, lapis mid-triangular, redstone/diamond deep-triangular, and emerald is
  mountain-only.

## Block and texture additions

| Phase | Appended blocks |
|------|-----------------|
| 3 | Cherry/mangrove wood and leaves, bamboo, mushroom blocks, basalt, blackstone, magma, five coral blocks |
| 4 | Lava, eight deepslate ore variants, dripstone |
| 5 | Kelp plant and kelp top |
| World rework | Short grass, fern, wildflower, dry shrub (cross planes), seagrass (cross, underwater), lily pad (flat plane) |

Each block before `TextureType::COUNT` has exactly one `kBlockLayers` row and a
display name. Bundled PNGs live in `ressources/textures/`. Kelp uses transparent
cube rendering because it remains visually acceptable under water.

Small vegetation uses an explicit `BlockShape` (`Cube`, `Cross`, `Flat`) in
`MinecraftTextures.hpp`, independent of transparency and collision:

- Cross/flat shapes render double-sided quads in the opaque alpha-test stream,
  are excluded from cube meshing (they never hide neighbor faces), are omitted
  from LOD meshes, cast alpha-cut shadows, and carry the shared
  `foliage_wind.inc.glsl` wind (rooted wind is damped by UV height).
- They are non-solid for physics; `physics::blockCell` is an explicit
  gameplay policy switch (seagrass keeps its Water medium), deliberately
  independent of `BlockShape` â€” changing a render shape never changes
  collision. Semantic traits shared with worldgen live in
  `Block/BlockTraits.hpp`, which no renderer header may own.
- Water-containing details (SEAGRASS, KELP, KELP_TOP) coexist with their
  fluid (issue #120): fluid occupancy follows `blockContainsWater()` â€” a
  neutral medium trait independent of `BlockShape`. Geometry and medium are
  separate meshing views: the block pass emits each block's own geometry
  (KELP and KELP_TOP render as double-sided cross details, SEAGRASS its
  cross quads) while a
  dedicated binary fluid pass meshes the water volume from
  `blockContainsWater` only â€” WATER<->WATER (any water-containing type
  included) emits nothing, so no holes open in the surrounding volume. Dry
  details (SHORT_GRASS, WILDFLOWER, LILY_PAD, â€¦) carry `BlockMedium::None`
  and behave exactly as before.
- The LOD drops detail geometry but never the contained medium (the
  contained-medium check runs before the geometry check in the column
  scan).
- Textures use grass tint via `blockUsesGrassTint` where appropriate.

## Adding a biome

1. Append the value before `BIOME_COUNT` in `src/utils.hpp`.
2. Append its `biomeTypeString` entry.
3. Add one `BiomeConfig` initializer in `TerrainGenerator::initBiomeConfigs`.
4. Add a structured selection path in `evaluateBiomeAt`.
5. Add its map color to `GameUI::kBiomeColors`.
6. Add or reuse a deterministic feature placer registered via
   `worldgen::FeatureSpec` (`src/Chunk/Vegetation.hpp`) within `maxFeatureRadius`
   (or `RegionalVolume` for landmarks), and choose its `Relief`/`Palette`/`Decoration`
   profile in `initBiomeConfigs`.
7. Extend occurrence, configuration, feature, and border tests.
8. Run multi-seed histograms and document whether the biome is ordinary or
   intentionally rare.

## Adding a block and texture

1. Append the value immediately before `TextureType::COUNT`.
2. Append its `textureTypeString` display name.
3. Append the matching `kBlockLayers` row in the same ordinal position.
4. Append the item-domain rows in `src/Items/` (issue #224): the `ItemId`
   ordinal (bump `kItemCount`), its `ItemDefinition` row and the explicit
   blockâ†’drop entry â€” the alignment `static_assert`s fail closed on a missing
   or misaligned row. A new **per-face variant** (never stored as a voxel)
   needs no item of its own, but must update all three pinned mappings
   together: `canonicalBlock` (`Items/ItemRegistry.cpp`), the render face
   remap (`blockTopFace`/`blockBottomFace`, `Renderer/MinecraftTextures.hpp`)
   and the `kFaceVariants` pin table in `tests/test_items.cpp`.
5. Copy a compliant PNG into `ressources/textures/` and configure a guaranteed
   bundled fallback.
6. Update transparency, face remapping, foliage/ice/host, collision, and
   emissive policy helpers as applicable.
7. Update generation and the bundled-resource audit.
8. Build the runtime and verify the reported texture-array layer count.

## Calibration and validation tools

```bash
# Biome distribution without generating voxels
./build-vk/tests/test_terrain --histogram 8192 16 1337

# Height distribution and generation throughput
./build-vk/tests/test_terrain --height-histogram 64

# Per-stage terrain profile
./build-vk/tests/test_terrain --profile 32 1337

# Canonical sample atlas with water levels, drainage nodes and directed links
./build-vk/tests/test_terrain --atlas 256 32 1337 atlas.csv

# Multi-scale Worldgen Analyzer (10 map layers, JSON/Markdown metrics, optional CSV & chunk voxel audit)
./build-vk/tests/test_terrain --analyze --preset macro --seed 1337 --center 0 0 --out-dir out/m1337
./build-vk/tests/test_terrain --analyze --preset regional --seed 1337 --center 0 0 --out-dir out/r1337
./build-vk/tests/test_terrain --analyze --preset local --seed 1337 --center 464 -224 --chunks 8 --out-dir out/l1337
./build-vk/tests/test_terrain --analyze-perf --seed 1337 --out-json out/perf_1337.json

# Full multi-seed baseline, strict A/B against the frozen reference, and the
# executable Epic #338 target agreement (required targets + documented deviations)
python tests/worldgen_analyzer.py baseline --exe build-vk/tests/test_terrain --out-dir out/v4
python tests/worldgen_analyzer.py compare tests/fixtures/worldgen-v3-baseline.json out/v4/baseline_summary.json --allow-partial --out out/ab.md
python tests/worldgen_analyzer.py targets out/v4/baseline_summary.json --out out/targets.md

# Contact sheet for one window (packs geology/materials/features when present)
python tests/worldgen_analyzer.py pack-sheet out/v4/windows/macro_s1337_origin out/macro_1337.png

# Phase-specific structural diagnostics
./build-vk/tests/test_terrain --landmarks            # catalog + owner cells
./build-vk/tests/test_terrain --landmark-audit       # byte diff, rooting, route
./build-vk/tests/test_terrain --underground 1337 out/underground.bin          # 4-province columns
./build-vk/tests/test_terrain --underground-large 1337 out/large.bin 1024    # 1024x1024 void slices
./build-vk/tests/test_terrain --underground-provinces out/provinces.bin      # 3 seeds x 5 provinces
python tests/underground.py --self-test                                      # walkability fixtures
python tests/underground.py --large out/large.bin --provinces out/provinces.bin

# In-engine galleries (opt-in; need a Vulkan device, 640x360 fixed cameras)
./build-vk/tests/ft_vox_visual_tests --worldgen-baseline --camera-mode fixed --out out/views
./build-vk/tests/ft_vox_visual_tests --worldgen-hydrology --camera-mode fixed --out out/hydrology
./build-vk/tests/ft_vox_visual_tests --worldgen-geology --camera-mode fixed --out out/geology
./build-vk/tests/ft_vox_visual_tests --worldgen-vegetation --out out/vegetation
./build-vk/tests/ft_vox_visual_tests --worldgen-landmarks --out out/landmarks
./build-vk/tests/ft_vox_visual_tests --worldgen-underground --out out/underground

# Multi-seed world report: biomes, heights, features, caves, and ores
./build-vk/tests/test_terrain --world-stats 16 3

# Real Vulkan streaming/LOD benchmark; saves benchmark-results/bench_*.txt (gitignored) and exits
./build-vk/ft_vox --seed 42 --benchmark 30
```

The regular `test_terrain` run additionally checks multi-thread and generation
order determinism, chunk-border continuity, aquatic features, cave fluids,
ore ranges, feature bounds, bedrock, block identifiers, and cross-API
biome consistency.

## Memory accounting (`--analyze-perf`, MSVC x64)

| Structure | Size |
| --- | ---: |
| Drainage cache per worker (32×32 entries) | 77,824 B |
| Province stencil per worker | 264 B |
| Geology stencil per worker | 516 B |
| **Total worker caches** (`TerrainGenerator::workerCacheBytes()`) | **78,604 B** |
| Generation scratch TLS (`generationScratchBytes()` = `sizeof(GenBuffers)`; region/landmark sampling uses separate `s_biomeRegionScratch`) | 1,157,624 B |
| Reusable `ChunkGenerationTarget` buffers | 87,040 B |
| `BiomeRegionScratch` tiled retention cap | 696,960 B |
| `BiomeRegionScratch` dedicated UI dense cap | 10,650,240 B |
| Analyzer process peak working set | ≈16.6 MiB |

`workerCacheBytes()` is the sum of the three stencils; `worldgen_cache_total_per_worker`
in the perf report must equal it, and the strict A/B comparator enforces that for
every generator from 4 to 11.

## Generator versions

`kGeneratorVersion` is bumped by any change that alters generated voxels for a
seed. The v4 ladder is:

| Version | Phase | Change |
| ---: | --- | --- |
| 3 | A | v3 baseline (reference for every comparison) |
| 4 | B | Continentality, basins, provinces |
| 5 | C | Relief archetypes, ridge axis, erosion |
| 6 | D | Geographic climate and biome selection |
| 7 | E | Regional drainage, rivers, lakes, coasts |
| 8 | F | Geological provinces, strata, materials |
| 9 | G | Forest stands and vegetation contract |
| 10 | H | Regional landmarks and height semantics |
| 11 | I | Underground galleries, cave lakes, cross-chunk veins (current) |

Diagnostics, tests and documentation never bump the version (Phase I's review
round and Phase J are proof: both are evidence-only).

## Biome Query Invariants

Biome sampling is unified across the engine via a canonical erosion-aware pipeline:
1. Sample the 2D terrain and climate noise graphs over the requested region padded with an erosion halo (minimum 2 cells) at block resolution (`erosionStep = 1.0f`).
2. Calculate continuous heights via `composeRelief`.
3. Apply deterministic thermal erosion (`applyCanonicalErosion`) at block resolution (`step = 1.0`).
4. Compute regional climate, carve channels and enrich bank moisture in
   `shapeRivers`. Select biomes using `evaluateBiomeAt`.

- **Coordinate conventions (canonical)**: A continuous world position maps to
  a voxel column with `floor()` â€” everywhere: HUD, `getBiomeAt()`,
  `getBiomeRegion()`, the biome map, and the player marker
  (`worldToVoxelColumn()` in `src/Chunk/BiomeRegionGrid.hpp`). Map *rendering*
  additionally uses a separate, display-only rounding: the player marker is
  drawn at the nearest display pixel (`round()`, via
  `BiomeRegionGrid::pixelForWorld`). The two roundings have different roles
  and must not be interchanged: never derive a canonical biome column from a
  display pixel other than through `BiomeRegionGrid::columnAt()`.
- **Terrain samples (`getTerrainSample()`)**: exposes the canonical
  post-erosion 2D height field used by biome classification
  (`TerrainSample::postErosionHeight`). It does not represent the final
  highest solid voxel after 3D surface perturbation, cave carving, and
  feature placement.
- **Point queries (`getBiomeAt(worldX, worldZ)`)**: Evaluates a 5Ã—5 cell window (halo = 2) centered on the world column via `evaluateBiomeColumn`, running thermal erosion on the neighborhood. This guarantees bit-for-bit equivalence with chunk generation without heap allocations.
- **Region queries (`getBiomeRegion(grid, ...)`)**: The sampling domain is described by a
  `BiomeRegionGrid` (`src/Chunk/BiomeRegionGrid.hpp`) â€” the single source of truth mapping
  pixels â†” world positions â†” voxel columns for the generator and the GameUI biome map.
  Pixel `(0,0)` samples `worldAt(0,0)` (the minimum corner) and pixel `(width-1,height-1)`
  samples `worldAt(width-1,height-1)`. The even/odd parity contract is explicit and
  intentional: with `worldAt = center + (pixel - size*0.5) * step`, an even size puts the
  center exactly on pixel `size/2` (width=4, center=0, step=1 â†’ pixels sample
  `-2, -1, 0, 1`), while an odd size straddles it between the two central pixels
  (width=5 â†’ `-2.5, -1.5, -0.5, 0.5, 1.5`; no pixel samples the center itself).
  Columns discretize via the canonical `floor()` convention
  (`col = floor(sampleWorldCoord)`), ensuring adjacent pixels on the same column resolve
  identically. Erosion always runs at `step = 1.0f` â€” `grid.step` only selects which
  canonical columns are sampled, never the erosion resolution. The call runs sequentially
  on the calling thread (no internal threads) and is deterministic: tile order never
  influences the output. The Engine uses `buildBiomeRegionPlan()` and
  `getBiomeRegionTile()` to schedule independent output rectangles in the original grid.
  Rectangles are never recentered, preserving canonical column rounding exactly.
  Returns `false` (with the output cleared) when the grid is invalid or the optional
  cancellation callback fires; partial results are never produced:
  - Sparse diamond / haloed queries: for `Halo = 2`, point/sparse region
    queries evaluate the 13-cell Manhattan diamond (and sparse tiling when
    beneficial), matching the dense canonical erosion result without sampling
    unused corners.
  - Small dense domains (≤ 516×516 haloed block bounding box): sampled in a single
    vectorized pass at `step = 1.0f` with halo = 2. Peak scratch is bounded at roughly
    10 MiB: 266K points × 10 float fields × 4 bytes (not per buffer).
  - Larger domains / zoom-outs: memory-bounded tiled processing. The tile dimension is
    derived from `grid.step` (`floor((132 - 2*halo - 1) / step) + 1`, capped at 32) so
    every tile's haloed dense domain stays within the per-tile cap (~132Â² points â‰ˆ
    68 KB per float buffer), keeping all pixels â€” including `zoom = 0.1` â€” on the
    vectorized dense path. A direct per-column `evaluateBiomeColumn` fallback remains as
    a safety net only. An optional cancellation callback is polled before every tile.
  - Scratch is a dedicated `BiomeRegionScratch` owned by the caller (pass `nullptr` to
    use an internal thread-local fallback). The retention contract after **every**
    `getBiomeRegion()` exit â€” success, cancellation, invalid request, or exception â€” is
    `capacity() <= min(retainedPointsCap, kMaxDenseDomainPoints)` for every field:
    - default owner: tiled retention (`kMaxTileDensePoints` per field);
    - dedicated biome-map owner: dense retention (one process-wide scratch with
      `retainedPointsCap = kMaxDenseDomainPoints`, so dense builds reuse capacity
      across refreshes without allocation churn â€” never one per pool worker);
    - absolute maximum: `kMaxDenseDomainPoints` per field, a logical retained payload
      of ~10 MiB per scratch (516Â² points Ã— 10 float fields Ã— 4 bytes).
    `BiomeRegionStats` reports `denseTiles`, `fallbackPixels`, `peakDensePoints`, and
    `peakScratchBytes` to keep the bound verifiable.
- **Engine scheduling**: `submitBiomeMap()` schedules at most eight tile lanes on the
  existing `ThreadPool`, all at `TaskPriority::Low`. Each tile queues its successor
  separately so chunk/mesh High and Normal work is considered between tiles. The pool
  searches all worker queues for a higher priority before selecting lower-priority work;
  already-running tiles are not preempted. A submission sentinel and atomic remaining
  count let the last task assemble/publish without any worker waiting for its children.
  GameUI retains its single-flight, cancellation, and stale-result checks. A failed or
  cancelled build drains all submitted tiles and returns no partial pixels.
  Each visited pool worker retains at most tiled scratch (~0.7 MiB); parallel tiles
  never write the shared UI scratch. Maps spanning at most 128 blocks remain one Low
  job and reuse the UI scratch. No additional native threads are created.
- **UI consistency**: HUD biome and World / Biome map use the same canonical generated-column biome definition as loaded terrain at every zoom level. `BiomeMapResult` carries the exact `BiomeRegionGrid` it was sampled with, and the player marker is placed via `grid.pixelForWorld()`; markers outside the grid are simply not drawn.


### WG-J8: observed landform width (#371)

Run `python tests/worldgen_geography.py --macro-summary OUT/windows` after
`python tests/worldgen_analyzer.py baseline --exe PATH --out-dir OUT --csv`.
The supplementary report uses only the existing macro grids. In each class
(Ocean + Frozen Ocean + Coral Reef, or the complement), choose the largest
4-connected component by sample count, breaking ties by the lexicographically
first (x,z) cell. Width is the side of its largest fully occupied axis-aligned
square in km, counting a sample as a step-wide cell (64 m). A one-cell-wide
strip therefore never passes merely by being long. This is a sampled measure,
not a claim about every block between samples. Edge contact is explicit:
the observed square is evidence of at least that width on the grid, but
a smaller square does not disprove greater width beyond the window.

Report median width among present windows and counts reaching 1.5 km (sea)
or 2 km (land), with missing classes null, not zero. Keep fixed, held-out and
extra windows separate. These counts do not amend the frozen #348 decision.
