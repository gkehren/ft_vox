# Player physics

The normal perspective mode now controls a physical player. `V` switches to
debug flight; isometric inspection always uses flight. Walking can only be
enabled when the whole body fits inside available, non-solid terrain. The
Player / Gameplay panel reports an invalid transition rather than moving the
player into a wall (issue #184).

## Controls and defaults

| Input | Walking | Swimming | Debug flight |
|---|---|---|---|
| WASD | Move relative to horizontal look direction | Move | Move |
| Space | Jump (press immediately, hold to chain jumps on landing) | Swim up; press near surface to jump onto a bank | Up |
| Left Shift | Sprint (forward only, cancelled while crouching) | Swim down | Down |
| Left Ctrl | Crouch / Sneak (lower eye, slow speed, ledge safety) | No action | No action |
| V | Enable flight | Enable flight | Try to enable walking |
| X | No action | No action | Toggle 20 / 125 blocks/s |

One world unit is one block. The body is an upright 0.6 × 1.8 × 0.6 AABB when
standing (eye height 1.62) and 0.6 × 1.5 × 0.6 when crouching (eye height 1.28,
smoothly interpolated over 90 ms). Standing up checks ceiling clearance before
restoring full height; crouching on solid ground clamps horizontal steps to
supported ledges so the player does not walk off a 1-block drop.

`physics::PlayerSettings` centralizes the tuning:
- Speeds: 4.6 walking / 7.2 sprinting / 1.8 crouching blocks/s.
- Ground control: acceleration 55, braking 55 (with exponential ground friction
  5/s on release), and counter-strafe turn acceleration 105 blocks/s².
- Air control: air acceleration 26, air braking 32 blocks/s², passive air drag
  1.2/s on release, and +1.1 blocks/s sprint-jump horizontal boost (preserved
  along the jump direction with gentle drag).
- Vertical curve: asymmetric 3-zone gravity — 31 blocks/s² rising, smoothly
  blended to 23 blocks/s² near the apex (`|vy| < 1.6`), and 40 blocks/s²
  falling; jump impulse 9.0 (clears one block with ~1.28-block apex in ~0.59 s)
  and terminal fall speed 54. There is no automatic full-block step-up.
- Timers: coyote time 110 ms, pre-landing jump buffer 120 ms, and held-Space
  auto-jump cadence 60 ms (bypassed by a fresh Space press).

Water and kelp are non-solid water volumes. Immersion is the fraction of body
volume inside liquid cells, not just a sample at the eyes. Movement blends
towards swimming speed 2.8, gravity 4.5 and vertical drag 5/s. Lava is a separate
non-solid medium with half the swimming speed. A new jump press while less than
90% immersed in water can initiate a surface jump; liquid vertical drag is
suppressed for 250 ms to allow clearing a bank. `blockCell()` (`src/Physics/BlockPhysics.hpp`)
marks fluids (`WATER`, `LAVA`) and low/aquatic vegetation (`SHORT_GRASS`, `FERN`,
`WILDFLOWER`, `DRY_SHRUB`, `LILY_PAD`, `KELP`, `SEAGRASS`) as non-solid; glass,
leaves, ice, sand, gravel, and remaining solid blocks stay solid cubes. Render transparency
does not determine collision. Underwater rendering remains an eye-level effect
in the composite pass, driven by reconstructed scene depth and the local water
surface — still not a physics or volumetric system.

Derived presentation camera feel (`src/Engine/CameraFeel.*`, host-side only,
never in `ft_vox_core`) adds a critically damped landing dip proportional to
impact speed, subtle ground head-bobbing, and a smooth sprint FOV kick
(`80° → 86°`, synced with frustum culling; shadow cascades stay fitted to 86° so
their texel grid is stable). Block targeting ignores these offsets. It is disabled
automatically in flight, isometric, inspection and benchmark modes, and can be
toggled off in the Developer UI (`Player / Gameplay` panel).

## CPU interfaces and ownership

- `Physics/VoxelCollision.hpp`: `Body`, `Aabb`, availability-aware `Cell`,
  `VoxelCollisionWorld`, swept collision/slide, bounded overlap recovery and
  immersion queries. No SDL, Chunk or Vulkan dependency.
- `Physics/PlayerController.hpp`: input intentions in world X/Z, velocity and
  jump/swim rules, fixed-step accumulator and interpolated eye position.
- `Physics/BlockPhysics.hpp`: physical block policy, independent of rendering.
- `World/WorldCollisionView.hpp`: CPU-only scoped query view over `VoxelWorld`.
  Holds the world map's shared lock once, with a bounded lookup cache destroyed
  at scope exit. No chunk/storage pointer escapes into the player or survives
  across frames.
- Derived entity light sampling lives on the `RenderWorldBridge`
  (`sampleSmoothedLight`), not on the collision view: physics consumes
  `WorldCollisionView` directly (issue #207 removed the former
  `ChunkCollisionView` wrapper). Issue #208 removed the temporary
  `ChunkMobWorld` adapter too: mobs run behind `sim::GameSimulation` over the
  CPU-only `WorldMobView`, and the graphical host samples entity light from
  the bridge AFTER the mob snapshot — no path holds the world and render map
  locks at once anymore (both remain main-thread-only).

The engine samples SDL input, maps it to a `sim::PlayerCommand`, then advances
the controller inside `sim::GameSimulation::advancePlayer` before streaming and
rendering. Simulation uses double precision at 120 Hz, with up to eight steps
per frame. Excess whole steps are dropped and counted; the fractional remainder
is retained. Position is interpolated between completed simulation steps, while
mouse look is immediate. Input edges are preserved until a physics step, consumed
once, and cleared when ImGui captures the keyboard. UI capture leaves gravity
running. Pause and focus loss suspend simulation and discard accumulated time
and jump timers; resuming cannot replay a long stall. The pause/focus/benchmark
POLICY is the graphical host's; the simulation implements the suspension
semantics (issue #208).

Collision sweeps only inspect the swept AABB's local voxel range. Slab tests find
the first time of impact and combine simultaneous normals; up to four slide
iterations consume the remainder. A 0.001-block contact skin and a separate
support probe avoid resting jitter and coplanar seam catches. Unknown cells block
sweeps but are never counted as genuine ground. A body already overlapping an
unknown region freezes until it becomes available. Solid penetration recovery
is limited to four corrections and one block total; failure leaves the original
position stationary, with debug flight available for recovery.

The adapter checks readable backing before sampling: missing/prepared chunks
are unknown, generated chunks are usable before meshing/upload, and a read-only
mesh job does not invalidate collisions. Atomic publication of generated backing
is respected; the map lock alone is not a lock on generation data. Negative
world coordinates use floor division. Y below zero is a solid world boundary;
Y at or above 256 is open sky. The existing horizontal camera-coordinate envelope
is retained.

Pending logical voxel edits overlay published backing, ignoring mirror writes
and edits stamped for a previous chunk incarnation. Placement into the current
physical player is refused by the player-aware rule
`sim::GameSimulation::canPlaceVoxel` (issue #209). That rule is a **pure query,
not enforcement**: `placeVoxel` does not call it, so a host that wants
player-aware placement must gate its edit with `canPlaceVoxel` first (the
graphical host does; headless hosts/tests may place inside the body
deliberately). An accepted queued placement blocks movement before its mesh is
ready, so the player cannot enter it during a delayed remesh. A queued deletion
removes collision immediately. Physics does not modify chunk storage, meshes,
upload or retirement behavior.

Spawn searches the already bootstrapped area for support and a clear body volume,
including aquatic positions. If no safe spawn exists, debug flight remains
active with an explanation in the Player / Gameplay panel (issue #184). Reload
resets position, velocity and timers.
Existing streaming benchmarks retain their original center, height and scripted
camera path; physics is suspended throughout the benchmark. On completion or
cancellation, the previous movement mode is restored only if the current body
volume is valid, otherwise flight stays enabled.

## Extension boundaries

Mobs can reuse the query interface, parameterized body and collision solver with
their own controllers. Falling sand/gravel and fluids can share voxel properties
and world queries but will need their own activation, scheduling and update
rules. This change does not introduce entity-to-entity collisions, a rigid-body
engine, an ECS, fluid propagation, damage or network authority.

The physics implementation remains independent of the meshing architecture
introduced by #106 and #107. Incremental streaming (#108), GPU arenas (#109),
and packed vertices (#110) remain out of scope.

## Validation

```powershell
cmake --build build --config Release -j 8
ctest --test-dir build -C Release --output-on-failure --timeout 120
./build/tests/Release/test_physics.exe --profile
./build/tests/Release/test_chunk_lifecycle.exe --physics-profile
```

`PlayerPhysics` covers collisions, different body sizes, jumps, liquid transitions,
timing invariance at 30/60/144/240 FPS, long frames, input-buffer clearing and zero
ordinary heap allocations during steady simulation. `ChunkLifecycle` additionally
checks real chunk availability/publication, concurrent generation, negative
coordinates, deferred edits, remeshing and recycled incarnations.

The standalone real-voxel profile generates seed 42 without rendering, warms up
1200 ticks and measures 12000 ticks including construction/destruction of the
scoped query adapter. It reports mean/p95 CPU time, cells/tick, distance travelled,
terrain waits and dropped steps. It is distinct from the existing fly-through
renderer benchmark. Timing is diagnostic, not a hardware-dependent CI assertion.
The in-game profiler exposes the `Input/Physics` scope and the Player
Diagnostics console window exposes step, query and dropped-step counters
(issue #184).
