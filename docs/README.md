# ft_vox documentation index

This index maps every document under `docs/`. Documents use four explicit classifications:

- **reference** — living documentation that must track the code; update it when you change the system it describes.
- **evidence** — point-in-time reports (phase closures, verification campaigns, review logs) kept as historical record; they describe a merged state and are not expected to track later changes. Several carry a banner saying so.
- **generated** — machine-generated tables verified by a script/CTest; do not edit by hand.
- **reference + evidence** — living contract combined with retained point-in-time verification notes.

## Getting started

- [Building ft_vox](building.md) — requirements, dependency policy, per-platform setup, env vars *(reference)*
- [Headless runner](headless-runner.md) — `ft_vox_headless` CPU-only simulation runner: CLI, scripts, digest *(reference)*
- [Dedicated server](dedicated-server.md) — `ft_vox_server` graphics-free server guide *(reference)*
- [High Trail](high-trail.md) — solo expedition experiment (`--expedition`) *(reference)*

## Engine & architecture

- [Engine and world architecture](engine-architecture.md) — engine loop, chunks, streaming *(reference)*
- [Simulation / render contracts](simulation-render-contracts.md) — authoritative CPU world vs derived render boundary (Epic #204) *(reference)*
- [The gameplay loop](gameplay-loop.md) — items, inventory, commands, entity rules, persistence (Epic #223) *(reference)*
- [Player physics](player-physics.md) — player controller and shared voxel collision solver *(reference)*
- [Terrain generation reference](terrain-generation.md) — noise graphs, biome/block catalog, calibration *(reference)*
- [Workload telemetry](workload-telemetry.md) — CPU workload telemetry (`FT_VOX_TELEMETRY`) *(reference)*
- [Player menus and developer workbench](ui-workbench.md) — UI workbench *(reference)*
- [Stabilization pass final report](stabilization-2026-11.md) — post-Epic #204/#223 stabilization *(evidence, historical)*

## Rendering & Vulkan

- [Vulkan graphics architecture](vulkan-graphics.md) — device path, pass graph, shaders, post *(reference; preset values owned by [rendering-v2.md](rendering-v2.md), water tiers by [rendering-water.md](rendering-water.md))*
- [Vulkan validation and injected overlays](vulkan-validation.md) — validation layers, RTSS *(reference)*
- [Rendering V2 · Voxel Naturalism](rendering-v2.md) — art direction, measurement rules, review budgets; **source of truth for graphics preset tables** *(reference)*
- [Rendering V2 campaign records](benchmarks/rendering-v2-campaigns.md) — historical campaign tables archive, generated from `benchmarks/results/` *(evidence, historical)*
- [Material System V2](rendering-materials.md) — shared surface radiance, AO/SSAO ownership, surface tags *(reference)*
- [Regional atmosphere](rendering-atmosphere.md) — atmosphere and shadowed light shafts (#354) *(reference)*
- [Post-processing and motion stability](rendering-post.md) — post stack *(reference)*
- [Water V2](rendering-water.md) — water rendering Phase G (#356); **source of truth for per-tier water reflection/caustics behavior** *(reference)*
- [Sky, cloud light and wind](rendering-weather.md) — weather (#355) *(reference)*
- [GPU timestamp profiling](gpu-profiling.md) — GPU profiling *(reference)*
- [Visual regression testing](visual-regression.md) — offscreen golden-image harness *(reference)*
- [Camera and screen-space correctness](rendering-correctness.md) — Rendering V2 #351 *(evidence)*
- [Rendering V2 pass work](rendering-pass-work.md) — pass campaign *(evidence)*
- [Rendering V2 integration review](rendering-integration.md) — integration review #358 *(evidence)*
- [GPU validation profile](gpu-validation.md) — authoritative GPU validation execution procedure *(reference)*

## Game UI

- [Game UI interaction](game-ui-interaction.md) — controls, layouts and interaction model *(reference)*
- [Player design system](game-ui-design-system.md) — live **GameUI v2 (Carved Stone & Meadow)** theme tokens, type roles, SDF components and micro-animations *(reference)*
- [Game UI renderer](game-ui-renderer.md) — native Vulkan SDF / 3D block-icon UI renderer *(reference)*
- [Player UI visual direction](game-ui-visual-direction.md) — historical Phase A (Slate) visual direction *(evidence, superseded by [game-ui-design-system.md](game-ui-design-system.md))*
- [Game UI migration and parity](game-ui-migration.md) — migration matrix, ownership, bindings *(reference + evidence)*
- [Game UI and Developer UI verification](game-ui-closure.md) — Epic #298 closure *(evidence)*
- [Slate player UI verification](game-ui-slate-verification.md) — Slate capture validation *(evidence)*
- [Slate player UI closure](game-ui-visual-closure.md) — Slate visual closure *(evidence)*
- [Slate interaction feedback](game-ui-feedback-verification.md) — feedback verification *(evidence)*
- [Slate player navigation verification](game-ui-navigation-verification.md) — navigation verification *(evidence)*
- [Slate Settings and multiplayer verification](game-ui-operational-verification.md) — operational verification *(evidence)*

## Multiplayer

- [Graphical multiplayer smoke](multiplayer-client-smoke.md) — client and hosting guide *(reference)*
- [Multiplayer public-network readiness](multiplayer-public-network-readiness.md) — security limits and deployment scope *(reference)*
- [Multiplayer closure evidence](multiplayer-closure.md) — Epic #245 acceptance gates *(evidence)*
- [In-game multiplayer hosting closure](multiplayer-hosting-closure.md) — hosting closure *(evidence)*

## World generation

- [World Generation v4 — final](worldgen-v4-final.md) — Phase J closure, calibration and sign-off, generator 11 *(evidence)*
- [Worldgen v4 generated benchmark tables](worldgen-v4-benchmarks.md) — GENERATED tables of worldgen-v4-final.md §7, verified by `tests/worldgen_benchmark_summary.py --check` *(generated; do not edit)*
- [Worldgen v4 compatibility ADR](adr/worldgen-v4-compatibility.md) — versioning and integration boundaries *(reference; also listed under ADRs below)*
- [WG-J2 / #376 land-rich profile](worldgen-land-profile.md) — open follow-up *(reference)*
- [WG-J9 / R17 Plains walkability](worldgen-lowland-slope.md) — open follow-up *(reference)*
- [WG-J5 / R24 block raster windows](worldgen-raster-supplement.md) — open follow-up *(reference)*
- [WG-J4 patch-area bounds](worldgen-v4-patch-bounds.md) — patch bounds (#369) *(reference)*
- [Analyzer & v3 reference baseline](worldgen-v4-baseline.md) — Phase A *(evidence, historical)*
- [Continental geography and provinces](worldgen-v4-geography.md) — Phase B (#340) *(evidence, superseded by final)*
- [Regional relief and erosion](worldgen-v4-relief.md) — Phase C (#341) *(evidence, superseded by final)*
- [Regional climate and ecological transitions](worldgen-v4-ecology.md) — Phase D (#342) *(evidence, superseded by final)*
- [Regional hydrology and coasts](worldgen-v4-hydrology.md) — Phase E (#343) *(evidence, superseded by final)*
- [Hydrology review evidence](worldgen-v4-hydrology-review.md) — PR #363 review log *(evidence, historical)*
- [Regional geology and strata](worldgen-v4-geology.md) — Phase F (#344) *(evidence, superseded by final)*
- [Forest stands and vegetation](worldgen-v4-vegetation.md) — Phase G (#345) *(evidence, superseded by final)*
- [Regional landmarks](worldgen-v4-landmarks.md) — Phase H (#346) *(evidence, superseded by final)*
- [Regional underground generation](worldgen-v4-underground.md) — Phase I (#347) *(evidence, superseded by final)*
- [Regional drainage and rivers above sea level](river-drainage-plan.md) — v3 drainage *(evidence, historical)*

## ADRs (architecture decision records)

- [Authoritative wire protocol](adr/authoritative-wire-protocol.md) — wire protocol v5 *(reference)*
- [Game UI backend](adr/game-ui-backend.md) — Game UI / Developer UI backend *(reference)*
- [Gameplay persistence transactions](adr/gameplay-persistence-transactions.md) — generation-based checkpoints *(reference)*
- [Multiplayer checkpoints](adr/multiplayer-checkpoints.md) — player identity and checkpoints *(reference)*
- [Worldgen v4 compatibility](adr/worldgen-v4-compatibility.md) — versioning and integration boundaries *(also listed under World generation)*

## Benchmarks & images

- [Benchmarks index](benchmarks/README.md) — methodology syntheses and raw evidence per issue/PR
- `images/` — screenshots and capture sets referenced by the docs above
- [Images audit 2026-12-20](images-audit.md) — orphan & broken-link audit of `docs/images/` (562 files, point-in-time) *(evidence)*
- `media/` — media attachments (e.g. High Trail)
