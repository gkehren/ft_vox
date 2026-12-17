# WG-J5 / R24: block raster, supplementary windows only

Run `ctest --test-dir build -R '^WorldgenRasterConnectivity$' -V` after
building `test_terrain`, or `python tests/test_worldgen_raster.py build/tests/test_terrain`.
The test runs the analyzer in fresh directories and checks its JSON, not a stored score.

These are the four [hydrology review](worldgen-v4-hydrology.md) local anchors,
1024 × 1024, step 1. Generator 11, Linux Release, 130767a:

| Seed | Center X,Z | Connected/tested |
|---:|---|---:|
| 202607 | -2962,1143 | 7/7 |
| 42 | 797,-514 | 3/3 |
| -54321 | 0,0 | 1/1 |
| 987654 | 1410,-6690 | 2/2 |
| **Pooled links** | | **13/13 (100%)** |

Only active nonterminal links with both endpoints inside the 52-block
margin qualify. The analyzer checks connectivity on the water-level raster,
not just the drainage graph. Each row is a coverage floor: losing eligible
links fails even if the remaining links connect. Zero tested links cannot pass.
These deliberately selected windows are not a population estimate. The original
32 windows still test **zero** links; R24 remains external to that gate.
This supplements, not replaces, TerrainGeneration::testReachConnectivity.
