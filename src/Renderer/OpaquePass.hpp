#pragma once

#include "Vulkan/VkContext.hpp"
#include "Vulkan/VkGpuProfiler.hpp"
#include "Vulkan/VkImage.hpp"
#include "Vulkan/VkFrame.hpp"
#include "Chunk/Chunk.hpp"
#include "Renderer/IndirectDrawEmit.hpp"
#include "Renderer/OverlayRenderer.hpp"
#include "Renderer/SectionOcclusion.hpp"
#include "Renderer/VoxelDrawDataLayout.hpp"

#include <volk.h>
#include <array>
#include <vector>
#include <cstdint>

struct FrameUBO;
class MobRenderer;
class ItemEntityRenderer;

/// Opaque terrain, mobs, items and overlays: a depth prepass, then HDR
/// lighting of the surfaces that match that depth.
class OpaquePass
{
public:
	void init(VkContext &context);
	void shutdown();

	void createPipeline(VkPipelineLayout layout, VkDescriptorSetLayout frameSet,
						const VkPipelineVertexInputStateCreateInfo &vertexInput, VkFormat colorFmt, VkFormat depthFmt);
	void destroyPipeline();

	/// Collect this frame's draws and write the scene depth. `solidOpaqueFastPath`:
	/// every solid block layer of the active atlas is opaque.
	void recordDepth(VkCommandBuffer cmd, VkExtent2D extent, VkDescriptorSet set0, VkDescriptorSet set1,
					 VkPipelineLayout layout, AllocatedImage &depth, const std::vector<Chunk *> &chunks,
					 const FrameUBO &frame, uint32_t frameIndex, const MeshArenas &arenas,
					 VoxelDrawData *drawDataOut, AllocatedBuffer &drawDataBuffer, VkGpuProfiler *gpu,
					 MobRenderer *mobs, ItemEntityRenderer *items, float detailMaxDistSq, bool solidOpaqueFastPath);
	/// Light the draws of the last recordDepth(), whose depth must be intact.
	void record(VkCommandBuffer cmd, VkExtent2D extent, VkDescriptorSet set0, VkDescriptorSet set1,
				VkPipelineLayout layout, AllocatedImage &hdr, AllocatedImage &depth,
				const std::vector<Chunk *> &chunks, OverlayRenderer &overlays,
				const VkClearColorValue &clearColor, uint32_t frameIndex, const MeshArenas &arenas,
				VkGpuProfiler *gpu = nullptr, MobRenderer *mobs = nullptr, ItemEntityRenderer *items = nullptr);

	// Indirect commands demanded by the last record (pre-truncation);
	// WorldRenderer aggregates the passes for the benchmark's peak.
	uint32_t lastCommands() const { return m_lastCommands; }
	/// Terrain sections found hidden in the last results read back.
	uint32_t hiddenSections() const { return m_occlusion.lastHidden(); }
	/// Skip the draws of sections hidden by nearer terrain. On unless the
	/// device or FT_VOX_CULL_HIDDEN_SECTIONS=0 prevents it.
	void setHiddenSectionCulling(bool enabled) { m_testOcclusion = enabled && m_occlusion.ready(); }

private:
	void createIndirectBuffers();
	void destroyIndirectBuffers();

	// Host-written indirect command storage, one slot per frame in flight
	// (issue #109): commands change every frame, so the CPU rewrites its
	// slot while the previous frame's copy is still in flight elsewhere.
	static constexpr uint32_t kMaxIndirectCommands = voxel_draw::kCommandsPerPass;
	static_assert(kMaxIndirectCommands == voxel_draw::kCommandsPerPass,
				  "OpaquePass command budget must match VoxelDrawDataLayout");
	static constexpr uint32_t kOpaqueBucketCount = 32;
	static constexpr float kOpaqueBucketWidth = 16.f;
	/// Commands of one kind, at `first` in this frame's indirect buffer. The
	/// occlusion test enables the ones that were not visible recently.
	enum Stream { RecentSolid, RecentCutout, TestedSolid, TestedCutout, kStreamCount };
	struct DrawStream
	{
		std::vector<Chunk::IndirectDraw> draws;
		VkBuffer commands{VK_NULL_HANDLE};
		uint32_t first{0};
		GroupedDraws grouped{};
		std::array<PageBatch, 128> batches{};
	};
	void collectDraws(const std::vector<Chunk *> &chunks, const FrameUBO &frame, uint32_t frameIndex,
					  VoxelDrawData *drawDataOut, AllocatedBuffer &drawDataBuffer, float detailMaxDistSq,
					  bool solidOpaqueFastPath);
	void drawStream(VkCommandBuffer cmd, Stream stream, const MeshArenas &arenas, bool recordTelemetry,
					uint64_t &lastBoundKey) const;
	/// Begin a pass over the scene depth.
	static void beginScene(VkCommandBuffer cmd, VkExtent2D extent, VkDescriptorSet set0, VkDescriptorSet set1,
						   VkPipelineLayout layout, const VkRenderingAttachmentInfo *color, const AllocatedImage &depth,
						   bool clearDepth);
	struct IndirectBatch
	{
		AllocatedBuffer buf{};
		void *mapped{nullptr};
	};
	VkContext *m_context{nullptr};
	VkPipeline m_pipeline{VK_NULL_HANDLE};
	VkPipeline m_solidDepthPipeline{VK_NULL_HANDLE};
	VkPipeline m_cutoutDepthPipeline{VK_NULL_HANDLE};
	// Debug env switches resolved ONCE at init (review §4.6): getenv used to
	// run in the per-frame record hot path (2+ calls/frame).
	bool m_drawDirect{false};
	bool m_cullSections{true};
	bool m_testOcclusion{true};
	std::array<IndirectBatch, VkFrameContext::kMaxFramesInFlight> m_indirect{};
	// Reused per-frame scratch: collecting ~15k commands must not
	// reallocate every frame (issue #109).
	std::array<std::vector<Chunk *>, kOpaqueBucketCount> m_opaqueBuckets;
	std::vector<Chunk::IndirectDraw> m_groupScratch;
	std::vector<uint32_t> m_testedSolidRemap;
	std::vector<uint32_t> m_testedCutoutRemap;
	std::array<DrawStream, kStreamCount> m_streams;
	SectionOcclusion m_occlusion;
	uint32_t m_lastCommands{0};
};
