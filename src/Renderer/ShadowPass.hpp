#pragma once

#include "Vulkan/VkContext.hpp"
#include "Vulkan/VkGpuProfiler.hpp"
#include "Vulkan/VkImage.hpp"
#include "Vulkan/VkFrame.hpp"
#include "Renderer/ShadowCascades.hpp"
#include "Renderer/VoxelDrawDataLayout.hpp"
#include "Chunk/Chunk.hpp"
#include "Vulkan/MeshArena.hpp"

class MobRenderer;
struct FrameUBO;

#include <glm/glm.hpp>
#include <array>
#include <vector>
#include <cstdint>

/// Cascaded shadow maps: resources + depth-only record.
class ShadowPass
{
public:
	static constexpr int kCascadeCount = shadow::kCascadeCount;
	static constexpr uint32_t kShadowMapSize = shadow::kShadowMapSize;

	void init(VkContext &context);
	void shutdown();

	void createPipeline(VkPipelineLayout layout, const VkPipelineVertexInputStateCreateInfo &vertexInput);
	void destroyPipeline();

	VkImageView arrayView() const { return m_shadowMap.view; }
	VkSampler sampler() const { return m_shadowSampler; }
	const std::array<VkImageView, kCascadeCount> &layerViews() const { return m_shadowLayerViews; }
	uint32_t mapSize() const { return m_mapSize; }

	/// Recreate the shadow map array + layer views at a new resolution
	/// (issue #137 quality tiers). Caller must device-idle first; receiver
	/// descriptors must be rewritten afterwards (WorldRenderer does both).
	void resizeShadowMap(uint32_t size);

	static constexpr uint32_t kMaxIndirectCommands = voxel_draw::kCommandsPerPass;
	static_assert(kMaxIndirectCommands == voxel_draw::kCommandsPerPass,
				  "ShadowPass command budget must match VoxelDrawDataLayout");
	struct IndirectBatch
	{
		AllocatedBuffer buf{};
		void *mapped{nullptr};
	};
	void record(VkCommandBuffer cmd, uint32_t frameIndex, const std::vector<Chunk *> &shadowChunks,
				const std::array<glm::mat4, kCascadeCount> &cascades, float time,
				VkDescriptorSet set0, VkDescriptorSet set1, const MeshArenas &arenas, const FrameUBO &frame,
				VoxelDrawData *drawDataOut, AllocatedBuffer &drawDataBuffer,
				MobRenderer *mobs = nullptr, VkGpuProfiler *gpu = nullptr, bool directionalShadows = true,
				bool solidOpaqueFastPath = false, bool skipDetailCasters = false,
				int activeCascadeCount = kCascadeCount);

	// Indirect commands demanded by the last record, summed over cascades
	// (pre-truncation); WorldRenderer aggregates for the benchmark's peak.
	uint32_t lastCommands() const { return m_lastCommands; }

private:
	void createResources();
	void destroyResources();

	VkContext *m_context{nullptr};
	VkFormat m_depthFormat{VK_FORMAT_D32_SFLOAT};
	uint32_t m_mapSize{kShadowMapSize};
	AllocatedImage m_shadowMap{};
	std::array<VkImageView, kCascadeCount> m_shadowLayerViews{};
	VkSampler m_shadowSampler{VK_NULL_HANDLE};
	// True after recording a neutral map in shader-read layout on the
	// same ordered queue used by all shadow consumers. Resource recreation
	// and normal perspective recording invalidate the cached contents.
	bool m_reuseNeutralOverview{false};
	bool m_neutralOverviewReady{false};
	VkPipeline m_pipeline{VK_NULL_HANDLE};
	VkPipeline m_solidPipeline{VK_NULL_HANDLE};
	VkPipelineLayout m_layout{VK_NULL_HANDLE};

	void createIndirectBuffers();
	void destroyIndirectBuffers();
	// One indirect storage slot per cascade per frame in flight.
	std::array<std::array<IndirectBatch, kCascadeCount>, VkFrameContext::kMaxFramesInFlight> m_indirect{};

	std::vector<Chunk::IndirectDraw> m_solidScratch{};
	std::vector<Chunk::IndirectDraw> m_cutoutScratch{};
	std::vector<Chunk::IndirectDraw> m_groupScratch{};
	uint32_t m_lastCommands{0};
	bool m_cullFarReceivers{true};
};
