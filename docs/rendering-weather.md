# Sky, cloud light and wind (#355)

[Rendering V2](rendering-v2.md) Phase F. The paired [motion study](images/weather/flight.mp4)
uses the same paths on main (left) and Phase F (right). The forest runs in
real time. The plain, mountains, flight, sunset and night compress 90, 30,
10, 18 and 18 presentation seconds respectively into four seconds per shot.
The motion study has fixed exposure and a fixed sun angle per shot.

## Field and lighting

The renderer takes the [regional atmosphere](rendering-atmosphere.md)
humidity after coastal blending, clamps it to [0,1] and writes it to the
w component of FrameUBO.sunDir (regional cloud moisture, read back by
`weather.inc.glsl`). Manual atmosphere uses 0.5. Missing
height data uses the bridge's plains climate. Time is the same presentation
clock as before, independent of dayTime and simulation ticks. There is no
weather state in saves, terrain, replication or the headless build.

[weather.inc.glsl](../ressources/shaders/vulkan/weather.inc.glsl) moves a
world-space lattice at (2.72, 2.04) blocks/s in XZ. Floor before signed
integer conversion keeps negative coordinates continuous. Four hashed
anchors per cell replace two rotated four-corner noise evaluations. The
continuous field has roughly 174 blocks between anchors. Humidity changes
the coverage threshold from 0.68 to 0.51. Columns fade in over 0.035 above
the threshold. The bank has a shared base at y=264 and a stepped roof
at y=276..340. The conservative traversal slab remains y=256..340.

Perspective rays clip to that slab and a 1,280-block range. A 40-block
grid takes at most 48 iterations even across the diagonal. A corner tie
advances both axes. Each bank accumulates covered distance until the
next empty column. A dip in the stepped roof contributes no length
and does not restart the lighting. Opacity saturates over 12 blocks.
The shader samples continuous density and broad variation up to six
blocks inside the front of the bank. It composites distinct banks
front to back until less than 1% of the background remains.
The celestial background and legacy ray
source share transmission. Angular pixel width filters discs and stars.
A fixed margin for star centres keeps even the largest angular kernel
inside its owning cell without changing its centre with resolution.
Lunar texture work stays within the filtered disc.
[The shared volume walker](../ressources/shaders/vulkan/cloud_volume.inc.glsl)
keeps the stepped envelope but shades the whole bank with a common altitude
gradient and a solar rim rather than lighting each internal grid face.
Opacity accumulates with clipped optical distance, so crossing a grid face
does not by itself add a visible layer. From within or above the cloud
layer the existing HDR composite samples the live opaque/water depth and
traces only up to the nearest scene hit. Open sky is still drawn exactly
once by the sky pass. There is no new render target, depth write, or shadow
caster. The below-cloud, underwater and orthographic composite paths do
not trace the volume. As a late HDR overlay this does not change exposure
metering or inject cloud colour into the bloom history.

The parallel overview keeps its analytic sky and skips cloud projection.

The same function evaluated continuously along the sun ray at y=284
gives the ground footprint. Relative to the stepped view this smooths
up to half a cell per axis at the sample plane. Vertical parallax adds
a horizontal offset of |y−284| times the horizontal/vertical ray slope.
The shared distance fade and a grazing-ray fade limit horizon error.
At and above the mean plane, the footprint samples the local column
instead of disappearing. It fades over the final 12 blocks under a
smooth, density-dependent roof, with no projection above y=340.
The smooth threshold spans −0.09..+0.14 about the weather cutoff.
At most 39% of exposed directional light is removed after terrain
shadows, once per receiver. Local light, cave fill, indirect AO and
emission retain their own paths. Shafts use one midpoint estimate.
Glossy surfaces and water use the same gradient and filtered cloud
fill along their reflection ray. Water retains its cave visibility and
SSR confidence gates. This approximation omits detailed cloud sides,
discs and stars. It does not trace a second volume.

### Half-size clouds (#611)

On a Retina display the cloud ray was nearly all of the Sky pass.
`cloud_half.frag` traces one ray per 2×2 pixels, and `skybox.frag` interpolates
the four rays around a pixel when they agree within 5%. Outlines make them
differ, so those pixels trace their own ray as before. The sky gradient, sun,
moon and stars stay at full size. No history crosses a frame, and terrain
silhouettes are not involved: the half-size image holds only clouds along view
rays, and the depth test still runs at full size.

Most changed pixels differ by one 8-bit step. The exception is a detail
thinner than two pixels that falls between the rays. The `half_size_clouds`
check of the visual harness compares both paths in clear, sunset, storm, night,
silhouette, inside and above views. `PostProcessSettings::halfSizeClouds`
(Post panel, on by default, not written by presets) selects one ray per pixel.
The image reuses the first bloom level, so it adds no memory. The
legacy ray comparison always traces every pixel.

Composite has a second pipeline without the cloud walker for cameras below
y=256, where no cloud can stand in front of terrain. The walker also hashes the
density anchors once per lattice cell instead of once per step. Neither changes
a pixel.

All presets use the same field. Per-tier CSM, shaft and water budgets
still apply. A cached density texture would need
a finite repeat interval or recentering and refresh. The measured sky
cost below favored analytic reuse. Cache storage and refresh are both
zero. No texture-cache implementation was benchmarked.

## Motion

The regional wind turns the prevailing vector by at most about 14°
and scales strength by 0.78..1.18. Wave trains and gust phases use
fixed world axes so that a small humidity change far from (0,0) cannot
cause a large phase jump. Humidity changes their energy and the bend
direction. Gusts travel at about 3.42 blocks/s. Fine tremor fades from
25 to 96 blocks, then all motion fades out by 224 blocks. Terrain uses full
`applyFoliageWind` (`terrain.vert.glsl`), while shadows use macro-only
`applyFoliageWindShadow` (`shadow.vert.glsl`, `foliage_wind.inc.glsl`). Both
share the same render eye. Cross plants keep their
base row anchored. The existing #345 leaf block identities distinguish
spruce and dark oak (0.095), birch and cherry (0.16), and other crowns
(0.14). The renderer has no per-tree height or age record. Plant shape
and species stand in for size. Rest-space crown tint and directional
transmission preserve the pack's alpha test, coverage mips and mesh.

## Verification

Run the Release visual harness from the repository root.

~~~powershell
$exe = 'build/tests/Release/ft_vox_visual_tests.exe'
& $exe --strict --out build/weather-check
& $exe --scene weather_motion --out build/weather-motion
& $exe --scene weather_coherence --out build/weather-coherence
& $exe --scene weather_depth_order --out build/weather-depth-order
& $exe --rendering-baseline --scene forest --scene sky --no-png --out build/weather-1080
~~~

Add --audit-1440 or --ultrawide with distinct output directories.
The screen_space probe uses the final 641×359 resize. At fixed noon,
stone under a moving bank ranged from 150 to 180 red code values.
Moving with the bank through the origin for 25 seconds gave 5.68e−9 mean
absolute image error. Stopping for another 25 seconds gave 0.0114226.
The parallel sky remains identical at heights 100 and 300 with zoom
8 and 512. The existing probe also checks zoom 64. These results use
the unified underside renderer.

The opt-in `weather_coherence` check pairs the off-zenith solar disc
with a stationary stone surface and still water near the same solar
projection. The same obscured time must dim all three samples relative
to the clear times on either side, on both Low and High; it writes the
frames for review without comparing or updating goldens. It does not
replace a live walk across a streamed climate boundary or a native
foliage silhouette and caster pass.

The 26 Phase F reference images cover cloud silhouettes at dawn, noon, dusk
and night, moving cutouts and canopy light in terrain, mob, item and
river views, and changed swell, highlights and sky transmission in
water views. The cave pool and cave lava controls retained their
references. No thresholds changed.

The underside fix changed six references after visual review (shore,
grazing water, deep horizon, both AA silhouettes and cave entrance).
The underside probe looks up at the bank from (−375, 129, 343), yaw
43°, pitch 60°. The fixed 640×360 view keeps the silhouette and sun
outside the measurement patch. In 18,000 horizontal pixel pairs, the
number of green-channel changes of at least three code values fell
from 344 to zero. The test allows up to 18 to accommodate rounding.

![Same bank before and after the underside fix](images/weather/underside.png)

The High coherence capture shows 50, 150 and 225 seconds from left to
right. Red-channel values were 252 / 232.2 / 252 for the sun,
111.12 / 89.20 / 111.12 for stone and 145.20 / 118.88 / 145.20 for water.
Low passed the same test.

![High preset, clear sky then cloud cover then clear sky](images/weather/coherence.png)

The depth test looks down from y=346. The columns show clear and cloudy
conditions, with rows for open sky, a stone deck below the bank and an
entity in front of it. Mean absolute RGB8 differences in the central 5×5
patch were 18.33, 185.12 and 0 respectively. The cloud hides the distant
deck while leaving the foreground sample unchanged.

![Depth test with a clear and a cloudy column](images/weather/depth-order.png)

## Measurements before the underside fix

[Pair 6](../benchmarks/results/rendering-phase-f-depth.csv) compares
130767a and 665dd7e. The benchmark-only copies of both harnesses change
the mountains camera to (6960, 346, −5240), yaw −135°, pitch −80° to
exercise the depth-clipped composite over opaque terrain and water.
Forest and sky use their standard cameras. The motion video keeps the
original paths. Each resolution has one run per revision, four presets,
30 warmup and 200 measured frames per view. This is a spot check and
does not establish the stability of tail percentiles.

[Pair 5](../benchmarks/results/rendering-phase-f-review.csv) compares
130767a and 44a3797 on the same host, with one run per build at each
resolution for sky and forest across all four presets. This spot check
is separate from the earlier repeated measurements below and predates
the unified bank shading and depth-clipped composite.

### Historical measurements before the cloud edge and star fixes

Windows Release, Ryzen 7 9800X3D, RTX 4070 Ti, Vulkan driver 2605432832,
default pack, fixed exposure, 30 warmup and 200 timestamped frames per
view. [Raw pairs](../benchmarks/results/rendering-phase-f.csv) include
all scopes, CPU recording and local bytes. Pair 0 is the first 1080p
survey including nine motion frames and a repeated still per preset.
Its noisy tails triggered three alternating-order comparisons on the
two target workloads at each size. Pairs 1–3 used a clean archive of
130767a for the control. These medians of the three per-run percentiles
precede the final change to fixed wind phase axes. Times are milliseconds
at High, shown as p50 / p95 / p99.

| Width | Scene | Main GPU frame | Phase F GPU frame | Main → Phase F pass p50 |
| --- | --- | --- | --- | --- |
| 1920 | Sky | 0.427 / 0.442 / 0.445 | 0.309 / 0.319 / 0.325 | Sky 0.251 → 0.123 |
| 2560 | Sky | 0.692 / 0.697 / 0.699 | 0.479 / 0.484 / 0.486 | Sky 0.425 → 0.208 |
| 3440 | Sky | 0.927 / 0.933 / 0.943 | 0.654 / 0.658 / 0.659 | Sky 0.583 → 0.301 |
| 1920 | Forest | 1.500 / 1.718 / 1.773 | 1.519 / 1.746 / 1.798 | Opaque 0.520 → 0.556 |
| 2560 | Forest | 2.120 / 2.129 / 2.137 | 2.153 / 2.161 / 2.166 | Opaque 0.791 → 0.848 |
| 3440 | Forest | 2.677 / 2.705 / 2.721 | 2.729 / 2.762 / 2.776 | Opaque 1.046 → 1.128 |

The forest pays for projected direct light and canopy shading.
No median GPU frame percentile exceeded the review margin across
the 24 matched scene, size and tier combinations. High CPU record
p50 ranged from 0.058 to 0.121 ms across both builds. Device-local
bytes matched exactly in each comparison. The target inventory is
unchanged from Phase E. These are offscreen samples without streaming,
presentation or UI. Linux and MoltenVK remain unmeasured.

Seven individual scope percentiles crossed review margins. Low forest
Opaque p50 rose from 0.605 to 0.673 ms at 2560 and 0.812 to 0.906 ms at
3440. This is the main cost of keeping cloud shade enabled on Low.
Medium sky Post p99 at 1920 rose by 0.057 ms and all three Post
percentiles at 2560 rose by about 0.060 ms. Low forest CPU Record p99
at 1920 rose by 0.068 ms. The latter two findings have no isolated
cause. No preset or threshold was changed to suppress these flags.

Pair 4 compares a single final run after fixing the wind phase axes
against the existing pair 3 control. High forest GPU frame p50 was
1.517 / 2.150 / 2.733 ms at the three widths, and sky was
0.348 / 0.480 / 0.653 ms. This spot check is excluded from the medians.

![Main on the left and Phase F on the right, frame 36 of each path](images/weather/pairs.jpg)

The validation-enabled strict run passed all 35 scenes plus semantic
checks. The harness counted seven device/swapchain startup errors under
its existing validation baseline and no further errors. All 32 compiled
modules passed spirv-val for Vulkan 1.2. CoreIncludeGuard, HeadlessDeps,
VisualLookDefaults, RenderHelpers, PostResizeFormats and VisualImageMetrics
passed. The motion comparison uses the same capture function built against
both revisions, 96 frames per shot at 640×360 and 24 fps.
