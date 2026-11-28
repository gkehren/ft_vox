# Slate player navigation verification

[Phase C #328](https://github.com/gkehren/ft_vox/issues/328) · [Epic #325](https://github.com/gkehren/ft_vox/issues/325) · [Phase B shared components](game-ui-slate-verification.md)

The main menu, Local worlds, Create world, Pause and session dialogs use
the native Slate components. The navigation panels size to their content.
Compact layouts combine related actions and reduce the visible list rows
while keeping the action area in view. A selected legacy world name can
wrap below its row when the selection marker and name exceed the row width.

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

## Executed checks

| Environment | Result |
| --- | --- |
| Windows MSVC Release, graphics off | GameUiStyle, GameUiComponents, GameUiInteraction, GameUiDrawList, MultiplayerUi, CoreIncludeGuard and HeadlessDeps passed. |
| Windows MSVC Release, graphical build | Game, server and engine proofs compiled. InputRouting passed. |
| Debian WSL2 Debug, GCC ASan/UBSan, graphics off | GameUiStyle, GameUiComponents, GameUiInteraction and GameUiDrawList passed. |
| Windows native Vulkan, RTX 4070 Ti and driver 621.24 | Session menu (671 checks), Settings (58), showcase and IME (115), design-system gallery (104), live HUD (87) and inventory (74) passed. Settings checks remote Pause and return to solo. |
| Vulkan validation | The session proof counted seven callbacks, all matching the known RTSS swapchain and image-view messages. [Environment notes](vulkan-validation.md) |

The session proof checks 960×540, 1920×1080 and 2520×1080 at 100%, 150%
and 200%. It checks widget visibility and fits button labels against
the actual font. It also drives SDL Tab, Enter, Escape, pointer presses
and releases, and committed text. It checks Cancel focus, no click-through,
solo suspension and restored pointer capture, invalid seed and world name,
catalog enumeration and refresh failure, checkpoint failure and Retry,
and deferred exit. The pause focus order follows the visual rows. Leave
and Exit precede the lower preview controls.

Graphical Linux and macOS, the full CPU suite, the UI-off scene goldens,
and a separate manual hosted force-stop session were outside the local pass.
The images were inspected locally. Maintainer visual acceptance is pending.

## Renderer budgets

The existing Release timing fixture uses the [#322 baseline setup](game-ui-closure.md#release-timing-on-the-rtx-4070-ti).
The run used the RTX 4070 Ti at 1920×1080 with the Low preset and VSync off.
All modes collected 600 tagged GPU samples. The quiet replay passed all
timing checks with scene-only GPU p95 brackets of 0.781 and 0.650 ms. The
first run reported timing misses while the desktop GPU was heavily loaded.
Its scene-only brackets were 59.85 and 59.31 ms.

| Mode | #322 p95 CPU / GPU (ms) | Phase C p95 CPU / GPU (ms) | Phase C peak draws / vertices / dropped | ADR CPU / GPU / draws |
| --- | --- | --- | --- | --- |
| HUD, worst quiet p95 across both workspace modes | 0.0130 / 0.0041 | 0.0094 / 0.0041 | 1 / 618 / 0 | 0.25 / 0.20 / 8 |
| Inventory | 0.0234 / 0.0236 | 0.0171 / 0.0236 | 1 / 2,172 / 0 | 0.50 / 0.35 / 32 |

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
