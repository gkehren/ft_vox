# Regional geology, coherent strata and material composition (#344)

Phase F of #338 changes unmodified base voxels (surface, subsurface, cliff and
bedrock materials). **Start a new world.** Generator version `8` rejects
earlier saves, checkpoints and mismatched peers under the existing
[compatibility ADR](adr/worldgen-v4-compatibility.md). No block catalog
entries (`COUNT == 107`), item definitions, wire layouts, chunk dimensions or
save encodings change.

## Geology contract (shared with Phases G, H and I)

[`src/Chunk/Geology.hpp`](../src/Chunk/Geology.hpp) defines the CPU-only,
render-free geological model exposed through
`TerrainGenerator::sampleGeology(int worldX, int worldZ)` and indexed on
`TerrainSample::geologyId`:

- **Five regional provinces (`worldgen::GeologyProvince`):**
  `Sedimentary` (25%), `Granitic` (22%), `Metamorphic` (23%),
  `Volcanic` (15%) and `Karst` (15%). Site selection uses an independent
  32-bit hash mapped uniformly into `[0, 100)` via `(uint64_t(h3) * 100) >> 32`
  with non-overlapping bit lanes for all site traits (verified unbiased over
  6,400 independent Voronoi sites across 4 seeds).
- **Spatial layout:** a rotated `(12/13, 5/13)` 9-site Voronoi stencil at
  1,280-block spacing — deliberately unaligned with continental provinces
  (`(0.8, 0.6)` at 1,536 blocks), drainage cells (320 blocks) and chunk grids
  (16 blocks), and independent of climate.
- **Smooth `C²` fields (no hard Voronoi seams):**
  - `weights[5]`: normalized province weights summing to `1.0`.
  - `strataDipX`, `strataDipZ` (`[-0.16, +0.16]`): regional bedding tilt.
  - `strataWarp` (`[0, 1]`): regional folding amplitude.
  - `hardness` (`[0, 1]`): rock/erosion resistance (for cliffs, Phase H landmarks, Phase I caves).
  - `karstPotential` (`[0, 1]`): carbonate dissolution potential (for Phase I karst caves and dripstone).
  - `volcanicPotential` (`[0, 1]`): igneous/basaltic activity (for volcanic rock exposure and Phase H/I).
  - `mineralRichness` (`[-1, 1]`): regional ore-favorability field (for Phase I cross-chunk mineral veins).
  - `strataOffset`: translation-invariant continuous vertical bedding shift
    combining bounded local stencil dip with three rotated quintic value-noise
    folds (128, 36 and 11 blocks). Horizontal gradient stays below ~0.25
    blocks/block across chunk and rotated geology cell borders (both X and Z
    axes, including negative and distant coordinates).
  - `macroPatch` (~56b), `mesoPatch` (~16b), `finePatch` (~6b): rotated
    quintic-smoothed multi-scale material fields in `[-1, 1]`.
- **Caching & determinism:** one thread-local 9-site `GeologyStencil`
  (`516` bytes per worker), cleared by `TerrainGenerator::resetDiagnosticCaches()`
  and included in `TerrainGenerator::workerCacheBytes()` (`78,604` bytes total).
  `TerrainSample::geologyId` uses `worldgen::geologyProvinceId` so batch
  2D queries populate `geology_id` without paying for the 6 material-patch
  noise evaluations. Determinism is locked across single-thread multi-seed
  interleaving, dispersed/reverse ordering, cache resets, 4-thread concurrency,
  and a dedicated `geologyHash` covering every `GeologySample` field.

## Coherent strata and terrain materials

- **Badlands strata (WG-28):** `worldgen::badlandsStrataAt` replaces v3/v7's
  per-column `colHash & 7u` band phase with a 24-bed terracotta and
  red-sandstone sequence indexed by `floor(worldY + 0.65 * strataOffset + 0.12 * finePatch)`.
  Flatter benches retain `RED_SAND`; slopes and cliffs expose unbroken colored
  strata across both X and Z chunk borders.
- **Regional rock faces & deep ore-hosting substrate (WG-29):**
  `worldgen::rockStrataAt` explicitly separates exposed surface/cliff skin
  (`density < 4.5` or bounded cliff face `exposedCliff && density < 10.0`) from
  the deep underground substrate. Altitude (e.g. `y >= 72`) is never treated as
  exposure, and steep columns never propagate non-ore-host rock into the deep
  interior:
  - `Sedimentary`: `STONE`, `ANDESITE`, `DIORITE`, plus exposed `SANDSTONE` beds.
  - `Granitic`: broad `GRANITE`, `DIORITE` and `STONE` batholiths (all ore hosts).
  - `Metamorphic`: folded `ANDESITE`, `STONE`, `DIORITE` and high exposed-cliff `BASALT` bands.
  - `Volcanic`: exposed `BASALT`, `BLACKSTONE` and `ANDESITE` flows over 100% ore-hosting `ANDESITE`/`STONE` deep substrate at all altitudes.
  - `Karst`: pale `DIORITE`, `STONE` and `ANDESITE` beds with shallow exposed `DRIPSTONE_BLOCK` seams.
- **Preserved semantics:** `BEDROCK` floor (`y <= 5`), `DEEPSLATE` / `TUFF`
  deep basement (`y < 24`, preserving `DEEPSLATE_*_ORE` bounds), deep
  `blockIsOreHost` coverage across all altitudes and provinces (without widening
  `blockIsOreHost`), `blockIsPlantableSurface`, underground cave decorations,
  water sealing, and v7's gravel-dominant `BIOME_CORAL_REEF` bed (~68% gravel,
  ~18% sand, ~14% clay via continuous opposing-tail `lens` fields).
- **Surface & subsurface composition:** replaces 4×4 square-grid `cellAt` /
  `floorDiv4` hashes and per-column modulo noise with multi-scale continuous
  patches (`macroPatch`, `mesoPatch`, `finePatch`) driven by geology, slope,
  exposure, altitude (smooth wavy snow line with steep alpine cliff rock
  exposure), and local moisture/water.

## Diagnostic maps (`WorldgenAnalyzer`)

The analyzer writes three distinct geological/material diagnostics:

| Map | Semantics & Cost |
|---|---|
| `geology.png` | Smooth `C²` geological province weights and transitions (shaded by terrain hillshade; water dimmed). |
| `potential_lithology.png` | Potential regional bedrock/strata (`badlandsStrataAt` / `rockStrataAt` at `density=0, exposedCliff=true`) independent of soil/snow cover; water masked. |
| `materials.png` | Effective solid terrain surface material via canonical `TerrainGenerator::sampleSurfaceBlock()` (same `getVoxelTypeAt` path as chunk generation, excluding 3D caves and vegetation). Terrestrial columns show actual surface soils/snow/ice/strata/exposed rock; submerged columns show the canonical underwater substrate (`SAND`/`GRAVEL`/`CLAY`/`MUD`) blended with depth-attenuated water/ice tint. Uses exact 1-block cardinal slope at `step=1` and grid gradient at `step>1` (zero extra terrain queries at macro scale). When `--chunks N` is enabled, `voxel_audit_exact.surface_material_vs_chunk_parity` validates `sampleSurfaceBlock()` directly against generated chunk voxels (`85.55%` exact match on seed 1337, `72.27%` on seed 42; deltas are vegetation/boulders/3D surface perturbation). |

| Macro geology provinces (seed 1337, 16 km) | Potential lithology (seed 1337, 16 km) | Effective terrain materials (seed 1337, 16 km) |
|---|---|---|
| ![Macro geology provinces](images/worldgen-v4-geology/macro-1337-geology.png) | ![Macro potential lithology](images/worldgen-v4-geology/macro-1337-potential-lithology.png) | ![Macro effective terrain materials](images/worldgen-v4-geology/macro-1337-materials.png) |

## Visual before/after comparisons (v7 vs v8)

Adaptive Vulkan captures (`RTX 4070 Ti`, `640 × 360`, `voxel_ok=true`, `medium=air`)
at identical seeds, coordinates, and camera angles comparing v7 (`101db8d`, pre-Phase F,
which inherited v3's column-hashed badlands and uniform speckled stone) against v8:

| Landscape (seed, camera) | Before (v7) | After (v8) |
|---|---|---|
| Badlands cliff<br>`seed 42`, `(800, 124, -1756)` | ![Badlands v7](images/worldgen-v4-geology/badlands_cliff_v7.png) | ![Badlands v8](images/worldgen-v4-geology/badlands_cliff.png) |
| Granitic mountain face<br>`seed 42`, `(868, 186, -1112)` | ![Mountain v7](images/worldgen-v4-geology/mountain_rock_face_v7.png) | ![Mountain v8](images/worldgen-v4-geology/mountain_rock_face.png) |
| Volcanic region<br>`seed 42`, `(806, 160, -1458)` | ![Volcanic v7](images/worldgen-v4-geology/volcanic_region_v7.png) | ![Volcanic v8](images/worldgen-v4-geology/volcanic_region.png) |
| Sedimentary → Granitic transition<br>`seed 42`, `(692, 174, -1700)` | ![Transition v7](images/worldgen-v4-geology/province_transition_v7.png) | ![Transition v8](images/worldgen-v4-geology/province_transition.png) |

## Quantitative validation (v7 vs v8)

### Ore availability preservation (64 dispersed chunks per seed, stride 31)

| Ore (blocks/chunk) | Seed 1337 v7 | Seed 1337 v8 | Seed 42 v7 | Seed 42 v8 |
|---|---:|---:|---:|---:|
| Coal | 5.734 | **5.703** | 17.109 | **17.109** |
| Iron | 34.984 | **34.969** | 83.906 | **83.875** |
| Copper | 32.828 | **32.812** | 81.234 | **81.250** |
| Gold | 15.875 | **15.875** | 19.250 | **19.250** |
| Lapis | 9.406 | **9.406** | 13.484 | **13.484** |
| Redstone | 28.531 | **28.531** | 29.062 | **29.062** |
| Diamond | 9.469 | **9.469** | 10.094 | **10.094** |
| Emerald | 0.000 | **0.000** | 1.391 | **1.391** |
| Dripstone (total voxels) | 1,478 | **1,478** | 2,405 | **2,405** |

### Macro geology & anchor parity

- Macro window (`seed = 1337`, `256 × 256` at `step = 64`, `268.4 km²`):
  `165` unique geological province sites; spatial coverage: Sedimentary `30.39%`,
  Granitic `21.83%`, Metamorphic `25.82%`, Volcanic `8.74%`, Karst `13.22%`.
  (Seed `42` macro coverage: Sedimentary `24.36%`, Granitic `25.27%`,
  Metamorphic `22.37%`, Volcanic `14.00%`, Karst `14.01%`.)
- `hardness` range `[0.2449, 0.9534]`, `karst_potential` `[0.0013, 0.9692]`,
  `volcanic_potential` `[0.0001, 0.8779]`, `mineral_richness` `[-0.9677, 0.8799]`,
  `strata_offset` `[-10.44, +10.64]` blocks.
- Phase E `sampleHash`, `drainageHash` and `geographyHash` remain bit-for-bit
  identical across all 8 pinned corpus anchors; `chunkHash` and the new
  `geologyHash` lock Phase F voxel and geology determinism.

## Measured CPU cost and memory

Seed `1337`, Windows x64 Release (`--analyze-perf`, nearest-rank quantiles):

| Metric | Soft / Hard Target | Initial PR #364 | Final v8 |
|---|---:|---:|---:|
| Cold / warm chunk p50 (ms) | 1.85 / 1.75 (2.25 / 2.10) | 1.642 / 1.617 | **1.710 / 1.680** |
| Dispersed pass1 p95 / p99 (ms) | 2.50 / 3.00 (3.10 / 3.75) | 2.278 / 2.728 | **2.294 / 3.175** |
| Warm biome point p50 / p95 (µs) | 6 / 8 (10 / 15) | 4.4 / 5.1 | **4.4 / 5.4** |
| Cold biome point p95 (µs) | 90 (150) | 48.3 | **72.2** |
| Dense biome map p95 cold / warm (ms) | 16 (25) | 13.584 / 11.858 | **10.709 / 10.118** |
| Tiled biome map (zoom 0.10) p95 cold / warm (ms) | 950 (1,250) | 869.5 / 857.8 | **877.5 / 839.3** |
| Worker caches total (bytes) | 256 KiB (512 KiB) | 78,604 | **78,604** (drainage 77,824 + province 264 + geology 516) |

## Reproduction

```powershell
cmake --build build --config Release --target test_terrain test_worldgen_analyzer ft_vox_visual_tests ft_vox_headless test_game_simulation test_world_persistence
ctest --test-dir build -C Release -R "CoreIncludeGuard|TerrainGeneration|Worldgen|GameSimulation|WorldPersistence|HeadlessSmoke" --output-on-failure
.\build\tests\Release\test_terrain.exe --analyze-perf --seed 1337 --out-json build/geology/perf-1337.json
.\build\tests\Release\test_terrain.exe --analyze --preset macro --seed 1337 --center 0 0 --chunks 8 --chunk-stride 31 --out-dir build/geology/macro-1337
.\build\tests\Release\ft_vox_visual_tests.exe --worldgen-geology --camera-mode adaptive --out build/geology/screenshots-v8
```
