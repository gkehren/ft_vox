#include "Renderer/ShadowPass.hpp"
#include "Renderer/FrameUBO.hpp"
#include "Renderer/MobRenderer.hpp"
#include "Renderer/IndirectDrawEmit.hpp"
#include "Renderer/VoxelDrawDataLayout.hpp"
#include "Vulkan/MeshArena.hpp"
#include <cstdlib>
#include <cstring>
#include <algorithm>
#include <cassert>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include "Vulkan/ImageBarrier.hpp"
#include "Vulkan/GraphicsPipelineBuilder.hpp"
#include "Vulkan/VkShader.hpp"
#include "utils.hpp"

#include <stdexcept>

namespace
{
static_assert(ShadowPass::kCascadeCount == telemetry::Shadow2 - telemetry::Shadow0 + 1,
              "Update workload telemetry when changing the cascade count");
auto beginR() { return vkCmdBeginRendering ? vkCmdBeginRendering : vkCmdBeginRenderingKHR; }
auto endR() { return vkCmdEndRendering ? vkCmdEndRendering : vkCmdEndRenderingKHR; }
} // namespace

void ShadowPass::init(VkContext &context)
{
	m_context = &context;
	const char *reuse = std::getenv("FT_VOX_REUSE_NEUTRAL_SHADOW_MAP");
	// Reuse neutral overview shadow maps by default; set =0 to disable for diagnostics (issue #505).
	m_reuseNeutralOverview = !(reuse && std::strcmp(reuse, "0") == 0);
	const char *cull = std::getenv("FT_VOX_CULL_FAR_SHADOW_RECEIVERS");
	m_cullReceivers = !(cull && std::strcmp(cull, "0") == 0);
	createResources();
	createIndirectBuffers();
}

void ShadowPass::createIndirectBuffers()
{
	for (auto &frameSlots : m_indirect)
		for (auto &b : frameSlots)
		{
			b.buf = createBuffer(m_context->getAllocator(),
								 static_cast<VkDeviceSize>(kMaxIndirectCommands) *
									 sizeof(VkDrawIndexedIndirectCommand),
								 VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT, VMA_MEMORY_USAGE_AUTO,
								 VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT |
									 VMA_ALLOCATION_CREATE_MAPPED_BIT);
			b.mapped = b.buf.info.pMappedData;
			if (!b.mapped)
				b.mapped = mapBuffer(m_context->getAllocator(), b.buf);
		}
}

void ShadowPass::destroyIndirectBuffers()
{
	if (!m_context)
		return;
	for (auto &frameSlots : m_indirect)
		for (auto &b : frameSlots)
		{
			if (b.buf.buffer != VK_NULL_HANDLE)
				destroyBuffer(m_context->getAllocator(), b.buf);
			b = {};
		}
}

void ShadowPass::shutdown()
{
	destroyPipeline();
	destroyResources();
	destroyIndirectBuffers();
	m_context = nullptr;
}

void ShadowPass::createResources()
{
	m_neutralOverviewReady = false;
	m_shadowMap = createImage2DArray(
		m_context->getAllocator(), m_context->getDevice(), m_mapSize, m_mapSize,
		static_cast<uint32_t>(kCascadeCount), m_depthFormat,
		VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
		VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE, VK_IMAGE_ASPECT_DEPTH_BIT);
	for (int i = 0; i < kCascadeCount; ++i)
	{
		m_shadowLayerViews[static_cast<size_t>(i)] = createImageView2DLayer(
			m_context->getDevice(), m_shadowMap.image, m_depthFormat, VK_IMAGE_ASPECT_DEPTH_BIT,
			static_cast<uint32_t>(i));
	}
	VkSamplerCreateInfo si{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
	si.magFilter = si.minFilter = VK_FILTER_LINEAR;
	si.addressModeU = si.addressModeV = si.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER;
	si.borderColor = VK_BORDER_COLOR_FLOAT_OPAQUE_WHITE;
	// Hardware depth comparison (issue #137): receivers sample a
	// sampler2DArrayShadow and every PCF tap gets 2x2 percentage-closer
	// filtering for free. LESS_OR_EQUAL + the opaque-white border keep
	// out-of-bounds taps lit.
	si.compareEnable = VK_TRUE;
	si.compareOp = VK_COMPARE_OP_LESS_OR_EQUAL;
	si.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
	if (vkCreateSampler(m_context->getDevice(), &si, nullptr, &m_shadowSampler) != VK_SUCCESS)
		throw std::runtime_error("Failed to create shadow sampler");
}

void ShadowPass::resizeShadowMap(uint32_t size)
{
	if (!m_context || size == 0 || size == m_mapSize)
		return;
	m_mapSize = size;
	destroyResources();
	createResources();
}

void ShadowPass::destroyResources()
{
	if (!m_context)
		return;
	for (auto &v : m_shadowLayerViews)
	{
		if (v != VK_NULL_HANDLE)
			vkDestroyImageView(m_context->getDevice(), v, nullptr);
		v = VK_NULL_HANDLE;
	}
	if (m_shadowSampler != VK_NULL_HANDLE)
	{
		vkDestroySampler(m_context->getDevice(), m_shadowSampler, nullptr);
		m_shadowSampler = VK_NULL_HANDLE;
	}
	if (m_shadowMap.image != VK_NULL_HANDLE)
		destroyImage(m_context->getAllocator(), m_context->getDevice(), m_shadowMap);
}

void ShadowPass::createPipeline(VkPipelineLayout layout, const VkPipelineVertexInputStateCreateInfo &vertexInput)
{
	m_layout = layout;
	VkDevice device = m_context->getDevice();
	ScopedShaderModule vert = loadScopedShaderModule(device, resolveSpvPath("shadow.vert.spv"));
	ScopedShaderModule solidVert = loadScopedShaderModule(device, resolveSpvPath("shadow_solid.vert.spv"));
	ScopedShaderModule frag = loadScopedShaderModule(device, resolveSpvPath("shadow.frag.spv"));
	VkPipelineShaderStageCreateInfo stages[2] = {
		{VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_VERTEX_BIT, vert, "main", nullptr},
		{VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_FRAGMENT_BIT, frag, "main", nullptr},
	};
	VkPipelineShaderStageCreateInfo solidStage{
		VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_VERTEX_BIT, solidVert, "main", nullptr};
	VkPipelineRasterizationStateCreateInfo raster{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
	raster.polygonMode = VK_POLYGON_MODE_FILL;
	raster.cullMode = VK_CULL_MODE_FRONT_BIT;
	raster.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
	raster.lineWidth = 1.f;
	raster.depthBiasEnable = VK_TRUE;
	raster.depthBiasConstantFactor = 1.75f;
	raster.depthBiasSlopeFactor = 2.5f;

	VkPipelineDepthStencilStateCreateInfo depth{VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
	depth.depthTestEnable = VK_TRUE;
	depth.depthWriteEnable = VK_TRUE;
	depth.depthCompareOp = VK_COMPARE_OP_LESS;

	VkPipeline newPipe = GraphicsPipelineBuilder()
							 .setLayout(layout)
							 .setShaderStages(stages, 2)
							 .setVertexInput(&vertexInput)
							 .setRaster(raster)
							 .setDepth(depth)
							 .setNoColorAttachments()
							 .setRenderingFormats(nullptr, 0, m_depthFormat)
							 .build(device);

	VkPipelineVertexInputStateCreateInfo solidInput = vertexInput;
	solidInput.vertexAttributeDescriptionCount = 1; // position only
	VkPipeline newSolid = VK_NULL_HANDLE;
	try
	{
		newSolid = GraphicsPipelineBuilder()
					   .setLayout(layout)
					   .setShaderStages(&solidStage, 1)
					   .setVertexInput(&solidInput)
					   .setRaster(raster)
					   .setDepth(depth)
					   .setNoColorAttachments()
					   .setRenderingFormats(nullptr, 0, m_depthFormat)
					   .build(device);
	}
	catch (...)
	{
		vkDestroyPipeline(device, newPipe, nullptr);
		throw;
	}

	destroyPipeline();
	m_pipeline = newPipe;
	m_solidPipeline = newSolid;
}

void ShadowPass::destroyPipeline()
{
	if (m_context && m_pipeline != VK_NULL_HANDLE)
		vkDestroyPipeline(m_context->getDevice(), m_pipeline, nullptr);
	if (m_context && m_solidPipeline != VK_NULL_HANDLE)
		vkDestroyPipeline(m_context->getDevice(), m_solidPipeline, nullptr);
	m_pipeline = m_solidPipeline = VK_NULL_HANDLE;
}

void ShadowPass::record(VkCommandBuffer cmd, uint32_t frameIndex, const std::vector<Chunk *> &shadowChunks,
						const std::array<glm::mat4, kCascadeCount> &cascades, float time,
						VkDescriptorSet set0, VkDescriptorSet set1, const MeshArenas &arenas, const FrameUBO &frame,
						VoxelDrawData *drawDataOut, AllocatedBuffer &drawDataBuffer,
						MobRenderer *mobs, VkGpuProfiler *gpu, bool directionalShadows,
						const std::array<shadow::ReceiverSlice, kCascadeCount> &receivers,
						bool solidOpaqueFastPath, bool skipDetailCasters, int activeCascadeCount)
{
	m_lastCommands = 0;
	m_lastRenderedCascades = 0;
	// Shared image access is ordered by the frame chain (or submitAndWait
	// in the capture harness). An already neutral read-only image needs
	// no barriers or depth attachment passes on subsequent overview frames.
	if (m_reuseNeutralOverview && !directionalShadows && m_neutralOverviewReady)
		return;

	const auto beginRendering = beginR();
	const auto endRendering = endR();

	// Alpha-cut shadows (PR #119): shadow.vert reads the MaterialTable
	// (set 0, binding 1) and shadow.frag samples the block texture array
	// (set 1, binding 0) to discard cutout texels. Solid batches use
	// m_solidPipeline (vertex-only depth fast-Z) when the active atlas
	// guarantees opaque solid layers.
	const std::array<VkDescriptorSet, 2> sets = {set0, set1};
	vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_layout, 0,
							static_cast<uint32_t>(sets.size()), sets.data(), 0, nullptr);

	vkbar::cmdTransitionDepth(cmd, m_shadowMap.image, VK_IMAGE_LAYOUT_UNDEFINED,
							  VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL, 0,
							  VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
							  VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT,
							  static_cast<uint32_t>(kCascadeCount));

	struct ShadowPC
	{
		glm::mat4 lightSpace;
		float time;
		float pad0 = 0.f, pad1 = 0.f, pad2 = 0.f;
	};
	static_assert(sizeof(ShadowPC) == 80, "ShadowPC must match shadow.vert");

	const int clampedCascades = std::clamp(activeCascadeCount, 1, kCascadeCount);
	const uint32_t batchLimit = indirectBatchLimit(
		m_context->hasMultiDrawIndirect(), m_context->maxDrawIndirectCount());

	for (int c = 0; c < kCascadeCount; ++c)
	{
		// Skip inactive cascades completely when directional shadows are active
		// (e.g. Performance mode uses 2 cascades and csm.inc.glsl clamps reads
		// to frame.cascadeSplits.w) — avoids wasted depth clears and stores.
		// Overview (!directionalShadows) still clears all layers to neutral 1.0.
		if (directionalShadows && c >= clampedCascades)
			continue;

		VkRenderingAttachmentInfo depthAtt{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
		depthAtt.imageView = m_shadowLayerViews[static_cast<size_t>(c)];
		depthAtt.imageLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
		depthAtt.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
		depthAtt.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
		depthAtt.clearValue.depthStencil = {1.0f, 0};

		VkRenderingInfo shadowInfo{VK_STRUCTURE_TYPE_RENDERING_INFO};
		shadowInfo.renderArea = {{0, 0}, {m_mapSize, m_mapSize}};
		shadowInfo.layerCount = 1;
		shadowInfo.pDepthAttachment = &depthAtt;
		beginRendering(cmd, &shadowInfo);

		VkViewport vp{0.f, 0.f, static_cast<float>(m_mapSize), static_cast<float>(m_mapSize), 0.f, 1.f};
		VkRect2D scissor{{0, 0}, {m_mapSize, m_mapSize}};
		vkCmdSetViewport(cmd, 0, 1, &vp);
		vkCmdSetScissor(cmd, 0, 1, &scissor);
		vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_layout, 0, 2, sets.data(), 0, nullptr);

		ShadowPC pc{};
		pc.lightSpace = cascades[static_cast<size_t>(c)];
		pc.time = time;
		// Nothing samples this cascade: the clear leaves it lit and in the
		// layout every consumer expects, without drawing a caster.
		const bool unused = m_cullReceivers && receivers[static_cast<size_t>(c)].empty();
		if (!directionalShadows || unused)
		{
			const auto mobPass = static_cast<GpuPass>(uint32_t(GpuPass::MobShadow0) + c);
			if (gpu) gpu->beginPass(cmd, mobPass);
			if (gpu) gpu->endPass(cmd, mobPass);
			endRendering(cmd);
			continue;
		}
		++m_lastRenderedCascades;
		vkCmdPushConstants(cmd, m_layout, VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof(ShadowPC), &pc);

		const shadow::CascadeCasterCull<Chunk::kOccupancySections> casterCull(
			pc.lightSpace, CHUNK_SIZE, CHUNK_HEIGHT, Chunk::kOccupancySectionSize);

		shadow::ShadowReceiverCull<Chunk::kOccupancySections> receiverCull;
		if (m_cullReceivers)
			receiverCull = shadow::ShadowReceiverCull<Chunk::kOccupancySections>(
				frame.projection, frame.view, glm::vec3(frame.viewPos), pc.lightSpace,
				receivers[static_cast<size_t>(c)], m_mapSize, CHUNK_SIZE, CHUNK_HEIGHT, Chunk::kOccupancySectionSize);

		m_solidScratch.clear();
		m_cutoutScratch.clear();
		if (m_solidScratch.capacity() < 4096)
			m_solidScratch.reserve(4096);
		if (m_cutoutScratch.capacity() < 4096)
			m_cutoutScratch.reserve(4096);
		size_t candidates = 0;       // committed draws in intersecting chunks, before section culling
		size_t cascadeDemanded = 0;  // commands requested (pre-truncation)
		for (Chunk *chunk : shadowChunks)
		{
			// hasRenderableOpaqueDraws() stays true while a replacement
			// mesh is pending (issue #177): shadows keep casting from the
			// committed geometry until the new mesh commits.
			if (!chunk || !chunk->hasRenderableOpaqueDraws())
				continue;

			const auto distances = casterCull.planeDistances(chunk->getPosition());
			if (!casterCull.intersectsChunk(distances))
				continue;
			const auto receiverDistances = receiverCull.planeDistances(chunk->getPosition());
			if (!receiverCull.intersectsChunk(receiverDistances))
				continue;

			const uint32_t cCount = chunk->getCachedOpaqueDrawCount();
			candidates += cCount;
			const auto *draws = chunk->cachedOpaqueDraws();
			for (uint32_t n = 0; n < cCount; ++n)
			{
				const auto &draw = draws[n];
				if (!casterCull.intersectsSection(distances, draw.opaqueSection) ||
					!receiverCull.intersectsSection(receiverDistances, draw.opaqueSection))
					continue;
				const uint32_t detailSkip = skipDetailCasters ? std::min(draw.detailIndexCount, draw.cmd.indexCount) : 0u;
				const uint32_t effectiveTotal = draw.cmd.indexCount - detailSkip;
				if (effectiveTotal == 0)
					continue;
				if (solidOpaqueFastPath)
				{
					const uint32_t solidCount = std::min(draw.solidIndexCount, effectiveTotal);
					const uint32_t cutoutCount = effectiveTotal - solidCount;
					const size_t needed = (solidCount > 0 ? 1u : 0u) + (cutoutCount > 0 ? 1u : 0u);
					cascadeDemanded += needed;
					if (m_solidScratch.size() + m_cutoutScratch.size() + needed <= kMaxIndirectCommands)
					{
						if (solidCount > 0)
						{
							Chunk::IndirectDraw sd = draw;
							sd.cmd.indexCount = solidCount;
							m_solidScratch.push_back(sd);
						}
						if (cutoutCount > 0)
						{
							Chunk::IndirectDraw cd = draw;
							cd.cmd.firstIndex += solidCount;
							cd.cmd.indexCount = cutoutCount;
							m_cutoutScratch.push_back(cd);
						}
					}
					else
					{
						static bool warned = false;
						if (!warned)
						{
							warned = true;
							std::cerr << "[indirect] shadow command capacity exceeded: demanded="
									  << cascadeDemanded
									  << " emitted=" << (m_solidScratch.size() + m_cutoutScratch.size())
									  << " capacity=" << kMaxIndirectCommands << " - draw skipped" << std::endl;
						}
					}
				}
				else
				{
					++cascadeDemanded;
					if (m_solidScratch.size() + m_cutoutScratch.size() + 1 <= kMaxIndirectCommands)
					{
						Chunk::IndirectDraw cd = draw;
						cd.cmd.indexCount = effectiveTotal;
						m_cutoutScratch.push_back(cd);
					}
					else
					{
						static bool warned = false;
						if (!warned)
						{
							warned = true;
							std::cerr << "[indirect] shadow command capacity exceeded: demanded="
									  << cascadeDemanded
									  << " emitted=" << (m_solidScratch.size() + m_cutoutScratch.size())
									  << " capacity=" << kMaxIndirectCommands << " - draw skipped" << std::endl;
						}
					}
				}
			}
		}
		telemetry::registry().add(static_cast<telemetry::Event>(telemetry::ShadowCandidates0 + c), candidates);
		m_lastCommands += static_cast<uint32_t>(std::min<size_t>(cascadeDemanded, UINT32_MAX));
		const size_t solidCount = m_solidScratch.size();
		const size_t cutoutCount = m_cutoutScratch.size();
		const size_t totalCount = solidCount + cutoutCount;
		if (totalCount > 0)
		{
			// Shadow cascades are orthographic depth-only passes whose input
			// chunk list is already in arbitrary residency order. Grouping each
			// stream stably by (vertexPage, indexPage) eliminates intra-cascade
			// VB/IB rebinds with zero Early-Z trade-off (issue #609).
			const auto drawKey = [](const Chunk::IndirectDraw &d) { return drawPagePairKey(d); };
			groupByPagePairStable(m_solidScratch, drawKey, m_groupScratch);
			groupByPagePairStable(m_cutoutScratch, drawKey, m_groupScratch);

			const uint32_t baseInstance = voxel_draw::shadowBase(static_cast<uint32_t>(c));
			assert(baseInstance + totalCount <= voxel_draw::kEntryCount);
			auto *dst = static_cast<VkDrawIndexedIndirectCommand *>(
				m_indirect[frameIndex][static_cast<size_t>(c)].mapped);
			std::array<PageBatch, 128> solidBatches{};
			std::array<PageBatch, 128> cutoutBatches{};
			GroupedDraws solidGrouped{};
			GroupedDraws cutoutGrouped{};
			if (solidCount > 0)
			{
				solidGrouped = emitGroupedIndirectDraws(
					m_solidScratch.data(), solidCount, baseInstance, dst, drawDataOut, solidBatches);
			}
			if (cutoutCount > 0)
			{
				cutoutGrouped = emitGroupedIndirectDraws(
					m_cutoutScratch.data(), cutoutCount, baseInstance + static_cast<uint32_t>(solidCount),
					dst + solidCount, drawDataOut, cutoutBatches);
			}

			vmaFlushAllocation(m_context->getAllocator(),
							   m_indirect[frameIndex][static_cast<size_t>(c)].buf.allocation, 0,
							   totalCount * sizeof(VkDrawIndexedIndirectCommand));
			if (drawDataOut)
			{
				vmaFlushAllocation(m_context->getAllocator(), drawDataBuffer.allocation,
								   baseInstance * sizeof(VoxelDrawData), totalCount * sizeof(VoxelDrawData));
			}

			uint64_t lastBoundKey = kNoPagePairKey;
			auto bindIfNeeded = [&](uint64_t key) {
				if (key == lastBoundKey)
					return;
				VkBuffer vb = arenas.opaqueVertex.pageBuffer(static_cast<uint32_t>(key >> 32));
				VkBuffer ib = arenas.opaqueIndex.pageBuffer(static_cast<uint32_t>(key & 0xffffffffu));
				VkDeviceSize voff = 0;
				vkCmdBindVertexBuffers(cmd, 0, 1, &vb, &voff);
				vkCmdBindIndexBuffer(cmd, ib, 0, VK_INDEX_TYPE_UINT32);
				lastBoundKey = key;
				telemetry::registry().add(telemetry::ArenaBinds);
			};

			auto issueShadowStream = [&](const std::vector<Chunk::IndirectDraw> &src, size_t cmdOffset,
										 const GroupedDraws &grouped, const std::array<PageBatch, 128> &batches) {
				forEachGroupedRun(src.data(), src.size(), grouped, batches,
								  [&](uint64_t key, uint32_t first, size_t runCount) {
									  bindIfNeeded(key);
									  issueIndirectRange(
										  cmd, m_indirect[frameIndex][static_cast<size_t>(c)].buf.buffer,
										  cmdOffset + first, runCount, batchLimit);
								  });
			};

			if (solidCount > 0)
			{
				vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_solidPipeline);
				issueShadowStream(m_solidScratch, 0, solidGrouped, solidBatches);
			}
			if (cutoutCount > 0)
			{
				vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_pipeline);
				issueShadowStream(m_cutoutScratch, solidCount, cutoutGrouped, cutoutBatches);
			}
			telemetry::registry().add(static_cast<telemetry::Event>(telemetry::Shadow0 + c), totalCount);
		}
        const auto mobPass = static_cast<GpuPass>(uint32_t(GpuPass::MobShadow0)+c);
        if (gpu) gpu->beginPass(cmd, mobPass);
        if (mobs) mobs->record(cmd, frameIndex, set0, c);
        if (gpu) gpu->endPass(cmd, mobPass);
		endRendering(cmd);
	}

	vkbar::cmdTransitionDepth(cmd, m_shadowMap.image, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
							  VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
							  VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT,
							  VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
							  static_cast<uint32_t>(kCascadeCount));
	m_neutralOverviewReady = !directionalShadows;
}
