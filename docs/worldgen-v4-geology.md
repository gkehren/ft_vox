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
  `Sedimentary` (~25%), `Granitic` (~22%), `Metamorphic` (~23%),
  `Volcanic` (~15%) and `Karst` (~15%).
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
    blocks/block across chunk and province borders, including negative and
    large coordinates.
  - `macroPatch` (~56b), `mesoPatch` (~16b), `finePatch` (~6b): rotated
    quintic-smoothed multi-scale material fields in `[-1, 1]`.
- **Caching & determinism:** one thread-local 9-site `GeologyStencil`
  (`516` bytes per worker), cleared by `TerrainGenerator::resetDiagnosticCaches()`
  and included in `TerrainGenerator::workerCacheBytes()` (`78,604` bytes total).
  `TerrainSample::geologyId` uses `worldgen::geologyProvinceId` so batch
  2D queries populate `geology_id` without paying for the 6 material-patch
  noise evaluations.

## Coherent strata and terrain materials

- **Badlands strata (WG-28):** `worldgen::badlandsStrataAt` replaces v3's
  per-column `colHash & 7u` band phase with a 24-bed terracotta and
  red-sandstone sequence indexed by `floor(worldY + 0.65 * strataOffset + 0.12 * finePatch)`.
  Flatter benches retain `RED_SAND`; slopes and cliffs expose unbroken colored
  strata across chunk borders.
- **Regional rock faces & deep stone (WG-29):** `worldgen::rockStrataAt`
  replaces per-voxel `cellHash % 100` salt-and-pepper stone scatter with
  coherent regional lithology (smoothly interfingering across province
  transitions):
  - `Sedimentary`: `STONE`, `ANDESITE`, `DIORITE`, plus exposed `SANDSTONE` beds.
  - `Granitic`: broad `GRANITE`, `DIORITE` and `STONE` batholiths.
  - `Metamorphic`: folded `ANDESITE`, `STONE`, `DIORITE` and high-cliff `BASALT` bands.
  - `Volcanic`: exposed `BASALT`, `BLACKSTONE` and `ANDESITE` flows over ore-hosting `ANDESITE`/`STONE` basement.
  - `Karst`: pale `DIORITE`, `STONE` and `ANDESITE` beds with exposed `DRIPSTONE_BLOCK` seams.
- **Preserved semantics:** `BEDROCK` floor (`y <= 5`), `DEEPSLATE` / `TUFF`
  deep basement (`y < 24`, preserving `DEEPSLATE_*_ORE` bounds), deep
  `blockIsOreHost` coverage (`y < 70`), `blockIsPlantableSurface` and water
  sealing all remain intact.
- **Surface & subsurface composition:** replaces 4×4 square-grid `cellAt` /
  `floorDiv4` hashes and per-column modulo noise with multi-scale continuous
  patches (`macroPatch`, `mesoPatch`, `finePatch`) driven by geology, slope,
  exposure, altitude (smooth wavy snow line with steep alpine cliff rock
  exposure), and local moisture/water.

## Visual and analytical evidence (v3 vs v4)

Compared against the [v3 baseline](worldgen-v4-baseline.md) (`fixed_camera_views_v3.png`,
where badlands strata broke on every column and deep rock was uniform stone
with 2% per-voxel speckles), v8 produces readable regional geological maps and
distinct cliff lithologies across regions:

| Macro geology provinces (seed 1337, 16 km) | Macro exposed lithology (seed 1337, 16 km) |
|---|---|
| ![Macro geology provinces](images/worldgen-v4-geology/macro-1337-geology.png) | ![Macro exposed rock materials](images/worldgen-v4-geology/macro-1337-materials.png) |

Fixed/adaptive Vulkan captures (`RTX 4070 Ti`, `640 × 360`, `voxel_ok=true`,
`medium=air`):

| Sedimentary / badlands cliff (seed 42) | Granitic mountain rock face (seed 42) | Volcanic region (seed 42) |
|---|---|---|
| ![Badlands strata cliff](images/worldgen-v4-geology/badlands_cliff.png) | ![Granitic mountain face](images/worldgen-v4-geology/mountain_rock_face.png) | ![Volcanic basalt flank](images/worldgen-v4-geology/volcanic_region.png) |

Macro window (`seed = 1337`, `256 × 256` at `step = 64`, `268.4 km²`):
- `165` unique geological province sites; coverage: Sedimentary `35.73%`,
  Granitic `24.56%`, Metamorphic `18.05%`, Volcanic `12.10%`, Karst `9.56%`.
- `hardness` range `[0.2583, 0.9524]`, `karst_potential` `[0.0018, 0.9782]`,
  `volcanic_potential` `[0.0003, 0.9422]`, `mineral_richness` `[-0.9362, 0.9769]`,
  `strata_offset` `[-9.71, +9.70]` blocks.
- Phase E `sampleHash`, `drainageHash` and `geographyHash` remain bit-for-bit
  identical across all 8 pinned corpus anchors; only `chunkHash` changed.

## Measured CPU cost and memory

Seed `1337`, Windows x64 Release (`--analyze-perf`, nearest-rank quantiles):

| Metric | Soft / Hard Target | Measured v8 |
|---|---:|---:|
| Cold / warm chunk p50 (ms) | 1.85 / 1.75 (2.25 / 2.10) | **1.642 / 1.617** |
| Dispersed pass1 p95 / p99 (ms) | 2.50 / 3.00 (3.10 / 3.75) | **2.278 / 2.728** |
| Warm biome point p50 / p95 (µs) | 6 / 8 (10 / 15) | **4.4 / 5.1** |
| Cold biome point p95 (µs) | 90 (150) | **48.3** |
| Dense biome map p95 cold / warm (ms) | 16 (25) | **13.584 / 11.858** |
| Tiled biome map (zoom 0.10) p95 cold / warm (ms) | 950 (1,250) | **869.5 / 857.8** |
| Worker caches total (bytes) | 256 KiB (512 KiB) | **78,604** (drainage 77,824 + province 264 + geology 516) |

## Reproduction

```powershell
cmake --build build --config Release --target test_terrain test_worldgen_analyzer ft_vox_visual_tests ft_vox_headless test_game_simulation test_world_persistence
ctest --test-dir build -C Release -R "CoreIncludeGuard|TerrainGeneration|Worldgen|GameSimulation|WorldPersistence|HeadlessSmoke" --output-on-failure
.\build\tests\Release\test_terrain.exe --analyze-perf --seed 1337 --out-json build/geology/perf-1337.json
.\build\tests\Release\test_terrain.exe --analyze --preset macro --seed 1337 --center 0 0 --out-dir build/geology/macro-1337
.\build\tests\Release\ft_vox_visual_tests.exe --worldgen-geology --camera-mode adaptive --out build/geology/screenshots
```
