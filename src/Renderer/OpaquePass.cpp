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
	const char *cull = std::getenv("FT_VOX_CULL_OPAQUE_SECTIONS");
	m_cullSections = !(cull && std::strcmp(cull, "0") == 0);
	createIndirectBuffers();
	const char *occlusion = std::getenv("FT_VOX_CULL_HIDDEN_SECTIONS");
	m_testOcclusion = !(occlusion && std::strcmp(occlusion, "0") == 0) && !m_drawDirect &&
					  m_occlusion.init(context, kMaxIndirectCommands);
}

void OpaquePass::createIndirectBuffers()
{
	for (IndirectBatch &b : m_indirect)
	{
		b.buf = createBuffer(m_context->getAllocator(),
							 static_cast<VkDeviceSize>(kMaxIndirectCommands) * sizeof(VkDrawIndexedIndirectCommand),
							 VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT, VMA_MEMORY_USAGE_AUTO,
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
	m_occlusion.shutdown();
	destroyIndirectBuffers();
	m_context = nullptr;
}

void OpaquePass::createPipeline(VkPipelineLayout layout, VkDescriptorSetLayout frameSet,
								const VkPipelineVertexInputStateCreateInfo &vertexInput, VkFormat colorFmt, VkFormat depthFmt)
{
	VkDevice device = m_context->getDevice();
	ScopedShaderModule vert = loadScopedShaderModule(device, resolveSpvPath("terrain.vert.spv"));
	ScopedShaderModule frag = loadScopedShaderModule(device, resolveSpvPath("terrain.frag.spv"));
	ScopedShaderModule depthFrag = loadScopedShaderModule(device, resolveSpvPath("terrain_depth.frag.spv"));
	VkPipelineShaderStageCreateInfo stages[2] = {
		{VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_VERTEX_BIT, vert, "main", nullptr},
		{VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_FRAGMENT_BIT, frag, "main", nullptr},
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

	std::array<VkPipeline, 3> built{}; // lit, solid depth, cutout depth
	try
	{
		const auto depthOnly = [&](uint32_t stageCount) {
			return GraphicsPipelineBuilder()
				.setLayout(layout)
				.setShaderStages(stages, stageCount)
				.setVertexInput(&vertexInput)
				.setRaster(raster)
				.setDepth(depth)
				.setNoColorAttachments()
				.setRenderingFormats(nullptr, 0, depthFmt)
				.build(device);
		};
		built[1] = depthOnly(1); // no fragment shader: nothing to discard
		stages[1].module = depthFrag;
		built[2] = depthOnly(2);

		// The prepass owns visibility. The lit pass shades the surface that
		// matches its depth, once, and tests before the fragment shader.
		stages[1].module = frag;
		depth.depthWriteEnable = VK_FALSE;
		depth.depthCompareOp = VK_COMPARE_OP_EQUAL;
		built[0] = GraphicsPipelineBuilder()
					   .setLayout(layout)
					   .setShaderStages(stages, 2)
					   .setVertexInput(&vertexInput)
					   .setRaster(raster)
					   .setDepth(depth)
					   .setColorBlendAttachments(&blendAtt, 1)
					   .setRenderingFormats(&colorFmt, 1, depthFmt)
					   .build(device);
	}
	catch (...)
	{
		for (VkPipeline pipeline : built)
			if (pipeline != VK_NULL_HANDLE)
				vkDestroyPipeline(device, pipeline, nullptr);
		throw;
	}

	destroyPipeline();
	m_pipeline = built[0];
	m_solidDepthPipeline = built[1];
	m_cutoutDepthPipeline = built[2];
	if (m_testOcclusion)
		m_occlusion.createPipeline(frameSet, depthFmt);
}

void OpaquePass::destroyPipeline()
{
	for (VkPipeline *pipeline : {&m_pipeline, &m_solidDepthPipeline, &m_cutoutDepthPipeline})
	{
		if (m_context && *pipeline != VK_NULL_HANDLE)
			vkDestroyPipeline(m_context->getDevice(), *pipeline, nullptr);
		*pipeline = VK_NULL_HANDLE;
	}
}

void OpaquePass::collectDraws(const std::vector<Chunk *> &chunks, const FrameUBO &frame, uint32_t frameIndex,
							  VoxelDrawData *drawDataOut, AllocatedBuffer &drawDataBuffer, float detailMaxDistSq,
							  bool solidOpaqueFastPath)
{
	// Coarse near-to-far chunk bucketing (32 buckets, 16 m wide, preserving
	// residency order inside each bucket) lets Early-Z / HSR reject distant
	// terrain and vegetation behind foreground trees/hills with O(N) CPU cost.
	// The depth prepass and the lit pass consume this same command list.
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

	// Issue #109: one indirect command per live section, grouped by arena page
	// pair. A section with both solid and cutout faces gives two commands, so
	// that the prepass draws the solid ones without a fragment shader.
	std::optional<shadow::CascadeCasterCull<Chunk::kOccupancySections>> cameraCull;
	if (m_cullSections)
	{
		const auto clip = frame.projection * frame.view;
		if (opaque::validClip(clip))
			cameraCull.emplace(clip, CHUNK_SIZE, CHUNK_HEIGHT, Chunk::kOccupancySectionSize);
	}
	// The box test needs an eye: the overview camera draws everything.
	const bool testOcclusion = m_testOcclusion && frame.projection[3][3] == 0.f;
	const glm::vec3 eye(frame.viewPos);
	if (m_testOcclusion)
		m_occlusion.beginFrame(frameIndex);
	size_t demandedCount = 0; // after section culling, before capacity truncation
	for (DrawStream &stream : m_streams)
		stream.draws.clear();
	// Returns the index of the command in its stream.
	const auto append = [&](Stream stream, const Chunk::IndirectDraw &draw, uint32_t firstIndex,
							uint32_t indexCount) -> uint32_t {
		if (indexCount == 0)
			return SectionOcclusion::kNoCommand;
		auto &draws = m_streams[stream].draws;
		if (demandedCount++ < kMaxIndirectCommands)
		{
			draws.push_back(draw);
			draws.back().cmd.firstIndex += firstIndex;
			draws.back().cmd.indexCount = indexCount;
			if (stream >= TestedSolid)
				draws.back().cmd.instanceCount = 0;
			return static_cast<uint32_t>(draws.size() - 1);
		}
		static bool warned = false;
		if (!warned)
		{
			warned = true;
			std::cerr << "[indirect] opaque command capacity exceeded: capacity=" << kMaxIndirectCommands
					  << " - draw skipped" << std::endl;
		}
		return SectionOcclusion::kNoCommand;
	};
	// Coarse Early-Z distance rings over the 32 16 m buckets (issue #609):
	//   [0..4)  -> 0..64 m (near foreground occluders)
	//   [4..16) -> 64..256 m (midground)
	//   [16..32)-> 256 m+ (far / horizon)
	// Within each ring, draws in each stream are stably grouped by their actual
	// (vertexPage, indexPage) pair (including chunks whose sections span two
	// pages), while preserving fine 16 m near-to-far order inside each
	// (ring, pagePair) and remapping SectionOcclusion command indices cleanly.
	static constexpr std::array<uint32_t, 4> kRingBounds = {0, 4, 16, kOpaqueBucketCount};
	std::array<std::array<size_t, 4>, kStreamCount> ringStarts{};
	for (size_t ring = 0; ring + 1 < kRingBounds.size(); ++ring)
	{
		for (size_t s = 0; s < kStreamCount; ++s)
			ringStarts[s][ring] = m_streams[s].draws.size();
		for (uint32_t b = kRingBounds[ring]; b < kRingBounds[ring + 1]; ++b)
		{
			for (Chunk *chunk : m_opaqueBuckets[b])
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
				const glm::ivec3 origin = retained.front().chunkOrigin;
				SectionOcclusion::Column *column = testOcclusion ? &m_occlusion.column(origin) : nullptr;
				// The near plane can cut the boxes around the eye: draw those first.
				const glm::vec3 toEye = eye - glm::vec3(origin);
				const bool eyeColumn = toEye.x > -1.f && toEye.x < CHUNK_SIZE + 1.f && toEye.z > -1.f && toEye.z < CHUNK_SIZE + 1.f;
				for (const Chunk::IndirectDraw &d : retained)
				{
					const uint32_t total =
						d.cmd.indexCount - (omitDetails ? std::min(d.detailIndexCount, d.cmd.indexCount) : 0u);
					const uint32_t solid = solidOpaqueFastPath ? std::min(d.solidIndexCount, total) : 0u;
					const uint32_t cutout = total - solid;
					if (!column || total == 0 || m_occlusion.full())
					{
						append(RecentSolid, d, 0u, solid);
						append(RecentCutout, d, solid, cutout);
						continue;
					}
					// A LOD range covers the full height and uses the first bit.
					const bool lod = d.opaqueSection >= Chunk::kOccupancySections;
					const uint32_t bit = lod ? 0u : d.opaqueSection;
					SectionOcclusion::Candidate box;
					box.origin = origin + glm::ivec3(0, lod ? 0 : int(bit) * Chunk::kOccupancySectionSize, 0);
					box.height = float(lod ? CHUNK_HEIGHT : Chunk::kOccupancySectionSize);
					// Only cutout faces sway, by less than 0.2 block (FoliageBounds.hpp).
					box.margin = cutout ? 0.25f : 1.f / 64.f;
					const float eyeHeight = eye.y - static_cast<float>(box.origin.y);
					const bool around = eyeColumn && eyeHeight > -1.f && eyeHeight < box.height + 1.f;
					const bool first = around || ((column->recent >> bit) & 1u);
					const uint32_t solidIndex = append(first ? RecentSolid : TestedSolid, d, 0u, solid);
					const uint32_t cutoutIndex = append(first ? RecentCutout : TestedCutout, d, solid, cutout);
					if (around)
					{
						column->recent |= static_cast<uint16_t>(1u << bit);
						continue;
					}
					if (!first)
					{
						box.solidCommand = solidIndex;
						box.cutoutCommand = cutoutIndex;
					}
					m_occlusion.add(box, *column, bit);
				}
			}
		}
	}
	for (size_t s = 0; s < kStreamCount; ++s)
		ringStarts[s][3] = m_streams[s].draws.size();

	const auto drawKey = [](const Chunk::IndirectDraw &d) { return drawPagePairKey(d); };
	m_testedSolidRemap.resize(m_streams[TestedSolid].draws.size());
	m_testedCutoutRemap.resize(m_streams[TestedCutout].draws.size());
	for (size_t ring = 0; ring + 1 < kRingBounds.size(); ++ring)
	{
		groupRangeByPagePairStable(m_streams[RecentSolid].draws, ringStarts[RecentSolid][ring],
								   ringStarts[RecentSolid][ring + 1], drawKey, m_groupScratch);
		groupRangeByPagePairStable(m_streams[RecentCutout].draws, ringStarts[RecentCutout][ring],
								   ringStarts[RecentCutout][ring + 1], drawKey, m_groupScratch);
		groupRangeByPagePairStable(m_streams[TestedSolid].draws, ringStarts[TestedSolid][ring],
								   ringStarts[TestedSolid][ring + 1], drawKey, m_groupScratch,
								   &m_testedSolidRemap);
		groupRangeByPagePairStable(m_streams[TestedCutout].draws, ringStarts[TestedCutout][ring],
								   ringStarts[TestedCutout][ring + 1], drawKey, m_groupScratch,
								   &m_testedCutoutRemap);
	}
	m_lastCommands = static_cast<uint32_t>(std::min<size_t>(demandedCount, UINT32_MAX));
	size_t count = 0;
	for (size_t i = 0; i < kStreamCount; ++i)
	{
		m_streams[i].first = static_cast<uint32_t>(count);
		m_streams[i].commands = i < TestedSolid ? m_indirect[frameIndex].buf.buffer : m_occlusion.commands();
		count += m_streams[i].draws.size();
	}
	assert(voxel_draw::kOpaqueBase + count <= voxel_draw::kEntryCount);
	if (testOcclusion)
		for (auto &box : m_occlusion.candidates())
		{
			if (box.solidCommand != SectionOcclusion::kNoCommand)
				box.solidCommand = m_testedSolidRemap[box.solidCommand] + m_streams[TestedSolid].first;
			if (box.cutoutCommand != SectionOcclusion::kNoCommand)
				box.cutoutCommand = m_testedCutoutRemap[box.cutoutCommand] + m_streams[TestedCutout].first;
		}
	if (count == 0)
		return;
	auto *commands = static_cast<VkDrawIndexedIndirectCommand *>(m_indirect[frameIndex].mapped);
	for (DrawStream &stream : m_streams)
		stream.grouped = emitGroupedIndirectDraws(stream.draws.data(), stream.draws.size(),
												  voxel_draw::kOpaqueBase + stream.first, commands + stream.first,
												  drawDataOut, stream.batches);
	vmaFlushAllocation(m_context->getAllocator(), m_indirect[frameIndex].buf.allocation, 0,
					   count * sizeof(VkDrawIndexedIndirectCommand));
	if (drawDataOut)
		vmaFlushAllocation(m_context->getAllocator(), drawDataBuffer.allocation,
						   voxel_draw::kOpaqueBase * sizeof(VoxelDrawData), count * sizeof(VoxelDrawData));
}

void OpaquePass::drawStream(VkCommandBuffer cmd, Stream id, const MeshArenas &arenas, bool recordTelemetry,
							uint64_t &lastBoundKey) const
{
	const DrawStream &stream = m_streams[id];
	const auto &draws = stream.draws;
	if (draws.empty())
		return;
	const auto bindPages = [&](uint32_t vertexPage, uint32_t indexPage) -> bool {
		const uint64_t key = drawPagePairKey(vertexPage, indexPage);
		if (key == lastBoundKey)
			return false;
		VkBuffer vb = arenas.opaqueVertex.pageBuffer(vertexPage);
		const VkDeviceSize offset = 0;
		vkCmdBindVertexBuffers(cmd, 0, 1, &vb, &offset);
		vkCmdBindIndexBuffer(cmd, arenas.opaqueIndex.pageBuffer(indexPage), 0, VK_INDEX_TYPE_UINT32);
		lastBoundKey = key;
		return true;
	};
	if (m_drawDirect)
	{
		for (size_t i = 0; i < draws.size(); ++i)
		{
			const Chunk::IndirectDraw &d = draws[i];
			bindPages(d.vertexPage, d.indexPage);
			vkCmdDrawIndexed(cmd, d.cmd.indexCount, 1, d.cmd.firstIndex, d.cmd.vertexOffset,
							 static_cast<uint32_t>(voxel_draw::kOpaqueBase + stream.first + i));
		}
		return;
	}
	const uint32_t batchLimit = indirectBatchLimit(m_context->hasMultiDrawIndirect(), m_context->maxDrawIndirectCount());
	const auto issueRun = [&](uint32_t vertexPage, uint32_t indexPage, size_t first, size_t runCount) {
		const bool rebound = bindPages(vertexPage, indexPage);
		issueIndirectRange(cmd, stream.commands, stream.first + first, runCount, batchLimit);
		if (recordTelemetry && rebound)
			telemetry::registry().add(telemetry::ArenaBinds);
	};
	if (!stream.grouped.usedFallback)
	{
		for (size_t b = 0; b < stream.grouped.batchCount; ++b)
		{
			const PageBatch &batch = stream.batches[b];
			issueRun(static_cast<uint32_t>(batch.key >> 32), static_cast<uint32_t>(batch.key & 0xffffffffu),
					 batch.first, batch.count);
		}
	}
	else
	{
		for (size_t i = 0, j = 0; i < draws.size(); i = j)
		{
			while (j < draws.size() && draws[j].vertexPage == draws[i].vertexPage &&
				   draws[j].indexPage == draws[i].indexPage)
				++j;
			issueRun(draws[i].vertexPage, draws[i].indexPage, i, j - i);
		}
	}
	if (recordTelemetry && !draws.empty())
		telemetry::registry().add(telemetry::OpaqueDraws, draws.size());
}

void OpaquePass::beginScene(VkCommandBuffer cmd, VkExtent2D extent, VkDescriptorSet set0, VkDescriptorSet set1,
							VkPipelineLayout layout, const VkRenderingAttachmentInfo *color, const AllocatedImage &depth,
							bool clearDepth)
{
	VkRenderingAttachmentInfo depthAtt{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
	depthAtt.imageView = depth.view;
	depthAtt.imageLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
	depthAtt.loadOp = clearDepth ? VK_ATTACHMENT_LOAD_OP_CLEAR : VK_ATTACHMENT_LOAD_OP_LOAD;
	depthAtt.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
	depthAtt.clearValue.depthStencil = {1.0f, 0};

	VkRenderingInfo ri{VK_STRUCTURE_TYPE_RENDERING_INFO};
	ri.renderArea = {{0, 0}, extent};
	ri.layerCount = 1;
	ri.colorAttachmentCount = color ? 1u : 0u;
	ri.pColorAttachments = color;
	ri.pDepthAttachment = &depthAtt;
	beginR()(cmd, &ri);

	const VkViewport viewport{0.f, static_cast<float>(extent.height), static_cast<float>(extent.width),
							  -static_cast<float>(extent.height), 0.f, 1.f};
	const VkRect2D scissor{{0, 0}, extent};
	vkCmdSetViewport(cmd, 0, 1, &viewport);
	vkCmdSetScissor(cmd, 0, 1, &scissor);
	const VkDescriptorSet sets[2] = {set0, set1};
	vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, layout, 0, 2, sets, 0, nullptr);
}

void OpaquePass::recordDepth(VkCommandBuffer cmd, VkExtent2D extent, VkDescriptorSet set0, VkDescriptorSet set1,
							 VkPipelineLayout layout, AllocatedImage &depth, const std::vector<Chunk *> &chunks,
							 const FrameUBO &frame, uint32_t frameIndex, const MeshArenas &arenas,
							 VoxelDrawData *drawDataOut, AllocatedBuffer &drawDataBuffer, VkGpuProfiler *gpu,
							 MobRenderer *mobs, ItemEntityRenderer *items, float detailMaxDistSq,
							 bool solidOpaqueFastPath)
{
	collectDraws(chunks, frame, frameIndex, drawDataOut, drawDataBuffer, detailMaxDistSq, solidOpaqueFastPath);

	if (gpu) gpu->beginPass(cmd, GpuPass::DepthPrepass);
	vkbar::cmdTransitionDepth(cmd, depth.image, VK_IMAGE_LAYOUT_UNDEFINED,
							  VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL, 0,
							  VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
							  VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT);
	const bool testOcclusion = m_testOcclusion && !m_occlusion.candidates().empty();
	const uint32_t tested = m_streams[TestedSolid].first;
	const auto testedCount =
		static_cast<uint32_t>(m_streams[TestedSolid].draws.size() + m_streams[TestedCutout].draws.size());
	if (testOcclusion)
		m_occlusion.upload(cmd, m_indirect[frameIndex].buf.buffer, tested, testedCount);
	const auto drawTerrain = [&](Stream solid, Stream cutout) {
		uint64_t lastBoundKey = kNoPagePairKey;
		vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_solidDepthPipeline);
		drawStream(cmd, solid, arenas, false, lastBoundKey);
		vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_cutoutDepthPipeline);
		drawStream(cmd, cutout, arenas, false, lastBoundKey);
	};
	beginScene(cmd, extent, set0, set1, layout, nullptr, depth, true);
	drawTerrain(RecentSolid, RecentCutout);
	if (mobs) mobs->recordDepth(cmd, frameIndex, set0);
	if (items) items->recordDepth(cmd, frameIndex, set0, set1);
	if (testOcclusion)
		m_occlusion.drawBoxes(cmd, set0);
	endR()(cmd);
	if (testOcclusion)
		m_occlusion.finish(cmd);
	if (testedCount != 0)
	{
		vkbar::cmdTransitionDepth(cmd, depth.image, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
								  VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
								  VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
								  VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
								  VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT,
								  VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT);
		beginScene(cmd, extent, set0, set1, layout, nullptr, depth, false);
		drawTerrain(TestedSolid, TestedCutout);
		endR()(cmd);
	}
	if (gpu) gpu->endPass(cmd, GpuPass::DepthPrepass);
}

void OpaquePass::record(VkCommandBuffer cmd, VkExtent2D extent, VkDescriptorSet set0, VkDescriptorSet set1,
						VkPipelineLayout layout, AllocatedImage &hdr, AllocatedImage &depth,
						const std::vector<Chunk *> &chunks, OverlayRenderer &overlays,
						const VkClearColorValue &clearColor, uint32_t frameIndex, const MeshArenas &arenas,
						VkGpuProfiler *gpu, MobRenderer *mobs, ItemEntityRenderer *items)
{
	if (gpu) gpu->beginPass(cmd, GpuPass::Opaque);
	vkbar::cmdTransitionColor(cmd, hdr.image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
							  0, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
							  VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT);
	VkRenderingAttachmentInfo colorAtt{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
	colorAtt.imageView = hdr.view;
	colorAtt.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
	colorAtt.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
	colorAtt.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
	colorAtt.clearValue.color = clearColor;
	colorAtt.clearValue.color.float32[3] = 0.f;

	beginScene(cmd, extent, set0, set1, layout, &colorAtt, depth, false);
	vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_pipeline);
	uint64_t lastBoundKey = kNoPagePairKey;
	for (const Stream stream : {RecentSolid, TestedSolid, RecentCutout, TestedCutout})
		drawStream(cmd, stream, arenas, true, lastBoundKey);
	if (gpu) gpu->endPass(cmd, GpuPass::Opaque);
	if (gpu) gpu->beginPass(cmd, GpuPass::Mobs);
	if (mobs) mobs->record(cmd, frameIndex, set0);
	if (items) items->record(cmd, frameIndex, set0, set1);
	if (gpu) gpu->endPass(cmd, GpuPass::Mobs);
	if (gpu) gpu->beginPass(cmd, GpuPass::Overlays);
	overlays.record(cmd, set0, chunks);
	if (gpu) gpu->endPass(cmd, GpuPass::Overlays);
	endR()(cmd);
}
