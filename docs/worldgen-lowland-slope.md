# WG-J9 / R17: exact Plains walkability

Run `ctest --test-dir build -R '^WorldgenLowlandSlope$' -V` with
`test_terrain` built, or `python tests/test_worldgen_lowland.py build/tests/test_terrain`.
The test replays **all 11 unit-stride windows** from the unchanged v4 baseline
into temporary directories. It independently reconstructs the distribution
from the biome and post-erosion height CSV columns. No stored protocol data
is regenerated in place.

The proxy for lowlands is strictly the **Plains center biome** (BIOME_PLAINS),
not every non-ocean cell and not a filter on the slope itself. Exclude the
outer pixel ring. Use the maximum absolute post-erosion height difference
to the four cardinal neighbors, including neighbors of other biomes, as for
the all-land metric. At step 1 this is integer blocks/block. Report the nearest-rank
median of all selected observations, not the median of window medians.
The new relief field `plains_slope_max_delta_step1` is null for coarser grids
or empty populations, never a zero-valued observation.

Linux Release, generator 11 based on 130767a:

| Window | Centers | p50 (blocks/block) |
|---|---:|---:|
| local_s202607_origin | 16,427 | 0 |
| local_s863251_confluence_supp | 11,477 | 0 |
| local_s202607_confluence_supp | 3,485 | 1 |
| Other eight local windows | 0 | unavailable |
| **Pooled** | **31,389** | **0** |

The pooled ≤ 0.5 objective is met, **not** a per-window guarantee: the
202607 confluence exceeds it. Only two seeds contribute, and this result
does not describe all low-altitude biomes. The separate CTest checks the
measurement; the historical target command does not run the replay itself.
