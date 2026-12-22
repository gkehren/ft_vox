#include "Renderer/OpaquePass.hpp"
#include "Renderer/OpaqueSectionCull.hpp"
#include "Renderer/FrameUBO.hpp"
#include "Renderer/MobRenderer.hpp"
#include "Renderer/ItemEntityRenderer.hpp"
#include "Renderer/IndirectDrawEmit.hpp"
#include "Renderer/VoxelDrawDataLayout.hpp"
#include "Vulkan/MeshArena.hpp"
#include "Vulkan/ImageBarrier.hpp"
#include "Vulkan/GraphicsPipelineBuilder.hpp"
#include "Vulkan/VkShader.hpp"
#include "utils.hpp"

#include <cassert>
#include <cmath>
#include <cstring>
#include <iostream>
#include <optional>
#include <stdexcept>
#include <cstdlib>

namespace
{
auto beginR() { return vkCmdBeginRendering ? vkCmdBeginRendering : vkCmdBeginRenderingKHR; }
auto endR() { return vkCmdEndRendering ? vkCmdEndRendering : vkCmdEndRenderingKHR; }
} // namespace

void OpaquePass::init(VkContext &context)
{
	m_context = &context;
	// Debug env switches resolved once (review §4.6), not per frame.
	m_drawDirect = std::getenv("FT_VOX_DRAW_DIRECT") != nullptr;
	m_validateIndirect = std::getenv("FT_VOX_VALIDATE_INDIRECT") != nullptr;
	const char *cull = std::getenv("FT_VOX_CULL_OPAQUE_SECTIONS");
	m_cullSections = !(cull && std::strcmp(cull, "0") == 0);
	createIndirectBuffers();
}

void OpaquePass::createIndirectBuffers()
{
	for (IndirectBatch &b : m_indirect)
	{
		b.buf = createBuffer(m_context->getAllocator(),
							 static_cast<VkDeviceSize>(kMaxIndirectCommands) * sizeof(VkDrawIndexedIndirectCommand),
							 VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT, VMA_MEMORY_USAGE_AUTO,
							 VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT |
								 VMA_ALLOCATION_CREATE_MAPPED_BIT);
		b.mapped = b.buf.info.pMappedData;
		if (!b.mapped)
			b.mapped = mapBuffer(m_context->getAllocator(), b.buf);
	}
}

void OpaquePass::destroyIndirectBuffers()
{
	if (!m_context)
		return;
	for (IndirectBatch &b : m_indirect)
	{
		if (b.buf.buffer != VK_NULL_HANDLE)
			destroyBuffer(m_context->getAllocator(), b.buf);
		b = {};
	}
}

void OpaquePass::shutdown()
{
	destroyPipeline();
	destroyIndirectBuffers();
	m_context = nullptr;
}

void OpaquePass::createPipeline(VkPipelineLayout layout, const VkPipelineVertexInputStateCreateInfo &vertexInput,
								VkFormat colorFmt, VkFormat depthFmt)
{
	VkDevice device = m_context->getDevice();
	ScopedShaderModule vert = loadScopedShaderModule(device, resolveSpvPath("terrain.vert.spv"));
	ScopedShaderModule frag = loadScopedShaderModule(device, resolveSpvPath("terrain.frag.spv"));
	ScopedShaderModule indirectFrag = loadScopedShaderModule(device, resolveSpvPath("terrain_indirect.frag.spv"));
	VkPipelineShaderStageCreateInfo stages[2] = {
		{VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_VERTEX_BIT, vert, "main", nullptr},
		{VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_FRAGMENT_BIT, frag, "main", nullptr},
	};
	VkPipelineShaderStageCreateInfo indirectStages[2] = {
		stages[0],
		{VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_FRAGMENT_BIT, indirectFrag, "main", nullptr},
	};
	VkPipelineRasterizationStateCreateInfo raster{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
	raster.polygonMode = VK_POLYGON_MODE_FILL;
	raster.cullMode = VK_CULL_MODE_BACK_BIT;
	raster.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
	raster.lineWidth = 1.f;

	VkPipelineDepthStencilStateCreateInfo depth{VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
	depth.depthTestEnable = VK_TRUE;
	depth.depthWriteEnable = VK_TRUE;
	depth.depthCompareOp = VK_COMPARE_OP_LESS;

	VkPipelineColorBlendAttachmentState blendAtt{};
	blendAtt.colorWriteMask = 0xF;

	VkPipeline newPipe = GraphicsPipelineBuilder()
							 .setLayout(layout)
							 .setShaderStages(stages, 2)
							 .setVertexInput(&vertexInput)
							 .setRaster(raster)
							 .setDepth(depth)
							 .setColorBlendAttachments(&blendAtt, 1)
							 .setRenderingFormats(&colorFmt, 1, depthFmt)
							 .build(device);

	VkPipeline newIndirect = VK_NULL_HANDLE;
	try
	{
		newIndirect = GraphicsPipelineBuilder()
						  .setLayout(layout)
						  .setShaderStages(indirectStages, 2)
						  .setVertexInput(&vertexInput)
						  .setRaster(raster)
						  .setDepth(depth)
						  .setColorBlendAttachments(&blendAtt, 1)
						  .setRenderingFormats(&colorFmt, 1, depthFmt)
						  .build(device);
	}
	catch (...)
	{
		vkDestroyPipeline(device, newPipe, nullptr);
		throw;
	}

	destroyPipeline();
	m_pipeline = newPipe;
	m_indirectPipeline = newIndirect;
}

void OpaquePass::destroyPipeline()
{
	if (m_context && m_pipeline != VK_NULL_HANDLE)
		vkDestroyPipeline(m_context->getDevice(), m_pipeline, nullptr);
	if (m_context && m_indirectPipeline != VK_NULL_HANDLE)
		vkDestroyPipeline(m_context->getDevice(), m_indirectPipeline, nullptr);
	m_pipeline = m_indirectPipeline = VK_NULL_HANDLE;
}

void OpaquePass::record(VkCommandBuffer cmd, VkExtent2D extent, VkDescriptorSet set0, VkDescriptorSet set1,
						VkPipelineLayout layout, AllocatedImage &hdr,
						AllocatedImage &indirect, AllocatedImage &indirectDepth, AllocatedImage &depth,
						const std::vector<Chunk *> &chunks, const FrameUBO &frame, OverlayRenderer &overlays,
						const VkClearColorValue &clearColor, uint32_t frameIndex, const MeshArenas &arenas,
						VoxelDrawData *drawDataOut, AllocatedBuffer &drawDataBuffer,
						VkGpuProfiler *gpu, MobRenderer *mobs, ItemEntityRenderer *items, bool drawIndirect,
						float detailMaxDistSq)
{
	if (gpu) gpu->beginPass(cmd, GpuPass::Opaque);
	const auto beginRendering = beginR();
	const auto endRendering = endR();

	if (drawIndirect)
	{
		vkbar::cmdTransitionColor(cmd, indirect.image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
								  0, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
								  VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT);
		vkbar::cmdTransitionDepth(cmd, indirectDepth.image, VK_IMAGE_LAYOUT_UNDEFINED,
								  VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL, 0,
								  VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
								  VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT);
	}
	vkbar::cmdTransitionColor(cmd, hdr.image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
							  0, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
							  VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT);
	vkbar::cmdTransitionDepth(cmd, depth.image, VK_IMAGE_LAYOUT_UNDEFINED,
							  VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL, 0,
							  VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
							  VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT);

	VkViewport viewport{0.f, static_cast<float>(extent.height), static_cast<float>(extent.width),
						-static_cast<float>(extent.height), 0.f, 1.f};
	VkRect2D scissor{{0, 0}, extent};

	// Coarse near-to-far chunk bucketing (32 buckets, 16 m wide, preserving
	// residency order inside each bucket) lets Early-Z / HSR reject distant
	// terrain and vegetation behind foreground trees/hills with O(N) CPU cost.
	// Pass 1 (indirect diffuse) and Pass 2 (HDR opaque) consume this exact
	// same command list, so coplanar depth-test winners stay consistent across
	// both passes.
	for (auto &bucket : m_opaqueBuckets)
		bucket.clear();
	const float camOffsetX = frame.viewPos.x - CHUNK_SIZE * 0.5f;
	const float camOffsetZ = frame.viewPos.z - CHUNK_SIZE * 0.5f;
	for (Chunk *chunk : chunks)
	{
		if (!chunk || !chunk->hasRenderableOpaqueDraws())
			continue;
		const glm::vec3 p = chunk->getPosition();
		const float dx = p.x - camOffsetX;
		const float dz = p.z - camOffsetZ;
		uint32_t bucket = static_cast<uint32_t>(std::sqrt(dx * dx + dz * dz) / kOpaqueBucketWidth);
		if (bucket >= kOpaqueBucketCount)
			bucket = kOpaqueBucketCount - 1;
		m_opaqueBuckets[bucket].push_back(chunk);
	}

	// Issue #109: one indirect command per live section, grouped by arena
	// page pair - collected once and shared between the half-res indirect
	// diffuse pass (#385) and the full-res HDR opaque pass.
	std::optional<shadow::CascadeCasterCull<Chunk::kOccupancySections>> cameraCull;
	if (m_cullSections)
	{
		const auto clip = frame.projection * frame.view;
		if (opaque::validClip(clip))
			cameraCull.emplace(clip, CHUNK_SIZE, CHUNK_HEIGHT, Chunk::kOccupancySectionSize);
	}
	size_t demandedCount = 0; // after section culling, before capacity truncation
	size_t count = 0;         // commands actually emitted this frame
	if (m_scratch.size() < kMaxIndirectCommands)
		m_scratch.resize(kMaxIndirectCommands);
	Chunk::IndirectDraw *outPtr = m_scratch.data();
	for (const auto &bucket : m_opaqueBuckets)
	{
		for (Chunk *chunk : bucket)
		{
			std::span retained(chunk->cachedOpaqueDraws(), chunk->getCachedOpaqueDrawCount());
			if (cameraCull)
				retained = opaque::visibleSections(*cameraCull, retained);
			if (retained.empty())
				continue;
			bool omitDetails = false;
			if (detailMaxDistSq > 0.f)
			{
				const glm::vec3 p = chunk->getPosition();
				const float dx = p.x - camOffsetX;
				const float dz = p.z - camOffsetZ;
				omitDetails = (dx * dx + dz * dz) > detailMaxDistSq;
			}
			if (!omitDetails)
			{
				const size_t n = retained.size();
				demandedCount += n;
				if (count + n <= kMaxIndirectCommands)
				{
					std::memcpy(outPtr + count, retained.data(), retained.size_bytes());
					count += n;
				}
				else
				{
					static bool warned = false;
					if (!warned)
					{
						warned = true;
						std::cerr << "[indirect] opaque command capacity exceeded: demanded=" << demandedCount
								  << " emitted=" << count << " capacity=" << kMaxIndirectCommands
								  << " chunkCommands=" << n << " - chunk skipped" << std::endl;
					}
				}
			}
			else
			{
				for (const Chunk::IndirectDraw &d : retained)
				{
					const uint32_t detailSkip = std::min(d.detailIndexCount, d.cmd.indexCount);
					const uint32_t effectiveCount = d.cmd.indexCount - detailSkip;
					if (effectiveCount == 0)
						continue;
					++demandedCount;
					if (count < kMaxIndirectCommands)
					{
						Chunk::IndirectDraw trimmed = d;
						trimmed.cmd.indexCount = effectiveCount;
						outPtr[count++] = trimmed;
					}
				}
			}
		}
	}
	m_lastCommands = static_cast<uint32_t>(std::min<size_t>(demandedCount, UINT32_MAX));
	const uint32_t baseInstance = voxel_draw::kOpaqueBase;
	std::array<PageBatch, 128> batches{};
	GroupedDraws grouped{};
	uint32_t batchLimit = 1;
	if (m_drawDirect)
	{
		assert(count <= kMaxIndirectCommands);
		assert(baseInstance + count <= voxel_draw::kEntryCount);
		if (drawDataOut && count > 0)
		{
			for (size_t i = 0; i < count; ++i)
			{
				drawDataOut[baseInstance + i].worldOrigin = m_scratch[i].chunkOrigin;
				drawDataOut[baseInstance + i].flags = 0;
			}
			vmaFlushAllocation(m_context->getAllocator(), drawDataBuffer.allocation,
							   baseInstance * sizeof(VoxelDrawData), count * sizeof(VoxelDrawData));
		}
	}
	else if (count > 0)
	{
		assert(count <= kMaxIndirectCommands && "OpaquePass: indirect command capacity exceeded");
		assert(baseInstance + count <= voxel_draw::kEntryCount);
		batchLimit = indirectBatchLimit(
			m_context->hasMultiDrawIndirect(), m_context->maxDrawIndirectCount());
		auto *dst = static_cast<VkDrawIndexedIndirectCommand *>(m_indirect[frameIndex].mapped);
		grouped = emitGroupedIndirectDraws(
			m_scratch.data(), count, baseInstance, dst, drawDataOut, batches);
		vmaFlushAllocation(m_context->getAllocator(), m_indirect[frameIndex].buf.allocation, 0,
						   count * sizeof(VkDrawIndexedIndirectCommand));
		if (drawDataOut)
			vmaFlushAllocation(m_context->getAllocator(), drawDataBuffer.allocation,
							   baseInstance * sizeof(VoxelDrawData), count * sizeof(VoxelDrawData));
	}

	auto issueTerrainDraws = [&](bool recordTelemetry) {
		if (m_drawDirect)
		{
			VkBuffer curV = VK_NULL_HANDLE, curI = VK_NULL_HANDLE;
			for (size_t i = 0; i < count; ++i)
			{
				const Chunk::IndirectDraw &d = m_scratch[i];
				VkBuffer vb = arenas.opaqueVertex.pageBuffer(d.vertexPage);
				VkBuffer ib = arenas.opaqueIndex.pageBuffer(d.indexPage);
				if (vb != curV || ib != curI)
				{
					VkDeviceSize voff = 0;
					vkCmdBindVertexBuffers(cmd, 0, 1, &vb, &voff);
					vkCmdBindIndexBuffer(cmd, ib, 0, VK_INDEX_TYPE_UINT32);
					curV = vb;
					curI = ib;
				}
				vkCmdDrawIndexed(cmd, d.cmd.indexCount, 1, d.cmd.firstIndex,
				                 d.cmd.vertexOffset, static_cast<uint32_t>(baseInstance + i));
			}
		}
		else if (count > 0)
		{
			if (!grouped.usedFallback)
			{
				for (size_t b = 0; b < grouped.batchCount; ++b)
				{
					const uint64_t key = batches[b].key;
					VkBuffer vb = arenas.opaqueVertex.pageBuffer(static_cast<uint32_t>(key >> 32));
					VkBuffer ib = arenas.opaqueIndex.pageBuffer(static_cast<uint32_t>(key & 0xffffffffu));
					VkDeviceSize voff = 0;
					vkCmdBindVertexBuffers(cmd, 0, 1, &vb, &voff);
					vkCmdBindIndexBuffer(cmd, ib, 0, VK_INDEX_TYPE_UINT32);
					issueIndirectRange(cmd, m_indirect[frameIndex].buf.buffer, batches[b].first,
									   batches[b].count, batchLimit);
					if (recordTelemetry)
						telemetry::registry().add(telemetry::ArenaBinds);
				}
			}
			else
			{
				size_t i = 0;
				uint32_t first = 0;
				while (i < count)
				{
					const uint64_t key = (uint64_t(m_scratch[i].vertexPage) << 32) | m_scratch[i].indexPage;
					size_t j = i;
					while (j < count &&
						   ((uint64_t(m_scratch[j].vertexPage) << 32) | m_scratch[j].indexPage) == key)
						++j;
					VkBuffer vb = arenas.opaqueVertex.pageBuffer(static_cast<uint32_t>(key >> 32));
					VkBuffer ib = arenas.opaqueIndex.pageBuffer(static_cast<uint32_t>(key & 0xffffffffu));
					VkDeviceSize voff = 0;
					vkCmdBindVertexBuffers(cmd, 0, 1, &vb, &voff);
					vkCmdBindIndexBuffer(cmd, ib, 0, VK_INDEX_TYPE_UINT32);
					issueIndirectRange(cmd, m_indirect[frameIndex].buf.buffer, first, j - i, batchLimit);
					if (recordTelemetry)
						telemetry::registry().add(telemetry::ArenaBinds);
					first += static_cast<uint32_t>(j - i);
					i = j;
				}
			}
			if (recordTelemetry)
				telemetry::registry().add(telemetry::OpaqueDraws, count);
		}
	};

	// Pass 1: half-res indirect-diffuse + vertex-visibility ROP pass (issue #385).
	// Uses the same near-to-far bucketed command list as Pass 2 (residency order
	// preserved within each 16 m bucket) so ROP ordering stays deterministic and
	// identical between Pass 1 and Pass 2. Skipped completely (no clear, no
	// store, no render pass) when SSAO/composite does not consume it.
	if (drawIndirect)
	{
		const VkExtent2D halfExtent{indirect.width, indirect.height};
		VkRenderingAttachmentInfo indirectAtt{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
		indirectAtt.imageView = indirect.view;
		indirectAtt.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
		indirectAtt.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
		indirectAtt.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
		indirectAtt.clearValue.color = {{0.f, 0.f, 0.f, 0.f}};

		VkRenderingAttachmentInfo indirectDepthAtt{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
		indirectDepthAtt.imageView = indirectDepth.view;
		indirectDepthAtt.imageLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
		indirectDepthAtt.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
		indirectDepthAtt.storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
		indirectDepthAtt.clearValue.depthStencil = {1.0f, 0};

		VkRenderingInfo ri{VK_STRUCTURE_TYPE_RENDERING_INFO};
		ri.renderArea = {{0, 0}, halfExtent};
		ri.layerCount = 1;
		ri.colorAttachmentCount = 1;
		ri.pColorAttachments = &indirectAtt;
		ri.pDepthAttachment = &indirectDepthAtt;
		beginRendering(cmd, &ri);

		const VkViewport halfVp{-0.25f, static_cast<float>(extent.height) * 0.5f - 0.25f,
								static_cast<float>(extent.width) * 0.5f,
								-static_cast<float>(extent.height) * 0.5f, 0.f, 1.f};
		const VkRect2D halfSc{{0, 0}, halfExtent};
		vkCmdSetViewport(cmd, 0, 1, &halfVp);
		vkCmdSetScissor(cmd, 0, 1, &halfSc);

		VkDescriptorSet sets[2] = {set0, set1};
		vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, layout, 0, 2, sets, 0, nullptr);
		vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_indirectPipeline);
		issueTerrainDraws(false);
		if (mobs)
			mobs->recordIndirect(cmd, frameIndex, set0);
		if (items)
			items->recordIndirect(cmd, frameIndex, set0, set1);
		endRendering(cmd);
	}

	// Pass 2: single full-res HDR color attachment + live scene depth.
	VkRenderingAttachmentInfo colorAtt{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
	colorAtt.imageView = hdr.view;
	colorAtt.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
	colorAtt.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
	colorAtt.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
	colorAtt.clearValue.color = clearColor;
	colorAtt.clearValue.color.float32[3] = 0.f;

	VkRenderingAttachmentInfo depthAtt{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
	depthAtt.imageView = depth.view;
	depthAtt.imageLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
	depthAtt.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
	depthAtt.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
	depthAtt.clearValue.depthStencil = {1.0f, 0};

	VkRenderingInfo ri{VK_STRUCTURE_TYPE_RENDERING_INFO};
	ri.renderArea = {{0, 0}, extent};
	ri.layerCount = 1;
	ri.colorAttachmentCount = 1;
	ri.pColorAttachments = &colorAtt;
	ri.pDepthAttachment = &depthAtt;
	beginRendering(cmd, &ri);

	vkCmdSetViewport(cmd, 0, 1, &viewport);
	vkCmdSetScissor(cmd, 0, 1, &scissor);

	VkDescriptorSet sets[2] = {set0, set1};
	vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, layout, 0, 2, sets, 0, nullptr);
	vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_pipeline);
	issueTerrainDraws(true);
	if (m_validateIndirect)
		++m_debugFrames;
	if (gpu) gpu->endPass(cmd, GpuPass::Opaque);
	if (gpu) gpu->beginPass(cmd, GpuPass::Mobs);
	if (mobs) mobs->record(cmd, frameIndex, set0);
	if (items) items->record(cmd, frameIndex, set0, set1);
	if (gpu) gpu->endPass(cmd, GpuPass::Mobs);
	if (gpu) gpu->beginPass(cmd, GpuPass::Overlays);
	overlays.record(cmd, set0, chunks);
	if (gpu) gpu->endPass(cmd, GpuPass::Overlays);
	endRendering(cmd);
}
