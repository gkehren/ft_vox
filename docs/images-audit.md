# Audit of `docs/images/` — 2026-12-20

> **Evidence, point-in-time.** No image file was modified, moved or deleted
> to produce this report. Scope: the 562 files under `docs/images/`.
> Full methodology in appendix C.

## 1. Summary

| Indicator | Value |
| --- | ---: |
| Files audited | 562 (183.0 MiB) |
| Referenced by a direct link (markdown/HTML resolved) | 319 (115.9 MiB) |
| Referenced by an unambiguous path mention | 33 (14.4 MiB) |
| Referenced at gallery level (directory) only | 210 (52.7 MiB) |
| Strict orphans (no reference found anywhere) | 0 |
| Items requiring a maintainer decision | 2 (§2.1, §2.2) |
| Broken links to an image (whole repo) | 0 |

**Main conclusion.** Contrary to the starting hypothesis, no file under
`docs/images/` is a strict orphan: every file is at least covered by a
gallery-level reference (a document points at the directory containing it).
The audit does surface **two real cases** that need a maintainer decision
(§2.1 and §2.2), and documents the automatic scan's false positives (§2.3)
for transparency.

## 2. Decisions requested from the maintainer

### 2.1 `docs/images/rendering-materials/gallery-comparison.png` — nominal orphan

| Evidence | Detail |
| --- | --- |
| Size | 416 KiB |
| Added | `67183ec` (2026-12-17) — "fix(renderer): address Material System V2 review findings" |
| Last touch | `67183ec` (2026-12-17), 1 commit(s) total |
| Current references | None nominal. Only the parent directory is
| | referenced (`docs/rendering-materials.md` points at `images/rendering-materials`). |
| Git history | The string `gallery-comparison` appears in **no** commit
| | (`git log --all -S` over the whole repo, all paths). Never linked nominally. |
| Possible allusion | `docs/rendering-materials.md:275`: "borne out by the *matched
| | gallery comparison*" (prose added in `fdba78c`, #353, the same day the PNG
| | was added in `67183ec`). No link established between the two. |
| Commit context | `67183ec` added the PNG **and** modified
| | `docs/rendering-materials.md` (+23/−5) without ever naming the file. |

Options (check one):

- [ ] **Keep + link**: add a link to this PNG in `rendering-materials.md`
  (recommended if it is indeed the image meant by the "matched gallery
  comparison" prose at line 275).
- [ ] **Delete**: if the file is redundant with `gallery.png` /
  `landscapes.png` / `night-and-cave.png` (the gallery's three other images,
  all linked in `rendering-materials.md:169-173`).

### 2.2 `docs/images/worldgen-v4-final/baseline_views_manifest.json` — link lost in #373

| Evidence | Detail |
| --- | --- |
| Size | 4 KiB |
| Last touch | `a087248` (2026-12-15) |
| Current references | None nominal (repo-wide grep: 0 occurrence).
| | Gallery-level reference via `worldgen-v4-final.md`. |
| Git history | Directly linked in `worldgen-v4-final.md` (as a `[manifest]` link)
| | until commit `ea1633a` (2026-12-16, #373) **removed** that link while
| | rewriting section §6 "Visual review". |
| File role | Manifest of the 8 baseline views of the `worldgen-v4-final/`
| | gallery (names, seeds, cameras, gpu_frame_ms metrics). |

Options:

- [ ] **Restore the link** in `worldgen-v4-final.md` (§6 or §11) — recommended
  if the loss is accidental (#373 consolidated references at directory level).
- [ ] **Confirm the directory-level reference is sufficient** — no action.

### 2.3 Scan false positives and notation-based references (documented, no action)

The automatic scan under-detects two reference forms. Manual inspection shows
the affected files are indeed referenced:

| Files | Actual reference |
| --- | --- |
| `docs/images/worldgen-v4-vr/sheets/sheet2.png`, `sheet3.png` | **Range notation**
| | in `worldgen-v4-final.md:800`: "`sheets/sheet1.png` … `sheet4.png` — the four
| | composite review sheets" (+ §11: "VisualRegression evidence (4 sheets, ...)"). |
| `docs/images/worldgen-v4-vr/scenes/*/errors.txt`, `metrics.txt` (64 files) |
| | **Pattern notation** in `worldgen-v4-final.md:797-798`: "`scenes/<scene>/
| | metrics.txt` and `errors.txt` — the numbers the comparison used and every
| | error string the scene produced". |
| `docs/images/worldgen-v4-vr/scenes/*/{expected,actual,diff}.png` | Same pattern,
| | `worldgen-v4-final.md:795-796`: "`scenes/<scene>/expected.png`, `actual.png`,
| | `diff.png` — the full-resolution triplet of each failing scene". |
| `docs/images/worldgen-v4-vr/scenes.csv` | Named in `worldgen-v4-final.md:801`
| | ("`scenes.csv` — per scene: ..."). |

Recommendation: **keep**, no action. These notations are documented here so
future automatic audits do not re-classify them as orphans.

### 2.4 Gallery manifests without a nominal link

The `views_manifest.json` manifests below are not linked nominally (the
basename is shared between several files, so any textual mention is
ambiguous). They remain **integral to their gallery's evidence**: they list
the views by name with their capture parameters (seed, camera, occupancy,
gpu_frame_ms).

| File | Gallery referenced by | Recommendation |
| --- | --- | --- |
| `docs/images/worldgen-v4-underground/views_manifest.json` | `docs/worldgen-v4-final.md`, `docs/worldgen-v4-underground.md` | Keep |
| `docs/images/worldgen-v4-v11/baseline/views_manifest.json` | `docs/worldgen-v4-final.md` | Keep |
| `docs/images/worldgen-v4-v11/ecology/views_manifest.json` | `docs/worldgen-v4-final.md` | Keep |
| `docs/images/worldgen-v4-v11/exploration/views_manifest.json` | `docs/worldgen-v4-final.md` | Keep |
| `docs/images/worldgen-v4-v11/geology/views_manifest.json` | `docs/worldgen-v4-final.md` | Keep |
| `docs/images/worldgen-v4-v11/hydrology/views_manifest.json` | `docs/worldgen-v4-final.md` | Keep |
| `docs/images/worldgen-v4-v11/underground/views_manifest.json` | `docs/worldgen-v4-final.md` | Keep |
| `docs/images/worldgen-v4-v11/vegetation/views_manifest.json` | `docs/worldgen-v4-final.md` | Keep |
| `docs/images/worldgen-v4-vegetation/views_manifest.json` | `docs/rendering-v2.md`, `docs/worldgen-v4-final.md`, `docs/worldgen-v4-vegetation.md` | Keep |

If the maintainer wants nominal links for these manifests, that is a link
addition in the gallery docs — not a deletion.

### Outcome (2026-12-20)

The maintainer decided every open item; **no file was deleted**. The cleanup
plan's Phases 1-3 (scenes/, sheets/, v11 PNGs) were all declined — the
galleries stay published, consistent with the recorded keep decision at
`worldgen-v4-final.md:1341` and the 31/31 `PENDING_APPROVAL` state of
`scenes.csv`. The two decision items were resolved by adding links:

- **§2.1 resolved**: `gallery-comparison.png` is now linked from
  `rendering-materials.md` (Capture review paragraph and the "matched gallery
  comparison" prose in the Visible benefit row). The image shows matched
  Phase C vs Material V2 close-ups (day and oblique sun), confirming it as
  the prose's referent.
- **§2.2 resolved**: the `baseline_views_manifest.json` link was restored in
  `worldgen-v4-final.md` §6.1 (gallery table, next to the baseline sheet).

Statistics in this report are unchanged: no file was added, moved or deleted
under `docs/images/`.

## 3. Gallery-level-only files (210 files)

These files are not linked individually, but their gallery is. The audit
checked complementary signals for each (manifest listing the file by name,
test-harness reference, nominal mention in a doc, historical reference).
Per-file detail in appendix B.

| Gallery | Files | Size | Referenced by | Signals | Recommendation |
| --- | ---: | ---: | --- | --- | --- |
| `images/worldgen-v4-vr/` | 160 | 34.5 MiB | `docs/worldgen-v4-final.md` | manifest 157/160 · tests 155/160 · doc 3/160 · hist 158/160 | Keep — scenes named in `tests/test_visual_regression.cpp`, per-scene sha256 in `scenes.csv`, explicit maintainer note (`worldgen-v4-final.md:1341`: "the pre-existing frames stay published"). |
| `images/worldgen-v4-v11/` | 37 | 12.3 MiB | `docs/worldgen-v4-final.md` | manifest 37/37 · tests 37/37 · doc 14/37 · hist 14/37 | Keep — views listed by name in `views_manifest.json` / `capture_provenance.json`; gallery linked in `worldgen-v4-final.md` §11 (l. 618, 1603-1604). |
| `images/worldgen-v4-hydrology/` | 5 | 2.1 MiB | `docs/worldgen-v4-final.md`, `docs/worldgen-v4-hydrology-review.md`, `docs/worldgen-v4-hydrology.md` | manifest 0/5 · tests 5/5 · doc 5/5 · hist 5/5 | Keep — #363 review evidence; linked by `worldgen-v4-hydrology.md` and `worldgen-v4-hydrology-review.md`; some files named in `rendering-v2.md`, `worldgen-v4-baseline.md`. |
| `images/rendering-integration/` | 4 | 3.4 MiB | `docs/rendering-integration.md` | manifest 0/4 · tests 4/4 · doc 4/4 · hist 1/4 | Keep — linked by `rendering-integration.md`; `lake.jpg` named in `rendering-v2.md`. Option: link the 3 other jpgs nominally. |
| `images/rendering-materials/` | 1 | 416 KiB | `docs/rendering-materials.md` | manifest 0/1 · tests 0/1 · doc 0/1 · hist 0/1 | See §2.1 — decision required for `gallery-comparison.png`. |
| `images/worldgen-v4-final/` | 1 | 4 KiB | `docs/worldgen-v4-final.md` | manifest 0/1 · tests 0/1 · doc 0/1 · hist 1/1 | See §2.2 — manifest link lost in #373. |
| `images/worldgen-v4-underground/` | 1 | 3 KiB | `docs/worldgen-v4-final.md`, `docs/worldgen-v4-underground.md` | manifest 0/1 · tests 0/1 · doc 0/1 · hist 1/1 | Keep — gallery manifest (views listed by name); linked by `worldgen-v4-underground.md` and `worldgen-v4-final.md`. |
| `images/worldgen-v4-vegetation/` | 1 | 3 KiB | `docs/rendering-v2.md`, `docs/worldgen-v4-final.md`, `docs/worldgen-v4-vegetation.md` | manifest 0/1 · tests 0/1 · doc 0/1 · hist 1/1 | Keep — gallery manifest (views listed by name); linked by `worldgen-v4-vegetation.md`, `rendering-v2.md`, `worldgen-v4-final.md`. |

## 4. Broken links (referenced but missing images)

**None.** Method: extraction of every markdown link target (`[...](...)`) and
HTML attribute (`src`/`href`) with an image extension (`.png`, `.jpg`, `.jpeg`,
`.webp`, `.gif`, `.mp4`, `.svg`, `.bmp`, `.avif`) across the repo's 824 text
files (excluding `build/`, `.git/`, `out/`, `benchmark-results/`), resolution
relative to the source document, existence test. Result: 0 missing target.

Note: `worldgen-v4-final.md` contains 10 links whose target is a **directory**
(`images/worldgen-v4-v11/`, `images/worldgen-v4-vr/`, etc.). All those
directories exist: these gallery links are valid (GitHub renders the directory
listing). No link points at a missing image file.

## Appendix A — Complete inventory of the 562 files

Class: **direct link** = resolved link · **path mention** = unambiguous path
mention · **gallery-level** = directory-level reference only.

<details>
<summary>Click to expand the complete inventory (562 rows)</summary>

| File | Size | Class | Primary reference |
| --- | ---: | --- | --- |
| `docs/images/dev_layout.webp` | 186 KiB | direct link | README.md |
| `docs/images/developer-ui/developer-workspace.png` | 470 KiB | direct link | docs/game-ui-migration.md |
| `docs/images/developer-ui/player-hud.png` | 770 KiB | direct link | docs/game-ui-migration.md |
| `docs/images/game-ui-closure/crafting-gallery.png` | 199 KiB | direct link | docs/game-ui-closure.md |
| `docs/images/game-ui-closure/developer-workspace.png` | 474 KiB | direct link | docs/game-ui-closure.md |
| `docs/images/game-ui-closure/guest-roster.png` | 91 KiB | direct link | docs/game-ui-closure.md |
| `docs/images/game-ui-closure/owner-kick-confirmation.png` | 126 KiB | direct link | docs/game-ui-closure.md |
| `docs/images/game-ui-closure/player-hud-night.png` | 533 KiB | direct link | docs/game-ui-closure.md |
| `docs/images/game-ui-closure/player-hud.png` | 725 KiB | direct link | docs/game-ui-closure.md |
| `docs/images/game-ui-design-system/gallery-1160x680-100.png` | 184 KiB | direct link | docs/game-ui-design-system.md |
| `docs/images/game-ui-design-system/gallery-1920x1080-100.png` | 789 KiB | direct link | docs/game-ui-design-system.md |
| `docs/images/game-ui-design-system/gallery-1920x1080-200.png` | 368 KiB | direct link | docs/game-ui-design-system.md |
| `docs/images/game-ui-design-system/gallery-2560x1080-100.png` | 1.1 MiB | direct link | docs/game-ui-design-system.md |
| `docs/images/game-ui-design-system/hud-1920x1080-100.png` | 1002 KiB | direct link | docs/game-ui-design-system.md |
| `docs/images/game-ui-design-system/hud-2560x1080-150.png` | 1.3 MiB | direct link | docs/game-ui-design-system.md |
| `docs/images/game-ui-design-system/hud-960x540-100.png` | 340 KiB | direct link | docs/game-ui-design-system.md |
| `docs/images/game-ui-direction/render.py` | 25 KiB | direct link | docs/game-ui-visual-direction.md |
| `docs/images/game-ui-direction/slate-compact.png` | 27 KiB | direct link | docs/game-ui-visual-direction.md |
| `docs/images/game-ui-direction/slate-day.png` | 19 KiB | direct link | docs/game-ui-visual-direction.md |
| `docs/images/game-ui-direction/slate-dialog.png` | 24 KiB | direct link | docs/game-ui-visual-direction.md |
| `docs/images/game-ui-direction/slate-inventory.png` | 28 KiB | direct link | docs/game-ui-visual-direction.md |
| `docs/images/game-ui-direction/slate-menu.png` | 29 KiB | direct link | docs/game-ui-visual-direction.md |
| `docs/images/game-ui-direction/slate-night.png` | 20 KiB | direct link | docs/game-ui-visual-direction.md |
| `docs/images/game-ui-direction/slate-states.png` | 10 KiB | direct link | docs/game-ui-visual-direction.md |
| `docs/images/game-ui-direction/slate-ultrawide.png` | 49 KiB | direct link | docs/game-ui-visual-direction.md |
| `docs/images/game-ui-direction/strata-compact.png` | 27 KiB | direct link | docs/game-ui-visual-direction.md |
| `docs/images/game-ui-direction/strata-day.png` | 21 KiB | direct link | docs/game-ui-visual-direction.md |
| `docs/images/game-ui-direction/strata-dialog.png` | 24 KiB | direct link | docs/game-ui-visual-direction.md |
| `docs/images/game-ui-direction/strata-inventory.png` | 28 KiB | direct link | docs/game-ui-visual-direction.md |
| `docs/images/game-ui-direction/strata-menu.png` | 24 KiB | direct link | docs/game-ui-visual-direction.md |
| `docs/images/game-ui-direction/strata-night.png` | 21 KiB | direct link | docs/game-ui-visual-direction.md |
| `docs/images/game-ui-direction/strata-states.png` | 10 KiB | direct link | docs/game-ui-visual-direction.md |
| `docs/images/game-ui-direction/strata-ultrawide.png` | 49 KiB | direct link | docs/game-ui-visual-direction.md |
| `docs/images/game-ui-feedback/compact-comparison.webp` | 13 KiB | direct link | docs/game-ui-feedback-verification.md |
| `docs/images/game-ui-feedback/compact-hover.webp` | 77 KiB | direct link | docs/game-ui-feedback-verification.md |
| `docs/images/game-ui-feedback/compact-instant.webp` | 78 KiB | direct link | docs/game-ui-feedback-verification.md |
| `docs/images/game-ui-hud/client-a-after.png` | 793 KiB | direct link | docs/game-ui-migration.md |
| `docs/images/game-ui-hud/client-a-before.png` | 567 KiB | direct link | docs/game-ui-migration.md |
| `docs/images/game-ui-hud/client-b-after.png` | 550 KiB | direct link | docs/game-ui-migration.md |
| `docs/images/game-ui-hud/client-b-before.png` | 568 KiB | direct link | docs/game-ui-migration.md |
| `docs/images/game-ui-hud/solo-before.png` | 553 KiB | direct link | docs/game-ui-migration.md |
| `docs/images/game-ui-hud/solo-docked.png` | 548 KiB | direct link | docs/game-ui-migration.md |
| `docs/images/game-ui-hud/solo-player.png` | 899 KiB | direct link | docs/game-ui-migration.md |
| `docs/images/game-ui-inventory/compact-2x.webp` | 51 KiB | direct link | docs/game-ui-migration.md |
| `docs/images/game-ui-inventory/held-21x9.webp` | 295 KiB | direct link | docs/game-ui-migration.md |
| `docs/images/game-ui-inventory/normal-16x9.webp` | 204 KiB | direct link | docs/game-ui-migration.md |
| `docs/images/game-ui-navigation/confirm-exit-after.webp` | 129 KiB | direct link | docs/game-ui-navigation-verification.md |
| `docs/images/game-ui-navigation/confirm-exit-before.webp` | 119 KiB | direct link | docs/game-ui-navigation-verification.md |
| `docs/images/game-ui-navigation/confirm-leave-after.webp` | 140 KiB | direct link | docs/game-ui-navigation-verification.md |
| `docs/images/game-ui-navigation/confirm-leave-before.webp` | 137 KiB | direct link | docs/game-ui-navigation-verification.md |
| `docs/images/game-ui-navigation/create-world-after.webp` | 118 KiB | direct link | docs/game-ui-navigation-verification.md |
| `docs/images/game-ui-navigation/create-world-before.webp` | 124 KiB | direct link | docs/game-ui-navigation-verification.md |
| `docs/images/game-ui-navigation/force-stop-compact-after.webp` | 92 KiB | direct link | docs/game-ui-navigation-verification.md |
| `docs/images/game-ui-navigation/hosted-delayed-compact-after.webp` | 89 KiB | direct link | docs/game-ui-navigation-verification.md |
| `docs/images/game-ui-navigation/hosted-exit-compact-after.webp` | 90 KiB | direct link | docs/game-ui-navigation-verification.md |
| `docs/images/game-ui-navigation/hosted-failure-compact-after.webp` | 84 KiB | direct link | docs/game-ui-navigation-verification.md |
| `docs/images/game-ui-navigation/hosted-leave-compact-after.webp` | 98 KiB | direct link | docs/game-ui-navigation-verification.md |
| `docs/images/game-ui-navigation/launch-after.webp` | 137 KiB | direct link | docs/game-ui-navigation-verification.md |
| `docs/images/game-ui-navigation/launch-before.webp` | 114 KiB | direct link | docs/game-ui-navigation-verification.md |
| `docs/images/game-ui-navigation/loading-after.webp` | 134 KiB | direct link | docs/game-ui-navigation-verification.md |
| `docs/images/game-ui-navigation/loading-before.webp` | 114 KiB | direct link | docs/game-ui-navigation-verification.md |
| `docs/images/game-ui-navigation/pause-after.webp` | 187 KiB | direct link | docs/game-ui-navigation-verification.md |
| `docs/images/game-ui-navigation/pause-before.webp` | 175 KiB | direct link | docs/game-ui-navigation-verification.md |
| `docs/images/game-ui-navigation/pause-compact-200-after.webp` | 44 KiB | direct link | docs/game-ui-navigation-verification.md |
| `docs/images/game-ui-navigation/recoverable-error-after.webp` | 139 KiB | direct link | docs/game-ui-navigation-verification.md |
| `docs/images/game-ui-navigation/recoverable-error-before.webp` | 114 KiB | direct link | docs/game-ui-navigation-verification.md |
| `docs/images/game-ui-navigation/remote-leave-compact-after.webp` | 94 KiB | direct link | docs/game-ui-navigation-verification.md |
| `docs/images/game-ui-navigation/worlds-compact-browsing-after.webp` | 56 KiB | direct link | docs/game-ui-navigation-verification.md |
| `docs/images/game-ui-navigation/worlds-compact-long-after.webp` | 67 KiB | direct link | docs/game-ui-navigation-verification.md |
| `docs/images/game-ui-navigation/worlds-compact-long-before-fix.webp` | 62 KiB | direct link | docs/game-ui-navigation-verification.md |
| `docs/images/game-ui-navigation/worlds-empty-after.webp` | 105 KiB | direct link | docs/game-ui-navigation-verification.md |
| `docs/images/game-ui-navigation/worlds-empty-before.webp` | 114 KiB | direct link | docs/game-ui-navigation-verification.md |
| `docs/images/game-ui-navigation/worlds-long-name-after.webp` | 116 KiB | direct link | docs/game-ui-navigation-verification.md |
| `docs/images/game-ui-navigation/worlds-long-name-before.webp` | 112 KiB | direct link | docs/game-ui-navigation-verification.md |
| `docs/images/game-ui-navigation/worlds-reading-after.webp` | 117 KiB | direct link | docs/game-ui-navigation-verification.md |
| `docs/images/game-ui-navigation/worlds-ultrawide-150-after.webp` | 664 KiB | direct link | docs/game-ui-navigation-verification.md |
| `docs/images/game-ui-navigation/worlds-unavailable-after.webp` | 121 KiB | direct link | docs/game-ui-navigation-verification.md |
| `docs/images/game-ui-operational/guest-copy-failed-after.webp` | 31 KiB | direct link | docs/game-ui-operational-verification.md |
| `docs/images/game-ui-operational/guest-lockout-compact-after.webp` | 30 KiB | direct link | docs/game-ui-operational-verification.md |
| `docs/images/game-ui-operational/guest-roster-after.webp` | 88 KiB | direct link | docs/game-ui-operational-verification.md |
| `docs/images/game-ui-operational/guest-roster-before.webp` | 61 KiB | direct link | docs/game-ui-operational-verification.md |
| `docs/images/game-ui-operational/guest-roster-ultrawide-after.webp` | 486 KiB | direct link | docs/game-ui-operational-verification.md |
| `docs/images/game-ui-operational/host-after.webp` | 95 KiB | direct link | docs/game-ui-operational-verification.md |
| `docs/images/game-ui-operational/host-before.webp` | 77 KiB | direct link | docs/game-ui-operational-verification.md |
| `docs/images/game-ui-operational/host-options-after.webp` | 87 KiB | direct link | docs/game-ui-operational-verification.md |
| `docs/images/game-ui-operational/host-options-before.webp` | 81 KiB | direct link | docs/game-ui-operational-verification.md |
| `docs/images/game-ui-operational/join-rejected-after.webp` | 76 KiB | direct link | docs/game-ui-operational-verification.md |
| `docs/images/game-ui-operational/join-rejected-before.webp` | 73 KiB | direct link | docs/game-ui-operational-verification.md |
| `docs/images/game-ui-operational/join-scale-150-after.webp` | 473 KiB | direct link | docs/game-ui-operational-verification.md |
| `docs/images/game-ui-operational/join-scale-150-before.webp` | 403 KiB | direct link | docs/game-ui-operational-verification.md |
| `docs/images/game-ui-operational/owner-confirmation-after.webp` | 94 KiB | direct link | docs/game-ui-operational-verification.md |
| `docs/images/game-ui-operational/owner-confirmation-before.webp` | 86 KiB | direct link | docs/game-ui-operational-verification.md |
| `docs/images/game-ui-operational/owner-kick-confirmation-after.webp` | 86 KiB | direct link | docs/game-ui-operational-verification.md |
| `docs/images/game-ui-operational/owner-kick-confirmation-before.webp` | 87 KiB | direct link | docs/game-ui-operational-verification.md |
| `docs/images/game-ui-operational/owner-roster-after.webp` | 83 KiB | direct link | docs/game-ui-operational-verification.md |
| `docs/images/game-ui-operational/owner-roster-before.webp` | 63 KiB | direct link | docs/game-ui-operational-verification.md |
| `docs/images/game-ui-operational/resize-preview-after.webp` | 352 KiB | direct link | docs/game-ui-operational-verification.md |
| `docs/images/game-ui-operational/resize-preview-before.webp` | 319 KiB | direct link | docs/game-ui-operational-verification.md |
| `docs/images/game-ui-operational/settings-after.webp` | 127 KiB | direct link | docs/game-ui-operational-verification.md |
| `docs/images/game-ui-operational/settings-before.webp` | 116 KiB | direct link | docs/game-ui-operational-verification.md |
| `docs/images/game-ui-operational/settings-overrides-after.webp` | 148 KiB | direct link | docs/game-ui-operational-verification.md |
| `docs/images/game-ui-operational/settings-overrides-before.webp` | 142 KiB | direct link | docs/game-ui-operational-verification.md |
| `docs/images/game-ui-operational/settings-pending-maximized-after.webp` | 1.6 MiB | direct link | docs/game-ui-operational-verification.md |
| `docs/images/game-ui-operational/settings-session-only-after.webp` | 726 KiB | direct link | docs/game-ui-operational-verification.md |
| `docs/images/game-ui-renderer/normal-16x9.webp` | 363 KiB | direct link | docs/game-ui-renderer.md |
| `docs/images/game-ui-renderer/reloaded-pack.webp` | 296 KiB | direct link | docs/game-ui-renderer.md |
| `docs/images/game-ui-renderer/resized.webp` | 132 KiB | direct link | docs/game-ui-renderer.md |
| `docs/images/game-ui-renderer/restored.webp` | 132 KiB | direct link | docs/game-ui-renderer.md |
| `docs/images/game-ui-renderer/ultrawide-21x9.webp` | 220 KiB | direct link | docs/game-ui-renderer.md |
| `docs/images/game-ui-slate/compound-gallery.png` | 8 KiB | direct link | docs/game-ui-slate-verification.md |
| `docs/images/game-ui-slate/crafting-200-after.webp` | 76 KiB | direct link | docs/game-ui-slate-verification.md |
| `docs/images/game-ui-slate/crafting-200-before.webp` | 125 KiB | direct link | docs/game-ui-slate-verification.md |
| `docs/images/game-ui-slate/crafting-compact-after.webp` | 32 KiB | direct link | docs/game-ui-slate-verification.md |
| `docs/images/game-ui-slate/crafting-compact-before.webp` | 52 KiB | direct link | docs/game-ui-slate-verification.md |
| `docs/images/game-ui-slate/crafting-standard-after.webp` | 64 KiB | direct link | docs/game-ui-slate-verification.md |
| `docs/images/game-ui-slate/crafting-standard-before.webp` | 86 KiB | direct link | docs/game-ui-slate-verification.md |
| `docs/images/game-ui-slate/hud-day-after.webp` | 202 KiB | direct link | docs/game-ui-slate-verification.md |
| `docs/images/game-ui-slate/hud-day-before.webp` | 203 KiB | direct link | docs/game-ui-slate-verification.md |
| `docs/images/game-ui-slate/hud-night-after.webp` | 132 KiB | direct link | docs/game-ui-slate-verification.md |
| `docs/images/game-ui-slate/hud-night-before.webp` | 133 KiB | direct link | docs/game-ui-slate-verification.md |
| `docs/images/game-ui-slate/inventory-16x9-after.webp` | 202 KiB | direct link | docs/game-ui-slate-verification.md |
| `docs/images/game-ui-slate/inventory-16x9-before.webp` | 243 KiB | direct link | docs/game-ui-slate-verification.md |
| `docs/images/game-ui-slate/inventory-21x9-held-after.webp` | 291 KiB | direct link | docs/game-ui-slate-verification.md |
| `docs/images/game-ui-slate/inventory-21x9-held-before.webp` | 373 KiB | direct link | docs/game-ui-slate-verification.md |
| `docs/images/game-ui-slate/inventory-compact-200-after.webp` | 44 KiB | direct link | docs/game-ui-slate-verification.md |
| `docs/images/game-ui-slate/inventory-compact-200-before.webp` | 67 KiB | direct link | docs/game-ui-slate-verification.md |
| `docs/images/game-ui-slate/inventory-compact-before-correction.png` | 110 KiB | direct link | docs/game-ui-slate-verification.md |
| `docs/images/game-ui-slate/inventory-compact-corrected.png` | 113 KiB | direct link | docs/game-ui-slate-verification.md |
| `docs/images/game-ui-slate/typography-15-100.png` | 18 KiB | direct link | docs/game-ui-slate-verification.md |
| `docs/images/game-ui-slate/typography-15-150.png` | 31 KiB | direct link | docs/game-ui-slate-verification.md |
| `docs/images/game-ui-slate/typography-15-200.png` | 46 KiB | direct link | docs/game-ui-slate-verification.md |
| `docs/images/game-ui-slate/typography-36-100.png` | 14 KiB | direct link | docs/game-ui-slate-verification.md |
| `docs/images/game-ui-slate/typography-36-150.png` | 23 KiB | direct link | docs/game-ui-slate-verification.md |
| `docs/images/game-ui-slate/typography-36-200.png` | 32 KiB | direct link | docs/game-ui-slate-verification.md |
| `docs/images/game-ui-visual-closure/assemble.py` | 4 KiB | direct link | docs/game-ui-visual-closure.md |
| `docs/images/game-ui-visual-closure/gameplay.webp` | 820 KiB | direct link | docs/game-ui-visual-closure.md |
| `docs/images/game-ui-visual-closure/operations.webp` | 515 KiB | direct link | docs/game-ui-visual-closure.md |
| `docs/images/game-ui-visual-closure/sessions.webp` | 491 KiB | direct link | docs/game-ui-visual-closure.md |
| `docs/images/game-ui/spike-keyboard.png` | 959 KiB | direct link | docs/game-ui-migration.md |
| `docs/images/game-ui/spike-mouse-resized.png` | 448 KiB | direct link | docs/game-ui-migration.md |
| `docs/images/multiplayer-client-pickup.webp` | 82 KiB | direct link | docs/multiplayer-client-smoke.md |
| `docs/images/night.webp` | 145 KiB | direct link | README.md |
| `docs/images/noon.webp` | 421 KiB | path mention | README.md (`images/noon.webp`) |
| `docs/images/player-settings/resize-preview.png` | 484 KiB | direct link | docs/game-ui-migration.md |
| `docs/images/player-settings/settings-applied.png` | 305 KiB | direct link | docs/game-ui-migration.md |
| `docs/images/player-settings/settings.png` | 180 KiB | direct link | docs/game-ui-migration.md |
| `docs/images/render_distance.webp` | 341 KiB | direct link | README.md |
| `docs/images/rendering-atmosphere/0.png` | 43 KiB | direct link | docs/rendering-atmosphere.md |
| `docs/images/rendering-atmosphere/16.png` | 37 KiB | direct link | docs/rendering-atmosphere.md |
| `docs/images/rendering-atmosphere/8.png` | 41 KiB | direct link | docs/rendering-atmosphere.md |
| `docs/images/rendering-atmosphere/open.png` | 42 KiB | direct link | docs/rendering-atmosphere.md |
| `docs/images/rendering-atmosphere/shaded.png` | 48 KiB | direct link | docs/rendering-atmosphere.md |
| `docs/images/rendering-atmosphere/submerged.png` | 2 KiB | direct link | docs/rendering-atmosphere.md |
| `docs/images/rendering-integration/clouds.jpg` | 1.0 MiB | gallery-level | docs/rendering-integration.md (directory `images/rendering-integration`) |
| `docs/images/rendering-integration/coast.jpg` | 1015 KiB | direct link | docs/rendering-integration.md |
| `docs/images/rendering-integration/dawn.jpg` | 852 KiB | direct link | docs/rendering-integration.md |
| `docs/images/rendering-integration/dry.jpg` | 1.0 MiB | direct link | docs/rendering-integration.md |
| `docs/images/rendering-integration/flight.jpg` | 263 KiB | gallery-level | docs/rendering-integration.md (directory `images/rendering-integration`) |
| `docs/images/rendering-integration/forest.jpg` | 1.2 MiB | direct link | docs/rendering-integration.md |
| `docs/images/rendering-integration/held_east.jpg` | 1003 KiB | direct link | docs/rendering-integration.md |
| `docs/images/rendering-integration/held_west.jpg` | 979 KiB | gallery-level | docs/rendering-integration.md (directory `images/rendering-integration`) |
| `docs/images/rendering-integration/lake.jpg` | 1.1 MiB | gallery-level | docs/rendering-integration.md (directory `images/rendering-integration`) |
| `docs/images/rendering-integration/midnight.jpg` | 575 KiB | direct link | docs/rendering-integration.md |
| `docs/images/rendering-integration/mountains.jpg` | 832 KiB | direct link | docs/rendering-integration.md |
| `docs/images/rendering-integration/river.jpg` | 1.1 MiB | direct link | docs/rendering-integration.md |
| `docs/images/rendering-integration/sunset.jpg` | 366 KiB | direct link | docs/rendering-integration.md |
| `docs/images/rendering-integration/underwater_deep.jpg` | 450 KiB | direct link | docs/rendering-integration.md |
| `docs/images/rendering-integration/water_cave_lava.jpg` | 979 KiB | direct link | docs/rendering-integration.md |
| `docs/images/rendering-materials/gallery-comparison.png` | 416 KiB | gallery-level | docs/rendering-materials.md (directory `images/rendering-materials`) |
| `docs/images/rendering-materials/gallery.png` | 472 KiB | direct link | docs/rendering-materials.md |
| `docs/images/rendering-materials/landscapes.png` | 850 KiB | direct link | docs/rendering-materials.md |
| `docs/images/rendering-materials/night-and-cave.png` | 521 KiB | direct link | docs/rendering-materials.md |
| `docs/images/rendering-post/exposure.csv` | 9 KiB | direct link | docs/rendering-post.md |
| `docs/images/rendering-post/legacy.json` | 2 KiB | direct link | docs/rendering-post.md |
| `docs/images/rendering-post/look.jpg` | 317 KiB | direct link | docs/rendering-post.md |
| `docs/images/rendering-post/motion.csv` | 624 B | direct link | docs/rendering-post.md |
| `docs/images/rendering-post/pan.mp4` | 7.5 MiB | direct link | docs/rendering-post.md |
| `docs/images/rendering-post/references.png` | 2.5 MiB | direct link | docs/rendering-post.md |
| `docs/images/rendering-post/revised.json` | 2 KiB | direct link | docs/rendering-post.md |
| `docs/images/rendering-post/timings.csv` | 162 KiB | direct link | docs/rendering-post.md |
| `docs/images/rendering-v2/captures.csv` | 21 KiB | direct link | docs/images/rendering-v2/gallery.html |
| `docs/images/rendering-v2/gallery.html` | 3 KiB | direct link | docs/rendering-v2.md |
| `docs/images/rendering-v2/river_lake.png` | 507 KiB | direct link | docs/rendering-v2.md |
| `docs/images/rendering-v2/sheets/cave_emissive.jpg` | 280 KiB | direct link | docs/rendering-v2.md |
| `docs/images/rendering-v2/sheets/dry.jpg` | 506 KiB | direct link | docs/rendering-v2.md |
| `docs/images/rendering-v2/sheets/fog_frost_dawn.jpg` | 224 KiB | direct link | docs/rendering-v2.md |
| `docs/images/rendering-v2/sheets/forest.jpg` | 415 KiB | direct link | docs/rendering-v2.md |
| `docs/images/rendering-v2/sheets/meadow.jpg` | 461 KiB | direct link | docs/rendering-v2.md |
| `docs/images/rendering-v2/sheets/midnight.jpg` | 100 KiB | direct link | docs/rendering-v2.md |
| `docs/images/rendering-v2/sheets/mountains.jpg` | 319 KiB | direct link | docs/rendering-v2.md |
| `docs/images/rendering-v2/sheets/plains.jpg` | 441 KiB | direct link | docs/rendering-v2.md |
| `docs/images/rendering-v2/sheets/river_lake.jpg` | 457 KiB | direct link | docs/rendering-v2.md |
| `docs/images/rendering-v2/sheets/sky.jpg` | 36 KiB | direct link | docs/rendering-v2.md |
| `docs/images/rendering-v2/sheets/sunset.jpg` | 295 KiB | direct link | docs/rendering-v2.md |
| `docs/images/rendering-v2/sheets/sunset_open.jpg` | 111 KiB | direct link | docs/rendering-v2.md |
| `docs/images/rendering-v2/sheets/underwater_deep.jpg` | 161 KiB | direct link | docs/rendering-v2.md |
| `docs/images/rendering-v2/sheets/water_cave_lava.jpg` | 310 KiB | direct link | docs/rendering-v2.md |
| `docs/images/rendering-v2/sheets/water_shallow_top.jpg` | 244 KiB | direct link | docs/rendering-v2.md |
| `docs/images/rendering-v2/sheets/water_shore.jpg` | 458 KiB | direct link | docs/rendering-v2.md |
| `docs/images/rendering-v2/sunset.png` | 288 KiB | direct link | docs/rendering-v2.md |
| `docs/images/rendering-v2/water_cave_lava.png` | 359 KiB | direct link | docs/rendering-v2.md |
| `docs/images/rendering-water/comparison.jpg` | 535 KiB | direct link | docs/rendering-water.md |
| `docs/images/rendering-water/gallery.jpg` | 174 KiB | direct link | docs/rendering-water.md |
| `docs/images/rendering-water/gallery.mp4` | 1.1 MiB | direct link | docs/rendering-water.md |
| `docs/images/rendering-water/overview.jpg` | 230 KiB | direct link | docs/rendering-water.md |
| `docs/images/rendering-water/overview.mp4` | 1.0 MiB | direct link | docs/rendering-water.md |
| `docs/images/rendering-water/timings.csv` | 28 KiB | direct link | docs/rendering-water.md |
| `docs/images/rendering-water/travel.jpg` | 94 KiB | direct link | docs/rendering-water.md |
| `docs/images/rendering-water/travel.mp4` | 881 KiB | direct link | docs/rendering-water.md |
| `docs/images/session-menu-305/launch.png` | 183 KiB | direct link | docs/game-ui-migration.md |
| `docs/images/session-menu-305/loading.png` | 170 KiB | direct link | docs/game-ui-migration.md |
| `docs/images/session-menu-305/pause.png` | 257 KiB | direct link | docs/game-ui-migration.md |
| `docs/images/session-menu-305/recoverable-error.png` | 188 KiB | direct link | docs/game-ui-migration.md |
| `docs/images/session-menu-305/world-selection.png` | 161 KiB | direct link | docs/game-ui-migration.md |
| `docs/images/sunset.webp` | 144 KiB | direct link | README.md |
| `docs/images/ui-workbench/developer-overview.webp` | 38 KiB | direct link | docs/ui-workbench.md |
| `docs/images/ui-workbench/launch.webp` | 10 KiB | direct link | docs/ui-workbench.md |
| `docs/images/ui-workbench/pause-200.webp` | 28 KiB | direct link | docs/ui-workbench.md |
| `docs/images/ui-workbench/player-menus.webp` | 34 KiB | direct link | docs/ui-workbench.md |
| `docs/images/weather/coherence.png` | 233 KiB | direct link | docs/rendering-weather.md |
| `docs/images/weather/depth-order.png` | 124 KiB | direct link | docs/rendering-weather.md |
| `docs/images/weather/flight.mp4` | 5.0 MiB | direct link | docs/rendering-weather.md |
| `docs/images/weather/pairs.jpg` | 381 KiB | direct link | docs/rendering-weather.md |
| `docs/images/weather/underside.png` | 130 KiB | direct link | docs/rendering-weather.md |
| `docs/images/worldgen-v3-baseline/fixed_camera_views_v3.png` | 941 KiB | direct link | docs/worldgen-v4-baseline.md |
| `docs/images/worldgen-v3-baseline/local_s1337_river_steps.png` | 186 KiB | direct link | docs/worldgen-v4-baseline.md |
| `docs/images/worldgen-v3-baseline/macro_s1337_origin.png` | 799 KiB | direct link | docs/worldgen-v4-baseline.md |
| `docs/images/worldgen-v3-baseline/macro_s202607_heldout.png` | 801 KiB | direct link | docs/worldgen-v4-baseline.md |
| `docs/images/worldgen-v3-baseline/regional_s1337_origin.png` | 562 KiB | direct link | docs/worldgen-v4-baseline.md |
| `docs/images/worldgen-v4-ecology/cold_temperate-v5.png` | 192 KiB | direct link | docs/worldgen-v4-ecology.md |
| `docs/images/worldgen-v4-ecology/cold_temperate-v6.png` | 192 KiB | direct link | docs/worldgen-v4-ecology.md |
| `docs/images/worldgen-v4-ecology/cold_temperate.png` | 525 KiB | direct link | docs/worldgen-v4-ecology.md |
| `docs/images/worldgen-v4-ecology/dry_wet-v5.png` | 192 KiB | direct link | docs/worldgen-v4-ecology.md |
| `docs/images/worldgen-v4-ecology/dry_wet-v6.png` | 192 KiB | direct link | docs/worldgen-v4-ecology.md |
| `docs/images/worldgen-v4-ecology/dry_wet.png` | 519 KiB | direct link | docs/worldgen-v4-ecology.md |
| `docs/images/worldgen-v4-ecology/forest_prairie-v5.png` | 192 KiB | direct link | docs/worldgen-v4-ecology.md |
| `docs/images/worldgen-v4-ecology/forest_prairie-v6.png` | 192 KiB | direct link | docs/worldgen-v4-ecology.md |
| `docs/images/worldgen-v4-ecology/forest_prairie.png` | 472 KiB | direct link | docs/worldgen-v4-ecology.md |
| `docs/images/worldgen-v4-ecology/mountain_lowland-v5.png` | 192 KiB | direct link | docs/worldgen-v4-ecology.md |
| `docs/images/worldgen-v4-ecology/mountain_lowland-v6.png` | 192 KiB | direct link | docs/worldgen-v4-ecology.md |
| `docs/images/worldgen-v4-ecology/mountain_lowland.png` | 385 KiB | direct link | docs/worldgen-v4-ecology.md |
| `docs/images/worldgen-v4-ecology/riparian-v5.png` | 192 KiB | direct link | docs/worldgen-v4-ecology.md |
| `docs/images/worldgen-v4-ecology/riparian-v6.png` | 192 KiB | direct link | docs/worldgen-v4-ecology.md |
| `docs/images/worldgen-v4-ecology/riparian.png` | 478 KiB | direct link | docs/worldgen-v4-ecology.md |
| `docs/images/worldgen-v4-final/baseline_gallery_v4.png` | 2.9 MiB | direct link | docs/worldgen-v4-final.md |
| `docs/images/worldgen-v4-final/baseline_views_manifest.json` | 4 KiB | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-final`) |
| `docs/images/worldgen-v4-final/macro_s1337_origin.png` | 1.2 MiB | direct link | docs/worldgen-v4-final.md |
| `docs/images/worldgen-v4-final/regional_s1337_coast.png` | 499 KiB | direct link | docs/worldgen-v4-final.md |
| `docs/images/worldgen-v4-geography.png` | 440 KiB | direct link | docs/worldgen-v4-geography.md |
| `docs/images/worldgen-v4-geology/badlands_cliff.png` | 374 KiB | direct link | docs/rendering-v2.md |
| `docs/images/worldgen-v4-geology/badlands_cliff_v7.png` | 378 KiB | direct link | docs/worldgen-v4-geology.md |
| `docs/images/worldgen-v4-geology/macro-1337-geology.png` | 192 KiB | direct link | docs/worldgen-v4-geology.md |
| `docs/images/worldgen-v4-geology/macro-1337-materials-v7.png` | 192 KiB | direct link | docs/worldgen-v4-geology.md |
| `docs/images/worldgen-v4-geology/macro-1337-materials.png` | 192 KiB | direct link | docs/worldgen-v4-geology.md |
| `docs/images/worldgen-v4-geology/macro-1337-potential-lithology.png` | 192 KiB | direct link | docs/worldgen-v4-geology.md |
| `docs/images/worldgen-v4-geology/mountain_rock_face.png` | 444 KiB | direct link | docs/rendering-v2.md |
| `docs/images/worldgen-v4-geology/mountain_rock_face_v7.png` | 432 KiB | direct link | docs/worldgen-v4-geology.md |
| `docs/images/worldgen-v4-geology/province_transition.png` | 419 KiB | direct link | docs/worldgen-v4-geology.md |
| `docs/images/worldgen-v4-geology/province_transition_v7.png` | 393 KiB | direct link | docs/worldgen-v4-geology.md |
| `docs/images/worldgen-v4-geology/volcanic_region.png` | 378 KiB | direct link | docs/worldgen-v4-geology.md |
| `docs/images/worldgen-v4-geology/volcanic_region_v7.png` | 374 KiB | direct link | docs/worldgen-v4-geology.md |
| `docs/images/worldgen-v4-hydrology/alpine_source.png` | 428 KiB | direct link | docs/worldgen-v4-hydrology.md |
| `docs/images/worldgen-v4-hydrology/delta.png` | 190 KiB | direct link | docs/worldgen-v4-hydrology.md |
| `docs/images/worldgen-v4-hydrology/estuary.png` | 425 KiB | direct link | docs/worldgen-v4-hydrology.md |
| `docs/images/worldgen-v4-hydrology/frozen_falls.png` | 528 KiB | direct link | docs/worldgen-v4-hydrology.md |
| `docs/images/worldgen-v4-hydrology/lake.png` | 460 KiB | direct link | docs/worldgen-v4-hydrology.md |
| `docs/images/worldgen-v4-hydrology/macro-1337.png` | 192 KiB | direct link | docs/worldgen-v4-hydrology.md |
| `docs/images/worldgen-v4-hydrology/proposed-references/river_confluence.png` | 570 KiB | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-hydrology`) |
| `docs/images/worldgen-v4-hydrology/proposed-references/river_lake.png` | 506 KiB | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-hydrology`) |
| `docs/images/worldgen-v4-hydrology/proposed-references/river_mouth.png` | 428 KiB | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-hydrology`) |
| `docs/images/worldgen-v4-hydrology/proposed-references/river_steps.png` | 528 KiB | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-hydrology`) |
| `docs/images/worldgen-v4-hydrology/proposed-references/water_flight.png` | 126 KiB | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-hydrology`) |
| `docs/images/worldgen-v4-hydrology/regional_lake.png` | 506 KiB | direct link | docs/worldgen-v4-hydrology.md |
| `docs/images/worldgen-v4-hydrology/review/new-alpine_source.png` | 430 KiB | direct link | docs/worldgen-v4-hydrology-review.md |
| `docs/images/worldgen-v4-hydrology/review/new-basin.png` | 459 KiB | direct link | docs/worldgen-v4-hydrology-review.md |
| `docs/images/worldgen-v4-hydrology/review/new-closed_basin.png` | 510 KiB | direct link | docs/worldgen-v4-hydrology-review.md |
| `docs/images/worldgen-v4-hydrology/review/new-deep_ocean.png` | 304 KiB | direct link | docs/worldgen-v4-hydrology-review.md |
| `docs/images/worldgen-v4-hydrology/review/new-delta.png` | 193 KiB | direct link | docs/worldgen-v4-hydrology-review.md |
| `docs/images/worldgen-v4-hydrology/review/new-estuary.png` | 428 KiB | direct link | docs/worldgen-v4-hydrology-review.md |
| `docs/images/worldgen-v4-hydrology/review/new-frozen_falls.png` | 528 KiB | direct link | docs/worldgen-v4-hydrology-review.md |
| `docs/images/worldgen-v4-hydrology/review/new-held-out.png` | 103 KiB | direct link | docs/worldgen-v4-hydrology-review.md |
| `docs/images/worldgen-v4-hydrology/review/new-ice.png` | 534 KiB | direct link | docs/worldgen-v4-hydrology-review.md |
| `docs/images/worldgen-v4-hydrology/review/new-macro.png` | 45 KiB | direct link | docs/worldgen-v4-hydrology-review.md |
| `docs/images/worldgen-v4-hydrology/review/new-meanders.png` | 497 KiB | direct link | docs/worldgen-v4-hydrology-review.md |
| `docs/images/worldgen-v4-hydrology/review/new-reef.png` | 548 KiB | direct link | docs/worldgen-v4-hydrology-review.md |
| `docs/images/worldgen-v4-hydrology/review/new-regional_lake.png` | 505 KiB | direct link | docs/worldgen-v4-hydrology-review.md |
| `docs/images/worldgen-v4-hydrology/review/new-rocky_coast.png` | 376 KiB | direct link | docs/worldgen-v4-hydrology-review.md |
| `docs/images/worldgen-v4-hydrology/review/new-torrent.png` | 321 KiB | direct link | docs/worldgen-v4-hydrology-review.md |
| `docs/images/worldgen-v4-hydrology/review/new-tributaries.png` | 570 KiB | direct link | docs/worldgen-v4-hydrology-review.md |
| `docs/images/worldgen-v4-hydrology/review/old-alpine_source.png` | 428 KiB | direct link | docs/worldgen-v4-hydrology-review.md |
| `docs/images/worldgen-v4-hydrology/review/old-basin.png` | 460 KiB | direct link | docs/worldgen-v4-hydrology-review.md |
| `docs/images/worldgen-v4-hydrology/review/old-closed_basin.png` | 522 KiB | direct link | docs/worldgen-v4-hydrology-review.md |
| `docs/images/worldgen-v4-hydrology/review/old-deep_ocean.png` | 307 KiB | direct link | docs/worldgen-v4-hydrology-review.md |
| `docs/images/worldgen-v4-hydrology/review/old-delta.png` | 190 KiB | direct link | docs/worldgen-v4-hydrology-review.md |
| `docs/images/worldgen-v4-hydrology/review/old-estuary.png` | 425 KiB | direct link | docs/worldgen-v4-hydrology-review.md |
| `docs/images/worldgen-v4-hydrology/review/old-frozen_falls.png` | 528 KiB | direct link | docs/worldgen-v4-hydrology-review.md |
| `docs/images/worldgen-v4-hydrology/review/old-held-out.png` | 105 KiB | direct link | docs/worldgen-v4-hydrology-review.md |
| `docs/images/worldgen-v4-hydrology/review/old-ice.png` | 534 KiB | direct link | docs/worldgen-v4-hydrology-review.md |
| `docs/images/worldgen-v4-hydrology/review/old-macro.png` | 45 KiB | direct link | docs/worldgen-v4-hydrology-review.md |
| `docs/images/worldgen-v4-hydrology/review/old-meanders.png` | 501 KiB | direct link | docs/worldgen-v4-hydrology-review.md |
| `docs/images/worldgen-v4-hydrology/review/old-reef.png` | 551 KiB | direct link | docs/worldgen-v4-hydrology-review.md |
| `docs/images/worldgen-v4-hydrology/review/old-regional_lake.png` | 506 KiB | direct link | docs/worldgen-v4-hydrology-review.md |
| `docs/images/worldgen-v4-hydrology/review/old-rocky_coast.png` | 384 KiB | direct link | docs/worldgen-v4-hydrology-review.md |
| `docs/images/worldgen-v4-hydrology/review/old-torrent.png` | 321 KiB | direct link | docs/worldgen-v4-hydrology-review.md |
| `docs/images/worldgen-v4-hydrology/review/old-tributaries.png` | 572 KiB | direct link | docs/worldgen-v4-hydrology-review.md |
| `docs/images/worldgen-v4-hydrology/tributaries.png` | 542 KiB | direct link | docs/worldgen-v4-hydrology.md |
| `docs/images/worldgen-v4-landmarks/arch_valley.png` | 400 KiB | direct link | docs/worldgen-v4-landmarks.md |
| `docs/images/worldgen-v4-landmarks/arch_window.png` | 390 KiB | direct link | docs/worldgen-v4-landmarks.md |
| `docs/images/worldgen-v4-landmarks/basalt_ridge.png` | 349 KiB | direct link | docs/worldgen-v4-landmarks.md |
| `docs/images/worldgen-v4-landmarks/granite_tor.png` | 350 KiB | direct link | docs/worldgen-v4-landmarks.md |
| `docs/images/worldgen-v4-landmarks/views_manifest.json` | 2 KiB | direct link | docs/worldgen-v4-landmarks.md |
| `docs/images/worldgen-v4-relief.png` | 620 KiB | direct link | docs/worldgen-v4-relief.md |
| `docs/images/worldgen-v4-underground/atlas-large_0.png` | 374 KiB | direct link | docs/worldgen-v4-underground.md |
| `docs/images/worldgen-v4-underground/atlas-large_1.png` | 545 KiB | direct link | docs/worldgen-v4-underground.md |
| `docs/images/worldgen-v4-underground/chamber.png` | 301 KiB | direct link | docs/worldgen-v4-underground.md |
| `docs/images/worldgen-v4-underground/entrance.png` | 353 KiB | direct link | docs/worldgen-v4-underground.md |
| `docs/images/worldgen-v4-underground/gallery.png` | 238 KiB | direct link | docs/worldgen-v4-underground.md |
| `docs/images/worldgen-v4-underground/lake.png` | 304 KiB | direct link | docs/worldgen-v4-underground.md |
| `docs/images/worldgen-v4-underground/transition.png` | 306 KiB | direct link | docs/worldgen-v4-underground.md |
| `docs/images/worldgen-v4-underground/underground.png` | 26 KiB | direct link | docs/worldgen-v4-underground.md |
| `docs/images/worldgen-v4-underground/vein.png` | 139 KiB | direct link | docs/worldgen-v4-underground.md |
| `docs/images/worldgen-v4-underground/views_manifest.json` | 3 KiB | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-underground`) |
| `docs/images/worldgen-v4-v11/baseline/s1337_glacier_torrent.png` | 328 KiB | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-v11`) |
| `docs/images/worldgen-v4-v11/baseline/s1337_river_junction.png` | 562 KiB | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-v11`) |
| `docs/images/worldgen-v4-v11/baseline/s1337_rocky_coast.png` | 375 KiB | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-v11`) |
| `docs/images/worldgen-v4-v11/baseline/s202607_estuary.png` | 443 KiB | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-v11`) |
| `docs/images/worldgen-v4-v11/baseline/s42_badlands_cliff.png` | 371 KiB | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-v11`) |
| `docs/images/worldgen-v4-v11/baseline/s42_regional_lake.png` | 507 KiB | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-v11`) |
| `docs/images/worldgen-v4-v11/baseline/s42_snowy_forest.png` | 432 KiB | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-v11`) |
| `docs/images/worldgen-v4-v11/baseline/s42_volcanic_region.png` | 385 KiB | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-v11`) |
| `docs/images/worldgen-v4-v11/baseline/views_manifest.json` | 4 KiB | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-v11`) |
| `docs/images/worldgen-v4-v11/capture_provenance.json` | 7 KiB | direct link | docs/worldgen-v4-final.md |
| `docs/images/worldgen-v4-v11/ecology/cold_temperate.png` | 526 KiB | path mention | docs/worldgen-v4-ecology.md (`ecology/cold_temperate.png`) |
| `docs/images/worldgen-v4-v11/ecology/dry_wet.png` | 512 KiB | path mention | docs/worldgen-v4-ecology.md (`ecology/dry_wet.png`) |
| `docs/images/worldgen-v4-v11/ecology/forest_prairie.png` | 474 KiB | path mention | docs/worldgen-v4-ecology.md (`ecology/forest_prairie.png`) |
| `docs/images/worldgen-v4-v11/ecology/mountain_lowland.png` | 400 KiB | path mention | docs/worldgen-v4-ecology.md (`ecology/mountain_lowland.png`) |
| `docs/images/worldgen-v4-v11/ecology/riparian.png` | 407 KiB | path mention | docs/worldgen-v4-ecology.md (`ecology/riparian.png`) |
| `docs/images/worldgen-v4-v11/ecology/views_manifest.json` | 2 KiB | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-v11`) |
| `docs/images/worldgen-v4-v11/exploration/capture_provenance.json` | 4 KiB | direct link | docs/worldgen-v4-final.md |
| `docs/images/worldgen-v4-v11/exploration/exploration_sheet.png` | 1.2 MiB | direct link | docs/worldgen-v4-final.md |
| `docs/images/worldgen-v4-v11/exploration/s4217_spawn_origin.png` | 357 KiB | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-v11`) |
| `docs/images/worldgen-v4-v11/exploration/s4217_transect_east512.png` | 374 KiB | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-v11`) |
| `docs/images/worldgen-v4-v11/exploration/s4217_transect_north1024.png` | 449 KiB | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-v11`) |
| `docs/images/worldgen-v4-v11/exploration/s4217_transect_sw1536.png` | 382 KiB | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-v11`) |
| `docs/images/worldgen-v4-v11/exploration/s733199_spawn_origin.png` | 466 KiB | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-v11`) |
| `docs/images/worldgen-v4-v11/exploration/s733199_transect_east512.png` | 260 KiB | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-v11`) |
| `docs/images/worldgen-v4-v11/exploration/s733199_transect_north1024.png` | 482 KiB | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-v11`) |
| `docs/images/worldgen-v4-v11/exploration/s733199_transect_sw1536.png` | 483 KiB | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-v11`) |
| `docs/images/worldgen-v4-v11/exploration/s863251_spawn_origin.png` | 352 KiB | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-v11`) |
| `docs/images/worldgen-v4-v11/exploration/s863251_transect_east512.png` | 367 KiB | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-v11`) |
| `docs/images/worldgen-v4-v11/exploration/s863251_transect_north1024.png` | 354 KiB | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-v11`) |
| `docs/images/worldgen-v4-v11/exploration/s9001_spawn_origin.png` | 398 KiB | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-v11`) |
| `docs/images/worldgen-v4-v11/exploration/s9001_transect_east512.png` | 390 KiB | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-v11`) |
| `docs/images/worldgen-v4-v11/exploration/s9001_transect_north1024.png` | 532 KiB | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-v11`) |
| `docs/images/worldgen-v4-v11/exploration/s9001_transect_sw1536.png` | 495 KiB | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-v11`) |
| `docs/images/worldgen-v4-v11/exploration/views_manifest.json` | 7 KiB | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-v11`) |
| `docs/images/worldgen-v4-v11/geology/badlands_cliff.png` | 371 KiB | path mention | docs/rendering-v2.md (`geology/badlands_cliff.png`) |
| `docs/images/worldgen-v4-v11/geology/mountain_rock_face.png` | 415 KiB | path mention | docs/rendering-v2.md (`geology/mountain_rock_face.png`) |
| `docs/images/worldgen-v4-v11/geology/province_transition.png` | 420 KiB | path mention | docs/worldgen-v4-geology.md (`geology/province_transition.png`) |
| `docs/images/worldgen-v4-v11/geology/views_manifest.json` | 2 KiB | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-v11`) |
| `docs/images/worldgen-v4-v11/geology/volcanic_region.png` | 385 KiB | path mention | docs/worldgen-v4-geology.md (`geology/volcanic_region.png`) |
| `docs/images/worldgen-v4-v11/hydrology/alpine_source.png` | 414 KiB | path mention | docs/worldgen-v4-hydrology.md (`hydrology/alpine_source.png`) |
| `docs/images/worldgen-v4-v11/hydrology/closed_basin.png` | 508 KiB | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-v11`) |
| `docs/images/worldgen-v4-v11/hydrology/deep_ocean.png` | 299 KiB | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-v11`) |
| `docs/images/worldgen-v4-v11/hydrology/estuary.png` | 443 KiB | path mention | docs/worldgen-v4-hydrology.md (`hydrology/estuary.png`) |
| `docs/images/worldgen-v4-v11/hydrology/frozen_falls.png` | 479 KiB | path mention | docs/worldgen-v4-hydrology.md (`hydrology/frozen_falls.png`) |
| `docs/images/worldgen-v4-v11/hydrology/ice.png` | 523 KiB | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-v11`) |
| `docs/images/worldgen-v4-v11/hydrology/meanders.png` | 482 KiB | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-v11`) |
| `docs/images/worldgen-v4-v11/hydrology/reef.png` | 536 KiB | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-v11`) |
| `docs/images/worldgen-v4-v11/hydrology/regional_lake.png` | 507 KiB | path mention | docs/worldgen-v4-hydrology.md (`hydrology/regional_lake.png`) |
| `docs/images/worldgen-v4-v11/hydrology/rocky_coast.png` | 375 KiB | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-v11`) |
| `docs/images/worldgen-v4-v11/hydrology/torrent.png` | 328 KiB | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-v11`) |
| `docs/images/worldgen-v4-v11/hydrology/tributaries.png` | 562 KiB | path mention | docs/worldgen-v4-hydrology.md (`hydrology/tributaries.png`) |
| `docs/images/worldgen-v4-v11/hydrology/views_manifest.json` | 5 KiB | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-v11`) |
| `docs/images/worldgen-v4-v11/landmarks/arch_valley.png` | 400 KiB | path mention | docs/worldgen-v4-landmarks.md (`landmarks/arch_valley.png`) |
| `docs/images/worldgen-v4-v11/landmarks/arch_window.png` | 390 KiB | path mention | docs/worldgen-v4-landmarks.md (`landmarks/arch_window.png`) |
| `docs/images/worldgen-v4-v11/landmarks/basalt_ridge.png` | 349 KiB | path mention | docs/worldgen-v4-landmarks.md (`landmarks/basalt_ridge.png`) |
| `docs/images/worldgen-v4-v11/landmarks/granite_tor.png` | 351 KiB | path mention | docs/worldgen-v4-landmarks.md (`landmarks/granite_tor.png`) |
| `docs/images/worldgen-v4-v11/landmarks/views_manifest.json` | 2 KiB | path mention | docs/worldgen-v4-landmarks.md (`landmarks/views_manifest.json`) |
| `docs/images/worldgen-v4-v11/underground/chamber.png` | 301 KiB | path mention | docs/worldgen-v4-underground.md (`underground/chamber.png`) |
| `docs/images/worldgen-v4-v11/underground/entrance.png` | 353 KiB | path mention | docs/worldgen-v4-underground.md (`underground/entrance.png`) |
| `docs/images/worldgen-v4-v11/underground/gallery.png` | 238 KiB | path mention | docs/worldgen-v4-underground.md (`underground/gallery.png`) |
| `docs/images/worldgen-v4-v11/underground/lake.png` | 304 KiB | path mention | docs/worldgen-v4-underground.md (`underground/lake.png`) |
| `docs/images/worldgen-v4-v11/underground/transition.png` | 306 KiB | path mention | docs/worldgen-v4-underground.md (`underground/transition.png`) |
| `docs/images/worldgen-v4-v11/underground/vein.png` | 139 KiB | path mention | docs/worldgen-v4-underground.md (`underground/vein.png`) |
| `docs/images/worldgen-v4-v11/underground/views_manifest.json` | 3 KiB | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-v11`) |
| `docs/images/worldgen-v4-v11/v11_recapture_sheet.png` | 4.2 MiB | direct link | docs/worldgen-v4-final.md |
| `docs/images/worldgen-v4-v11/vegetation/dryland_savanna.png` | 498 KiB | path mention | docs/worldgen-v4-vegetation.md (`vegetation/dryland_savanna.png`) |
| `docs/images/worldgen-v4-v11/vegetation/forest_edge_meadow.png` | 464 KiB | path mention | docs/worldgen-v4-vegetation.md (`vegetation/forest_edge_meadow.png`) |
| `docs/images/worldgen-v4-v11/vegetation/mangrove_roots.png` | 532 KiB | path mention | docs/worldgen-v4-vegetation.md (`vegetation/mangrove_roots.png`) |
| `docs/images/worldgen-v4-v11/vegetation/mixed_forest_clearing.png` | 432 KiB | path mention | docs/worldgen-v4-vegetation.md (`vegetation/mixed_forest_clearing.png`) |
| `docs/images/worldgen-v4-v11/vegetation/old_growth_stands.png` | 509 KiB | path mention | docs/rendering-v2.md (`vegetation/old_growth_stands.png`) |
| `docs/images/worldgen-v4-v11/vegetation/riparian_wetland.png` | 405 KiB | path mention | docs/worldgen-v4-vegetation.md (`vegetation/riparian_wetland.png`) |
| `docs/images/worldgen-v4-v11/vegetation/views_manifest.json` | 3 KiB | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-v11`) |
| `docs/images/worldgen-v4-vegetation/dryland_savanna.png` | 498 KiB | direct link | docs/worldgen-v4-vegetation.md |
| `docs/images/worldgen-v4-vegetation/forest_edge_meadow.png` | 464 KiB | direct link | docs/worldgen-v4-vegetation.md |
| `docs/images/worldgen-v4-vegetation/mangrove_roots.png` | 532 KiB | direct link | docs/worldgen-v4-vegetation.md |
| `docs/images/worldgen-v4-vegetation/mixed_forest_clearing.png` | 432 KiB | direct link | docs/worldgen-v4-vegetation.md |
| `docs/images/worldgen-v4-vegetation/old_growth_stands.png` | 509 KiB | direct link | docs/rendering-v2.md |
| `docs/images/worldgen-v4-vegetation/riparian_wetland.png` | 405 KiB | direct link | docs/worldgen-v4-vegetation.md |
| `docs/images/worldgen-v4-vegetation/views_manifest.json` | 3 KiB | gallery-level | docs/rendering-v2.md (directory `images/worldgen-v4-vegetation`) |
| `docs/images/worldgen-v4-vr/README.md` | 12 KiB | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-vr`) |
| `docs/images/worldgen-v4-vr/scenes.csv` | 6 KiB | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-vr`) |
| `docs/images/worldgen-v4-vr/scenes/aa_closeup/actual.png` | 204 KiB | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-vr`) |
| `docs/images/worldgen-v4-vr/scenes/aa_closeup/diff.png` | 279 KiB | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-vr`) |
| `docs/images/worldgen-v4-vr/scenes/aa_closeup/errors.txt` | 65 B | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-vr`) |
| `docs/images/worldgen-v4-vr/scenes/aa_closeup/expected.png` | 297 KiB | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-vr`) |
| `docs/images/worldgen-v4-vr/scenes/aa_closeup/metrics.txt` | 156 B | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-vr`) |
| `docs/images/worldgen-v4-vr/scenes/aa_closeup_off/actual.png` | 165 KiB | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-vr`) |
| `docs/images/worldgen-v4-vr/scenes/aa_closeup_off/diff.png` | 238 KiB | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-vr`) |
| `docs/images/worldgen-v4-vr/scenes/aa_closeup_off/errors.txt` | 65 B | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-vr`) |
| `docs/images/worldgen-v4-vr/scenes/aa_closeup_off/expected.png` | 234 KiB | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-vr`) |
| `docs/images/worldgen-v4-vr/scenes/aa_closeup_off/metrics.txt` | 155 B | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-vr`) |
| `docs/images/worldgen-v4-vr/scenes/aa_silhouette/actual.png` | 445 KiB | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-vr`) |
| `docs/images/worldgen-v4-vr/scenes/aa_silhouette/diff.png` | 235 KiB | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-vr`) |
| `docs/images/worldgen-v4-vr/scenes/aa_silhouette/errors.txt` | 65 B | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-vr`) |
| `docs/images/worldgen-v4-vr/scenes/aa_silhouette/expected.png` | 409 KiB | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-vr`) |
| `docs/images/worldgen-v4-vr/scenes/aa_silhouette/metrics.txt` | 155 B | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-vr`) |
| `docs/images/worldgen-v4-vr/scenes/aa_silhouette_off/actual.png` | 401 KiB | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-vr`) |
| `docs/images/worldgen-v4-vr/scenes/aa_silhouette_off/diff.png` | 227 KiB | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-vr`) |
| `docs/images/worldgen-v4-vr/scenes/aa_silhouette_off/errors.txt` | 65 B | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-vr`) |
| `docs/images/worldgen-v4-vr/scenes/aa_silhouette_off/expected.png` | 363 KiB | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-vr`) |
| `docs/images/worldgen-v4-vr/scenes/aa_silhouette_off/metrics.txt` | 155 B | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-vr`) |
| `docs/images/worldgen-v4-vr/scenes/auto_exposure_cave/actual.png` | 142 KiB | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-vr`) |
| `docs/images/worldgen-v4-vr/scenes/auto_exposure_cave/diff.png` | 286 KiB | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-vr`) |
| `docs/images/worldgen-v4-vr/scenes/auto_exposure_cave/errors.txt` | 65 B | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-vr`) |
| `docs/images/worldgen-v4-vr/scenes/auto_exposure_cave/expected.png` | 226 KiB | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-vr`) |
| `docs/images/worldgen-v4-vr/scenes/auto_exposure_cave/metrics.txt` | 156 B | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-vr`) |
| `docs/images/worldgen-v4-vr/scenes/auto_exposure_noon/actual.png` | 408 KiB | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-vr`) |
| `docs/images/worldgen-v4-vr/scenes/auto_exposure_noon/diff.png` | 222 KiB | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-vr`) |
| `docs/images/worldgen-v4-vr/scenes/auto_exposure_noon/errors.txt` | 65 B | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-vr`) |
| `docs/images/worldgen-v4-vr/scenes/auto_exposure_noon/expected.png` | 512 KiB | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-vr`) |
| `docs/images/worldgen-v4-vr/scenes/auto_exposure_noon/metrics.txt` | 155 B | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-vr`) |
| `docs/images/worldgen-v4-vr/scenes/cascade_transition/actual.png` | 340 KiB | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-vr`) |
| `docs/images/worldgen-v4-vr/scenes/cascade_transition/diff.png` | 229 KiB | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-vr`) |
| `docs/images/worldgen-v4-vr/scenes/cascade_transition/errors.txt` | 65 B | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-vr`) |
| `docs/images/worldgen-v4-vr/scenes/cascade_transition/expected.png` | 437 KiB | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-vr`) |
| `docs/images/worldgen-v4-vr/scenes/cascade_transition/metrics.txt` | 154 B | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-vr`) |
| `docs/images/worldgen-v4-vr/scenes/cave_basin/actual.png` | 387 KiB | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-vr`) |
| `docs/images/worldgen-v4-vr/scenes/cave_basin/diff.png` | 180 KiB | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-vr`) |
| `docs/images/worldgen-v4-vr/scenes/cave_basin/errors.txt` | 65 B | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-vr`) |
| `docs/images/worldgen-v4-vr/scenes/cave_basin/expected.png` | 306 KiB | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-vr`) |
| `docs/images/worldgen-v4-vr/scenes/cave_basin/metrics.txt` | 148 B | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-vr`) |
| `docs/images/worldgen-v4-vr/scenes/cave_emissive/actual.png` | 324 KiB | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-vr`) |
| `docs/images/worldgen-v4-vr/scenes/cave_emissive/diff.png` | 312 KiB | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-vr`) |
| `docs/images/worldgen-v4-vr/scenes/cave_emissive/errors.txt` | 65 B | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-vr`) |
| `docs/images/worldgen-v4-vr/scenes/cave_emissive/expected.png` | 258 KiB | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-vr`) |
| `docs/images/worldgen-v4-vr/scenes/cave_emissive/metrics.txt` | 156 B | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-vr`) |
| `docs/images/worldgen-v4-vr/scenes/deep_cave_lake/actual.png` | 341 KiB | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-vr`) |
| `docs/images/worldgen-v4-vr/scenes/deep_cave_lake/diff.png` | 341 KiB | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-vr`) |
| `docs/images/worldgen-v4-vr/scenes/deep_cave_lake/errors.txt` | 65 B | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-vr`) |
| `docs/images/worldgen-v4-vr/scenes/deep_cave_lake/expected.png` | 324 KiB | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-vr`) |
| `docs/images/worldgen-v4-vr/scenes/deep_cave_lake/metrics.txt` | 156 B | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-vr`) |
| `docs/images/worldgen-v4-vr/scenes/fog_dry_sunset/actual.png` | 357 KiB | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-vr`) |
| `docs/images/worldgen-v4-vr/scenes/fog_dry_sunset/diff.png` | 39 KiB | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-vr`) |
| `docs/images/worldgen-v4-vr/scenes/fog_dry_sunset/errors.txt` | 65 B | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-vr`) |
| `docs/images/worldgen-v4-vr/scenes/fog_dry_sunset/expected.png` | 372 KiB | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-vr`) |
| `docs/images/worldgen-v4-vr/scenes/fog_dry_sunset/metrics.txt` | 155 B | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-vr`) |
| `docs/images/worldgen-v4-vr/scenes/fog_frost_dawn/actual.png` | 398 KiB | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-vr`) |
| `docs/images/worldgen-v4-vr/scenes/fog_frost_dawn/diff.png` | 200 KiB | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-vr`) |
| `docs/images/worldgen-v4-vr/scenes/fog_frost_dawn/errors.txt` | 65 B | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-vr`) |
| `docs/images/worldgen-v4-vr/scenes/fog_frost_dawn/expected.png` | 396 KiB | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-vr`) |
| `docs/images/worldgen-v4-vr/scenes/fog_frost_dawn/metrics.txt` | 155 B | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-vr`) |
| `docs/images/worldgen-v4-vr/scenes/item_entities/actual.png` | 296 KiB | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-vr`) |
| `docs/images/worldgen-v4-vr/scenes/item_entities/diff.png` | 201 KiB | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-vr`) |
| `docs/images/worldgen-v4-vr/scenes/item_entities/errors.txt` | 65 B | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-vr`) |
| `docs/images/worldgen-v4-vr/scenes/item_entities/expected.png` | 224 KiB | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-vr`) |
| `docs/images/worldgen-v4-vr/scenes/item_entities/metrics.txt` | 155 B | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-vr`) |
| `docs/images/worldgen-v4-vr/scenes/item_max_population/actual.png` | 477 KiB | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-vr`) |
| `docs/images/worldgen-v4-vr/scenes/item_max_population/diff.png` | 354 KiB | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-vr`) |
| `docs/images/worldgen-v4-vr/scenes/item_max_population/errors.txt` | 65 B | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-vr`) |
| `docs/images/worldgen-v4-vr/scenes/item_max_population/expected.png` | 442 KiB | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-vr`) |
| `docs/images/worldgen-v4-vr/scenes/item_max_population/metrics.txt` | 154 B | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-vr`) |
| `docs/images/worldgen-v4-vr/scenes/item_population/actual.png` | 430 KiB | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-vr`) |
| `docs/images/worldgen-v4-vr/scenes/item_population/diff.png` | 313 KiB | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-vr`) |
| `docs/images/worldgen-v4-vr/scenes/item_population/errors.txt` | 65 B | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-vr`) |
| `docs/images/worldgen-v4-vr/scenes/item_population/expected.png` | 389 KiB | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-vr`) |
| `docs/images/worldgen-v4-vr/scenes/item_population/metrics.txt` | 155 B | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-vr`) |
| `docs/images/worldgen-v4-vr/scenes/midnight/actual.png` | 131 KiB | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-vr`) |
| `docs/images/worldgen-v4-vr/scenes/midnight/diff.png` | 194 KiB | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-vr`) |
| `docs/images/worldgen-v4-vr/scenes/midnight/errors.txt` | 65 B | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-vr`) |
| `docs/images/worldgen-v4-vr/scenes/midnight/expected.png` | 194 KiB | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-vr`) |
| `docs/images/worldgen-v4-vr/scenes/midnight/metrics.txt` | 156 B | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-vr`) |
| `docs/images/worldgen-v4-vr/scenes/mob_lighting/actual.png` | 515 KiB | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-vr`) |
| `docs/images/worldgen-v4-vr/scenes/mob_lighting/diff.png` | 250 KiB | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-vr`) |
| `docs/images/worldgen-v4-vr/scenes/mob_lighting/errors.txt` | 65 B | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-vr`) |
| `docs/images/worldgen-v4-vr/scenes/mob_lighting/expected.png` | 455 KiB | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-vr`) |
| `docs/images/worldgen-v4-vr/scenes/mob_lighting/metrics.txt` | 155 B | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-vr`) |
| `docs/images/worldgen-v4-vr/scenes/noon_terrain/actual.png` | 408 KiB | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-vr`) |
| `docs/images/worldgen-v4-vr/scenes/noon_terrain/diff.png` | 221 KiB | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-vr`) |
| `docs/images/worldgen-v4-vr/scenes/noon_terrain/errors.txt` | 65 B | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-vr`) |
| `docs/images/worldgen-v4-vr/scenes/noon_terrain/expected.png` | 512 KiB | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-vr`) |
| `docs/images/worldgen-v4-vr/scenes/noon_terrain/metrics.txt` | 155 B | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-vr`) |
| `docs/images/worldgen-v4-vr/scenes/river_confluence/actual.png` | 562 KiB | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-vr`) |
| `docs/images/worldgen-v4-vr/scenes/river_confluence/diff.png` | 232 KiB | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-vr`) |
| `docs/images/worldgen-v4-vr/scenes/river_confluence/errors.txt` | 65 B | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-vr`) |
| `docs/images/worldgen-v4-vr/scenes/river_confluence/expected.png` | 485 KiB | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-vr`) |
| `docs/images/worldgen-v4-vr/scenes/river_confluence/metrics.txt` | 155 B | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-vr`) |
| `docs/images/worldgen-v4-vr/scenes/river_lake/actual.png` | 507 KiB | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-vr`) |
| `docs/images/worldgen-v4-vr/scenes/river_lake/diff.png` | 296 KiB | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-vr`) |
| `docs/images/worldgen-v4-vr/scenes/river_lake/errors.txt` | 65 B | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-vr`) |
| `docs/images/worldgen-v4-vr/scenes/river_lake/expected.png` | 557 KiB | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-vr`) |
| `docs/images/worldgen-v4-vr/scenes/river_lake/metrics.txt` | 155 B | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-vr`) |
| `docs/images/worldgen-v4-vr/scenes/river_mouth/actual.png` | 443 KiB | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-vr`) |
| `docs/images/worldgen-v4-vr/scenes/river_mouth/diff.png` | 202 KiB | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-vr`) |
| `docs/images/worldgen-v4-vr/scenes/river_mouth/errors.txt` | 65 B | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-vr`) |
| `docs/images/worldgen-v4-vr/scenes/river_mouth/expected.png` | 439 KiB | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-vr`) |
| `docs/images/worldgen-v4-vr/scenes/river_mouth/metrics.txt` | 155 B | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-vr`) |
| `docs/images/worldgen-v4-vr/scenes/river_steps/actual.png` | 479 KiB | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-vr`) |
| `docs/images/worldgen-v4-vr/scenes/river_steps/diff.png` | 204 KiB | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-vr`) |
| `docs/images/worldgen-v4-vr/scenes/river_steps/errors.txt` | 65 B | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-vr`) |
| `docs/images/worldgen-v4-vr/scenes/river_steps/expected.png` | 542 KiB | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-vr`) |
| `docs/images/worldgen-v4-vr/scenes/river_steps/metrics.txt` | 155 B | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-vr`) |
| `docs/images/worldgen-v4-vr/scenes/sunset/actual.png` | 288 KiB | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-vr`) |
| `docs/images/worldgen-v4-vr/scenes/sunset/diff.png` | 271 KiB | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-vr`) |
| `docs/images/worldgen-v4-vr/scenes/sunset/errors.txt` | 65 B | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-vr`) |
| `docs/images/worldgen-v4-vr/scenes/sunset/expected.png` | 417 KiB | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-vr`) |
| `docs/images/worldgen-v4-vr/scenes/sunset/metrics.txt` | 154 B | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-vr`) |
| `docs/images/worldgen-v4-vr/scenes/underwater/actual.png` | 208 KiB | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-vr`) |
| `docs/images/worldgen-v4-vr/scenes/underwater/diff.png` | 195 KiB | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-vr`) |
| `docs/images/worldgen-v4-vr/scenes/underwater/errors.txt` | 65 B | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-vr`) |
| `docs/images/worldgen-v4-vr/scenes/underwater/expected.png` | 339 KiB | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-vr`) |
| `docs/images/worldgen-v4-vr/scenes/underwater/metrics.txt` | 154 B | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-vr`) |
| `docs/images/worldgen-v4-vr/scenes/underwater_deep/actual.png` | 303 KiB | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-vr`) |
| `docs/images/worldgen-v4-vr/scenes/underwater_deep/diff.png` | 307 KiB | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-vr`) |
| `docs/images/worldgen-v4-vr/scenes/underwater_deep/errors.txt` | 65 B | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-vr`) |
| `docs/images/worldgen-v4-vr/scenes/underwater_deep/expected.png` | 446 KiB | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-vr`) |
| `docs/images/worldgen-v4-vr/scenes/underwater_deep/metrics.txt` | 155 B | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-vr`) |
| `docs/images/worldgen-v4-vr/scenes/water_cave_lava/actual.png` | 359 KiB | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-vr`) |
| `docs/images/worldgen-v4-vr/scenes/water_cave_lava/diff.png` | 309 KiB | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-vr`) |
| `docs/images/worldgen-v4-vr/scenes/water_cave_lava/errors.txt` | 65 B | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-vr`) |
| `docs/images/worldgen-v4-vr/scenes/water_cave_lava/expected.png` | 234 KiB | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-vr`) |
| `docs/images/worldgen-v4-vr/scenes/water_cave_lava/metrics.txt` | 156 B | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-vr`) |
| `docs/images/worldgen-v4-vr/scenes/water_cave_pool/actual.png` | 285 KiB | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-vr`) |
| `docs/images/worldgen-v4-vr/scenes/water_cave_pool/diff.png` | 323 KiB | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-vr`) |
| `docs/images/worldgen-v4-vr/scenes/water_cave_pool/errors.txt` | 65 B | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-vr`) |
| `docs/images/worldgen-v4-vr/scenes/water_cave_pool/expected.png` | 180 KiB | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-vr`) |
| `docs/images/worldgen-v4-vr/scenes/water_cave_pool/metrics.txt` | 156 B | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-vr`) |
| `docs/images/worldgen-v4-vr/scenes/water_deep_horizon/actual.png` | 303 KiB | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-vr`) |
| `docs/images/worldgen-v4-vr/scenes/water_deep_horizon/diff.png` | 197 KiB | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-vr`) |
| `docs/images/worldgen-v4-vr/scenes/water_deep_horizon/errors.txt` | 65 B | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-vr`) |
| `docs/images/worldgen-v4-vr/scenes/water_deep_horizon/expected.png` | 371 KiB | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-vr`) |
| `docs/images/worldgen-v4-vr/scenes/water_deep_horizon/metrics.txt` | 156 B | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-vr`) |
| `docs/images/worldgen-v4-vr/scenes/water_flight/actual.png` | 122 KiB | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-vr`) |
| `docs/images/worldgen-v4-vr/scenes/water_flight/diff.png` | 157 KiB | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-vr`) |
| `docs/images/worldgen-v4-vr/scenes/water_flight/errors.txt` | 65 B | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-vr`) |
| `docs/images/worldgen-v4-vr/scenes/water_flight/expected.png` | 159 KiB | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-vr`) |
| `docs/images/worldgen-v4-vr/scenes/water_flight/metrics.txt` | 156 B | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-vr`) |
| `docs/images/worldgen-v4-vr/scenes/water_shallow_grazing/actual.png` | 368 KiB | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-vr`) |
| `docs/images/worldgen-v4-vr/scenes/water_shallow_grazing/diff.png` | 235 KiB | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-vr`) |
| `docs/images/worldgen-v4-vr/scenes/water_shallow_grazing/errors.txt` | 65 B | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-vr`) |
| `docs/images/worldgen-v4-vr/scenes/water_shallow_grazing/expected.png` | 388 KiB | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-vr`) |
| `docs/images/worldgen-v4-vr/scenes/water_shallow_grazing/metrics.txt` | 155 B | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-vr`) |
| `docs/images/worldgen-v4-vr/scenes/water_shore/actual.png` | 504 KiB | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-vr`) |
| `docs/images/worldgen-v4-vr/scenes/water_shore/diff.png` | 219 KiB | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-vr`) |
| `docs/images/worldgen-v4-vr/scenes/water_shore/errors.txt` | 65 B | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-vr`) |
| `docs/images/worldgen-v4-vr/scenes/water_shore/expected.png` | 454 KiB | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-vr`) |
| `docs/images/worldgen-v4-vr/scenes/water_shore/metrics.txt` | 155 B | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-vr`) |
| `docs/images/worldgen-v4-vr/sheets/sheet1.png` | 2.0 MiB | path mention | docs/worldgen-v4-final.md (`sheets/sheet1.png`) |
| `docs/images/worldgen-v4-vr/sheets/sheet2.png` | 1.8 MiB | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-vr`) |
| `docs/images/worldgen-v4-vr/sheets/sheet3.png` | 2.1 MiB | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-vr`) |
| `docs/images/worldgen-v4-vr/sheets/sheet4.png` | 1.5 MiB | gallery-level | docs/worldgen-v4-final.md (directory `images/worldgen-v4-vr`) |

</details>

## Appendix B — Detail of the 210 gallery-level files

Signals: **M** = listed by name in a gallery manifest/sidecar · **T** =
referenced in `tests/`/`benchmarks/`/`src/` · **D** = nominal mention (basename
or stem) in a doc · **H** = direct reference in git history.

<details>
<summary>Click to expand the detail (210 rows)</summary>

| File | Size | Signals | Referenced by (directory) | Last touch |
| --- | ---: | --- | --- | --- |
| `docs/images/rendering-integration/clouds.jpg` | 1.0 MiB | TD | `docs/rendering-integration.md` | `98a4e84` 2026-12-17 |
| `docs/images/rendering-integration/flight.jpg` | 263 KiB | TD | `docs/rendering-integration.md` | `98a4e84` 2026-12-17 |
| `docs/images/rendering-integration/held_west.jpg` | 979 KiB | TD | `docs/rendering-integration.md` | `98a4e84` 2026-12-17 |
| `docs/images/rendering-integration/lake.jpg` | 1.1 MiB | TDH | `docs/rendering-integration.md` | `98a4e84` 2026-12-17 |
| `docs/images/rendering-materials/gallery-comparison.png` | 416 KiB | — | `docs/rendering-materials.md` | `67183ec` 2026-12-17 |
| `docs/images/worldgen-v4-final/baseline_views_manifest.json` | 4 KiB | H | `docs/worldgen-v4-final.md` | `a087248` 2026-12-15 |
| `docs/images/worldgen-v4-hydrology/proposed-references/river_confluence.png` | 570 KiB | TDH | `docs/worldgen-v4-final.md`, `docs/worldgen-v4-hydrology-review.md` | `101db8d` 2026-12-13 |
| `docs/images/worldgen-v4-hydrology/proposed-references/river_lake.png` | 506 KiB | TDH | `docs/worldgen-v4-final.md`, `docs/worldgen-v4-hydrology-review.md` | `101db8d` 2026-12-13 |
| `docs/images/worldgen-v4-hydrology/proposed-references/river_mouth.png` | 428 KiB | TDH | `docs/worldgen-v4-final.md`, `docs/worldgen-v4-hydrology-review.md` | `101db8d` 2026-12-13 |
| `docs/images/worldgen-v4-hydrology/proposed-references/river_steps.png` | 528 KiB | TDH | `docs/worldgen-v4-final.md`, `docs/worldgen-v4-hydrology-review.md` | `101db8d` 2026-12-13 |
| `docs/images/worldgen-v4-hydrology/proposed-references/water_flight.png` | 126 KiB | TDH | `docs/worldgen-v4-final.md`, `docs/worldgen-v4-hydrology-review.md` | `101db8d` 2026-12-13 |
| `docs/images/worldgen-v4-underground/views_manifest.json` | 3 KiB | H | `docs/worldgen-v4-final.md`, `docs/worldgen-v4-underground.md` | `fdda071` 2026-12-15 |
| `docs/images/worldgen-v4-v11/baseline/s1337_glacier_torrent.png` | 328 KiB | MTD | `docs/worldgen-v4-final.md` | `ea1633a` 2026-12-16 |
| `docs/images/worldgen-v4-v11/baseline/s1337_river_junction.png` | 562 KiB | MT | `docs/worldgen-v4-final.md` | `ea1633a` 2026-12-16 |
| `docs/images/worldgen-v4-v11/baseline/s1337_rocky_coast.png` | 375 KiB | MTD | `docs/worldgen-v4-final.md` | `ea1633a` 2026-12-16 |
| `docs/images/worldgen-v4-v11/baseline/s202607_estuary.png` | 443 KiB | MTD | `docs/worldgen-v4-final.md` | `ea1633a` 2026-12-16 |
| `docs/images/worldgen-v4-v11/baseline/s42_badlands_cliff.png` | 371 KiB | MTD | `docs/worldgen-v4-final.md` | `ea1633a` 2026-12-16 |
| `docs/images/worldgen-v4-v11/baseline/s42_regional_lake.png` | 507 KiB | MTD | `docs/worldgen-v4-final.md` | `ea1633a` 2026-12-16 |
| `docs/images/worldgen-v4-v11/baseline/s42_snowy_forest.png` | 432 KiB | MT | `docs/worldgen-v4-final.md` | `ea1633a` 2026-12-16 |
| `docs/images/worldgen-v4-v11/baseline/s42_volcanic_region.png` | 385 KiB | MTD | `docs/worldgen-v4-final.md` | `ea1633a` 2026-12-16 |
| `docs/images/worldgen-v4-v11/baseline/views_manifest.json` | 4 KiB | MTH | `docs/worldgen-v4-final.md` | `ea1633a` 2026-12-16 |
| `docs/images/worldgen-v4-v11/ecology/views_manifest.json` | 2 KiB | MTH | `docs/worldgen-v4-final.md` | `ea1633a` 2026-12-16 |
| `docs/images/worldgen-v4-v11/exploration/s4217_spawn_origin.png` | 357 KiB | MTD | `docs/worldgen-v4-final.md` | `ea1633a` 2026-12-16 |
| `docs/images/worldgen-v4-v11/exploration/s4217_transect_east512.png` | 374 KiB | MT | `docs/worldgen-v4-final.md` | `ea1633a` 2026-12-16 |
| `docs/images/worldgen-v4-v11/exploration/s4217_transect_north1024.png` | 449 KiB | MT | `docs/worldgen-v4-final.md` | `ea1633a` 2026-12-16 |
| `docs/images/worldgen-v4-v11/exploration/s4217_transect_sw1536.png` | 382 KiB | MT | `docs/worldgen-v4-final.md` | `ea1633a` 2026-12-16 |
| `docs/images/worldgen-v4-v11/exploration/s733199_spawn_origin.png` | 466 KiB | MT | `docs/worldgen-v4-final.md` | `ea1633a` 2026-12-16 |
| `docs/images/worldgen-v4-v11/exploration/s733199_transect_east512.png` | 260 KiB | MT | `docs/worldgen-v4-final.md` | `ea1633a` 2026-12-16 |
| `docs/images/worldgen-v4-v11/exploration/s733199_transect_north1024.png` | 482 KiB | MT | `docs/worldgen-v4-final.md` | `ea1633a` 2026-12-16 |
| `docs/images/worldgen-v4-v11/exploration/s733199_transect_sw1536.png` | 483 KiB | MT | `docs/worldgen-v4-final.md` | `ea1633a` 2026-12-16 |
| `docs/images/worldgen-v4-v11/exploration/s863251_spawn_origin.png` | 352 KiB | MT | `docs/worldgen-v4-final.md` | `ea1633a` 2026-12-16 |
| `docs/images/worldgen-v4-v11/exploration/s863251_transect_east512.png` | 367 KiB | MT | `docs/worldgen-v4-final.md` | `ea1633a` 2026-12-16 |
| `docs/images/worldgen-v4-v11/exploration/s863251_transect_north1024.png` | 354 KiB | MT | `docs/worldgen-v4-final.md` | `ea1633a` 2026-12-16 |
| `docs/images/worldgen-v4-v11/exploration/s9001_spawn_origin.png` | 398 KiB | MT | `docs/worldgen-v4-final.md` | `ea1633a` 2026-12-16 |
| `docs/images/worldgen-v4-v11/exploration/s9001_transect_east512.png` | 390 KiB | MT | `docs/worldgen-v4-final.md` | `ea1633a` 2026-12-16 |
| `docs/images/worldgen-v4-v11/exploration/s9001_transect_north1024.png` | 532 KiB | MT | `docs/worldgen-v4-final.md` | `ea1633a` 2026-12-16 |
| `docs/images/worldgen-v4-v11/exploration/s9001_transect_sw1536.png` | 495 KiB | MT | `docs/worldgen-v4-final.md` | `ea1633a` 2026-12-16 |
| `docs/images/worldgen-v4-v11/exploration/views_manifest.json` | 7 KiB | MTH | `docs/worldgen-v4-final.md` | `ea1633a` 2026-12-16 |
| `docs/images/worldgen-v4-v11/geology/views_manifest.json` | 2 KiB | MTH | `docs/worldgen-v4-final.md` | `ea1633a` 2026-12-16 |
| `docs/images/worldgen-v4-v11/hydrology/closed_basin.png` | 508 KiB | MTDH | `docs/worldgen-v4-final.md` | `ea1633a` 2026-12-16 |
| `docs/images/worldgen-v4-v11/hydrology/deep_ocean.png` | 299 KiB | MTDH | `docs/worldgen-v4-final.md` | `ea1633a` 2026-12-16 |
| `docs/images/worldgen-v4-v11/hydrology/ice.png` | 523 KiB | MTDH | `docs/worldgen-v4-final.md` | `ea1633a` 2026-12-16 |
| `docs/images/worldgen-v4-v11/hydrology/meanders.png` | 482 KiB | MTDH | `docs/worldgen-v4-final.md` | `ea1633a` 2026-12-16 |
| `docs/images/worldgen-v4-v11/hydrology/reef.png` | 536 KiB | MTDH | `docs/worldgen-v4-final.md` | `ea1633a` 2026-12-16 |
| `docs/images/worldgen-v4-v11/hydrology/rocky_coast.png` | 375 KiB | MTDH | `docs/worldgen-v4-final.md` | `ea1633a` 2026-12-16 |
| `docs/images/worldgen-v4-v11/hydrology/torrent.png` | 328 KiB | MTDH | `docs/worldgen-v4-final.md` | `ea1633a` 2026-12-16 |
| `docs/images/worldgen-v4-v11/hydrology/views_manifest.json` | 5 KiB | MTH | `docs/worldgen-v4-final.md` | `ea1633a` 2026-12-16 |
| `docs/images/worldgen-v4-v11/underground/views_manifest.json` | 3 KiB | MTH | `docs/worldgen-v4-final.md` | `ea1633a` 2026-12-16 |
| `docs/images/worldgen-v4-v11/vegetation/views_manifest.json` | 3 KiB | MTH | `docs/worldgen-v4-final.md` | `ea1633a` 2026-12-16 |
| `docs/images/worldgen-v4-vegetation/views_manifest.json` | 3 KiB | H | `docs/rendering-v2.md`, `docs/worldgen-v4-final.md` | `99a2d2a` 2026-12-13 |
| `docs/images/worldgen-v4-vr/README.md` | 12 KiB | DH | `docs/worldgen-v4-final.md` | `e6b7c70` 2026-12-20 |
| `docs/images/worldgen-v4-vr/scenes.csv` | 6 KiB | MDH | `docs/worldgen-v4-final.md` | `ea1633a` 2026-12-16 |
| `docs/images/worldgen-v4-vr/scenes/aa_closeup/actual.png` | 204 KiB | MTH | `docs/worldgen-v4-final.md` | `ea1633a` 2026-12-16 |
| `docs/images/worldgen-v4-vr/scenes/aa_closeup/diff.png` | 279 KiB | MTH | `docs/worldgen-v4-final.md` | `ea1633a` 2026-12-16 |
| `docs/images/worldgen-v4-vr/scenes/aa_closeup/errors.txt` | 65 B | MTH | `docs/worldgen-v4-final.md` | `ea1633a` 2026-12-16 |
| `docs/images/worldgen-v4-vr/scenes/aa_closeup/expected.png` | 297 KiB | MTH | `docs/worldgen-v4-final.md` | `ea1633a` 2026-12-16 |
| `docs/images/worldgen-v4-vr/scenes/aa_closeup/metrics.txt` | 156 B | MTH | `docs/worldgen-v4-final.md` | `ea1633a` 2026-12-16 |
| `docs/images/worldgen-v4-vr/scenes/aa_closeup_off/actual.png` | 165 KiB | MTH | `docs/worldgen-v4-final.md` | `ea1633a` 2026-12-16 |
| `docs/images/worldgen-v4-vr/scenes/aa_closeup_off/diff.png` | 238 KiB | MTH | `docs/worldgen-v4-final.md` | `ea1633a` 2026-12-16 |
| `docs/images/worldgen-v4-vr/scenes/aa_closeup_off/errors.txt` | 65 B | MTH | `docs/worldgen-v4-final.md` | `ea1633a` 2026-12-16 |
| `docs/images/worldgen-v4-vr/scenes/aa_closeup_off/expected.png` | 234 KiB | MTH | `docs/worldgen-v4-final.md` | `ea1633a` 2026-12-16 |
| `docs/images/worldgen-v4-vr/scenes/aa_closeup_off/metrics.txt` | 155 B | MTH | `docs/worldgen-v4-final.md` | `ea1633a` 2026-12-16 |
| `docs/images/worldgen-v4-vr/scenes/aa_silhouette/actual.png` | 445 KiB | MTH | `docs/worldgen-v4-final.md` | `ea1633a` 2026-12-16 |
| `docs/images/worldgen-v4-vr/scenes/aa_silhouette/diff.png` | 235 KiB | MTH | `docs/worldgen-v4-final.md` | `ea1633a` 2026-12-16 |
| `docs/images/worldgen-v4-vr/scenes/aa_silhouette/errors.txt` | 65 B | MTH | `docs/worldgen-v4-final.md` | `ea1633a` 2026-12-16 |
| `docs/images/worldgen-v4-vr/scenes/aa_silhouette/expected.png` | 409 KiB | MTH | `docs/worldgen-v4-final.md` | `ea1633a` 2026-12-16 |
| `docs/images/worldgen-v4-vr/scenes/aa_silhouette/metrics.txt` | 155 B | MTH | `docs/worldgen-v4-final.md` | `ea1633a` 2026-12-16 |
| `docs/images/worldgen-v4-vr/scenes/aa_silhouette_off/actual.png` | 401 KiB | MTH | `docs/worldgen-v4-final.md` | `ea1633a` 2026-12-16 |
| `docs/images/worldgen-v4-vr/scenes/aa_silhouette_off/diff.png` | 227 KiB | MTH | `docs/worldgen-v4-final.md` | `ea1633a` 2026-12-16 |
| `docs/images/worldgen-v4-vr/scenes/aa_silhouette_off/errors.txt` | 65 B | MTH | `docs/worldgen-v4-final.md` | `ea1633a` 2026-12-16 |
| `docs/images/worldgen-v4-vr/scenes/aa_silhouette_off/expected.png` | 363 KiB | MTH | `docs/worldgen-v4-final.md` | `ea1633a` 2026-12-16 |
| `docs/images/worldgen-v4-vr/scenes/aa_silhouette_off/metrics.txt` | 155 B | MTH | `docs/worldgen-v4-final.md` | `ea1633a` 2026-12-16 |
| `docs/images/worldgen-v4-vr/scenes/auto_exposure_cave/actual.png` | 142 KiB | MTH | `docs/worldgen-v4-final.md` | `ea1633a` 2026-12-16 |
| `docs/images/worldgen-v4-vr/scenes/auto_exposure_cave/diff.png` | 286 KiB | MTH | `docs/worldgen-v4-final.md` | `ea1633a` 2026-12-16 |
| `docs/images/worldgen-v4-vr/scenes/auto_exposure_cave/errors.txt` | 65 B | MTH | `docs/worldgen-v4-final.md` | `ea1633a` 2026-12-16 |
| `docs/images/worldgen-v4-vr/scenes/auto_exposure_cave/expected.png` | 226 KiB | MTH | `docs/worldgen-v4-final.md` | `ea1633a` 2026-12-16 |
| `docs/images/worldgen-v4-vr/scenes/auto_exposure_cave/metrics.txt` | 156 B | MTH | `docs/worldgen-v4-final.md` | `ea1633a` 2026-12-16 |
| `docs/images/worldgen-v4-vr/scenes/auto_exposure_noon/actual.png` | 408 KiB | MTH | `docs/worldgen-v4-final.md` | `ea1633a` 2026-12-16 |
| `docs/images/worldgen-v4-vr/scenes/auto_exposure_noon/diff.png` | 222 KiB | MTH | `docs/worldgen-v4-final.md` | `ea1633a` 2026-12-16 |
| `docs/images/worldgen-v4-vr/scenes/auto_exposure_noon/errors.txt` | 65 B | MTH | `docs/worldgen-v4-final.md` | `ea1633a` 2026-12-16 |
| `docs/images/worldgen-v4-vr/scenes/auto_exposure_noon/expected.png` | 512 KiB | MTH | `docs/worldgen-v4-final.md` | `ea1633a` 2026-12-16 |
| `docs/images/worldgen-v4-vr/scenes/auto_exposure_noon/metrics.txt` | 155 B | MTH | `docs/worldgen-v4-final.md` | `ea1633a` 2026-12-16 |
| `docs/images/worldgen-v4-vr/scenes/cascade_transition/actual.png` | 340 KiB | MTH | `docs/worldgen-v4-final.md` | `ea1633a` 2026-12-16 |
| `docs/images/worldgen-v4-vr/scenes/cascade_transition/diff.png` | 229 KiB | MTH | `docs/worldgen-v4-final.md` | `ea1633a` 2026-12-16 |
| `docs/images/worldgen-v4-vr/scenes/cascade_transition/errors.txt` | 65 B | MTH | `docs/worldgen-v4-final.md` | `ea1633a` 2026-12-16 |
| `docs/images/worldgen-v4-vr/scenes/cascade_transition/expected.png` | 437 KiB | MTH | `docs/worldgen-v4-final.md` | `ea1633a` 2026-12-16 |
| `docs/images/worldgen-v4-vr/scenes/cascade_transition/metrics.txt` | 154 B | MTH | `docs/worldgen-v4-final.md` | `ea1633a` 2026-12-16 |
| `docs/images/worldgen-v4-vr/scenes/cave_basin/actual.png` | 387 KiB | MTH | `docs/worldgen-v4-final.md` | `ea1633a` 2026-12-16 |
| `docs/images/worldgen-v4-vr/scenes/cave_basin/diff.png` | 180 KiB | MTH | `docs/worldgen-v4-final.md` | `ea1633a` 2026-12-16 |
| `docs/images/worldgen-v4-vr/scenes/cave_basin/errors.txt` | 65 B | MTH | `docs/worldgen-v4-final.md` | `ea1633a` 2026-12-16 |
| `docs/images/worldgen-v4-vr/scenes/cave_basin/expected.png` | 306 KiB | MTH | `docs/worldgen-v4-final.md` | `ea1633a` 2026-12-16 |
| `docs/images/worldgen-v4-vr/scenes/cave_basin/metrics.txt` | 148 B | MTH | `docs/worldgen-v4-final.md` | `ea1633a` 2026-12-16 |
| `docs/images/worldgen-v4-vr/scenes/cave_emissive/actual.png` | 324 KiB | MTH | `docs/worldgen-v4-final.md` | `ea1633a` 2026-12-16 |
| `docs/images/worldgen-v4-vr/scenes/cave_emissive/diff.png` | 312 KiB | MTH | `docs/worldgen-v4-final.md` | `ea1633a` 2026-12-16 |
| `docs/images/worldgen-v4-vr/scenes/cave_emissive/errors.txt` | 65 B | MTH | `docs/worldgen-v4-final.md` | `ea1633a` 2026-12-16 |
| `docs/images/worldgen-v4-vr/scenes/cave_emissive/expected.png` | 258 KiB | MTH | `docs/worldgen-v4-final.md` | `ea1633a` 2026-12-16 |
| `docs/images/worldgen-v4-vr/scenes/cave_emissive/metrics.txt` | 156 B | MTH | `docs/worldgen-v4-final.md` | `ea1633a` 2026-12-16 |
| `docs/images/worldgen-v4-vr/scenes/deep_cave_lake/actual.png` | 341 KiB | MTH | `docs/worldgen-v4-final.md` | `ea1633a` 2026-12-16 |
| `docs/images/worldgen-v4-vr/scenes/deep_cave_lake/diff.png` | 341 KiB | MTH | `docs/worldgen-v4-final.md` | `ea1633a` 2026-12-16 |
| `docs/images/worldgen-v4-vr/scenes/deep_cave_lake/errors.txt` | 65 B | MTH | `docs/worldgen-v4-final.md` | `ea1633a` 2026-12-16 |
| `docs/images/worldgen-v4-vr/scenes/deep_cave_lake/expected.png` | 324 KiB | MTH | `docs/worldgen-v4-final.md` | `ea1633a` 2026-12-16 |
| `docs/images/worldgen-v4-vr/scenes/deep_cave_lake/metrics.txt` | 156 B | MTH | `docs/worldgen-v4-final.md` | `ea1633a` 2026-12-16 |
| `docs/images/worldgen-v4-vr/scenes/fog_dry_sunset/actual.png` | 357 KiB | MTH | `docs/worldgen-v4-final.md` | `ea1633a` 2026-12-16 |
| `docs/images/worldgen-v4-vr/scenes/fog_dry_sunset/diff.png` | 39 KiB | MTH | `docs/worldgen-v4-final.md` | `ea1633a` 2026-12-16 |
| `docs/images/worldgen-v4-vr/scenes/fog_dry_sunset/errors.txt` | 65 B | MTH | `docs/worldgen-v4-final.md` | `ea1633a` 2026-12-16 |
| `docs/images/worldgen-v4-vr/scenes/fog_dry_sunset/expected.png` | 372 KiB | MTH | `docs/worldgen-v4-final.md` | `ea1633a` 2026-12-16 |
| `docs/images/worldgen-v4-vr/scenes/fog_dry_sunset/metrics.txt` | 155 B | MTH | `docs/worldgen-v4-final.md` | `ea1633a` 2026-12-16 |
| `docs/images/worldgen-v4-vr/scenes/fog_frost_dawn/actual.png` | 398 KiB | MTH | `docs/worldgen-v4-final.md` | `ea1633a` 2026-12-16 |
| `docs/images/worldgen-v4-vr/scenes/fog_frost_dawn/diff.png` | 200 KiB | MTH | `docs/worldgen-v4-final.md` | `ea1633a` 2026-12-16 |
| `docs/images/worldgen-v4-vr/scenes/fog_frost_dawn/errors.txt` | 65 B | MTH | `docs/worldgen-v4-final.md` | `ea1633a` 2026-12-16 |
| `docs/images/worldgen-v4-vr/scenes/fog_frost_dawn/expected.png` | 396 KiB | MTH | `docs/worldgen-v4-final.md` | `ea1633a` 2026-12-16 |
| `docs/images/worldgen-v4-vr/scenes/fog_frost_dawn/metrics.txt` | 155 B | MTH | `docs/worldgen-v4-final.md` | `ea1633a` 2026-12-16 |
| `docs/images/worldgen-v4-vr/scenes/item_entities/actual.png` | 296 KiB | MTH | `docs/worldgen-v4-final.md` | `ea1633a` 2026-12-16 |
| `docs/images/worldgen-v4-vr/scenes/item_entities/diff.png` | 201 KiB | MTH | `docs/worldgen-v4-final.md` | `ea1633a` 2026-12-16 |
| `docs/images/worldgen-v4-vr/scenes/item_entities/errors.txt` | 65 B | MTH | `docs/worldgen-v4-final.md` | `ea1633a` 2026-12-16 |
| `docs/images/worldgen-v4-vr/scenes/item_entities/expected.png` | 224 KiB | MTH | `docs/worldgen-v4-final.md` | `ea1633a` 2026-12-16 |
| `docs/images/worldgen-v4-vr/scenes/item_entities/metrics.txt` | 155 B | MTH | `docs/worldgen-v4-final.md` | `ea1633a` 2026-12-16 |
| `docs/images/worldgen-v4-vr/scenes/item_max_population/actual.png` | 477 KiB | MTH | `docs/worldgen-v4-final.md` | `ea1633a` 2026-12-16 |
| `docs/images/worldgen-v4-vr/scenes/item_max_population/diff.png` | 354 KiB | MTH | `docs/worldgen-v4-final.md` | `ea1633a` 2026-12-16 |
| `docs/images/worldgen-v4-vr/scenes/item_max_population/errors.txt` | 65 B | MTH | `docs/worldgen-v4-final.md` | `ea1633a` 2026-12-16 |
| `docs/images/worldgen-v4-vr/scenes/item_max_population/expected.png` | 442 KiB | MTH | `docs/worldgen-v4-final.md` | `ea1633a` 2026-12-16 |
| `docs/images/worldgen-v4-vr/scenes/item_max_population/metrics.txt` | 154 B | MTH | `docs/worldgen-v4-final.md` | `ea1633a` 2026-12-16 |
| `docs/images/worldgen-v4-vr/scenes/item_population/actual.png` | 430 KiB | MTH | `docs/worldgen-v4-final.md` | `ea1633a` 2026-12-16 |
| `docs/images/worldgen-v4-vr/scenes/item_population/diff.png` | 313 KiB | MTH | `docs/worldgen-v4-final.md` | `ea1633a` 2026-12-16 |
| `docs/images/worldgen-v4-vr/scenes/item_population/errors.txt` | 65 B | MTH | `docs/worldgen-v4-final.md` | `ea1633a` 2026-12-16 |
| `docs/images/worldgen-v4-vr/scenes/item_population/expected.png` | 389 KiB | MTH | `docs/worldgen-v4-final.md` | `ea1633a` 2026-12-16 |
| `docs/images/worldgen-v4-vr/scenes/item_population/metrics.txt` | 155 B | MTH | `docs/worldgen-v4-final.md` | `ea1633a` 2026-12-16 |
| `docs/images/worldgen-v4-vr/scenes/midnight/actual.png` | 131 KiB | MTH | `docs/worldgen-v4-final.md` | `ea1633a` 2026-12-16 |
| `docs/images/worldgen-v4-vr/scenes/midnight/diff.png` | 194 KiB | MTH | `docs/worldgen-v4-final.md` | `ea1633a` 2026-12-16 |
| `docs/images/worldgen-v4-vr/scenes/midnight/errors.txt` | 65 B | MTH | `docs/worldgen-v4-final.md` | `ea1633a` 2026-12-16 |
| `docs/images/worldgen-v4-vr/scenes/midnight/expected.png` | 194 KiB | MTH | `docs/worldgen-v4-final.md` | `ea1633a` 2026-12-16 |
| `docs/images/worldgen-v4-vr/scenes/midnight/metrics.txt` | 156 B | MTH | `docs/worldgen-v4-final.md` | `ea1633a` 2026-12-16 |
| `docs/images/worldgen-v4-vr/scenes/mob_lighting/actual.png` | 515 KiB | MTH | `docs/worldgen-v4-final.md` | `ea1633a` 2026-12-16 |
| `docs/images/worldgen-v4-vr/scenes/mob_lighting/diff.png` | 250 KiB | MTH | `docs/worldgen-v4-final.md` | `ea1633a` 2026-12-16 |
| `docs/images/worldgen-v4-vr/scenes/mob_lighting/errors.txt` | 65 B | MTH | `docs/worldgen-v4-final.md` | `ea1633a` 2026-12-16 |
| `docs/images/worldgen-v4-vr/scenes/mob_lighting/expected.png` | 455 KiB | MTH | `docs/worldgen-v4-final.md` | `ea1633a` 2026-12-16 |
| `docs/images/worldgen-v4-vr/scenes/mob_lighting/metrics.txt` | 155 B | MTH | `docs/worldgen-v4-final.md` | `ea1633a` 2026-12-16 |
| `docs/images/worldgen-v4-vr/scenes/noon_terrain/actual.png` | 408 KiB | MTH | `docs/worldgen-v4-final.md` | `ea1633a` 2026-12-16 |
| `docs/images/worldgen-v4-vr/scenes/noon_terrain/diff.png` | 221 KiB | MTH | `docs/worldgen-v4-final.md` | `ea1633a` 2026-12-16 |
| `docs/images/worldgen-v4-vr/scenes/noon_terrain/errors.txt` | 65 B | MTH | `docs/worldgen-v4-final.md` | `ea1633a` 2026-12-16 |
| `docs/images/worldgen-v4-vr/scenes/noon_terrain/expected.png` | 512 KiB | MTH | `docs/worldgen-v4-final.md` | `ea1633a` 2026-12-16 |
| `docs/images/worldgen-v4-vr/scenes/noon_terrain/metrics.txt` | 155 B | MTH | `docs/worldgen-v4-final.md` | `ea1633a` 2026-12-16 |
| `docs/images/worldgen-v4-vr/scenes/river_confluence/actual.png` | 562 KiB | MTH | `docs/worldgen-v4-final.md` | `ea1633a` 2026-12-16 |
| `docs/images/worldgen-v4-vr/scenes/river_confluence/diff.png` | 232 KiB | MTH | `docs/worldgen-v4-final.md` | `ea1633a` 2026-12-16 |
| `docs/images/worldgen-v4-vr/scenes/river_confluence/errors.txt` | 65 B | MTH | `docs/worldgen-v4-final.md` | `ea1633a` 2026-12-16 |
| `docs/images/worldgen-v4-vr/scenes/river_confluence/expected.png` | 485 KiB | MTH | `docs/worldgen-v4-final.md` | `ea1633a` 2026-12-16 |
| `docs/images/worldgen-v4-vr/scenes/river_confluence/metrics.txt` | 155 B | MTH | `docs/worldgen-v4-final.md` | `ea1633a` 2026-12-16 |
| `docs/images/worldgen-v4-vr/scenes/river_lake/actual.png` | 507 KiB | MTH | `docs/worldgen-v4-final.md` | `ea1633a` 2026-12-16 |
| `docs/images/worldgen-v4-vr/scenes/river_lake/diff.png` | 296 KiB | MTH | `docs/worldgen-v4-final.md` | `ea1633a` 2026-12-16 |
| `docs/images/worldgen-v4-vr/scenes/river_lake/errors.txt` | 65 B | MTH | `docs/worldgen-v4-final.md` | `ea1633a` 2026-12-16 |
| `docs/images/worldgen-v4-vr/scenes/river_lake/expected.png` | 557 KiB | MTH | `docs/worldgen-v4-final.md` | `ea1633a` 2026-12-16 |
| `docs/images/worldgen-v4-vr/scenes/river_lake/metrics.txt` | 155 B | MTH | `docs/worldgen-v4-final.md` | `ea1633a` 2026-12-16 |
| `docs/images/worldgen-v4-vr/scenes/river_mouth/actual.png` | 443 KiB | MTH | `docs/worldgen-v4-final.md` | `ea1633a` 2026-12-16 |
| `docs/images/worldgen-v4-vr/scenes/river_mouth/diff.png` | 202 KiB | MTH | `docs/worldgen-v4-final.md` | `ea1633a` 2026-12-16 |
| `docs/images/worldgen-v4-vr/scenes/river_mouth/errors.txt` | 65 B | MTH | `docs/worldgen-v4-final.md` | `ea1633a` 2026-12-16 |
| `docs/images/worldgen-v4-vr/scenes/river_mouth/expected.png` | 439 KiB | MTH | `docs/worldgen-v4-final.md` | `ea1633a` 2026-12-16 |
| `docs/images/worldgen-v4-vr/scenes/river_mouth/metrics.txt` | 155 B | MTH | `docs/worldgen-v4-final.md` | `ea1633a` 2026-12-16 |
| `docs/images/worldgen-v4-vr/scenes/river_steps/actual.png` | 479 KiB | MTH | `docs/worldgen-v4-final.md` | `ea1633a` 2026-12-16 |
| `docs/images/worldgen-v4-vr/scenes/river_steps/diff.png` | 204 KiB | MTH | `docs/worldgen-v4-final.md` | `ea1633a` 2026-12-16 |
| `docs/images/worldgen-v4-vr/scenes/river_steps/errors.txt` | 65 B | MTH | `docs/worldgen-v4-final.md` | `ea1633a` 2026-12-16 |
| `docs/images/worldgen-v4-vr/scenes/river_steps/expected.png` | 542 KiB | MTH | `docs/worldgen-v4-final.md` | `ea1633a` 2026-12-16 |
| `docs/images/worldgen-v4-vr/scenes/river_steps/metrics.txt` | 155 B | MTH | `docs/worldgen-v4-final.md` | `ea1633a` 2026-12-16 |
| `docs/images/worldgen-v4-vr/scenes/sunset/actual.png` | 288 KiB | MTH | `docs/worldgen-v4-final.md` | `ea1633a` 2026-12-16 |
| `docs/images/worldgen-v4-vr/scenes/sunset/diff.png` | 271 KiB | MTH | `docs/worldgen-v4-final.md` | `ea1633a` 2026-12-16 |
| `docs/images/worldgen-v4-vr/scenes/sunset/errors.txt` | 65 B | MTH | `docs/worldgen-v4-final.md` | `ea1633a` 2026-12-16 |
| `docs/images/worldgen-v4-vr/scenes/sunset/expected.png` | 417 KiB | MTH | `docs/worldgen-v4-final.md` | `ea1633a` 2026-12-16 |
| `docs/images/worldgen-v4-vr/scenes/sunset/metrics.txt` | 154 B | MTH | `docs/worldgen-v4-final.md` | `ea1633a` 2026-12-16 |
| `docs/images/worldgen-v4-vr/scenes/underwater/actual.png` | 208 KiB | MTH | `docs/worldgen-v4-final.md` | `ea1633a` 2026-12-16 |
| `docs/images/worldgen-v4-vr/scenes/underwater/diff.png` | 195 KiB | MTH | `docs/worldgen-v4-final.md` | `ea1633a` 2026-12-16 |
| `docs/images/worldgen-v4-vr/scenes/underwater/errors.txt` | 65 B | MTH | `docs/worldgen-v4-final.md` | `ea1633a` 2026-12-16 |
| `docs/images/worldgen-v4-vr/scenes/underwater/expected.png` | 339 KiB | MTH | `docs/worldgen-v4-final.md` | `ea1633a` 2026-12-16 |
| `docs/images/worldgen-v4-vr/scenes/underwater/metrics.txt` | 154 B | MTH | `docs/worldgen-v4-final.md` | `ea1633a` 2026-12-16 |
| `docs/images/worldgen-v4-vr/scenes/underwater_deep/actual.png` | 303 KiB | MTH | `docs/worldgen-v4-final.md` | `ea1633a` 2026-12-16 |
| `docs/images/worldgen-v4-vr/scenes/underwater_deep/diff.png` | 307 KiB | MTH | `docs/worldgen-v4-final.md` | `ea1633a` 2026-12-16 |
| `docs/images/worldgen-v4-vr/scenes/underwater_deep/errors.txt` | 65 B | MTH | `docs/worldgen-v4-final.md` | `ea1633a` 2026-12-16 |
| `docs/images/worldgen-v4-vr/scenes/underwater_deep/expected.png` | 446 KiB | MTH | `docs/worldgen-v4-final.md` | `ea1633a` 2026-12-16 |
| `docs/images/worldgen-v4-vr/scenes/underwater_deep/metrics.txt` | 155 B | MTH | `docs/worldgen-v4-final.md` | `ea1633a` 2026-12-16 |
| `docs/images/worldgen-v4-vr/scenes/water_cave_lava/actual.png` | 359 KiB | MTH | `docs/worldgen-v4-final.md` | `ea1633a` 2026-12-16 |
| `docs/images/worldgen-v4-vr/scenes/water_cave_lava/diff.png` | 309 KiB | MTH | `docs/worldgen-v4-final.md` | `ea1633a` 2026-12-16 |
| `docs/images/worldgen-v4-vr/scenes/water_cave_lava/errors.txt` | 65 B | MTH | `docs/worldgen-v4-final.md` | `ea1633a` 2026-12-16 |
| `docs/images/worldgen-v4-vr/scenes/water_cave_lava/expected.png` | 234 KiB | MTH | `docs/worldgen-v4-final.md` | `ea1633a` 2026-12-16 |
| `docs/images/worldgen-v4-vr/scenes/water_cave_lava/metrics.txt` | 156 B | MTH | `docs/worldgen-v4-final.md` | `ea1633a` 2026-12-16 |
| `docs/images/worldgen-v4-vr/scenes/water_cave_pool/actual.png` | 285 KiB | MTH | `docs/worldgen-v4-final.md` | `ea1633a` 2026-12-16 |
| `docs/images/worldgen-v4-vr/scenes/water_cave_pool/diff.png` | 323 KiB | MTH | `docs/worldgen-v4-final.md` | `ea1633a` 2026-12-16 |
| `docs/images/worldgen-v4-vr/scenes/water_cave_pool/errors.txt` | 65 B | MTH | `docs/worldgen-v4-final.md` | `ea1633a` 2026-12-16 |
| `docs/images/worldgen-v4-vr/scenes/water_cave_pool/expected.png` | 180 KiB | MTH | `docs/worldgen-v4-final.md` | `ea1633a` 2026-12-16 |
| `docs/images/worldgen-v4-vr/scenes/water_cave_pool/metrics.txt` | 156 B | MTH | `docs/worldgen-v4-final.md` | `ea1633a` 2026-12-16 |
| `docs/images/worldgen-v4-vr/scenes/water_deep_horizon/actual.png` | 303 KiB | MTH | `docs/worldgen-v4-final.md` | `ea1633a` 2026-12-16 |
| `docs/images/worldgen-v4-vr/scenes/water_deep_horizon/diff.png` | 197 KiB | MTH | `docs/worldgen-v4-final.md` | `ea1633a` 2026-12-16 |
| `docs/images/worldgen-v4-vr/scenes/water_deep_horizon/errors.txt` | 65 B | MTH | `docs/worldgen-v4-final.md` | `ea1633a` 2026-12-16 |
| `docs/images/worldgen-v4-vr/scenes/water_deep_horizon/expected.png` | 371 KiB | MTH | `docs/worldgen-v4-final.md` | `ea1633a` 2026-12-16 |
| `docs/images/worldgen-v4-vr/scenes/water_deep_horizon/metrics.txt` | 156 B | MTH | `docs/worldgen-v4-final.md` | `ea1633a` 2026-12-16 |
| `docs/images/worldgen-v4-vr/scenes/water_flight/actual.png` | 122 KiB | MTH | `docs/worldgen-v4-final.md` | `ea1633a` 2026-12-16 |
| `docs/images/worldgen-v4-vr/scenes/water_flight/diff.png` | 157 KiB | MTH | `docs/worldgen-v4-final.md` | `ea1633a` 2026-12-16 |
| `docs/images/worldgen-v4-vr/scenes/water_flight/errors.txt` | 65 B | MTH | `docs/worldgen-v4-final.md` | `ea1633a` 2026-12-16 |
| `docs/images/worldgen-v4-vr/scenes/water_flight/expected.png` | 159 KiB | MTH | `docs/worldgen-v4-final.md` | `ea1633a` 2026-12-16 |
| `docs/images/worldgen-v4-vr/scenes/water_flight/metrics.txt` | 156 B | MTH | `docs/worldgen-v4-final.md` | `ea1633a` 2026-12-16 |
| `docs/images/worldgen-v4-vr/scenes/water_shallow_grazing/actual.png` | 368 KiB | MTH | `docs/worldgen-v4-final.md` | `ea1633a` 2026-12-16 |
| `docs/images/worldgen-v4-vr/scenes/water_shallow_grazing/diff.png` | 235 KiB | MTH | `docs/worldgen-v4-final.md` | `ea1633a` 2026-12-16 |
| `docs/images/worldgen-v4-vr/scenes/water_shallow_grazing/errors.txt` | 65 B | MTH | `docs/worldgen-v4-final.md` | `ea1633a` 2026-12-16 |
| `docs/images/worldgen-v4-vr/scenes/water_shallow_grazing/expected.png` | 388 KiB | MTH | `docs/worldgen-v4-final.md` | `ea1633a` 2026-12-16 |
| `docs/images/worldgen-v4-vr/scenes/water_shallow_grazing/metrics.txt` | 155 B | MTH | `docs/worldgen-v4-final.md` | `ea1633a` 2026-12-16 |
| `docs/images/worldgen-v4-vr/scenes/water_shore/actual.png` | 504 KiB | MTH | `docs/worldgen-v4-final.md` | `ea1633a` 2026-12-16 |
| `docs/images/worldgen-v4-vr/scenes/water_shore/diff.png` | 219 KiB | MTH | `docs/worldgen-v4-final.md` | `ea1633a` 2026-12-16 |
| `docs/images/worldgen-v4-vr/scenes/water_shore/errors.txt` | 65 B | MTH | `docs/worldgen-v4-final.md` | `ea1633a` 2026-12-16 |
| `docs/images/worldgen-v4-vr/scenes/water_shore/expected.png` | 454 KiB | MTH | `docs/worldgen-v4-final.md` | `ea1633a` 2026-12-16 |
| `docs/images/worldgen-v4-vr/scenes/water_shore/metrics.txt` | 155 B | MTH | `docs/worldgen-v4-final.md` | `ea1633a` 2026-12-16 |
| `docs/images/worldgen-v4-vr/sheets/sheet2.png` | 1.8 MiB | — | `docs/worldgen-v4-final.md` | `ea1633a` 2026-12-16 |
| `docs/images/worldgen-v4-vr/sheets/sheet3.png` | 2.1 MiB | — | `docs/worldgen-v4-final.md` | `ea1633a` 2026-12-16 |
| `docs/images/worldgen-v4-vr/sheets/sheet4.png` | 1.5 MiB | MDH | `docs/worldgen-v4-final.md` | `ea1633a` 2026-12-16 |

</details>

## Appendix C — Methodology and reproducibility

1. **Inventory**: recursive walk of `docs/images/` (562 files, all types:
   334 png, 98 webp, 62 txt, 37 jpg, 16 json, 6 csv, 5 mp4, 2 py, 1 md, 1 html).
2. **Reference index**: read of the repo's 824 text files (extensions
   `.md .csv .html .json .txt .py .cpp .hpp .yml .yaml .cmake .sh .ps1 .bat
   .toml .xml .ini .cfg .obj .mtl`; exclusions: `build/`, `build-cpu/`, `.git/`,
   `out/`, `benchmark-results/`, `__pycache__/`, `node_modules/`, and this
   report itself).
3. **Reference classes** (strongest first):
   - **direct link**: markdown/HTML link target resolved to the file (exact
     path, case-sensitive — 0 case mismatch detected);
   - **path mention**: path suffix of ≥ 2 components present in a text,
     unambiguous (a single inventory file carries that suffix);
   - **gallery-level**: `images/<directory>` pattern present in a document
     external to `docs/images/` (word boundary: `images/game-ui` does not match
     `images/game-ui-hud`);
   - **weak**: bare basename (ambiguous when shared), or references internal
     to `docs/images/` only — 0 file in that case.
4. **Git history**: (a) `git log --name-only -- docs/images` in a single pass
   for each file's first/last commit; (b) pickaxe `git log -S<key>` per
   basename/stem/scene name over `docs/**`, `tests/**`, `benchmarks/**`,
   `src/**` for historical direct references, with `git grep -l` at the most
   recent commit (or its parent when that commit is a removal).
5. **Broken links**: see §4.

**Known limits**:
- references by **range notation** (`sheet1.png … sheet4.png`), **pattern**
  (`scenes/<scene>/metrics.txt`) or collective nouns ("4 sheets", "45 tiles")
  are not detected by the automatic scan — hence the manual review in §2.3;
- **prose allusions** without a file name (e.g. "matched gallery comparison")
  are not detected;
- manifests listing views **without extension** (`s1337_glacier_torrent`) were
  covered by a stem search in addition to the basename.

The scan scripts live in `out/` (session scratch, gitignored):
`audit_images_stage1c.py` (classification), `audit_images_stage2.py` (broken
links + batched history), `audit_images_stage2c.py` (pickaxe),
`audit_images_stage3a.py` (signals), `gen_report.py` (this report).

