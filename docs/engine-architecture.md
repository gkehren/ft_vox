# Engine and world architecture

Authoritative description of the **C++ game engine side** of ft_vox: main loop, settings/UI, camera, chunk streaming, terrain generation, and how those feed the Vulkan renderer.

For pipelines, shaders, and post, see [`vulkan-graphics.md`](vulkan-graphics.md).

---

## 1. High-level layout

```text
main.cpp
  └── Engine::run()
        ├── SDL window (Vulkan)
        ├── VkContext / VkSwapchain / VkFrameContext
        ├── WorldRenderer (+ passes, post, overlays, mobs)
        ├── ThreadPool + ChunkPool
        ├── sim::GameSimulation (authoritative CPU simulation)  [issue #208]
        │     ├── TerrainGenerator + VoxelWorld (WorldChunk records,
        │     │     edits, generation, WorldPersistence)         [issue #206]
        │     ├── physics::PlayerController (120 Hz)
        │     ├── entities::MobSystem (60 Hz, passive mobs)
        │     ├── items::Inventory (36 slots, hotbar 0..8)       [Epic #223]
        │     └── items::ItemEntitySystem (60 Hz, dropped items) [Epic #223]
        ├── RenderWorldBridge (derived render projection: mesh/light
        │     dispatch, GPU upload, visibility; references sim->world()) [issue #207]
        ├── StagingRing + GpuResourceRetire
        ├── Camera
        └── ImGuiLayer + DeveloperUi / PlayerHud (developer console + native player screens, Epic #298)
```

| Area | Directory | Primary types |
|------|-----------|---------------|
| App / loop | `src/Engine/` | `Engine`, `EngineDefs`, `DeveloperUi`, `PlayerHud`, `ImGuiLayer`, `Profiler`, `Benchmark` |
| Simulation facade (CPU-only) | `src/Sim/` | `GameSimulation` (owns world + player + mobs + inventory + item entities; commands, lifecycle, snapshots) |
| Item domain (CPU-only) | `src/Items/` | `ItemRegistry`, `ItemStack`, `Inventory`, `ItemEntitySystem` (Epic #223); see [`gameplay-loop.md`](gameplay-loop.md) |
| Headless runner (CPU-only) | `src/Headless/` | `ft_vox_headless` host of `GameSimulation` — no SDL/Vulkan/ImGui (issue #210); gameplay script grammar + digest coverage (issue #230); see [`headless-runner.md`](headless-runner.md) |
| Authoritative world (CPU-only) | `src/World/`, `src/Core/` | `VoxelWorld`, `WorldChunk`, `WorldCollisionView`, `WorldMobView`, `WorldPersistence`, `WorldSave`, `SimContracts`, `ThreadPool`, `WorkloadTelemetry` |
| Render chunk side | `src/Chunk/` | `Chunk` (render handle), `ChunkPool`, `TerrainGenerator`, `StreamHelpers` |
| Entities | `src/Entities/` | `MobSystem`, `MobModel` (passive mobs) |
| Camera | `src/Camera/` | `Camera` |
| Rendering | `src/Renderer/` | `WorldRenderer`, `RenderWorldBridge` (derived world projection), passes, `PostStack`, `ItemEntityRenderer` (derived dropped items, Epic #223), … |
| Vulkan glue | `src/Vulkan/` | Context, frames, staging, retire |
| Shared constants | `src/utils.hpp` | Chunk size, voxels, biomes, textures, states |
| Network | `src/Network/` | Authoritative IPv4 UDP v2 client/server transports, prediction/reconciliation, wired into `Engine` (`EngineMultiplayer.cpp`, `--connect`, native Multiplayer UI) |

**Ownership boundary (Epic #204, issues #206 / #207 / #208 / #209; Epic #223,
issues #224–#230):** the CPU-only
`sim::GameSimulation` facade (in `ft_vox_core`) is the single owner of
authoritative gameplay state: the `VoxelWorld` + `WorldChunk` voxel world
(chunk residency, logical edits, terrain publication, persistence), the
120 Hz `PlayerController`, the 60 Hz `MobSystem`, and the Epic #223 gameplay
loop — `items::Inventory` (36 slots), `items::ItemEntitySystem` (60 Hz
dropped items), the interaction commands (break/drop/place-from-hotbar,
raycast query) and the gameplay persistence capture/restore
(`inventory.state` + `items.state`). The renderer-owned
`RenderWorldBridge` is a **derived projection** that references the sim's
world (never owns it) and keeps only derived render work (mesh/light
dispatch, GPU uploads, visibility); `Chunk` is a render handle bound to a
`WorldChunk`; `ItemEntityRenderer` is a derived snapshot-fed presentation.
The `Engine` is the graphical host (issue #209): SDL/Vulkan/
ImGui, camera, input→command mapping (commands-only interactions since
#227), the suspension policy and the
world-epoch barrier — no authoritative gameplay state. The temporary
`ChunkManager` adapter and `ChunkCollisionView` wrapper were removed in
Phase C; the temporary `ChunkMobWorld` mob adapter was removed in Phase D
(CPU mob seam: `WorldMobView`). The same facade is hosted headlessly by
`ft_vox_headless` (issue #210, `src/Headless/`) — a standalone process with
no SDL/Vulkan/ImGui that proves the CPU simulation is reusable without the
graphical runtime; `-DFT_VOX_GRAPHICS=OFF` builds it plus the CPU tests with
the graphics stack not discovered at all. Issue #230 (Epic #223 Phase G)
made the gameplay loop scriptable there and closed the epic's verification
gate. See
[`simulation-render-contracts.md`](simulation-render-contracts.md) for the full
boundary, the world event stream and the adapter removal status,
[`gameplay-loop.md`](gameplay-loop.md) for the authoritative gameplay model, and
[`headless-runner.md`](headless-runner.md) for the runner CLI, scripts and
canonical digest.

### Executable / module graph (Epic #204 closure, issue #211)

```text
                 ┌──────────────────────────────────────────────┐
                 │  ft_vox_core  (CPU-only static library)       │
                 │  GameSimulation · VoxelWorld · WorldChunk ·   │
                 │  PlayerController(120Hz) · MobSystem(60Hz) ·  │
                 │  Inventory · ItemEntitySystem(60Hz) ·         │
                 │  TerrainGenerator · WorldPersistence ·        │
                 │  WorldCollisionView · WorldMobView · pools    │
                 │  links ONLY: glm + FastNoise2 + Threads       │
                 └───────────────┬──────────────────┬───────────┘
                                 │                  │
              commands in /      │                  │  commands in /
              snapshots out      ▼                  ▼  snapshots out
                 ┌───────────────────────┐   ┌──────────────────────────┐
                 │  ft_vox (graphical)   │   │  ft_vox_headless (CPU)   │
                 │  Engine host:         │   │  HeadlessRunner host:    │
                 │  SDL3 + Vulkan + ImGui│   │  interest source + fixed │
                 │  Camera · RenderWorld │   │  budgets · sync/async gen│
                 │  Bridge (derived) ·   │   │  canonical digest ·      │
                 │  RenderSettings · UI  │   │  scripts · save/reload   │
                 └───────────────────────┘   └──────────────────────────┘
```

The dedicated server adds a third host of the same `GameSimulation`
world, physics and gameplay algorithms:

```text
ft_vox_headless ────────────→ ft_vox_core
ft_vox_server ──→ ServerHost → ft_vox_core
       └────────→ ft_vox_udp → ft_vox_wire → ft_vox_core
ft_vox ─────────→ ft_vox_udp  (remote transport, prediction, client backing)
       ├────────→ ft_vox_core (solo simulation and shared CPU algorithms)
       └────────→ SDL3 / Vulkan / ImGui (graphical host)
```

With `--connect`, the graphical host feeds verified `ClientWorld` backing
to `RenderWorldBridge` and renders authoritative snapshots with prediction
and interpolation. The server owns live world and inventory mutation.
`ServerHost` runs a 60 Hz tick with two 120 Hz player substeps, handles
checkpoint recovery and publishes per-client snapshots through bounded
mailboxes. See the [server guide](dedicated-server.md) and the
[multiplayer closure gate](multiplayer-closure.md).

**The boundary is enforced by repeatable automated checks, not comments:**

| Gate | What it enforces | When |
|---|---|---|
| `ft_vox_assert_cpu_link_closure` (CMake) | transitive **link** closure of `ft_vox_core`, `ft_vox_headless`, `ft_vox_server` and every CPU-only test contains no SDL3/Vulkan/volk/VMA/miniz/ImGui (incl. MSVC, where a static lib has no link step) | every configure |
| `CoreIncludeGuard` (`check_core_includes.py`) | transitive **include** closure of the **core** public headers/TUs is render-free (Chunk/ allowlist fail-closed) | CTest |
| `HeadlessDeps` (`check_headless_deps.py`) | runner/server include closure and generated link artifacts (MSVC core static-lib scan reads `ProjectReference`), plus graphics-free CPU configuration | CTest |
| `FT_VOX_GRAPHICS=OFF` + `CpuOnlyBuild` | clean CPU-only configure/build/test with the graphics stack **not discovered at all** | configure / opt-in CTest + CI |

(`FT_VOX_PORTABLE_FP` is a codegen *option* for cross-machine digest comparison,
not an enforcement gate.)

---

## 2. Engine loop (`Engine`)

File: `src/Engine/Engine.hpp` / `Engine.cpp`.

### Ownership

`Engine` owns (unique_ptrs / members):

- **Windowing:** `SDL_Window *`, size, mouse capture, pause  
- **Vulkan:** `VkContext`, `VkSwapchain`, `VkFrameContext`, `ImmediateCommands`  
- **Render:** `WorldRenderer`, ImGui layer, `DeveloperUi` (developer console) + `GameUiSample` (native player UI: `PlayerHud` hotbar, `GameUiInventoryScreen`)  
- **Simulation:** `sim::GameSimulation` (authoritative: `TerrainGenerator`, `VoxelWorld`, `PlayerController`, `MobSystem`) + `ThreadPool`, `ChunkPool`, `RenderWorldBridge` (derived projection referencing `sim->world()`)  
- **GPU streaming helpers:** `StagingRing`, `GpuResourceRetire`  
- **View:** `Camera`  
- **Player:** owned by the simulation — fixed-step CPU body, gravity, collision and swimming; the Engine maps SDL input to `sim::PlayerCommand` and the camera follows the interpolated eyes in walking mode (issue #208)
- **Entities:** owned by the simulation — CPU-only passive mob simulation (see §9); the Engine takes mob snapshots, samples their entity light from the bridge and pushes them to `WorldRenderer::setMobs` each frame
- **Settings:** `RenderSettings`, `ShaderParameters`, `RenderTiming` (the seed lives in the simulation)  
- **Benchmark:** `Benchmark`  

### Per-frame outline (`Engine::run`)

`run()` is the documented frame orchestrator (issue #209, Epic #204 Phase E):
sixteen numbered steps, with the cohesive blocks extracted into named methods
(`tickMobs`, `updateFrameUniforms`, `recordFrame`, `updateWindowTitle`).
Each frame is wrapped by `GetProfiler().beginFrame()` / `endFrame()` (outside
the numbered steps). The numbering matches `Engine.cpp`'s own step list:

1. **Events** — `handleEvents`: SDL poll → ImGui routing + simulation commands (placement validation is `sim->canPlaceVoxel`; the accepted edit publishes through the bridge)  
2. **Viewport** — minimized/hidden windows skip the whole frame (sleep + frame-clock resync); deferred swapchain recreation (resize / VSync / WSI invalidation) refreshes frame synchronization, `WorldRenderer` and ImGui before acquisition  
3. **Acquire** — `VkFrameContext::beginFrame` → image index + command buffer. A failed acquire resyncs the frame clock (the blocked stretch is never simulated)  
4. **Frame clock** — paced dt sampled acquire-to-acquire (`frame_pacing::computePacedDeltaTime`). Failed acquires resync the frame clock; stalls inside a successful acquire still feed the clamped dt step  
5. **Benchmark** — `tickBenchmark` (policy; may reload the world through the epoch barrier)  
6. **Simulation** — `processInput`: SDL → `sim::PlayerCommand`; walking physics steps inside `sim->advancePlayer`, flight follows the camera via `sim->setPlayerPosition`; the camera follows the interpolated render eye  
7. **Day cycle** — `tickDayCycle` updates `ShaderParameters` sun/moon/day factors (a **presentation** parameter, not authoritative world time; pause gates it here, issue #208)  
8. **Streaming** — `tickStreaming` (derived world projection; CPU only, no GPU work)  
   - `processFinishedJobs` / `processDeferredReleases`  
   - `updateStreaming` → budgeted `processChunkLoading` / `generatePendingVoxels` / `meshPendingChunks` (`maxStreamMs` envelope)  
   - `updateEntityLightCaches` — dedicated async light-cache-only jobs for meshed chunks entering the entity-light radius (issue #172; never remeshes a valid mesh)  
   - `updateVisibility` → `collectDrawList` / `collectShadowList`  
   - Computes `uploadBudgetThisFrame` (uploads are **not** done here)  
9. **Mobs** — `tickMobs`: `sim->advanceMobs` (fixed-step AI/physics, spawn/retire over the CPU-only `WorldMobView`), then `sim->mobSnapshots(mobStates)` (filled in place) + per-mob entity light from `RenderWorldBridge::sampleSmoothedLight` → `WorldRenderer::setMobs`  
9b. **Items** — `tickItems`: `sim->advanceItems` (dropped-item tick rule: gravity/pickup/despawn, issue #226), then the id-sorted `sim->itemSnapshots` + per-item bridge light → `WorldRenderer::setItemEntities` (derived `ItemEntityRenderer`, issue #229); the item lifecycle event stream is drained at frame cadence  
10. **Highlight** — raycast block under cursor (`updateHighlight`)  
11. **Frame slots** — `resourceRetire.beginFrame`, `arenas.beginFrame`, `stagingRing.beginFrame` (fence already waited)  
12. **ImGui** — UI build: `imgui->beginFrame` / `drawUi` / `endFrame` (CPU only; draw later)  
13. **UBO** — `updateFrameUniforms`: underwater sample + local water-surface scan + `WorldRenderer::updateFrameUBO` (which also runs `MobRenderer::prepare`: frustum masks + per-part transforms for camera and cascades)  
14. **Record** — `recordFrame` → `WorldRenderer::recordFrame`:  
    - **preRecord:** `uploadPendingMeshes` + transfer→vertex barrier — the **only** GPU upload point, inside frame recording (no device idle)  
    - **ShadowPass → OpaquePass** (opaque chunks + **mobs then overlays inside OpaquePass** + **mobs inside every shadow cascade**) **→ WaterPass → SkyPass → PostStack**  
    - **imguiDraw:** `imgui->recordDraw` onto swapchain after composite; ImGui samples the **currently published** biome-map texture  
    - **postImGuiRecord:** pending biome-map texture upload + publication of the matching `BiomeRegionGrid` for the **next** UI frame. Biome-map uploads intentionally occur after ImGui so a frame never samples new map pixels with overlays built from the previous map grid (architectural invariant, issue #186/#191)  
15. **Present** — `VkFrameContext::submitAndPresent`  
16. **Telemetry** — `publishFrameTelemetry`, profiler end, copy scopes into `RenderTiming`, benchmark sample  

Bootstrap: `generateInitialArea` fills a small radius around spawn synchronously so the first frames are not empty.

`reloadWorld(seed)` rebuilds terrain generation state (device idle) for tools/benchmarks.

### Suspension policy (host-owned, issue #209)

The simulation implements freeze semantics only (accumulators cleared,
previous/current synced, **no catch-up burst** on resume); the Engine decides
WHEN through the single `simulationSuspended()` predicate (paused ||
unfocused || benchmark-active):

| State | Player | Mobs | Streaming / uploads | Day cycle |
|---|---|---|---|---|
| Pause (P / UI) | suspended | suspended | visibility + draw lists stay live; no job dispatch, no uploads | frozen (atmosphere still tracks settings) |
| Focus lost / gained | suspended on BOTH transitions, buffered input dropped | suspended while unfocused | unchanged | unchanged |
| Minimized / hidden | whole frames skipped; frame clock resyncs AFTER the sleep so the skipped stretch never feeds a timestep | — | — | — |
| Benchmark | suspended (camera benchmark-owned), input locked | disabled | normal streaming (the measured workload) | normal |
| Inspection (`--view`) | `processInput` skipped (fixed daylight camera) | **not** suspended by inspection — advance unless unfocused / benchmark / mobs toggle off | normal streaming | pinned at the fixed daylight value |

### World-epoch barrier (issue #209)

Every authoritative world transition (`initializeNoiseGenerator`,
`reloadWorld`) runs `Engine::resetWorldProjection()` BEFORE detaching the old
render bridge: draw/shadow lists (they reference the old bridge's handles),
mob presentation states (also pushed empty to `WorldRenderer::setMobs`), the
block highlight, the upload budget, the UI biome cache and the biome map are
dropped so no stale derived snapshot survives the transition. The simulation
bumps `worldGenerationId()` across the transition; the replacement bridge is
stamped with that epoch at attach (`RenderWorldBridge::worldGenerationId()`).
Async jobs are quiesced by the bridge destructor against the still-live old
world; a refused persistent close aborts the reload with the old world
authoritative and renderable (issue #180 contracts). GPU lifetime stays
graphical: device-idle + retire flush around the transition, uploads only
inside frame recording.

Benchmark memory ownership, mesh allocation/retirement, draw workload and worker
stage measurements are documented in [workload-telemetry.md](workload-telemetry.md).

---

## 3. Settings and UI

### `EngineDefs.hpp`

| Struct / enum | Purpose |
|---------------|---------|
| `ShaderParameters` | Fog, sun/moon, ambient/diffuse, day cycle, water knobs, outdoor grade |
| `RenderSettings` | Render distance (min/max blocks), `streamFrontBias`, stream rates (`load/gen/mesh/upload` per sec), shadow distance / cascade far, `maxStreamMs`, wireframe/borders/vsync |
| `PostProcessSettings` | Bloom, SSAO, god rays, exposure/tonemap, spatial AA (dedicated FXAA 3.11 pass — Low: off, Medium+: on, issue #143), grain, vignette, underwater + `underwaterSurfaceY` (local water-surface scan feeds the composite submersion blend), **quality preset** |
| `GraphicsQualityPreset` | Low / Medium / High / Cinematic / Performance (ID 4) — `applyPreset` remaps existing post knobs, shadow map/cascades, and render scale |
| `RenderTiming` | Legacy flat timings filled from hierarchical profiler |

### UI

- **`UiShell`** — application dockspace with passthru central game view,
  `ft_vox / World / View / Developer / Help` menu bar, right-side status strip
  (narrow-width degradation, unit-tested planner), default developer layout +
  reset action; canonical `ui::windows` titles shared with every `Begin()`
  call (issue #183)
- **`UiTheme` / `UiScale` / `UiShortcuts` / `UiStatus`** — centralized theme
  (`ui::applyStyle(scale)`, no-drift rebuild), 100–200% UI scaling persisted
  in `imgui.ini`, shared presentation helpers, shortcut display metadata
- **`DeveloperUi`** — developer-console workspace (Epic #298; the retired ImGui
  `GameUI` shell's panels moved here; F1 shows/hides it): read-only Status
  Overlay (density Off/Minimal/Detailed), interactive Player / Gameplay panel
  (Movement/Camera/Interaction/World toggles), World/biome map, Help,
  on-screen hints and F-key shortcut routing (issue #184); it hosts the
  `DebugUI/` panels below. The native player screens (`GameUiSample`) present
  the `PlayerHud` hotbar (read-only `gameui::HudView`), the `E` inventory
  screen (`GameUiInventoryScreen` + `InventoryUi.hpp` planner) and the settings
  screen (`GameUiSettingsScreen`). The player reaches UI surfaces only as the
  read-only `playerui::PlayerSnapshot` value (`src/Engine/PlayerUi.hpp`)
- **`DebugUI/` (`src/Engine/DebugUI/`)** — developer console panels (issue #179),
  one domain per translation unit, all consuming read-only snapshots in
  `debugui::UiState` instead of reaching into engine subsystems:
  - **Overview (F8)** — frame/streaming/memory summary plus sustained health
    warnings (hysteresis-based, no one-frame-transient alarms)
  - **Graphics (F2)** — settings only, organized as category navigation
    (General / Display / Lighting / Atmosphere / Shadows / Water / Post /
    Resources, issue #185): Display owns VSync + present mode, Shadows owns
    shadow distance / cascade far; **Render Debug (F12)** — diagnostic views
    (shadow/water/SSAO debug), environment readouts (day factors, underwater),
    exposure readout, per-pass GPU cost, writing
    the same `shadowDebug`/`waterDebugView`/`ssaoDebugView` state as before
  - **Streaming (F3)** — operational streaming control (issue #186):
    Distance (view/full-quality/front-bias + estimated resident capacity),
    Pipeline (first-class CPU budget, documented Conservative/Balanced/
    Aggressive presets with truthful Custom detection, advanced stage
    rates) and compact read-only live health whose warnings follow the
    sustained DebugHealth monitors (never one-frame spikes). Deep pool,
    timing, device and history diagnostics stay in Overview, Performance,
    Memory and Help ▸ About
  - **Performance (F7)** — CPU hierarchy + flat sortable scope table
    (last/avg/peak + click-to-plot), GPU pass view, worker jobs, spikes
  - **Player Diagnostics** (Developer menu) — raw physics solver counters
    (steps, queried cells, dropped fixed steps), motion flags and camera
    readout removed from the gameplay surfaces (issue #184)
  - **Chunk inspector (F9)** — per-chunk lifecycle/mesh/light-cache/upload
    state for the chunk under the player/target or manual coordinates, plus an
    opt-in, bounded (`RenderWorldBridge::kChunkEventRingSize`) main-thread event
    trace (`load/genQueued/genDone/meshQueued/meshDone/edit/gpuCommit/unload`)
  - **Memory (F11)** — CPU pools, GPU mesh resources, mesh arena, staging /
    retire queues, workload events and mesh stage timings
  - **Benchmark** — scored-run controls (report window unchanged)
  - Pure logic (formatting, `MetricHistory` ring, `HealthMonitor`, snapshot
    structs) lives in `DebugUiCore` and is unit-tested headlessly
    (`tests/test_debug_ui.cpp`)
- **`ImGuiLayer`** — SDL3 + Vulkan backends, dynamic rendering  
- **`Profiler`** — hierarchical CPU scopes (F7-style panel)  
- **`Benchmark`** — scripted runs; reports written to gitignored `benchmark-results/`  

Telemetry: `telemetry::Registry::snapshot()` stays the destructive,
capture-terminal read for benchmark finalize. The UI never calls it; panels
read `sampleLive()`, a non-destructive bounded copy of gauges/peaks/events/
stage totals that does not touch capture epochs or benchmark samples. The
main-thread memory gauges are published every frame by
`Engine::publishFrameTelemetry()` (profiled as `TelemetryPublish`), so the
console works without running a benchmark. Console sampling is throttled to
10 Hz and only runs while a consumer panel is open.

Controls summary lives in root `README.md` (WASD, break/place, borders, etc.).

The native player screens use bounded view data and typed intents. Engine
owns session transitions and sends gameplay commands to the solo simulation
or the authoritative server. The Game UI reads confirmed inventory state,
including after a rejected action or reconnect. The Developer UI reads the
same host's derived diagnostics and keeps separate layout and input state.
The [closure matrix](game-ui-closure.md) maps these boundaries to CPU tests
and native Vulkan fixtures.

### Profiler capture reset

Profiler capture reset (`Profiler::clearHistory`, also used after world reload)
clears the displayed frame/scopes, history, averages, spikes, worker snapshot,
and pending samples from the previous capture epoch. Registered worker names
are preserved; note that `Engine::reloadWorld` explicitly re-enables/resets
profiler capture state on reload rather than relying solely on `clearHistory`
preservation. Reset and snapshot calls
belong to the capture/main thread; worker submission may run concurrently.

Each asynchronous job captures `captureEpoch()` at submission and supplies it
to `addWorkerSample(name, ms, epoch)`. A result from an old epoch is rejected
even if its job finishes after reset. Bucket mutexes protect count/time pairs;
new-epoch samples arriving during reset are retained. The two-argument overload
uses the epoch at the time of submission and is intended for immediate samples.

When clearing inside an open frame, its instrumentation stack remains valid
until scopes close, but that entire frame is discarded. History resumes at the
next full completed frame. Benchmark sampling skips the discarded frame, so a
zero-warmup reload cannot measure its pre-reset scopes or worker samples.
Reproduce that path with `ft_vox --seed 42 --benchmark 5 --benchmark-warmup 0`.

---

## 4. World constants (`utils.hpp`)

| Constant | Value | Meaning |
|----------|------:|---------|
| `CHUNK_SIZE` | 16 | X/Z voxels per chunk |
| `CHUNK_HEIGHT` / `WORLD_HEIGHT` | 256 | Y voxels |
| `CHUNK_VOLUME` | 16×256×16 | Flat voxel storage length |
| `SEA_LEVEL` (terrain) | 64 | `TerrainGenerator::SEA_LEVEL` |

### Voxel and mesh types

- **`Voxel`** — `uint8_t type` (block id / `TextureType`)  
- **`Vertex`** — 16-byte packed voxel vertex (chunk-local position, packed normal/tex/AO/lighting, UV, packed biome color) + per-draw `VoxelDrawData` world origin (issue #110)  
- **`TextureType`** — block atlas indices (stone, dirt, grass, leaves, water, ores, …)  
- **`BiomeType`** — ocean, beach, plains, forests, deserts, tundra, mountains, …  
- **`ChunkState`** — lifecycle enum in `src/utils.hpp`: `UNLOADED`, `GENERATED`, `MESHED` (GPU readiness and in-transit status are tracked via separate flags)

---

## 5. Chunk (`Chunk`) and the authoritative record (`WorldChunk`)

Files: `src/Chunk/Chunk.hpp` plus an implementation partitioned by
responsibility (issue #181): `Chunk.cpp` (construction/moves, record binding,
render reset, generation wrapper), `ChunkEditing.cpp` (render-side edit
invalidation), `ChunkLighting.cpp` (light sampling, chunk-wide light field,
light-cache packing, neighbor light halo), `ChunkMeshing.cpp` (full/LOD greedy
builds), and `ChunkGpu.cpp` (mesh result publication, arena replacement
phases, indirect draw cache, retirement). The worker-side translation units
share the thread-local scratch buffers declared in the internal
`ChunkMeshScratch.hpp`. These files implement one class — every build target
compiling one must link them all.

**Issue #206 (Epic #204 Phase B) split the authoritative voxel state out of
`Chunk` into `World/WorldChunk.hpp/.cpp`** (CPU-only, in `ft_vox_core`).
`WorldChunk` owns the voxel backing, occupancy metadata, border shell,
persistent-edit map, `sim::ChunkIdentity` (generation + revision), lifecycle
state, in-transit flag and per-column generation outputs, and implements the
authoritative operations (`setVoxel`, `generateTerrain`, storage lifecycle,
border rebuild, reset/recycle). `Chunk` is now a **render handle**: it binds to
a `WorldChunk` (world-owned in game; privately owned for standalone
tests/tools) and forwards every voxel read/write, keeping only derived render
state. See [`simulation-render-contracts.md`](simulation-render-contracts.md)
§10 for the ownership table and event stream.

### Data

Render handle (`Chunk`):
- GPU: shared-arena vertex/index ranges per section + whole-chunk LOD ranges,
  indirect draw caches, deferred release
- Pending CPU mesh payload (pooled `MeshBuildResult`), entity light cache
  (pooled `ChunkLightStorage`), dirty-section mask, visibility

Authoritative record (`WorldChunk`):
- Flat voxel array (the canonical occupancy source: `type != AIR`) + compact
  per-section non-air counters for empty-slab skipping (issue #105)
- Neighbor **shell** voxels for correct greedy meshing at borders
- Biome grass/foliage colors + biome/height per column
- Persistent-edit map, identity counters, lifecycle state

### Operations

| Method | Role |
|--------|------|
| `generateTerrain` | Fill voxels via `TerrainGenerator` (record) + render re-arm |
| `generateMesh` / `generateLODMesh` | Greedy meshing; far chunks may use LOD mesh |
| `uploadBatchToGPU` | Sync upload of the bootstrap area: one blocking submit per 16 MiB of staging (startup, world reload, `meshResidentArea`) |
| `uploadToGPU` | Single-chunk form of `uploadBatchToGPU` (tests) |
| `uploadToGPUAsync` | Staging ring + fresh arena ranges, frame-aware retire of replaced ranges (hot path) |
| `collectOpaqueDraws` / `collectWaterDraws` | Append cached `VkDrawIndexedIndirectCommand` descriptors per live section (rebuilt at upload-commit, issue #109 / #122) |
| `deleteVoxel` / `placeVoxel` | Edit + remesh flags (forwarded to the record; the manager's edit API goes through `VoxelWorld`) |
| `rebuildBordersFromNeighbors` | Face correctness across chunk edges (record) |

### Lighting on mesh

At mesh time, sky light is cast down open columns then **flooded** into caves (attenuation). Block light propagates from emissive voxels. Packed into vertex attributes for the terrain/water shaders (see graphics doc for cave fill / sun shadow mute).

### Greedy meshing face keys (issue #106)

`Chunk::buildSectionGreedy` materializes the face inputs of every slice cell
**once** into compact per-cell face keys (thread-local workspace, reserved
per worker): the voxel pair straddling the face plane plus the biome owner
color of each side (`Chunk::buildMeshRanged` is the unclipped explicit-range
probe entry that bypasses occupancy metadata clipping). The greedy width/height expansion then evaluates the
merge rules on these key fields — no voxel/shell re-sampling and no biome
array lookups per probe. The key carries the raw pair (not just the cell's
classified face) because the merge rules accept a candidate whose own
visible face is the opposite face of a different transparent block, and they
merge faces fronting air with faces fronting transparent blocks; a pure
"same face" equality key cannot express those boundaries. The upper half of the second key stores light on both sides. Faces merge only when they share the same RGB block light and continue the same sky light gradient (see below). Each lit vertex averages the four adjacent open-side RGB samples. The
merge semantics are pinned byte-exact by `tests/test_mesh_facekey.cpp`
(deterministic scenes plus the `--hash-corpus` dev tool).

**Vertex AO (issue #566).** AO belongs to the unit face, not to the merged
quad. Each slice packs the occluders on the open side of its faces into one
bit row per `u`, including a one-cell ring from the neighboring chunk or
section. A 512-entry table (`kFaceAoTable`) turns a face's 3×3 neighborhood
into its four corner values. Faces merge along an axis only when their four
values match and are constant along that axis, so a merged quad interpolates
exactly like the unit faces it replaces: open floors still merge in two
directions, and a contact strip still merges along its wall. The quad is
split along its brighter diagonal, so a dark corner looks the same on every
vertex, axis and sign. The fluid pass is exempt: the water shaders do not
read vertex AO, and fluid quads store the unoccluded value. LOD columns also
stay unoccluded.

Measured on an RTX 4070 Ti at 1080p with 361 chunks, before → after:

| View | Opaque triangles | Opaque arena bytes | Shadow p50, Medium | Opaque p50, Medium |
|---|---|---|---|---|
| `forest` | 3.28 M → 4.70 M | 142 → 205 MB | 0.250 → 0.366 ms | 0.490 → 0.54–0.74 ms (noisy) |
| `mountains` | 1.82 M → 2.64 M | 80 → 115 MB | 0.275 → 0.389 ms | 0.304 → 0.373 ms |
| `plains` | 2.81 M → 3.96 M | 120 → 171 MB | 0.227 → 0.319 ms | 0.330 → 0.383 ms |

The AO change exceeds the [review margins](rendering-v2.md#measurement-contract-and-review-budgets)
for GPU time and allocation growth. The mesh build median stayed within the
noise between runs (about 1.55 ms per chunk).

**Corner sky light (issue #567).** Each corner of a block face averages the
sky light of the open cells that share it on the open side. Cells that block
sky light do not count, so walls do not darken a floor. The diagonal cell
counts only if a side cell connects it to the face, so light does not leak
through a closed corner. Cells below the world do not count either. The AO
occluder bits identify the blocked cells, and `testSkyLightOccluders` pins
that equivalence.

Faces merge while their corners continue the linear gradient of the first
face, so a merged quad again interpolates like its unit faces. The quad
diagonal weighs AO and sky light together. Fluid quads still average all four
cells, and detail plants and LOD columns keep one value per face or column.

Foliage wind moves vertices only, so a different merge can bend a leaf quad
differently. This is visible only on faces seen edge-on.

Measured with the setup above, before → after:

| View | Opaque triangles | Opaque arena bytes |
|---|---|---|
| `forest` | 4,698,812 → 4,694,872 | 204.6 → 204.4 MB |
| `mountains` | 2,638,290 → 2,639,870 | 115.4 → 115.5 MB |
| `plains` | 3,960,696 → 3,946,844 | 170.7 → 170.1 MB |

GPU pass times stayed within the noise between runs. The mesh build median
rose from about 1.67 to 1.79 ms per chunk (75 chunks, 675 builds).

### Sectioned meshes (issue #107)

The logical chunk stays 16×256×16, but its full-quality render mesh is one
payload per vertical **16³ section** (the same 16-slab tiling as the
occupancy metadata). Section `s` owns every greedy face whose owning voxel
lies in `y ∈ [16s, 16s+15]`; the owner-side gating clips the greedy rect to
the section, so quads never cross a section boundary and each section can be
rebuilt and re-uploaded independently (a quad that would have merged across
a boundary is split — a small, measured quad increase).

- **Dirty granularity**: an edit marks its own section, the section above/
  below when the voxel sits on a section Y boundary, the horizontal
  neighbor's `y/16` section for x/z border writes (mirror), and a
  conservative light range: emissive edits spread ±15 (`kLightBfsRadius`), other edits cover the
  skylight column down to its first blocker. Lighting itself is recomputed
  **chunk-wide** for every build, so rebuilt sections sample exactly the
  field a whole build would produce — no seams at 16-block boundaries
  (regional lighting is future work; deep horizontal flood beyond the
  conservative range is its known frontier).
- **GPU layout**: chunk geometry lives in four shared device-local arenas
  (opaque/water x vertex/index) owned by the WorldRenderer; each section
  holds an aligned range pair (`Chunk::SectionGpuSlot`). Published ranges
  are immutable: a remesh allocates fresh ranges for the dirty sections,
  atomically swaps in the replacement slot table, then retires the replaced
  ranges frame-aware. Draw submission is indirect: one command per live
  section (section-local indices rebased by the command's `vertexOffset`),
  grouped by arena page pair.
- **Builds**: `buildMesh(result, gen, rev, sectionMask)` builds exactly the
  masked sections in one worker job (batched — no tiny-task overhead for
  initial generation, which masks all 16 sections); an empty section skips
  meshing entirely and clears its slot content on upload. The dirty mask is
  captured at dispatch like the mesh identity, re-armed when a publish is
  rejected, and expanded to a whole-chunk build when no sectioned GPU state
  exists yet (LOD promotion, first build) or while an earlier full-quality
  result still awaits upload.
- **Tests**: `tests/test_chunk_lifecycle.cpp` pins the dirty-propagation
  contract and the partial-rebuild ≡ full-rebuild section equivalence;
  `tests/test_mesh_facekey.cpp --edit-bench` reports the edit scenarios
  (mid-section, Y boundary, chunk border, burst, spread) against
  whole-chunk rebuilds.


#### Skylight halo measurements

A retired chunk supplies air to the light halo. The render bridge marks all
sections of its eight resident neighbors dirty. A neighbor with a running mesh
or light-cache job keeps the mask until publication re-arms the build.

Windows Release, MSVC 19.52, Ryzen 7 9800X3D. Compared the lighting and meshing
code in `6ea8da0` and `d7682d9` on the same generated voxels with all eight
neighbors present. With `FT_VOX_TELEMETRY=1`, run
`test_mesh_facekey --bench-corpus 25 97 9` and `test_mesh_facekey --edit-bench 41`.
The corpus covers 75 distinct chunks across seeds 1337, 4242 and 9001, for 675
builds per version. Halo snapshot filling and terrain generation are outside
the timed mesh build. Vertex and index totals count each chunk once and include
opaque and water geometry.

| Corpus | Median mesh build before → after | Vertices before → after | Indices before → after |
| --- | ---: | ---: | ---: |
| Least underground air (19 chunks) | 2.02 → 1.46 ms | 73,408 → 74,372 | 116,064 → 117,510 |
| Most underground air (19 chunks) | 2.52 → 1.91 ms | 145,056 → 146,212 | 226,944 → 228,678 |
| All 75 chunks | 2.33 → 1.73 ms | 453,312 → 458,848 | 708,900 → 717,204 |

The two subsets are the bottom and top quartiles by air voxels 12 to 64 blocks
below each column's heightmap. Their times are medians of the per-chunk medians.
The overall row uses every build. The mean skylight stage fell from 0.821 to
0.247 ms and overall mesh p95 fell from 2.97 to 2.41 ms. Across the corpus,
vertices rose 1.22% and indices rose 1.17%.

| Edit scenario | Median partial rebuild before → after | Median full rebuild before → after |
| --- | ---: | ---: |
| Surface placement | 1.63 → 1.11 ms | 2.48 → 1.98 ms |
| Section boundary | 1.50 → 1.01 ms | 2.51 → 1.98 ms |
| Chunk border | 1.61 → 1.12 ms | 2.49 → 1.99 ms |
| Burst in one section | 1.25 → 0.77 ms | 2.49 → 1.98 ms |
| Edits across eight sections | 2.53 → 2.04 ms | 2.52 → 1.99 ms |

The dense skylight plane grows from 81 to 529 KiB per worker, an increase of
448 KiB. These sizes cover the plane alone. The light flood queue reuses
thread-local capacity that depends on the scene.

---

## 6. ChunkPool, record pool and ThreadPool

### `ChunkPool` (`ChunkPool.hpp`) — render handles

- Preallocated / recycled `Chunk` render handles
- Avoids allocator thrash when streaming
- Owns `ChunkGpuSlotPool` (`ChunkGpuSlotPool.hpp`, issue #600): per-section GPU
  slot tables and cached indirect draw descriptors (~3.2 KiB per active chunk)
  are borrowed during `prepareGPUUpload()` (ALLOCATE phase, keeping PUBLISH
  infallible) and returned on `releaseGPU()` / `releaseGPUDeferred()` or when a
  chunk becomes slotless, keeping idle `Chunk` handles compact (~240 B).
- Acquisition uses `Chunk::ResetMode::ForGeneration`: lifecycle, mesh, and
  cache state is reset, but voxel clearing is deferred to `generateTerrain()`.
  Consumers must wait for generation before reading voxel data. Release uses
  the default full reset. Pool acquire/release only ever see **unbound**
  handles (the adapter unbinds before releasing).
- Grows with view distance / pressure (see git history for pool growth fixes)

### `VoxelWorld` record pool — authoritative backing (issue #206)

- Pointer-stable `WorldChunk` records with the same back-pressure contract as
  `ChunkPool` (acquire returns null when the free list is empty; incremental
  growth via `chunkPoolGrowStep`, hard cap `kMaxChunkPoolCapacity`). The world
  grows it toward `estimateChunkPoolCapacity(maxRenderDistance)` inside
  `updateStreaming`, so a headless consumer needs no external growth.
- Owns the `VoxelPool` (64 KiB voxel blocks), `BorderPool` (17 KiB border
  blocks) and `ColumnPool` (4.1 KiB per-column biome/height/drainage blocks,
  issue #600) the records borrow from; all three are CPU-only and live in
  `ft_vox_core`. Idle `WorldChunk` records stay compact (~328 B) and acquire a
  `ColumnStorage` block only when generated/populated, returning it on unload
  (`ResetMode::Full`).
  Border blocks are kept after generation only while a render consumer is
  attached (`setRenderConsumer`, issue #602).
  Voxel blocks support pinned `VoxelSnapshot` readers with copy-on-write
  (contract: `docs/simulation-render-contracts.md` §10, "Voxel snapshots").

### `ThreadPool` (`Core/ThreadPool.hpp`, relocated from `Engine/` in #206)

- Work-stealing workers for **terrain generation** (world side) and
  **meshing / light caches** (render side)
- Priorities via task priority helpers (near camera first)
- Biome maps use up to eight Low-priority tile lanes, yielding back to the pool
  after each tile. High/Normal work is searched across all queues first. The
  final tile publishes via an atomic completion count; workers never wait for
  child tasks. `DeveloperUi` still permits only one map build at a time.

**Rule:** GPU upload, VMA destroy, and descriptor/buffer free related to live draws happen on the **main thread** after appropriate retire delay — never free mesh buffers still referenced by in-flight frames.

---

## 7. RenderWorldBridge (derived projection) + VoxelWorld (streaming)

Files: `src/Renderer/RenderWorldBridge.hpp` / `RenderWorldBridge.cpp` (derived
render projection), `src/World/VoxelWorld.hpp` / `VoxelWorld.cpp` (authoritative
world).

**Issues #206 / #207:** streaming residency, terrain publication, logical edits
and persistence live in `VoxelWorld` (CPU-only). The renderer-owned
`RenderWorldBridge` **references** the host-owned world (never owns it) and runs
the derived render pipeline; it replaced the temporary `ChunkManager` adapter
(removal status:
[`simulation-render-contracts.md`](simulation-render-contracts.md) §10). It
converts `Camera` + `RenderSettings` into plain world inputs, drains the world
event stream to keep its render handle map in sync (and projects already-resident
records on attach). The per-frame sequence is unchanged:

### Pipeline

CPU work in `Engine::tickStreaming` (runs after swapchain acquire in `Engine::run`):

```text
processFinishedJobs          (world gen publish → render mesh/light publish → deferred edits)
processDeferredReleases      (per-handle delay → retire GPU → render pool recycle)
updateStreaming              → world: enqueue loads / mark unload; bridge: bind/unbind handles
processChunkLoading          (world record acquire + render handle bind)
generatePendingVoxels        (world: async terrain jobs)
meshPendingChunks            (render: async mesh; shell filled via world on main)
updateEntityLightCaches      (render: async light-cache-only jobs; issue #172)
updateVisibility + collectDrawList / collectShadowList
```

Each unloaded render handle waits its own 3 release passes (`DeferredReleaseQueue`), so continuous unloading never delays older handles. A pass releases at most 64 mature handles, or 1/8 of the mature backlog if that is larger, to spread out mass unloads.

GPU mesh upload is **not** in `tickStreaming`. It runs later inside `WorldRenderer::recordFrame` **preRecord** via `uploadPendingMeshes` (after acquire, same command buffer as draws).

### Distance model

- **`minRenderDistance`** (blocks, default 192) — near band: full mesh  
- **`maxRenderDistance`** (blocks, default 512) — stream/unload radius; far band may use **LOD mesh**  
- **LOD mesh** (issue #572) — starts at twice `minRenderDistance`. Dispatch consumes the chunk's dirty sections (the build covers the whole chunk; left set, the chunk would return to the mesh queue forever), and marks that land while the build is in flight survive to re-arm the chunk at completion. Each column is split into runs of blocks, from the top:
  - A run that ends above air or water, with at most 8 blocks other than foliage, is *floating* (canopy, bridge, thin ledge). It keeps its real blocks, with sides and an underside.
  - The first other run is the *ground*. It is filled down to the bottom of the world, so the terrain has no holes. Caves and thicker overhangs become solid.
  - Water keeps its surface and its bed. Small plants are dropped.

  Equal faces merge greedily. Both sides of a chunk border classify columns the same way from the neighbor shell, so LOD chunks meet without cracks. Against an opening in a full mesh, or a neighbor that is not loaded, border faces go 16 blocks deep. LOD faces have no AO and full sky light, reduced below floating parts.
- **`streamFrontBias`** (default 0.30, capped at `kSafeMaxStreamFrontBias` = 0.55) — view-direction load bias: chunks ahead of the camera count as closer (load first). The cap is not arbitrary: ahead reach is `maxRenderDistance / √(1−bias)`, so `bias ≤ 1 − 1/1.5² ≈ 0.556` (×1.49 ahead at the cap) is the largest value that keeps `desired footprint ⊆ unload hysteresis radius` (1.5× view distance) — see `kSafeMaxStreamFrontBias` in `StreamHelpers.hpp`
- Load queue is **distance-prioritized** (not pure FIFO) and maintained **event/increment driven** (issue #108). The desired-chunk footprint is stored as per-row X spans (`ChunkDesiredFootprint` in `StreamHelpers.hpp`): stationary frames — and movement that stays within the current 4-block streaming anchor — do **no** candidate maintenance at all; crossing an anchor or a chunk boundary triggers an O(r) incremental reconciliation (`FootprintDiff`); a camera rotation beyond ~10° (`kStreamHeadingCosThreshold`) matters only while `streamFrontBias > 0` and re-reconciles the footprint from full rows. Full rebuilds are reserved for teleports, render-distance or front-bias changes (compared via `streamFrontBiasChanged`, epsilon + clamp-normalized). The queue is a binary heap (issue #608): each reconciliation drops candidates that left the footprint (a row-span lookup, no hash set), refreshes the biased distance of the survivors and re-heapifies in O(n); each load then pops in O(log n). Pop order is a total order, `loadsBefore`: biased distance, then z, then x, so it does not depend on the queue layout. The queue holds only live candidates, each once (`qLoad` in benchmark reports is its size). Out-of-range unloads run on chunk-cross / settings change and at least every `kUnloadCheckIntervalFrames` (60); unload hysteresis is 1.5× view distance, unchanged. Dispatch counters (`StreamingMaintenanceStats`, reported per benchmark) cover the zero-work / incremental / heading / full split, rows visited per reconciliation and candidate churn; benchmark reports the **measurement window only** (warmup excluded).

### Draw lists

| API | Output |
|-----|--------|
| `collectDrawList` | GPU-ready + frustum-visible chunks |
| `collectShadowList` | GPU-ready casters within `shadowDistance` XZ |

### Edit API

`deleteVoxel` / `placeVoxel` / `isVoxelActive` / `getChunkAtWorldPos` for dig/build and raycast from `Engine`.

### Concurrency

- `shared_mutex` around chunk map  
- Chunks mark `inTransit` while worker jobs run  
- Terrain dispatch is fire-and-forget onto `ThreadPool`; workers push results to a completion queue drained on the main thread (`VoxelWorld.cpp`), which then clears transit flags  

---

## 8. Terrain generation (`TerrainGenerator`)

File: `src/Chunk/TerrainGenerator.hpp` / `TerrainGenerator.cpp`.

### Stack

- **FastNoise2** node graphs (domain-warped continental, peaks/valleys and
  ridge fields, temperature, humidity and caves)
- Seeded; **thread-local** generators via `getThreadLocal(seed)` for worker safety  
- `NOISE_OFFSET` avoids origin symmetry artifacts  
- A 56x56 extended window keeps thermal erosion, biome tint smoothing,
  border shells, and cross-chunk vegetation deterministic around the 16x16 core.
- Terrain shaping includes erosion-driven badlands/cold plateaus, per-biome
  3D surface perturbation, sharp mountain ridges and a world-aligned
  drainage graph with stepped channels, lakes, estuaries and local ice.
- Underground shaping combines the existing cheese and ravine fields with two
  ridged spaghetti fields and a low-frequency cavern field. The additional
  fields are sampled on a world-aligned half-resolution 3D grid below y=96,
  shared by the chunk core and border shell to bound cost and prevent seams.
- A low-frequency moisture field and two layers of seeded basins select
  supported cave lakes. Lava owns the deep table through y=11 and
  volcanic columns may contain deterministic pockets through y=24.
- Deepslate transitions gradually below y=24. Ore start heights use uniform,
  high-biased, mid-triangular, or deep-triangular distributions; emerald is
  restricted to mountain columns and badlands receive extra gold candidates.
- A deterministic post-pass adds cube-based dripstone, wet-cave moss, and
  volcanic magma without specialized geometry.

### Output (`ChunkData`)

| Field | Meaning |
|-------|---------|
| `voxels` | Full chunk block types |
| `borderVoxels` | 1-thick shell for neighbors |
| `biomes` | Per-column biome |
| `heightMap` | Surface height per column |
| `grassColors` / `foliageColors` | Packed RGBA for mesh tint |

### Biomes

`BiomeConfig` per `BiomeType`: surface/subsurface/underwater blocks, tree and
ground-cover densities, grass/foliage colors, snow/cacti flags, and 3D surface
perturbation amplitude.

Biome selection is a multi-noise pipeline:

1. Continentality selects ocean, coast, flatland, hill, or mountain terrain.
2. A temperature × humidity matrix selects the primary climate biome.
3. Weirdness, erosion, and local relief select structured variants and rare
   biomes without changing chunk-order determinism.
4. River reaches override land at their local level. Deep submerged mouths
   keep their marine biome. See [regional drainage](river-drainage-plan.md).

The 31 biomes include the original climate set plus flower meadows, cherry
groves, autumn and redwood forests, mangrove swamps, bamboo jungles, moors,
glaciers, frozen rivers, volcanic terrain, oases, mushroom fields, and coral
reefs. Their map colors are indexed by `BiomeType` in `DeveloperUiBiomeMap.hpp` (`kBiomeColors`); the World
panel displays the complete legend in a scrollable child.

Phase 3 feature placers are world-coordinate deterministic and evaluated from
the cross-chunk halo. They include cherry trees, 2×2 redwoods, mangroves,
bamboo, palms, giant mushrooms, coral heads, temperate-ocean kelp, and volcanic
surface patches. Ocean floors use deterministic four-block sand, gravel, and
clay patches. Lily pads and seagrass use flat/cross-plane detail geometry
emitters in `ChunkMeshing.cpp` (covered by `tests/test_mesh_facekey.cpp`).

Notable constants: `SEA_LEVEL = 64`, `BEDROCK_LEVEL`, and
`MAX_TREE_RADIUS = 4`.

### Terrain block textures

`TextureType` is append-only. Every value before `COUNT` has a matching
`kBlockLayers` entry in `MinecraftTextures.hpp`. Phase 3 bundles the required
Minecraft-compliant textures for cherry and mangrove wood, bamboo, mushroom
blocks, basalt, blackstone, magma, and five coral blocks under
`ressources/textures/`; an external compliant resource pack may override them
through `assets/minecraft/textures/block/`.

Magma is emissive and participates in propagated block lighting. Cherry and
mangrove leaves use the shared transparent foliage/wind material policy.

### Queries

- `getBiomeAt(worldX, worldZ)`  
- `getBiomeRegion(...)` — batch grid for World map UI (SIMD-friendly uniform grid sampling)  
- `test_terrain --histogram [size] [step] [seed]` — manual biome calibration
- `test_terrain --height-histogram [chunk-grid-size]` — height/performance calibration
- `test_terrain --profile [chunk-grid-size] [seed]` — per-stage terrain timings
- `test_terrain --world-stats [sample-grid-size] [seed-count]` — combined world report
- `ft_vox --seed N --benchmark seconds` — automated wide-orbit streaming benchmark

Generation is **horizontal infinite** in practice (chunk X/Z); vertical extent is fixed chunk height.

---

## 9. Passive mobs (`Entities/`)

Files: `src/Entities/MobSystem.*` (simulation), `src/Entities/MobModel.*` (articulated box models), `src/World/WorldMobView.hpp` (CPU world seam), `src/Sim/GameSimulation.*` (owner/advance). Rendering side: `MobRenderer` — see [`vulkan-graphics.md`](vulkan-graphics.md).

Four passive species (`MobSpecies`: Cow, Pig, Sheep, Chicken) live in the world with a
simple ambient AI. There is intentionally **no** combat, health, breeding, babies,
death, or persistence: the population is deterministic from the world seed and
recreated as chunks stream in and out.

### Simulation contract

- **Fixed step 60 Hz** with up to 8 catch-up steps per frame; visual state is
  interpolated (`renderStates`) from previous/current positions and yaws. Steps
  beyond the budget are counted (`droppedSteps`), never accumulated. Suspended
  (positions frozen, accumulator cleared) while paused, unfocused, mobs toggled
  off, or benchmarking.
- **Reuse of player physics:** mobs are `physics::Body` volumes moved through the
  same `VoxelCollisionWorld` solve as the player, sampled via `WorldCollisionView`.
  No chunk pointer survives an update: the `WorldMobView` seam is scoped per frame
  and must be destroyed before streaming/edit publication.
- **`tickMob`** is a free function (one fixed-step controller) so tests drive it
  without an engine: walk/idle cycles (3–8 s / 2–6 s), progressive yaw turns,
  neighbor separation, cliff/water probes one body-width ahead, one-block steps
  via a physical hop (never a teleport), buoyancy + shore seeking in water, and
  a re-target when stuck or when terrain is unavailable (`waitingForTerrain`).

### Spawning and population (all constants in `MobSettings`)

| Knob | Value |
|------|-------|
| Capacity | 48 mobs |
| Group size | 2–4 of one species |
| Spawn band | 24–80 blocks from the observer, capped by loaded radius |
| Retire | beyond 112 blocks, or when the mob's terrain sample is unavailable |
| Spawn scan | every `spawnInterval` (0.5 s), ≤`maxGroupAttemptsPerScan` (4) group attempts per scan |

- Group eligibility, species and member layout are deterministic functions of
  the **world seed + chunk coordinates** (no shared global RNG sequence), and a
  processed group cannot duplicate while it stays in the active zone. The exact
  active population may still vary with terrain publication order and observer
  streaming state (capacity, spawn band and scan budget decide the rest).
- `WorldMobView::surface` only accepts feet positions on **grass with a fully
  air column above**, in temperate biomes (plains, flower meadow, forest, birch,
  autumn forest, cherry grove), read from **published voxels** — never inferred
  from procedural height.

### Render handoff

`MobRenderState` (species, interpolated position/yaw/gait/stride, idle look,
flap) is a plain CPU struct produced by the simulation's bounded snapshot
(`sim::GameSimulation::mobSnapshots`, filled in place like
`MobSystem::renderStates`); the Engine samples each mob's entity light from
the bridge, and `WorldRenderer::setMobs` takes the result. `MobRenderer::prepare` builds each part transform once and
scatters copies into per-pass contiguous instance slices for the camera pass
and the three shadow cascades (issue #130: one instanced draw per populated
static part batch). Each render state also carries
`localSkylight` / `localBlockRgb` sampled per frame from the chunk light caches
(trilinear over packed 16-bit voxel light, `RenderWorldBridge::sampleSmoothedLight`)
— a derived presentation step OUTSIDE the simulation (issue #208; headless
snapshots leave the light unassigned).
UI: Player/Gameplay panel "Passive mobs" toggle (`DeveloperUi`, issue #184) with
active/visible counters in the Overview console; CPU time
under the `Mobs` profiler scope, GPU under `GpuPass::Mobs` / `MobShadow0-2`.

### Entity light caches (`ChunkLightStorage`, issues #128/#172)

Each near-camera chunk may hold a packed 128 KiB light cache (skylight + RGB
block light) acquired from the pooled `ChunkLightPool`. Residency is governed by
**acquire/release hysteresis** around the camera: caches are acquired at 128 m
(the mob spawn/wander range — mobs retire beyond 112 m) and retained until
144 m — a 16-block margin (~+12.5%) that absorbs in-chunk camera movement
(a 16 m chunk never crosses both thresholds in one step) — so camera jitter
around the acquire edge cannot oscillate allocations.

Cache acquisition is **decoupled from meshing** (issue #172): a `MESHED` chunk
entering the radius gets a dedicated async light-only job
(`RenderWorldBridge::updateEntityLightCaches` → `Chunk::buildLightCache`) that
computes the same chunk-wide light field a mesh build would and publishes only
the storage after generation/revision/intent validation. It never touches chunk
state, dirty sections, mesh payloads or GPU upload flags — a valid render mesh is
never invalidated by cache residency. Real mesh builds still populate the cache
when it is wanted, so no light work is duplicated when a remesh was due anyway
(except LOD builds, which populate a no-halo cache).

The light-only pipeline has its **own telemetry** (issue #173 review), disjoint
from the mesh path:

```text
updateEntityLightCaches
  -> LightCacheQueue        (queue-wait worker sample)
  -> LightCache worker      (job execution worker sample)
  -> lightCache.haloCapture / lightCache.haloFill
  -> lightCache.skylight / lightCache.blocklight
  -> lightCache.build(sample-sum)
```

`MeshBuild` / `MeshLOD` / `MeshQueue` and the `mesh.*` workload stages /
`mesh.build(sample-sum)` totals therefore count **real mesh builds only**.
Observability: the Streaming panel and `[stream]` log report the light queue
(`load/gen/mesh/light`), and the benchmark reports `LightCache` worker jobs plus
`LightCacheQueue` background waits and a `peakPendingLight` peak
(`qLoad/Gen/Mesh/Light=`).

### Tests

- `tests/test_mobs.cpp` — AI behaviors, deterministic population, models; `--profile` prints 48-mob CPU cost (allocation-free per tick).
- `tests/test_chunk_lifecycle.cpp --mobs-profile` — spawning/movement on real generated terrain.
- `tests/test_mob_textures.cpp`, `tests/test_mob_render.cpp` — resource and Vulkan coverage (see renderer doc).

---

## 10. Camera

File: `src/Camera/Camera.hpp` / `Camera.cpp`.

- First-person physical player by default, with explicit debug flight and isometric inspection
- Supplies view matrix, position, and frustum data for culling  
- Engine finds a clear, supported player spawn (`sim::GameSimulation::spawnPlayerOnSurface`, driven by `placeCameraOnSurface`); unavailable spawn falls back to debug flight
- Raycast against voxels for highlight and dig/place (`Engine::raycastVoxel`)  

Player motion is owned by the simulation's `PlayerController`
(`sim::GameSimulation`), not the camera. The CPU-only solver queries published
voxel data through a scoped `WorldCollisionView`, independently of render
meshes and LOD. See [player-physics.md](player-physics.md)
for controls, timing, thread/publication contracts and future entity integration.

---

## 11. Interaction with the renderer

| Engine data | Consumed by |
|-------------|-------------|
| `drawList` chunks | Opaque + water passes |
| `shadowList` chunks | ShadowPass |
| `ShaderParameters` + camera | FrameUBO (filled **before** `recordFrame`) |
| `uploadBudgetThisFrame` | `uploadPendingMeshes` inside **preRecord** |
| `RenderSettings::shadowCascadeFar` / shadow distance | CSM + caster radius |
| Camera in water | `PostProcessSettings::underwater` / UBO flag + `underwaterSurfaceY` (scan up to the local water surface; drives the composite submersion blend, issue #144) |
| `PostProcessSettings` | PostStack composite + effect toggles |
| Overlay highlight / demo players | **OverlayRenderer** via OpaquePass |

`WorldRenderer` does not stream chunks; it only records draws for lists the engine built in `tickStreaming`. Mesh GPU upload is recorded at the start of `recordFrame` (preRecord), not as a separate step before UBO.

---

## 12. World persistence (`src/World/`, issue #180)

Persistent world saves: a **seed + sparse-override** model. The deterministic
terrain generator is always the source of truth; a save stores only the world
identity (seed) plus the voxels the player actually changed. A fresh install of
the engine can therefore reproduce any saved world from `seed +
TerrainGenerator::kGeneratorVersion` and re-apply the stored diff on top.

### Directory layout

```text
saves/<name>/world.meta        16-byte identity: magic 'FTVW', format version, seed, generator version
saves/<name>/chunks/<x>_<z>.chunk   one sparse override table per edited chunk ('FTVC', checksummed)
saves/<name>/player.state      45-byte player snapshot ('FTVP'): feet position, yaw/pitch, flight, selected block
saves/<name>/inventory.state   authoritative player inventory snapshot
saves/<name>/items.state       dropped-item entities + high-water ID
saves/<name>/checkpoint.meta   crash-safe checkpoint generation manifest (dedicated server / multiplayer)
```
Note: solo restore may recover or fall back on corrupt `player.state`, while dedicated/checkpoint opens refuse corruption strictly.

All files are little-endian byte-level formats (no struct dumps) — exact
layouts are documented in `src/World/WorldSave.hpp`. Chunk `localIndex` is the
canonical y-major index (`y*256 + z*16 + x`) and `blockType` is the final
authoritative value for that voxel (an override table, not an operation log).

### Format versioning + generator compatibility

`world.meta` carries both a save **format version** (`kWorldSaveFormatVersion`)
and the **generator version** stored at create time. On open, a stored
generator version different from the running `TerrainGenerator::kGeneratorVersion`
is refused (no migration in v1). Consequence: **any terrain change that would
alter generated voxels for an existing seed must bump
`TerrainGenerator::kGeneratorVersion`** — otherwise saved-world overrides would
be re-diffed against a different base and silently corrupt the restored terrain.
Pure additive changes (new biomes/blocks that leave existing seeds' voxels
untouched) do not require a bump.

### Lifecycle integration (`VoxelWorld` / `RenderWorldBridge`)

- **Open** (`VoxelWorld::openWorld` → `WorldPersistence::openOrCreate`,
  called from `Engine::initializeNoiseGenerator` before any generation):
  validates/creates `world.meta`, cleans leftover `.tmp` files (an interrupted
  atomic write is never authoritative), then loads every chunk file into an
  in-memory override index.
- **Apply**: freshly generated chunks get the stored overrides re-applied after
  deterministic generation (async gen jobs + the synchronous bootstrap path),
  so procedural output and saved edits compose deterministically.
- **Capture**: edited chunks are captured **before pool release on unload** —
  the current value of every edited voxel is copied out and the chunk can be
  recycled immediately.
- **Write**: a dedicated `SaveService` `std::jthread` does all disk I/O (never
  the shared gen/mesh `ThreadPool` — disk stalls must not starve worldgen).
  Requests are superseded per chunk coordinate (the last enqueued request
  wins; doomed older requests are dropped without I/O), the worker keeps only
  the edits that differ from the generated terrain, and every file is written
  tmp + rename (crash leaves the previous file or the complete new one, never a
  mixture).
- **Base values** (issue #598): a `WorldChunk` records the generated block of
  each voxel at its first change since `generateTerrain()`, and the capture
  passes it along with the edit (`ChunkEdit::baseType`, in memory only). The
  base of an edit is unknown when the chunk did not see that first change:
  edits deferred on a chunk that is not generated, edits made while no world
  was open, voxels past `WorldChunk::kMaxRecordedBases` (8192, or 32 KB per
  chunk), or a saved override that already equals the terrain. The worker then
  generates the chunk again for that save
  (`WorldPersistence::Status::baseRegenerations` counts them); it never guesses.
  Any code that writes voxels without `WorldChunk::setVoxel()` breaks this rule
  for a world that can be saved.
- **Close** (`closeWorld`): capture-all + flush + service shutdown; the
  world then behaves exactly like a never-opened one. `~VoxelWorld` runs
  the same path as a safety net (the bridge quiesces its render jobs first).

### Engine wiring (Phase 5; facade host since issues #208/#209)

- `--world <name>` (CLI) → `Engine::requestOpenWorld` → consumed by
  `sim::GameSimulation::initialize` inside `initializeNoiseGenerator` before
  generation. If the stored seed differs from an explicitly requested
  `--seed`, the open is **refused** and the session runs transient (identity
  is never overwritten, `openWorldError()` surfaces why in the World panel);
  without an explicit seed the stored seed recreates the `TerrainGenerator`.
- Player state (`player.state`) is restored on open when present (position is
  kept verbatim — no surface snap) via `sim->finalizePlayerSpawn`, and written
  in `~Engine` through `sim->savePlayerState(camera yaw, pitch)` (the
  authoritative body + the host-supplied presentation orientation) before the
  final flush; `sim->shutdown()` then force-closes the world unconditionally.
- **Transient / benchmark worlds run persistence-disabled**: `reloadWorld`
  closes any open world first (through the bridge's quiesce + the world's
  refusable close), so a benchmark can never write into a user save. Sessions
  without `--world` never create files. Combining `--world` with `--benchmark`
  is a CLI error (fail-fast) rather than a silently ignored flag.
- **World transitions never recreate Vulkan objects for CPU state**: the
  simulation swaps only CPU world/generator/player/mob state; the Engine
  keeps the device, swapchain, renderer and ImGui alive across
  initialize/reload (the epoch barrier resets the derived projection, and
  `reloadWorld` waits device-idle + flushes the retire queue around the
  bridge swap — issue #209).

### Failure policy

- Last known-good data is preserved: writes are atomic, and a failed open
  never overwrites identity.
- Corrupt chunk files are loudly reported (`status().lastError`, World UI
  panel) and **skipped** — that chunk falls back to procedural generation.
- Seed / generator-version mismatch = refuse to open; the session continues
  without persistence rather than exiting.
- Corrupt `player.state` is reported and ignored (fresh spawn) — never
  teleports the player.

Tests: `tests/test_world_save.cpp` (format layer), `tests/test_world_persistence.cpp`
(service, facade, RenderWorldBridge integration, player state),
`tests/test_save_edit_bases.cpp` (saves compared byte for byte with saves that
generate the chunk).

---

## 13. Networking (status)

`ft_vox_server` uses the v2 IPv4 UDP adapters in `src/Network/`. The IO
worker validates packets and manages scoped sessions. The main thread owns
the simulation and creates, spawns and removes remote players at tick
boundaries. Phase C1 (#253) applies bounded input through the 120 Hz
walking controller and publishes fresh authoritative player snapshots to
the CPU-only client adapter. See the [dedicated server guide](dedicated-server.md).

The older Boost.Asio UDP prototype builds only into `test_network`. The
graphical `Engine` connects to `ft_vox_server` via the v2 IPv4 UDP client
(`--connect`, `ClientWorld`, `EngineMultiplayer.cpp`, native Multiplayer UI).

---

## 14. Related docs

- [`vulkan-graphics.md`](vulkan-graphics.md) — Vulkan device, pass graph, shaders, post  
- [`terrain-generation.md`](terrain-generation.md) — noise graphs, biome/block catalog, extension procedures, calibration
- Root [`README.md`](../README.md) — build and controls  
- [`AGENTS.md`](../AGENTS.md) — contributor conventions and architecture map
