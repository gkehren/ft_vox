#include "Renderer/SectionOcclusion.hpp"

#include "Vulkan/GraphicsPipelineBuilder.hpp"
#include "Vulkan/VkContext.hpp"
#include "Vulkan/VkShader.hpp"
#include "utils.hpp"

#include <cstring>
#include <stdexcept>

namespace
{
void bufferBarrier(VkCommandBuffer cmd, VkPipelineStageFlags srcStage, VkAccessFlags srcAccess,
				   VkPipelineStageFlags dstStage, VkAccessFlags dstAccess)
{
	VkMemoryBarrier barrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
	barrier.srcAccessMask = srcAccess;
	barrier.dstAccessMask = dstAccess;
	vkCmdPipelineBarrier(cmd, srcStage, dstStage, 0, 1, &barrier, 0, nullptr, 0, nullptr);
}
} // namespace

bool SectionOcclusion::init(VkContext &context, uint32_t commandCapacity)
{
	// The box fragment shader writes its results.
	if (!context.fragmentStoresAndAtomics())
		return false;
	m_context = &context;
	VkDevice device = context.getDevice();

	std::array<VkDescriptorSetLayoutBinding, 3> bindings{};
	for (uint32_t i = 0; i < bindings.size(); ++i)
		bindings[i] = {i, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
	bindings[0].stageFlags |= VK_SHADER_STAGE_VERTEX_BIT;
	VkDescriptorSetLayoutCreateInfo layout{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
	layout.bindingCount = static_cast<uint32_t>(bindings.size());
	layout.pBindings = bindings.data();
	if (vkCreateDescriptorSetLayout(device, &layout, nullptr, &m_setLayout) != VK_SUCCESS)
		throw std::runtime_error("occlusion set layout failed");

	const auto slots = static_cast<uint32_t>(m_slots.size());
	const VkDescriptorPoolSize size{VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, slots * static_cast<uint32_t>(bindings.size())};
	VkDescriptorPoolCreateInfo pool{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
	pool.maxSets = slots;
	pool.poolSizeCount = 1;
	pool.pPoolSizes = &size;
	if (vkCreateDescriptorPool(device, &pool, nullptr, &m_pool) != VK_SUCCESS)
		throw std::runtime_error("occlusion descriptor pool failed");

	VmaAllocator allocator = context.getAllocator();
	const VkDeviceSize flagBytes = kMaxCandidates * sizeof(uint32_t);
	for (Slot &slot : m_slots)
	{
		slot.boxes = createBuffer(allocator, kMaxCandidates * sizeof(Candidate), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
								  VMA_MEMORY_USAGE_AUTO,
								  VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT |
									  VMA_ALLOCATION_CREATE_MAPPED_BIT);
		slot.commands = createBuffer(allocator, VkDeviceSize(commandCapacity) * sizeof(VkDrawIndexedIndirectCommand),
									 VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT |
										 VK_BUFFER_USAGE_TRANSFER_DST_BIT,
									 VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE);
		slot.visible = createBuffer(allocator, flagBytes,
									VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT |
										VK_BUFFER_USAGE_TRANSFER_DST_BIT,
									VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE);
		slot.readback = createBuffer(allocator, flagBytes, VK_BUFFER_USAGE_TRANSFER_DST_BIT, VMA_MEMORY_USAGE_AUTO,
									 VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT);
		slot.boxesMapped = slot.boxes.info.pMappedData;
		slot.results = static_cast<const uint32_t *>(slot.readback.info.pMappedData);
		if (!slot.boxesMapped || !slot.results)
			throw std::runtime_error("occlusion buffers are not mapped");

		VkDescriptorSetAllocateInfo alloc{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
		alloc.descriptorPool = m_pool;
		alloc.descriptorSetCount = 1;
		alloc.pSetLayouts = &m_setLayout;
		if (vkAllocateDescriptorSets(device, &alloc, &slot.set) != VK_SUCCESS)
			throw std::runtime_error("occlusion descriptor set failed");
		const std::array<VkDescriptorBufferInfo, 3> infos{{{slot.boxes.buffer, 0, VK_WHOLE_SIZE},
														   {slot.commands.buffer, 0, VK_WHOLE_SIZE},
														   {slot.visible.buffer, 0, VK_WHOLE_SIZE}}};
		std::array<VkWriteDescriptorSet, 3> writes{};
		for (uint32_t i = 0; i < writes.size(); ++i)
		{
			writes[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
			writes[i].dstSet = slot.set;
			writes[i].dstBinding = i;
			writes[i].descriptorCount = 1;
			writes[i].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
			writes[i].pBufferInfo = &infos[i];
		}
		vkUpdateDescriptorSets(device, static_cast<uint32_t>(writes.size()), writes.data(), 0, nullptr);
	}
	return true;
}

void SectionOcclusion::createPipeline(VkDescriptorSetLayout frameSet, VkFormat depthFormat)
{
	destroyPipeline();
	VkDevice device = m_context->getDevice();
	const std::array<VkDescriptorSetLayout, 2> layouts{frameSet, m_setLayout};
	VkPipelineLayoutCreateInfo info{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
	info.setLayoutCount = static_cast<uint32_t>(layouts.size());
	info.pSetLayouts = layouts.data();
	if (vkCreatePipelineLayout(device, &info, nullptr, &m_layout) != VK_SUCCESS)
		throw std::runtime_error("occlusion pipeline layout failed");

	ScopedShaderModule vert = loadScopedShaderModule(device, resolveSpvPath("occlusion_box.vert.spv"));
	ScopedShaderModule frag = loadScopedShaderModule(device, resolveSpvPath("occlusion_box.frag.spv"));
	const VkPipelineShaderStageCreateInfo stages[2] = {
		{VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_VERTEX_BIT, vert, "main", nullptr},
		{VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_FRAGMENT_BIT, frag, "main", nullptr},
	};
	const VkPipelineVertexInputStateCreateInfo noVertices{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
	VkPipelineRasterizationStateCreateInfo raster{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
	raster.polygonMode = VK_POLYGON_MODE_FILL;
	raster.cullMode = VK_CULL_MODE_NONE; // the shader emits the near faces only
	raster.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
	raster.lineWidth = 1.f;
	VkPipelineDepthStencilStateCreateInfo depth{VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
	depth.depthTestEnable = VK_TRUE;
	depth.depthWriteEnable = VK_FALSE;
	depth.depthCompareOp = VK_COMPARE_OP_LESS_OR_EQUAL;
	m_pipeline = GraphicsPipelineBuilder()
					 .setLayout(m_layout)
					 .setShaderStages(stages, 2)
					 .setVertexInput(&noVertices)
					 .setRaster(raster)
					 .setDepth(depth)
					 .setNoColorAttachments()
					 .setRenderingFormats(nullptr, 0, depthFormat)
					 .build(device);
}

void SectionOcclusion::destroyPipeline()
{
	if (!m_context)
		return;
	if (m_pipeline != VK_NULL_HANDLE)
		vkDestroyPipeline(m_context->getDevice(), m_pipeline, nullptr);
	if (m_layout != VK_NULL_HANDLE)
		vkDestroyPipelineLayout(m_context->getDevice(), m_layout, nullptr);
	m_pipeline = VK_NULL_HANDLE;
	m_layout = VK_NULL_HANDLE;
}

void SectionOcclusion::shutdown()
{
	if (!m_context)
		return;
	destroyPipeline();
	for (Slot &slot : m_slots)
	{
		for (AllocatedBuffer *buffer : {&slot.boxes, &slot.commands, &slot.visible, &slot.readback})
			if (buffer->buffer != VK_NULL_HANDLE)
				destroyBuffer(m_context->getAllocator(), *buffer);
		slot = {};
	}
	if (m_pool != VK_NULL_HANDLE)
		vkDestroyDescriptorPool(m_context->getDevice(), m_pool, nullptr);
	if (m_setLayout != VK_NULL_HANDLE)
		vkDestroyDescriptorSetLayout(m_context->getDevice(), m_setLayout, nullptr);
	m_pool = VK_NULL_HANDLE;
	m_setLayout = VK_NULL_HANDLE;
	m_columns.clear();
	m_context = nullptr;
}

void SectionOcclusion::beginFrame(uint32_t slotIndex)
{
	m_slot = slotIndex;
	++m_frame;
	Slot &slot = m_slots[m_slot];
	if (!slot.tested.empty())
	{
		// The slot's fence has been waited on before it is recorded again.
		vmaInvalidateAllocation(m_context->getAllocator(), slot.readback.allocation, 0,
								slot.tested.size() * sizeof(uint32_t));
		m_lastHidden = 0;
		for (size_t i = 0; i < slot.tested.size(); ++i)
		{
			const Tested &tested = slot.tested[i];
			const bool visible = slot.results[i] != 0;
			tested.column->recent = static_cast<uint16_t>(visible ? tested.column->recent | tested.mask
																  : tested.column->recent & ~tested.mask);
			m_lastHidden += !visible;
		}
		slot.tested.clear();
	}
	// Forget the columns left behind. Pending results only point to recent ones.
	if (m_frame % 1024 == 0)
		std::erase_if(m_columns, [&](const auto &entry) { return m_frame - entry.second.frame > 512; });
	m_candidates.clear();
}

SectionOcclusion::Column &SectionOcclusion::column(const glm::ivec3 &origin)
{
	Column &column = m_columns[key(origin)];
	column.frame = m_frame;
	return column;
}

void SectionOcclusion::upload(VkCommandBuffer cmd, VkBuffer commands, uint32_t first, uint32_t count)
{
	Slot &slot = m_slots[m_slot];
	std::memcpy(slot.boxesMapped, m_candidates.data(), m_candidates.size() * sizeof(Candidate));
	vmaFlushAllocation(m_context->getAllocator(), slot.boxes.allocation, 0, m_candidates.size() * sizeof(Candidate));

	vkCmdFillBuffer(cmd, slot.visible.buffer, 0, m_candidates.size() * sizeof(uint32_t), 0);
	if (count != 0)
	{
		const VkDeviceSize offset = VkDeviceSize(first) * sizeof(VkDrawIndexedIndirectCommand);
		const VkBufferCopy copy{offset, offset, VkDeviceSize(count) * sizeof(VkDrawIndexedIndirectCommand)};
		vkCmdCopyBuffer(cmd, commands, slot.commands.buffer, 1, &copy);
	}
	bufferBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT,
				  VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT);
}

void SectionOcclusion::drawBoxes(VkCommandBuffer cmd, VkDescriptorSet set0) const
{
	const VkDescriptorSet sets[2] = {set0, m_slots[m_slot].set};
	vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_pipeline);
	vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_layout, 0, 2, sets, 0, nullptr);
	vkCmdDraw(cmd, 18, static_cast<uint32_t>(m_candidates.size()), 0, 0);
}

void SectionOcclusion::finish(VkCommandBuffer cmd)
{
	const Slot &slot = m_slots[m_slot];
	bufferBarrier(cmd, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT,
				  VK_PIPELINE_STAGE_DRAW_INDIRECT_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT,
				  VK_ACCESS_INDIRECT_COMMAND_READ_BIT | VK_ACCESS_TRANSFER_READ_BIT);
	const VkBufferCopy copy{0, 0, m_candidates.size() * sizeof(uint32_t)};
	vkCmdCopyBuffer(cmd, slot.visible.buffer, slot.readback.buffer, 1, &copy);
	bufferBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_HOST_BIT,
				  VK_ACCESS_HOST_READ_BIT);
}
