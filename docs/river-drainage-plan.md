# Regional drainage and rivers above sea level

Historical v3 reference (superseded). For the current generator 11 behavior see the
[terrain generation reference](terrain-generation.md), [Phase E hydrology](worldgen-v4-hydrology.md)
and the [v4 final sign-off](worldgen-v4-final.md).

Generator v3 replaced the flat river mask. Worlds
recorded with v1 or v2 are rejected because their sparse edits would be
applied to different terrain. There is no automatic conversion.

## Phase 4 — Drainage graph

Each 80 × 80 block cell has one seed-jittered node. Its rank is eight
times the rounded pre-channel elevation plus a three-bit tie breaker.
The lowest strictly lower neighbor among eight receives the flow. Equal
ranks cannot form cycles. Ocean nodes and local minima terminate the path.
A bounded upstream walk counts contributing cells up to six, including
the node itself. This is a width proxy, not a measured volume of water.
One quarter of potential headwaters are selected by hash. All nodes with
inflow continue to a downstream link or a terminal pool.

Export the terrain and graph together with
`test_terrain --atlas 256 32 1337 atlas.csv`. Use the downstream coordinates
to follow a basin and compare node levels with the sampled water surface.

## Phase 5 — Elevated watercourses

The local surface is three blocks below node elevation, clamped to
Y=64–124. Curved reaches descend in up to eight steps between flat pools.
Overlaps take the lower water surface and the deepest bed at equal levels.
Ocean approaches reach sea level before the endpoint. Marking submerged
channel cells prevents another bank from closing the mouth.

Chunk interiors, shells, point queries and biome maps use the same shaping
pass. Bed seals, ice, vegetation and water placement use local levels.
Waterfalls are static voxel columns. Terminal lakes do not overflow or
respond to excavations. Dynamic flow remains outside this generator.

## Phase 6 — Banks and integration

Catchment size controls channel width and depth. Steep reaches cut sharper
banks while humidity softens gentler slopes. Large mouths split around a
bar. The generator leaves deep ocean relief intact at sea-level outlets.
See [visual regression](visual-regression.md) for the four fixed views of
steps, a lake, a confluence and a mouth.

A development sweep over cells −23 through 22 on both axes found a
four-connected path of non-increasing wet surface levels for all 2,187
active links on seeds 1337, 863251 and 4217. This checked terrain samples,
not every voxel or every seed. Six cases are retained in the terrain tests.

### Generation cost

Single-threaded MSVC /O2, seed 1337, 400 chunks per run on a 20 × 20 grid
centered around the origin, median of three paired runs. Times include
voxel generation and differences in terrain content.

| Origin stride | v2 ms/chunk | v3 ms/chunk | Change |
| --- | ---: | ---: | ---: |
| 16 blocks, adjacent | 1.701 | 1.710 | +0.5% |
| 496 blocks, low cache reuse | 1.463 | 1.596 | +9.1% |

The drainage cache adds 1,024 entries of 52 bytes each per worker on
this build (52 KiB). The shaping pass reuses the river and erosion scratch
arrays. The upstream walk is bounded to six stack frames. These are storage
bounds for the new work, not a process-wide peak memory measurement.

### Follow-up

Investigate the sparse sampling overhead before increasing catchment
resolution. Extend coverage to long source-to-mouth flights and generated
worlds with rare overlapping tributaries. A future spillway model would
need a bounded way to route through depressions across region boundaries.
