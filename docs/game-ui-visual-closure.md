# Slate player UI closure

Phase F verifies the merged Slate direction across the live HUD, inventory,
navigation, operational screens and shared components. The verification
target is `eac20a6`, which includes the Phase E review corrections.
[Epic #325](https://github.com/gkehren/ft_vox/issues/325) ·
[Issue #331](https://github.com/gkehren/ft_vox/issues/331) ·
[Approved Slate direction](game-ui-visual-direction.md)

## Visual comparison

These full-size pairs come from the implementation phases and use the same
fixture checkpoints within each pair. Phase B captures compare the pre-Slate
components with Slate. Phases C and D compare each screen with its immediate
pre-polish state. Each phase report records its source revisions and any
capture differences such as live ping, focus, streaming or progress phase.

The graphite surfaces keep fixed controls legible over the changing scene.
Mint identifies the primary action and salmon identifies destructive
confirmation. Long identities get a wrapping summary so an action still
names its target when a row is truncated or scrolled. The HUD reserves
its strongest backing for short contextual text and keeps the scene visible.

| Checkpoint | Before | Slate | What to inspect |
| --- | --- | --- | --- |
| Daylight HUD, 1280×720 at 100% | [Before](images/game-ui-slate/hud-day-before.webp) | [Slate](images/game-ui-slate/hud-day-after.webp) | Reticle, selected slot and hotbar over bright terrain |
| Night HUD, same camera and scale | [Before](images/game-ui-slate/hud-night-before.webp) | [Slate](images/game-ui-slate/hud-night-after.webp) | Count and selection legibility against a dark backdrop |
| Inventory, 1920×1080 at 100% | [Before](images/game-ui-slate/inventory-16x9-before.webp) | [Slate](images/game-ui-slate/inventory-16x9-after.webp) | Grid hierarchy and tooltip beside the actual player inventory |
| Held stack, 2560×1080 at 100% | [Before](images/game-ui-slate/inventory-21x9-held-before.webp) | [Slate](images/game-ui-slate/inventory-21x9-held-after.webp) | Held stack, selected hotbar and unclipped 21:9 layout |
| Inventory after reload, 960×540 at 200% | [Before](images/game-ui-slate/inventory-compact-200-before.webp) | [Slate](images/game-ui-slate/inventory-compact-200-after.webp) | Focused item, explicit Drop target and icon scale |
| Crafting preview, 1280×720 at 100% | [Before](images/game-ui-slate/crafting-standard-before.webp) | [Slate](images/game-ui-slate/crafting-standard-after.webp) | Grouped inputs, distinct output and shared tooltip |
| Main menu, 960×540 at 100% | [Before](images/game-ui-navigation/launch-before.webp) | [Slate](images/game-ui-navigation/launch-after.webp) | Primary action and visible keyboard focus |
| Local worlds, long name, 960×540 at 100% | [Before](images/game-ui-navigation/worlds-long-name-before.webp) | [Slate](images/game-ui-navigation/worlds-long-name-after.webp) | Selected row, wrapped identity and explicit Open action |
| Create world, 960×540 at 100% | [Before](images/game-ui-navigation/create-world-before.webp) | [Slate](images/game-ui-navigation/create-world-after.webp) | Name and seed guidance with clear primary action |
| Solo Pause, 960×540 at 100% | [Before](images/game-ui-navigation/pause-before.webp) | [Slate](images/game-ui-navigation/pause-after.webp) | Resume priority and session actions |
| Loading and injected checkpoint failure, 960×540 at 100% | [Loading](images/game-ui-navigation/loading-before.webp) · [Error](images/game-ui-navigation/recoverable-error-before.webp) | [Loading](images/game-ui-navigation/loading-after.webp) · [Error](images/game-ui-navigation/recoverable-error-after.webp) | Progress, consequence and recoverable actions |
| Settings, 960×540 at 100% | [Before](images/game-ui-operational/settings-before.webp) | [Slate](images/game-ui-operational/settings-after.webp) | Display, Graphics and Input groups |
| Join, 1920×1080 at 150% | [Before](images/game-ui-operational/join-scale-150-before.webp) | [Slate](images/game-ui-operational/join-scale-150-after.webp) | Endpoint field and independent connection feedback |
| Guest and owner rosters | [Guest](images/game-ui-operational/guest-roster-before.webp) · [Owner](images/game-ui-operational/owner-roster-before.webp) | [Guest](images/game-ui-operational/guest-roster-after.webp) · [Owner](images/game-ui-operational/owner-roster-after.webp) | Guest read-only view, role/status labels and explicit owner target |
| Hosted kick confirmation | [Before](images/game-ui-operational/owner-kick-confirmation-before.webp) | [Slate](images/game-ui-operational/owner-kick-confirmation-after.webp) | Identifiable target, consequence and safe Cancel focus |

The HUD uses the seed-42 fixture spawn camera, Low graphics and day phases
0.35 and 0.0 at the same pose. Inventory uses the solo fixture and graphic settings
from Phase B. The session screens use the Low preset and seed 42 for the
solo world. The gallery uses fixture-supplied slot states and opens the
crafting preview directly at the requested layout. The multiplayer pair
uses a real dedicated child and separate owner and guest processes.
Fixture setup and capture commands are in the
[shared component proof](game-ui-slate-verification.md#reproduce),
[navigation proof](game-ui-navigation-verification.md#reproduce),
[operational proof](game-ui-operational-verification.md#reproduce) and
[interaction proof](game-ui-feedback-verification.md#matched-native-captures).

## Fresh native evidence

The contact sheets use Vulkan readbacks from the closure revision.
The paired originals above give inspection at native size. The fixtures
inject SDL inputs and selected fault states. The hosted roster and
checkpoint runs use real client/server traffic and isolated saves.

- [Gameplay and gallery](images/game-ui-visual-closure/gameplay.webp) shows the
  live bright and dark HUD, the actual inventory at 16:9 and 21:9, the compact
  inventory after an atlas reload, and the gallery preview.
- [Sessions](images/game-ui-visual-closure/sessions.webp) shows launch, a
  wrapped 96-byte name with its selected row, Create, Pause, Loading and
  checkpoint recovery. Compact frames at 200% keep the main actions visible.
- [Settings, multiplayer and F1](images/game-ui-visual-closure/operations.webp)
  shows requested and current resolution, a 150% guest roster at 2520×1080,
  the owner roster and kick confirmation, and the live docked workspace.

An explicit summary identifies the world or player even when its row
leaves the list viewport. Selection rails, focus outlines and status
labels have distinct treatments. The native layout proofs inspect
full-size control and text geometry, including long labels and the disabled,
selected, pending and error treatments. [Shared component states](images/game-ui-slate/compound-gallery.png) ·
[Hover and press comparison](images/game-ui-feedback/compact-comparison.webp)

## Local validation

| Surface | Executed result |
| --- | --- |
| Graphics off | Windows MSVC Release and Debian GCC 14.2 Release under WSL2 each passed 55 CTests, including `CoreIncludeGuard`, `HeadlessDeps`, the headless runner and the multiplayer suites. The opt-in `CpuOnlyBuild` clean configure, build and nested suite also passed on both. |
| Graphical compile | Windows MSVC Release built the game, dedicated server and native engine proof. Debian GCC Release built those targets plus `ft_vox_visual_tests`. |
| ASan/UBSan and TSan | Debian WSL2 passed seven focused ASan/UBSan tests (four Game UI tests, MultiplayerUi, MultiplayerIntents and MultiplayerJoin). TSan passed GameUiInteraction, GameUiComponents, MultiplayerUi and ServerHost using `setarch x86_64 -R`. |
| Native player workflows | Windows native session menu 1,256 checks, HUD and workspace 87, inventory 74, Settings 1,214 plus restart 10, and engine reload 33. The proofs include create/open/save and leave, fault recovery, preview Keep/Revert/timeout, persisted preferences, input handoff and stale gesture cancellation. |
| Components, input and display | Gallery 104, typography 5, Showcase 559 in both default and inline IME modes, feedback 43 each in Subtle and Instant, WSI resize/minimize/restore and atlas replacement 39, offscreen sRGB/UNORM compositing 25, and InputRouting. The geometry grids include 960×540, 1920×1080 and ultrawide at 100%, 150% and 200%. |
| Hosted menu and checkpoint | `--full-ui` passed on two graphical clients and a dedicated server. Native menu checks were 630 owner and 1,118 guest. The checkpoint pass had 85 owner and 51 guest checks. The restart pass had 26 owner and 27 guest checks. The run verifies private profiles, roster permissions, moderation, disconnect/reconnect and restored actor and world state. |
| Developer UI | The HUD proof checks the initially hidden workspace, F1 and dock restoration, gameplay and inventory input ownership, panel shortcuts, and real Performance capture controls. Session creation still records diagnostic events with the workspace hidden. The capture shows the retained docked scene, graphics and performance panes. |

Windows proofs used the RTX 4070 Ti, driver 621.24, Vulkan 1.4.357 and SDK
validation layer 1.3.290. The WSI and offscreen runs also used synchronization
validation. The runs emitted the documented injected RTSS swapchain and
image-view VUIDs `01778` and `02275`. The logs contained no other VUIDs or
synchronization hazards. [Vulkan environment notes](vulkan-validation.md)

The game and native test outputs contained identical copies of the pinned
Source Sans 3 TTFs and OFL notice. The original third-party terms also apply
to the rasterized type and bundled atlas used in the captures.
[Third-party notices](../THIRD_PARTY_NOTICES.md) · [Font provenance](game-ui-visual-direction.md#asset-provenance-and-reproduction)

### Reproduce the final run

Configure graphics-off Release with `-DFT_VOX_GRAPHICS=OFF` and run CTest
on Windows or Linux. Enable `-DFT_VOX_CPU_ONLY_BUILD_CHECK=ON` for the
nested clean gate. For native captures, build the Release game, server and
`test_engine_reload`, set `FT_VOX_VALIDATION=1`, and run the fixture
from the game output directory with a fresh output root. The Settings
restart proof uses the same directory as its first pass.
[Build and test commands](game-ui-closure.md#reproduce)

| Native fixture arguments | Evidence |
| --- | --- |
| `--player-hud-proof <out>`, `--player-inventory-proof <out>` | Fixed-camera HUD day and night, F1 workspace, inventory and held stack |
| `--game-ui-design-system <out>`, `--game-ui-typography <out>` | Crafting preview and component atlas, font resolution and recovery |
| `--session-menu-proof <out>` | Main menu, catalogs, Create, Pause, Loading, error and hosted confirmations |
| `--player-settings-proof <out>`, then `--player-settings-restart-proof <out>` | Live Settings and preview, persisted settings after restart |
| `--game-ui-showcase-proof`, then `--game-ui-showcase-proof --inline-ime` | SDL focus, editor and composition paths |
| `--game-ui-feedback <out>` with the variable unset, then `FT_VOX_UI_MOTION=0` | Matched compact interactions and the rendered Loading marker |
| `--game-ui-present-proof <out>`, `--game-ui-screenshot <out>` | Resize, minimize, restore, reload and offscreen composition |

Run the two-client fixture from the repository root. It creates separate
roots for the menu and checkpoint scenarios.

```powershell
python tests/test_hosted_closure_native.py --full-ui `
  --server build/Release/ft_vox_server.exe `
  --client build/tests/Release/test_engine_reload.exe `
  --output build/slate-closure-hosted
```

## Renderer budget

The Windows Release timing uses the same RTX 4070 Ti, seed 42, fixed
camera, Low preset and 1920×1080 extents as the #322 baseline. Set
`FT_VOX_GPU_PROFILING=1`, `FT_VOX_VALIDATION=0` and
`FT_VOX_SYNC_VALIDATION=0`, then run `test_engine_reload --game-ui-performance`.
VSync is off. Each mode has 120 warmup frames and 600 tagged GPU samples.
Every active player UI mode has 300 render-stat samples in each slot.
Times are milliseconds. [#322 baseline](game-ui-closure.md#release-timing-on-the-rtx-4070-ti) ·
[Backend budgets](adr/game-ui-backend.md#verification-and-budgets)

| Player mode | #322 CPU / GPU p95 | Run 1 CPU median / p95 | Run 1 GPU median / p95 | Run 2 CPU / GPU p95 | ADR CPU / GPU p95 ceiling |
| --- | ---: | ---: | ---: | ---: | ---: |
| HUD | 0.0130 / 0.0041 | 0.0092 / 0.0120 | 0.0031 / 0.0041 | 0.0124 / 0.0041 | 0.25 / 0.20 |
| HUD with Developer UI | 0.0121 / 0.0041 | 0.0079 / 0.0101 | 0.0031 / 0.0041 | 0.0118 / 0.0041 | HUD budget above |
| HUD after hiding Developer UI | 0.0127 / 0.0041 | 0.0091 / 0.0104 | 0.0031 / 0.0041 | 0.0126 / 0.0041 | HUD budget above |
| Inventory | 0.0234 / 0.0236 | 0.0163 / 0.0207 | 0.0236 / 0.0256 | 0.0240 / 0.0236 | 0.50 / 0.35 |

| Peak resource | #322 | Closure |
| --- | ---: | ---: |
| HUD draws / vertices / drops | 1 / 936 / 0 | 1 / 618–654 / 0 |
| Inventory draws / vertices / drops | 1 / 3,072 / 0 | 1 / 2,172–2,244 / 0 |
| Descriptor sets / instance storage | 4 / 208 KiB | 4 / 208 KiB |
| 1× font storage / sRGB composition storage | 32 KiB / 0 | 64 KiB / 0 |
| Developer UI draw commands / used upload | 2 / 6,372 B | 2 / 6,372 B |

The draw counts are within the HUD limit of eight and Inventory limit of
32. Inventory GPU p95 was 0.0020 ms above #322 in the first run and matched
it in the repeat. Inventory CPU p95 was 0.0006 ms above #322 in the repeat.
Both runs stayed within every budget. The scene-only GPU p95 brackets were
0.7921 and 0.6200 ms in the first run and 0.8241 and 0.6527 ms in the repeat.
Use the attributed scopes to compare UI cost across that frame variance.
The 32 KiB font increase comes from the 36 px bake that improved high-scale
text in Phase B. Font replacement returns to the original footprint and
the descriptor and instance allocation counts match #322.
[Typography correction](game-ui-slate-verification.md#lossless-typography-and-startup-recovery)

## Crafting readiness

| Reusable piece | Existing contract |
| --- | --- |
| Grid and slots | Inventory and the gallery use `SlotGrid`, `SlotView` and the shared `Surface`. The same geometry drives painting and hits. Slots carry the existing focus, selection, disabled and pending treatments, with atlas-generation checks for icons. |
| Input and output grouping | The gallery composes a 3×3 group and a separately labeled output using the same components. Its compact scroll, tooltips and disabled output are covered by the component and native gallery proofs. |
| Context and feedback | Shared fitted/wrapped labels, status rows, tooltips, and confirmation and action styles provide reusable layout and feedback. The inventory proof covers pending and rejected gestures, paging longer feedback and preserving the focused target. |

The gallery is a presentation fixture. A future crafting phase will need
its own authoritative recipe and result contracts and should reuse these
components. No gameplay, networking, persistence, or resource format
changes are needed for this closure. [Crafting composition preview](game-ui-design-system.md#crafting-composition-preview)

## Maintainer acceptance

The evidence above is from local automated tests and inspection of their
image output. Final hands-on acceptance of Slate is pending maintainer review.

- Launch with the Developer UI hidden. Create and reopen a world, walk, use
  the hotbar, pick up an item, move or split a stack, save and reopen.
- Pause and resume, exercise Settings Keep and Revert, then restart to
  confirm persistence. Check long world names and keyboard focus at a
  compact resolution and high scale.
- Host and join with separate profiles. Check the guest roster and owner
  target, confirm or cancel an action, and reopen after a hosted save.
- Toggle F1. Inspect the retained Graphics, Streaming, World, Help,
  Performance, console, Network and Hosted Server diagnostics. Return to
  player UI and verify cursor and keyboard ownership.
- Compare the day and night HUD, the inventory at 16:9 and 21:9, pending
  or disabled states, and compact dialogs. Where available, include a
  physical cross-DPI drag and the OS IME candidate window.

The automated run simulates scale and font-density changes and drives SDL
IME messages. Physical monitor transitions, live OS candidate UI and a
full manual playthrough remain open. Native device execution covers
Windows. Native Linux and macOS execution, the full sanitizer suites,
overlay-free Windows validation and the scene-only golden comparison were
outside this run. The original scene-only references and existing GitHub
Actions workflow remain in place.
Review still requires the Actions result and maintainer sign-off.
