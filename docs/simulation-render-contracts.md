# Simulation / render contracts

This is the authoritative design note for the boundary between the
**CPU-owned simulation** (authoritative world + entities + players) and the
**derived render world** (meshes, lighting caches, GPU uploads, camera, debug
UI). It records the dependency direction, component ownership, the value
contracts in `src/Core/SimContracts.hpp` and the boundary enforcement gates
(`CoreIncludeGuard`, `HeadlessDeps`, the configure-time link-closure
assertion). All migration phases (Epics #204 / #223 / #245) have landed: this
document tracks the **current** architecture, not the migration history.
Phase-by-phase verification records are kept in `benchmarks/`.

Related documents:

- [`gameplay-loop.md`](gameplay-loop.md) — the authoritative gameplay model (items, commands, entities, persistence, replication readiness)
- [`headless-runner.md`](headless-runner.md) — the standalone simulation runner (CLI, scripts, digest, CPU-only build)
- [`engine-architecture.md`](engine-architecture.md) — engine loop, chunks, streaming, terrain gen
- [`vulkan-graphics.md`](vulkan-graphics.md) — Vulkan device path, pass graph, shaders
- [`terrain-generation.md`](terrain-generation.md) — noise graphs, biome/block catalog
- [`dedicated-server.md`](dedicated-server.md) + [wire ADR](adr/authoritative-wire-protocol.md) + [checkpoint ADR](adr/multiplayer-checkpoints.md) — the multiplayer authority built on these contracts (§14)

---

## 1. Authoritative vs derived

The simulation owns the **authoritative** state. Everything the renderer
consumes is **derived** from it and may be rebuilt, dropped, or recomputed
without changing the world.

| Authoritative (CPU-owned, must survive headless) | Derived (render-only, rebuildable) |
|---|---|
| Voxel occupancy / block types (`WorldChunk` voxel backing, owned by `VoxelWorld`) | Greedy-meshed vertex/index buffers |
| Sparse block edits + their logical revision (`WorldPersistence`, `ChunkEdit`) | Light/smoothed-light caches (`RenderWorldBridge::sampleSmoothedLightUnlocked`) |
| Player state: position, velocity, grounded, medium (`PlayerController`) | GPU uploads / staging / descriptor state |
| Mob state: position, velocity, AI, species (`MobSystem`) | Frustum/visibility culling, draw & shadow lists |
| Save identity: seed, generator version, world name, save revision (`WorldMeta`) | Camera, view/projection, render settings & timing |
| Terrain generation inputs (seed, biome/height/cave noise) | Debug UI panels, biome-map tiles, overlay highlights |
| Inventory: 36 slots + hotbar selection (`items::Inventory`) | Hotbar HUD / inventory screen presentation (`PlayerHud`, native screen), UI-local held stack |
| Dropped-item entities: id, stack, body, age, pickup delay + id allocator (`items::ItemEntitySystem`) | Item **render** snapshots (`ItemEntitySnapshot`), `ItemEntityRenderer` instances, atlas icon descriptors |
| Gameplay persistence: `inventory.state` (FTVI) + `items.state` (FTVJ) incl. the allocator high-water (`WorldPersistence`) | |
| | Mob **render** snapshots (`MobRenderState` = `sim::MobSnapshot`) |

The mob **simulation** state is authoritative; the per-frame
`MobRenderState` snapshot handed to `MobRenderer` is derived. The contracts
header names the snapshot type `sim::MobSnapshot` to make that direction
explicit.

---

## 2. Dependency arrows

### Current architecture

```
                 SDL3 / ImGui / Vulkan (volk, VMA)
                              │
                              ▼
        Engine.cpp/.hpp  ── owns ──►  WorldRenderer, DeveloperUi, ImGuiLayer,
        (graphical HOST: main loop,   VkContext/Swapchain/FrameContext,
         input mapping, camera,       Camera, RenderSettings
         pause/focus/benchmark policy,
         world-epoch barrier)
              │
              │ owns BOTH (simulation first, bridge second — the bridge
              │            is destroyed before the simulation)
              ├──────────────────────────────┐
              ▼                              ▼
        sim::GameSimulation ◄─ AUTHORITATIVE  RenderWorldBridge ─ DERIVED projection
        (CPU facade: owns TerrainGenerator,   │ references sim->world(),
         VoxelWorld, PlayerController 120 Hz, │ stamped with the sim's world
         MobSystem 60 Hz, Inventory +         │ epoch at attach; mesh/light
         ItemEntitySystem 60 Hz; lifecycle,   │ dispatch, GPU upload,
         spawn/restore, flight, commands      │ visibility, commit groups,
         incl. the player-aware placement     │ deferred GPU retire, light
         rule, value snapshots)               │ caches, debug trace
              │                               │
              │ owns                          ▼
              ▼                         Chunk  (GPU ranges, draw caches, mesh
        VoxelWorld                             payloads, light caches, dirty sections,
        (residency/streaming, logical          visibility) — forwards every voxel op
         edits + mirrors, gen workers,         to its bound WorldChunk
         WorldPersistence, voxel/border
         pools, WorldChunk records)
              │
              │ WorldChunk records
              ▼
        WorldCollisionView ◄── physics (CPU-only queries)
        WorldMobView ─wraps─► WorldCollisionView + TerrainGenerator
        (CPU-only mob seam: collision + surface; NO render light)
              │
              ▼
        ┌─────────────────────────────────────────────────────────────┐
        │  ft_vox_core  (CPU-only static library)                      │
        │  GameSimulation, VoxelWorld, WorldChunk, WorldCollisionView, │
        │  WorldMobView, VoxelPool, BorderPool, TerrainGenerator,      │
        │  TerrainVegetation, MobSystem, MobModel, WorldSave,          │
        │  WorldPersistence, Items (ItemRegistry, ItemStack,           │
        │  Inventory, ItemEntitySystem)                                │
        │  + Core/SimContracts.hpp, Core/ThreadPool.hpp,               │
        │    Core/WorkloadTelemetry.hpp                                │
        └─────────────────────────────────────────────────────────────┘
```

The derived item presentation hangs off the same arrow: the host fills
`ItemEntityRenderer` from the id-sorted `sim::ItemEntitySnapshot`s and the
hotbar HUD / inventory screen from `sim::InventorySnapshot` — rebuildable
views, never authoritative ([`gameplay-loop.md`](gameplay-loop.md) §7).

`ft_vox_core` depends only on GLM, FastNoise2 and `Threads::Threads` — **no**
SDL3, Vulkan, volk, VMA, ImGui or miniz, and never includes `Renderer/`,
`Vulkan/`, `Camera/`, `Engine/`, `ImGui*/` or `Network/`. The world event
stream (`WorldEvent`: Loaded / Unloaded / GenQueued / Generated / EditApplied)
is the CPU→render change channel: the bridge drains it on the main thread
right after each world call and keeps its render handle map in sync
(bind/unbind, generation render flags, edit invalidation). On construction the
bridge also projects any already-resident records, so it can attach to a live
world — the seam the graphical host uses after every world transition: the
fresh bridge is stamped with the simulation's `worldGenerationId()` epoch at
attach.

The collision seam is CPU-only: `WorldCollisionView` implements
`physics::VoxelCollisionWorld` directly over `VoxelWorld` (exact historical
semantics), and physics consumes it directly. Mobs run behind `GameSimulation`
over the CPU-only `WorldMobView`; derived entity light sampling stays on the
bridge (`sampleSmoothedLight`), consumed by the host AFTER the mob snapshot —
no path nests the world and render locks.

The arrow that matters: **render depends on simulation, never the reverse.**
The `Engine` host itself realizes the runtime layer; the headless runner
consumes the same facade directly — `ft_vox_headless` links only `ft_vox_core`,
and `FT_VOX_GRAPHICS=OFF` builds it without discovering the graphics stack at
all (§8, [`headless-runner.md`](headless-runner.md)).

---

## 3. Component ownership and coupling points

| Component | Location | Side | Current coupling |
|---|---|---|---|
| `Engine` | `src/Engine/Engine.cpp/.hpp` | Graphical host / adapter | Owns SDL window, Vulkan device/swapchain/frame, `WorldRenderer`, `DeveloperUi`, `ImGuiLayer`, `Camera`, `RenderSettings`, `ThreadPool`, `ChunkPool`, **and** `sim::GameSimulation` + `RenderWorldBridge` (the bridge references the sim's world and is destroyed before it). Maps SDL input to commands, owns the single suspension policy (`simulationSuspended`), the day-cycle presentation parameter and the world-epoch barrier (`resetWorldProjection`); `run()` is the documented 16-step frame orchestration. No authoritative gameplay state lives here. |
| `GameSimulation` | `src/Sim/GameSimulation.hpp/.cpp` | **Authoritative (CPU-only)** | Single owner of the authoritative gameplay state in two layers (§11): shared world authority (`TerrainGenerator`, `VoxelWorld`, `MobSystem` 60 Hz, `items::ItemEntitySystem` 60 Hz) + per-player sessions (`PlayerController` 120 Hz + `items::Inventory`, flight, selection, spawn/restore) indexed by `sim::PlayerId`; the local player anchors the legacy solo APIs as thin forwards. Explicit lifecycle, per-frame advance with plain values, read-only bounded snapshots (`PlayerSnapshot`, `MobSnapshot`, `WorldSnapshot`, `InventorySnapshot`, `ItemEntitySnapshot`). Gameplay commands (hotbar/inventory, `grantItems`, `breakBlock`, `dropFromSlot`, `placeSelectedBlock`, `raycastVoxel`) with explicit result vocabularies, actor-aware per-player forms (§12), and the player-aware placement query (`canPlaceVoxel`; hosts gate edits with it, `placeVoxel` does not call it). Render-free; in `ft_vox_core`. |
| `VoxelWorld` | `src/World/VoxelWorld.hpp/.cpp` | **Authoritative (CPU-only)** | Single owner of chunk residency/streaming, the deferred/coalesced logical-edit queue with border mirrors, generation worker publication, `WorldPersistence`, and the voxel/border backing pools. Render-free public API; publishes the `WorldEvent` change stream. In `ft_vox_core`; owned by `GameSimulation`. |
| `WorldChunk` | `src/World/WorldChunk.hpp/.cpp` | **Authoritative (CPU-only)** | The chunk record: voxel backing, occupancy metadata, border shell, persistent-edit map, `sim::ChunkIdentity` (generation + revision — the single source of the pair), lifecycle state, in-transit flag, per-column generation outputs. In `ft_vox_core`. |
| `RenderWorldBridge` | `src/Renderer/RenderWorldBridge.hpp/.cpp` | Derived (renderer-owned projection) | **References** the simulation-owned `VoxelWorld` (`world()`), never owns sim state. Keeps the render handle map, mesh/light dispatch, GPU uploads, commit groups, visibility, light-cache intent + sampling, deferred GPU retirement, debug trace. Drains the world event stream and projects already-resident records on attach. Stamped with the host's world epoch (`worldGenerationId()`) at attach. |
| `Chunk` | `src/Chunk/Chunk.hpp` | Derived (render handle) | GPU arena ranges, draw caches, pending mesh payloads, entity light caches, dirty sections, visibility. Binds to a `WorldChunk` (world-owned in game; privately owned for standalone tests/tools) and forwards every voxel read/write. The bridge's per-chunk render record. |
| `WorldCollisionView` | `src/World/WorldCollisionView.hpp` | **Authoritative query seam (CPU-only)** | Implements `physics::VoxelCollisionWorld` over `VoxelWorld` with the exact historical collision semantics (scoped shared lock, 16-entry cache, boundary envelope, unknown cells, pending-edit overlay). In `ft_vox_core`. |
| `WorldMobView` | `src/World/WorldMobView.hpp` | **Authoritative mob seam (CPU-only)** | Implements `entities::MobWorld` over `WorldCollisionView` + `TerrainGenerator`; `surface()` keeps the exact biome + grass eligibility scan. Derived entity light sampling is NOT here (the host samples the bridge after the mob snapshot). In `ft_vox_core`'s include closure. |
| `DeveloperUi` + native Game UI | `src/Engine/DeveloperUi.*`, `GameUiSample.*`, `PlayerHud.hpp` | Derived | Developer-console panels (hosting `DebugUI/`) + native player screens; read sim snapshots + render settings + `WorldPersistence::Status` via plain frame/view structs. Biome-map requests/results are validated against the world generation + seed. `PlayerHud` draws the live hotbar from the solo sim snapshot or the confirmed private remote inventory; the native inventory screen (`GameUiInventoryScreen.cpp` + `InventoryUi.hpp`) plans whole/half gestures and emits one Engine command per completed gesture — snapshot-only presentation, UI-local held stack discarded on close. Render/UI-only. |
| `WorldPersistence` / `SaveService` | `src/World/WorldPersistence.*` | **Authoritative (CPU-only)** | Save facade + async I/O worker; **owned by `VoxelWorld`** (not by any GPU-coupled manager). Gameplay state files `inventory.state` (FTVI) + `items.state` (FTVJ, incl. the entity-id allocator high-water) follow the exact `WorldSave` discipline (atomic writes, strict validation, missing-fresh/corrupt-loud); the collection is committed as generation-based checkpoints (§10). In `ft_vox_core`. |
| `MobSystem` | `src/Entities/MobSystem.*` | **Authoritative (CPU-only)** | Fixed-step 60 Hz passive mobs over `entities::MobWorld`. In `ft_vox_core`; owned by `GameSimulation`. `MobRenderState` snapshots are derived. |
| `items::Inventory` | `src/Items/Inventory.*` | **Authoritative (CPU-only)** | Fixed 36-slot container (hotbar 0..8) + selected hotbar index; deterministic slot operations with `items::ItemResult` codes; trivially copyable, no heap churn. Owned by `GameSimulation`; mutations through commands only; `restore` is a lifecycle-only persistence seam. In `ft_vox_core`. |
| `items::ItemEntitySystem` | `src/Items/ItemEntitySystem.*` | **Authoritative (CPU-only)** | Dropped-item entities on the `MobSystem` pattern: fixed 60 Hz step, gravity + `physics::move` through `WorldCollisionView`, pickup-delay + proximity auto-pickup (hotbar-first, partial remainder stays), age despawn + population cap (oldest-first), monotonic never-reused id allocator (high-water persisted), id-sorted bounded snapshots + bounded spawn/remove event stream. Owned by `GameSimulation`; `restore` is lifecycle-only. In `ft_vox_core`. |
| `ItemEntityRenderer` | `src/Renderer/ItemEntityRenderer.*` | Derived (renderer-owned) | One shared atlas-textured unit cube, one instanced indexed draw for the frustum-culled visible population (bounded by the sim cap); host-side previous/current interpolation, per-instance atlas layer + bridge-sampled local light; receives directional shadows, casts none; recorded in the opaque pass after mobs; holds no authoritative state (epoch-barrier reset). |
| `PlayerController` | `src/Physics/PlayerController.hpp` | **Authoritative (CPU-only)** | Fixed-step 120 Hz swept-collision player over `physics::VoxelCollisionWorld`. Header-only; in core's include closure; owned by `GameSimulation`. |
| `TerrainGenerator` | `src/Chunk/TerrainGenerator.*` | **Authoritative (CPU-only)** | FastNoise2 biomes/height/caves/vegetation. In `ft_vox_core`. Referenced by `VoxelWorld` (seed + generator version = world identity); **owned by `GameSimulation`**. |

The critical inversions hold: `WorldPersistence` (authoritative) is owned by
`VoxelWorld`, not by a GPU-coupled manager; the derived render pipeline lives
in the renderer-owned `RenderWorldBridge`, which only *references* the world;
the player/mob simulation plus the authoritative world are owned by the
CPU-only `GameSimulation` facade; and the graphical `Engine` is a pure host —
commands in, snapshots out, no authoritative gameplay state, a single
suspension policy and an explicit world-epoch barrier. **No temporary
migration adapters remain** (§10). Headless consumers can open, edit, flush,
close and reopen a world with no renderer (`test_voxel_world`) and drive a
full simulation with no camera or renderer (`test_game_simulation`) — both
link only `ft_vox_core`; the bridge attach/detach/reattach boundary (epoch
stamp included) is covered by `test_render_bridge`, the host's epoch barrier
by `test_engine_reload`.

---

## 4. The CPU-only library: `ft_vox_core`

A named CMake **static library** holding the translation units that compile
independently of the renderer:

```
src/World/WorldSave.cpp
src/World/WorldCheckpoint.cpp
src/World/WorldPersistence.cpp
src/World/WorldChunk.cpp
src/World/VoxelWorld.cpp
src/World/VoxelWorldPlayerStreaming.cpp
src/Chunk/TerrainGenerator.cpp
src/Chunk/TerrainVegetation.cpp
src/Chunk/VoxelPool.cpp           (authoritative backing pool)
src/Chunk/ChunkBorders.cpp        (authoritative backing pool)
src/Entities/MobSystem.cpp
src/Entities/MobModel.cpp
src/Sim/GameSimulation.cpp        (authoritative simulation facade)
src/Sim/Expedition.cpp            (High Trail expedition contracts; see docs/high-trail.md)
src/Items/ItemRegistry.cpp        (item catalog + block mappings)
src/Items/ItemStack.cpp           (pure stack math)
src/Items/Inventory.cpp           (36-slot container)
src/Items/ItemEntitySystem.cpp    (dropped item entities)
```

`src/Core/ThreadPool.hpp` and `src/Core/WorkloadTelemetry.hpp` live in
`src/Core/` (relocated out of `Engine/` so the world can use them).

Public properties (propagate to every consumer):

- `target_include_directories(... PUBLIC src/)`
- `target_compile_definitions(... PUBLIC GLM_FORCE_DEPTH_ZERO_TO_ONE GLM_ENABLE_EXPERIMENTAL)`
- `target_link_libraries(... PUBLIC glm FastNoise2 Threads::Threads)`
- Release codegen matches the **game target** (`/O2` MSVC, `-O3` elsewhere,
  `-march=native` on non-Apple). This is a **same-target** claim: the CPU test
  targets compile these sources with their own flags, so cross-target
  bit-identity is **not** guaranteed (FMA contraction can differ on Linux).
  `FT_VOX_PORTABLE_FP` selects the canonical shared flag set (no
  `-march=native`, `-ffp-contract=off` / `/fp:precise`) for cross-machine
  digest comparison; the default codegen is unchanged. See
  [`headless-runner.md`](headless-runner.md) §2/§5.

The game executable compiles `FT_VOX_GAME_SOURCES = FT_VOX_SOURCES −
FT_VOX_CORE_SOURCES` and links `ft_vox_core` **first**, then the existing
`FT_VOX_COMMON_LIBS` (SDL3, glm, FastNoise2, miniz, volk, VMA, Threads) — the
core TUs are compiled exactly once, with no duplicate symbols.

**Deliberately excluded** — two distinct categories (the include guard, §6,
enforces both):

- **Render-coupled — never:** `Chunk`, `ChunkGpu`, `RenderWorldBridge`, and
  everything under `Renderer/`, `Vulkan/`, `Camera/`, `Engine/`, `ImGui*/`,
  `Network/`. (The authoritative voxel state lives in `WorldChunk`; `Chunk`
  itself remains a render handle.)
- **Render-derived — never (bridge-owned visual work):** `ChunkLightPool`,
  `ChunkLightHalo`, `ChunkPool`, `ChunkMeshResult`, `ChunkMeshScratch`. These
  do not touch GPU/platform APIs (they include std/glm/`utils.hpp` plus core
  contracts such as `Core/SimContracts.hpp` / `Chunk/LightSample.hpp`) but are owned by the
  render-side `RenderWorldBridge`: meshing, light caches and draw visibility
  are visual-only work a headless world never schedules. (`VoxelPool` is in
  the core because it is authoritative backing, not derived.)

`ChunkBorders` is CPU-only and inside the core closure
(`TerrainGenerator.hpp` includes it); it is **not** excluded. The Vulkan/visual
test targets still compile the core sources directly and do **not** link
`ft_vox_core` (chunk test targets additionally compile `FT_VOX_WORLD_SOURCES`).

### `EngineDefs.hpp` — render-side, not split

`src/Engine/EngineDefs.hpp` is render-coupled: `ShaderParameters`
(atmosphere/lighting/water), `RenderSettings` (render distance, visibility,
VSync, streaming budgets), `RenderTiming`, `GraphicsQualityPreset` /
`PostProcessSettings`, `VoxelHighlight` and the atmosphere derivation helpers.
It is included by `Chunk.hpp`, `RenderWorldBridge.hpp` and the renderer. **No
core header includes it** — the include guard (§6) forbids `Engine/` and
passes. The simulation types the core needs (tick rates, `PlayerController`,
`MobSettings`, save types) live in render-free `Physics/`, `Entities/`,
`World/` headers.

The simulation-side streaming settings live in `WorldStreamSettings`
(`World/VoxelWorld.hpp`): the render-free subset (`maxRenderDistance`,
`minRenderDistance`, `streamFrontBias`); the adapter converts `RenderSettings`
into it and the per-call integer budgets stay with the host's frame pacing.
`GameSimulation` takes plain values only (elapsed time, `sim::PlayerCommand`,
observer point, available radius) and exposes `entities::MobSettings` without
any `Camera`/`RenderSettings` type; the per-second budgets and the day-cycle
presentation parameter remain host-side.

### CPU-only test targets

Each of these links **only** `ft_vox_core` (transitively glm, FastNoise2,
Threads) and passes without initializing a GPU or SDL window:

| Test target | CTest | Proves |
|---|---|---|
| `tests/test_core_contracts.cpp` | `CoreContracts` | the contracts header compiles/links standalone |
| `tests/test_voxel_world.cpp` | `VoxelWorld` | headless world lifecycle, per-seed byte identity, mirrors, deferred/coalesced edits, collision semantics, save contracts (211 checks) |
| `tests/test_game_simulation.cpp` | `GameSimulation` | fixed-seed determinism, physics/mob fixtures, reload + restore, 120/60 Hz rates, bounded snapshots |
| `tests/test_items.cpp` | `Items` | registry invariants, stack-math edges, inventory edges |
| `tests/test_gameplay.cpp` | `GameplayLoop` | command result matrices, break→drop→pickup→place, raycast parity, save/reload restore |
| `tests/test_player_sessions.cpp` | `PlayerSessions` | §11 session isolation and solo bit-identity |
| `tests/test_actor_interactions.cpp` | `ActorInteractions` | §12 contention, shared pickup, actor-aware targeting |
| `tests/test_player_streaming.cpp` | `PlayerStreaming` | §13 union residency |

`inventory.state` / `items.state` format coverage (round trips, corruption
taxonomy, atomic-write hygiene) lives in `tests/test_world_save.cpp`
(CTest `WorldSave`); `tests/test_engine_reload.cpp` (CTest `EngineReload`)
pins the presentation epoch reset; `tests/test_visual_regression.cpp` holds
the `item_entities` offscreen scene.

---

## 5. Value contracts: `src/Core/SimContracts.hpp`

A small, render-independent header in namespace `sim` defining **plain values
plus the existing abstract sampling seam** (`WorldQuery` =
`physics::VoxelCollisionWorld`). No services, no `std::function` DI, no event
bus.

| Contract | Alias / definition | Backing type |
|---|---|---|
| Tick rates | `kPlayerTickHz = 120.0`, `kMobTickHz = 60.0` | `static_assert` pins `PlayerController::fixedStep == 1/120` |
| Player command | `sim::PlayerCommand` | `physics::PlayerInput` |
| World query | `sim::WorldQuery` | `physics::VoxelCollisionWorld` |
| Voxel medium / cell | `sim::VoxelMedium`, `sim::VoxelCell` | `physics::Medium`, `physics::Cell` |
| Availability vocabulary | `sim::VoxelAvailability{Unknown,Loaded}`, `availabilityOf(cell)` | maps `Cell.available` |
| Sim body / query stats | `sim::SimBody`, `sim::QueryStats` | `physics::Body`, `physics::QueryStats` |
| Revision identity | `sim::ChunkIdentity{chunkX,chunkZ,generation,revision}` | physical incarnation + logical content pair |
| Voxel edit | `sim::VoxelEdit` | `worldsave::ChunkEdit` |
| World identity | `sim::WorldIdentity` | `worldsave::WorldMeta` |
| Mob render snapshot | `sim::MobSnapshot` | `entities::MobRenderState` (derived) |
| Entity id | `sim::EntityId` | `entities::EntityId` (`uint64_t`) |

The header includes only `Physics/VoxelCollision.hpp`,
`Physics/PlayerController.hpp`, `Entities/MobTypes.hpp`, `World/WorldSave.hpp`
and `<cstdint>` — all inside the CPU-only include closure.

`ChunkIdentity` carries the **generation** (physical incarnation, bumped on
pool recycle) and **revision** (logical content, bumped on edit) as a pair so
stale edits/snapshots can be rejected after a chunk is recycled.

**Single source:** `MeshBuildResult` (`Chunk/ChunkMeshResult.hpp`) holds a
`sim::ChunkIdentity` stamped at dispatch from the `WorldChunk` record — no
duplicate generation/revision pair. `Chunk::meshGeneration()/meshRevision()/
chunkIdentity()` forward to the record; `publishMeshResult` validates against
it, and `test_render_bridge` asserts a stale-generation result is discarded
back to its pool.

### Item domain: `src/Items/`

The gameplay loop (break → drop → pickup → inventory → place) needs an item
vocabulary **stable for saves and future replication**, independent of the
render-atlas `TextureType` enum. `sim::GameSimulation` is the single owner of
the inventory; the loop is closed inside the simulation and persisted (§10).

| Contract | Definition | Notes |
|---|---|---|
| Item identity | `items::ItemId : uint16_t` | append-only registry ordinals (1..`kItemCount`), `None = 0` sentinel; saves/wire reference `ItemId`, never `TextureType` |
| Stack | `items::ItemStack{item,count}` | 4-byte plain value; **canonical empty** `{None,0}` — every operation normalizes drained stacks to it (byte-equal determinism) |
| Results | `items::ItemResult` | `Ok / Partial / Full / InvalidSlot / EmptyStack / InvalidItem / ItemMismatch / NotPlaceable / IdExhausted / InvalidPlayer` — the command/rejection vocabulary (append-only; `IdExhausted` refuses a drop needing a fresh entity id WITHOUT consuming inventory — break answers the distinct `BreakResult::IdExhausted` before the world edit) |
| Catalog | `items::ItemDefinition{id,name,maxStack,placeableBlock}` | one static table, one block item per breakable/placeable block; `static_assert`s pin ordinal/name/placeable alignment |
| Block mappings | `itemForBlock / dropForBlock / isBreakableBlock` | total over the atlas; face variants alias their canonical block; explicit drop table: `STONE→COBBLESTONE`, grass block→`DIRT`, leaves/ores→themselves, `BEDROCK` unbreakable, `WATER`/`LAVA` not breakable by hand |
| Stack math | `mergeStacks / splitStack / splitHalf / transferStack / makeStack` | pure functions, explicit results, no heap; odd half-split takes the **larger** half (ceil) |
| Container | `items::Inventory` | fixed 36 slots (hotbar 0..8), selected hotbar index, deterministic `addStack` (hotbar-first) / `removeCount` / `moveStack` / `swapStacks` / `splitStack` / `setSelectedSlot`; trivially copyable |
| Grammar seam | `items::parseItemId` | the `textureTypeString` token discipline (case/space/hyphen-insensitive `UPPER_UNDERSCORE` or numeric ordinal), reused by the headless grammar |

Dependency rule: `ItemTypes.hpp` is std-only; the rest of the module includes
`utils.hpp` (the `TextureType` catalog) + std. The render-side face remapping
(`Renderer/MinecraftTextures.hpp`) is deliberately **not** included — the
registry owns its own variant→canonical mapping (`canonicalBlock`), pinned row
by row by `test_items` (`kFaceVariants`). The two mappings cannot be
cross-checked automatically, so a new per-face atlas variant must update
**all three together**: `canonicalBlock`, the render
`blockTopFace`/`blockBottomFace` remap, and the `kFaceVariants` pin table (the
`AGENTS.md` item-registry convention names them). The headers/TUs are guarded
roots of `CoreIncludeGuard` (§6).

---

## 6. Include-chain guard

`tests/check_core_includes.py` (Python 3 stdlib only) performs a DFS over the
transitive `#include` graph of the CPU-only public headers and core TUs and
fails on any forbidden edge:

- **Forbidden directories:** `Renderer/`, `Vulkan/`, `Camera/`, `Engine/`,
  `ImGui/`, `ImGuiFileDialog/`, `Network/`.
- **Chunk/ allowlist (fail-closed):** only the 12 known CPU-only headers
  `LightSample.hpp`, `ChunkBorders.hpp`, `VoxelPool.hpp`, `StreamHelpers.hpp`,
  `BiomeRegionGrid.hpp`, `TerrainGenerator.hpp`, `TerrainProfiles.hpp`,
  `TerrainEcology.hpp`, `Drainage.hpp`, `DrainageSamples.hpp`, `Geology.hpp`,
  and `Vegetation.hpp` may be
  reached. Every other Chunk/ header is a violation, in one of two categories:
  - **Render-coupled — never:** `Chunk.hpp` (pulls
    Vulkan/VMA/Engine/Renderer headers transitively; decoupled from both
    `Camera` and `SDL3`, enforced by `tests/check_core_includes.py`). `ChunkManager.hpp` /
    `ChunkCollisionView.hpp` / `ChunkMobWorld.hpp` are removed; the CPU mob
    seam is `World/WorldMobView.hpp`.
  - **Render-derived — never (bridge-owned visual work):** `ChunkLightPool.hpp`,
    `ChunkLightHalo.hpp`, `ChunkPool.hpp`, `ChunkMeshResult.hpp`,
    `ChunkMeshScratch.hpp` (CPU-only but owned by the `RenderWorldBridge`).

  An unlisted Chunk/ header fails as **unclassified** until someone classifies
  it, so a future render-side header cannot slip through unnoticed.
- **Forbidden external headers:** SDL/SDL3, `vulkan/`, `volk.h`,
  `vk_mem_alloc.h`, imgui, glad/GL/GLFW, boost, miniz.

On violation it prints the full include chain and exits non-zero. Registered as
CTest `CoreIncludeGuard`; Python 3 is **REQUIRED** whenever `BUILD_TESTING` is
ON. Run manually:

```bash
python3 tests/check_core_includes.py --verbose
```

The guarded roots are the contracts header, the Core headers
(`ThreadPool`, `WorkloadTelemetry`), the facade (`Sim/GameSimulation.hpp/.cpp`),
every core TU/header (`WorldSave`, `WorldPersistence`, `WorldChunk`,
`VoxelWorld`, `WorldCollisionView`, `WorldMobView`, `TerrainGenerator`,
`TerrainVegetation`, `VoxelPool`, `ChunkBorders`, `MobSystem`, `MobModel`,
`VoxelCollision`, `PlayerController`, `BlockPhysics`, `MobTypes`, `LightSample`)
and the item domain (`Items/ItemTypes.hpp`, `Items/ItemRegistry.hpp/.cpp`,
`Items/ItemStack.hpp/.cpp`, `Items/Inventory.hpp/.cpp`,
`Items/ItemEntitySystem.hpp/.cpp`).

---

## 7. Migration status

All Epic #204 (phases A–G), Epic #223 (phases A–G) and Epic #245 (A1–A3)
migration phases have **landed**; no temporary migration adapters remain
(§10). Phase checkpoints, gates and verification evidence are historical
records kept in `benchmarks/` (`issue-205-pre-refactor.md` through
`issue-230-closure.md`) and the epic docs ([`gameplay-loop.md`](gameplay-loop.md),
[`headless-runner.md`](headless-runner.md), [`multiplayer-closure.md`](multiplayer-closure.md)).

---

## 8. Build-system dependency scoping

`ft_vox_core` itself needs only GLM, FastNoise2 and `Threads::Threads`. The
`FT_VOX_GRAPHICS` CMake option (default ON) scopes every graphical discovery
in `cmake/Dependencies.cmake`; with `FT_VOX_GRAPHICS=OFF` **none of the calls
below runs at all**, so the CPU library + headless runner + CPU tests build on
a machine with no Vulkan SDK / SDL3 / shader toolchain:

| Dependency | Call | Needed by `ft_vox_core`? | Scoped by `FT_VOX_GRAPHICS` |
|---|---|---|---|
| Vulkan loader/headers | `find_package(Vulkan REQUIRED)` | No | Yes |
| volk | CONFIG / FetchContent | No | Yes |
| SDL3 | CONFIG / pkg-config / FetchContent | No | Yes |
| Shader compiler (`glslc` / `glslangValidator`) | probe | No | Yes |
| Vulkan Memory Allocator | CONFIG / header / FetchContent | No | Yes |
| miniz | CONFIG / FetchContent | No | Yes |

The shader targets, the game executable and every graphical test target are
likewise wrapped in `if(FT_VOX_GRAPHICS)`. The CPU-only configuration is
verified by the `CpuOnlyBuild` CTest (separate clean configure/build/test) and
the `HeadlessDeps` guard (include closure + link artifacts + cache discovery).
See [`headless-runner.md`](headless-runner.md) §2.

---

## 9. Invariants and non-goals

**Invariants (must hold):**

- Player simulation fixed step **120 Hz**; mob simulation fixed step **60 Hz**.
  Fixed stepping stays internal to the controllers; `maxSteps` catch-up remains
  bounded.
- Direct C++ calls and existing data layouts in tight loops (collision,
  meshing, terrain). No virtualized per-voxel hot path beyond the existing
  `VoxelCollisionWorld` seam.
- Authoritative state is CPU-owned and render-independent; derived state is
  rebuildable.
- Terrain determinism, save format and sparse-override semantics unchanged.

**Non-goals:**

- No universal `IService` / `std::function` dependency injection, no event bus.
- No new ECS; gameplay features live in the simulation facade.
- No renderer-quality, terrain, save-format, input or UI changes driven by
  the boundary itself.
- No requirement of bitwise-identical pixels across GPUs.
- No premature move of GPU-coupled classes into the CPU library.

---

## 10. World ↔ renderer boundary contracts

### Ownership split

| Authoritative → `VoxelWorld` / `WorldChunk` (CPU-only) | Derived → `RenderWorldBridge` / `Chunk` (render) |
|---|---|
| Chunk record map + active list, load queue, streaming footprint/state, unload scan | Render handle map (`Chunk*` bound 1:1 to records), visibility, draw/shadow lists |
| `VoxelPool` + `BorderPool` backing, record pool (pointer-stable) | `ChunkPool` (render handles), `MeshResultPool`, `ChunkLightPool`, `LightHaloPool` |
| Deferred logical-edit queue: coalescing per (record, coord, kind), target+mirror groups, generation-stamped staleness drop, UNLOADED/in-transit deferral | Geometric commit groups (atomic GPU publication of border-coupled meshes), section dirty masks, `meshNeedsUpdate`, GENERATED/MESHED scheduling |
| Terrain worker dispatch + completion publication, saved-override re-application | Mesh/light worker dispatch, GPU upload phases, deferred GPU retirement |
| `WorldPersistence` (open/close/flush/capture, desired/durable state machine, failure/busy semantics) | Light-cache intent/residency, smoothed-light sampling, chunk lifecycle debug ring |
| `sim::ChunkIdentity` (generation + revision) — single source | `MeshBuildResult.identity` / `GpuReplacement` stamps (captures validated at publish) |

`Chunk` keeps its historical public surface but forwards every voxel
read/write to its bound `WorldChunk`; standalone chunks (tests/tools) own a
private record created lazily on first standalone use. `Chunk::reset` acts on
the active record (a bound reset keeps the coordinate so the world's map
cannot desync); pool acquire/release only ever see unbound handles.

### The world event stream (CPU → render change channel)

`VoxelWorld` emits main-thread `WorldEvent`s — `Loaded`, `Unloaded`,
`GenQueued`, `Generated`, `EditApplied`, `ReplicaChanged` — drained via `takeEvents()`. The
bridge drains immediately after each world call and:

- **Loaded** → acquire a render handle, bind it to the record, register it (coordinate-only handler);
- **Unloaded** → unbind, remove, park for frame-aware GPU retirement (coordinate-only handler);
- **Generated** → publish the render flags (`meshNeedsUpdate`, full dirty
  mask) + cross-chunk light-arrival invalidation;
- **EditApplied** → section invalidation + GENERATED re-arm + light-aware
  neighbor dirtying;
- **ReplicaChanged** → invalidate projection state for replicated chunk updates.

The stream is bounded (16384 events) so a headless consumer that never drains
cannot grow it without limit; at capacity, `emitEvent()` drops the oldest event
and increments the drop counter (logged without automatic full projection
resync). Headless consumers may ignore the stream entirely. Because the world does
not re-emit `Loaded` for already-resident records, the bridge's constructor
also projects the current residency (`attachToWorld`) — the seam the graphical
host uses to attach to a running `GameSimulation`.

**Border shells follow the render consumer (issue #602).** Only meshing reads
`ChunkNeighborBorders`, so `VoxelWorld::setRenderConsumer()` decides whether
they outlive generation. The bridge sets it for its lifetime. Without a consumer
(headless runner, dedicated server) each shell returns to the `BorderPool` when
its terrain is published, and an edge edit emits its mirror event without
building a shell on the neighbor. A bridge attached later gets shells rebuilt
from resident neighbors by `ensureShellPopulated()` at mesh dispatch; such a
rebuild reads AIR for missing neighbors and diagonal corners, unlike a generated
shell. A graphical host that generates terrain before creating its bridge (the
local-world menu) therefore sets the consumer first. `takeEvents()` also has a
buffer-reuse overload (`takeEvents(std::vector<WorldEvent>&)`) that **appends**
into the caller-owned vector (identical events and order to the return-by-value
drain); the bridge uses it with one persistent drain buffer. The per-call
drain points are ordering-critical and kept.

### Publication ordering (preserved exactly)

`RenderWorldBridge::processFinishedJobs()` stages the pump so the ordering
holds: **(1)** world generation publication → **(2)** render mesh/light
publication (the superseded-by-edit checks still see the pending queue) →
**(3)** `applyPendingEdits()` → render edit invalidation. The persistence
durability barrier is provided by `drainAsyncJobsForPersistence()` /
`closeWorld()`, which quiesce render and world jobs together before the world
captures/flushes/shuts down; a failed flush or stranded edits keep persistence
OPEN and retryable. Ownership of the close is split: the bridge destructor and
`closeWorld()` only **quiesce derived work**; the **host** closes authoritative
persistence (`Engine::~Engine` calls `VoxelWorld::forceCloseWorldForShutdown`,
`~VoxelWorld` is the final safety net) — the bridge never closes a world it
only references. On attach, `bindRecord` also **re-arms a stale `MESHED` claim**
to `GENERATED`: a projected record's geometry lived on the previous bridge's
handles, so a fresh handle must rebuild it.

### Voxel snapshots (issue #599)

`WorldChunk::snapshotVoxels()` returns a `VoxelSnapshot`: an O(1) pin on the
record's pooled `VoxelStorage` plus the occupied-section mask at that moment.
Mesh and light-cache dispatch capture the 8 neighbors this way
(`LightHaloSnapshot`), and the worker does the strided halo copy.

- **Immutable while pinned.** Every in-place write goes through the record. If
  its block is pinned, the record first moves to a private block: `setVoxel()`
  copies the content, a full replacement (generation, replica image) does not.
  A released block returns to the pool's free list only after its last snapshot.
- **Threads.** Only the record's owner thread pins, writes and releases the
  lease, so a pin count it reads as zero cannot rise before its write. Any
  thread may release a snapshot; that release synchronizes with the owner's
  next check.
- **Unpublished generation is never captured.** The generation worker sets
  `GENERATED` before it applies saved overrides. Until the owner publishes the
  record (`isTerrainPublished()`), it contributes AIR, and its arrival dirties
  the neighbors.
- **Staleness is unchanged.** A capture holds dispatch-time content.
  Generation/revision stamps and dirty masks still decide whether a result is
  published or rebuilt; a copy-on-write does not bump the revision.
- **Lifetime.** Snapshots must be released before the `VoxelPool` dies. Jobs
  drop theirs before decrementing the pending counter that teardown waits on.
- **Halo memory.** A worker borrows a `ChunkLightHalo` only while its job runs,
  so `LightHaloPool` is bounded by the worker count, not by queued jobs.

### Locks

The world `shared_mutex` guards authoritative state; the bridge render
`shared_mutex` guards the handle map and light caches. `WorldCollisionView`
holds the world lock for its lifetime (scoped-view contract: no edits/unloads
during a view). No path nests the world → render acquisition: `WorldMobView`
holds only the world lock, and the host samples entity light from the bridge
(`sampleSmoothedLight`, render lock only) AFTER the mob snapshot returns. Mesh
dispatch still acquires render → world (via `ensureShellPopulated`). Every
acquisition remains main-thread-only; workers take only the completion-queue
and pool mutexes. Revisit the lock order before threading either path.

### No temporary migration adapters remain

The derived render pipeline lives in the renderer-owned `RenderWorldBridge`,
which references (never owns) the world; the temporary `ChunkManager` render
adapter and the `ChunkCollisionView` light wrapper are **removed** — physics
consumes `WorldCollisionView` directly, and the light-sampling seam is
`sampleSmoothedLight` on the bridge. The temporary `ChunkMobWorld` mob adapter
is **removed** — mobs run behind `GameSimulation` over the CPU-only
`WorldMobView`, and derived entity light sampling stays on the bridge,
sampled by the host after the mob snapshot (headless snapshots leave
`localSkylight` unassigned, < 0). `Chunk` is the bridge's per-chunk render
record; the authoritative `WorldChunk` is unaffected.

### The simulation facade contract

`sim::GameSimulation` (`src/Sim/GameSimulation.hpp/.cpp`, in `ft_vox_core`)
is the single owner of authoritative gameplay state (§3, §11). Its contract:

- **Commands in, snapshots out.** The host supplies plain values (elapsed
  time, `sim::PlayerCommand`, observer/interest point, available radius,
  suspension flags) and consumes bounded read-only values (`sim::PlayerSnapshot`,
  `sim::MobSnapshot` = `entities::MobRenderState`, `sim::WorldSnapshot`,
  `sim::InventorySnapshot`, `sim::ItemEntitySnapshot`). No Camera,
  RenderSettings, SDL, Vulkan or ImGui type appears in the API (the include
  guard proves it).
- **Policy stays with the host.** Pause/focus/benchmark decisions are the
  graphical host's; the simulation implements suspension semantics only
  (accumulators cleared, previous/current synced, no catch-up burst) — the
  authoritative `mobsEnabled` gameplay toggle is the one sim-side suspension
  input (see the host contract below). SDL
  key/mouse → command mapping stays in the Engine. Flight is host-driven
  (`setPlayerPosition` follows the authoritative body).
- **Lifecycle is explicit and refusable.** `initialize` → terrain bootstrap
  (bridge `generateInitialArea` graphically, `bootstrapTerrain` headlessly) →
  `finalizePlayerSpawn` (validated restore or surface spawn). `reload` returns
  false and keeps the OLD world authoritative when the persistent close is
  refused; `savePlayerState(yaw, pitch)` is the full gameplay capture;
  `shutdown` is the unconditional destructor-only close.
- **Publication ordering is preserved.** The simulation does not pump the
  world inside `advancePlayer`/`advanceMobs`/`advanceItems`; `pumpWorld()` is
  the headless-only publication seam. Graphical voxel edits go through the
  bridge (event drain + commit groups); `GameSimulation::placeVoxel/deleteVoxel`
  are the render-free path with the same world semantics.
- **Day/night is presentation.** `ShaderParameters.dayTime` is advanced by the
  graphical host (pause gates it host-side); it is NOT authoritative world
  time.

### The graphical host contract

- **`Engine::run` is the documented frame orchestrator**: sixteen numbered
  steps (events → viewport → acquire → frame clock → benchmark → player
  simulation → day cycle → streaming → mobs → items (9b) → highlight → frame
  slots → ImGui → UBO → record → present → telemetry), with cohesive blocks
  extracted into named steps (`tickMobs`, `tickItems`, `updateFrameUniforms`,
  `recordFrame`, `updateWindowTitle`). Acquire stays BEFORE the simulation
  steps so WSI stalls never feed gameplay.
- **One suspension policy.** `Engine::simulationSuspended()` = paused ||
  unfocused || benchmark-active; the host decides WHEN and the simulation
  implements the freeze semantics only (accumulators cleared, previous/current
  synced, no catch-up burst). The one sim-side exception is the authoritative
  `mobsEnabled` gameplay toggle: `advanceMobs` runs with
  `suspended || !mobsEnabled` — disabled mobs never populate/step
  (commands-only mutation).
- **No gameplay logic in the host.** Targeting (`sim::raycastVoxel`),
  break/drop rules, hotbar consumption, pickup and the player-aware placement
  rule (`GameSimulation::canPlaceVoxel` — a **pure query**: `placeVoxel` does
  not call it; hosts gate edits with it) all live in the simulation. The
  Engine/bridge keep only input mapping, presentation, publication (event
  drain + commit groups) and host policy.
- **World-epoch barrier.** Every authoritative world transition runs
  `Engine::resetWorldProjection()` BEFORE detaching the old bridge: it drops
  the draw/shadow lists, mob and item presentation states, block highlight,
  upload budget, UI biome cache and biome map. The simulation bumps
  `worldGenerationId()` and the replacement bridge is stamped with that epoch
  at attach. The bridge destructor quiesces in-flight jobs against the
  still-live old world; a refused persistence close aborts the reload with the
  world intact.

### Gameplay contracts (boundary shape)

The gameplay rules themselves are specified in
[`gameplay-loop.md`](gameplay-loop.md) (authoritative); this note records only
their sim/render boundary shape:

- **Inventory** (`src/Items/Inventory.*`): commands (`selectHotbarSlot`,
  `moveStack`, `swapStacks`, `splitStack`, `dropFromSlot`) answer
  `items::ItemResult`; `grantItems` is the logged test/admin seam and answers
  `items::AddResult` (partial-remainder semantics). All apply **instantly at
  the call** (the host frame boundary) — there is no command buffer, so
  suspension never replays or reorders anything — and inventory commands are
  world-independent (they work before `initialize`). `sim::InventorySnapshot`
  (36 slots + selected index) is filled in place and carries stable `ItemId`s.
  `initialize`/successful `reload` reset every session's inventory; a refused
  reload keeps the old one. **Selection duality:** the hotbar selection is
  gameplay; `selectedBlock()` stays the creative/editor seam — the two never
  synchronize.
- **Item entities** (`src/Items/ItemEntitySystem.hpp/.cpp`): fixed **60 Hz** step on
  the `MobSystem` pattern, movement via `physics::move` through
  `WorldCollisionView` (no new solver), pickup-delay + proximity auto-pickup
  (hotbar-first, partial remainder stays in the world), age despawn + population
  cap (oldest-first), monotonic never-reused ids (high-water persisted),
  id-sorted bounded `sim::ItemEntitySnapshot` + bounded spawn/remove event
  stream (4096-event cap; overflow drops the OLDEST events, observable via
  `droppedEventCount()`). `advanceItems(dt, suspended)` is a separate facade step
  (`Engine::tickItems`) next to `advanceMobs`; the world is not pumped inside
  it. `breakBlock(cell)` validates breakability per the registry and spawns the
  drop; `dropFromSlot(slot, count, dir)` spawns at the player eye.
- **Interactions**: `GameSimulation::raycastVoxel` samples the EFFECTIVE
  authoritative state through a scoped `WorldCollisionView` (backing + pending
  edits), validates inputs and clamps to `kMaxRaycastDistance` (64).
  `placeSelectedBlock(cell)` gates with `canPlaceVoxel` and **consumes exactly
  1 item on success only**. **One edit publication path**: accepted edits move
  out a `WorldEditResult` and the host calls
  `RenderWorldBridge::publishEditResult` — the same drain + commit-group
  registration as the creative `placeVoxel`/`deleteVoxel`. Input mapping stays
  host-side (LMB break / RMB place walking, creative path in flight, `1..9`/
  wheel hotbar, `Q` drop, `E` inventory, `T` flight-only).
- **Persistence**: `inventory.state` (magic `FTVI`, 153 bytes) + `items.state`
  (magic `FTVJ`, `20 + 68×entityCount` bytes incl. the `nextEntityId` allocator
  high-water) — spec in `src/World/WorldSave.hpp`, codecs in
  `src/World/WorldSave.cpp`; strict decode = loud `SaveStatus`, never silently
  clamped; atomic tmp+rename, missing = fresh/quiet, corrupt = loud error.
  `savePlayerState(yaw, pitch)` runs the flush durability barrier FIRST, then
  commits the FULL gameplay capture (player + inventory + items + allocator
  high-water) as ONE transactional checkpoint via the atomic manifest
  (`worldsave::CheckpointStore`); success is reported ONLY when the manifest
  committed, and the legacy per-file writes (player.state / inventory.state /
  items.state) are best-effort compatibility shims — a shim failure is logged
  but is NOT a save failure. Once a checkpoint has committed, a process crash
  recovers either the previous complete checkpoint or the new one, never a
  mixture (recovery selects the most recent fully valid generation); before
  the first successful commit the legacy per-file policy applies, and power
  loss remains best-effort (ADR §2.7/§2.9). `finalizePlayerSpawn` restores
  inventory + entities
  + allocator (corrupt degrades to empty with a loud log). See the
  [gameplay-persistence-transactions ADR](adr/gameplay-persistence-transactions.md).
  `Inventory::restore` / `ItemEntitySystem::restore` are lifecycle-only seams.
- **Presentation**: `PlayerHud`, the native inventory screen
  (`GameUiInventoryScreen.cpp` + `InventoryUi.hpp`) and `ItemEntityRenderer`
  (`src/Renderer/`) are derived, snapshot-driven surfaces — mutations only
  through Engine commands; the held stack is UI-local, discarded on close.
  `Engine::resetWorldProjection` drops the item snapshots + render states
  (epoch barrier); `Engine::tickItems` drains the item lifecycle stream at
  frame cadence.
- **Headless grammar/digest**: the runner's gameplay script ops and the
  `FTVHDIG2` canonical digest (inventory + id-sorted item population +
  allocator high-water) are specified in
  [`headless-runner.md`](headless-runner.md) §4/§5; grammar:
  `src/Headless/SimScript`, digest: `src/Headless/SimDigest.cpp`.

### The headless runner contract

- **`ft_vox_headless`** (`src/Headless/`) links **only `ft_vox_core`** — no
  SDL/Vulkan/ImGui, camera, renderer or GPU pool (guards:
  `tests/check_headless_deps.py`, configure-time link-closure assertion). It
  hosts `sim::GameSimulation` like the graphical Engine and owns nothing
  authoritative itself.
- **Explicit headless interest source**: residency is driven by a plain point
  + radius (`--interest`, `--interest-radius`) converted to the render-free
  `WorldStreamSettings`; per-frame budgets are fixed counts, never wall-clock
  derived.
- **Deterministic generation, both paths**: `--workers 0`
  (`VoxelWorld::generatePendingVoxelsSync`) and `--workers N` (quiesced every
  frame) produce the same canonical digest.
- **Persistence contracts unchanged**: open/create, sparse edits, flush,
  refusable close, reload and player restore go through the same
  `GameSimulation`/`WorldPersistence` seams; a world that fails to open is an
  error exit.
- **CPU-only build slice**: `FT_VOX_GRAPHICS=OFF` (§8);
  `FT_VOX_PORTABLE_FP=ON` (§4); the `CpuOnlyBuild` CTest runs a separate clean
  configure/build/test.

---

## 11. Multi-player simulation ownership (Epic #245 Phase A)

One shared authoritative world hosting N independently simulated players, with
**no networking** in the CPU core and **no change to the solo experience**.
The dependency direction and the single-writer rule are the invariants.

### Two ownership layers

`GameSimulation` remains the single CPU owner of all authoritative gameplay
state, split into two layers with different lifetimes:

| Shared world authority (one instance, world-epoch scoped) | Per-player session (one `PlayerState` per `PlayerId`) |
|---|---|
| `TerrainGenerator` (seed + `kGeneratorVersion`) | `physics::PlayerController` (fixed 120 Hz) |
| `VoxelWorld` (residency/streaming, logical edits, publication, `WorldPersistence`) | flight/walk mode + transition status |
| `entities::MobSystem` (fixed 60 Hz, shared population) | spawn/restore body state |
| `items::ItemEntitySystem` (fixed 60 Hz, shared population + id allocator) | creative `selectedBlock` |
| world generation / reload counter, seed, open-world error | `items::Inventory` (36 slots) + hotbar selection |

The shared systems' public contracts are **unchanged** by the split (world edit
semantics, mob/item fixed-step discipline, entity-id allocator + high-water,
bridge attach seam, persistence passthrough). Only the *player* half of the
facade was split.

### `PlayerId` (`src/Sim/PlayerId.hpp`)

A strong 4-byte plain value (`uint32_t` ordinal), distinct from the item/mob
`EntityId` (`uint64_t`, a separate per-family allocator) and from `ItemId`
registry ordinals:

- **Invalid:** `0` (`kInvalidPlayerId`) is never assigned; every per-player API
  answers a safe refusal/no-op for invalid handles.
- **Allocation:** monotonic from 1, assigned at `createPlayer()` call order;
  never reused. The dedicated host can reattach a persistent ID to its original
  player after authenticating a reconnect.
- **Epoch/reload:** `initialize()`/`reload()` reset the shared populations and
  **every session's inventory**, but player **sessions survive** (bodies carry
  over until the host respawns them) and the id allocator **never rewinds** — a
  handle addresses the same session across epochs. See the
  [multiplayer checkpoint ADR](adr/multiplayer-checkpoints.md).
- **Exhaustion:** largest assignable id is `kMaxPlayerId`; `createPlayer()`
  refuses with `kInvalidPlayerId` instead of wrapping. Population is bounded by
  `kMaxPlayers` (256).
- **Iteration:** sessions are kept **id-sorted**, so `playerIds()` and every
  bulk step/snapshot traverse a deterministic ascending order — never a hash
  order.
- **Storage / reference lifetime:** sessions are heap-backed entries
  (`std::vector<std::unique_ptr<PlayerEntry>>`): vector growth/erase moves only
  the pointers, so a session's address — and every accessor reference into it
  (`inventory(id)`, `selectedBlock()`, `playerSettings()`) — is **stable across
  creation/removal of other sessions and across world epochs**. References are
  invalidated only when the referenced session itself is removed. Entries are
  allocated at `createPlayer()` only; per-frame physics paths never allocate.

### The local player (solo compatibility, one source of truth)

The **local player** (`localPlayerId()`) is the solo-compatibility anchor:
created at construction, always the first session, and **not removable**. Every
legacy single-player API is a *thin forward* to it — no parallel solo state, no
second source of truth; the per-player overloads (a `PlayerId` first argument)
are additive. Invalid/unknown ids answer a safe refusal: queries return `false`
and leave out-params untouched, void commands are no-ops, inventory commands
return `items::ItemResult::InvalidPlayer` without touching any inventory.

### API shape (additive)

- Sessions: `createPlayer`, `removePlayer`, `hasPlayer`, `playerCount`,
  `localPlayerId`, `playerIds(out)`.
- Advance: `advancePlayer(id, dt, cmd, suspended)` (one), `advancePlayers(dt,
  suspended)` (all, one scoped collision view for the batch); the legacy
  `advancePlayer(dt, cmd, suspended)` forwards.
- Per-player physics/mode/spawn/restore/capture and inventory commands mirror
  the legacy set with a leading `PlayerId`; snapshots `playerSnapshot(id, out)`
  / `inventorySnapshot(id, out)` are bounded and in-place (legacy forms
  forward).

All mutation stays on the **single simulation thread** at the host frame
boundary — no concurrency, no command buffer. Suspension semantics are
per-player and unchanged (accumulators cleared, previous/current synced, no
catch-up burst).

### Scope boundaries

- World interaction commands (`breakBlock`, `placeSelectedBlock`,
  `dropFromSlot`), the player-aware `canPlaceVoxel` rule, and item **auto
  pickup** (`advanceItems`) are actor-aware — see §12.
- Chunk residency follows player-driven union interest — see §13. Solo hosts
  use the legacy streaming entry points.
- The solo save format (`player.state` / `inventory.state`) captures the local
  player only; the shared item population + allocator high-water persist as
  before. Dedicated saves use the
  [multiplayer checkpoint format](adr/multiplayer-checkpoints.md).

No sockets, no ECS, no renderer refactor and no save-format migration live in
`ft_vox_core`.

### Verification

`tests/test_player_sessions.cpp` (CTest `PlayerSessions`, CPU-only, links only
`ft_vox_core`) proves session isolation, invalid/stale-handle safety,
deterministic id-sorted iteration, world-epoch continuity and bit-identical
legacy-vs-local solo behavior; solo CPU digests and the headless canonical
digest are unchanged.

## 12. Actor-aware interactions (Epic #245 Phase A2)

Every gameplay command/query executes in a well-defined player context so a
server can validate and arbitrate shared-world actions. Solo behavior stays
**bit-identical** and no shared-system contract changes (world edits, mob/item
fixed step, id allocator, bridge attach, persistence).

### Actor-aware command surface (additive)

Each gameplay command keeps its legacy single-player form (a **thin forward to
the local player**) and gains a per-player form taking a `PlayerId` first:

| Command | Legacy form | Actor-aware form |
|---|---|---|
| break | `breakBlock(cell, outEdit)` | `breakBlock(id, cell, outEdit)` |
| place-from-hotbar | `placeSelectedBlock(cell, outEdit)` | `placeSelectedBlock(id, cell, outEdit)` |
| drop | `dropFromSlot(slot, count, dir)` | `dropFromSlot(id, slot, count, dir)` |
| placement query | `canPlaceVoxel(pos, type)` | `canPlaceVoxel(id, pos, type)` |
| targeting | `raycastVoxel(origin, dir, maxDist)` *(privileged host seam)* | `raycastVoxel(id, dir, maxDist)` |

Hotbar selection / move / swap / split / grant are per-player (§11). An
unknown / retired / invalid handle answers a safe refusal **without side
effects**: `BreakResult::InvalidPlayer`, `PlaceResult::InvalidPlayer`,
`items::ItemResult::InvalidPlayer`, `false` for the placement query, a no-hit
for targeting. The break *effect* is world-shared (the drop belongs to the
shared item population); place/drop derive the inventory and eye from the actor
session.

### Server-owned interaction context

The actor-aware forms derive the interaction context from the **server-owned
actor**, never from client-supplied values:

- **Targeting origin + reach.** `raycastVoxel(id, dir, maxDist)` uses the
  actor's authoritative eye (`playerEye(id)`) as the ray origin and clamps
  `maxDist` to `GameSimulation::kInteractionReach` (8). A client may request a
  *shorter* distance, never a longer one, and can never supply the origin. The
  legacy raw-origin `raycastVoxel(origin, dir, maxDist)` remains the
  **privileged creative/editor host seam** (clamped only by
  `kMaxRaycastDistance`). Both forms share **one march implementation**
  (`raycastMarch`) and are bit-identical for the local actor with
  `origin == eye` and `maxDist <= kInteractionReach`.
- **Collision occupancy.** The placement rule protects **every** walking player
  body, not just the actor's (below).
- **Inventory.** Place consumes from the actor's inventory; drop removes from
  the actor's inventory and spawns at the actor's eye.

### All-body placement rule

`canPlaceVoxel` generalizes the solo rule: a **solid** block is refused when it
overlaps **any** authoritative **walking** player body; flying players are
exempt and non-solid blocks never collide. Only **positioned** sessions
participate (below). Bodies are validated in deterministic
**ascending-`PlayerId`** order, so no player can be entombed by another's edit.
`placeSelectedBlock` gates with this rule internally; the creative `placeVoxel`
seam does not (hosts gate explicitly). Solo (one positioned session) reproduces
the historical local-body rule bit for bit.

**Coordinate validation.** Gameplay placement/break validate the target cell
against the world envelope — X/Z in `[SHRT_MIN, SHRT_MAX)`, Y in
`[0, WORLD_HEIGHT)` — using **integer** comparisons (`cellInWorldEnvelope`)
**before** any float position or AABB is constructed, so extreme cells never
reach a float→int `floor` conversion (UB). Out-of-envelope cells answer
`WorldRejected`; `canPlaceVoxel` additionally rejects **non-finite** float
inputs before `glm::floor`. Rejected requests mutate nothing.

### Cell-level target validation

`GameSimulation::validateVoxelTarget(id, operation, target, expected,
direction)` is the owner-thread preflight for a versioned interaction intent:
it walks from the actor's eye through effective voxels within
`kInteractionReach` via `traceVoxelTarget` (a grid-plane march) and answers
the `VoxelTargetResult` vocabulary
(`Valid / InvalidTarget / OutOfReach / TerrainUnavailable / StaleRevision /
Occupied`; `VoxelInteraction` = `Break / Place`). A placement is valid only
when the target cell is AIR (otherwise `Occupied`), the trace reports
`hasPlaceFace` (a tied/diagonal crossing enters the diagonal cell without
crossing a single face suitable for placement), and the hit's adjacent cell
equals the target (`hit.adjacent == target`); any mismatch answers
`InvalidTarget`. The remote client uses the same trace
(`Engine::remoteTarget`, `src/Engine/EngineMultiplayer.cpp`). An accepted
intent must be applied through the corresponding gameplay command in the same
owner turn so its preconditions still hold.

### Deterministic shared pickup

`items::ItemEntitySystem::update` has a multi-candidate overload taking
`std::span<const items::PickupCandidate>` (`{feet, Inventory*}` — a plain
non-owning value; the Items module knows nothing about `PlayerId`). The facade
(`advanceItems`) supplies **every positioned live session in ascending-`PlayerId`
order** via a reserved, refilled-in-place buffer (no per-frame allocation). Per
entity, after the pickup-delay countdown:

- candidates are evaluated **in the supplied order**; the first **in-range**
  candidate (3D distance to feet ≤ `pickupRadius`) merges **hotbar-first**;
- a **partial** remainder is offered to the **next eligible** candidate in the
  **same tick**; a **full** inventory skips to the next candidate;
- the **aggregate count is conserved** — never duplicated nor silently lost.
  With one candidate this is bit-identical to the single-player rule (the legacy
  `update(dt, world, feet, inventory, suspended)` is a one-candidate forward).

### Session positioning gate

A session participates in spatial gameplay (shared pickup **and** player-body
placement checks) only once it is **positioned**. `PlayerState::positioned`
starts **false** for newly created non-local sessions — a default-origin body
never vacuum-collects shared drops or blocks another player's placement before
the host spawns it. The **local anchor is positioned from construction**. A
session becomes positioned on the first successful `setPlayerPosition` /
`setPlayerFlight` / `spawnPlayerOnSurface` / `restorePlayerState` /
`restorePlayerFlight`. The flag persists across world epochs like the body
itself; it is not part of the solo save format. `removePlayer` drops the session
entirely (no stale candidate). `playerPositioned(id)` exposes the gate
read-only.

### Ordering of simultaneous attempts

All mutation stays on the **single simulation thread** at the host frame
boundary, so contention resolves in **command call order**: two breaks of one
block → first `Ok`, second `WorldRejected`, **exactly one drop**; two places of
one cell → first `Ok` (consumes 1), second `WorldRejected`; shared-drop claims
→ ascending-`PlayerId` pickup order; inventories never contend across sessions.

### Scope boundaries

- Chunk residency: §13. The solo save format captures the local player;
  dedicated saves use the
  [multiplayer checkpoint format](adr/multiplayer-checkpoints.md).

### Verification

`tests/test_actor_interactions.cpp` (CTest `ActorInteractions`, CPU-only, links
only `ft_vox_core`) proves break/place contention, shared-pickup priority /
partial-merge / conservation, invalid-actor rejections without side effects,
actor-aware targeting (eye origin + reach clamp + legacy parity), extreme-cell
and NaN/±Inf rejection without UB, unpositioned-session exclusion, and
bit-identical legacy-vs-actor-aware solo behavior. ASan/UBSan and TSan clean.

## 13. Player-driven chunk residency (Epic #245 A3)

A CPU host opts into authoritative residency with
`GameSimulation::advancePlayerStreaming` once per streaming tick. Use
`setPlayerInterestRadius(PlayerId, radiusChunks)` to configure a live session
(0 disables; accepted range 0–8 chunks). Each center comes from the positioned
player's current controller body; unpositioned or zero-radius sessions are
skipped, and invalid positions are ignored until valid again — XZ centers
follow the collision world's finite envelope (`[SHRT_MIN, SHRT_MAX)`) and Y
only needs to be finite. The footprint is a disk of chunk offsets around the
player's current chunk, clipped to the world envelope. Session removal takes
effect on the next tick; radii default to disabled and survive world reload
with the sessions. A fresh world starts with empty residency and scheduling
state.

`VoxelWorld` caches the union when the roster, center chunks, or radii change.
A coordinate has one record regardless of how many footprints cover it.
Registration and generation each keep a separate round-robin cursor across
ticks (resuming after the last served `PlayerId` even if that player left);
within each turn the nearest eligible chunk wins, with X then Z as the
distance tie-break. Overlap can satisfy several interests with one admission.
Dispatch is deterministic given the same readiness at each tick; worker
completion order is asynchronous. Hosts that need reproducible async replay
can quiesce workers between ticks.

| Work | Default per tick | Hard ceiling |
| --- | ---: | ---: |
| Record registration | 32 | 128 |
| Terrain starts with sync or async generation | 8 | 64 |
| Evictions and their save captures | 16 | 64 |
| Outstanding async terrain jobs, including unpublished completions | | 64 |

Budget values can be lowered to zero; the pool grows incrementally and its
global capacity still applies. Unregistered demand waits when slots run out,
and selection checks the latest union before each admission. A tick publishes
completed generation and applies pending edits before eviction. Terrain stays
unknown to gameplay queries until the owner publishes the completed backing
and its overrides; publication is scoped to the record incarnation. Mesh and
light worker leases preserve read access to published terrain while deferring
writes and retirement; queries see pending logical edits on published chunks
even while backing writes are deferred. Records outside the union retire in
registration order once their worker leases and canonical deferred edits have
cleared; a round-robin turn for stranded edits shares the generation budget so
they drain even after the last observer leaves; deferred edits resolve their
mirrors against the neighbors present when they apply. Shell rebuilds sample
the current canonical neighbors. Dirty evictions use the existing bounded
async save queue and retry path.

Streaming never invokes a durability barrier. A transient multiplayer world
keeps sparse applied overrides for its epoch and reapplies them before
publishing regenerated voxels; the map retains one value per edited voxel
(including in evicted chunks), so memory can grow with the number of distinct
edited cells until the epoch ends. The owner-thread streaming snapshot exposes
`transientOverrideChunks` / `transientOverrideVoxels` as live counts, including
overrides held outside residency; `VoxelWorld::playerStreamingStats()` reports
observers, desired/resident chunks, load and generation backlogs
(`waitingForRecord` / `waitingForGeneration`), out-of-interest records
(`outsideInterest`), records pinned during the eviction pass (`pinnedEdits`),
outstanding jobs and last-tick work. The authority's residency is independent
of future per-client subscription windows. Render visibility remains owned by
`RenderWorldBridge`; world events retain their incarnation and revision checks.

The first player-streaming tick selects this mode for the current world; call
it before editing a transient world. Activation requires pending solo jobs and
edits to clear and refuses a transient solo world with prior logical edits.
Existing solo hosts use their legacy streaming entry points; persistent saves
and checkpoints use the existing format, so rollback requires no save
conversion. The CPU-only `PlayerStreaming` CTest drives the facade with
distant, overlapping, crossing, teleporting and disconnected players; the
CPU-only `HeadlessMultiplayer` CTest exercises the union through
`ft_vox_headless`, checking command/digest parity across worker counts and
checkpoint recovery with a deferred edit.
[Headless runner guide](headless-runner.md#multiplayer-scripts-issue-249)

## 14. Dedicated authority and client projection (Epic #245)

`ServerHost` owns one simulation and checkpoint store. One tick thread
consumes scoped player intents in `PlayerId` order. Each 60 Hz tick runs
two 120 Hz physics substeps per player and one 60 Hz step each for mobs
and items. World workers publish generation-tagged results through the
owner. The UDP worker reads and writes bounded transport state and hands
validated intent to that owner.

In remote mode the Engine derives backing from checked baselines and
ordered edits. Each baseline is scoped to the transport epoch and chunk
incarnation. A missing continuation or checksum failure retires the
projection and rejoins with a new scope. Engine clears the old mesh,
pose, item and inventory projections at its epoch barrier. Walking
prediction uses readable replica terrain and server snapshots. Camera
correction and remote interpolation are presentation state. The server
applies gameplay changes using its authoritative eye, collision queries,
chunk revision and the acting player's inventory.

An offline profile retains its actor ID. A server restart restores the
world, roster and shared drops from a complete generation and issues
fresh transport credentials. The closure gate repeats the gameplay and
fault script across generation worker counts, compares authoritative
records with each client and checks process restart separately. See the
[server guide](dedicated-server.md), [wire ADR](adr/authoritative-wire-protocol.md),
[checkpoint ADR](adr/multiplayer-checkpoints.md) and
[closure evidence](multiplayer-closure.md).
