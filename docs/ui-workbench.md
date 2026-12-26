# Player menus and developer workbench

The player and the developer are doing different jobs. Esc should answer “how do I get back, what are my controls, and will this world survive quitting?” F8 should answer “what looks wrong and where do I investigate?” This is an iteration on the native Slate UI and existing ImGui workspace, not a third interface or a replacement for either one.

## Audit and decisions

| Journey inspected | Finding or decision |
| --- | --- |
| First launch → Local worlds → create / open | A first-time player faced an unavailable Open action above Create. Now an **empty, successfully enumerated** catalog starts with one full-width Create world button. Loading, failed scans and populated catalogs keep distinct behavior; a failed scan is never described as an empty disk. The launch header has a small stepped ridgeline drawn with native primitives, without a new asset or interactive target. |
| Pause → settings / help → resume | The real bindings already lived in Settings, but the game menu prominently listed UI demos. Put **Controls** alongside Settings; it opens the existing reference and returns to the initiating control. HUD visibility sits with player tools, not under component samples. Keep widget and design galleries reachable and preserve existing keyboard bindings. |
| Quit or leave a world | Exit from an unsaved temporary local session now names what will be discarded, with **Cancel** focused. Exit from the launch screen does not invent an open world. Saved worlds, remote connections and hosted-server shutdown retain their specific messages and underlying commands. |
| HUD, inventory, crafting, multiplayer and Settings | Existing HUD hierarchy, atlas slot icons, focus/drag ownership, controls reference and read-only server views already solve distinct tasks. Keep them instead of inventing new inventory art, hiding established commands or adding permanent gameplay overlays. No changes to authoritative state, network messages, save formats or player shortcuts. |
| Dev Overview → identify warning → inspect domain | Warnings previously followed all the graphs, explanations required hover and a shortcut legend was not actionable. Put sustained warnings and their explanations first; Performance / Streaming / Memory open and focus the existing tile. Goal: no false all-clear when a data source is off (note: disabled-source reporting in `DebugOverview.cpp` is tracked for strict alignment). Presentation FPS, paced simulation delta and sampled CPU/GPU timings remain explicitly different readings. |
| Dev Performance → find costly scope | Previously a long alphabetical table required manual browsing/sorting. Default new layouts to average time descending; retain manual sorting and stored table preferences. The filter is a literal, case-insensitive substring over the existing bounded rows. Filtering never removes a sample or changes which underlying scope was selected. |
| Dev Render, Render Debug, chunk inspector, world/network/admin and benchmark | Keep specialist panels and established shortcuts. No new polling, traversal of chunks, profiler scope collection, GPU timestamps or render-path changes. The filter is evaluated only while its table is visible; closed-panel sampling rules are unchanged. |

## Comparing the changes

The comparison uses identical synthetic UI states, the normal font and the actual native/Vulkan and ImGui rendering paths. It is not a GPU benchmark. Existing physical-GPU references were not overwritten. Use a disposable profile for the routes below.

| Before / after evidence | What to compare |
| --- | --- |
| [Player menus](images/ui-workbench/player-menus.webp) | Placement of Create world, Pause action groups and the temporary-world consequence. |
| [Pause at 200%](images/ui-workbench/pause-200.webp) | At the same 960×540 extent, all actions fit without a clipped button. |
| [Developer Overview](images/ui-workbench/developer-overview.webp) | Same injected mesh backlog and disabled CPU/telemetry: warning and explanation now appear above the fold. |
| [Launch mark](images/ui-workbench/launch.webp) | A small noninteractive ridgeline; it stays clear of the title. |

**Evidence provenance.** Linux Release, SDL offscreen and llvmpipe Vulkan. Six pairs of 960×540 render-target readbacks were taken from the production draw paths with identical fictitious inputs; the linked images crop those readbacks for comparison. The control client included the optional High Trail worktree but its mode was off, and the menu, widget renderer, fonts, theme and affected debug panels had no diff from main `89e6965`. The candidate run enabled Vulkan validation and reported zero errors. This is not a hardware frame-time comparison.

**Checks run.** Eight targeted suites passed: GameUiDrawList, GameUiInteraction, GameUiStyle, GameUiComponents, InputRouting, UiShell, DebugUiCore and MultiplayerUi. The native session proof completed **1,451 checks, zero Vulkan validation errors** in a fresh disposable save directory, including layout at 960×540, 1920×1080 and 2520×1080 at 100%, 150% and 200%. Running it uncovered a test-only mismatch: the navigation proof had forced an sRGB pipeline then resumed presenting to a UNORM surface. The fixture now uses the live attachment format without suppressing validation; explicit sRGB/UNORM color testing remains owned by the separate renderer proof. The full repo suite, hosted CI, real window-manager focus/DPI transitions, Windows/RTX rendering and a fresh-player usability session are not claimed.

### Maintainer walkthrough

1. Launch the native client, open Local worlds with no saves, create a world, then press Esc. Check that Resume is first and that the player actions precede the UI samples. Try the controls shortcut and press Esc: the same button should regain focus.
2. On temporary solo play, choose Exit to desktop, read the consequence and cancel. Repeat from the launch screen and a persistent world. Neither opening nor cancelling the dialog should save, quit or disconnect.
3. At 960×540 with 200% UI scale, navigate the Pause menu using Tab / Shift+Tab. Check focus, button labels and any overflow indicator. Repeat at desktop and ultrawide aspect ratios.
4. Open the developer Overview (F8). Inspect a warning and follow its detail link; a collapsed or previously open target should come to the front, not toggle shut. Turn CPU capture off and check the wording. In Performance (F7), type part of a scope name, including mixed case; sort or clear the filter and check that the graph remains attached to the same scope.
5. The native session integration entry point is `test_engine_reload --session-menu-proof <output-directory>`. The developer-state regression suite is `DebugUiCore`. The galleries, HUD/inventory and player/server separation from epics #298 and #325 remain intact.

The High Trail prototype (#453), GPU experiments (#452, #454–#458), graphics control semantics (#402/#433) and the phase-G water review (#459) are independent; this branch deliberately does not absorb them.
