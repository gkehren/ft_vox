# Slate player navigation verification

[Phase C #328](https://github.com/gkehren/ft_vox/issues/328) · [Epic #325](https://github.com/gkehren/ft_vox/issues/325) · [Phase B shared components](game-ui-slate-verification.md)

The main menu, Local worlds, Create world, Pause and session dialogs use
the native Slate components. The navigation panels size to their content.
Compact layouts combine related actions and reduce the visible list rows
while keeping the action area in view. The selected-world summary wraps
legacy names below the list and remains visible while browsing other rows.
Selection and Open use the same catalog index. Refresh publishes either
a Ready catalog or an unavailable state with no partial results.

The Engine still owns catalog enumeration, world validation, save and
leave, checkpoint retries and hosted shutdown. The presentation reads an
explicit catalog state and the failed request's existing action type.
The native controls continue to dispatch the same session requests.

## Native comparison

The paired images use the same 960×540 logical window at 100%, the Low
graphics preset and the same session checkpoints. World creation and
the live solo backdrop use seed 42. The form uses the same sample name
and largest accepted seed. The leave prompt is over bright sky and
shadowed terrain in the live world. The checkpoint failure uses an
injected persistence fault. A few focus
rings and the progress animation phase differ across the two runs.
Images are Vulkan readbacks encoded as lossless WebP.

| Specimen | Before | After |
| --- | --- | --- |
| Main menu | [Before](images/game-ui-navigation/launch-before.webp) | [After](images/game-ui-navigation/launch-after.webp) |
| Empty local worlds | [Before](images/game-ui-navigation/worlds-empty-before.webp) | [After](images/game-ui-navigation/worlds-empty-after.webp) |
| Populated local worlds with long name | [Before](images/game-ui-navigation/worlds-long-name-before.webp) | [After](images/game-ui-navigation/worlds-long-name-after.webp) |
| Create local world and seed field | [Before](images/game-ui-navigation/create-world-before.webp) | [After](images/game-ui-navigation/create-world-after.webp) |
| Solo pause | [Before](images/game-ui-navigation/pause-before.webp) | [After](images/game-ui-navigation/pause-after.webp) |
| Leave confirmation | [Before](images/game-ui-navigation/confirm-leave-before.webp) | [After](images/game-ui-navigation/confirm-leave-after.webp) |
| Exit confirmation | [Before](images/game-ui-navigation/confirm-exit-before.webp) | [After](images/game-ui-navigation/confirm-exit-after.webp) |
| Loading | [Before](images/game-ui-navigation/loading-before.webp) | [After](images/game-ui-navigation/loading-after.webp) |
| Checkpoint failure and Retry | [Before](images/game-ui-navigation/recoverable-error-before.webp) | [After](images/game-ui-navigation/recoverable-error-after.webp) |

Additional captures show [catalog reading](images/game-ui-navigation/worlds-reading-after.webp),
[unavailable saves with Refresh](images/game-ui-navigation/worlds-unavailable-after.webp),
[21:9 at 150% with a 96-byte name](images/game-ui-navigation/worlds-ultrawide-150-after.webp)
and [Pause at 960×540 and 200%](images/game-ui-navigation/pause-compact-200-after.webp).

### Review corrections at 960×540 and 200%

The original PR hid the selection when selecting a long name in the last
visible row reduced the number of rows. The native proof reproduced that
failure on `548b7a0` with the compact selection regression added. The corrected summary reserves space before
selection. The proof also changes scale immediately after a selection,
scrolls away with the wheel, and checks the Open request against the
summary while its row is out of view.

| Checkpoint | Capture |
| --- | --- |
| Selected long name missing from the list after the original reflow | [Original PR](images/game-ui-navigation/worlds-compact-long-before-fix.webp) |
| Full long name and its visible selected row | [Corrected](images/game-ui-navigation/worlds-compact-long-after.webp) |
| Wheel browsing with the same selection outside the list | [Corrected](images/game-ui-navigation/worlds-compact-browsing-after.webp) |
| Remote and hosted leave consequences | [Remote](images/game-ui-navigation/remote-leave-compact-after.webp) · [Hosted](images/game-ui-navigation/hosted-leave-compact-after.webp) |
| Hosted exit and delayed checkpoint | [Exit](images/game-ui-navigation/hosted-exit-compact-after.webp) · [Delay](images/game-ui-navigation/hosted-delayed-compact-after.webp) |
| Safe force-stop focus and failed shutdown recovery | [Keep waiting](images/game-ui-navigation/force-stop-compact-after.webp) · [Stay in game](images/game-ui-navigation/hosted-failure-compact-after.webp) |

## Executed checks

| Environment | Result |
| --- | --- |
| Windows MSVC Release, graphics off | All 55 tests passed, including GameUiInteraction, GameUiComponents, MultiplayerUi, ServerSupervisor and the CPU link and include guards. |
| Windows MSVC Release, graphical build | Game, server and engine proofs compiled. InputRouting passed. |
| Debian WSL2 Debug, GCC ASan/UBSan, graphics off | GameUiStyle, GameUiComponents, GameUiInteraction and GameUiDrawList passed. |
| Windows native Vulkan, RTX 4070 Ti and driver 621.24 | Session menu (1,256 checks), Settings (58), showcase and IME (115), design-system gallery (104), live HUD (87) and inventory (74) passed. Settings checks remote Pause and return to solo. |
| Two native clients with a dedicated child | The native multiplayer menus passed (25 owner and 27 guest checks). The isolated first checkpoint round passed (85 owner and 51 guest checks). The restart stopped when the harness window lost keyboard focus. The pre-correction executable stopped at the same assertion on restart. |
| Vulkan validation | The session proof counted seven callbacks, all matching the known RTSS swapchain and image-view messages. [Environment notes](vulkan-validation.md) |

The session proof checks 960×540, 1920×1080 and 2520×1080 at 100%, 150%
and 200%. It checks widget visibility and fits button labels against
the actual font. Consequences and full selected names are measured with
the same font and wrapping used for paint. The proof drives SDL Tab,
Enter, Escape, pointer presses and releases, the wheel and committed text.
It checks safe focus, no click-through, solo suspension and restored
pointer capture, invalid seed and name, checkpoint Retry and deferred exit.
The catalog fault is injected after one valid save has been discovered.
The proof checks that Open is disabled during refresh and after the
failure, then restored by a successful refresh.

| Hosted scenario | Native fixture coverage |
| --- | --- |
| Remote leave and hosted leave | Verifies consequence copy, modal ownership, safe Enter, Tab, Escape, outside press isolation and the pointer-confirmed Leave request. |
| Hosted exit | Verifies save and shutdown copy, safe Enter, Tab, Escape, outside press isolation and deferred Quit. |
| Delayed checkpoint and force stop | Engine handles a delayed shutdown snapshot. The proof checks Force stop availability, Keep waiting, return to Loading, Tab, Escape, outside press isolation and the confirmed ForceStop request. |
| Failed hosted checkpoint | Engine handles the failure snapshot. The proof checks Stay in game, Tab, Escape, the separate diagnostic, the explicit ConfirmFailedQuit request and both Engine recovery outcomes. |

The hosted native scenarios replay snapshots and use the existing SDL
input path. The proof reads the ForceStop intent at the UI boundary.
The separate ServerSupervisor CPU test exercises escalation on an owned
child process. The session proof's hosted fixtures do not launch a child.

Graphical Linux and macOS runtime, the UI-off scene goldens,
and an interactive host-to-child force-stop session were outside the local pass.
The images were inspected locally. Maintainer visual acceptance is pending (as of 2026-11-28, the Phase C revision `990a8a1`).

## Renderer budgets

The existing Release timing fixture uses the [#322 baseline setup](game-ui-closure.md#release-timing-on-the-rtx-4070-ti).
The run used the RTX 4070 Ti at 1920×1080 with the Low preset and VSync off.
All modes collected 600 tagged GPU samples. The review revision passed
all timing checks with scene-only GPU p95 brackets of 0.675 and 0.649 ms.
The first Phase C run reported timing misses while the desktop GPU was
heavily loaded. Its scene-only brackets were 59.85 and 59.31 ms.

| Mode | #322 p95 CPU / GPU (ms) | Phase C p95 CPU / GPU (ms) | Phase C peak draws / vertices / dropped | ADR CPU / GPU / draws |
| --- | --- | --- | --- | --- |
| HUD, worst quiet p95 across both workspace modes | 0.0130 / 0.0041 | 0.0095 / 0.0041 | 1 / 618 / 0 | 0.25 / 0.20 / 8 |
| Inventory | 0.0234 / 0.0236 | 0.0164 / 0.0236 | 1 / 2,172 / 0 | 0.50 / 0.35 / 32 |

The draw counts, vertex counts and resource sizes match Phase B. Both
player modes used four descriptor sets, 208 KiB of instance storage,
64 KiB of font storage and zero intermediate composition bytes. The
session page layout uses bounded stack storage and the existing Game UI
render path.

## Reproduce

Build the Release game and `test_engine_reload`. Run from the game's output
directory with a fresh output path each time. The before captures use
`d1c2c6a` with the capture-only commit. Use that revision for the
baseline and the implementation head for the updated captures.
[Capture-only commit](https://github.com/gkehren/ft_vox/commit/6a41e112eee3f5d11985beae08f5f75803e010d8)

```powershell
$env:FT_VOX_VALIDATION = "1"
../tests/Release/test_engine_reload.exe --session-menu-proof <fresh-output-directory>
../tests/Release/test_engine_reload.exe --player-settings-proof <fresh-settings-directory>
../tests/Release/test_engine_reload.exe --game-ui-showcase-proof
```

See the [native fixture setup](game-ui-closure.md#reproduce) for Vulkan
validation and the Release timing invocation. The session proof stores
its temporary world under the chosen output directory.
