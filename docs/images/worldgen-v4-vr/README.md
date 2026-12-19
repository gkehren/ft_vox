# `VisualRegression` — 31 mismatches, reviewable evidence

This directory publishes the original evidence behind §6.4 of
[`docs/worldgen-v4-final.md`](../../worldgen-v4-final.md#64-visualregression--31-mismatches-investigated-references-regenerated),
so the classification can be checked without a Vulkan machine and without rebuilding
anything.

**No golden image is changed by publishing this.** The copies inside this directory are
the historical ones: every `expected.png` is byte-identical to the reference committed at
`6db6387`. The *live* reference set was later regenerated under decision F2, in a separate
commit and after these frames were reviewed — see *Resolution* at the end of this file for
what changed and what it does not prove.

## What is here

| Path | Content |
| --- | --- |
| `sheets/sheet1.png` … `sheet4.png` | The 31 failing scenes, eight per sheet, each row `expected │ actual │ diff`, labelled with the scene name. Quick visual pass. |
| `scenes/<scene>/expected.png` | The reference the run compared against, copied verbatim (byte-identical to `tests/visual-references/<scene>.png`). |
| `scenes/<scene>/actual.png` | The frame the current revision rendered for that scene. |
| `scenes/<scene>/diff.png` | The harness difference image. |
| `scenes/<scene>/metrics.txt` | `mean_abs`, `rms`, `max_abs`, `hot_pixels`/`ratio`, `verdict` — the numbers the comparison used. |
| `scenes/<scene>/errors.txt` | Every error string the scene produced, in order. |
| `scenes.csv` | One row per scene: observed mismatch, **unverified cause**, scene function, invariant result, approval state, the metrics, and the first 16 hex digits of the `expected`/`actual` SHA-256. |

Total ≈ 30 MB (31 scenes × 5 files). That is the point: these are the original
artefacts, at 640×360, not a recipe to regenerate them.

## Comparison failures vs invariant failures

The harness fails a scene for two different reasons, and they are not equivalent:

| Kind | `errors.txt` line | Meaning |
| --- | --- | --- |
| Reference comparison | `reference mismatch: mean_abs=… rms=… hot=…` | The frame is valid but differs from the committed golden. |
| Scene invariant | anything else (e.g. `underwater frame not blue-shifted`, `underwater exposure out of range`) | A functional property the scene exists to assert is broken. |

**All 31 scenes fail on the reference comparison only**: every `errors.txt` in this
directory contains a single `reference mismatch` line and nothing else, which
`scenes.csv` encodes as `observed = reference_mismatch`, `invariants = PASS` and
`invariant_errors = 0`. No scene in the suite reports a broken invariant, and the
non-golden checks that run alongside (`resize-check`, `item-rendering-checks`,
`underwater-optics`, `underwater-exposure`, `water-surface-terms`, `godray-alignment`,
`auto-exposure-meter`, `auto-exposure-adaptation`) all pass in the same run.

That is a statement about *what failed*, not a clearance of the renderer — see the next
section.

## How the run was made

```bash
# from the repository root, at a087248 (tree a380c4e)
ctest --test-dir build -C Release -R VisualRegression --output-on-failure
# equivalently
FT_VOX_VALIDATION=1 FT_VOX_VISUAL_SMOKE=1 \
  build/tests/Release/ft_vox_visual_tests \
    tests/visual-references build/visual-qa
```

| Item | Value |
| --- | --- |
| Mode | **smoke** (`FT_VOX_VISUAL_SMOKE=1`, what ctest sets): `maxMeanAbsError` and `maxRmsError` are multiplied by 5 and the hot-pixel ratio is widened to 0.10. `--strict` / `--update-references` do not set it. |
| Consequence | The 31 scenes fail **with widened tolerances**, i.e. they are large divergences, not borderline ones. |
| Resolution | 640×360 (the `VisualHarness` offscreen size) |
| Renderer | NVIDIA GeForce RTX 4070 Ti, driver 621.47, Vulkan 1.4.357, validation off |
| Determinism | Re-running `--scene cave_basin --scene underwater --scene underwater_deep` reproduced `actual.png` and `diff.png` **bit-identically** (SHA-256 equal) and printed the same metrics |
| References | `tests/visual-references/`, last refreshed in `6db6387` (2026-12-12 04:11) |

## Why a mismatch cannot be attributed to terrain alone

The references were captured at `6db6387`. Two later commits changed the renderer
before the generator reached version 11:

| Commit | What it changed |
| --- | --- |
| `d7682d9` (2026-12-12 15:09) | `water.frag.glsl` and `water_optics.inc.glsl` (transmitted-radiance alpha now comes from a single-texel fetch instead of the filtered background), `composite.frag.glsl` (camera-underwater path), `ssao.frag.glsl`, `ssaoUpsample.frag.glsl`, `godRays.frag.glsl`, and `ChunkLighting.cpp` (cross-chunk skylight) |
| `07c6063` (2026-12-12 15:23) | Light invalidation on chunk unload (`RenderWorldBridge`, `Chunk`) |

So every one of the 31 rows is a **terrain change and/or a deliberate renderer fix**;
none of them can be called "terrain only" from the image alone. That is why the
classifications are marked `visual inspection of the sheets` (provisional) except the
three investigated at full resolution.

**Regenerating the references would not settle it.** Rendering the current revision and
comparing it against a reference taken from the same revision measures reproducibility,
not attribution. Isolating the renderer needs a controlled experiment: the *old*
geometry rendered through the *new* shaders, or the reverse — i.e. a fixed terrain
fixture and a per-commit shader A/B, which the harness does not offer today. Until such
a run exists, the honest statement is "terrain change and/or renderer change", and the
maintainer's visual review decides whether the new image is acceptable.

## How the rows are classified

An earlier version of this README called 30 scenes `EXPECTED_TERRAIN_CHANGE`. That is
withdrawn: it named a **cause** the available evidence cannot establish. The columns in
`scenes.csv` now separate four independent axes, and no row claims more than it can
prove.

| Column | Values here | Meaning |
| --- | --- | --- |
| `observed` | `reference_mismatch` × 31 | What the run reported. |
| `cause` | `TERRAIN_OR_RENDERER_CHANGE_UNVERIFIED` × 31 | The reference predates `d7682d9` and `07c6063`, so neither terrain nor renderer can be excluded. `cause_note` records a plausible mechanism where one exists. |
| `function` | `PRESERVED` × 2, `PRESERVED_PROVISIONAL` × 28, `LOST` × 1 | Whether the frame still exercises the feature the scene exists for, **at capture time**. Only `underwater`, `underwater_deep` and `cave_basin` were re-run and inspected at full resolution; the other 28 are judged from the composite sheets and stay `PRESERVED_PROVISIONAL`. `cave_basin` no longer exercised its feature there, which is exactly why the scene was re-anchored (see *Resolution*). |
| `invariants` / `invariant_errors` | `PASS` × 31 / `0` × 31 | No functional invariant fired; `errors.txt` holds one `reference mismatch` line per scene and nothing else. |
| `approval` | `PENDING_APPROVAL` × 31 | No reference was approved, regenerated or blessed when this evidence was collected. The maintainer then authorised re-anchoring (F1) and regeneration (F2) on 2026-12-16 — see *Resolution*. |

No scene is called a rendering regression — nothing broken is visible in the 31 frames —
and no scene is called a terrain change either, for the same reason. Both statements
would need the controlled experiment described above.

## The three scenes that were investigated

| Scene | Finding (observation) | Function | Cause |
| --- | --- | --- | --- |
| `underwater` | Reference: a shallow, flooded forest with trees at the eye line. Actual: open deep water, faint surface line above, seafloor in the bottom-left corner. The anchor column (`findDeepWaterColumn(gen, 40)`) no longer holds the shallow shelf the scene was framed on, so the trees left the frame; the red-channel loss follows from the longer water column and is consistent with the `d7682d9` optical-alpha change. | `PRESERVED` (surface from below still visible) | `TERRAIN_OR_RENDERER_CHANGE_UNVERIFIED` |
| `underwater_deep` | Open water over a sloping floor, caustics on the lit floor, surface above: the extinction-and-caustics function the scene exists for is still exercised. | `PRESERVED` | `TERRAIN_OR_RENDERER_CHANGE_UNVERIFIED` |
| `cave_basin` | The cavity at `(504.5, 36.5, 14.5)`, seed 863251, is now open to the sky. With the scene's fixed `post().exposure = 6.0` any sky-lit surface saturates: 19.5 % of pixels are above luma 252 and the frame mean rises from 41.7 to 158.2. The dark, enclosed basin the scene was built to test no longer exists at that position. | `LOST` at that anchor — a new golden there would bless a frame that no longer tests the feature; the scene was re-anchored first (see *Resolution*). | `TERRAIN_OR_RENDERER_CHANGE_UNVERIFIED` |

## Resolution — re-anchored and regenerated (2026-12-16)

The maintainer authorised re-anchoring the affected scenes (decision **F1**) and
regenerating the stale references afterwards (decision **F2**), both recorded in §10.5 of
[`docs/worldgen-v4-final.md`](../../worldgen-v4-final.md#105-decisions-register--2026-12-16-updated-2026-12-19).
What changed is the **test harness only**: the generator
(`TerrainGenerator::kGeneratorVersion = 11`), the shaders, the production renderer, the
tolerances and every scene invariant are untouched, and no scene is disabled.

| Scene | Change | Why |
| --- | --- | --- |
| `cave_basin` | New anchor `(-1654, 22, -1082)`, seed 863251: a sealed, flooded pocket picked by a `WorldCollisionView` scan over the same cavern system. The scene now **throws** if the anchor stops being swimmable air, if its floor disappears, if the roof over the camera opens, or if the pocket loses its water. | The v2 anchor `(504.5, 36.5, 14.5)` is open to the sky since generator 11: with the scene's fixed `post().exposure = 6.0` the frame saturated (19.5 % of pixels above luma 252, mean 41.7 → 158.2) and showed no cave at all. |
| `underwater` | New anchor on a shallow vegetated shelf found by `findSeabedShelf()` (seed 4217, lane 40, `x = 2256`, seabed 9 blocks under the waterline). The fixture now **throws** if the anchor is no longer submerged air or if the surrounding kelp/seagrass is gone. | The old `findDeepWaterColumn(gen, 40)` column is now deep open water: the flooded forest had left the frame, which kept only a near-uniform cyan band and a distant floor corner. |
| `underwater_deep` | None. | Its function — per-pixel extinction over a sloping lit floor, caustics, surface from below — is still exercised at the anchor its finder resolves. |

The other 32 scenes keep their cameras. The references were then regenerated in
**strict** mode (`--strict --update-references`) on the validated revision plus these
harness edits, and committed on their own with no other change:

| Check | Result |
| --- | --- |
| `ft_vox_visual_tests --strict` against the new references | **35/35 scenes PASS** |
| `ctest -R VisualRegression` (smoke mode, what CI runs) | **PASS**, 35/35 |
| Reference churn | 35 `tests/visual-references/*.png` rewritten; no other file of that directory touched |

**What the green suite does and does not prove.** It proves that each committed reference
is reproduced by this revision, and that the 35 scenes still pass their functional
invariants (blue-shift and luma band for the underwater pair, fog/aperture bands, AA edge
metrics, auto-exposure meter bounds, the non-golden checks …). It does **not** attribute
the 31 historical divergences to terrain or to the renderer: the old frames stay published
above exactly as they were measured against the references of `6db6387`, and separating
terrain from shading would still need a fixed-geometry shader A/B that the harness does not
offer. Regeneration is a dated re-baseline decision by the maintainer, not a measurement of
causality.

`--update-references` must never be run to make an unexplained failure disappear: the
sequence is review, re-anchor if the scene lost its function, then regenerate in its own
commit and re-run the suite in comparison mode.
