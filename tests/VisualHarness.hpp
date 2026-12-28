#pragma once

/// Deterministic offscreen rendering fixture for the visual-regression
/// harness (issue #142). Boots the production WorldRenderer (Shadow →
/// Opaque → Water → Sky → Post) against a hidden SDL/Vulkan window, then
/// records frames into a caller-owned composite target and reads pixels
/// back synchronously — test-only: the runtime renderer stays fully
/// asynchronous and never presents.
///
/// Initialization is split so the caller can snapshot validation errors
/// after stage 1: only the device/swapchain creation phase is considered
/// potentially polluted by injected overlays (RTSS — docs/vulkan-validation.md).
/// Everything from WorldRenderer::init onward must be validation-clean.

#include "VisualImage.hpp"
#include "Vulkan/VkGpuProfiler.hpp"

#include "Vulkan/VkContext.hpp"
#include "Vulkan/VkSwapchain.hpp"
#include "Vulkan/VkCommands.hpp"
#include "Vulkan/VkBuffer.hpp"
#include "Vulkan/VkImage.hpp"
#include "Vulkan/GpuResourceRetire.hpp"
#include "Renderer/WorldRenderer.hpp"
#include "Renderer/RenderWorldBridge.hpp"
#include "World/VoxelWorld.hpp"
#include "Chunk/ChunkPool.hpp"
#include "Chunk/TerrainGenerator.hpp"
#include "Engine/EngineDefs.hpp"
#include "Core/ThreadPool.hpp"
#include "Camera/Camera.hpp"
#include "Entities/MobTypes.hpp"

#include <glm/glm.hpp>
#include <volk.h>

#include <memory>
#include <optional>
#include <ostream>
#include <vector>

class VisualHarness
{
public:
	/// Golden-image contract: fixed resolution and an 8-bit sRGB composite
	/// format. A surface that cannot provide it must SKIP, not render
	/// against a reference produced under a different contract.
	static constexpr uint32_t kWidth = 640;
	static constexpr uint32_t kHeight = 360;

	/// Stage 1: SDL window + Vulkan device + swapchain + immediate commands.
	/// Returns false when the environment cannot provide a usable Vulkan
	/// device/surface or the golden-image contract — the caller must SKIP.
	bool initDevice(std::ostream &log, uint32_t width = kWidth, uint32_t height = kHeight, bool canonicalFormat = true);
	const GpuFrameSample &gpuSample() const { return m_gpu.latest(); }

	/// Stage 2: production renderer + offscreen composite target + readback
	/// buffers. Throws on failure (that is a test failure, not a skip). The
	/// caller asserts no validation errors were raised by this stage.
	void initRenderer(std::ostream &log);
	void resizeOutput(VkExtent2D extent);

	void shutdown();

	VkExtent2D extent() const { return m_extent; }
	WorldRenderer &renderer() { return m_renderer; }
	RenderWorldBridge &chunks() { return *m_chunkManager; }
	VoxelWorld &world() { return *m_world; }
	TerrainGenerator &terrain() { return *m_terrain; }
	Camera &camera() { return m_camera; }
	ShaderParameters &shader() { return m_shader; }
	PostProcessSettings &post() { return m_renderer.postSettings(); }
	RenderSettings &renderSettings() { return m_renderSettings; }
	long validationErrors() const { return m_context.validationErrorCount(); }
	bool isValidationEnabled() const { return m_context.isValidationEnabled(); }
	/// Center RGB after a synchronous frame with HDR readback.
	glm::vec3 centerHdr() const;
	std::array<size_t, 5> surfaceTagCounts() const;
	/// Exact scene surface codes, using the same readback as centerHdr().
	std::vector<uint8_t> surfaceTags() const;
	std::array<unsigned, 4> waterDiagnostics() const;
	struct WaterCurrentReadback
	{
		size_t waterPixels{}, flowingPixels{};
		glm::dvec2 sumDirection{};
	};
	/// Requires the internal current marker (debug view 12), using an on-screen ROI.
	WaterCurrentReadback waterCurrentReadback(int x0, int y0, int x1, int y1) const;
	void setWaterGridEnabled(bool enabled) { m_waterGridEnabled = enabled; }
	/// Non-finite fp16 samples found in the HDR target during the last
	/// renderFrame (NaN/Inf must be checked pre-tonemap: compositing
	/// quantizes them into undefined bytes).
	long long lastNonFiniteSamples() const { return m_lastNonFinite; }

	/// Rebuild the world for a scene: destroys the previous chunk manager
	/// (mirrors Engine::reloadWorld ordering) and re-seeds terrain.
	void beginScene(int seed);

	/// Synchronous full-mesh bootstrap around a center — no thread pool, no
	/// streaming: voxel content and meshes are seed-deterministic.
	void buildArea(const glm::vec3 &center, int radiusChunks);

	/// Re-mesh + re-upload every chunk dirtied by voxel edits (state
	/// GENERATED after placeVoxel/deleteVoxel). Synchronous.
	void remeshEditedChunks();

	/// Replace the mesh of every chunk farther than `distance` blocks from the
	/// camera with its LOD mesh. buildArea() only builds full meshes.
	void simplifyDistantChunks(float distance);

	/// Record one frame with the pinned animation time and read the composite
	/// target back as RGBA8 (BGRA readback is swizzled). The frame UBO uses
	/// slot 0 — submitAndWait guarantees the GPU is idle between frames.
	/// Also copies the HDR scene target and counts non-finite fp16 samples.
	/// `items` (issue #229) feeds the derived dropped-item renderer; unassigned
	/// local light is resolved from the bridge exactly like the mob path.
	/// A non-null recordMs times CPU recording and skips readback, returning an empty image.
	visual::RgbaImage renderFrame(float time, const std::vector<entities::MobRenderState> &mobs,
								  const std::vector<ItemRenderState> &items = {}, double *recordMs = nullptr);

	/// VMA allocation bytes in device-local heaps, including harness resources.
	uint64_t localBytes() const;
	uint64_t eligibleWaterDraws() const;
	// Source identity is independent of culling and mesh representation.
	uint32_t fixtureChecksum() const;
	struct DrawWork
	{
		uint64_t opaqueChunks{}, opaqueDraws{}, opaqueIndices{}, waterIndices{}, shadowChunks{};
	};
	DrawWork drawWork() const;
	const VkPhysicalDeviceProperties &deviceProperties() const { return m_context.getDeviceProperties(); }
	VkFormat targetFormat() const { return m_targetFormat; }
	ShaderParameters effectiveShader() const;
	/// Replace the regional humidity, which sets the cloud cover: 0 clear, 1 storm.
	void setCloudMoisture(std::optional<float> moisture) { m_cloudMoisture = moisture; }
	/// Frame-in-flight slot (0/1) used by the next renderFrame calls. The
	/// runtime alternates slots every frame; tests can drive the same
	/// alternation to exercise per-slot state handling.
	void setFrameSlot(uint32_t slot) { m_frameSlot = slot & 1u; }
	/// On-demand exposure readout refresh for the current frame slot
	/// (synchronous submits make any slot safe here).
	void refreshExposureReadout() { m_renderer.refreshExposureReadout(m_frameSlot); }
	/// Synthetic-meter probe (issue #140 tooling): paints the HDR target with
	/// a uniform color (optionally overlaid with a different color on the
	/// left quarter of the frame) and runs ONLY the exposure metering +
	/// adaptation chain — no world rendering. Submitted synchronously; the
	/// returned state is the one produced by the synthetic content. Requires
	/// auto exposure enabled in `settings`.
	autoexposure::ExposureGpuState exposureMeterProbe(const VkClearColorValue &full,
													  const VkClearColorValue *leftQuarter,
													  const PostProcessSettings &settings);

  private:
	void allocateTargets();
	void releaseTargets();
	SDL_Window *m_window{nullptr};
	VkContext m_context;
	VkGpuProfiler m_gpu;
	VkSwapchain m_swapchain;
	ImmediateCommands m_imm;
	GpuResourceRetire m_retire;
	VkExtent2D m_extent{0, 0};
	VkFormat m_targetFormat{VK_FORMAT_UNDEFINED};
	AllocatedImage m_target{};
	AllocatedBuffer m_readback{};
	AllocatedBuffer m_hdrReadback{};
	long long m_lastNonFinite{0};
	uint64_t m_frameCounter{0};
	uint32_t m_frameSlot{0};
	bool m_waterGridEnabled{true};
	bool m_sdlInit{false};
	bool m_vulkanLoaded{false};
	bool m_contextInit{false};
	bool m_swapchainInit{false};
	bool m_immInit{false};
	bool m_retireInit{false};
	bool m_rendererInit{false};
	bool m_gpuInit{false};
	bool m_deviceReady{false};
	bool m_rendererReady{false};

	std::unique_ptr<ThreadPool> m_threadPool;
	std::unique_ptr<ChunkPool> m_chunkPool;
	std::unique_ptr<TerrainGenerator> m_terrain;
	// Host-owned authoritative world + the render bridge that references it
	// (issue #207). Declaration order: the bridge is destroyed before the world.
	std::unique_ptr<VoxelWorld> m_world;
	std::unique_ptr<RenderWorldBridge> m_chunkManager;

	Camera m_camera{glm::vec3(0.0f, 100.0f, 0.0f)};
	ShaderParameters m_shader{};
	std::optional<float> m_cloudMoisture{};
	RenderSettings m_renderSettings{};
	WorldRenderer m_renderer;
	std::vector<Chunk *> m_drawList;
	std::vector<Chunk *> m_shadowList;
};
