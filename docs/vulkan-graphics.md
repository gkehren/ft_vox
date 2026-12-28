# Vulkan graphics architecture

Authoritative description of **how ft_vox draws frames today**: device setup, frame sync, the pass graph, shaders, lighting, materials, and post-processing.

The [Rendering V2 integration report](rendering-integration.md) maps current presets to work limits, debug views, matched camera paths and timing evidence.

For engine loop, streaming, and world generation, see [`engine-architecture.md`](engine-architecture.md).

---

## 1. Stack overview

| Layer | Role | Primary locations |
|-------|------|-------------------|
| Window / surface | SDL3 `SDL_WINDOW_VULKAN` | `Engine` |
| Loader | **volk** (`VK_NO_PROTOTYPES`) | `Vulkan/VkContext`, `Vulkan/VkLoadLibrary.hpp` |
| Device | Instance, surface, physical/logical device, queues, features | `Vulkan/VkContext` |
| Memory | **VMA** | `Vulkan/VkAllocator` |
| Swapchain / WSI | Formats, present modes, resize | `Vulkan/VkSwapchain` |
| Frame sync | Acquire → record → submit → present (2 FIF) | `Vulkan/VkFrame` → `VkFrameContext` |
| Staging / retire | Async mesh upload, deferred GPU free | `Vulkan/StagingRing`, `Vulkan/GpuResourceRetire` |
| Barriers / pipelines | Shared helpers | `Vulkan/ImageBarrier.hpp` (`vkbar::`), `Vulkan/GraphicsPipelineBuilder.hpp` |
| Frame graph | Pass orchestration | `Renderer/WorldRenderer` |
| Passes | Shadow → opaque (+ mobs, overlays) → water → sky → post | `Renderer/*Pass*`, `PostStack`, `OverlayRenderer` |
| Shaders | GLSL → SPIR-V offline | `ressources/shaders/vulkan/` |

**API target:** Vulkan **1.2+**, with required dynamic rendering provided by
`VK_KHR_dynamic_rendering` on Vulkan 1.2 or by the core API on Vulkan 1.3+.
The selected path is based on the application API target as well as the device
version, and its entry points are validated immediately after loading the
device. On Apple, **MoltenVK** is selected via ICD (`VK_ICD_FILENAMES`). Depth
is **zero-to-one** (`GLM_FORCE_DEPTH_ZERO_TO_ONE`); viewport Y may be flipped
for OpenGL-style world Y without winding flip.

**Viewport / UV convention (issue #158):** the scene passes (`OpaquePass` /
`WaterPass` / `SkyPass`) rasterize with a **negative-height** viewport
(`{0, height, width, -height, 0, 1}`), so NDC `y = +1` lands on framebuffer
row 0. Fullscreen post passes run a positive-height viewport with top-down
`[0, 1]` UVs that `fullscreen.vert` forwards unchanged. CPU-side projections
that target scene-derived images — the god-ray sun position (`sunScreen`) —
must therefore convert NDC with the vertical mirror through the shared helper
`screenspace::ndcToFramebufferUv` (`Renderer/ScreenSpace.hpp`):
`uv = (0.5·ndc.x + 0.5, 0.5 − 0.5·ndc.y)`. The shaders apply the same
convention locally (water refraction `ndc.xy · vec2(0.5, −0.5) + 0.5`;
composite depth reconstruction `1 − 2·uv.y`). The positive-viewport form
`ndc.y·0.5 + 0.5` vertically mirrors the result — it used to aim the god-ray
scattering center at the mirrored sun. The convention is pinned by
`test_render_helpers` (conversion contract) and the visual-regression
`godray_alignment` check (ray energy must converge on the projected sun, not
its mirror).

**Rendering model:** Forward-style world passes into **HDR + depth**, then fullscreen post to the swapchain. No deferred G-buffer.

---

## 2. Device path (`VkContext`)

`VkContext` (`src/Vulkan/VkContext.hpp`) owns:

1. **Instance** — app info, SDL-required extensions, optional validation (`FT_VOX_VALIDATION` / Debug default).
2. **Surface** — from the SDL window.
3. **Physical device** — graphics + present queues, swapchain support.
4. **Logical device** — queues; feature flags include **dynamic rendering**, timeline semaphores when available, portability subset on Apple.
5. **VMA allocator** — used for buffers/images across the engine.

Loader discovery is centralized in `Vulkan/VkLoadLibrary.hpp` (`loadVulkanLibrary()`): `FT_VOX_VULKAN_LIB` → Homebrew paths → default. Used by the game and `tests` smoke path so macOS does not depend only on `SDL_Vulkan_LoadLibrary(nullptr)`.

Supporting types:

| Type | File | Role |
|------|------|------|
| `VkSwapchain` | `VkSwapchain.hpp` | Images, views, recreate on resize |
| `VkFrameContext` | `VkFrame.hpp` | Per-frame pool/cmd/semaphores/fence; **only** acquire/submit/present owner on the game path |
| `ImmediateCommands` | `VkCommands.hpp` | One-shot uploads (bootstrap, texture init) |
| `AllocatedBuffer` / `AllocatedImage` | `VkBuffer` / `VkImage` | VMA-backed resources |
| `VkShader` | `VkShader.hpp` | Load SPIR-V → `VkShaderModule` |
| `StagingRing` | `StagingRing.hpp` | Fixed per-frame host→device staging slices for mesh upload (name is historical; non-wrapping) |
| `GpuResourceRetire` | `GpuResourceRetire.hpp` | Delay destroy until frames-in-flight have finished |

`WorldRenderer` does **not** own WSI sync. The `Engine` calls `VkFrameContext::beginFrame` / `submitAndPresent` and passes a reset command buffer into `WorldRenderer::recordFrame`.

**Inter-submission dependency (review M1).** Vulkan does **not** guarantee
that submissions on one queue execute in order. The render graph's global
targets — HDR color, scene depth, shadow map, exposure and
water history — are single copies shared by every frame slot, so
`VkFrameContext` chains consecutive submissions with a binary semaphore
(`m_prevFrameDone`): every submit signals it, the next submit waits on it at
`TOP_OF_PIPE` before any of its GPU work (shadow writes included) can start.
CPU recording still overlaps across the 2 frames in flight; GPU execution
serializes — which is what desktop drivers effectively do already. The chain
is recreated after the device-idle of a swapchain recreate. Per-slot target
duplication remains the future optimization if overlapping GPU execution
matters; the chain is the correctness floor.

*Cross-frame overlap evaluation (issue #506).* Keeping the conservative
`m_prevFrameDone` chain is the intentional decision for the current engine:
overlapping two frames on the GPU would require duplicating every shared
render-graph target (HDR color, scene depth, shadow cascades, water history,
bloom chain, AO, and exposure history) plus their
per-frame descriptors, multiplying transient VRAM footprint and resize
complexity while offering limited gain on single-queue desktop GPUs where
CPU recording already overlaps across both frame slots. Revisit only with
measured GPU-bubble profiles showing CPU/GPU stalls that outweigh the VRAM
cost of per-slot targets.

Resize, VSync, and out-of-date requests are deferred to the next pre-acquire
frame boundary. `Engine` recreates the swapchain there, resets
`VkFrameContext`'s per-image associations, refreshes `WorldRenderer` targets,
and notifies ImGui. No UI callback destroys WSI resources for an image already
acquired by the current frame.

### Present mode and VSync contract

`VkSwapchain` applies a strict two-mode policy:

- VSync on selects `VK_PRESENT_MODE_FIFO_KHR`.
- VSync off selects `VK_PRESENT_MODE_IMMEDIATE_KHR`. There is no application
  sleep, frame limiter, `MAILBOX`, `FIFO_RELAXED`, or `FIFO` fallback.

If a surface does not expose `IMMEDIATE`, disabling VSync is rejected explicitly
instead of silently retaining refresh-paced presentation. F10 and the Graphics
panel (Display category, issue #185) recreate the swapchain immediately and
display the active Vulkan mode.
The same path is reproducible from the CLI with `--vsync on|off`; combining it
with `--benchmark <seconds>` measures either mode without changing the requested
setting.

---

## 3. Frame graph

### 3.1 Ownership

```text
Engine
  ├── VkContext, VkSwapchain
  ├── VkFrameContext          ← acquire / submit / present
  ├── StagingRing, GpuResourceRetire
  └── WorldRenderer           ← record only
        ├── TextureManager
        ├── MobRenderer        ← passive mobs (opaque + shadow cascades)
        ├── ShadowPass
        ├── OpaquePass  (+ MobRenderer then OverlayRenderer at end of opaque render)
        ├── WaterPass
        ├── SkyPass
        └── PostStack
```

### 3.2 Pass order (one frame)

Recorded in `WorldRenderer::recordFrame` (see `WorldRenderer.cpp`):

| Step | Owner | Writes | Notes |
|------|--------|--------|--------|
| 0 | **preRecord** callback | mesh GPU buffers | `Engine` records `uploadPendingMeshes` + transfer→vertex barrier here, before draws |
| 1 | **ShadowPass** | Cascaded depth array | Directional sun; leaf wind in shadow VS; per cascade, **`MobRenderer::record`** alpha-cuts mobs into the same depth attachment (`GpuPass::MobShadow0-2`) |
| 2 | **OpaquePass** and SSAO | Scene depth, then AO, then HDR color | `recordDepth` draws solid terrain (no fragment shader), cutout terrain, mobs and items into the scene depth. `PostStack::recordSsao` computes AO from it. `record` lights the same terrain draws with an `EQUAL` depth test, then **`MobRenderer::record`**, **`ItemEntityRenderer::record`** and **`OverlayRenderer::record`**, into a single HDR attachment |
| 3 | **WaterPass** | HDR (opaque write, no blending) | History color/depth for refraction; set2 scene samples |
| 4 | **SkyPass** | HDR (plus the god-ray source in the legacy comparison), depth test | Procedural sky, sun/moon/stars/clouds |
| 5 | **PostStack** | Swapchain or slot-local linear SDR target | Exposure metering (auto only) → bloom → god rays → composite → spatial AA (FXAA 3.11, only when enabled) |
| 6 | **Game UI** (opt-in) | sRGB swapchain (load) or slot-local linear SDR target | Source-over in display-linear RGB. UNORM output uses a final encode pass. |
| 7 | **Developer UI** callback | Swapchain (load) | Existing ImGui overlay after Game UI and any final encode. |

See [Game UI renderer](game-ui-renderer.md) for composition, capture and resource lifetime.
See [Material System V2](rendering-materials.md) for the surface radiance, SSAO and optical tag contracts.

**Overlays are not a separate post-sky pass.** They run at the end of **OpaquePass** while HDR/depth are still the color/depth attachments (`OpaquePass.cpp`).

### 3.3 Descriptor sets (world geometry)

Typical world layout:

| Set | Contents |
|-----|----------|
| **set0** | Frame UBO + **MaterialTable** UBO |
| **set1** | Texture array + shadow map array + samplers + read-only surface detail buffer |
| **set2** (water) | Scene history color + depth for refraction |

Push constants carry cascade index / shadow time for the shadow path where needed.

---

## 4. Pass modules

### ShadowPass (`Renderer/ShadowPass.*`)

- **Cascaded shadow maps (CSM):** `shadow::kCascadeCount` (**3**), practical splits (`ShadowCascades.hpp`).
- Depth array image + one **comparison sampler** (`LESS_OR_EQUAL`, border = lit); light matrices computed in `WorldRenderer::updateFrameUBO`.
- **World-stable texel grid** (issue #137): the light basis is a pure rotation, each cascade's ortho extent is a slice **bounding-sphere radius** (rotation-invariant), and the view anchor is the sphere center snapped to the texel grid **in the absolute light frame** — the grid only moves in whole-texel steps under camera translation/rotation (asserted by `RenderHelpers`).
- `FrameUBO::cascadeBiasScales.xyz` holds normalized depth per world texel (`worldUnitsPerTexel/depthSpan`), multiplied by `shadow::kReceiverBiasTexels` in `csm.inc.glsl`. Its `.w` reports the map resolution used to compute that bias. `cascadeTexelWorldSizes.xyz` holds world units per texel, which size the normal offset, the filter and the debug density view. Its `.w` holds the receiver tap budget.
- **Receiver bias** (issue #565): the receiver moves along its geometric normal by `(filter radius + 1) * sin(light angle)` texels, enough for a tilted plane to clear the whole filter disk. The depth bias is then a constant half texel. Surfaces facing away from the light get 1.5 blocks of extra depth, so back-lit leaves still transmit light through their own block. The raster bias stays 1.75 constant and 2.5 slope with front-face culling. Tune these terms together. `RenderHelpers` checks that the GLSL constants match `ShadowCascades.hpp`.
- **Filter radius** (issue #565): the disk targets 0.25 world units in every cascade, clamped to 1.5–4 texels. Cascade 0 therefore has the same penumbra on Medium and High. Coarse far cascades hit the lower clamp and stay softer.
- Terrain, mobs, dropped items and water share `sampleDirectionalShadow` in `csm.inc.glsl`. Performance, Low, Medium, High and Cinematic use 1, 4, 8, 12 and 12 comparisons per cascade (with Performance using a single hardware 2×2 PCF lookup and 2 active cascades capped at 96 m). A blend band samples two cascades with the same per-tier budget. An unset budget uses the original 12-tap filter. The Poisson disk still rotates using the world-stable light-grid texel, with the radius derived from the dimensions of the bound shadow map. The same bias and blend bands apply at every tier. The single-tap Performance path has no disk and offsets by one texel.
- **Quality tier** (issue #137): `PostProcessSettings::shadowMapSize` (512 Performance, 1024 Low/Medium, 2048 High/Cinematic presets) recreates the shadow array deferred (`WorldRenderer::applyShadowMapSize` → device idle, rebuild, rewrite receiver descriptors incl. mob sets); CLI override `--shadow-size N`. Debug visualization modes (cascade index / blend bands / texel density / receiver depth) via `ShaderParameters::shadowDebug` → `FrameUBO::visualParams.w`, read by `terrain.frag.glsl`.
- Pipelines: `shadow_solid.vert` (vertex-only depth fast-Z, no fragment shader) for solid block index ranges whenever `TextureManager::allSolidBlocksOpaque()` holds for the active resource pack, followed by `shadow.vert` / `shadow.frag` (alpha-tested) for cutout ranges (leaves, glass, cactus, small detail plants). Performance mode skips small detail plant casters and restricts shadows to 2 cascades.
- Shadow receiver culling (`FT_VOX_CULL_FAR_SHADOW_RECEIVERS`, default on) clears a cascade without drawing it when no visible receiver samples it, and drops the casters that cannot shadow the receivers of the others ([details](rendering-pass-work.md#shadow-receiver-culling-393-610)). Every shader that samples the shadow map needs its receivers in `WorldRenderer::collectShadowReceivers`.
- Both this culling and opaque section frustum culling (`FT_VOX_CULL_OPAQUE_SECTIONS`, default on) can be disabled with `=0` for diagnostics.
- The last split is `effectiveShadowCascadeFar()`: `RenderSettings::shadowCascadeFar` (280), never more than `maxRenderDistance`, with a floor of 64. Terrain is fogged out at 95% of the view distance, so a shorter view distance only packs the same map resolution into a shorter range. The split limits both view depth and XZ range. Receivers fade over its last 10%. Each following cascade includes the previous 12% blend band. RenderWorldBridge selects resident chunks in a disk of that radius swept toward the light by shadowDistance (default 160 extra blocks, capped at 320), plus chunk and filter margins. ShadowPass then culls each cascade. Light-space Z expands toward the light by 424 blocks to cover the diagonal of 320 horizontal and 256 vertical blocks plus padding. Low-sun occluders beyond the sweep and unloaded chunks are intentionally outside the budget.
- After the chunk test, the shadow pass can reject a full-mesh draw whose padded 16-block section lies outside the cascade raster volume. Single-range LOD meshes retain the whole-chunk test. The candidate counter measures commands after the chunk test and before section culling.
- See [Rendering V2 camera and depth checks](rendering-correctness.md) for the overview policy, evidence and cost measurements.

### OpaquePass (`Renderer/OpaquePass.*`)

- Dynamic rendering in two scopes (#575): `recordDepth` clears and writes the full-res **D32** `sceneDepth`; `record` loads it and writes the **HDR** (`R16G16B16A16_SFLOAT`) attachment. Both are owned by `PostStack`, whose `recordSsao` runs in between and leaves the depth attachment ready for `record`. `record` requires the draws and the depth of the last `recordDepth`. See [the measurements](rendering-materials.md#depth-prepass-and-ao-before-lighting-575).
- Submits opaque chunk geometry through **`vkCmdDrawIndexedIndirect`** from the shared mesh arenas (issue #109), bucketed near-to-far (32 × 16 m buckets) so hardware Early-Z / HSR rejects hidden terrain behind nearer geometry and canopies. Each section's index range is partitioned in `ChunkMeshing` as `[solid | cutout | detail]`, allowing `ShadowPass` and the depth prepass to split solid and cutout faces, and `OpaquePass` to trim distant small foliage (`detailIndexCount`) in Performance mode without extra GPU buffers. Within three coarse Early-Z rings (`0..64 m`, `64..256 m`, `256 m+`), draws are stably grouped by `(vertexPage, indexPage)` (remapping `SectionOcclusion` command indices cleanly), `ShadowPass` groups each cascade stream globally by page pair, consecutive streams within a pass deduplicate identical VB/IB bindings, and `MeshArenas` doubles opaque page size up to `2x` (`256 MiB` vertex / `128 MiB` index, keeping page 0 at `128 / 64 MiB` for `VD<=512`) so high-VD worlds avoid bind churn (issue #609).
- Hidden sections are culled inside the prepass (#577, `SectionOcclusion`). Sections seen a few frames ago are drawn first, then the bounding box of every candidate is tested against that depth, and a visible box enables its section's indirect commands in the same frame. History only chooses what is drawn first, so a section never appears late. Needs `fragmentStoresAndAtomics`; `FT_VOX_CULL_HIDDEN_SECTIONS=0` disables it, and `FT_VOX_DRAW_DIRECT` and the overview camera bypass it. Shadows, water and overlays are not affected. See [the measurements](rendering-pass-work.md#hidden-section-culling-577).
- Then calls **`OverlayRenderer::record`** on the same command buffer before ending the rendering scope (block highlight, chunk borders, demo players).
- Shaders: `terrain.vert` / `terrain.frag`, plus `terrain_depth.frag` for the cutout part of the prepass (also used by items) — diffuse, face bias, sky/block light, CSM + PCF (sun **and** moon), cave fill, screen-space AO on indirect diffuse, scotopic night grade, material wind/emissive/ice.

Terrain, mobs and dropped items use `surface_ambient.inc.glsl` for ambient light. The face normal blends warm ground bounce with cooler overhead light. Twilight contributes its own diffuse fill while the local sky-light level controls how much reaches each surface. On leaf blocks, the material table enables a warm transmission term that peaks when looking toward the sun through a lit crown.

### WaterPass (`Renderer/WaterPass.*`)

[Water V2](rendering-water.md) describes the regional drainage lattice, motion gallery, medium ownership and measured tier costs.

- The pass assembles its bounded command list before copying opaque HDR and depth. Zero emittable commands means zero copies and no water rendering scope. SkyPass issues the attachment barrier before loading HDR and depth from the preceding writer.
- Water draws are bucketed near to far, stably grouped by `(vertexPage, indexPage)` within three coarse distance rings (`0..64 m`, `64..256 m`, `256 m+`), and emitted via `emitGroupedIndirectDraws` (issue #609). The command limit therefore favors nearby buckets while contiguous same-page-pair runs share bindings. Water writes the fully composited color and its depth, and early depth testing can reject hidden fragments. Sky, SSAO, god-ray occlusion and the underwater composite consume the resulting live depth.
- Shaders: `water.vert` / `water.frag`: **geometrically flat water** — the vertex stage applies no displacement and no normal spread (greedy rectangles only share geometry along their edges, so vertex animation broke across rectangle boundaries). All motion is fragment-level and world-anchored: two smooth directional sines with analytic derivatives plus the three-octave value-noise detail field (0.30/0.85/2.10), evaluated from the interpolated world position with analytic interpolation derivatives and downstream travelling components so adjacent rectangles produce identical surface state at the same location. Octaves fade when their feature size approaches the **pixel footprint derived from the projection and resolution** (pixel size at this depth ÷ ray incidence — not `dFdx`, which is constant per primitive and would quantize the normal per greedy triangle), and the far field flattens toward the geometric normal — horizon calm instead of more SSR steps. At wave strength 0 the normal is exactly geometric.
- **Refraction** projects the change in normal from wave motion into camera space with a negative viewport height. The offset scales with the water column and inverse camera depth. Each axis tapers independently near its screen edge. The optical path uses the 3D distance to the accepted floor sample.
- **Flight and distant water** use the D32 clear value (1.0) to identify missing geometry. A depth of 0.999 still represents a valid floor. The renderer passes the full mesh range in `waterSurfaceParams.w`, capped at the view distance. Floor transmission fades into deep scatter with horizontal range before surface-only meshes take over. An absent floor contributes no clear-color radiance.
- Fresnel (F0 = 0.02) keys on a normal flipped toward the observer — unconditionally on the underside, where a per-pixel flip test would shatter the surface into hard Fresnel regions at grazing angles. Sun and moon each use **one roughness-controlled GGX lobe** (`waterSurfaceParams.x`, default 0.12, UI bounds [0.04, 0.35]) with distance-widened roughness, replacing the former pair of fixed-exponent pow lobes; the half-vector is guarded against `V ≈ −L` and the GGX alpha is bounded instead of flooring the denominator (which made the peak non-monotone at low roughness).
- Foam is a thin shoreline band driven by the reconstructed **vertical surface→floor separation** (world Y), lightly modulated by the wave height and **gated on top faces** (a vertical face next to similar-height terrain reconstructs ≈ 0 separation and must not foam); none on the underside. No open-water whitecaps. Foam is lit by the same local-light/sky-reach terms as the water body (no autonomous white in caves or at night).
- **Underside (submerged camera):** detected per fragment (`dot(geoN, V) < 0`); refraction distortion and SSR are disabled and the transmitted boundary background is the **analytic sky** for sky-classified history pixels — the sky renders after this pass and, with depth writing on, could never fill those pixels — with **no in-water attenuation**: the camera→surface medium is the underwater composite's job, so the medium is never counted twice and the boundary does not turn fake teal.
- `sky_radiance.inc.glsl` supplies the normalized day/sunset/night gradient and directional horizon glow to both the sky and water. The [weather field](rendering-weather.md) adds a filtered cloud projection for smooth surfaces and water. Stars and discs stay in the sky pass. Downward reflection directions are not mirrored upward.
- High/Cinematic trace current-frame opaque color/depth (no temporal history or extra world render): 14/26 quadratic-distance steps over 40/64 world units, five bisections at the first crossing and a 0.35 view-space-unit thickness. Hits additionally reject sky depths and silhouette-crossing bilinear neighborhoods; confidence fades at screen edges, grazing horizon directions, long rays and uncertain hits. On SSR pixels a **roughness-scaled 2/4-tap neighborhood blur** averages depth-validated neighbors only (invalid taps do not join the average), so failures fade to the sky fallback without black bands. Vertical faces use the sky fallback. Missing/offscreen geometry cannot be reflected.
- Top-face classification (SSR eligibility, wave-normal masking) and the CSM receiver normal use the flat geometric face normal passed from the vertex stage — never the wave-perturbed shading normal, which oscillates with wave strength and phase and would spatially/temporally toggle SSR and shadow reception on true horizontal faces.
- Refraction uses unfiltered reconstructed depth and validates all four texels in the bilinear color footprint. It rejects foreground samples and depth jumps, backs off distortion up to four times, and falls back to an exact color texel at the original pixel. Clear depth, the underside and zero displacement bypass filtered refraction. Distortion fades at shores and screen edges.
- Medium and above receive the shared CSM policy on top faces. Visibility modulates direct scatter and sun/moon glitter; the refracted opaque color and ambient scatter remain independent of that multiplier.

#### Shared aerial perspective (#354)

[Regional atmosphere](rendering-atmosphere.md) defines the published environment,
integrated layer, surface packing and air/water order. Composite applies air
to tagged opaque terrain and entities, whose radiance already includes AO. Water reads pre-air history
and applies the same air model after optics. A submerged observer uses only
the underwater composite.

- Low/Medium use sky-only reflection; all tiers use depth-safe refraction. Quality is carried in the std140 `waterQuality` vector (steps, range, thickness, signed tier); the surface model in `waterSurfaceParams` (roughness, debug view: 0 off / 1 wave normal / 2 optical path / 3 Fresnel / 4 SSR confidence / 5-7 footprint checks / 8 current / 9 type / 10 foam / 11 medium — also exposed under Render Debug > Water view and via `FT_VOX_WATER_DEBUG` in the audit). No additional images or vertex-format changes. See [issue #139 measurements](benchmarks/issue139-water/README.md).

### SkyPass (`Renderer/SkyPass.*`)

- Standalone sky (not part of post).
- `PostStack::recordClouds` first traces the clouds at half size into bloom level 0, which bloom overwrites later in the frame. `skybox_half_clouds.frag.spv` (`skybox.frag.glsl` with `-DFT_VOX_HALF_CLOUDS=1`) interpolates them and traces outlines at full size. `halfSizeClouds = false` binds `skybox.frag.spv`, one ray per pixel. See [Half-size clouds](rendering-weather.md#half-size-clouds-611).
- HDR scene only by default. The legacy radial comparison adds a second **god-ray source** attachment via `skybox_legacy.frag.spv` — a build variant of `skybox.frag.glsl` compiled with `-DFT_VOX_LEGACY_RAYS=1` (CMakeLists.txt), not a separate source file. This full-size RGBA16F image exists only while the comparison is enabled (issue #576).
- Shaders: `skybox.vert` / `skybox.frag`.

### PostStack (`Renderer/PostStack.*`)

Fullscreen chain on a unit quad (`fullscreen.vert`):

| Stage | Shader | Default behavior when disabled |
|-------|--------|--------------------------------|
| SSAO (half-res RGBA8), before the lit pass | `ssao.frag` | Skip; the lit pass reads no AO (`moonDir.w = 0`) |
| AO bilateral upsample (full-res R8), before the lit pass | `ssaoUpsample.frag` | Skip; composite debug views sample **1×1 white** AO |
| Exposure metering (auto, issue #140) | `luminance_downsample.frag`, `exposure_adapt.frag` | Skip all metering passes; composite uses the exact manual exposure |
| [Bloom extraction and mip chain](rendering-post.md#bloom-chain-issue-570) | `bloomExtract.frag`, `bloomBlur.frag` | Skip; composite samples **1×1 black** |
| Light shafts | `shafts.frag` or legacy `godRays.frag` | Skip unless `lighting::godRaysPassActive`; black default |
| Upscale / Spatial AA (`outputExt`) | `fxaa.frag` or `upscale.frag` | When `PostProcessSettings::renderScale < 1.0` (CLI `--render-scale <0.5..1.0>`, Graphics ▸ General), scene + post targets render at `sceneExt` while `fxaa.frag` (AA on) or lightweight CAS-sharpened `upscale.frag` (AA off) resolves `m_ldr` to full native `outputExt`; Game UI and Developer UI always render at native resolution. |
| Composite | `composite.frag` | Tonemap, grade, grain, vignette; camera-underwater medium transport skipped. Writes the swapchain when spatial AA is off, or the full-res sRGB-encoded LDR AA-source target (`A2B10G10R10_UNORM`) when it is on |
| Spatial AA (issue #143) | `fxaa.frag` | Skip; composite renders straight to the swapchain (no LDR intermediate) |

True **1×1 defaults** live on `PostStack` (`m_defaultBlack`, `m_defaultWhiteR8`). Selection is pure helper logic in `PostDefaults.hpp` (`postCompositeSources`) so composite never samples half-res targets that were not written this frame.

#### Shaft lighting (#354) and legacy comparison (#158)

Production uses scene depth and the CSM array in a half-resolution midpoint
integration. The following projection convention applies exclusively to the
developer radial comparison, which replaces that integration when selected.


`WorldRenderer::recordSceneAndPost` projects the sun (`camPos + sunDir·500`)
through the frame view/projection and converts the NDC result with
`screenspace::ndcToFramebufferUv` (see **Viewport / UV convention** above)
before passing it as `godRays.frag`'s `sunScreenPos` push constant — the
fullscreen UV domain the radial march (`vUV - sunScreenPos`) samples in.
`sunClip.w <= 0` (sun behind the camera) or a `sunScreen` outside `[0, 1]`
forces `sunVisibility = 0`, which both gates the pass
(`lighting::godRaysPassActive`) and scales its output. The visual-regression
`godray_alignment` check pins the scattering center on the projected sun
(off-center sunset, depth occlusion on/off, plus the off-frame gating
contract).

#### SSAO — GTAO-style horizon AO (issue #138)

Normal-aware horizon-based ambient occlusion, replacing the old depth-difference estimator (whose compensating high AO floor and damping are gone):

```text
full-res depth of the prepass (nearest)
  -> ssao.frag (half-res): raw AO + encoded view-space normal
     target: R8G8B8A8_UNORM (r = AO, gb = normal.xy * 0.5 + 0.5, a = normal.z * 0.5 + 0.5)
  -> ssaoUpsample.frag (full-res): joint bilateral upsample (texel-exact texelFetch on the
     four true half-res texels, nearest compatible fallback)
     target: R8_UNORM (upsampled/denoised AO)
  -> lit pass: set 0 binding 3 = final AO, on indirect diffuse
  -> composite.frag: b3 = final AO, b4 = raw half-res RGBA (debug views only)
```

The raw pass and upsampler use the same full-resolution pixel at index 2p + 1 for each half-resolution texel p, clamped for singleton axes. A tap outside three depth sigmas has zero weight even if it is the only sample. Sigma is 2% of absolute view Z clamped to 0.025–0.15 blocks. No compatible tap means unoccluded.

- **Estimator:** per pixel, view position and a camera-facing normal are reconstructed from depth (edge-aware central differences, orientation fixed by `dot(N, normalize(P))` so it is UV/y-flip independent). Each slice builds an exact frame: `zeta = cross(dq, V)` is the **slice-plane normal** (never an elevation axis — every sample vector lies in the plane, so `dot(v, zeta) == 0`), the in-plane axes are `xi = cross(V, zeta)` (horizontal) and `eta = -V` (elevation, toward the camera). `steps` samples are marched per slice with mid-bin placement (the outermost sample never sits on the radius boundary where falloff reaches zero). For each side (+xi / −xi, each parameterized on its own axis so angles stay in [−π/2, π/2]), `N` is projected into the slice plane with magnitude `m = length(vec2(dot(N, xi), dot(N, eta)))` — slices with `m ≈ 0` (normal parallel to the slice normal) carry no Lambert weight and are skipped. For a sample horizon `h` above the tangent bound `thetaN − pi/2`, the exact Lambert-weighted occluded arc is

    m · (1 + sin(h − thetaN))

The distance falloff is applied per sample before the side-local maximum, so farther samples cannot reduce the existing occlusion (monotone horizon). Any non-sky forward sample occludes (the signed horizon vs the tangent plane decides; "object on the ground in front of P" and "crease beside P" both register); self-occlusion is suppressed by the tangent-plane clamp. Slice rotation uses per-pixel interleaved-gradient-noise jitter — **deterministic, no time term** — so the visual-regression harness stays reproducible.
- **View-space semantics** (meters):
  - `ssaoRadius` — occluder search radius around the pixel's view-space position at the pixel's view depth, **isotropic**: the UV step per slice direction is derived from both per-axis FOV scales (`invProj[0][0]` horizontal, `invProj[1][1]` vertical).
- **Output/application:** the half-res shader writes raw AO only — no internal floor, no damping, no intensity. The lit pass (`surface_lighting.inc.glsl`, set 0 binding 3) applies `mix(1, ao, clamp(ssaoIntensity, 0, 0.85))` (matching `lighting::clampSsaoIntensity`) and then the safety-only floor `max(ao, 0.10)` (= `lighting::kSsaoAoFloor`; must match), and keeps the stronger of this and vertex AO on indirect diffuse.
- **Presets** (`PostProcessSettings::applyPreset`; cost scales with directions × steps):
  tier values (SSAO on/radius/intensity/directions × steps, and every other
  preset limit) are owned by the master preset table in
  [rendering-v2.md](rendering-v2.md#what-the-timestamps-cover); the measurements
  below are this doc's evidence.

  GPU cost per enabled tier (RTX 4070 Ti, 1920×1080, `--seed 42 --quality <tier> --benchmark 30 --vsync off`, clean tree at the final commit; the `GpuPass::Ssao` interval covers SSAO + upsample; High/Cinematic include the #148 2048 shadow maps and #149's anisotropic atlas): **Medium 4×3 = 0.058 ms**, **High 6×4 = 0.088 ms**, **Cinematic 8×4 = 0.098 ms** (Post chain 0.176 / 0.229 / 0.249 ms respectively; raw reports are not committed — retention policy in `docs/benchmarks/README.md`). Temporal stability: the harness renders `noon_terrain` at two poses 0.125 units apart under SSAO on / SSAO off / isolated final-AO buffer; the isolated AO buffer must satisfy mean ≤ 20/255, p99 ≤ 40/255 and ≤ 1 % of pixels above 20/255 — measured **mean 1.300, p99 11.0, frac>20 0.03 %** — and the composited AO-on delta must stay within the SSAO-off parallax baseline (measured ratio 0.998).
- **Debug views:** Render Debug → **SSAO view** (Off / AO (final) / AO (raw) / Normals (view)); passed to composite as push constant `p4.w`. Debug output bypasses tonemap/grade but still applies the swapchain output-transfer contract (`linearToSrgb` on UNORM + SRGB_NONLINEAR). Render Debug owns the selector. Disabling SSAO gates the effective view to Off while preset changes preserve the stored selection. The encoded normal is `gb = xy`, `a = z` (the z sign is stored, not reconstructed).
HDR RGBA16F -> 64x64 -> 16x16 -> 4x4 R32F log-luminance   luminance_downsample.frag.glsl
4x4 -> 1x1 R32F (debug) + 16-byte state SSBO write         exposure_adapt.frag.glsl
- **Metering — clipped log-average:** each downsample stage averages 16 spread taps of log2 luminance, every sample clipped to [−8, +8] EV so sun-disc/emissive pixels cannot dominate the mean. The HDR stage samples through the linear sampler (RGBA16F is always filterable); the smaller stages use nearest. `exposure_adapt` averages the 4×4 into the meter reading and derives `targetEv = clamp(log2(middleGrey) − meteredLogLum + compensationEv, minEv, maxEv)`, `exposure = 2^targetEv`.
- **State & sync:** `exposure_adapt` writes a 16-byte `autoexposure::ExposureGpuState` `{adaptedExposure, targetExposure, meteredLogLum, clampState}` into a host-visible persistent-mapped SSBO, **one per frame-in-flight**. A buffer barrier (fragment-shader write → read) orders the adapt write before the composite read within the frame; cross-slot hazards are covered by the existing per-slot fence wait in `VkFrameContext::beginFrame`. The CPU debug readout copies the current slot's buffer at the top of `recordExposure` — after that slot's fence was already waited — so there is no readback and no new synchronization on the hot path. This is the engine's only fragment-stage SSBO write; `fragmentStoresAndAtomics` is queried in `VkContext` and **optional** (when absent, auto-exposure is disabled and the engine stays on the manual-exposure path).

#### Auto exposure — HDR luminance metering + temporal adaptation (issue #140)

Graphics-only reduction (no compute, no readback on the hot path), recorded at the top of `PostStack::recordPost` when auto exposure is enabled — it meters the **raw scene HDR before tone mapping and before bloom/god-rays are added**:

```text
HDR RGBA16F (SHADER_READ)
  -> luminance_downsample.frag: HDR -> 64x64 -> 16x16 -> 4x4, R32F log2 luminance
     (16 spread NEAREST taps per /4 stage; only stage 0 converts luminance to
     log2, later stages average the already-converted .r channel; every sample
     clipped to [-8, +8] EV so sun/emissive outliers cannot dominate the mean)
  -> exposure_adapt.frag (4x4 -> 1x1 R32F): exact 16-texelFetch meter average,
     target = clamp(log2(middleGrey) - meteredLogLum + compensationEv, minEv, maxEv)
     temporal: alpha = 1 - exp(-speed*dt), asymmetric speeds (up 3/s while the
     scene brightens, down 1.25/s while it darkens), dt <= 0 is a strict no-op,
     exact settle only when |target - adapted| < 1e-4 (arrival, never step size)
```

- **State model:** ONE shared 16-byte history SSBO (host-visible, persistent across resize — the metering chain has fixed resolution) holds the temporal state, plus per-frame-in-flight CPU-visible snapshots written by the same pass. The history buffer is bound as composite `set 1, binding 6` and read by `resolveExposure()` when push constant `p5.x` (useAutoExposure) is set; the manual path uses the exact `exposure` push value. Cross-frame ordering relies on the `VkFrameContext` inter-submission semaphore chain (review M1 — same-queue submissions are NOT guaranteed to execute in order) plus a `SHADER_WRITE -> SHADER_READ` buffer barrier before the adapt pass for the memory dependency; the same-frame composite read is ordered by a barrier after it. The CPU debug readout copies the current slot's snapshot after that slot's fence was waited (no added synchronization).
- **Mode transitions:** manual mode skips all metering passes (deterministic output, suspended adaptation). Re-enabling auto re-seeds the history from the current manual exposure (rising-edge detection; also forced on first use), so there is no hidden jump. A swapchain resize keeps the adaptation running seamlessly.
- **Settings** (all reset by `applyPreset`; CPU mirror + unit tests in `Renderer/AutoExposure.hpp` — the GLSL formulas must stay in sync):

  | Setting | Default | Semantics |
  |--------|------|-----------|
  | `autoExposureEnabled` | on | Meters HDR luminance and adapts exposure over time |
  | `exposure` | 1.25 | Exact manual exposure (auto off) |
  | `exposureCompensation` | 0.0 | EV stops on the auto path (0 neutral, +1 = 2x brighter target) |
  | `autoExposureMiddleGrey` | 0.18 | Target mean linear luminance after exposure, before tone mapping |
  | `autoExposureMinEv / MaxEv` | -4 / +1 | Clamp on the target exposure (`exposure = 2^ev`) |
  | `autoExposureSpeedUp / SpeedDown` | 3.0 / 1.25 | Inverse seconds, frame-rate independent |

  The 0.18 key replaces the former 1.0 key, which drove average scene
  luminance into the ACES shoulder and washed out sky/snow. The +1 EV gain
  ceiling (2x, formerly 16x) preserves night/cave darkness instead of lifting
  ambient-only surfaces to daylight. These defaults apply to every quality
  preset; manual exposure and temporal integration are unchanged.

- **Device support:** requires `fragmentStoresAndAtomics` (queried in `VkContext`); when absent the engine stays on the manual path instead of failing.
- **Diagnostics:** Graphics panel controls (auto toggle, compensation, middle grey, EV limits, speeds), profiler readouts (metered EV, current/target exposure, clamp state) fed by an on-demand snapshot copy (`refreshExposureReadout`, ~10 Hz while the profiler panel is visible — the only GPU->CPU traffic of the feature, zero when the panel is closed), and a dedicated `GpuPass::Exposure` timestamp row (nested inside the Post pass timing). Measured cost (RTX 4070 Ti, seed 42 benchmark, Release, base 12acedd vs head f04e564): Post pass 0.317 -> 0.383 ms — delta about +0.07 ms (0.06-0.09 ms across runs; the Post bracket includes the Exposure sub-pass), Exposure sub-pass alone reads ~0.12 ms, score unchanged (raw reports not committed — retention policy in `docs/benchmarks/README.md`).


#### Camera-underwater medium transport (issue #144)

When `PostProcessSettings::underwater` is set, `composite.frag` applies underwater light transport **in linear HDR, before exposure/tonemap** — replacing the old flat teal tint + screen-space UV shimmer:

- **Bindings:** composite binds the frame uniform set (**set 0** — `FrameUBO`: view/projection matrices, camera position, sun/moon directions, day/sunset/night factors) plus a **set 1** holding its five texture samplers, **binding 5 = the live scene depth buffer** (D32, full resolution, already in `SHADER_READ_ONLY_OPTIMAL` during post) and **binding 6 = the auto-exposure history SSBO from #140** (the same single shared buffer the adapt pass writes — not a per-frame copy).
- **Depth reconstruction:** per pixel, view distance is linearized from scene depth with the GLM `RH_ZO` projection terms (exactly like the water pass) and world position is rebuilt along the view ray (camera position + unprojected NDC ray rotated to world by the view basis). The NDC y reconstruction is **mirrored** (`1 - 2·uv.y`): the production viewport has negative height, so `gl_FragCoord.y = 0` is `ndc.y = +1` — the earlier un-mirrored form reconstructed a vertically mirrored world that stayed invisible while the transport only consumed path lengths (issue #135). Sky/far-plane depth caps the reconstructed point at ~28 m, and the **optical path** is separated from the scene distance: an upward view ray ends at the local surface plane (`p6.x`), so extinction follows the true in-water path length.
- **Extinction + in-scatter (Beer–Lambert):** `transmittance = exp(-distance * WATER_SIGMA)` with `WATER_SIGMA = vec3(0.42, 0.16, 0.10) * 0.35`, and `in-scatter = WATER_SCATTER_COLOR` (`vec3(0.015, 0.14, 0.24)`) `* (1 - exp(-distance * 0.22)) *` an ambient day/sunset term. These generic defaults are adjusted by the regional medium and live in the shared include `ressources/shaders/vulkan/water_optics.inc.glsl`, used by **both** `water.frag.glsl` (surface water) and `composite.frag.glsl` (camera underwater) — one documented source for the medium's optical constants.
- **Caustics:** a procedural value-noise pattern (shared helper in the same include) from the reconstructed world XZ + time, added as light before tonemap. Gates: sun elevation (smoothstep on `sunDir.y`), depth below the local water surface (exponential fade), an upward-facing factor derived from depth-buffer gradient normals, and the final SSAO term — so occluded/dark cave floors are not brightened as if sunlit. Since the water pass writes its surface into the depth buffer, a hit reconstructed **on the local surface plane** (`worldPos.y > surfaceY - 0.5`) is the boundary itself, not floor: caustics are skipped for those pixels, otherwise the underside of the surface picks up a projected caustic web.
- **Quality tiers:** per-preset underwater and caustics models are owned by the
  Reflection decisions table in
  [rendering-water.md](rendering-water.md#reflection-decisions).

- **Surface blend:** `Engine` still samples the camera voxel each frame (`WorldCollisionView`, `Medium::Water`) to set the underwater flag — unchanged — and additionally scans up the column to the local water surface. The surface Y reaches composite via push constant `p6`; the submersion factor (camera Y vs surface Y) blends the effect in over roughly the first half-metre below the surface, so crossing the boundary no longer snaps a full-screen filter on/off. The sentinel value `1e9` means "unknown surface → fully submerged" (debug toggles). When the surface is known, upward view rays also intersect that plane optically: the extinction path ends at the surface (scene distance keeps locating the geometry), so looking at the sky from just below the surface is nearly clear instead of suffering the full sky-column extinction.
- **Division of responsibilities with exposure (issue #140):** underwater extinction, in-scatter and caustics are scene-medium light transport applied inside composite **before** exposure; the auto-exposure system (HDR metering + temporal adaptation) meters the raw scene HDR **before** composite and owns how the tonemapped result is mapped to display brightness. The underwater medium therefore never feeds back into its own exposure — no runaway darkening/adaptation loop. There is no separate underwater exposure multiplier — the `underwaterStrength` slider only blends the medium effect in; it does not touch exposure. Composite consumes both: `resolveExposure()` picks the adapted auto value or the exact manual setting (`p5.x`), while the medium terms travel in `p6`.
- **Profiling:** a nested `GpuPass::Composite` interval is recorded around the composite draw inside `GpuPass::Post` (same nested pattern as `GpuPass::Exposure`), so underwater/composite GPU cost is measurable separately from the metering pass.

#### Spatial AA — FXAA 3.11 (issue #143)

A dedicated fullscreen pass **after composite**, replacing the abbreviated
in-composite approximation that used to run on linear HDR. When spatial AA is
enabled, composite stops writing the swapchain and lands its tone-mapped,
graded LDR (sRGB-encoded) in a full-res intermediate instead:

```text
composite.frag (tonemap + grade + underwater medium, sRGB-encoded)
  -> full-res ldrColor target (A2B10G10R10_UNORM, w·h·4 bytes ≈ 8.3 MB @1080p)
  -> fxaa.frag (FXAA 3.11 quality path) -> swapchain
```

- **Why after composite:** FXAA is designed for the final LDR image — edge
  detection and blending run on **sRGB-encoded tone-mapped** values through
  Rec. 601 perceptual luma, never on linear HDR (see the color-space contract
  below). The extra target is **always allocated** (so the runtime toggle
  needs no reallocation) but only rendered into / sampled while AA is on.
- **Algorithm:** FXAA 3.11 "quality" preset 12 — unrolled span-search steps
  1.0 / 1.5 / 2.0 / 4.0 / 12.0, tuning `subpix = 0.75`, `edgeThreshold =
  0.166`, `edgeThresholdMin = 0.0833`. Ported from NVIDIA's reference
  `FXAA3_11.h` (Fxaa3_11, © 2014 NVIDIA CORPORATION, BSD-3-Clause): the full
  license notice is preserved at the top of `fxaa.frag.glsl` and must also be
  reproduced in documentation accompanying any binary distribution.
- **Phase H** adds a bounded symmetric blend on edges with contrast along both axes. See [post and motion](rendering-post.md).
- **Debug views:** the SSAO and atmosphere debug views (Graphics panel) bypass the AA pass —
  diagnostics render straight to the swapchain unfiltered.
- **Output transfer:** the pass mirrors composite's contract — when the
  swapchain is a hardware-sRGB attachment it decodes the sRGB-encoded input
  back to display-linear before writing (the attachment re-encodes on write);
  on the UNORM + shader-encode path the already-encoded values pass through
  unchanged. Either way the frame keeps exactly one linear→sRGB encode.
- **Presets/policy:** `PostProcessSettings::fxaaEnabled` (default on) — Low
  drops AA entirely, Medium/High/Cinematic keep the pass on. When disabled the
  pass is skipped and composite renders straight to the swapchain (the legacy
  path, unchanged).
- **Profiling:** a nested `GpuPass::SpatialAA` timestamp ("AA (FXAA)") beside
  `GpuPass::Composite` inside `GpuPass::Post`.

### Color-space contract (`Renderer/ColorSpace.hpp`, issue #135)

One explicit end-to-end contract; helpers, format policy and unit tests live in `ColorSpace.hpp`:

```text
sRGB-authored albedo PNG
  --hardware sRGB decode (sRGB image format)-->
linear RGB
  -> all lighting / fog / HDR post in linear space
  -> exposure, tone mapping and creative grade in display-linear space
  -> optional perceptual FXAA with decode for linear destinations
  -> linear Game UI composition when active
  --hardware sRGB or explicit UNORM conversion-->
display
```

- **Albedo textures** (block atlas + mob textures, bundled or resource-pack) are uploaded as `VK_FORMAT_R8G8B8A8_SRGB` (`colorspace::kAlbedoTextureFormat`) so Vulkan decodes sRGB→linear on sample. Alpha is untouched (sRGB affects RGB only). Non-color data (depth, AO, masks, HDR targets) stays UNORM/float — never sRGB. `test_mob_render` asserts the *actually created* GPU images are sRGB for both the atlas and mob textures.
- **Biome tint colors are sRGB-authored**: `BiomeConfig` grass/foliage colors are display-domain values quantized to RGB8 (like texture pixels); `terrain.vert` decodes them via `srgbToLinear` before `terrain.frag` mixes the tint with the linear-decoded albedo.
- **Output transfer is decided from the {`VkFormat`, `VkColorSpaceKHR`} pair** (`colorspace::classifyOutputTransfer`), not the format alone: the presentation engine interprets pixel values through the color space. Policy is strictly SDR — `VkSwapchain` prefers an sRGB image format + `SRGB_NONLINEAR` (hardware encode on attachment write), accepts the UNORM equivalent + `SRGB_NONLINEAR` (composite encodes via `linearToSrgb`), and *refuses* anything else (HDR10/PQ, Display-P3, extended sRGB…) instead of guessing a transfer. `PostStack::createPipelines` throws on `OutputTransfer::Unsupported` and passes the shader-encode flag to `composite.frag` as push-constant `p4.z`. No double transfer either way; both paths converge on exactly one linear→sRGB encode (asserted by `simulateDisplayOutput` parity tests).
- **Luminance weights are per-domain**: physical luminance on *linear* RGB uses Rec. 709 weights (`kRec709Luma` — terrain saturation, scotopic night, biome tint luminance); grain uses a fixed screen-space pattern after grading. FXAA (issue #143) runs on the sRGB-encoded post-tonemap LDR intermediate — edge detection and blending happen in that perceptual space through Rec. 601 luma, never on linear HDR. Shared GLSL transfers live in `colorspace.inc.glsl`.
- **`gamma` setting is a creative midtone grade** (default 1.0 = neutral display-linear), applied after tone mapping and before the final sRGB transfer — it is *not* a framebuffer transfer function and must not be used to compensate format semantics. The neutral epsilon (|γ−1| ≤ 0.001 skips the grade) is mirrored exactly between `ColorSpace.hpp` and `composite.frag`.

### OverlayRenderer (`Renderer/OverlayRenderer.*`)

- Block highlight, player markers, optional chunk borders.
- Invoked **from OpaquePass** (not a standalone step after sky).
- Shaders: `overlay.vert` / `overlay.frag`.

### MobRenderer (`Renderer/MobRenderer.*` + `Entities/MobModel.*`)

Draws the passive mobs (cow / pig / sheep / chicken — simulation in [`engine-architecture.md`](engine-architecture.md) §9).

- **Static geometry, instanced transforms:** all four species are baked once into
  one shared vertex buffer (`Entities/MobModel`, Minecraft box-UV unfolding with
  horns / snout / fleece layers / beak / wings). Each frame, `prepare` writes one
  `Instance {mat4 model, vec4 uvScale, vec4 localLight}` per body part into a per-frame-in-flight
  mapped buffer — no per-animal mesh rebuilds or uploads.
- **Local voxel lighting (issue #128):** entities sample the continuous voxel lighting field
  (skylight + propagated RGB4 block light from #141) with bounded trilinear interpolation
  via `RenderWorldBridge::sampleSmoothedLight` (the Engine samples it per mob after taking
  the simulation's mob snapshots — issue #208 removed the former `ChunkMobWorld` light seam).
  `prepare` writes
  `localLight = vec4(skylight, blockR, blockG, blockB)` into the instance buffer.
  `mob.vert.glsl` forwards `vSkyLight` and `vBlockLightRGB` to `mob.frag.glsl`, which
  faithfully matches terrain lighting semantics:
  - Directional celestial light gated by local `sunReach * (1.0 - shadow)`
  - Shared cave-to-outdoor ambient transition via `surfaceAmbient(norm, sky)`
  - Per-source colored linear RGB block light with quadratic falloff `blockFill * blockPeak * blockLightScale`
  - Shared cascaded shadow map (CSM) sampling via `sampleDirectionalShadow`
  - Consistent contrast / saturation / scotopic night vision and `sunReach`-gated distance fog via the shared atmosphere contract (`atmosphere_fog.inc.glsl`, issue #159)
- **Visibility:** one frustum test per mob against the camera matrix and the three
  cascade matrices, producing a 4-bit per-mob mask (bit 0 camera, bits 1-3
  cascades) that routes instances into per-pass instance slices (`visibleCount`
  feeds the Overview console panel and counts only bit 0). Casters behind the camera are still drawn
  into shadow cascades.
- **Draws (issue #130):** `record` is called once inside OpaquePass (HDR color + depth, before
  overlays) and once per shadow cascade inside ShadowPass. Push constant = the
  view-projection of the target (camera or cascade); descriptor set 0 is the frame
  set, set 1 is the mob albedo. `prepare` computes each part transform once and
  scatters copies into one contiguous instance slice per pass
  (`[camera][shadow0][shadow1][shadow2]` in the mapped per-frame buffer), then
  emits one instanced `BatchDraw` per populated static part batch (at most one per
  baked `MobPart` — 42 today — instead of one draw per visible mob part), so
  submission scales with the static part/material universe, not mob count ×
  parts. Batch order follows the baked model order, so set-1 binds stay at a
  handful of texture runs per pass; the shadow pipeline adds depth bias and an
  alpha-cut-only fragment shader.
- **Textures (`MobTextures`):** six entity PNGs (`cow_temperate`, `pig_temperate`,
  `sheep`, `sheep_wool`, `sheep_wool_undercoat`, `chicken_temperate`) loaded
  through `ResourcePackReader::readEntityTexture` (`assets/minecraft/textures/entity/…`,
  ZIP or folder packs, wrapped roots for both, classic-name aliases). Both square (64×64)
  and classic (64×32) skins are supported — `uvScale` folds the box UV layout to
  the image aspect. **Mipmapped minification (issue #160):** every skin gets a
  full CPU-generated mip chain (`texture_mips::generateLayerChainRects`, W×H-aware
  and **UV-rect aware** — a mob skin is an atlas of independent box faces whose
  rects come from `entities::mobTextureFaceRects` on the baked model vertices;
  each level's texels are owned by exactly one face, the linear-light
  alpha-coverage filter runs per face, and unused regions become alpha-0
  gutters of the neighboring face color). Because faces sit directly adjacent
  in the atlas, **intra-level sampling stays NEAREST** — LINEAR would blend
  neighboring faces right at their shared border (the GPU seam/LOD regression
  in `test_mob_render` measures exactly this: purity 0.90 vs 0.05 at LOD 2);
  mip SELECTION stays LINEAR so minification transitions stay smooth — that is
  where the measured temporal-stability gain comes from (mip0/nearest vs
  mipmapped A/B over a fixed mob ROI, gate ≥ 10%). The chain is uploaded
  level-by-level with `uploadRgba8Image2DMipChain` (one copy, all levels
  resident before the descriptor set is written; ~+33% device payload for the
  chain). Sampler: NEAREST magnification and minification, LINEAR mip
  selection, clamp to edge; anisotropy stays off — mostly upright box-model
  surfaces showed no gain to justify it. The `NearestMip0` sampler policy
  reproduces the pre-#160 behavior for the A/B, `LinearMips` is the seam-test
  reference.
- **Reload:** part of the failure-atomic resource-pack path. `prepareTextures`
  stages a complete new `Textures` bundle (image, sampler, descriptor pool/sets)
  before `commitTextures` swaps it in; a GPU failure anywhere keeps the previous
  bundle live. `TextureManager::swap` gives the block atlas the same atomicity.
- Profiler passes: `GpuPass::Mobs` (color) and `GpuPass::MobShadow0-2`.

### TextureManager (`Renderer/TextureManager.*`)

- Block **texture array** (`sampler2DArray`) for all solid/water materials (107 layers: core blocks + wood species, climate surfaces, ice, deepslate, etc.; the `kBlockLayers` count is asserted against `TextureType::COUNT`). Uploaded as **sRGB** (`colorspace::kAlbedoTextureFormat`) — see [Color-space contract](#color-space-contract-renderercolorspacehpp-issue-135).
- **Single layer table** `kBlockLayers` in `Renderer/MinecraftTextures.hpp`: Minecraft basename + **bundled fallback** PNG + transparency per `TextureType`. Meshing `TextureManager::isTransparent` and atlas load both use it. Face remap / foliage / ice helpers live here too (`blockTopFace`, `blockIsFoliage`, …).
- Each PNG is decoded **once**; layer size = max frame edge normalized to a
  power of two (min 16); nearest-neighbor into the atlas.
- **Mip chain (CPU-generated):** each decoded RGBA8 layer also gets a full mip
  chain built on the CPU (`Renderer/TextureMips.*`): texels are sRGB-decoded to
  linear light before averaging, color is filtered premultiplied (no fringe),
  and cutout alpha coverage is preserved by a per-level rescale that brings
  each mip's coverage (fraction of texels above the canonical `0.5` threshold —
  shared with the shaders through `ressources/shaders/vulkan/cutout.inc.glsl`
  and `src/Renderer/TextureMips.hpp`) back to the base layer's coverage:
  DirectXTex-style binary search plus quantized tie resolution that
  promotes/demotes individual boundary texels until the covered texel count
  matches the target exactly (Bayer-spread), so isolated same-alpha details
  survive. Fully transparent texels are alpha-bleed dilated with their covered
  neighbors' color on every level including mip 0, so LINEAR filtering never
  darkens cutout edges. Downsampling partitions the source domain in integer
  windows — every source texel contributes exactly once (NPOT edges are never
  dropped), and the canonical layer size is normalized to a power of two
  (min 16). The whole chain is staged and uploaded in one
  `vkCmdCopyBufferToImage` (one copy region per layer × mip,
  layer-major/mip-minor staging layout); a full chain costs ~+33% extra device
  memory for that image.
- **Sampler:** NEAREST magnification (keeps the pixel-art look up close), LINEAR
  minification with LINEAR mip selection, `maxLod = VK_LOD_CLAMP_NONE`. Anisotropy
  is enabled only when the device enabled `samplerAnisotropy`
  (`VkContext::samplerAnisotropyEnabled`), capped at 8x and clamped to the device
  limit; unsupported devices fall back gracefully to 1x.
- Water and shadow passes sample through the same sampler via set1 binding 0.
- Path resolve (explicit pack root only — no getenv in texture code):
  1. `{pack_root}/assets/minecraft/textures/block/<name>.png` when pack is non-empty and file exists
  2. Else `{resourceRoot}textures/<name>.png` when that file exists
  3. Else `{resourceRoot}textures/<bundledFallback>.png` (always one of the shipped core textures)
  - `{resourceRoot}` = `resourceRootPath()` (utils.hpp): the executable's
    `ressources/` when the full tree sits next to the binary, else `./ressources/`.
  - Pack miss (step 1 fails while pack set) is reported; incomplete packs still load via 2/3.
- Pack root resolved at process entry: CLI `--resource-pack` wins over env `FT_VOX_RESOURCE_PACK`, then passed into `Engine` / `WorldRenderer` / `TextureManager`.
- **Opening packs:** `WorldRenderer` opens a `ResourcePacks` (custom + bundled `ResourcePackReader`) once per startup or reload and passes it to `TextureManager::initialize` and `MobRenderer::init` / `prepareTextures`; a custom root that is the bundled ZIP (the startup default) shares one reader. It is dropped when that load ends, so nothing keeps the ZIP open during play and each reload rereads the disk. Readers seek one file handle: use them from the render owner thread only. ZIP entries that map to the same `assets/minecraft/…` path resolve to the first in archive order.
- **In-game:** Graphics panel → Resource pack (`src/Engine/DeveloperUiResourcePack.*`) — path field, **Browse…** (ImGuiFileDialog), **Apply pack** / **Use bundled** → `Engine::applyResourcePack` (sole pack-path owner) → device idle → `WorldRenderer::reloadResourcePack` → failure-atomic `TextureManager::initialize` (build temps, then swap) + rewrite set1. Dialog: vendored `src/ImGuiFileDialog/`.
- Animated strips (e.g. `water_still.png`): first frame only (`width × width` view of the strip buffer, no intermediate copy).
- **World gen** uses the expanded palette (birch/spruce/jungle/acacia/dark oak trees, cactus, ice, red sand/terracotta badlands, deepslate below Y≈16, stone variants). Without a pack, new blocks share oak/sand/stone fallbacks but remain distinct voxel IDs.

---

### Shared mesh arenas + indirect drawing (`Vulkan/MeshArena.*`, issue #109)

- Chunk meshes no longer own one VMA vertex/index allocation each. Four
  **device-local arena** instances (opaque/water x vertex/index) back every
  uploaded mesh, with pages created on demand: 128 MiB vertex and 64 MiB index
  pages for opaque, 8 MiB vertex and 4 MiB index pages for water (issue #601).
  A request larger than a page gets its own page, doubled in size until it fits.
- Each section suballocates an aligned range from its page's first-fit free
  list (vertex ranges align to `sizeof(Vertex)` so `vertexBase` is exact).
  Freeing is **frame-aware**: retired ranges return to the free list after
  `framesInFlight + 1` frames, and fully emptied pages are destroyed through the
  same retire queue - streaming and edits never need `vkDeviceWaitIdle`.
- `allocate()` returns false when VMA cannot back a new page; the upload is
  transactional, so a failed range allocation leaves every slot untouched.
- Published arena ranges are immutable. Every upload plans the touched
  sections, allocates ALL fresh vertex/index ranges for opaque and water
  together (any allocation failure frees the ranges the transaction created
  and leaves every slot, LOD handle and draw count untouched), records the
  copies, atomically swaps in the replacement slot table, and only then
  retires the replaced ranges frame-aware. A rebuilt empty section becomes
  slotless. The synchronous bootstrap (`Chunk::uploadBatchToGPU`) runs the
  same phases over a transient staging buffer capped at 16 MiB (or the
  largest single chunk): all ranges are allocated first, then each batch is
  one blocking submit ending in a transfer -> vertex-input barrier, and a
  chunk is published only after its batch completed. An arena, staging or
  submit failure throws instead of pretending the upload happened: fresh
  ranges return to the arenas and the pending CPU results stay attached for
  a retry.
- Draw submission: each pass collects `Chunk::IndirectDraw` commands - one
  per live section, never merged (section-local indices are rebased by the
  command's `vertexOffset`) - groups them by arena page pair, binds each
  pair once and issues one `vkCmdDrawIndexedIndirect` per group. Commands
  live in host-visible indirect buffers (one per frame in flight per pass),
  written and flushed on the CPU each frame. GPU-driven culling/indirect-count
  remains future work.
- Indices are stored section-local: the indirect command's `vertexOffset`
  performs the rebase on the GPU, so uploads are plain copies (no CPU rebase
  pass). Positions are stored in chunk-local packed 16-byte `Vertex` records;
  per-draw chunk origin is passed via `VoxelDrawData` in a frame-mapped SSBO
  (set 0, binding 2) indexed via `gl_InstanceIndex` (`firstInstance`, issue #110).
- Telemetry: `arena.pages`, `arena.freeBytes`, `arena.highWaterBytes` gauges
  and `arena.binds`, `arena.growEvents` events complement the pre-existing
  `mesh.allocations.*` counters (which now count page creation, not
  per-chunk uploads).

## 5. FrameUBO contract

**Single source of truth:** `src/Renderer/FrameUBO.hpp` (`struct FrameUBO`, `sizeof` **5248**, std140 — 624 bytes of frame parameters plus the 4,624-byte `waterGrid[289]` 17×17 water lattice; enforced by `static_assert` in the header).

At CMake build time, `cmake/GenerateFrameUboGlsl.cmake` parses that header and writes:

```text
<build>/generated/shaders/frame_ubo.inc.glsl   # generated — do not hand-edit
```

World shaders `#include "frame_ubo.inc.glsl"` (glslc `-I` includes the generated build directory; the source tree is never written by a build). Fields include view/projection, three cascade matrices, fog/light/visual params, sun/moon dirs, sky day factors, cascade splits, moon ambient, lighting params (block/emissive/fogY/underwater), and water params. The post **composite** also binds this set (set 0) for the camera-underwater medium transport (view/projection, camera position, sun/moon directions, day/sunset/night factors); the local water-surface Y used by the submersion blend travels via composite push constant `p6`, not the UBO.

**Lane semantics (issue #161 audit):** every lane must have a production consumer or be commented `reserved` in `FrameUBO.hpp` (the generated GLSL inherits those comments). `lightParams.z` carries the atmospheric horizon distance and `visualParams.z` selects material diagnostics. The material-grade knobs (`lightParams.w` colorBoost, `visualParams.x/y` saturation/contrast) are consumed **only** by the terrain and mob lit-material shaders (water and the full-frame post grade are separate — `PostProcessSettings::postSaturation`/`postContrast`); `visualParams.w` is the terrain shadow-debug selector.

CPU fill: `WorldRenderer::updateFrameUBO` from `Camera`, `ShaderParameters`, cascade far (`effectiveShadowCascadeFar(RenderSettings)`), underwater flag (camera voxel sample; the local water-surface scan feeds the composite push constant instead).

---

## 6. Materials and lighting helpers

### MaterialTable (`Renderer/MaterialTable.hpp`)

Lava has a dedicated `LavaSurface` flag: slow UV advection and bounded thermal
emission preserve texture detail. Self-emission bypasses vertex AO, propagated
block-light feedback and the night desaturation grade. This is an opaque
emissive surface, not a screen-space mirror. Colored block-light irradiance
uses the RGB peak as an additional falloff factor, localizing diffuse bounce
without changing the packed light data or its channel ratios.

Water reads packed sky/RGB block light as well. In enclosed areas its SSR
fallback is a dim local-light approximation rather than outdoor sky; sky
glitter, foam and scattering are gated by local skylight. Air fog uses the shared eye and surface reach. SSR still
reflects visible opaque geometry (including lava), with the existing
edge/distance confidence fade; offscreen geometry is unavailable.

The sky column cast and flood include the one-cell chunk border. Sun shafts and submerged caustics sample the camera's local skylight. Sheltered pools scale down the wind-driven normals. Reflection filtering projects a roughness cone at the hit distance.

Opaque terrain writes a negative HDR alpha for lava after alpha testing. Water refraction and the submerged composite use that tag to fade the hot core at a neutral extinction rate of 0.095 per metre. Coloured light on surrounding rock still attenuates with the medium, with a hue guard for warm reflected light.

CPU table → GPU UBO (set0 binding 1). Per `TextureType`:

| Flag / field | Examples |
|--------------|----------|
| Foliage wind | `OAK_LEAVES` |
| Ice specular | `SNOW` |
| Emissive | Ores via `lighting::emissiveIntensityForBlock` |

Terrain and shadow vertices share `foliage_wind.inc.glsl`. A world-space gust travels through crowns with a shorter branch oscillation and a fine ripple. Crossed plants anchor the lower UV edge. Leaf shading follows the resulting displacement while canopy tint stays fixed to the rest position.

The second array in `MaterialTableUBO` supplies roughness, relief strength, dielectric F0 and translucency. Terrain uses GGX with Smith visibility and Schlick Fresnel for directional highlights. Smooth glass, ice and mud also reflect the analytic sky where skylight reaches them. Four neighbouring albedo texels approximate a height gradient on resolved surfaces. The gradient fades with pixel footprint and leaves geometric shadow bias intact. The technique uses the current resource pack and requires no additional texture maps.

### Lighting (`Renderer/Lighting.hpp`, `namespace lighting`)

Pure helpers shared with unit tests (`tests/test_render_helpers.cpp`):

- Height fog / terrain fog amount caps  
- Moon ambient color  
- Cave light floor / fill, sun-shadow weight by sky light  
- SSAO intensity clamp + AO floor (`kSsaoAoFloor`, mirrored in `surface_lighting.inc.glsl`)
- God-ray pass active predicate (`godRaysPassActive`)  
- Block light packing / emissive intensities  

**Colored block light (issue #141).** Propagated block light is RGB, not
scalar. Sources are semantic block data — `lighting::BlockLightSource
{colorLinear, intensity}` from `blockLightSourceForBlock` (LAVA warm
orange/red 15, MAGMA orange 13, REDSTONE_ORE red 14, LAPIS_ORE blue 7,
DIAMOND_ORE cyan 4, EMERALD_ORE green 3, GOLD_ORE yellow 2) — kept
conceptually separate from material self-emission
(`emissiveIntensityForBlock` drives the HDR glow of the surface itself).
The mesher propagates three planar 4-bit channels (`uint8_t` planes;
`Chunk::computeLightField`): same BFS as before, −1 per channel per
6-neighbour step, frontier through air-like cells only, and overlapping
sources combine by **per-channel max** (commutative/associative ⇒ the settled
field is traversal-order independent). Vertex packing uses `packedData` bits
18-21 R / 22-25 G / 26-29 B (sky stays 14-17; 30-31 spare) via
`lighting::packLightBitsRGB4`; `terrain.frag` multiplies albedo by the linear
RGB block light (replacing the old fixed warm tint) while the sky/sun/moon
path stays untouched. Emissive edit invalidation still keys on
`blockLightEmission(type) > 0`.

**Cross-chunk propagation (issue #141 review).** The block-light BFS runs on
a **transient halo domain**: at mesh dispatch the RenderWorldBridge pins the
voxel blocks of the 8 neighbors (4 sides + 4 diagonals — the Manhattan BFS
cannot route light around them) in a `LightHaloSnapshot` — main-thread cost
measured as `mesh.haloCapture`. The worker copies their 15-voxel ring into a
pooled `ChunkLightHalo` (`mesh.haloFill`, issue #599) and the BFS seeds
center *and* ring sources; only the center (+ its 1-voxel face-sampling
shell) is sampled, so border faces read the neighbor side's real propagated
light and no colored-light seams appear at chunk borders.
Missing or still-generating neighbors (state UNLOADED) contribute AIR (no
sources ⇒ no light); a neighbor in transit for a **mesh** job is read
normally — its voxels are immutable while the mesh worker owns it, so one
batch dispatching two adjacent chunks still gives both correct halos — and
light reaches already-meshed neighbors through two invalidation rules: a
light-relevant **edit** within the halo radius of a border dirties the
reachable neighbors, and a chunk **arrival** dirties the neighbors its border
bands can reach for cells that are emissive **or** non-air-like (arriving
blockers change BFS paths through what the halo assumed to be AIR). The
invalidation records the atomic section mask even while the neighbor is
mid-mesh-job; the mask persists across the in-flight build and
`processFinishedJobs` re-arms `GENERATED` after publish, so a race between
edits/arrivals and meshing can never silently drop an invalidation. The
packed RGB4 helpers (`packBlockLightRGB4` etc.) define the representation
contract issue #128 consumes for entities; actual runtime sampling/storage of
the field for entities remains #128's responsibility.

### Cascades (`Renderer/ShadowCascades.hpp`, `namespace shadow`)

- Split computation, light matrices, cascade blend helpers, receiver bias and filter policy.

Settings knobs: `ShaderParameters` and `PostProcessSettings` in `Engine/EngineDefs.hpp`, driven by **GameUI** Graphics panel and quality presets (`GraphicsQualityPreset`: Low / Medium / High / Cinematic via `PostProcessSettings::applyPreset`; spatial AA is off on Low and FXAA 3.11 on from Medium up — issue #143).

---

## 7. Shader catalog

World and post shaders under `ressources/shaders/vulkan/` (GLSL compiled to SPIR-V at build); `frame_ubo.inc.glsl` is generated into the build tree (see §5):

| File | Stage | Used by |
|------|-------|---------|
| `frame_ubo.inc.glsl` | include | Generated FrameUBO block — written to `<build>/generated/shaders/`, not the source shader directory (§5) |
| `water_optics.inc.glsl` | include | Shared water lattice lookup, medium coefficients, floor classification and caustics — `water.frag.glsl` + `composite.frag.glsl` |
| `atmosphere_fog.inc.glsl` | include | Shared camera-to-surface air/aerial-perspective contract (`evaluateAtmosphereFog` / `applyAtmosphereFog`) — `composite.frag.glsl` + `water.frag.glsl` |
| `material_table.inc.glsl` | include | `MaterialTable` UBO declaration (set 0, binding 1: wind/emission/flags, roughness/relief/F0, tone/patina/dampness) — `terrain.frag.glsl`, `item.frag.glsl` |
| `material_grade.inc.glsl` | include | Surface albedo grade (colorBoost / saturation / contrast from `lightParams.w`, `visualParams.x/y`) — `terrain.frag.glsl`, `mob.frag.glsl` |
| `surface_lighting.inc.glsl` | include | Shared lit-surface lighting (celestial + indirect + CSM shadow + cloud visibility via `cloudSunlight`) — `terrain.frag.glsl`, `mob.frag.glsl`, `item.frag.glsl` |
| `surface_tags.inc.glsl` | include | HDR alpha surface-tag constants (`kSurfaceNone`/`kSurfaceDiffuse`/`kSurfaceLava`/`kSurfaceWater`) — `surface_lighting.inc.glsl`, `water_optics.inc.glsl`, `skybox.frag.glsl` |
| `post_look.inc.glsl` | include | Canonical linear-light display mapping (ACES fit, tone/grade look; includes `colorspace.inc.glsl`) — `composite.frag.glsl` |
| `terrain.vert.glsl` / `terrain.frag.glsl` | VS/FS | OpaquePass (lit pass; the vertex shader alone writes solid depth) |
| `terrain_depth.frag.glsl` | FS | Alpha test of the depth prepass: cutout terrain and items |
| `occlusion_box.vert.glsl` / `occlusion_box.frag.glsl` (+ `occlusion_box.inc.glsl`) | VS/FS | SectionOcclusion: section bounding boxes, enable the visible ones |
| `shadow.vert.glsl` / `shadow.frag.glsl` | VS/FS | ShadowPass |
| `water.vert.glsl` / `water.frag.glsl` | VS/FS | WaterPass |
| `skybox.vert.glsl` / `skybox.frag.glsl` | VS/FS | SkyPass |
| `cloud_half.frag.glsl` | FS | `PostStack::recordClouds`, timed in Sky |
| `overlay.vert.glsl` / `overlay.frag.glsl` | VS/FS | OverlayRenderer |
| `mob.vert.glsl` / `mob.frag.glsl` | VS/FS | MobRenderer (lit pass) |
| `mob_shadow.frag.glsl` (+ `mob.vert.glsl`) | VS/FS | MobRenderer (depth prepass and shadow cascades, alpha cut) |
| `item.vert.glsl` / `item.frag.glsl` | VS/FS | ItemEntityRenderer (lit pass) |
| `fullscreen.vert.glsl` | VS | All post passes |
| `ssao.frag.glsl` | FS | PostStack (half-res horizon AO) |
| `ssaoUpsample.frag.glsl` | FS | PostStack (bilateral upsample to full-res AO) |
| `luminance_downsample.frag.glsl` | FS | PostStack (auto-exposure log-luminance metering chain) |
| `exposure_adapt.frag.glsl` | FS | PostStack (auto-exposure adaptation; writes the per-frame state SSBO) |
| `bloomExtract.frag.glsl` / `bloomBlur.frag.glsl` | FS | PostStack |
| `shafts.frag.glsl` | FS | Shadowed half-resolution air scattering |
| `godRays.frag.glsl` | FS | Legacy radial comparison |
| `composite.frag.glsl` | FS | PostStack (tonemap, grade, grain, vignette, camera-underwater medium transport; set 0 = FrameUBO, set 1 = HDR/bloom/god rays/AO×2 + scene depth + exposure history; writes the swapchain when spatial AA is off, the full-res LDR `ldrColor` target when it is on) |
| `fxaa.frag.glsl` | FS | PostStack (spatial AA, issue #143: FXAA 3.11 quality preset 12 over the sRGB-encoded tone-mapped LDR target — full-res `A2B10G10R10_UNORM`, Rec. 601 perceptual luma; decodes back to display-linear on hardware-sRGB swapchains; output = swapchain) |
| `game_ui.vert.glsl` / `game_ui.frag.glsl` | VS/FS | GameUiRenderer (linear-RGB UI composition; see [Game UI renderer](game-ui-renderer.md)) |
| `game_ui_encode.vert.glsl` / `game_ui_encode.frag.glsl` | VS/FS | GameUiRenderer (final sRGB encode pass for UNORM output) |
| `smoke.vert.glsl` / `smoke.frag.glsl` | VS/FS | Particle / smoke path if enabled |

Conventions:

- Prefer **push constants** for per-draw / per-fullscreen knobs on post.
- Never `vkUpdateDescriptorSets` mid-command-buffer for world sets; use fixed sets + rewrite between frames where needed (composite rebind uses defaults each frame).
- Image layout transitions on the render-pass graph go through **`vkbar::`** (`ImageBarrier.hpp`); upload helpers in `src/Vulkan/VkImage.cpp` maintain a separate barrier helper for immediate/bootstrap uploads.

---

## 8. Visual features (current baseline)

What the pipeline implements **now** (not a roadmap):

| Feature | Implementation notes |
|---------|----------------------|
| Greedy-meshed terrain | CPU mesh; opaque + water streams |
| Texture array + biome tint + vertex AO | Mesh packing in `Chunk` / `Vertex` |
| Directional CSM + PCF | 3 cascades, cool outdoor shadow tint; **moonlight shadows at night** (raw sky-light gate) |
| Cinematic night model | Directional blue moonlight + dark ambient + scotopic desaturation (`terrain.frag`), near-black sky |
| Sky / block light on vertices | Column sky cast + flood; block light BFS; cave fill floor in FS |
| Water: wave normals, sky reflection, depth absorption, glitter, foam | WaterPass + history; analytic per-phase sky reflection; Beer-Lambert teal body |
| Procedural sky, sun/moon, stars, clouds | SkyPass — cratered HDR moon, two-layer tinted stars, stepped cloud banks with sunlit faces, translucent edges and moonlit sides |
| Height + distance fog, aerial-style haze | `atmosphere_fog.inc.glsl` (terrain/water/mob) + `lighting` helpers |
| SSAO (GTAO-style horizon AO + bilateral upsample), bloom, depth-aware god rays | PostStack half-res AO where applicable |
| ACES/Reinhard, auto/manual exposure, grain, vignette | `composite.frag`; auto exposure meters the raw scene HDR (issue #140) |
| Spatial AA: FXAA 3.11 dedicated pass (Low: off, Medium+: on) | `fxaa.frag` after composite on the sRGB-encoded tone-mapped LDR target (issue #143); output = swapchain, timed as `SpatialAA` |
| Camera-underwater medium transport | Engine voxel sample sets underwater flag + local water-surface scan; composite: scene-depth Beer–Lambert extinction/in-scatter + gated caustics before tonemap (`water_optics.inc.glsl`, issue #144) |
| Quality presets | Low/Med/High/Cinematic — post knobs (incl. spatial AA: off on Low, FXAA 3.11 on from Medium up, issue #143) plus the water path (SSR march budget, water shadows, underwater caustic tier); value owner: master preset table in [rendering-v2.md](rendering-v2.md#what-the-timestamps-cover), water tiers in [rendering-water.md](rendering-water.md#reflection-decisions) |

---

## 9. Environment and validation

| Variable | Purpose |
|----------|---------|
| `VK_ICD_FILENAMES` | MoltenVK (or other) ICD JSON |
| `VK_LAYER_PATH` | Validation explicit layers |
| `FT_VOX_VALIDATION` | `0`/`1` override Debug default |
| `FT_VOX_VULKAN_LIB` | Optional explicit loader dylib/so |

macOS example:

```bash
export VK_ICD_FILENAMES=/opt/homebrew/etc/vulkan/icd.d/MoltenVK_icd.json
export VK_LAYER_PATH=/opt/homebrew/opt/vulkan-validationlayers/share/vulkan/explicit_layer.d
./build-vk/ft_vox
```

---

## 10. Future ideas (non-authoritative)

These are **not** the current baseline. Kept only as short pointers for later work:

- Planar reflections on water (screen-space SSR is already production — see §4 WaterPass)  
- TAA, better volumetric fog  
- Soft penumbra (PCSS), contact shadows  
- Deferred or clustered lights if block-light density grows  

Do not treat this section as “already shipped.” For historical feature discussions, prefer git history over obsolete markdown.

---

## 11. Related docs

- [`vulkan-validation.md`](vulkan-validation.md) — RTSS SRGB/STORAGE diagnosis, per-app exclusion and validation error reporting

- [`gpu-profiling.md`](gpu-profiling.md) — GPU timestamp lifecycle, UI, benchmark metrics and validation

- [`engine-architecture.md`](engine-architecture.md) — Engine loop, chunks, streaming, terrain generation  
- Root [`README.md`](../README.md) — project landing page, controls · [`building.md`](building.md) — build, deps  
- [`AGENTS.md`](../AGENTS.md) — contributor-oriented project context  
- `docs/benchmarks/` — benchmark methodology syntheses (not architecture); raw profiling dumps stay local/CI (see `docs/benchmarks/README.md`)  
