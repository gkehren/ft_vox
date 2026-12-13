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
  flags per `SupportPolicy` (`DrySoil`, `WetlandSoil`, `ShallowWater`,
  `SubmergedBed`, `GlacialIce`, `RockyGround`), submersion state, and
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
- **Chunk-independent structural collision & pre-validation (`HaloQueryFn`):**
  every geometric accept/reject, limb-truncation, `Boulder` center check,
  `FallenLog` clearance check, `IceSpike` spine height, `GiantMushroom` stem/cap
  check, and `MangroveRootPlan` evaluation queries procedural terrain/water plus
  accepted `MaternTypeII` structural wood/stem footprints across the full
  `EXT_SIZE == 56` halo (via a 16 KiB zero-heap stack `HaloWoodTable`), never
  consulting `inChunkShellBounds()` or chunk-clipped voxels. Essential trunks,
  mangrove roots and mushroom stems are pre-validated before any voxel mutation
  (rejections leave zero residual blocks), optional branches/buttresses preserve
  6-connectivity and suppress detached crowns when blocked on step 1, `nominalHeight`
  reflects the selected tree geometry independently of collisions/clipping, and
  core/shell clipping happens strictly at final write time.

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

## Collision priority & structural occupancy contract (Pass 4)

Vegetation collision resolution follows a four-level deterministic hierarchy across `EXT_SIZE == 56` (`maxFeatureRadius == 8`) with zero loaded-neighbor access and zero heap allocations:

1. **Matérn Type II selection priority (`higherMaternPriority`)**: `priorityTier` descending (Mature `3` > Medium `2` > Standard `1` > Bamboo `0`; Phase H landmarks `>= 4`), with deterministic tie-breaking by `hash` desc → `worldZ` desc → `worldX` desc.
2. **Structural reservation priority (`worldgen::StructuralOccupancyMap<4096>`)**: Phase 1 (`dryRun = true`) evaluates each surviving Matérn candidate's structural wood/roots against canonical background terrain only (`VegHaloCtx::lookupBackgroundAt`, matching `getVoxelTypeAt` including 3D perturbation, frozen-surface `ICE` at `waterLevel`, and `bedSeal`-protected surface caves) and records canonically valid structural voxels with `(ownerId, priorityRank)` into `nominalOccupancy`. All three coordinates `(x, y, z)` mix through a 32-bit avalanche finalizer (`hashCoord`) with full open-addressing linear probing (zero 16-probe silent drops) and explicit deterministic saturation fallback (`isSaturated()`). Higher `priorityRank` always wins regardless of insertion order, eliminating transitive `A → B → C` cascades and window-boundary drift.
3. **Owner-tagged replacement & attempt decoupling**: `StructuralReservationSink` is strictly separated from `VoxelAttemptRecorder` (pre-clipping bounds test instrumentation). Refused writes never create phantom occupancies, rejected features leave zero residual reservations, valid structural placements outside `[-1, 16]` remain recorded in `realizedOccupancy`, and `isOwnedBy(x, y, z, ownerId, block)` prevents same-material wood from another feature from falsely self-matching.
4. **Canopy layering & `LocalGroundPass` ordering**: Phase 2 (`dryRun = false`) places surviving Matérn trees against `nominalOccupancy` in ascending priority order so higher-priority canopies paint last while structural wood collisions remain 100% order-independent (higher priority wins). Phase 3a evaluates `CoralCluster` (`[-4, 19]`) and `IceSpike`/`Boulder` (`[-6, 21]`, `dryRun` outside `[-4, 19]`) against `realizedOccupancy`, recording validated local rock/ice structures into `realizedOccupancy` before Phase 3b (`FallenLog`/`Bush` over `[-4, 19]`).

**Dense-forest occupancy telemetry (`seed 42`, 8×8 dense forest chunks):** `maxFill = 815 / 4096` (`19.90%`), `maxProbes = 6`, `saturations = 0`, `insertFailures = 0`. Temporary worker scratch in thread-local `GenBuffers` adds `64 KiB` (`nominalOccupancy` + `realizedOccupancy`, `32 KiB` each) + `14.4 KiB` cached `candidateSupports` (`0` heap allocations, `0` stack growth).

## Performance & memory budgets

Measured with `test_terrain --profile 32 <seed>` and `test_terrain --analyze-perf --seed <seed>` (MSVC x64 Release, same-machine v8 `ec85226` vs v9 Pass 4):

| Benchmark | v8 (`seed 1337`) | v9 Pass 4 (`seed 1337`) | v8 Dense Forest (`seed 42`) | v9 Pass 4 Dense Forest (`seed 42`, 100% land) |
|---|---:|---:|---:|---:|
| `--profile 32` Vegetation stage | `0.085 ms/chunk` (`5.7%`) | `0.150 ms/chunk` (`8.5%`) | `0.193 ms/chunk` (`9.8%`) | `0.569 ms/chunk` (`21.6%`) |
| `--profile 32` Total chunk gen | `1.487 ms/chunk` | `1.756 ms/chunk` | `1.960 ms/chunk` | `2.632 ms/chunk` |
| `stream_chunk_adjacent_pass2_reused_cache` p50 / p95 / p99 | `1.515 / 1.621 / 1.679 ms` | `1.747 / 2.478 / 2.851 ms` | `1.916 / 2.895 / 3.129 ms` | `2.383 / 3.285 / 3.701 ms` |
| Worker cache footprint | `78,604 bytes` (`76 KiB`) | `78,604 bytes` (`0` added) | `78,604 bytes` (`76 KiB`) | `78,604 bytes` (`0` added) |
| Reusable chunk target buffers | `87,040 bytes` (`85 KiB`) | `87,040 bytes` (`0` added) | `87,040 bytes` (`85 KiB`) | `87,040 bytes` (`0` added) |
| Process peak RSS (`--analyze-perf`) | `16.48 MiB` | `16.72 MiB` | `16.49 MiB` | `16.72 MiB` |
| Offscreen Vulkan render (`361` chunks, RTX 4070 Ti) | — | `0.75 ms` (`mangrove_roots`) | — | `0.34–1.55 ms/frame` (6 scenes) |

**Measurement limitations & deferred items:** v8 lacked `AcceptedTreeAnchor` diagnostics, nominal geometry heights, and contiguous stand/clearing metrics, so direct v8/v9 deltas cover voxel-level audits (`Canopy %`, `Logs/Foliage/Trunk-Proxy`), chunk/streaming timings, and worker/target memory accounting across both `seed 1337` and dense-forest `seed 42`. Under 100% land dense forest (`seed 42`), the 2-phase canonical structural reservation (`nominalOccupancy` + `realizedOccupancy`), multi-column support checks, and `[-6, 21]` local-prop halo pre-pass keep `stream_chunk_adjacent_pass2` p50 at `2.383 ms/chunk` (`0` heap allocations). Spatial-hash nearest-neighbor lookup avoids the prior all-pairs quadratic scan on bounded-density Matérn placements (`auditMs` includes all spatial-hash build + Hanisch border-censored queries), though worst-case dense degenerate synthetic point clouds still visit cells within radius; standalone v8 vs v9 chunk meshing / GPU LOD deltas are deferred to Phase J (#348) full-pipeline integration calibration.

## Visual evidence

Captured via `ft_vox_visual_tests --worldgen-vegetation`:

| Mixed forest & clearing (seed `42`) | Old-growth boreal/temperate stands (seed `-54321`) |
|---|---|
| ![Mixed forest & clearing](images/worldgen-v4-vegetation/mixed_forest_clearing.png) | ![Old-growth stands](images/worldgen-v4-vegetation/old_growth_stands.png) |

| Forest edge & meadow (seed `-54321`) | Dryland savanna & bamboo transition (held-out seed `202607`) |
|---|---|
| ![Forest edge & meadow](images/worldgen-v4-vegetation/forest_edge_meadow.png) | ![Dryland savanna](images/worldgen-v4-vegetation/dryland_savanna.png) |

| Riparian meadow & understory (held-out seed `202607`) | Submerged mangrove stilt roots (seed `1337`) |
|---|---|
| ![Riparian wetland](images/worldgen-v4-vegetation/riparian_wetland.png) | ![Submerged mangrove stilt roots](images/worldgen-v4-vegetation/mangrove_roots.png) |
