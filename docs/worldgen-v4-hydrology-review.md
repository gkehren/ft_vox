# Hydrology review evidence · #363

> **Historical PR #363 review log.** This document records the Phase E review as it
> stood at the time. The `VisualRegression` references were subsequently re-anchored,
> regenerated and are green (35/35); see [worldgen-v4-final.md](worldgen-v4-final.md)
> §6.4.1 for the resolution.

## CPU

Windows x64, MSVC Release, seed 1337. Same benchmark grid (16² chunks,
stride 31), 100 micro chunks, 500 point queries, 20 maps per case.
Each cell lists nearest-rank p50/p95/p99 in ms, except points in µs.
Map p99 is only the sample maximum. D and E1/E2 are archived Phase D
and initial PR results. R1 overlapped the tail of analysis. R2 through
R4 ran sequentially without other heavy tests. All calls succeeded.

Case | D | E1 | E2 | R1 | R2 | R3 | R4
--- | --- | --- | --- | --- | --- | --- | ---
`micro_chunk_cold` | 1.472/2.095/2.162 | 2.114/3.170/4.077 | 1.432/1.894/2.046 | 2.123/2.890/2.988 | 1.509/1.919/2.196 | 1.458/1.967/2.200 | 1.503/1.976/2.240
`micro_chunk_warm` | 1.391/1.974/2.267 | 2.071/2.899/3.276 | 1.384/1.852/2.040 | 2.005/2.838/3.026 | 1.408/1.891/2.154 | 1.407/1.881/2.156 | 1.401/1.932/2.327
`micro_point_getBiomeAt_cold` | 53.300/76.400/101.600 | 25.700/47.400/57.100 | 23.400/40.400/48.800 | 36.000/60.400/83.900 | 29.900/51.200/98.000 | 29.800/47.100/66.500 | 30.100/47.800/68.200
`micro_point_getBiomeAt_warm` | 5.300/7.000/8.700 | 4.500/6.600/10.300 | 4.400/5.000/5.800 | 5.700/6.900/7.700 | 4.400/5.100/6.700 | 4.400/5.200/7.200 | 4.400/5.500/7.900
`micro_point_getTerrainSample_cold` | 48.100/62.500/69.000 | 29.000/51.800/79.400 | 23.300/38.800/50.800 | 34.500/60.800/88.200 | 29.300/46.400/62.200 | 29.800/46.300/62.700 | 30.200/50.600/73.200
`micro_point_getTerrainSample_warm` | 4.500/5.600/6.800 | 5.700/6.900/13.800 | 4.400/5.000/5.900 | 5.500/6.800/8.900 | 4.400/5.100/5.600 | 4.400/5.100/5.700 | 4.400/5.300/10.300
`stream_chunk_adjacent_pass1_empty_cache` | 1.233/1.700/1.792 | 1.919/2.491/2.902 | 1.303/1.535/1.641 | 1.856/2.295/2.911 | 1.279/1.385/1.554 | 1.277/1.462/1.575 | 1.284/1.435/1.527
`stream_chunk_adjacent_pass2_reused_cache` | 1.295/2.290/4.118 | 2.008/2.688/4.389 | 1.299/1.504/1.628 | 1.913/2.364/6.449 | 1.280/1.414/1.543 | 1.279/1.380/1.512 | 1.280/1.427/1.523
`stream_chunk_dispersed_pass1_empty_cache` | 1.603/2.238/2.499 | 2.160/3.186/4.340 | 1.576/1.985/2.177 | 2.284/3.087/3.533 | 1.544/1.895/2.174 | 1.571/2.157/3.053 | 1.553/1.950/2.064
`stream_chunk_dispersed_pass2_reused_cache` | 1.539/2.148/2.384 | 2.040/2.835/3.479 | 1.569/2.000/2.213 | 2.526/3.423/4.778 | 1.538/1.956/2.751 | 1.538/1.933/2.408 | 1.575/1.970/2.186
`map_biome_256_zoom1.0_dense_cold` | 10.113/12.877/13.650 | 13.317/14.209/14.514 | 10.018/10.696/11.205 | 12.423/14.191/16.430 | 10.091/11.508/12.358 | 10.317/11.262/11.631 | 9.981/10.539/10.619
`map_biome_256_zoom1.0_dense_warm` | 10.058/10.693/10.927 | 12.580/14.270/15.156 | 10.035/10.400/10.432 | 13.284/16.537/18.726 | 9.937/10.498/10.677 | 10.211/12.283/13.503 | 9.933/10.369/10.630
`map_biome_256_zoom0.25_tiled_cold` | 178.192/183.298/185.028 | 195.870/212.206/212.388 | 148.349/156.629/157.753 | 195.657/214.758/231.886 | 149.058/164.963/175.861 | 145.530/151.914/152.232 | 144.847/152.361/154.532
`map_biome_256_zoom0.25_tiled_warm` | 177.652/185.239/186.893 | 187.993/208.801/215.191 | 150.643/159.819/163.792 | 197.411/225.041/230.302 | 152.750/167.185/167.231 | 144.285/151.828/153.334 | 143.969/149.401/158.872
`map_biome_256_zoom0.10_tiled_cold` | 979.112/1014.717/1035.108 | 1082.661/1125.361/1170.954 | 863.765/1237.201/1258.779 | 1054.697/1141.365/1282.365 | 872.326/893.995/906.884 | 828.822/859.968/875.949 | 829.654/849.042/859.316
`map_biome_256_zoom0.10_tiled_warm` | 987.568/1062.310/1116.888 | 1103.345/1153.203/1167.038 | 1005.776/1057.954/1075.260 | 1053.723/1569.277/1647.643 | 872.544/909.866/925.106 | 826.767/846.346/846.658 | 841.809/863.380/872.168
`map_sample_256_zoom1.0_dense_cold` | 15.351/17.956/23.456 | 16.219/17.196/17.274 | 16.988/18.087/18.442 | 13.566/16.731/17.154 | 13.539/14.076/16.005 | 13.595/14.133/16.201 | 13.906/15.332/15.507
`map_sample_256_zoom1.0_dense_warm` | 15.142/16.453/16.664 | 15.601/17.236/17.896 | 16.140/18.410/18.904 | 13.497/13.865/14.121 | 13.594/14.077/14.435 | 13.552/14.409/15.086 | 13.784/14.672/15.935
`map_sample_256_zoom0.10_tiled_cold` | 924.170/984.679/1000.806 | 995.965/1005.346/1010.210 | 1011.114/1067.226/1082.346 | 881.487/916.762/945.255 | 829.908/852.681/852.851 | 834.326/865.079/924.112 | 850.488/880.149/900.264
`map_sample_256_zoom0.10_tiled_warm` | 876.037/966.205/1033.823 | 970.594/1021.522/1028.538 | 1061.146/1190.313/1196.199 | 870.835/899.214/903.181 | 831.519/849.597/857.677 | 835.620/900.299/917.420 | 843.938/868.136/897.234


The 78,088 byte worker cache includes 77,824 bytes for drainage. Dense
and tiled scratch caps are 10,650,240 and 696,960 bytes. No new cache.
The new early rejection bounds transverse distance before expensive
meander evaluation. The upstream walk skips ranks that cannot contribute.

R2–R4 meet all hard limits. R3 dispersed p99 exceeded the 3 ms
soft goal by 0.053 ms. Its p95 was 2.157 ms and the other two p99s
were under 2.18 ms. We retained the two midpoint samples on misses
to avoid choosing receivers from endpoints alone. A full eight-way
height search would multiply that work. Tiled cold p95 was 849–894 ms,
near the earlier 835 ms Phase D result (the separate D run above was
slower). R1 remains sensitive to contention. The terrain suite checks
early and late cancellation, scratch retention and zero fallback pixels.

## Calibration

Old is 9e43834, new is the review revision. Both use the same new analyzer.
The first five seeds and the three held-out seeds use the original macro
and regional grids at the origin. Local grids are 1024² at unit stride,
centered on (−2962,1143), (797,−514), (0,0) and (1410,−6690) respectively.
987654 is an additional regression seed. Raster paths connected on 11/11
old and 13/13 new eligible links. Local windows deliberately target
water features, so their coverage does not estimate world coverage.

Across macro windows the median chain p50/p90 rose from 463/989 to
709/1486 blocks and maximum length from 3344 to 4756. Mean river
coverage rose from 1.51% to 1.98% macro, 0.80% to 1.05% regional
and 2.68% to 3.13% locally. Regional coverage remains below v6 (2.90%).
Making every dry source wet or widening every reach would undermine
the rainfall signal or the distinction between orders.

Major means at least 2000 four-connected river columns at sink stage
within 1.30 nominal radii, roughly a disk of radius 25. This bounds
contamination from inflows but can include adjoining channel aprons.
The graph follows out-of-window outlets too. Area and maximum water
depth distributions below count in-window terminal lakes only. Open
alpine tarns are counted separately. Widened reaches remain links.
Orders are counts from low to high. Both caps are 24, with separate
active-node denominators for catchment and runoff. The 5% target is
for catchment. Flow saturation alone would hide discharge clipping.

Each distribution is p50/p90/p99/max in blocks (area in columns).
Zero-count populations have no quantiles and are shown as NA.
Cut and fill compare structural relief to the final river bed, including
erosion, lake columns and zero contributions. They are proxies for
earthworks, not a pure channel-only delta. Median window cut p90/p99
fell from 15.17/43.00 to 13.69/38.40, but the worst sample rose from
102.48 to 105.48 on the new survey. Fill p99 fell from 7.88 to 7.55
and the worst fill fell from 49.04 to 42.70. Rare cliffs remain possible
between samples. A global least-cost search would lose the local bound.

Version | Seed | Chains | Sea% | Sea+major% | Orders | Tarns | Sinks | AreaCap% | DischargeCap%
--- | --- | --- | --- | --- | --- | --- | --- | --- | ---
old | 1337 | 1003 | 52.144 | 96.31 | 1059/105/69/34 | 31 | 119 | 0.0 | 4.762
old | 42 | 861 | 56.678 | 95.12 | 890/73/40/22 | 23 | 105 | 0.0885 | 3.717
old | 4217 | 907 | 50.386 | 95.15 | 944/91/47/26 | 23 | 122 | 0.0813 | 4.309
old | 863251 | 889 | 56.355 | 95.39 | 935/101/60/18 | 26 | 105 | 0.082 | 3.281
old | 9001 | 1043 | 52.733 | 95.4 | 1065/109/71/48 | 18 | 125 | 0.0705 | 5.43
old | 202607 | 982 | 51.629 | 95.32 | 1021/94/61/33 | 24 | 123 | 0.0751 | 5.03
old | 733199 | 1009 | 52.924 | 94.95 | 1041/111/53/36 | 19 | 129 | 0.0 | 4.307
old | -54321 | 1014 | 53.649 | 95.46 | 1056/107/83/41 | 30 | 118 | 0.0 | 4.626


Version | Seed | Chains | Sea% | Sea+major% | Orders | Tarns | Sinks | AreaCap% | DischargeCap%
--- | --- | --- | --- | --- | --- | --- | --- | --- | ---
new | 1337 | 810 | 52.346 | 94.44 | 956/218/142/88 | 29 | 119 | 0.0657 | 6.106
new | 42 | 707 | 54.314 | 92.64 | 821/174/102/63 | 22 | 103 | 0.0792 | 5.384
new | 4217 | 744 | 48.656 | 93.68 | 905/196/119/70 | 20 | 119 | 0.1419 | 6.104
new | 863251 | 728 | 53.709 | 93.82 | 877/202/116/53 | 26 | 110 | 0.0736 | 5.081
new | 9001 | 841 | 51.13 | 93.82 | 981/219/163/92 | 15 | 123 | 0.2535 | 6.907
new | 202607 | 769 | 49.155 | 94.41 | 930/227/141/84 | 22 | 121 | 0.3327 | 6.321
new | 733199 | 829 | 50.302 | 95.42 | 986/203/146/74 | 17 | 128 | 0.1301 | 5.856
new | -54321 | 800 | 49.125 | 96.12 | 964/233/163/98 | 28 | 119 | 0.0634 | 6.151


### Macro

Version | Seed | River% | Length | Cut | Fill | Area | Depth | Width
--- | --- | --- | --- | --- | --- | --- | --- | ---
old | 1337 | 1.6479 | 469.7/993.1/1648/2558.2 | 6.18/14.49/47.58/84.07 | 0/0/10.31/19.79 | 5372/7837/9732/10618 | 13/16/17/17 | 7.46/12.66/28.26/28.26
old | 42 | 1.1795 | 457.4/944.6/1461.7/2089.5 | 5.54/15.44/45.76/69.45 | 0/0/6.7/25.06 | 3180/7610/8807/9314 | 11/16/17/17 | 7.46/12.66/28.26/28.26
old | 4217 | 1.3565 | 458.6/942/1664/1974.5 | 5.67/15.58/51.15/99.98 | 0/0/7.84/42.7 | 3888/7885/8825/8977 | 12/16/17/17 | 7.46/12.66/27.22/28.26
old | 863251 | 1.3077 | 467.6/984.2/1561.6/1896.9 | 5.41/12.83/32.9/65.4 | 0/0/9.51/33.46 | 3431/7666/8705/10816 | 11/16/17/17 | 7.46/12.66/26.18/28.26
old | 9001 | 1.7563 | 465.2/1170.7/2019.4/2899.7 | 5.55/14.98/43.87/84.58 | 0/0/7.31/14.66 | 4237/8013/10093/10098 | 12/16/17/17 | 7.46/13.7/28.26/28.26
old | 202607 | 1.5137 | 460.4/949.9/1665.3/3343.7 | 5.85/16.8/41.13/69.19 | 0/0/8.78/23.49 | 3742/8073/9624/9843 | 12/16/17/17 | 7.46/12.66/28.26/28.26
old | 733199 | 1.6296 | 457.2/1029.4/1812.4/2270.6 | 5.56/14.66/41.3/102.48 | 0/0/7.92/38.69 | 3181/7776/10397/11104 | 11/16/17/17 | 7.46/12.66/28.26/28.26
old | -54321 | 1.712 | 472.6/1091.5/1711.9/2168.6 | 5.89/15.36/42.14/96.26 | 0/0/7.55/49.04 | 4192/7844/9306/10146 | 13/16/17/17 | 7.46/13.7/28.26/28.26
new | 1337 | 2.0126 | 745.4/1435.6/2159.6/3466 | 6.17/13.96/42.01/79 | 0/0/11.02/25.92 | 4975/7798/9697/10800 | 13/16/17/17 | 7.46/17.86/28.26/28.26
new | 42 | 1.6434 | 670.5/1348.8/1983.8/2587.6 | 5.56/12.79/39.36/94.23 | 0/0/7.13/25.06 | 3006/7915/9587/10163 | 10/16/17/17 | 7.46/17.86/28.26/28.26
new | 4217 | 1.9012 | 697.4/1372.5/2397.9/4756.3 | 5.64/13.68/40.04/100.98 | 0/0/7.84/42.7 | 3891/8176/9061/9327 | 12/16/17/17 | 8.5/17.86/28.26/28.26
new | 863251 | 1.741 | 674.2/1488.2/2279.8/2988.1 | 5.45/11.88/33.09/81.64 | 0/0/7.27/33.46 | 3576/7386/8905/9764 | 12/16/17/17 | 7.46/16.82/28.26/28.26
new | 9001 | 2.2018 | 723.4/1519.4/2485.2/2987.5 | 5.72/13.54/30.32/82.89 | 0/0/8.91/32.71 | 4586/8434/10129/10219 | 13/16/17/17 | 8.5/18.9/28.26/28.26
new | 202607 | 2.066 | 719.9/1482.9/2218.3/2981.6 | 5.67/14.01/38.41/63.97 | 0/0/8.14/39.67 | 4255/8117/9892/10878 | 12/17/17/17 | 8.5/17.86/28.26/28.26
new | 733199 | 2.1362 | 688.9/1534.8/2100.7/3011.5 | 5.62/13.7/37.83/105.48 | 0/0/7.02/32.95 | 3909/7967/10041/10529 | 12/16/17/17 | 7.46/17.86/28.26/28.26
new | -54321 | 2.1591 | 738.7/1489.7/2145.9/2577.7 | 6.18/14.31/38.39/78.16 | 0/0/5.92/23.92 | 4834/8174/9461/9523 | 13/16/17/17 | 8.5/18.9/28.26/28.26


### Regional

Version | Seed | River% | Length | Cut | Fill | Area | Depth | Width
--- | --- | --- | --- | --- | --- | --- | --- | ---
old | 1337 | 0.0504 | 402.2/464.6/464.6/464.6 | 4.52/8.56/9.9/9.9 | 0/0/0/0 | NA | NA | 6.42/6.42/6.42/6.42
old | 42 | 2.095 | 594.3/1330.7/1627.5/1627.5 | 7.06/31.46/63.6/77.06 | 0/0/9.19/20.32 | 2684/9314/9314/9314 | 10/17/17/17 | 7.46/12.66/28.26/28.26
old | 4217 | 0.2014 | 440.8/487.6/498/498 | 3.7/5.72/7.11/7.28 | 0/0/2.59/4.29 | NA | NA | 6.42/7.46/8.5/8.5
old | 863251 | 0.0366 | 418.4/463.9/463.9/463.9 | 2.94/4.46/5.35/5.35 | 0/0/0/0 | NA | NA | 6.42/9.54/9.54/9.54
old | 9001 | 0.5463 | 413.4/801.2/864.9/864.9 | 5.16/10.47/14.89/22.03 | 0/0/0.88/3.99 | 3371/5887/5887/5887 | 11/14/14/14 | 7.46/13.7/13.7/13.7
old | 202607 | 0.4929 | 333.2/760.2/926.6/926.6 | 4.37/9.62/18.32/23.29 | 0/0/26.89/34.79 | 941/7133/7133/7133 | 7/15/15/15 | 6.42/10.58/10.58/10.58
old | 733199 | 1.0391 | 450.9/970.9/1699/1699 | 5.2/23.7/67.66/91.32 | 0/0.91/11.22/15.04 | 706/1041/1041/1041 | 6/7/7/7 | 6.42/11.62/12.66/12.66
old | -54321 | 1.9073 | 501.9/948.7/1091.5/1091.5 | 8.92/22.44/45.55/79.64 | 0/0/9.67/22.98 | 2009/7719/7719/7719 | 9/16/16/16 | 6.42/12.66/17.86/17.86
new | 1337 | 0.0763 | 402.2/683.7/683.7/683.7 | 3.86/6.99/9.4/9.4 | 0/0/2.94/2.94 | NA | NA | 6.42/11.62/11.62/11.62
new | 42 | 2.5497 | 951.2/1861/1931.3/1931.3 | 7.59/20.04/55.95/58.37 | 0/0/9.07/22.31 | 1089/9155/9155/9155 | 7/17/17/17 | 8.5/20.98/28.26/28.26
new | 4217 | 0.2869 | 440.8/1060.9/1060.9/1060.9 | 4.21/6.54/10.81/11.28 | 0/0/0/0 | NA | NA | 8.5/13.7/14.74/14.74
new | 863251 | 0.0824 | 301.7/625.8/625.8/625.8 | 3.26/5.51/6.96/6.96 | 0/0/0/0 | NA | NA | 6.42/14.74/14.74/14.74
new | 9001 | 0.7751 | 413.4/1054.8/1141.4/1141.4 | 5.66/11.5/17.16/22.03 | 0/0/0.36/3.99 | 1546/8189/8189/8189 | 8/17/17/17 | 7.46/14.74/23.06/23.06
new | 202607 | 0.9338 | 444.9/1361.7/1517.8/1517.8 | 4.62/9.58/17.13/23.29 | 0/0/22.29/34.79 | 602/2010/2010/2010 | 6/9/9/9 | 7.46/10.58/14.74/14.74
new | 733199 | 1.178 | 698.4/1425/3011.5/3011.5 | 4.26/14.2/37.3/44.92 | 0/0/8.73/13.96 | 496/3913/3913/3913 | 5/12/12/12 | 7.46/12.66/18.9/18.9
new | -54321 | 2.5162 | 667.3/1066.9/1176.3/1176.3 | 7.26/19.14/42.45/59.32 | 0/0/14.03/24.64 | 5190/7838/7838/7838 | 13/16/16/16 | 7.46/14.74/20.98/20.98


### Local

Version | Seed | River% | Length | Cut | Fill | Area | Depth | Width
--- | --- | --- | --- | --- | --- | --- | --- | ---
old | 202607 | 4.0534 | 536.1/1042.2/1081.1/1081.1 | 5.23/10.54/23.47/26.54 | 0/0/1.19/3.63 | NA | NA | 8.5/17.86/22.02/22.02
old | 42 | 1.9655 | 427.3/445/445/445 | 6.59/13.28/21.94/24.53 | 0/0.02/14.65/27.01 | 5678/6585/6585/6585 | 14/15/15/15 | 7.46/13.7/13.7/13.7
old | -54321 | 3.7483 | 501.9/780.1/780.1/780.1 | 10.58/27.53/43.87/55.18 | 0/0/0/2.96 | 6428/7719/7719/7719 | 15/16/16/16 | 8.5/17.86/17.86/17.86
old | 987654 | 0.967 | 432.6/457.3/457.3/457.3 | 5.58/24.23/38.83/40.53 | 0/0/0/0 | NA | NA | 8.5/13.7/13.7/13.7
new | 202607 | 4.1204 | 483.7/1081.1/1180.6/1180.6 | 4.95/10.17/23.13/27.89 | 0/0/2.59/7.69 | NA | NA | 7.46/16.82/26.18/26.18
new | 42 | 2.7316 | 349.9/951.2/951.2/951.2 | 6.97/14.15/19.37/23.21 | 0/0/9.57/27.01 | 6353/7010/7010/7010 | 15/15/15/15 | 8.5/12.66/13.7/13.7
new | -54321 | 4.1396 | 834.2/954.6/954.6/954.6 | 9.63/20.95/43.53/60.93 | 0/0/2.68/5.98 | 7352/7838/7838/7838 | 15/16/16/16 | 9.54/20.98/20.98/20.98
new | 987654 | 1.5192 | 432.6/802/802/802 | 7.74/27.93/41.08/43.29 | 0/0/0/0 | NA | NA | 7.46/25.14/25.14/25.14


## Cost breakdown

A temporary instrumented Release build timed the analyzer at seed 1337,
center (0,0), size 256, step 10. Three runs used steady-clock scopes.
These inclusive times overlap and include analyzer queries. The full
suite was running, so these explain cost structure only. Use R2–R4
above for acceptance.

Scope | Median total ms | Calls
--- | ---: | ---:
Uncached route | 0.146 | 124
Outer accumulation including nested routing | 0.078 | 78
Fit reach | 0.038 | 13
Shape rivers including graph queries | 53.376 | 403
Calculate terrain heights | 554.647 | 403

6,169 of 6,293 route requests hit the cache. Only 78 of 369 full
node requests required accumulation. Recomputing a winning midpoint
in the three-way fit costs at most one extra height per fitted link.
Adding another persistent cache to save this work looks unwarranted.
Replacing just the coast expression with the v6 formula gave 498.577 ms
for 404 height passes (range 495.578–529.904, versus 536.053–583.773).
The ~56 ms difference includes changed sampling and machine load.
The raster loop and terrain composition dominate this workload.

## Regression scope

The voxel audit traversed 32 reaches (27 unique seed/cell links),
including 10 independent arm searches, five mouth arrivals and eight
terminal arrivals. An extra seed supplies an asymmetric confluence
with different incoming stages. Tests require a flowing high tarn,
frozen and thawed intervals, descending fluid overlap, sealed beds and
supported shores. The split check constrains opposite sides in the
fully developed bar interval. It does not certify every possible
overlap or exclude a path through nearby ocean water outside that band.

All eight MSVC x64 Release anchor positions remain. Relative to 9e43834,
three chunk hashes changed (river steps, badlands and coastal highland),
one point hash changed (badlands), and seven drainage hashes changed
(all except river steps). All geography hashes stayed fixed. Three more
junctions exercise replay across reset and seed interleaving. The
ecology bank and cliff transects follow the new incisions. The swimming,
drop, mob, ice spike and deep ocean tests select sites satisfying their
original preconditions. Kelp needs 5–24 blocks, coral 4–16 in reefs,
and seagrass 1–12 in unfrozen water.

## Matched drainage maps and Vulkan views

The first four pairs are drainage maps. Remaining rows use identical
cameras from the opt-in hydrology gallery on the RTX 4070 Ti with
validation disabled. Labels identify the target area. Routes can move
out of frame. Surface views alone cannot verify submerged plants.

Site | Initial | Review
--- | --- | ---
Macro | [old](images/worldgen-v4-hydrology/review/old-macro.png) | [new](images/worldgen-v4-hydrology/review/new-macro.png)
Delta | [old](images/worldgen-v4-hydrology/review/old-delta.png) | [new](images/worldgen-v4-hydrology/review/new-delta.png)
Basin | [old](images/worldgen-v4-hydrology/review/old-basin.png) | [new](images/worldgen-v4-hydrology/review/new-basin.png)
Held-Out | [old](images/worldgen-v4-hydrology/review/old-held-out.png) | [new](images/worldgen-v4-hydrology/review/new-held-out.png)
Alpine Source | [old](images/worldgen-v4-hydrology/review/old-alpine_source.png) | [new](images/worldgen-v4-hydrology/review/new-alpine_source.png)
Closed Basin | [old](images/worldgen-v4-hydrology/review/old-closed_basin.png) | [new](images/worldgen-v4-hydrology/review/new-closed_basin.png)
Deep Ocean | [old](images/worldgen-v4-hydrology/review/old-deep_ocean.png) | [new](images/worldgen-v4-hydrology/review/new-deep_ocean.png)
Estuary | [old](images/worldgen-v4-hydrology/review/old-estuary.png) | [new](images/worldgen-v4-hydrology/review/new-estuary.png)
Frozen Falls | [old](images/worldgen-v4-hydrology/review/old-frozen_falls.png) | [new](images/worldgen-v4-hydrology/review/new-frozen_falls.png)
Ice | [old](images/worldgen-v4-hydrology/review/old-ice.png) | [new](images/worldgen-v4-hydrology/review/new-ice.png)
Meanders | [old](images/worldgen-v4-hydrology/review/old-meanders.png) | [new](images/worldgen-v4-hydrology/review/new-meanders.png)
Reef | [old](images/worldgen-v4-hydrology/review/old-reef.png) | [new](images/worldgen-v4-hydrology/review/new-reef.png)
Regional Lake | [old](images/worldgen-v4-hydrology/review/old-regional_lake.png) | [new](images/worldgen-v4-hydrology/review/new-regional_lake.png)
Rocky Coast | [old](images/worldgen-v4-hydrology/review/old-rocky_coast.png) | [new](images/worldgen-v4-hydrology/review/new-rocky_coast.png)
Torrent | [old](images/worldgen-v4-hydrology/review/old-torrent.png) | [new](images/worldgen-v4-hydrology/review/new-torrent.png)
Tributaries | [old](images/worldgen-v4-hydrology/review/old-tributaries.png) | [new](images/worldgen-v4-hydrology/review/new-tributaries.png)

## First playable terrain

The temporary Phase C probe starts at entry to main and ends immediately
after the first successful submit and present with an active simulation,
neither pause mode and a positive indirect draw count. This excludes
process creation and does not wait for scan-out. The same client and
probe used the Phase D terrain sources from 68aa77f or the revised v7
sources. Each launch used --seed, a 25-chunk bootstrap, 512-block view
and 16 workers. The isolated series alternated versions within each
seed, reversing the order for the middle pass. Each cell lists all
three times in ms. Preliminary launches overlapped other work.

Seed | v6 preliminary | v7 preliminary | v6 isolated | v7 isolated | Median change ms
--- | --- | --- | --- | --- | ---:
1337 | 896.1 / 703.2 / 727.3 | 879.5 / 771.2 / 794.5 | 1331.4 / 703.1 / 677.6 | 1243.8 / 755.7 / 689.9 | +52.6
42 | 758.7 / 725.9 / 751.8 | 831.5 / 773.5 / 798.3 | 728.5 / 727.0 / 715.1 | 714.5 / 733.1 / 748.6 | +6.1
863251 | 703.7 / 709.2 / 698.2 | 798.3 / 778.1 / 785.5 | 673.7 / 676.0 / 678.4 | 659.1 / 675.8 / 666.2 | -9.8

Seed 1337 regressed 7.5% at the median, with both initial launches
over 1.2 s. Seed 42 changed by less than 1%, and 863251 improved.
Three repeats do not establish a general startup regression. Visible
terrain differs by seed and generator, with 355→376, 603→603 and
268→183 indirect commands respectively.

## Steady streaming

RTX 4070 Ti, validation off, immediate presentation, 2 s warmup,
15 s per flight. Times in ms. Compare with the [initial flights](worldgen-v4-hydrology.md#streaming)
which had concurrent terrain testing.

Seed | Terrain/mesh mean | Frame p95/p99 | GPU mean/p95 | Arena peak bytes | Frames >33.3 ms | Pool rejects/staging failures
--- | --- | --- | --- | ---: | ---: | ---
1337 | 1.14454/1.44525 | 2.3644/2.5856 | 0.905719/1.12534 | 162244088 | 0 | 0/0
42 | 1.8167/2.08816 | 3.4016/3.7441 | 1.3659/1.69386 | 292526504 | 0 | 0/0
863251 | 1.129/1.47591 | 2.0671/2.3267 | 0.76819/0.958112 | 132099856 | 0 | 0/0

## Local validation

The Release build completed for the full solution, including the game,
server, headless runner, analyzer and visual harness. The separate
FT_VOX_GRAPHICS=OFF build compiled the server, runner and terrain and
analyzer tests. CoreIncludeGuard, TerrainGeneration, WorldgenAnalyzer,
WorldgenComparator, WorldgenGeography, WorldgenRelief and HeadlessSmoke
passed there. The Python comparator passed 23 tests. All 40 analysis
windows passed schema validation with protocol metadata supplied.

The full Release CTest run exposed four stale terrain fixtures in
VoxelWorld, PlayerSessions, ServerHost and StreamOptHelpers. After
relocating those fixtures, the rerun excluding VisualRegression passed
77 tests and skipped VulkanValidationErrorReporting and PostResizeFormats.
The final terrain checks also passed independently after adding vertical
waterfall and isolated pocket assertions. The opt-in Vulkan gallery
rendered all 12 camera pairs.

<details><summary>Passing CTest cases</summary>

- ServerSupervisor, ServerAdministration, ServerRoles, GameplayLoop, ServerRestart
- EngineReload, GameUiStyle, MultiplayerSoak, ServerLifecycle, ServerMigration
- WorldReplicationClientTick, WorldReplication, ServerHost, HeadlessRunner, MeshUploadLifecycle
- MobVulkanRender, VulkanResourceSmoke, PlayerSessions, WorldReplicationColdChunks, WorldPersistence
- ActorInteractions, MultiplayerClosure, MobRealTerrain, GameSimulation, MeshArena
- BiomeMapGeneration, PassiveMobs, HeadlessMultiplayer, WorldCheckpoint, WorldgenAnalyzer
- PlayerStreaming, ChunkLifecycle, NetworkIntegrationTest, EntityReplication, VoxelActions
- RenderHelpers, WorldSave, RenderBridge, MobTextures, IndirectDrawEmit
- StreamOptHelpers, UdpTransport, DebugUiCore, ProfilerWorkerConsistency, MultiplayerJoin
- HeadlessSmoke, GpuWorkflowTrustGuard, WorldgenRelief, CoreIncludeGuard, CoreContracts
- WorldgenGeography, VisualLookDefaults, MeshFaceKey, MeshResultPool, GameUiInteraction
- HeadlessDeps, UiShell, VisualImageMetrics, GameUiComponents, PlayerPhysics
- GameUiDrawList, MultiplayerIntents, MultiplayerUi, InputRouting, VoxelPool
- WorkloadTelemetry, FramePacing, Items, GpuProfile, GraphicsSettings
- BorderPool, AutoExposure, WireProtocol, WorkloadTelemetryDisabled, WorldgenComparator
- VoxelWorld, TerrainGeneration

</details>

**VisualRegression failed.** The same 30 scenes missed the committed
references with both 9e43834 and the revised terrain. No thresholds or
reference images changed. The largest increase was water_shore, which
needs visual review before accepting a new baseline. A shared failure
list does not establish visual equivalence. Mean absolute differences
below are against the reference, not directly between revisions.

Scene | Initial | Review
--- | ---: | ---:
noon_terrain | 0.234684 | 0.234684
cascade_transition | 0.147778 | 0.147778
cave_emissive | 0.079538 | 0.079538
water_shore | 0.138000 | 0.248274
sunset | 0.361724 | 0.361724
midnight | 0.059776 | 0.059776
mob_lighting | 0.200518 | 0.200518
item_entities | 0.253870 | 0.253870
item_population | 0.231341 | 0.231341
item_max_population | 0.211010 | 0.211010
underwater | 0.088996 | 0.088976
auto_exposure_noon | 0.229900 | 0.229900
auto_exposure_cave | 0.030453 | 0.030453
underwater_deep | 0.188940 | 0.189258
aa_silhouette | 0.230607 | 0.230607
aa_silhouette_off | 0.234938 | 0.234938
aa_closeup | 0.097855 | 0.097855
aa_closeup_off | 0.100778 | 0.100778
water_shallow_grazing | 0.138914 | 0.148912
water_deep_horizon | 0.088499 | 0.088211
water_cave_pool | 0.069990 | 0.069990
water_cave_lava | 0.100507 | 0.100507
cave_basin | 0.539596 | 0.559614
fog_frost_dawn | 0.138146 | 0.138146
fog_dry_sunset | 0.473955 | 0.473955
river_steps | 0.400112 | 0.400563
river_lake | 0.548605 | 0.548605
river_confluence | 0.258184 | 0.258677
river_mouth | 0.512651 | 0.512651
water_flight | 0.014345 | 0.013950

## Final review pass (P2-01..P3-02)

### P2-01 — Extreme earthworks inspection & adaptive routing fix

Inspection across the 8 macro windows (`256x256`, stride 64), 8 regional windows (`256x256`, stride 8), and 4 local windows (`1024x1024`, stride 1) showed that natural thermal erosion (`natEro`) contributes at most `0.17` blocks at extreme sites; the largest deltas are channel-driven (`chanDelta`). Inspecting the top 12 cuts and top 12 fills revealed three artifacts where `Drainage::route()` (`src/Chunk/Drainage.hpp`) evaluated only the `low` and `gentle` neighbor candidates:

- Cut #2 prior (`seed=4217`, `(256,-4736)`, node `(0,-15)`): chose `low` `(1,-1)` (`cost=119.20`, `cut=100.98`), missing valid neighbor `[2] (0,1)` (`cost=6.75`).
- Cut #9 prior (`seed=-54321`, `(384,2048)`): chose `low` (`cost=67.95`, `cut=78.16`), missing valid neighbor `[0]` (`cost=13.40`).
- Fill #1 prior (`seed=4217`, `(-3712,5632)`, node `(-12,17)`): chose `low` `(-1,1)` (`cost=37.93`, `fill=42.70`), creating a 42-block aqueduct at `t=0.10`, missing valid neighbor `[3] (0,-1)` (`cost=12.76`).

`Drainage::route()` now tracks `validMask`/`validCount` across the 8 neighbors and adaptively samples the remaining valid downhill neighbors only when `validCount > 2 && bestCost > 35.f` (zero extra height queries otherwise). After this change:

- The two artificial ridge cuts (`(256,-4736)` and `(384,2048)`) and the `42.70`-block aqueduct (`(-3712,5632)`) are eliminated.
- Remaining top cuts (`#1` `105.48` at `seed=733199 (960,4032)`, `#2` `94.23` at `seed=42 (-7296,6592)`) occur at nodes with only 1 valid downhill neighbor; Vulkan inspection confirms a steep mountain canyon / cliff outlet rather than a routing mistake.
- Remaining top fill (`#1` `39.67` at `seed=202607 (5888,3136)`, node `(18,10)`) is a localized valley crossing where the chosen neighbor `[3] (0,-1)` scored `cost=1.63` at the midpoint while adjacent sub-cells dip to `rel=74.33` under water surface `116`.
- Across the 8 macro seeds after the fix: length `p50/p90/max` medians `710.5 / 1486.15 / 2987.8` (global max `4756.3`), sea+connected-lake arrivals `92.25%–95.87%`, active catchment cap saturation `0.063%–0.332%`, cut `p90/p99/max` medians `13.67 / 38.53` (max `105.48`), fill `p99/max` `7.20 / 39.67`.
- `test_terrain --analyze-perf --seed 1337`: `micro_chunk_cold p50=1.628 ms`, `micro_chunk_warm p50=1.509 ms`, `dispersed_pass1 p95/p99=2.358 / 2.721 ms`, `map_biome_256_zoom0.10_tiled_cold p95=1035.075 ms`, `worldgen_cache=78088` bytes (all within hard limits).

### P2-02 — VisualRegression qualification (`main` vs `9e43834` vs PR #363)

Running `ft_vox_visual_tests` under identical hardware/driver settings (RTX 4070 Ti, Vulkan 1.4.357, `640x360`) on `main` (`68aa77f`), `9e43834`, and revised PR #363 yields 31 failures on `main` and 32 on `9e43834` / `edce860` / revised PR #363:

- 29 reference mismatches + 2 exceptions (`water_shore`, `water_shallow_grazing` failing with `no usable shore crossing` on `main`, resolved by PR #363 coastlines) already failed on `main`.
- `water_flight` (`seed=863251`, `cam=(64,112,40)`, `groundY=21`, `biome=Ocean`) is the only scene moving from `PASS` on `main` to `FAIL` (`mean_abs=0.014345` initial -> `0.013950` revised) due to ocean bathymetry changes.
- `water_shore` (`cam=(11492,74,16)`, `groundY=61`, `biome=River`) and `water_shallow_grazing` (`cam=(11501,65.4,16)`, `groundY=58`, `biome=River`): `findShoreCrossing()` relocated dynamically to a different River bank between `9e43834` (`0.138000` / `0.138914`) and `edce860` (`0.248274` / `0.148912`); no renderer defect is involved.
- `cave_basin` (`(504.5,36.5,14.5)`, `groundY=38`, `water=64`, `biome=Ocean`): already underwater on `main` (`0.452228`), deepened further (`0.539596` -> `0.559614`).
- Historical v3 river fixtures (`seed=1337`): `river_steps` `(464,79,-232)` (`groundY=28 Ocean`), `river_lake` `(45,111,78)` (`groundY=62 Beach`), `river_confluence` `(463,110,-217)` (`groundY=28 Ocean`), `river_mouth` `(-2204,104,-1594)` (`groundY=83 Snowy Taiga`) no longer sit on their v3 landforms; v7 already exercises those features in the opt-in hydrology camera pairs (`frozen_falls`, `regional_lake`, `tributaries`, `estuary`, 12/12 passing). Committed reference PNGs and tolerances were left untouched pending explicit approval.

### P2-03 — Estuary branch connectivity hardening

`worldgen::ReachCorridor` in `src/Chunk/Drainage.hpp` shares the exact corridor frame, fan projection, split/rejoin envelope, and arm separation bounds with `TerrainGenerator::shapeRivers()`. `tests/test_terrain.cpp::traceReachArm()` now enforces arm separation (`armsSeparated`) and longitudinal/transverse corridor bounds on both arms independently, preventing detours through the opposite arm or open ocean. `testEstuaryConnectivityRules()` verifies all 7 synthetic scenarios (both continuous, left break, right break, opposite-arm detour blocked, ocean detour blocked, asymmetric continuous arms, and vertical waterfall discontinuity failing). Real local terrain connectivity preserves 100% continuity (`33` reaches, `5` mouths, `28` unique links, `10` arms, `8` basin arrivals).

### P3-02 & P3-01 — Lake measurement failure separation and v3 validator cross-checks

- `tests/WorldgenAnalyzer.*` (`measureLake`, `HydrologyMetrics`, `formatReportJson`, `formatReportMarkdown`): `LakeMeasurement` replaces `{0, 0}` on failure (`succeeded`, `empty`, `failed`); failed canonical queries increment `lakeMeasurementsFailed` / `chainsToUnmeasuredLake` without entering `lake_area`/`lake_depth` quantiles. `chain_reaching_ocean_or_connected_lake_pct` and Python `connected_lake_ge_2000_pct` are withheld as unavailable when `chains_to_unmeasured_lake > 0`, while genuinely empty basins remain distinguishable. Covered by `testLakeMeasurementSeparation()`.
- `tests/worldgen_analyzer.py` & `tests/test_worldgen_comparator.py`: `_validate_window()` (`schema_version == 3`) now cross-checks `active_flow_saturation` against `flow_histogram_active` (`sum == active_nodes`, `saturated_count == histogram[cap-1]`, percentage within tolerance), `nominal_width_blocks.count == active_links`, `lake_area` vs `lake_depth` vs `inland_terminal_lakes` accounting (`measured + unmeasured == inland_terminal_lakes`), `open_tarns <= active_links`, valid empty distributions (`count == 0`, `defined == false`), and chain arrival consistency while preserving v2 report compatibility. Covered by `test_p3_01_v3_hydrology_cross_validation()` (24 comparator tests passing).

## Phase E test, tooling & benchmark finalization

### P2-01 — Updated hydrological visual fixtures & `water_flight` verification

Replaced the four obsolete v3 river scenes on `seed=1337` in `tests/test_visual_regression.cpp` with the validated v7 hydrology viewpoints (`dayTime=0.38`, `time=7`), enforcing geographic preconditions before chunk generation and daytime sky/water visual invariants after rendering:

- `river_steps`: `seed=-54321`, `cam=(331,129,588)`, `yaw=135`, `pitch=-37`, `radius=10` — verifies `>= 15` elevated river columns with `>= 12` blocks water drop in view.
- `river_lake`: `seed=42`, `cam=(797,164,-610)`, `yaw=90`, `pitch=-43`, `radius=12` — verifies `>= 40` continental lake columns (`waterLevel > SEA_LEVEL`, depth `> 2`).
- `river_confluence`: `seed=1337`, `cam=(3019,211,3304)`, `yaw=90`, `pitch=-73`, `radius=12` — verifies an active drainage node receiving `>= 2` active inflows and `>= 20` wet elevated river columns in frame.
- `river_mouth`: `seed=202607`, `cam=(-2868,138,1126)`, `yaw=170`, `pitch=-39`, `radius=12` — verifies an active river reach terminating at an ocean outlet plus freshwater-to-sea columns (`>= 15` river, `>= 30` ocean).
- `water_flight`: `seed=863251`, `cam=(64,112,40)` (`findDeepWaterColumn`), `yaw=180`, `pitch=-38`, `radius=10` — verifies ocean submergence across the forward flight corridor, seafloor visibility (`maxRowLuma - minRowLuma > 1.5`), blue water dominance, and optical continuity (`maxRowStep < 4.0`). Side-by-side comparison against the `main` golden (`mean_abs=0.013950`, `rms=0.030258`, `hot=0.104518`) shows shifted deeper seabed terraces under absorption without cutoff seams or renderer defects.

Targeted `ft_vox_visual_tests` passed all preconditions and visual invariants on all 5 scenes (`river_steps`: `mean_abs=0.323476`, `river_lake`: `0.243965`, `river_confluence`: `0.272564`, `river_mouth`: `0.225185`, `water_flight`: `0.013950` vs obsolete references). Proposed candidate references are staged for visual approval in `docs/images/worldgen-v4-hydrology/proposed-references/` without altering `tests/visual-references/*.png`, thresholds, or the 31 historical unrelated failures.

### P3-01 — Truncated drainage chain validation

Removed the false assumption in `tests/worldgen_analyzer.py` (`_validate_window`) that a non-truncated longest chain (measured in blocks) implies zero truncated chains (bounded by hop count). Added `truncatedChains` / `"truncated_chains"` serialization in `tests/WorldgenAnalyzer.*`, cross-checking `ocean_pct + inland_pct` against `(active_chains - truncated_chains) / active_chains` and checking `truncated_chains == 0` consistency with `longest_chain.truncated` when `truncated_chains` is present, while keeping historical v2 and v3 reports without `truncated_chains` valid. Added all 5 required positive/negative scenarios in `tests/test_worldgen_comparator.py::test_p3_01_v3_hydrology_cross_validation()` (24/24 tests passing).

### P3-02 — Synthetic adaptive routing tests (`testRoutingAndReplay`)

Added synthetic midpoint-counting fixtures in `tests/test_worldgen_analyzer.cpp::testRoutingAndReplay()` with drainage caches reset between cases:

- **Case A (fallback triggered):** three downhill exits with `low (1,0)` and `gentle (0,-1)` above threshold `35` -> adaptive search probes third valid exit `(0,1)` and selects it (`midpointQueries == 3`).
- **Case B1/B2 (no wasted probes):** `low <= 35` or `gentle <= 35` -> keeps winning shortlisted exit without sampling the third candidate (`midpointQueries == 2`).
- **Case C (graph guards preserved):** crossing-diagonal `(1,1)` and uphill `(-1,0)` have near-zero midpoint cost -> never probed or chosen under adaptive fallback (`forbiddenQueried == false`, `midpointQueries == 3`).

### P3-03 — Additional CPU benchmark campaigns (`efc66e9` / `test_terrain --analyze-perf --seed 1337`)

Two additional isolated MSVC Release runs (Run 2 and Run 3) ran sequentially without concurrent workloads alongside the prior Run 1:

Metric | Soft goal | Hard limit | Run 1 | Run 2 | Run 3
---|---:|---:|---:|---:|---:
`micro_chunk_cold` p50 (ms) | 1.85 | 2.25 | 1.628 | 1.467 | 1.591
`micro_chunk_warm` p50 (ms) | 1.75 | 2.10 | 1.509 | 1.447 | 1.527
`stream_chunk_dispersed_pass1` p95 (ms) | 2.50 | 3.10 | 2.358 | 2.131 | 2.103
`stream_chunk_dispersed_pass1` p99 (ms) | 3.00 | 3.75 | 2.721 | 2.562 | 2.448
`map_biome_256_zoom1.0_dense_cold` p50 (ms) | — | — | — | 10.500 | 10.644
`map_biome_256_zoom0.25_tiled_cold` p95 (ms) | — | — | — | 173.212 | 176.641
`map_biome_256_zoom0.10_tiled_cold` p95 (ms) | 950 | 1250 | 1035.075 | 985.737 | 978.577
`map_biome_256_zoom0.10_tiled_warm` p95 (ms) | — | — | — | 985.441 | 1012.285
`worldgen_cache` per worker (bytes) | 262144 | 524288 | 78088 | 78088 | 78088

Every hard limit, soft chunk target, and soft streaming target is met across all three campaigns, with `0` fallback pixels across all dense and tiled map runs (`16.44 MiB` / `16.43 MiB` peak RSS) and passing cancellation reactivity in `TerrainGeneration`. `map_biome_256_zoom0.10_tiled_cold` p95 sits between `978.6` and `1035.1 ms` (median `985.7 ms`, `+3.0%` to `+9.0%` over the `950 ms` soft target while `215–271 ms` under the `1250 ms` hard limit) due to adaptive midpoint evaluations along steep tiled cells; this tradeoff is retained because it eliminates synthetic ridge cuts and aqueducts without touching production caching or hard performance bounds.

### Remaining limitations & test status

- Updated visual fixtures pass all preconditions and visual invariants, while their five reference comparisons still mismatch the committed goldens (`tests/visual-references/`) until the proposed images in `docs/images/worldgen-v4-hydrology/proposed-references/` are reviewed and approved.
- 31 pre-existing unrelated `VisualRegression` mismatches from `main` (`68aa77f`) remain outside PR #363's scope.
- `TerrainGeneration` (`86.76 s`), `WorldgenAnalyzer` (`1.64 s`), `WorldgenComparator` (`0.29 s`), `WorldgenGeography` (`0.13 s`), `WorldgenRelief` (`0.12 s`), and `test_worldgen_comparator.py` (`24/24`) all passed locally.
