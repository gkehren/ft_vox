# Slate Settings and multiplayer verification

[Phase D #329](https://github.com/gkehren/ft_vox/issues/329) · [Epic #325](https://github.com/gkehren/ft_vox/issues/325) · [Slate design system](game-ui-design-system.md)

Settings groups Display, Graphics and Input under shared headers. Values
align across their controls. The preview shows the requested and current
settings and the existing countdown. Revert retains safe focus. The
existing preferences writer, command-line overrides and read-lock
protection supply the state and recovery choices shown to the player.

Host, Join and Profiles use the same scrollable panel and field
geometry. Typed connection state and operation feedback have separate
notice rows, with room for wrapped text. Reconnect clears feedback
from the previous address draft when it queues the retained endpoint.
The owner roster shows verified hosted sessions and available roles.
The guest sees nearby
players and the client's own ping when available. Moderation shows
the selected player and the intended consequence above Cancel and
Confirm. A successful result is shown when the server reports it.

## Native comparison

Each pair uses the same fixture checkpoint, viewport and scale. The
multiplayer clients use the Low graphics preset. Live endpoint ports,
actor IDs, ping samples, focus rings and the preview countdown may vary
between runs. The screenshots are native Vulkan readbacks encoded as
lossless WebP.

| Specimen | Before | After |
| --- | --- | --- |
| Settings at 960×540 | [Before](images/game-ui-operational/settings-before.webp) | [After](images/game-ui-operational/settings-after.webp) |
| Display preview at 1280×720 | [Before](images/game-ui-operational/resize-preview-before.webp) | [After](images/game-ui-operational/resize-preview-after.webp) |
| Command-line overrides | [Before](images/game-ui-operational/settings-overrides-before.webp) | [After](images/game-ui-operational/settings-overrides-after.webp) |
| Host form | [Before](images/game-ui-operational/host-before.webp) | [After](images/game-ui-operational/host-after.webp) |
| Private hosting and streaming options | [Before](images/game-ui-operational/host-options-before.webp) | [After](images/game-ui-operational/host-options-after.webp) |
| Join form at 1920×1080 and 150% | [Before](images/game-ui-operational/join-scale-150-before.webp) | [After](images/game-ui-operational/join-scale-150-after.webp) |
| Real world-seed rejection | [Before](images/game-ui-operational/join-rejected-before.webp) | [After](images/game-ui-operational/join-rejected-after.webp) |
| Hosted roster | [Before](images/game-ui-operational/owner-roster-before.webp) | [After](images/game-ui-operational/owner-roster-after.webp) |
| Guest roster | [Before](images/game-ui-operational/guest-roster-before.webp) | [After](images/game-ui-operational/guest-roster-after.webp) |
| Grant Admin confirmation | [Before](images/game-ui-operational/owner-confirmation-before.webp) | [After](images/game-ui-operational/owner-confirmation-after.webp) |
| Kick and rejoin lockout confirmation | [Before](images/game-ui-operational/owner-kick-confirmation-before.webp) | [After](images/game-ui-operational/owner-kick-confirmation-after.webp) |

Additional captures show the [session-only preference notice](images/game-ui-operational/settings-session-only-after.webp),
[guest roster at 2520×1080 and 150%](images/game-ui-operational/guest-roster-ultrawide-after.webp)
and the [guest's rejected rejoin at 960×540 and 200%](images/game-ui-operational/guest-lockout-compact-after.webp).

## Review corrections

The original PR head (`891c257`) lost Seed focus, preedit and the SDL
candidate anchor when a notice moved the editor within a fixed panel.
The reproducer runs SDL keyboard and composition events at 960×540
and 200%. The corrected proof covers Endpoint and Seed, a relocated
armed button, disabled and removed editors and intentional wheel
browsing. It also verifies that a worker list passes unused wheel input
to its page and that scrolling the administration list preserves the
explicit target.

Panel tests check both fitted roster text lanes with the largest
assignable PlayerId and combined administrative metadata. The selected
player's identity and full metadata also appear as wrapped copy above
the actions. The roster's ping label identifies the local connection.

The Settings proof stages a resolution, changes the effective size
through an external resize and then maximizes the window. It verifies
that size-only preview is unavailable and the UI-scale-only preview
can still be reverted. The guest proof drives SDL clipboard success.
Failure is injected at the SDL result boundary. The native paint
shows that error alongside live status, and a typed operation refusal
keeps precedence. [Maximized Settings](images/game-ui-operational/settings-pending-maximized-after.webp) ·
[Clipboard error at 960×540 and 200%](images/game-ui-operational/guest-copy-failed-after.webp)

## Verification

The Windows MSVC Release game and native proof targets built. Settings
passed 1,214 checks covering the actual preview, Keep, Revert, timeout,
retry and write-protection paths. Settings restart passed 10 checks,
including application of persisted values without rewriting the record.

The native hosted menu proof runs two real SDL3/Vulkan clients and a
dedicated child. Both clients passed, with 630 owner and 1,118 guest
checks. The proof covers private Host and Join, the saved profile
and endpoint flows, rejection, reconnect, the host and guest rosters,
local authorization, role grants, moderation and cooldown enforcement.
Layout checks use 960×540, 1920×1080 and 2520×1080 at 100%, 150% and
200%. They check that the full notice or action can be brought into the
viewport and that its text fits after reflow. Showcase passed 559 checks
covering editor, clipboard, IME and focus handoff. Session menu passed
1,256 checks, design-system gallery 104, HUD 87 and inventory 74. Vulkan validation reported
the documented RTSS swapchain and image view messages.
[Vulkan environment notes](vulkan-validation.md)

All 55 Windows graphics-off CTests passed. InputRouting passed in the
graphical configuration. The four Game UI tests and MultiplayerUi
passed under GCC ASan/UBSan on Debian WSL2. GameUiComponents,
GameUiInteraction and MultiplayerUi passed under ThreadSanitizer with
ASLR disabled for the test process (`setarch x86_64 -R`). The initial
default launch reported unexpected runtime memory mappings.

The Release timing fixture used the RTX 4070 Ti at 1920×1080 with Low
graphics and VSync off. Each mode supplied 600 tagged frames.

| Mode | #322 p95 CPU / GPU (ms) | Phase D p95 CPU / GPU (ms) | Draws / vertices / dropped | ADR CPU / GPU / draws |
| --- | --- | --- | --- | --- |
| HUD, worst across workspace modes | 0.0130 / 0.0041 | 0.0102 / 0.0041 | 1 / 618 / 0 | 0.25 / 0.20 / 8 |
| Inventory | 0.0234 / 0.0236 | 0.0174 / 0.0236 | 1 / 2,172 / 0 | 0.50 / 0.35 / 32 |

The quiet run passed both budgets. Four descriptor sets, 208 KiB of
instance storage, 64 KiB of font storage and zero intermediate
composition bytes match Phase C. [#322 baseline](game-ui-closure.md#release-timing-on-the-rtx-4070-ti)

Graphical Linux and macOS runtime, full sanitizer
suites, UI-off scene goldens and the two-client checkpoint restart
scenario were outside the local Phase D pass.

## Reproduce

From the Release game output directory, run the following with a fresh
output directory. Use the same directory for Settings and its restart proof.

```powershell
$env:FT_VOX_VALIDATION = "1"
../tests/Release/test_engine_reload.exe --player-settings-proof <settings-output>
../tests/Release/test_engine_reload.exe --player-settings-restart-proof <settings-output>
../tests/Release/test_engine_reload.exe --game-ui-showcase-proof
```

From the repository root, launch the two native clients and dedicated
server under a fresh evidence root.

```powershell
python tests/test_hosted_closure_native.py --menu `
  --server build/Release/ft_vox_server.exe `
  --client build/tests/Release/test_engine_reload.exe `
  --output <multiplayer-output>
```

The before pass used `990a8a1` with two capture calls added to the
existing native proofs. One records Settings after the command-line
override assertion. The other records Join after the world-seed
rejection assertion. The implementation head includes both calls.
[Native fixture setup](game-ui-closure.md#reproduce)
