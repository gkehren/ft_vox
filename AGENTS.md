# ft_vox Project Context

`ft_vox` is a cross-platform voxel sandbox engine and game built from scratch in **C++20**, **Vulkan 1.2+** (MoltenVK on macOS) and **SDL3**: infinite procedural terrain with biomes, survival gameplay (items, inventory, passive mobs), and server-authoritative multiplayer with a CPU-only dedicated server.

This file is an orientation map for contributors and coding agents. **Implementation detail lives in `docs/` — read the relevant page before changing a system, and keep it updated when you do.**

## Authoritative documentation

- [`docs/building.md`](docs/building.md) — dependencies, per-platform builds, run-time environment variables
- [`docs/engine-architecture.md`](docs/engine-architecture.md) — engine loop, chunks, streaming, terrain gen
- [`docs/simulation-render-contracts.md`](docs/simulation-render-contracts.md) — authoritative CPU world vs derived render boundary, ownership rules
- [`docs/gameplay-loop.md`](docs/gameplay-loop.md) — item registry, inventory, commands/results, entity rules, persistence
- [`docs/headless-runner.md`](docs/headless-runner.md) — `ft_vox_headless` CPU-only simulation runner (CLI, scripts, digest)
- [`docs/vulkan-graphics.md`](docs/vulkan-graphics.md) — Vulkan device path, pass graph, shaders, post
- [`docs/rendering-v2.md`](docs/rendering-v2.md) — rendering art direction, measurement rules, review budgets
- [`docs/terrain-generation.md`](docs/terrain-generation.md) — noise graphs, biome/block catalog, calibration
- [`docs/dedicated-server.md`](docs/dedicated-server.md) and [`docs/adr/authoritative-wire-protocol.md`](docs/adr/authoritative-wire-protocol.md) — multiplayer server and wire protocol
- [`docs/game-ui-migration.md`](docs/game-ui-migration.md) — native Game UI (menus, HUD, inventory) and Developer UI separation
- [`docs/visual-regression.md`](docs/visual-regression.md) — offscreen golden-image harness

## Source map (`src/`)

**Authoritative simulation — CPU-only `ft_vox_core` (no SDL/Vulkan/ImGui):**
- `Sim/` — `GameSimulation` facade: single owner of gameplay state; shared world (`VoxelWorld`, `TerrainGenerator`, `MobSystem`, `ItemEntitySystem`) plus per-player sessions (`PlayerController` + `Inventory`) indexed by `sim::PlayerId`
- `World/` — `VoxelWorld` (chunk residency/streaming, serialized edits, persistence), `WorldChunk` records, collision/mob query views, crash-safe saves
- `Items/` — item registry, `ItemStack` math, `Inventory`, dropped-item entity system
- `Entities/` — `MobSystem` passive mobs (cow/pig/sheep/chicken)
- `Physics/`, `Block/` — shared voxel collision solver, player controller, block traits
- `Core/` — render-independent contracts and CPU utilities (thread pool, telemetry)
- `Headless/` — `ft_vox_headless` deterministic runner; links only `ft_vox_core`
- `Chunk/` (dual-use, CPU-only files) — `TerrainGenerator.*`, `TerrainVegetation.cpp`, `VoxelPool.*`, `ChunkBorders.*`, `LightSample.hpp`, `BiomeRegionGrid.hpp`, `TerrainProfiles.hpp`, `TerrainEcology.hpp`, `Drainage*.hpp`, `Geology.hpp`, `Vegetation.hpp`

**Derived presentation and platform:**
- `Engine/` — main loop, SDL3 window/input; hosts `GameSimulation` (authoritative) + `RenderWorldBridge` (derived); native Game UI (`PlayerUi*`, `GameUi*`, `PlayerHud`) and ImGui `DeveloperUi` (F1, `--dev-ui`)
- `Renderer/` — `WorldRenderer` pass graph (Shadow → Opaque → Water → Sky → Post) and `RenderWorldBridge`, the renderer-owned derived projection of `VoxelWorld`
- `Vulkan/` — device/surface/swapchain, frames-in-flight, VMA resources, pipeline helpers
- `Chunk/` (dual-use, render-side files) — `Chunk.*`, `ChunkMeshing.cpp`, `ChunkLighting.cpp`, `ChunkGpu.cpp`, `ChunkEditing.cpp`, `ChunkPool.hpp`, `ChunkLightPool.hpp`, `ChunkLightHalo.hpp`, `ChunkMeshResult.hpp`, `ChunkMeshScratch.hpp`
- `Camera/` — camera

**Multiplayer:**
- `Network/` — versioned wire protocol, UDP transports, client-side prediction/reconciliation
- `Server/` — `ft_vox_server` dedicated server (CPU-only)
- `Hosting/` — in-game server hosting: child-process supervisor, local admin protocol, roles/credentials

## Build & test

Full instructions: [`docs/building.md`](docs/building.md). Essentials:

```bash
# Linux / macOS
./install_dep.sh
make
make test

# Windows (vcpkg)
.\build.ps1

# CPU-only configure (graphics stack not discovered; core + headless + server)
cmake -B build-cpu -DFT_VOX_GRAPHICS=OFF -DCMAKE_BUILD_TYPE=Release
cmake --build build-cpu -j && ctest --test-dir build-cpu --output-on-failure
```

- Tests: `make test`, or `ctest --output-on-failure` from the build dir
- Visual regression: `ctest -R VisualRegression --output-on-failure`; references regenerate only via `ft_vox_visual_tests --update-references`
- Multiplayer soak (CPU-only): `ctest --test-dir build-cpu -C Release -L multiplayer -V`
- Headless runner: `./build-vk/ft_vox_headless --seed 42 --ticks 600 --script tests/fixtures/sim-actions.txt`
- Opt-in gates: `-DFT_VOX_WARNINGS_AS_ERRORS=ON`, `-DFT_VOX_SANITIZERS=ON`, `-DFT_VOX_TSAN=ON`, `-DFT_VOX_LTO=ON`

## Conventions that are easy to get wrong

- **Sim/render boundary**: authoritative state (voxels, edits, residency, persistence, player, mobs, items) lives in CPU-only `ft_vox_core`; render state (meshes, light caches, GPU, visibility) is derived. Core headers must never include `Renderer/`, `Vulkan/`, `Camera/`, `Engine/`, SDL3 or ImGui — enforced by CTest `CoreIncludeGuard`. `ft_vox_headless` must stay graphics-free — enforced by `HeadlessDeps` and the configure-time link-closure assertion. Keep new CPU tests outside the `if(FT_VOX_GRAPHICS)` guards in `tests/CMakeLists.txt`.
- **Append-only ordinals**: `BiomeType`, `TextureType` and `items::ItemId` are append-only and save/wire stable (saves reference `ItemId`, never `TextureType`). When adding a block, keep the enum-string tables, `DeveloperUi::kBiomeColors`, `kBlockLayers`, the `ItemDefinition` and block→item/drop tables and their `static_assert`s aligned. A new per-face atlas variant must update **all three** pinned mappings together: `canonicalBlock` (`Items/ItemRegistry.cpp`), the render face remap (`blockTopFace`/`blockBottomFace`, `Renderer/MinecraftTextures.hpp`), and the `kFaceVariants` pin table in `tests/test_items.cpp`.
- **Voxel data**: flat `uint8_t` array per authoritative `WorldChunk` (`src/World/`); the render `Chunk` handle forwards to it. World constants in `src/utils.hpp` (`CHUNK_SIZE`, `WORLD_HEIGHT`).
- **Vulkan**: `VK_NO_PROTOTYPES` + volk; `GLM_FORCE_DEPTH_ZERO_TO_ONE`; never `vkUpdateDescriptorSets` mid-command-buffer (fixed sets or push constants); GPU upload / VMA destroy on the main thread after `waitIdle` (or deferred retirement).
- **Threading**: `ThreadPool` for terrain generation + meshing.
- **Shaders**: GLSL → SPIR-V offline (`glslc` / `glslangValidator`) under `ressources/shaders/vulkan/`.
- **Resources**: `ressources/`; `resourceRootPath()` (`src/utils.hpp`) anchors on the executable's directory when the full resource tree sits next to the binary, else falls back to `./ressources/`.
- **Terrain reference**: `docs/terrain-generation.md` is authoritative for noise graphs, the biome/block catalog, extension procedures and calibration.
