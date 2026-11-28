# Slate interaction feedback

Phase E of Epic #325 adds a short, fixed-position cue to native menu buttons.
The earlier operational screen states supply the same focus, selection,
status and action semantics. [Issue #330](https://github.com/gkehren/ft_vox/issues/330)

## Interaction choices

| State | Presentation and rationale |
| --- | --- |
| Hover | A rail inside the button padding is visible on entry at 80% ink opacity. It reaches full ink over 100 ms using quadratic ease-out. The existing surface tint changes immediately. |
| Press and drag | The pressed surface and full-strength rail are immediate while the captured pointer is inside the originating button. Dragging outside clears both. Other buttons wait for release before showing hover, so the player can see where a click would take effect. |
| Keyboard focus and selection | The outline and selected marker update immediately to identify the current keyboard action or item. |
| Tooltips and menus | Existing visibility and placement rules remain immediate. Dialog ownership, safe focus, and click targets take effect as soon as the stack changes. |
| Notifications and authoritative values | Text, severity, confirmed inventory and server results update on receipt. Toasts retain their existing lifetime and disappear immediately. |
| Instant mode | Start with `FT_VOX_UI_MOTION=0` to use the final rail color immediately and hold the existing indeterminate loading marker at the midpoint of its sweep. Progress and status text still update on receipt. The switch is read at initialization and is process-local. |

Every cue uses the existing button ink, scale and spacing tokens. Contrast tests
composite the ink against all five baseline button variants at entry,
intermediate and final opacity. The cue maintains at least 3:1 and the text
and focus outline keep their existing colors. The hover state stores one
target and elapsed time, resets when the target or its visible geometry changes
and leaves no trail. Screen replacement, modal transitions, focus loss, resize,
resource reload and multiplayer session changes invalidate the state.

## Matched native captures

Both columns use native Vulkan frames at 960×540 and 200% scale. The crops show
the same two controls throughout. The last row shows a held pointer over
Multiplayer, after pressing Local worlds. Releasing there dispatches no action.

![Matched pre-change and current frames for rest, hover entry, intermediate and settled hover, press and drag-away](images/game-ui-feedback/compact-comparison.webp)

Full compact frames show the default cue 45 ms after entry and Instant mode
on the first hovered frame. [Default hover](images/game-ui-feedback/compact-hover.webp)
[Instant hover](images/game-ui-feedback/compact-instant.webp)

The capture-only baseline is commit `b368bb6` on top of Phase D. Build
`test_engine_reload` at that commit and use the same executable option at
the Phase E tip. Run from the game output directory and give each run a fresh
output folder. The proof steps the presentation clock for the captured sequence
and writes six PNGs. Set the mode before launching the corresponding run.

```text
test_engine_reload --game-ui-feedback <output-directory>
```

## Executed validation

- Windows Release graphics-off suite passed all 55 tests. Focused Debian
  WSL2 ASan/UBSan passed all five UI and multiplayer tests, and ThreadSanitizer
  passed both focused interaction and component tests with ASLR disabled for
  the TSan process.
- Windows SDL3/Vulkan feedback proof passed 31 default and 32 Instant checks.
  It exercises immediate activation, drag and stale release, focus loss,
  modal ownership, screen and session transitions, resource reload and resize.
  Native draw-list geometry covers 960×540, 1920×1080 and 2520×1080, each at
  100%, 150% and 200%. The cue adds one quad within the existing batches.
- Windows native session menu, Showcase/IME, design-system, Inventory, HUD,
  Settings and Settings restart proofs passed. InputRouting and the real
  two-client hosted multiplayer menu proof passed. Vulkan validation reported
  the known RTSS swapchain/image-view messages (01778 and 02275). The new
  feedback proof detected no additional application validation errors.

Native checks ran on Windows with an RTX 4070 Ti. Linux and macOS native
graphics, a manual platform IME/accessibility pass, and the full sanitizer
suites were outside this validation run. GitHub Actions results are outside
this local record.

## Performance

The Windows Release `--game-ui-performance` run used the RTX 4070 Ti with
driver 621.24 and 600 frames per sample at 1920×1080, with VSync and validation off. The
HUD row gives the highest p95 across the quiet HUD samples. All values in
the time columns are milliseconds. [#322 baseline](game-ui-closure.md#release-timing-on-the-rtx-4070-ti)

| Path | #322 CPU / GPU p95 | Phase E CPU / GPU p95 | Peak draws / vertices / drops | CPU / GPU / draw budget |
| --- | ---: | ---: | ---: | ---: |
| HUD | 0.0130 / 0.0041 | 0.0119 / 0.0041 | 1 / 618 / 0 | 0.25 / 0.20 / 8 |
| Inventory | 0.0234 / 0.0236 | 0.0213 / 0.0236 | 1 / 2,172 / 0 | 0.50 / 0.35 / 32 |

Menu feedback reuses the existing frame clock, draw-list storage and render
pass. It uses one fixed-size state record and the native proof confirms that
the extra quad adds zero batches. Dedicated menu GPU timing was outside this
run.
