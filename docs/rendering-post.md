# Post-processing and motion stability

Phase H of [Rendering V2](rendering-v2.md), #357. Windows Release on a
Ryzen 7 9800X3D and RTX 4070 Ti. The [matched pan](images/rendering-post/pan.mp4)
plays legacy FXAA on the left and revised FXAA on the right, slowed
from 60 to 24 frames per second.

## Color and exposure

1. Decode albedo once. Material adjustments affect reflectance before lighting.
   Emission stays separate from diffuse visibility. Sky and water provide
   their own transported radiance. Meter and extract bloom from this linear
   HDR buffer, before composite opaque/underwater transport or any display
   adjustment (water applies its surface air haze before PostStack meters).
2. Apply diffuse-only AO, tagged opaque air, bloom, foreground cloud
   transmission, shafts and submerged camera transport in composite.
   Attenuate bloom by remaining air visibility at the receiving pixel.
   Opaque pixels evaluate air in composite; water carries the haze already
   evaluated in the water pass in the existing HDR surface tag. Only the
   added halo uses that factor, not water's already transported radiance.
   This remains a receiver-side approximation (bloom can spread across a
   foreground silhouette), but there is no policy discontinuity simply
   because terrain and water at the same depth have different tags.
3. Multiply by the exact manual value or the adapted multiplier. All tiers
   start at 1.25 manual, neutral creative gamma, 1.03 contrast and 1.02
   saturation. Use the fitted ACES channels to establish a nondecreasing
   Rec.709 luminance. Between exposed peaks of 1 and 3, smoothly introduce
   up to 65% chroma from the exposed hue scaled to that same luminance.
   Creative gamma follows luminance on this path. After grading, vignette and
   fixed display-space grain, the ACES output moves toward neutral at constant
   luminance until it fits the display gamut. A brighter warm or cool color
   at fixed hue no longer becomes darker across the shoulder. Neutrals retain
   their existing curve and Reinhard keeps its existing mapping and grade.
4. FXAA uses encoded LDR. Decode before a hardware sRGB write or linear UI
   composition. Direct UNORM output keeps the encoded result. With AA off,
   composite targets the destination directly. SSAO and atmosphere diagnostics
   skip bloom, tone, grade and AA but retain the destination transfer.
   Both UI layers enter after world AA. See [output policy](vulkan-graphics.md).
5. The pass that writes the final image (composite, FXAA or upscale) adds a
   static dither of one 8-bit step, on every preset and independently of film
   grain (issue #568). It works on sRGB-encoded values and decodes afterwards
   for linear destinations, so the step size does not depend on brightness.
   Black and white stay clean, and the UI is drawn after it. The LDR
   intermediate has 10 bits per channel, in the same memory as 8, because an
   8-bit one would create steps that a later dither cannot remove.
   On a sky region of `midnight` at 1080p, the median longest run of identical
   pixels fell from 53–125 to 2–3 across the four tiers. On `sunset` it fell
   from 21–33 to 2–4. The cost is about 0.01 ms on tier 0 and within the noise
   elsewhere. `PostOutputDither` checks the sRGB and UNORM outputs, with and
   without FXAA, at native and half scale.

![Old, selected and Reinhard comparison](images/rendering-post/look.jpg)

Columns show the old renderer, the selected look and Reinhard at the same
exposure. Reinhard lifts the cave blacks and dulls the midday shore. The
middle column keeps the lava and cool ore distinct. The sky and foam still
read brightly without the old warm multiplier.

The clipped log mean retains the existing four-stage, 65,536 HDR sample
meter and the manual fallback on devices without fragment stores. The
synthetic 25% bright (+4 EV), 75% dark (-4 EV) test gives -2 EV. A median
histogram would give -4 EV and switch abruptly at majority coverage.
Double weighting the bright quarter would give -0.8 EV, making exposure
depend more on framing. Neither change was justified by these captures.
Across the [48-frame automatic replays](images/rendering-post/exposure.csv) the largest consecutive target change
was approximately 0.0026 EV at most. The dark cave remained at its target ceiling and
adapted from 1.262 to 1.682, the shore from 1.221 to 0.812. These are short
pans and include initial settling. The separate dark-room test checks
monotonic adaptation, time subdivision, pause and reseeding.

## Motion and validity

* FXAA retains its contrast gate and span search. Two-axis contrast blends
  up to 38% of the existing four neighboring samples into the span result.
  Axis-aligned steps and flat interiors retain the reference path. A wider
  terrain footprint changed coverage in AA-off foliage and raised sunset
  temporal RMS from 11.11 to 11.60 in the first trial. Keep the existing
  coverage mips and nearest magnification. Low still skips FXAA.
* Water adds bounded normal variance to the sun and moon lobe width.
  Rough SSR still validates taps against this frame's scene. Retain the
  bilateral AO depth rejection, fixed shaft dither, cloud filtering and
  angular star footprint. Their final edges use the same spatial resolve.
  Static grain removes a time-dependent input to the edge detector.
* No color, depth, AO or motion history crosses a frame. Teleports, mode
  changes, new geometry, streaming, moving leaves and disocclusions use
  current visibility. Water copies are intra-frame. Resizing recreates the
  dependent targets. Effect toggles select valid defaults immediately.
  Global TAA would also need motion for wind, water and moving entities,
  disocclusion rejection and streaming identity. The measured spatial gain
  avoids those requirements and any extra history memory or ghost trails.
* The only persistent post value is scalar adaptation in a 16-byte SSBO
  with one 16-byte diagnostic copy per frame slot. Normal camera motion,
  cuts, resizing and quality changes preserve adaptation while auto stays
  active. A world/session reset, initial creation or manual-to-auto switch
  seeds from manual. Pause and loss of focus pass zero dt. Otherwise use
  exponential EV adaptation with dt capped at 100 ms. Readback is confined
  to tests and requested diagnostics.

The matched capture uses the clean Windows Release build at `f9e943d`.
The [legacy](images/rendering-post/legacy.json) and [revised](images/rendering-post/revised.json)
manifests match except for the FXAA kernel. Both use the corrected shoulder
and water haze. The [full and regional results](images/rendering-post/motion.csv)
come from the original PNGs before video encoding. It pins High settings, exact manual exposure, grain off, 0.035° yaw per
frame and animation at 60 Hz. The shore camera also strafes 0.024 blocks per
frame, so the waterline test is not only rotation. A return to the first pose
and timestamp must reproduce its pixels exactly. Both runs write a capture
manifest with revision, build/device/packing, dimensions, locked settings and
seed/pose data. The comparison rejects an incompatible pair before emitting
results. Read the full-frame and feature-region temporal second difference
together with horizontal detail loss: even for the isolated kernel, lower RMS
can still mean blur instead of better reconstruction. Review thin leaves and
shore edges in motion before selecting the look.

| Scene | RMS legacy / revised | Horizontal detail legacy / revised |
|---|---:|---:|
| cascade_transition | 6.518 / 6.096 | 3.677 / 3.363 |
| cave_emissive | 4.805 / 4.323 | 3.598 / 3.450 |
| water_shore | 14.000 / 12.484 | 7.073 / 6.715 |
| sunset | 11.046 / 10.410 | 3.713 / 3.551 |
| aa_silhouette | 13.179 / 11.963 | 8.560 / 7.775 |

Full-frame temporal RMS fell by 5.8 to 10.8%. Distant foliage lost 11.1%
of its horizontal detail metric while waterline glitter lost 3.4%.
The native post review verified monotone emissive gain on 112 pixels.
Coplanar terrain and water measured 0.469584 and 0.468720 haze, with visible
bloom on 304 and 300 pixels respectively.

Fine foliage softens, especially on the staircase. The AA-on/off close-up
and silhouette references pass unchanged. Residual subpixel motion is
visible at high-contrast cutouts. [Reference review](images/rendering-post/references.png)
shows previous, new and amplified differences for sunset, item entities,
item population, shallow water and river steps, in order.

## Bloom chain (issue #570)

Bloom halves the extracted light 3 to 5 times below half size, depending on
the preset, then comes back up. Each upsample is a 3x3 tent, averaged with the
level kept on the way down (60% for the wider level). All filters are
normalized, so the level count changes the width of a halo, not its energy.

The extraction averages four samples and gives bright ones less weight, to
limit flicker from emitters smaller than a pixel. The knee is unchanged, but
the threshold is now 1.10 on Medium and above (1.30 on Low), and intensity went
from 0.06 / 0.12 / 0.16 / 0.20 to 0.15 / 0.35 / 0.45 / 0.55. With the old values
the wider halos were too faint to see. A threshold of 1.0 or less brightened
snow at noon. The moon stays below any usable threshold: its glow comes from
the sky shader.

This adds about 0.02 ms to the Post pass at 1080p (RTX 4070 Ti), 0.6 MiB at
1080p and 1.1 MiB at 3440x1440.

## GPU measurements from the initial Phase H build

This section describes the earlier three-draw bloom.

The continuous quadratic knee now thresholds the maximum channel. One
scalar gain preserves channel ratios. A normalized half-to-quarter tent
and two-radius upsample replace 1 to 5 repeated separable pairs. Three
draws at most, with the old iteration field selecting radius 1 to 5.
The fine and broad weights are 45% and 55%. Disabled or zero intensity
binds black and skips all three draws. No extra target, device wait or
production readback. The smaller second target saves 3.28, 5.63 and 7.55
MiB of measured device-local allocations respectively.

[All intervals](images/rendering-post/timings.csv) use the
[Phase A protocol](rendering-v2.md#measurement-contract-and-review-budgets)
with 30 warmup and 200 measured frames per view, manual exposure and
validation off. Before uses 33e7ecd, identical rendering code to c565700.
On and off use the local candidate with bloom enabled by preset or forced
off. Each cell below is the median across four High scenes of each
scene's p50 / p95 / p99 in ms. CPU Record excludes streaming and simulation.

| Resolution | Scope | Before | On | Off |
|---|---|---|---|---|
| 1920x1080 | Post | 0.380 / 0.840 / 0.982 | 0.293 / 0.500 / 0.677 | 0.278 / 0.324 / 0.324 |
| 1920x1080 | GPU Frame | 1.519 / 2.999 / 3.212 | 1.023 / 1.387 / 1.511 | 0.996 / 1.312 / 1.449 |
| 1920x1080 | CPU Record | 0.112 / 0.143 / 0.179 | 0.111 / 0.168 / 0.190 | 0.100 / 0.140 / 0.151 |
| 2560x1440 | Post | 0.625 / 0.632 / 0.842 | 0.566 / 0.808 / 0.899 | 0.512 / 0.653 / 0.796 |
| 2560x1440 | GPU Frame | 1.638 / 1.909 / 2.101 | 1.583 / 2.032 / 2.142 | 1.553 / 1.693 / 1.990 |
| 2560x1440 | CPU Record | 0.114 / 0.165 / 0.185 | 0.103 / 0.138 / 0.159 | 0.102 / 0.140 / 0.162 |
| 3440x1440 | Post | 0.847 / 0.858 / 1.075 | 0.766 / 0.910 / 1.066 | 0.690 / 1.116 / 1.192 |
| 3440x1440 | GPU Frame | 2.202 / 2.399 / 2.532 | 2.130 / 2.167 / 2.351 | 2.159 / 2.519 / 2.635 |
| 3440x1440 | CPU Record | 0.112 / 0.164 / 0.184 | 0.105 / 0.138 / 0.176 | 0.117 / 0.157 / 0.184 |

Post p50 fell in 41 of 48 views. The review script flagged 59, 69 and 47
individual intervals respectively across all scopes and presets. Only one
was a p50 flag. Low sunset_open at 1080p went from 0.615 to 0.815 ms
GPU Frame with Post unchanged at 0.061 ms. The tails vary considerably
even for unrelated passes, and 1440p High Post p95 rose from 0.632 to
0.808 ms. Treat these single runs as local evidence. Repeat the tail and
Low sunset measurements during #358 before drawing frame-wide conclusions.
No Linux or MoltenVK measurements were taken.

## Reproduction

Run from the project root. Build both motion captures and the semantic check
from the same clean candidate commit, using the same Vulkan device and pack.
These commands do not overwrite existing images or checked-in references.

~~~powershell
$exe = "build/tests/Release/ft_vox_visual_tests.exe"
& $exe --scene post_review
& $exe --scene post_motion --legacy-fxaa-kernel --out build/post-legacy
& $exe --scene post_motion --out build/post-revised
python benchmarks/post_motion.py build/post-legacy build/post-revised
$env:FT_VOX_VALIDATION = 0
& $exe --rendering-baseline --scene forest --scene water_shore --scene cave_emissive --scene sunset_open --no-png --out build/post-1080
~~~

Run the semantic `post_review` first: it verifies monotone emissive gain
through the production composite and matches the water/opaque haze term and
visible bloom on a coplanar fixture. An 8-frame smoke on one scene can add
`--post-scene aa_silhouette --post-frames 8` identically to both A/B captures.
Preserve the short automatic replay from the revised capture, then also
walk from daylight into a deep cave and out again on the same saved route to
check exposure recovery and stability in game. The archived replay is not
evidence of that transition.

Repeat timing with `--no-bloom` for the off control. Use `--audit-1440 --no-png`
or `--ultrawide --no-png` for larger dimensions (use `--no-png` at 1080p too).
Run matched baseline / corrected pairs alternately (A/B, B/A, A/B) from clean
identified commits, no concurrent captures, matching driver, device power,
quality order, scene and warmup. Keep Post p50/p95/p99 and GPU Frame tails
separate. Prioritize Low `sunset_open` at 1080p, High `forest` and
`water_shore` at 1440p, and High ship vs bloom-off at ultrawide. Archive all
runs; only interpret repeatable deltas, and include streaming/presented-game
tails in #358. No synchronous readback or benchmark switch enters the game path.

The gallery and motion results were recaptured at `f9e943d`. The reference
sheet compares the base branch images with that build. The checked-in test
references remain unchanged. The timing CSV predates the shoulder and halo
fixes. Use the paired procedure above for fresh performance conclusions.
