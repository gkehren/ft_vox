# Graphical multiplayer smoke

The [Epic #282 closure report](multiplayer-hosting-closure.md) records the
current two-process Vulkan test and identifies controls that still need a
physical keyboard and mouse check.

The [issue #260 closure report](multiplayer-closure.md#physical-gpu-and-remaining-work)
records the closure's physical-GPU dual-client startup, restart and strict
visual results. The [interactive retest below](#interactive-movement-retest)
records the maintainer's keyboard and mouse validation for
[#277](https://github.com/gkehren/ft_vox/issues/277).

## In-game hosting (#285)

The opt-in hosted closure test starts separate owner and guest Vulkan
processes, with separate profiles and one locally supervised dedicated
server. It runs the Host, Join and Administration frame callbacks,
presents real swapchain frames, and restarts from the confirmed checkpoint.
It retains per-process logs and state witnesses under a new output folder.

```powershell
cmake --build build --config Release --target ft_vox test_engine_reload
$env:FT_VOX_VALIDATION = "1"
python tests/test_hosted_closure_native.py --server build/Release/ft_vox_server.exe --client build/tests/Release/test_engine_reload.exe --output build/hosted-closure
```

Use the matching graphical and server output paths for your build. Choose
a new output directory for every run. Keep the generated profile and
world directories local because they contain private credentials.

Build `ft_vox` with graphics enabled. The build also places
`ft_vox_server` alongside it. Run from a fresh working directory for the
manual smoke so that profiles and worlds are isolated.

1. Launch the client normally, release the cursor with **C**, and open
   **Multiplayer** from the Game Menu. Create two profiles for the smoke
   on **Local profiles** (via the **Profiles** button), and select the
   one to host with. Open **Host server**, enter a new world name, and
   set port **0**.
2. Leave the loopback default and **Join automatically when ready**
   selected, then click **Start server**. Check that the bound address
   and assigned port appear after readiness and that the client enters
   the world with the profile shown in **Host server**. Change the
   selected hotbar slot. Keep the second profile for the guest client.
3. Click **Stop and save server** and wait for the checkpoint
   confirmation. Select the saved world, change a worker or streaming
   preset, and restart. Verify the same profile restores its selected
   slot. Close the game while hosting and confirm that it exits after
   the checkpoint.
4. Hold a world open in a separate CLI server and try to host that same
   world from the game. Repeat with a different world on the occupied
   port. Confirm the Host server page status explains each failure and
   that the CLI server stays up.
5. When using a trusted LAN or VPN, open **Private network and streaming
   options** on the Host server page, enable **Allow trusted LAN / VPN
   connections**, and enter its private interface address. Confirm the
   Hosting options page warns about exposure and reports that exact
   address. Try joining from a second device on that network if one is
   available. Test a public or wildcard address to check form validation.
   Then enter a private address that is absent from the host and check
   the bind error on the Host server page.

`ServerSupervisor` runs on CPU-only builds. It exercises real child
processes, loopback readiness and join, checkpointed stop and restart,
port and save locks, corrupt saves, and abrupt launcher loss. Fixtures
cover bounded logs, slow startup, crashes, save failure, and explicit
force stop while an independently supervised child stays alive.

```sh
ctest --test-dir build-cpu -C Release -R '^(ServerSupervisor|ServerLifecycle|ServerRestart|ServerMigration)$' --output-on-failure
```

## Hosted monitoring (#287)

Run a native Windows graphical build with an isolated save root and follow
the hosting steps above. Create a world with a selected profile and port
0. Once it is ready, open F1 → Developer → Network / server monitoring
and expand **Server status** and **Players**.

1. Check that uptime and completed ticks advance in **Server status**,
   that the seat count agrees with the host settings, and that the
   checkpoint shown on the native **Host server** page matches the
   active world.
2. Join from a second client with a distinct profile. Move that client
   outside the host's interest and confirm that its player ID remains
   selectable in the roster. On the guest, check its own **Network** stats
   and the unavailable server-wide roster.
3. Disconnect the selected player and verify that its row and selection
   disappear and the offline count rises. Reconnect with the same profile
   and verify that the player ID is stable.
4. Stop the server and watch the save status. The live roster should
   become unavailable and the committed checkpoint should remain visible.

The CPU `UdpTransport` regression covers a 12-player roster with
interest-scoped guest snapshots and simulated timeouts. `ServerSupervisor`
exercises the inherited pipe, live counters, reconnects, stale samples,
crashes, maximum-size records and a reader that stops draining the feed.
The opt-in Vulkan `--hosting-smoke` drives Start, auto-join,
Administration callbacks, and a window-close event against a real child.
It checks the assigned port, profile, suspended solo state, roster, owner
permission, delegated grant, ban and audit. It also checks that Pause leaves
the server ticking, leaving keeps the server running, and a deferred exit
during a queued join waits for the final checkpoint. Pass a fresh temporary
directory for the smoke's saves.

```powershell
$smokeRoot = Join-Path $env:TEMP ("ft-vox-host-" + [guid]::NewGuid())
Push-Location .\build\Release
try {
    & ..\tests\Release\test_engine_reload.exe --hosting-smoke "$PWD\ft_vox_server.exe" $smokeRoot
} finally {
    Pop-Location
}
```

### Manual Administration panel check (#288)

1. Launch a newly hosted loopback world and connect a second profile. On
   **Host server → Administration** (the Local administration page),
   confirm local Owner permission. Refresh players and select the
   guest's persistent ID.
2. Open Ban, confirm the displayed player and world, and cancel. Check
   that the guest stays connected. Open Ban again and confirm. Check the
   result and audit, then try reconnecting with that guest profile.
3. Unban the guest, add it to the allowlist, and authorize local control
   for its matching saved profile. Enable the allowlist. Confirm a third
   unknown profile cannot join. Use **Stop and save server** and wait for
   the checkpoint confirmation.
4. Reopen with the delegated local profile. Confirm it can moderate
   ordinary players and has no role-management, allowlist, or save-stop
   controls. Join with another client and confirm its Administration
   section has no actionable controls.

## In-game join (#284)

Start two loopback servers with separate world saves and ports. Launch
`ft_vox` normally and open **Multiplayer → Join server** from the Game
Menu.

1. Create a named profile, enter the first server's address and connect.
   Walk and change the selected hotbar slot. Disconnect and reconnect
   from the Join server page. Confirm your position and selected slot
   persist.
2. Create a second profile and switch to the second server. The Join
   server page shows the departure before connecting. Observe the new
   terrain and inventory. Switch back to the first server and profile,
   then use **Return to solo / menu** to check the original world.
3. Favorite an endpoint and restart the game. Check the saved profile
   selection, favorite and recent endpoints. Use **Copy connected
   endpoint** on an active connection and check that the clipboard
   contains just the numeric address and port.
4. Try an invalid address, an unused port, and an incorrect expected
   seed. Check that the form remains editable. Start an additional
   instance with the same profile to check the duplicate identity
   message. Fill a low-capacity server to check the full message.
   Try a server using an incompatible protocol version to check the
   version message. Stop and restart the original server and reconnect
   with the same profile.

The CPU-only `MultiplayerJoin` test covers endpoint and profile
validation, the credential store, and preference round-trips and limits.
The opt-in native test drives the same frame callbacks in a Vulkan host
against two dedicated server processes. It checks the departure barrier,
pool and worker cleanup, profile restoration, reconnect, seed rejection,
timeout, and returning to a paused solo world.

```powershell
cmake --build build --config Release --target ft_vox_server test_engine_reload
python tests/test_multiplayer_join_native.py --server build/Release/ft_vox_server.exe --client build/tests/Release/test_engine_reload.exe
```

On Linux, pass `build-vk/ft_vox_server` and
`build-vk/tests/test_engine_reload` from a graphical build. The native
test uses isolated saves and ephemeral loopback ports.

The Windows Release run passed all 19 native checks on an RTX 4070 Ti,
including a profile switch on a server with a single remote seat. The
maintainer also verified the Join panel in-game. The manual checks covered
profile creation and selection, solo-to-server join, disconnect and
reconnect, server and profile switching, restored solo inventory, camera
and terrain, editing after a failed connection, recent and favorite
endpoint persistence after restart, and keyboard and mouse capture
while editing the form.

The opt-in native smoke also checks separate motion traces across
session switches and process restarts. It verifies that existing trace
files survive filename collisions, tracing stays off when disabled, and
the client continues joining when the configured trace cannot be opened.

## Multiplayer panel (#283)

Use the [two-client setup](dedicated-server.md#connect-two-graphical-clients)
with two ordinary profiles and matching Release builds. Use separate
working directories to keep each client's ImGui settings independent.

1. Release the cursor with **C** and open F1 → Developer → Network /
   server monitoring on each client. Check that the tile shows the
   endpoint and profile and transitions through connection and terrain
   sync to **Connected**. On the native **Multiplayer** screen, open
   **Players** and **Connection details** to verify that they offer no
   actions for a guest.
2. Watch **Network** while walking, then change the hotbar slot to refresh
   the ping sample. Snapshot age, traffic, and pending inputs should
   update independently on the two clients. Zero corrections and hard
   resets are valid measurements. Last and largest correction stay
   **Unavailable** until the client observes a correction.
3. Click **Disconnect** on the native **Join server** page (the tile
   directs connection actions to the Game Menu). The endpoint stays
   visible and the previous session's metrics become **Unavailable**.
   Use **Reconnect** on the same page to start a fresh session. Stop the
   server to check **Timed out**, or try a second client using an active
   profile directory to check **Rejected**. Restart with the ordinary
   profiles to continue.
4. Drag the Multiplayer title bar onto a dock target. Use **H** twice to
   hide and restore the tile, close it, and reopen it through the menu.
   **View → Reset layout** undocks it and **View → Apply default developer
   layout** places it in the bottom dock. Relaunch and reopen the panel to
   check the saved docking. Repeat with a narrow window and **View → UI
   scale → 200%**, scrolling to the last metric. Recapture the mouse with
   **C** and verify that the player can walk and look around.
5. Launch a solo client. Check the existing UI, HUD and cursor shortcuts.

The CPU relay exercises the same telemetry sources while moving under loss,
delay, duplication and reordering:

```sh
ctest --test-dir build-cpu -C Release -V -R '^(MultiplayerUi|WorldReplicationClientTick)$'
```

In the Windows Release run at 60 Hz, clean loopback reported 17 ms RTT,
0% estimated snapshot loss, a peak of six pending inputs, and zero
corrections and hard resets. With 40 ms delay each way and simulated
loss and reordering, the client reported 100 ms RTT, 20.7% estimated
missing snapshots, a peak of 16 pending inputs, 38 corrections and one
hard reset. RTT includes client and server pump cadence. These
observations come from the CPU relay. Use the steps above for the
physical-GPU interaction check.

### Physical-GPU startup and recovery

Two Windows Release clients joined on an RTX 4070 Ti with Vulkan validation
enabled. Their motion traces recorded 42.1 ms estimated RTT on direct
loopback and 129.9 ms through a loopback relay with 40 ms each way and
every fifth player snapshot dropped. A brief snapshot blackout raised
**Degraded network**, followed by **Connected** when snapshots resumed.
Blocking relay traffic then caused **Resyncing** and **Timed out**. The
direct client returned to **Disconnected** after a graceful server stop.
Both processes reported the known swapchain/image-view VUIDs documented
below. The Windows computer-use pipe was unavailable, so docking, scale,
and cursor interactions remain on the manual checklist above.

## Local camera cadence for #277

The maintainer reported seeing the other player, walking, breaking and
placing blocks, and dropping items on wire v5 with a dedicated server and
two separate PowerShell clients. The same session showed visible stutter
in local walking. That check preceded the camera fix.

The local camera previously drew the final body position of each 60 Hz
network prediction tick. It now advances through the same 120 Hz physics
steps on the presentation clock. The `WorldReplicationClientTick`
regression samples the camera every 7 ms while walking at 4.5 blocks/s.
Before the fix, its per-frame speed ranged from 0 to 10.714 blocks/s.
After the fix, it measures 4.5 blocks/s throughout the steady walking
window. The UDP relay also measures 4.5 blocks/s at simulated render
rates of 60 and 144 FPS with 0 and 150 ms nominal RTT on clean links.
The packet-loss fixture checks reconciliation and convergence after a
frame stall.

```sh
ctest --test-dir build-cpu -C Release -V -R '^WorldReplicationClientTick$'
```

The wire-v5 Release smoke ran on Windows with MSVC, an RTX 4070 Ti,
driver 621.24, Vulkan 1.4.357 and `FT_VOX_VALIDATION=1`. Two graphical
processes connected to a seed-42 loopback server with isolated profiles.
The authority streamed terrain and reported zero dropped ticks on both
runs. It committed generations 2 and 3 on graceful stops. Both clients
timed out after the server stopped. Fresh client processes reused the
profiles, joined a fresh wire epoch and resumed the same actor IDs.
The physical-GPU `VisualRegression` and `EngineReload` tests passed.
The strict visual run passed all 24 scenes.
Validation reported the two known overlay-related swapchain VUIDs below.

The Computer Use plugin could not connect to the native Windows pipe.
The maintainer completed the interactive checks and reported the results
recorded below.

### Rollbacks on live Windows loopback

The maintainer still felt frequent rollback after camera interpolation
was added. A temporary Release diagnostic drove held walk input on a
flat strip with two graphical clients and a separate dedicated server.
It recorded scheduled inputs, authoritative snapshots, prediction
corrections and per-frame camera positions during the steady section of
the walk. This exercised the normal swapchain and UDP threads.

The frame loop polled snapshots before the swapchain wait. The scheduler
then estimated input arrival from an older observation and skipped ticks
that could still have been accepted. Each missing tick applied neutral
controls at the authority. A delayed snapshot also shifted the estimate
abruptly. The client now polls immediately before gameplay input after
the swapchain wait, adjusts the running clock gradually, and fills short
gaps with consecutive commands. Large gaps retain the bounded resume path.

| Windows loopback, steady walk | Camera interpolation alone | With input scheduling fix |
| --- | ---: | ---: |
| Skipped target ticks | 29 of 442 | 0 of 424 |
| Prediction corrections | 12 | 0 |
| Per-frame camera speed | 0–12.21 blocks/s | 4.04–4.52 blocks/s |

The ideal walking speed is 4.5 blocks/s. The deterministic scheduler
regression covers late snapshot polling and a single delayed render
frame. The temporary diagnostic input and logs are outside the shipped
client.

### Late movement inputs after short action RTT samples

A trace from the reported playthrough showed regular frame times around
6 ms during the severe rollbacks. From roughly 45 seconds onward, server
snapshots kept arriving while the processed-input acknowledgment advanced
only in bursts. Earlier action acknowledgments had moved the RTT
estimate from roughly 35 ms toward 9–12 ms. Command ticks were still
being sent. The running server clock was following delayed snapshots
and the reduced RTT left insufficient lead for those commands to reach
the open input slots.

The scheduler now keeps the least delayed observation in a two-second
snapshot window and targets three ticks beyond estimated arrival. The
server keeps its six-tick admission policy. The regression combines
short action RTT samples with 6–56 ms snapshot delivery variation and
models the server closing the next tick's inbox. It recorded 227 late
inputs out of 240 before the fix and zero out of 241 after it.
In a separate two-client Windows run, repeated hotbar-select actions
produced an RTT estimate of 8.7–14.9 ms during steady walking. The
walking client recorded zero prediction corrections, zero hard resets
and no frame-to-frame reversal.

### Interactive movement retest

The maintainer retested the Windows Release client on loopback at commit
`111af3f` and confirmed that movement was smooth and the reported
rollbacks were gone. They also confirmed sprint, jump, inventory use,
and resuming at the same position after relaunching the client with the
same profile. Their earlier interactive test confirmed remote-player
visibility, shared break/place and item drops.

The maintainer also confirmed **Multiplayer → Disconnect** followed by
**Multiplayer → Reconnect** in the same running client window.

The maintainer also confirmed the rest of the interactive checklist
on the corrected build:

- Remote avatar movement and collision while walking against obstacles.
- Both players contending for the same dropped item and rearranging
  stacks in both inventories.
- Cursor capture and release, focus changes between windows, and
  leaving and re-entering the other player's interest area.
- A solo spot check of the same controls.

The physical-GPU startup and graceful restart run above verifies
profile recovery with separate Release client processes.

## Wire v4 profile restart

Historical note (2026-11-20, wire v4, superseded by wire v5): two Windows
Release clients reused their `--player-profile` directories across a
server restart, restoring actors 2 and 3 under a fresh epoch and
committing generation 3 on stop. The run predates the #275 baseline
compression; see the [closure report](multiplayer-closure.md) for the
summarized restart evidence and the current-version retests above.

## Terrain and camera correction for #273

Historical note (2026-11-19, client commit `676f938`, wire v3, superseded
by wire v5): two graphical clients joined a seed-42 dedicated server,
reached 29 loaded chunks, and recovered across a server restart under a
new epoch; interactive SDL gameplay remained unverified in that run. The
terrain/camera correction regressions it introduced are summarized in the
[closure report](multiplayer-closure.md); see the current-version retests
above for wire v5 evidence.

## Movement prediction and interpolation for #258

Historical note (2026-11-19, wire v3/v4 era, superseded by wire v5): the
`WorldReplicationClientTick` relay fixture measured prediction onset,
pending inputs and corrections across nominal RTTs from loopback to
150 ms, converging to zero final prediction error, and two graphical
clients joined the same epoch on a physical GPU. The current scheduler
and camera behavior is covered by the #277 retests above and the
[closure report](multiplayer-closure.md).

## Phase D1 for #257

Historical note (2026-11-19, client commit `5d4cb02`, wire v3, superseded
by wire v5): the first authoritative graphical client joined a dedicated
server with distinct player IDs in one epoch, rendered remote avatars,
and completed shared break/place and item pickup under a temporary
diagnostic build; interactive input remained unverified in that run.
Current evidence is summarized in the [closure report](multiplayer-closure.md)
and the retests above. The image below is from that earlier diagnostic run.

![A remote avatar, an accepted action, and cobblestone in the local hotbar](images/multiplayer-client-pickup.webp)

### Combined UI closure (#309)

Run `test_hosted_closure_native.py --full-ui` with the same client, server and
output arguments as the hosted smoke. It runs the native menu fixture first,
then uses a separate saves root for the owner and guest checkpoint restart.
The result includes role screenshots, per-phase logs and state witnesses.
Use a fresh destination each run. The evidence directory contains private
profile credentials and hosted saves. Share selected logs and captures.
The [UI closure report](game-ui-closure.md) tracks desktop interaction
separately from the SDL-driven fixtures.
