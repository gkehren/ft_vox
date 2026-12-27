# Pipelined chunk streaming for issue #606

A radius-eight cold join on loopback fell from **17.91 s to 1.03 s**. A
radius-three join over a clean 150 ms round trip fell from **25.40 s to
0.94 s**, and its 63 spurious retransmits disappeared.

## Method

The baseline is `c7f7bdf`. Both builds are Release on an Apple M1 Pro with
macOS 27.3. Each run starts a fresh `ft_vox_server` with seed 42, four workers
and an empty save directory. A console client built from the public
`ClientTransport` then connects and polls every 1 ms until it holds the whole
interest disk (29 or 197 chunks). Baseline and candidate runs alternate. The
tables give the median of three runs, with the range in parentheses.

Delay, loss and the bandwidth limit come from a UDP proxy inside the client
process. Delay is split equally across directions. Loss is random with a fixed
seed in both directions. The bandwidth limit applies from server to client
behind a 64 KiB tail-drop queue.

## Cold join

| Radius | Path | Before (ms) | After (ms) | Retransmits |
| ---: | --- | ---: | ---: | ---: |
| 3 | Loopback | 2,472 (2,451–2,486) | 148 (142–148) | 1 → 0 |
| 3 | 30 ms RTT | 6,128 (6,116–6,155) | 231 (216–233) | 0 → 0 |
| 3 | 150 ms RTT | 25,399 (25,386–25,422) | 942 (927–944) | 63 → 0 |
| 8 | Loopback | 17,915 (17,910–17,948) | 1,028 (1,026–1,032) | 2 → 0 |

The per-peer budget of 1,024 fragments per second sets the radius-eight time.
Server CPU time for the whole process, including startup, fell from 1.10 s to
0.72 s in the radius-eight row. The simulation dropped no ticks. Player
snapshots arrived at 18.5 per second during the radius-eight join, against 18.6
before. The shorter joins last too few snapshot periods for a useful rate.

These cases were measured earlier against `ed5bb50`, with a client that polls
every 16 ms, and were not repeated on the newer baseline:

| Radius | Path | Before (ms) | After (ms) | Retransmits |
| ---: | --- | ---: | ---: | ---: |
| 8 | Loopback | 22,216 (21,982–22,335) | 1,044 (1,042–1,061) | 0 → 0 |
| 8 | Loopback, 4 clients 600 ms apart, slowest | 22,666 (22,606–22,719) | 1,050 (1,050–1,054) | 0 → 0 |
| 3 | 30 ms RTT, 2% loss | 8,466 (8,441–8,890) | 896 (889–896) | 8 → 3 |
| 3 | 30 ms RTT, 2 Mbit/s | 8,677 (8,655–8,696) | 815 (813–821) | 0 → 0 |

## Mixed versions

Radius three at 30 ms RTT with a 16 ms client poll. The clean column uses
`c7f7bdf` as the old version and the lossy one `ed5bb50`:

| Server | Client | Clean link (ms) | 2% loss (ms) |
| --- | --- | ---: | ---: |
| Before | Before | 7,020 | 8,466 |
| Before | After | 7,148 | not measured |
| After | Before | 2,593 | 3,051 |

See [delivery revision 7](../adr/authoritative-wire-protocol.md#delivery-revision-7)
for the negotiation. A client that drops frames behind a gap costs the sender
whole repeated runs. In the simulated path of `ReliableLink` with 10% loss, 9%
reordering and 10% ACK loss, such a receiver needed 68 s for 600 frames without
delay. A receiver that holds them needed 7 s. One frame per round trip with a
fixed 150 ms retry would take about 28 s by calculation, so an old client on a
link that bad can stream more slowly than before.

## Contention

`ReliableLink` runs eight peers against an owner with unlimited raw chunks for
three simulated seconds, which exceeds the process budget. Six active peers
received 1,779 or 1,780 fragments each. A peer that never acknowledges received
16, a revision 6 client 195, and every peer kept 20 player snapshots per second.

`WorldReplicationColdChunks` (18 peers, 150 ms RTT, 10% loss) runs on a
virtual clock:

| Milestone | Before (ms) | After (ms) |
| --- | ---: | ---: |
| Slowest first playable | 2,030 | 1,040 |
| Spawn neighborhood | 6,685 | 1,960 |
| Shifted neighborhood | 6,660 | 2,400 |

These two columns were measured on macOS through a test shim that delivers
loopback datagrams synchronously and emulates the `127.0.0.x` sources, which
macOS does not provide.
