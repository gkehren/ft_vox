#pragma once

#include "Vulkan/VkContext.hpp"
#include "Vulkan/VkGpuProfiler.hpp"
#include "Vulkan/VkSwapchain.hpp"
#include "Vulkan/VkBuffer.hpp"
#include "Vulkan/VkImage.hpp"
#include "Vulkan/VkCommands.hpp"
#include "Vulkan/MeshArena.hpp"
#include "Renderer/TextureManager.hpp"
#include "Renderer/MobRenderer.hpp"
#include "Renderer/ItemEntityRenderer.hpp"
#include "Renderer/PostStack.hpp"
#include "Renderer/ScenePipelineKey.hpp"
#include "Renderer/OverlayRenderer.hpp"
#include "Renderer/ShadowCascades.hpp"
#include "Renderer/VoxelDrawDataLayout.hpp"
#include "Renderer/Lighting.hpp"
#include "Renderer/FrameUBO.hpp"
#include "Renderer/ShadowPass.hpp"
#include "Renderer/OpaquePass.hpp"
#include "Renderer/WaterPass.hpp"
#include "Renderer/SkyPass.hpp"
#include "Camera/Camera.hpp"
#include "Chunk/Chunk.hpp"
#include "Engine/EngineDefs.hpp"

#include <glm/glm.hpp>
#include <vector>
#include <functional>
#include <array>
#include <optional>
#include <string>

/// Thin world-frame orchestrator: sequences Shadow → Opaque → Water → Sky → Post.
namespace gameui { class Renderer; }

class WorldRenderer
{
public:
	static constexpr uint32_t kMaxFramesInFlight = 2;
	static constexpr int kCascadeCount = shadow::kCascadeCount;

	WorldRenderer() = default;
	~WorldRenderer();

	/// @param resourcePackRoot Optional Minecraft pack root (see TextureManager).
	/// Releases everything it created before rethrowing a failure.
	void init(VkContext &context, VkSwapchain &swapchain, ImmediateCommands &imm,
			  GpuResourceRetire &retire, const std::string &resourcePackRoot = {});
	void shutdown();
	void onSwapchainRecreate(VkSwapchain &swapchain);
	void resizeOutput(VkExtent2D extent, VkFormat format, VkColorSpaceKHR colorSpace);

	/// Successful scene pipeline batches, not individual Vulkan calls.
	uint64_t scenePipelineGeneration() const { return m_scenePipelineGeneration; }

	/// Rebuild block texture array from pack root (empty = bundled). Caller must device-idle first.
	/// Does not store pack path — Engine owns the authoritative path.
	/// Returns pack hit/miss stats (atlas still valid when pack is invalid — bundled used).
	TextureAtlasLoadReport reloadResourcePack(const std::string &resourcePackRoot);
	uint32_t textureLayerSize() const { return m_textures.layerSize(); }
	const TextureAtlasLoadReport &lastTextureLoadReport() const { return m_textures.lastLoadReport(); }

	void updateFrameUBO(uint32_t frameIndex, const Camera &camera, float aspectW, float aspectH, float farPlane,
						float time, const ShaderParameters &params, float shadowCascadeFar = 280.f,
						bool underwater = false, float eyeSkylight = 1.f, float seabedRange = 384.f,
						const std::array<glm::vec4, 289> &waterGrid = {});

	/// Record full frame into an already-reset command buffer (from VkFrameContext).
	/// uiDraw runs inside the postprocessing overlay pass.
	/// postImGuiRecord (issue #191 review round 2) runs after the overlay pass
	/// is recorded but before the command buffer ends: uploads whose textures
	/// ImGui samples directly (biome map) commit here so the UI never samples
	/// pixels newer than the state its draw lists were built from.
	void recordFrame(VkCommandBuffer cmd, uint32_t frameIndex, uint32_t imageIndex, VkSwapchain &swapchain,
					 const std::vector<Chunk *> &chunks, const std::vector<Chunk *> &shadowChunks,
					 const VkClearColorValue &clearColor,
					 const std::function<void(VkCommandBuffer)> &preRecord = {},
					 const std::function<void(VkCommandBuffer)> &uiDraw = {},
					 const std::function<void(VkCommandBuffer)> &postImGuiRecord = {},
                     VkGpuProfiler *gpu = nullptr, uint64_t benchmarkTag = 0,
					 gameui::Renderer *playerUi = nullptr);

	/// Offscreen variant for tooling (visual-regression tests): identical pass
	/// graph and production shaders, but composites into a caller-owned target
	/// which is left in COLOR_ATTACHMENT_OPTIMAL. A prepared playerUi opts
	/// into UI captures. Ordinary scene references omit it. The
	/// command buffer must already be in the recording state and is NOT ended
	/// here (ImmediateCommands::submitAndWait owns the lifecycle).
	void recordFrameToImage(VkCommandBuffer cmd, uint32_t frameIndex, VkImage targetImage,
							VkImageView targetView, VkExtent2D extent,
							const std::vector<Chunk *> &chunks, const std::vector<Chunk *> &shadowChunks,
							const VkClearColorValue &clearColor,
							const std::function<void(VkCommandBuffer)> &preRecord = {},
								VkGpuProfiler *gpu = nullptr, gameui::Renderer *playerUi = nullptr,
								const std::function<void(VkCommandBuffer)> &devUiDraw = {});

	void setMobs(const std::vector<entities::MobRenderState> &states) { m_mobStates = states; }
	uint32_t terrainShadowCommands() const { return m_shadow.lastCommands(); }
	OpaquePass &opaquePass() { return m_opaque; }
	ShadowPass &shadowPass() { return m_shadow; }
	uint32_t mobShadowCommands(uint32_t frame) const
	{
		uint32_t draws = 0;
		for (uint32_t cascade = 0; cascade < shadow::kCascadeCount; ++cascade)
			draws += m_mobs.passStats(frame, cascade + 1).draws;
		return draws;
	}
    size_t visibleMobs() const { return m_mobs.visibleCount(); }
    MobTextureReport mobTextureReport() const { return m_mobs.textureReport(); }
	/// Derived dropped-item presentation (issue #229, the setMobs pattern):
	/// host-filled from the sim snapshots + bridge light; the renderer holds
	/// no authoritative state and is dropped by the epoch barrier on reload.
	void setItemEntities(const std::vector<ItemRenderState> &states) { m_itemStates = states; }
	size_t visibleItems() const { return m_items.visibleCount(); }
	PostProcessSettings &postSettings() { return m_postSettings; }
	void resetExposure() { m_post.resetExposure(); }
	/// Frame delta driving the auto-exposure adaptation (issue #140). The
	/// engine sets it before recordFrame; tooling sets it before each
	/// offscreen render so adaptation is deterministic under test.
	void setFrameDt(float dt) { m_frameDt = dt; }
	/// Debug readout of the auto-exposure state. Populated only by
	/// refreshExposureReadout — the render path never reads GPU state back.
	const autoexposure::ExposureGpuState &exposureReadout() const { return m_post.exposureReadout(); }
	/// Pull the given frame slot's exposure snapshot into the debug readout
	/// (on demand, throttled ~10 Hz by the profiler panel). Only safe for the
	/// slot whose fence beginFrame has already waited; no per-frame
	/// GPU->CPU traffic.
	void refreshExposureReadout(uint32_t safeFrameIndex)
	{
		m_post.refreshExposureReadout(safeFrameIndex);
	}
	/// 1x1 R32F adapted-exposure target for tooling readback. Layout is
	/// SHADER_READ_ONLY_OPTIMAL between frames.
	AllocatedImage &exposureTarget() { return m_post.exposureTarget(); }
	/// Whether the GPU supports the auto-exposure adaptation path
	/// (fragmentStoresAndAtomics). When false, the renderer runs the
	/// deterministic manual exposure path regardless of the setting.
	bool autoExposureSupported() const { return m_context->fragmentStoresAndAtomics(); }
	/// Tooling only — see PostStack::recordExposureProbe.
	void recordExposureProbe(VkCommandBuffer cmd, uint32_t frameIndex,
							 const PostProcessSettings &settings)
	{
		m_post.recordExposureProbe(cmd, frameIndex, settings);
	}
	/// Shadow map resolution actually in GPU resources (issue #137). Differs
	/// from postSettings().shadowMapSize until applyShadowMapSize runs.
	uint32_t activeShadowMapSize() const { return m_shadow.mapSize(); }
	/// Recreate shadow resources at a new resolution (device idles inside),
	/// then rewrite every receiver descriptor. Deferred engine trigger.
	void applyShadowMapSize(uint32_t size);
	/// Active internal scene render scale in [0.5, 1.0]. Differs from
	/// postSettings().renderScale until applyRenderScale runs.
	float activeRenderScale() const { return m_appliedRenderScale; }
	VkExtent2D sceneExtent() const { return {m_post.width(), m_post.height()}; }
	VkExtent2D outputExtent() const { return m_outputExtent; }
	/// Recreate scene/post targets at scaled resolution (device idles inside).
	/// Deferred engine trigger (mirrors applyShadowMapSize).
	void applyRenderScale(float scale);
	static VkExtent2D scaledSceneExtent(VkExtent2D output, float scale);
	/// HDR scene target for tooling readback (visual regression). Layout is
	/// SHADER_READ_ONLY_OPTIMAL between frames.
	AllocatedImage &hdrColor() { return m_post.hdrColor(); }
	OverlayRenderer &overlays() { return m_overlays; }
	TextureManager &getTextureManager() { return m_textures; }
	/// Shared device-local mesh arenas every chunk suballocates from (issue #109).
	MeshArenas &arenas() { return m_arenas; }
	/// Full-image water history copies recorded in the last frame (zero or two).
	uint32_t lastWaterHistoryCopies() const { return m_water.lastHistoryCopies(); }
	/// Water indirect commands recorded in the last frame after capacity checks.
	uint32_t lastEmittedWaterCommands() const { return m_water.lastEmittedCommands(); }
	/// Indirect demand after render eligibility and shadow section culling,
	/// before capacity truncation, summed over opaque, shadow cascades and water.
	uint32_t lastIndirectCommandCount() const { return m_lastIndirectCommands; }
	/// Per-frame VoxelDrawData table layout (regions per pass, single source
	/// of truth in VoxelDrawDataLayout.hpp).
	static constexpr uint32_t kMaxDrawDataEntries = voxel_draw::kEntryCount;

	VmaAllocator getAllocator() const { return m_context->getAllocator(); }

private:
	void initResources(VkContext &context, VkSwapchain &swapchain, ImmediateCommands &imm,
					   GpuResourceRetire &retire, const std::string &resourcePackRoot);
	struct FrameUboSlot
	{
		AllocatedBuffer ubo{};
		void *uboMapped{nullptr};
		AllocatedBuffer drawDataBuffer{};
		void *drawDataMapped{nullptr};
		VkDescriptorSet descriptorSet0{VK_NULL_HANDLE};
	};

	void createDescriptors();
	void createPipelineLayouts();
	void createPipelines();
	void destroyPipelines();
	void createFrameUbos();
	void destroyFrameUbos();
	void writeAmbientOcclusionDescriptors();
	void writeSet1Descriptors();
	void writeMaterialDescriptors();

	/// Shadow → Opaque → Water → Sky → Post into an explicit composite target
	/// (swapchain image or offscreen tooling target). The command buffer must
	/// already be begun; it is NOT ended here so recordFrame can append the
	/// ImGui pass and the PRESENT transition.
	void recordSceneAndPost(VkCommandBuffer cmd, uint32_t frameIndex, VkExtent2D extent,
							VkImage targetImage, VkImageView targetView,
							const std::vector<Chunk *> &chunks, const std::vector<Chunk *> &shadowChunks,
							const VkClearColorValue &clearColor, VkGpuProfiler *gpu, bool linearUiTarget);
	void recordSceneAndPlayerUi(VkCommandBuffer cmd, uint32_t frameIndex, VkExtent2D extent,
								VkImage output, VkImageView view,
								const std::vector<Chunk *> &chunks, const std::vector<Chunk *> &shadowChunks,
								const VkClearColorValue &clearColor, VkGpuProfiler *gpu, gameui::Renderer *playerUi);

	VkContext *m_context{nullptr};
	ImmediateCommands *m_imm{nullptr};
	TextureManager m_textures;
    MobRenderer m_mobs;
    std::vector<entities::MobRenderState> m_mobStates;
	ItemEntityRenderer m_items;
	std::vector<ItemRenderState> m_itemStates;
	PostStack m_post;
	ScenePipelineKey scenePipelineKey() const;
	/// Depths of each shadow cascade the coming frame can sample.
	std::array<shadow::ReceiverSlice, kCascadeCount> collectShadowReceivers(const std::vector<Chunk *> &chunks,
																		   const FrameUBO &ubo) const;
	std::optional<ScenePipelineKey> m_builtSceneKey;
	uint64_t m_scenePipelineGeneration{0};
	OverlayRenderer m_overlays;
	PostProcessSettings m_postSettings{};
	VkExtent2D m_outputExtent{};
	float m_appliedRenderScale{1.0f};
	/// Frame delta for auto-exposure adaptation (issue #140).
	float m_frameDt{1.f / 60.f};
	MeshArenas m_arenas{};
	ShadowPass m_shadow;
	OpaquePass m_opaque;
	WaterPass m_water;
	SkyPass m_sky;
	uint32_t m_lastIndirectCommands{0};

	VkDescriptorSetLayout m_setLayout0{VK_NULL_HANDLE};
	VkDescriptorSetLayout m_setLayout1{VK_NULL_HANDLE};
	VkDescriptorSetLayout m_setLayout2{VK_NULL_HANDLE};
	VkPipelineLayout m_pipelineLayout{VK_NULL_HANDLE};
	VkPipelineLayout m_shadowPipelineLayout{VK_NULL_HANDLE};
	VkPipelineLayout m_waterPipelineLayout{VK_NULL_HANDLE};
	VkDescriptorPool m_descriptorPool{VK_NULL_HANDLE};
	VkDescriptorSet m_set1{VK_NULL_HANDLE};
	VkDescriptorSet m_set2Water{VK_NULL_HANDLE};

	AllocatedBuffer m_materialUbo{};
	void *m_materialMapped{nullptr};

	std::array<FrameUboSlot, kMaxFramesInFlight> m_frameUbos{};
	glm::vec3 m_lightDir{0.4f, 1.0f, 0.2f};
	float m_time{0.f};
	std::array<glm::mat4, kCascadeCount> m_cascadeMatrices{};
	std::array<std::optional<glm::vec3>, kCascadeCount> m_shadowGridOrigins{};
};
