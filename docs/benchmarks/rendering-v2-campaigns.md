# Rendering V2 historical campaign records

<!--
  GENERATED FILE - do not edit the marked tables by hand.
  The five tables in this archive are delimited by rendering marker comments
  (reference, passes, overview, detail, repeats), each pair exactly once and in
  that order. They are regenerated from the committed CSVs under
  benchmarks/results/ by:
      python benchmarks/rendering_summary.py --update-doc
  and verified by:
      python benchmarks/rendering_summary.py --check
  --check fails when a published table drifts from the CSVs. The prose around
  the tables is hand-maintained historical record.
-->

Campaign result tables and provenance records moved out of
[rendering-v2.md](../rendering-v2.md), which keeps only the normative art
direction, measurement rules, budgets and preset table. Raw data remains in
[benchmarks/results](../../benchmarks/results/) (repo-root benchmarks directory).

## Official comparison baseline · schema 2

Use [1080p](../../benchmarks/results/reference/1080/baseline.csv),
[1440p](../../benchmarks/results/reference/1440/baseline.csv) and
[ultrawide](../../benchmarks/results/reference/3440/baseline.csv) with their
adjacent manifests as the controls. All three are from clean revision
`eabec75b04e1`, MSVC 19.52.37029.0 x86_64 Release, Ryzen 7 9800X3D,
RTX 4070 Ti, validation off. Each new process recorded 16 scenes × four
presets in forward order, with manual exposure 1.25, 30 discarded frames
and 200 timed frames per view. No concurrent builds or benchmark runs,
no PNG encoding and no change to the original art archive.

The manifests retain the original commit IDs from before the rebase on
ea1633a. To reconstruct the measured source, apply the diff of the schema
commit aa6de30 to the prior PR tip cbe54a0. A separate Git index reproduced
the exact capture tree `d861fad30ab4c44140e3783f982e6c14d9531502`.
The rebase incorporated #373's worldgen galleries and regression suite.
The renderer and Rendering V2 workloads stayed unchanged.

The first table reports the median of 16 scene percentiles, the worst
individual scene p95 in milliseconds and maximum device-local allocation.
Use the matched **scene row** for alerts. Confirm with three paired runs
as described above. No single result establishes a regression.

<!-- rendering:reference -->
| Extent | Preset | p50 | p95 | p99 | Largest scene p95 | Max local MiB |
| --- | --- | --- | --- | --- | --- | --- |
| 1920×1080 | Low | 0.725 | 0.946 | 1.108 | river_lake 3.233 | 523.2 |
| 1920×1080 | Medium | 0.869 | 1.187 | 1.346 | mountains 1.439 | 523.2 |
| 1920×1080 | High | 1.055 | 1.319 | 1.516 | river_lake 1.887 | 559.2 |
| 1920×1080 | Cinematic | 1.124 | 1.424 | 1.624 | river_lake 1.955 | 559.2 |
| 2560×1440 | Low | 1.003 | 1.405 | 1.594 | river_lake 3.915 | 600.3 |
| 2560×1440 | Medium | 1.258 | 1.687 | 1.859 | mountains 2.051 | 600.3 |
| 2560×1440 | High | 1.597 | 1.969 | 2.114 | river_lake 2.481 | 636.3 |
| 2560×1440 | Cinematic | 1.726 | 2.164 | 2.256 | river_lake 2.563 | 636.3 |
| 3440×1440 | Low | 1.251 | 1.839 | 1.943 | forest 2.902 | 662.2 |
| 3440×1440 | Medium | 1.625 | 1.901 | 2.019 | forest 2.393 | 662.2 |
| 3440×1440 | High | 2.010 | 2.313 | 2.452 | water_shore 2.867 | 698.2 |
| 3440×1440 | Cinematic | 2.104 | 2.527 | 2.555 | water_shore 3.170 | 698.2 |
<!-- /rendering:reference -->

Median of scene p50 values in milliseconds. Post includes SSAO. CPU
Record is separate from GPU time.

<!-- rendering:passes -->
| Width | Preset | Shadow | Opaque | Water | Sky | Post | SSAO | CPU Record |
| --- | --- | --- | --- | --- | --- | --- | --- | --- |
| 1920 | Low | 0.245 | 0.292 | 0.051 | 0.057 | 0.049 | off | 0.096 |
| 1920 | Medium | 0.239 | 0.284 | 0.052 | 0.057 | 0.208 | 0.083 | 0.115 |
| 1920 | High | 0.288 | 0.289 | 0.071 | 0.057 | 0.263 | 0.129 | 0.122 |
| 1920 | Cinematic | 0.289 | 0.289 | 0.079 | 0.056 | 0.302 | 0.158 | 0.121 |
| 2560 | Low | 0.249 | 0.474 | 0.097 | 0.093 | 0.086 | off | 0.096 |
| 2560 | Medium | 0.240 | 0.439 | 0.095 | 0.090 | 0.367 | 0.145 | 0.114 |
| 2560 | High | 0.292 | 0.445 | 0.106 | 0.090 | 0.466 | 0.223 | 0.117 |
| 2560 | Cinematic | 0.292 | 0.445 | 0.109 | 0.090 | 0.541 | 0.280 | 0.121 |
| 3440 | Low | 0.239 | 0.579 | 0.175 | 0.117 | 0.126 | off | 0.097 |
| 3440 | Medium | 0.246 | 0.580 | 0.173 | 0.116 | 0.493 | 0.187 | 0.116 |
| 3440 | High | 0.305 | 0.587 | 0.182 | 0.116 | 0.612 | 0.289 | 0.121 |
| 3440 | Cinematic | 0.306 | 0.587 | 0.184 | 0.116 | 0.719 | 0.371 | 0.122 |
<!-- /rendering:passes -->

## Historical GPU results · schema 0 · 16 December 2026

Windows 11 Pro build 26300. The [1080p](../../benchmarks/results/rendering-v2-1080.csv),
[1440p](../../benchmarks/results/rendering-v2-1440.csv) and
[ultrawide](../../benchmarks/results/rendering-v2-3440.csv) CSVs contain the
per-view evidence. The summary gives the median of 15 scene percentiles
per tier, in milliseconds. Each scene has equal weight. These are separate
percentiles per scene, not pooled frame distributions.

<!-- rendering:overview -->
| Extent | Preset | p50 | p95 | p99 | Largest scene p95 | Max local MiB |
| --- | --- | --- | --- | --- | --- | --- |
| 1920×1080 | Low | 0.758 | 1.153 | 1.750 | mountains 4.018 | 523.2 |
| 1920×1080 | Medium | 0.915 | 1.622 | 1.850 | mountains 4.219 | 523.2 |
| 1920×1080 | High | 1.178 | 2.189 | 2.196 | river_lake 4.737 | 559.2 |
| 1920×1080 | Cinematic | 1.149 | 1.552 | 1.599 | river_lake 3.483 | 559.2 |
| 2560×1440 | Low | 0.991 | 1.739 | 4.212 | mountains 5.391 | 600.3 |
| 2560×1440 | Medium | 1.451 | 1.832 | 2.051 | plains 3.840 | 600.3 |
| 2560×1440 | High | 1.723 | 2.489 | 2.867 | sky 5.565 | 636.3 |
| 2560×1440 | Cinematic | 1.809 | 2.929 | 4.292 | fog_frost_dawn 5.301 | 636.3 |
| 3440×1440 | Low | 1.367 | 1.971 | 2.499 | fog_frost_dawn 4.073 | 662.2 |
| 3440×1440 | Medium | 1.741 | 2.214 | 2.382 | water_cave_lava 4.643 | 662.2 |
| 3440×1440 | High | 2.155 | 2.304 | 2.556 | forest 4.743 | 698.2 |
| 3440×1440 | Cinematic | 2.271 | 2.766 | 3.046 | mountains 5.576 | 698.2 |
<!-- /rendering:overview -->

### Where time goes

High preset, 3440×1440, p50 milliseconds. AO is nested inside Post.
The CPU column is independent wall time.

<!-- rendering:detail -->
| Scene | GPU Frame | Shadow | Opaque | Water | Sky | Post | SSAO | CPU Record |
| --- | --- | --- | --- | --- | --- | --- | --- | --- |
| meadow | 2.173 | 0.562 | 0.674 | 0.208 | 0.144 | 0.583 | 0.269 | 0.136 |
| mountains | 2.569 | 0.522 | 0.683 | 0.150 | 0.244 | 0.438 | 0.191 | 0.133 |
| forest | 3.034 | 0.602 | 0.831 | 0.184 | 0.099 | 0.644 | 0.292 | 0.131 |
| dry | 2.156 | 0.398 | 0.756 | 0.184 | 0.084 | 0.608 | 0.287 | 0.140 |
| sky | 1.707 | 0.356 | 0.011 | 0.098 | 0.725 | 0.509 | 0.035 | 0.116 |
| fog_frost_dawn | 2.155 | 0.325 | 0.663 | 0.171 | 0.252 | 0.739 | 0.280 | 0.127 |
| sunset | 2.122 | 0.176 | 0.639 | 0.172 | 0.143 | 0.988 | 0.601 | 0.119 |
| midnight | 1.546 | 0.167 | 0.307 | 0.166 | 0.310 | 0.595 | 0.348 | 0.111 |
| water_shore | 2.419 | 0.246 | 0.864 | 0.456 | 0.134 | 0.720 | 0.454 | 0.115 |
| river_lake | 2.366 | 0.561 | 0.843 | 0.296 | 0.056 | 0.609 | 0.283 | 0.131 |
| water_cave_lava | 1.923 | 0.111 | 0.382 | 0.262 | 0.005 | 1.156 | 0.767 | 0.107 |
| underwater_deep | 1.237 | 0.063 | 0.159 | 0.314 | 0.063 | 0.636 | 0.323 | 0.102 |
| water_shallow_top | 2.212 | 0.054 | 0.354 | 0.687 | 0.005 | 1.086 | 0.839 | 0.105 |
| cave_emissive | 1.767 | 0.106 | 0.351 | 0.129 | 0.005 | 1.156 | 0.769 | 0.108 |
| plains | 2.005 | 0.491 | 0.620 | 0.209 | 0.083 | 0.601 | 0.286 | 0.126 |
<!-- /rendering:detail -->

Start terrain investigations in forest and river_lake, where Opaque leads
and shadow work remains substantial. Sky becomes the largest interval when
the view points up. Post leads in the sealed room and over the shallow
shelf, with a large AO child. Water rises from 0.129 ms in the sealed room
to 0.687 ms above the shelf. At 2560×1440 the same pair measures 0.062
and 0.450 ms. Those are complete Water intervals. The cave contains hidden water draws. Use the sky control and an explicit
A/B skip experiment to measure removable work.

For example, the ultrawide High forest frame warrants review above
3.337 ms p50 or 5.454 ms p95. For the same tier and resolution the
shallow shelf Water p50 limit is 0.756 ms. Use full precision in the
checker. The uneven tails, including a higher Low than Medium median p99
at 2560×1440, make small cross-tier rankings unreliable.

The 1080p run was repeated after compilation. The original forest-edge
view was relabeled meadow and retained. The final open plain is a separate
capture at both larger sizes. The first three 2560×1440 views were also
retaken to exclude concurrent build and scouting work. All reported
samples use the same production code and settings. No outlier filtering.

### Historical retake provenance

The historical sidecars map final scenes (all four tiers) back to the
capture directories. Directory names are retrospective run IDs, not
fabricated timestamps. [Original interval files](../../benchmarks/results/rendering-history)
remain available. The generator verifies each retained source row against
its published metrics and allocation.

| Original run | Decision and reason |
|---|---|
| 1080 | Replaced the entire run after overlapping compilation. final1080 is the published file, with meadow renamed and the guarded plains added. |
| spot | Plains scouting only, lower eye and obstructed composition. Excluded from the historical matrix. |
| 1440 | Replaced the first three views after compilation and scouting. extra1440 contains meadow (formerly plains), mountains, forest and the added open plains. |
| 3440 | Kept the original rows. The old plains label became meadow. extra3440 supplies the new open plains only. |

Historical PNGs belong to the selected source per sidecar. Retakes for
the repeatability study are separate runs and never overwrite these rows.
Only this Windows GPU was measured. Linux, MoltenVK, integrated GPUs and
different drivers need their own paired controls.

### Historical repeatability study · schema 1

[Nine independent campaigns](../../benchmarks/results/repeat) cover dry,
mountains, forest, river_lake, water_shallow_top, sky and cave_emissive
at each extent with all four presets. Each fresh process used the same
clean 0a41920 Release binary, hardware, driver, profiling, fixed manual
exposure and readbacks. No concurrent builds or GPU benchmarks. No
clock lock or thermal telemetry was available. Background OS activity
was uncontrolled. The order was forward, reverse, forward. Only this
analysis allows reversed tiers, after verifying the prescribed order.
The main comparison tool treats order as a protocol input.

To reproduce, use the three resolution commands above with these
additional arguments, a new output directory per invocation, and
`--reverse-presets` on the second round only. Run extents in order
1080, 1440, 3440 within each round.

```text
--no-png --scene dry --scene mountains --scene forest --scene river_lake --scene water_shallow_top --scene sky --scene cave_emissive
```

[Per-case results](../../benchmarks/results/rendering-variation.csv) give
each run, median, min, max and relative range (100 × range / median).
A positive range at zero median has undefined relative spread. The
absolute floor still applies. Use `--write-data` on the summary script
to regenerate the CSV, then `--update-doc` to replace only marked
sections. `--check` verifies the data and document without writing.
The study preserves all samples, including tails.

Each row below counts review flags across 28 matched scene/tier cases per
extent. Other intervals have 434 cases per extent. A flag means the range
of three runs exceeds the original margin at the median. No frames removed.

<!-- rendering:repeats -->
| Width | Frame p50 | Frame p95 | Frame p99 | Other p50 | Other p95 | Other p99 | Memory |
| --- | --- | --- | --- | --- | --- | --- | --- |
| 1920 | 2 | 23 | 13 | 14 | 72 | 99 | 0 |
| 2560 | 3 | 14 | 8 | 9 | 81 | 87 | 0 |
| 3440 | 6 | 17 | 9 | 11 | 82 | 86 | 0 |

Selected tails in milliseconds

| Width | View | Tier | Metric | Stat | Run 1 | Run 2 | Run 3 | Median | Range % | Decision |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| 1920 | mountains | Low | GPU Frame | p99 | 1.890 | 1.478 | 1.312 | 1.478 | 39.11 | review |
| 1920 | river_lake | High | GPU Frame | p95 | 1.464 | 1.841 | 1.445 | 1.464 | 27.05 | review |
| 1920 | river_lake | Cinematic | GPU Frame | p95 | 1.541 | 2.048 | 1.531 | 1.541 | 33.53 | review |
| 2560 | dry | Low | GPU Frame | p99 | 1.443 | 1.421 | 1.941 | 1.443 | 36.04 | review |
| 2560 | dry | Low | Opaque | p99 | 0.726 | 0.784 | 0.897 | 0.784 | 21.80 | within |

Median across the seven repeated scenes in milliseconds

| Width | Tier | Stat | Run 1 | Run 2 | Run 3 |
| --- | --- | --- | --- | --- | --- |
| 1920 | High | p95 | 1.057 | 1.270 | 1.276 |
| 1920 | Cinematic | p95 | 1.349 | 1.561 | 1.267 |
| 2560 | Low | p99 | 1.985 | 1.421 | 2.035 |
| 2560 | Medium | p99 | 1.585 | 1.636 | 1.520 |
<!-- /rendering:repeats -->

**Interpretation for review.** Of 84 frame cases, 11 exceeded the p50
margin, 54 the p95 margin and 30 the p99 margin. None crossed the memory
margin. The original 1440p Low dry spike (10.388 ms frame, 9.707 ms
Opaque p99) did not recur at that magnitude. The frame still varied
by 36% of its median. The High/Cinematic p95 and Low/Medium p99 rankings
also changed across runs of this subset. The seven-view medians cannot
replace the historical 15-view medians. These samples do not isolate
clock scaling, preset order or scheduling effects.

Keep the proposed percentages and floors unchanged as alerts. Subject to
maintainer approval, prioritize paired p50 and memory comparisons. For
unstable cells, require paired repeats and inspection of the underlying
passes before attributing a tail increase to a patch. A spike merits
investigation regardless of whether the three-run median moves. No
single-run p95/p99 gate is justified by this data.

### Live streaming cross-check

The [production benchmark report](../../benchmarks/results/rendering-v2-streaming.txt)
uses seed 42, startup defaults, 512-block view distance, front bias 0.3,
1920×1080 IMMEDIATE, 5 s warmup and 15 s measured. The report identifies
the base revision and marks the checkout dirty because of the harness
work. No engine or shader code changed.

* 7,828 CPU frames, wall p50/p95/p99 of 1.636/3.869/4.197 ms. Streaming
  averaged 0.445 ms and mesh upload 0.062 ms. CPU Record averaged 0.265 ms
  with 0.259/0.358/0.406 ms percentiles.
* Acquire averaged 1.132 ms and Present 0.049 ms even with VSync off.
  Keep these separate from GPU time. The 7,826 delayed GPU samples averaged
  1.571 ms with p95/p99 of 1.909/2.093 ms. The live report exposes averages
  for passes and no GPU median. Use the offscreen CSVs for percentile
  comparisons. Opaque led the live pass averages at 0.790 ms.
* 8,239 uploaded chunks, no staging failures, 3,174 peak resident chunks.
  This path exercises the live stream and exposure history. It cannot
  substitute for matched fixed-scene costs at the other two extents.

### Verification and limitations

All 180 historical scene/tier/extent combinations completed with repeatable stills
and nine-frame captures. The CSV checker accepted each 990-row report.
The [matrix 2 verification](../../benchmarks/results/repeat/all16/baseline.csv)
covered 64 views at 1080p without PNG encoding. Separate open1080, open1440
and open3440 runs retained sunset_open at all tiers. The 252 repeated
views use the same seven-scene selection at three extents. They are
independent from the older controls.

Release builds of ft_vox, ft_vox_visual_tests and ft_vox_headless
succeeded. CoreIncludeGuard, HeadlessDeps, VisualLookDefaults, GpuProfile
and VisualImageMetrics passed. The Python suites cover 15 checker tests,
six report tests and two CLI tests including 22 rejected invocations.
The private draft asset and local archive share the SHA-256 above.
The archive verifier checked the original PNG dimensions, IDs and hashes.

### Vulkan validation on Windows

The registered SDK path was stale. For these processes only, `VK_LAYER_PATH`
pointed to the x64 Khronos layer extracted from LunarG SDK 1.4.370.0.
With RTSS present, the initial probe reproduced the two known swapchain
and image-view VUIDs in [Vulkan validation](../vulkan-validation.md).
With RTSS stopped, each [targeted run](../../benchmarks/results/validation/)
reported `validation=yes` and completed `sky` and `water_shallow_top`
at all four presets. Each extent produced eight views and 132 intervals.
No VUID or validation error appeared during initialization, preset and
shadow-size changes, readback, timing, scene reset or shutdown. The loader
still warned about three GalaxyOverlay layer names. These logs cover this
Windows device only. Validation timings are excluded from the controls.

### Integration with #373

After rebasing onto ea1633a, the fixed baseline and six specialist galleries
(ecology, hydrology, geology, vegetation, landmarks and underground) produced
45/45 images. Adaptive exploration reproduced [the published refusal](../worldgen-v4-final.md)
at `s863251_transect_sw1536`, where a solid voxel at (−1088, 78, −1088)
prevents capture. Exit 1 and 15/16 captures match #373. All 60 successful
PNGs matched the published files byte for byte. Only `gpu_frame_ms`
differed in their per-view manifest records.

An additional adaptive probe of the specialist galleries refused `entrance`
at (6074, 92, −6185). Lifting this underground camera above the surface
changes the requested view. Keep the published fixed camera for this gallery.
The worldgen capture function matches main. The CLI test requires the
incompatibility diagnostic for each worldgen mode combined with Rendering V2.

Water audit and the FXAA pan completed. A separate `sky` probe combined
`--ultrawide --reverse-presets --no-png` and produced four views and 66
intervals. Its build included pending report edits, so the checker required
an explicit experimental provenance reason. No probe timing enters the tables.

Before the rebase, 34 strict and 31 smoke mismatches matched the a087248
control outputs byte for byte. Main incorporated the approved #373 references
and cave adjustment. This branch changes neither goldens nor tolerances.
After integration, all 35 strict scenes were within tolerance and all seven selected CTest checks passed, including VisualRegression smoke and WorldgenBenchmarkSummary.
