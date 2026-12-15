# ADR: World Generation v4 Compatibility, Versioning, and Integration Boundaries

- **Status:** Accepted (Epic #338 · Phase A, issue #339)
- **Date:** 2026-12-12
- **Scope:** Generator version policy, save/checkpoint refusal, wire protocol compatibility, headless digests, append-only catalogs, and cross-phase integration boundaries before any voxel-changing World Generation v4 work begins (Phases B–J).

---

## 1. Context

`ft_vox` stores persistent worlds as `(seed, generatorVersion)` plus sparse chunk diffs (`<cx>_<cz>.chunk`) of player-modified voxels (`src/World/WorldSave.hpp`). Unmodified terrain is regenerated on demand from the seed. Similarly, dedicated servers and clients validate terrain compatibility at handshake time, and the headless runner hashes authoritative world state into canonical digests (`FTVHDIG2`).

World Generation v4 (Epic #338) will replace v3's continentality, regional relief, climate coupling, drainage/hydrology, geology, vegetation composition, natural landmarks, and underground networks across multiple child issues (#340–#348). Without an explicit compatibility and boundary contract agreed *before* voxel-changing merges begin, sparse saved edits could silently corrupt landscapes, clients and servers could silently desync terrain, or phases could introduce circular runtime dependencies.

---

## 2. Generator Version & Save Compatibility Policy

### 2.1 Strict Version-Bump Rule

1. **Diagnostic-only Phase A (#339)** keeps `TerrainGenerator::kGeneratorVersion = 3`. All v3 voxel, height, biome, and drainage outputs remain bit-for-bit identical.
2. **Any merge to `main` that changes unmodified voxel output for any seed MUST increment `TerrainGenerator::kGeneratorVersion`** (`3 → 4` on the first voxel-changing PR in Phase B / #340, and subsequent increments if later phases alter voxels on `main` while worlds may already have been created on an earlier intermediate version).
   - No two commits on `main` sharing the same `kGeneratorVersion` may generate different unmodified voxels for the same `(seed, chunkX, chunkZ)`.
   - Additive diagnostic fields (`TerrainSample` extension slots), pure tooling changes, or append-only catalog entries that leave existing seeds' voxels untouched do **not** require a version bump.

**Phase I (#347)** advances generator 10 to 11 for underground carving,
lake-floor sampling and mineral placement. Refuse v10 metadata before
applying sparse overrides. The save format, item and material ordinals,
wire layout and surface sampling contract remain unchanged.

**Phase J (#348)** is evidence-only and **does not change the version**: the
released generator is 11, every refusal path above was re-executed on it, and the
frozen references are `tests/fixtures/worldgen-v4-baseline.json` (generator 11) and
`tests/fixtures/worldgen-v4-targets.json` (the numeric agreement). Measured
evidence, the target verdicts and the tracked follow-ups are in
[`docs/worldgen-v4-final.md`](../worldgen-v4-final.md).

Re-scoping a target at closure is allowed only through the `documented_changes`
section of the target document, and only in this shape — never by deleting a check:

| Field | Rule |
| --- | --- |
| `original` | The §4 bar, verbatim and mandatory. A change that does not keep it is rejected by the gate. |
| `measured_at_closure` | The value measured when the phase closed, per bucket, finite. |
| `min` / `max` | The temporary non-regression band the gate enforces. For `role: target` it must touch `original` (closed intervals): a band separated from the objective would reject the intermediate improvement that closes the gap, so the gate refuses the document instead of widening it silently. |
| `reason` | Why it moved, and which follow-up would restore the original bar. |
| `role` | `target` (compared against `original`: inside it the verdict is `PASS_ORIGINAL_TARGET`) or `regression_guard` (the metric cannot express the objective: only a one-sided guard is enforced, the verdict is `PASS_NON_REGRESSION` or a failure, and it is **never** `PASS_ORIGINAL_TARGET` — a censored value that reaches the bar is not evidence about the uncensored population). |
| `requires_approval` | `true` when the band relaxes an agreed threshold. Those entries are audited as `pending_approval`; the gate then reports `Closure contract: NOT satisfied` until the maintainer decides. |

For `role: target`, a measurement inside `original` passes as `PASS_ORIGINAL_TARGET`
even when it lies outside the accepted band, so a fix that moves back towards the
agreed objective cannot regress CI; `regression_guard` entries are excluded from that
rule by construction. Every numeric §4 requirement must be traced by `contract_audit`
to `required`, `documented_change`, `pending_approval`, `methodology_unresolved`
(with the follow-up and the missing measurement), `external_validation`,
`not_measured` (with a follow-up id) or `visual_rubric` (with a §5.1 axis); an
untraced entry is a gate failure, and `methodology_unresolved` keeps
`Closure contract: NOT satisfied` while leaving the numeric gate independent. The
agent that implements a phase may record a deviation, but it may **not** mark one as
approved, and a satisfied guard is not a demonstration of the objective.

### 2.2 Save & Checkpoint Refusal Policy (No Silent Reinterpretation)

`ft_vox` maintains the existing **fail-closed refusal policy** established in v1/v2 → v3:

- **Solo saves (`world.meta`):** `WorldPersistence::openOrCreate` (`src/World/WorldPersistence.cpp`) validates `meta.generatorVersion == TerrainGenerator::kGeneratorVersion`. Any mismatch returns an explicit failure (`"generator version M, this build provides version N"`) and refuses to open the world, leaving the files untouched on disk.
- **Dedicated server checkpoints (`WorldCheckpoint.cpp`):** Checkpoint manifests record `generatorVersion` and require exact equality with both `world.meta` and the running `TerrainGenerator::kGeneratorVersion`. Incompatible checkpoints are refused loudly before any chunk diffs or player state are applied.
- **No legacy v3 generator retention or automatic migration:** Maintaining parallel v3/v4 terrain pipelines or attempting to project sparse v3 edits onto relocated v4 terrain is explicitly out of scope for Epic #338. Players create fresh worlds for v4.

### 2.3 Multiplayer Wire Protocol & Handshake

- `WireProtocol.cpp` computes the `FTVN generator 1` compatibility fingerprint from `(TerrainGenerator::kGeneratorVersion, CHUNK_SIZE, WORLD_HEIGHT)` and exchanges `Welcome.generatorVersion`.
- `ClientTransport` (`src/Network/ClientTransport.cpp`) rejects any `Welcome` whose `generatorVersion != TerrainGenerator::kGeneratorVersion` or whose compatibility fingerprint mismatches before terrain replication starts.
- **Contract preserved:** World height (`CHUNK_HEIGHT = 256`) and chunk footprint (`CHUNK_SIZE = 16`) remain unchanged in v4 unless approved by a separate ADR.

### 2.4 Headless Runner, Regression Fixtures & Visual Goldens

- `SimDigest.cpp` hashes `world.generatorVersion` into `FTVHDIG2`, and `ft_vox_headless` reports `generator=<N>` in both `SUMMARY` and JSON output.
- Any PR that bumps `kGeneratorVersion` and updates deterministic coordinate fixtures (`test_terrain`, `test_visual_regression`, `test_headless_runner`, or `tests/visual-references/*.png`) must do so explicitly with before/after evidence and an explanation of what moved — never by silently relaxing invariants or tolerances.

### 2.5 Append-Only Persisted Catalogs

- `BiomeType` (`src/utils.hpp`), `TextureType` (`src/utils.hpp`), and `items::ItemId` (`src/Items/ItemTypes.hpp`) are strictly **append-only**.
- Existing ordinals are never renumbered, removed, or repurposed.
- Any newly appended block or biome must update all pinned alignment tables (`kBlockLayers`, `textureTypeString`, `ItemRegistry`, `kBiomeColors`, `BiomeConfig`, and bundled texture fallbacks) and document whether new biomes are ordinary or intentionally rare.

---

## 3. Architectural & Integration Boundaries (Phases B–J)

### 3.1 CPU-Only Authoritative Boundary

World generation remains 100% CPU-only inside `ft_vox_core`:

- **Allowed:** `std`, `glm`, `FastNoise2`, `Core/`, `Block/`, and CPU-allowlisted `Chunk/` headers (enforced by `CoreIncludeGuard` and `ft_vox_assert_cpu_link_closure` in `tests/CMakeLists.txt`).
- **Forbidden:** `Renderer/`, `Vulkan/`, `Camera/`, `Engine/`, `ImGui/`, `SDL3`, `volk`, `VMA`, `miniz`.
- **Execution model:** Generation depends solely on `(seed, worldX, worldZ)` — never on loaded neighbor chunks, generation order, thread count, GPU state, or simulation tick timing.
- **Core/shell parity:** Chunk cores (`16×256×16`) and one-block meshing shells (`ChunkNeighborBorders`) must resolve terrain, caves, fluids, and cross-chunk surface features identically.

### 3.2 Canonical Query & Multi-Layer Ownership

All callers — chunk generation, `getBiomeAt`, `getTerrainSample`, `getBiomeRegion`, `getTerrainSampleRegion`, the Developer UI biome map, and the Worldgen Analyzer — execute the **same canonical 2D column pipeline**.

To keep macro, regional, local, and feature scales cleanly decoupled without circular runtime dependencies, Epic #338 follows a strict directed dataflow:

| Layer / Phase | Issue | Owns | Consumes | Exposes |
| --- | --- | --- | --- | --- |
| **A / Diagnostics** | #339 | `WorldgenAnalyzer`, batch `getTerrainSampleRegion`, v3 baseline, budgets & rubric | Canonical `TerrainGenerator` queries + chunk generation | JSON/CSV/PNG maps, perf metrics, `TerrainSample` extension slots (`regionId`, `geologyId`, `featureMask`) |
| **B / Macro Geography** | #340 | Continentality, oceans/shelves, geographic provinces/regions | `(seed, x, z)` | Continuous land/sea mask, coastal distance/shelf factor, `regionId` / province traits |
| **C / Relief & Erosion** | #341 | Regional relief archetypes, mountain ranges, valleys, plateaus, cliffs, canonical erosion | Macro geography (B) | Continuous pre-river terrain height, slope, ridge/valley signals |
| **D / Base Climate & Ecology** | #342 | Base temperature/humidity (latitude/elevation/continentality/orographic), biome selection, snowline | Macro (B), Relief (C); optional riparian input from E in final ecology pass | Base climate fields (consumed by E without cycles) + final `BiomeType` & material transition weights |
| **E / Hydrology & Coasts** | #343 | Multi-scale watershed/drainage hierarchy, rivers, lakes, waterfalls, estuaries, littoral coasts | Macro (B), Relief (C), **base climate only** (D) | Channel bed/water surface levels, riparian moisture/distance signal (fed back cleanly into D's final ecology & G's flora) |
| **F / Geology & Materials** | #344 | Geological provinces, coherent strata, surface/subsurface rock palettes | Macro (B), Relief (C), Hydrology (E) | `geologyId`, strata/rock column rules |
| **G / Vegetation** | #345 | Forest stands, clearings, species/age diversity, spacing, mangrove supports | Final biome (D), Hydrology/riparian (E), Geology (F) | Bounded `worldgen::FeatureBounds` placements + `featureMask` bits |
| **H / Natural Landmarks** | #346 | Rare large natural formations & volumetric landmarks | Macro (B), Relief (C), Hydrology (E), Geology (F) | Bounded regional plans from `landmarkAtCell`, separate from point samples |
| **I / Underground** | #347 | Regional cave networks, aquifers/cave lakes, connected galleries, cross-chunk mineral veins | Relief (C), Hydrology/bed seal (E), Geology (F) | 3D carving, fluid tables, cross-chunk veins with core/shell parity |
| **J / Integration & Calibration** | #348 | Multi-seed A/B evidence, visual rubric review, budget verification, updated fixtures & docs | All layers (A–I) | Release-ready v4 sign-off |

**Phase H decision (#346, PR #366).** The Analyzer enumerates each regional
owner once per report. Its JSON `landmarks` layer lists intersecting plans in
Z/X order, with family, center [X, post-erosion Y, Z] and inclusive reservation
bounds [minX, minZ, maxX, maxZ]. Bounds describe a conservative footprint,
including the open arch window. They are independent of pixel cadence.
The 64-block inset exceeds every radius, so no outside owner can intersect.
Windows covering more than 4096 cells return `landmarks_complete: false`
and an empty layer. Subdivide such a window to obtain a complete inventory.
This prevents sparse map queries from expanding into millions of proposals.
`TerrainSample::featureMask` remains reserved and zero. Pixel sampling and
interactive biome maps do not resolve regional structures.

### 3.3 Avoiding Circular Dependencies Between Climate (D) and Hydrology (E)

Phase D is explicitly split into two pure stages so D and E never form a runtime cycle:

1. **Base climate (D1):** depends only on `(seed, x, z)`, macro continentality/coast proximity (B), and elevation/orography (C).
2. **Hydrology (E):** consumes B + C + D1 (e.g., precipitation/aridity from D1 to drive runoff and desert/lake behavior) and outputs channel geometry plus riparian moisture/bank signals.
3. **Final biome & ecological integration (D2):** consumes D1 + E's riparian/channel signals to select final `BiomeType` (including riparian transitions, wetlands, frozen vs liquid rivers, and snowline fixes).

### 3.4 Bounded Work, Memory & Halo Contract

- **No global precomputation:** Every query and chunk generation must remain bounded for an unbounded world.
- **No blanket chunk halo explosion:** Rare large landmarks (H) must use a bounded deterministic spatial index / feature cell contract rather than expanding the per-chunk 2D/3D scratch halo for ordinary chunks.
- **Bounded scratch & caches:** `BiomeRegionScratch` retention caps (`kMaxTileDensePoints` default, `kMaxDenseDomainPoints` dedicated UI map), per-worker drainage/regional caches, and `TaskPriority::Low` tile cancellation in `DeveloperUi` remain strictly bounded under the budgets defined in [`docs/benchmarks/issue-339-worldgen-v3-baseline.md`](../benchmarks/issue-339-worldgen-v3-baseline.md).
