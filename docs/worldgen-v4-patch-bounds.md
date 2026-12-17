# WG-J4 — patch-area bounds (#369)

Supplementary diagnostic, not a replacement for the historical gate. Reproduce
from a Release test_terrain executable (generator 11, source 130767a):

```sh
python tests/worldgen_analyzer.py patch-bounds --exe build/tests/test_terrain --halo-dir out/patch-halos > bounds.json
python tests/test_worldgen_patch_bounds.py
```

Omit `--exe` to replay the same CSVs. Use an empty, separate directory for
capture. The eight fixed and held-out origin grids retain the original 256²
core at step 8. Expand by 64 samples (512 blocks) per side, once, to 384²;
never chase a patch indefinitely or change the 32 baseline windows.

Each non-ocean core sample votes for the **whole** area of its equal-biome
four-connected component, including halo, at 64 blocks²/sample. Exclude Ocean,
Frozen Ocean and Coral Reef, not rivers. Halo-only samples have zero voting
weight. This estimates the patch seen at a uniformly selected land location,
not a uniformly selected patch. The raster can miss sub-step connections.

A component touching the outer edge contributes its observed area to the
lower bound and +infinity to the upper bound. Even if two such pieces connect
outside, neither can shrink. An enclosed component contributes the same
exact raster area to both. Nearest-rank quantiles and medians are monotonic,
so evaluating both endpoints brackets the unknown statistic without dropping
large clipped patches. Null upper means unbounded (empty populations have
both bounds null). Only cores with ≥50% land enter each cohort median.

[Generator 11 report](worldgen-v4-patch-bounds.json), areas in blocks²:

| Cohort | Eligible | Median window p50 | Median window p90 |
|---|---:|---:|---:|
| Fixed | 2/5 | ≥630,432 | ≥1,175,904 |
| Held out | 3/3 | 283,648 | ≥775,744 |

All eight core land percentages match the frozen v4 baseline to four decimals.
Both lower bounds exceed 1,000 / 15,000 respectively in each cohort. This
supports those minima for this area-weighted estimator; it does not identify
all exact quantiles, remove censoring, establish population-wide prevalence,
or amend the approved R9/R10 deferral and its independent regression guards.
