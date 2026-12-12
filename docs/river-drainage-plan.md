# Issue draft — Regional drainage and rivers above sea level

## Goal

Allow upland streams, lakes and waterfalls to feed sea-level rivers while
keeping terrain generation independent of chunk loading order. The v2 bed
seals and underground lakes are the starting point. Surface water still uses
Y=64 and the current river channel still uses Y=62.

## Phase 4 — Prototype drainage

- Sample pre-channel relief on a coarse world-aligned grid. Define stable
  shared outlets on region edges from the seed and coordinates.
- Resolve downstream links, ties on flats and depressions. Require a decreasing
  drainage rank, ending at an ocean outlet or a declared terminal lake.
- Accumulate catchment area for discharge. Bound the work per region and
  compare uncached generation cost and peak scratch memory against v2.
- Export a diagnostic map of elevations, downstream links, basins and flow
  accumulation before changing the voxel generator.

## Phase 5 — Elevated watercourses

- Convert links to connected reaches with non-increasing integer water levels.
  Keep level stretches, discrete falls, matching tributary junctions and
  spillways for lakes. Scale width and depth with accumulated flow.
- Share the channel bed and local water level between chunk cores, shells,
  terrain queries, biome maps, freezing, vegetation and bed protection.
  Distinguish intentional waterfall faces from uncontained banks.
- Validate water rendering, swimming, spawning and crossings at different
  elevations. Keep the existing flat-river test until its replacement checks
  connectivity, downhill flow, containment and sea-level outlets.

## Phase 6 — Erosion and integration

- Shape valleys, banks, gravel bars, deltas and wetlands according to slope,
  discharge and biome. Preserve coastlines away from outlets.
- Compare multi-seed maps and flight captures from source to mouth. Check
  negative coordinates, region corners, reversed generation order, parallel
  generation, query parity and headless determinism.
- Record budgets and decide generator version and save compatibility before
  enabling new terrain. Dynamic fluid simulation is outside this proposal.
