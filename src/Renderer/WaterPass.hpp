#pragma once

#include "Vulkan/VkContext.hpp"
#include "Vulkan/VkImage.hpp"
#include "Vulkan/VkCommands.hpp"
#include "Vulkan/VkFrame.hpp"
#include "Chunk/Chunk.hpp"
#include "Vulkan/MeshArena.hpp"
#include "Renderer/VoxelDrawDataLayout.hpp"

#include <glm/glm.hpp>
#include <vector>
#include <cstdint>

/// Opaque scene history + single-composition water pass (no blending,
/// depth-writing: the fragment outputs the final composited surface color).
class WaterPass
{
public:
	void init(VkContext &context, ImmediateCommands &imm, uint32_t width, uint32_t height, VkFormat depthFmt);
	void shutdown();
	void resize(uint32_t width, uint32_t height, VkFormat depthFmt);

	void createPipeline(VkPipelineLayout layout, const VkPipelineVertexInputStateCreateInfo &vertexInput,
						VkFormat colorFmt, VkFormat depthFmt);
	void destroyPipeline();

	void writeSceneDescriptors(VkDescriptorSet set2, VkSampler sampler);

	void record(VkCommandBuffer cmd, uint32_t frameIndex, VkExtent2D extent, VkDescriptorSet set0, VkDescriptorSet set1,
				VkDescriptorSet set2, VkPipelineLayout layout, AllocatedImage &hdr, AllocatedImage &liveDepth,
				const std::vector<Chunk *> &chunks, const glm::vec3 &camPos,
				const MeshArenas &arenas, VoxelDrawData *drawDataOut, AllocatedBuffer &drawDataBuffer);

	uint32_t lastHistoryCopies() const { return m_lastHistoryCopies; }
	uint32_t lastEmittedCommands() const { return static_cast<uint32_t>(m_scratch.size()); }
	VkSampler sceneSampler() const { return m_sceneSampler; }

	// Indirect commands demanded by the last record (pre-truncation);
	// WorldRenderer aggregates the passes for the benchmark's peak.
	uint32_t lastCommands() const { return m_lastCommands; }

	/// Horizontal (XZ) distance bucket matching OpaquePass so high camera
	/// altitudes never collapse all chunks into the last bucket (issue #505).
	static uint32_t distanceBucket(float chunkX, float chunkZ, float camX, float camZ)
	{
		const float dx = chunkX - (camX - CHUNK_SIZE * 0.5f);
		const float dz = chunkZ - (camZ - CHUNK_SIZE * 0.5f);
		const uint32_t bucket =
			static_cast<uint32_t>(std::sqrt(dx * dx + dz * dz) / kWaterBucketWidth);
		return bucket < kWaterBucketCount ? bucket : kWaterBucketCount - 1;
	}

private:
	void createHistory(uint32_t w, uint32_t h, VkFormat depthFmt);
	void destroyHistory();

	VkContext *m_context{nullptr};
	VkFormat m_depthFormat{VK_FORMAT_D32_SFLOAT};
	AllocatedImage m_sceneHistory{};
	AllocatedImage m_depthHistory{};
	VkSampler m_sceneSampler{VK_NULL_HANDLE};
	VkPipeline m_pipeline{VK_NULL_HANDLE};

	static constexpr uint32_t kMaxIndirectCommands = voxel_draw::kCommandsPerPass;
	static_assert(kMaxIndirectCommands == voxel_draw::kCommandsPerPass,
				  "WaterPass command budget must match VoxelDrawDataLayout");
	struct IndirectBatch
	{
		AllocatedBuffer buf{};
		void *mapped{nullptr};
	};
	void createIndirectBuffers();
	void destroyIndirectBuffers();
	std::array<IndirectBatch, VkFrameContext::kMaxFramesInFlight> m_indirect{};

	std::vector<Chunk::IndirectDraw> m_scratch{};
	std::vector<Chunk::IndirectDraw> m_groupScratch{};
	// Near-to-far distance buckets retain their capacity across frames.
	static constexpr uint32_t kWaterBucketCount = 32;
	static constexpr float kWaterBucketWidth = 64.f; // blocks per bucket
	std::array<std::vector<Chunk *>, kWaterBucketCount> m_waterBuckets{};
	uint32_t m_lastCommands{0};
	uint32_t m_lastHistoryCopies{0};
};
