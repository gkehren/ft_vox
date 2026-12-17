# WG-J6 follow-up: distance and CPU windows (#374, partial)

Use a fresh process for each distance, keeping build, settings, seed and route
constant. Repeat the matrix with seed 1337. Example (after a graphics build):

```sh
for d in 256 512 1024; do
    ./ft_vox --seed 42 --benchmark 60 --benchmark-warmup 0 --benchmark-view-distance "$d"
done
./ft_vox --seed 42 --benchmark 60 --benchmark-warmup 0 --benchmark-view-switch 1024
```

The static option sets the starting distance before pool sizing and world
initialization. It accepts 64–1024 blocks, requires a benchmark and excludes
the scripted switch. The existing switch still starts from the default and
fires at 25% of measurement. The near range remains 192, clamped to the far
range. The report's ViewDist is the initial distance.

Only measured frames are split; world setup, reload and warmup are excluded.
Static runs start in **initial**. Dynamic runs report **pre-switch**, then
**transition** from the applied switch. At the target distance the **settled
candidate** starts after one second of observations with resident chunks and
empty pending load/gen/mesh/light queues. Subsequent spikes stay in the tail.
Inspect its frame count and queue peaks before drawing conclusions. A moving
route may never settle; unavailable is not zero cost. This heuristic does not
prove all uploads completed or the full target footprint is resident.

Each window reports frame p95/p99, chunk, draw, indirect and queue peaks and
LOD worker totals. These are not GPU windows: delayed GPU timestamps must be
attributed by originating frame, not readback time. GPU and arena summaries
remain whole-run. No new hardware evidence, LOD geometry savings or visual
boundary captures are provided here. No thresholds change and the GPU and
memory overruns remain open pending fixes or quantified maintainer decisions.
