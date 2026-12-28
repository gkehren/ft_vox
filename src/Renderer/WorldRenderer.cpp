#include "Renderer/WorldRenderer.hpp"
#include "Renderer/GameUiRenderer.hpp"
#include "Renderer/MaterialTable.hpp"
#include "Renderer/ScreenSpace.hpp"
#include "Engine/Profiler.hpp"
#include "Vulkan/ImageBarrier.hpp"
#include "Vulkan/VkUpload.hpp"
#include "utils.hpp"

#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <iostream>
#include <optional>
#include <stdexcept>

namespace
{
ResourcePacks openResourcePacks(const std::string &customRoot)
{
	return {trimTrailingSlashes(customRoot), resourceRootPath() + "default-resource-pack.zip"};
}

VkPipelineVertexInputStateCreateInfo makeVertexInput(VkVertexInputBindingDescription &binding,
													 std::array<VkVertexInputAttributeDescription, 4> &attrs)
{
	binding.binding = 0;
	binding.stride = sizeof(Vertex);
	binding.inputRate = VK_VERTEX_INPUT_RATE_VERTEX;
	attrs[0] = {0, 0, VK_FORMAT_R32_UINT, offsetof(Vertex, packedPos)};
	attrs[1] = {1, 0, VK_FORMAT_R32_UINT, offsetof(Vertex, packedData)};
	attrs[2] = {2, 0, VK_FORMAT_R16G16_UINT, offsetof(Vertex, texCoordU)};
	attrs[3] = {3, 0, VK_FORMAT_R32_UINT, offsetof(Vertex, packedBiomeColor)};
	VkPipelineVertexInputStateCreateInfo vi{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
	vi.vertexBindingDescriptionCount = 1;
	vi.pVertexBindingDescriptions = &binding;
	vi.vertexAttributeDescriptionCount = static_cast<uint32_t>(attrs.size());
	vi.pVertexAttributeDescriptions = attrs.data();
	return vi;
}

auto beginR() { return vkCmdBeginRendering ? vkCmdBeginRendering : vkCmdBeginRenderingKHR; }
auto endR() { return vkCmdEndRendering ? vkCmdEndRendering : vkCmdEndRenderingKHR; }

void recordDevUi(VkCommandBuffer cmd, VkImage image, VkImageView view, VkExtent2D extent,
				 const std::function<void(VkCommandBuffer)> &draw, VkGpuProfiler *gpu)
{
	if (!draw)
		return;
	PROFILE_SCOPE("DevUIDraw");
	if (gpu) gpu->beginPass(cmd, GpuPass::ImGui);
	vkbar::cmdTransitionColor(cmd, image, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
		VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
		VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
		VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT);
	VkRenderingAttachmentInfo color{};
	color.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
	color.imageView = view;
	color.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
	color.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
	color.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
	VkRenderingInfo rendering{};
	rendering.sType = VK_STRUCTURE_TYPE_RENDERING_INFO;
	rendering.renderArea = {{0, 0}, extent};
	rendering.layerCount = 1;
	rendering.colorAttachmentCount = 1;
	rendering.pColorAttachments = &color;
	beginR()(cmd, &rendering);
	const VkViewport viewport{0.f, 0.f, static_cast<float>(extent.width), static_cast<float>(extent.height), 0.f, 1.f};
	const VkRect2D full{{0, 0}, extent};
	vkCmdSetViewport(cmd, 0, 1, &viewport);
	vkCmdSetScissor(cmd, 0, 1, &full);
	draw(cmd);
	endR()(cmd);
	if (gpu) gpu->endPass(cmd, GpuPass::ImGui);
}
} // namespace

WorldRenderer::~WorldRenderer() { shutdown(); }

void WorldRenderer::shutdown()
{
	if (!m_context)
		return;
	m_context->waitIdle();
	m_arenas.shutdown();
	m_builtSceneKey.reset();
	m_shadowGridOrigins.fill(std::nullopt);
	destroyPipelines();
	destroyFrameUbos();
	m_sky.shutdown();
	m_water.shutdown();
	m_opaque.shutdown();
	m_mobs.shutdown();
	m_items.shutdown();
	m_shadow.shutdown();
	m_overlays.shutdown();
	m_post.shutdown();

	if (m_materialUbo.buffer != VK_NULL_HANDLE)
		destroyBuffer(m_context->getAllocator(), m_materialUbo);
	m_materialMapped = nullptr;

	auto destroyLayout = [&](VkPipelineLayout &l) {
		if (l != VK_NULL_HANDLE)
			vkDestroyPipelineLayout(m_context->getDevice(), l, nullptr);
		l = VK_NULL_HANDLE;
	};
	destroyLayout(m_pipelineLayout);
	destroyLayout(m_shadowPipelineLayout);
	destroyLayout(m_waterPipelineLayout);

	if (m_descriptorPool != VK_NULL_HANDLE)
		vkDestroyDescriptorPool(m_context->getDevice(), m_descriptorPool, nullptr);
	auto destroySetLayout = [&](VkDescriptorSetLayout &l) {
		if (l != VK_NULL_HANDLE)
			vkDestroyDescriptorSetLayout(m_context->getDevice(), l, nullptr);
		l = VK_NULL_HANDLE;
	};
	destroySetLayout(m_setLayout0);
	destroySetLayout(m_setLayout1);
	destroySetLayout(m_setLayout2);
	m_descriptorPool = VK_NULL_HANDLE;
	m_set1 = m_set2Water = VK_NULL_HANDLE;
	m_textures.shutdown();
	m_context = nullptr;
	m_imm = nullptr;
}

void WorldRenderer::createDescriptors()
{
	// set0: FrameUBO + MaterialTable + DrawDataTable + screen-space AO
	std::array<VkDescriptorSetLayoutBinding, 4> set0{};
	set0[0] = {0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1,
			   VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
	set0[1] = {1, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1,
			   VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
	set0[2] = {2, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1,
			   VK_SHADER_STAGE_VERTEX_BIT, nullptr};
	set0[3] = {3, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
	VkDescriptorSetLayoutCreateInfo layout0{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
	layout0.bindingCount = static_cast<uint32_t>(set0.size());
	layout0.pBindings = set0.data();
	if (vkCreateDescriptorSetLayout(m_context->getDevice(), &layout0, nullptr, &m_setLayout0) != VK_SUCCESS)
		throw std::runtime_error("Failed to create set layout 0");

	std::array<VkDescriptorSetLayoutBinding, 3> set1{};
	set1[0] = {0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
	set1[1] = {1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
	set1[2] = {2, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
	VkDescriptorSetLayoutCreateInfo layout1{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
	layout1.bindingCount = static_cast<uint32_t>(set1.size());
	layout1.pBindings = set1.data();
	if (vkCreateDescriptorSetLayout(m_context->getDevice(), &layout1, nullptr, &m_setLayout1) != VK_SUCCESS)
		throw std::runtime_error("Failed to create set layout 1");
	const std::array<VkDescriptorSetLayoutBinding, 2> waterHistory{{
		{0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
		{1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
	}};
	VkDescriptorSetLayoutCreateInfo layout2{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
	layout2.bindingCount = static_cast<uint32_t>(waterHistory.size());
	layout2.pBindings = waterHistory.data();
	if (vkCreateDescriptorSetLayout(m_context->getDevice(), &layout2, nullptr, &m_setLayout2) != VK_SUCCESS)
		throw std::runtime_error("Failed to create set layout 2");

	std::array<VkDescriptorPoolSize, 3> poolSizes{};
	poolSizes[0] = {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, kMaxFramesInFlight * 2 + 2};
	poolSizes[1] = {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, kMaxFramesInFlight + 8};
	poolSizes[2] = {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, kMaxFramesInFlight + 2};
	VkDescriptorPoolCreateInfo poolInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
	poolInfo.poolSizeCount = static_cast<uint32_t>(poolSizes.size());
	poolInfo.pPoolSizes = poolSizes.data();
	poolInfo.maxSets = kMaxFramesInFlight + 4;
	if (vkCreateDescriptorPool(m_context->getDevice(), &poolInfo, nullptr, &m_descriptorPool) != VK_SUCCESS)
		throw std::runtime_error("Failed to create descriptor pool");

	VkDescriptorSetAllocateInfo alloc{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
	alloc.descriptorPool = m_descriptorPool;
	alloc.descriptorSetCount = 1;
	alloc.pSetLayouts = &m_setLayout1;
	if (vkAllocateDescriptorSets(m_context->getDevice(), &alloc, &m_set1) != VK_SUCCESS)
		throw std::runtime_error("Failed to allocate set1");
	alloc.pSetLayouts = &m_setLayout2;
	if (vkAllocateDescriptorSets(m_context->getDevice(), &alloc, &m_set2Water) != VK_SUCCESS)
		throw std::runtime_error("Failed to allocate set2");
}

void WorldRenderer::createPipelineLayouts()
{
	{
		std::array<VkDescriptorSetLayout, 2> layouts = {m_setLayout0, m_setLayout1};
		VkPipelineLayoutCreateInfo li{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
		li.setLayoutCount = 2;
		li.pSetLayouts = layouts.data();
		if (vkCreatePipelineLayout(m_context->getDevice(), &li, nullptr, &m_pipelineLayout) != VK_SUCCESS)
			throw std::runtime_error("pipeline layout failed");
	}
	{
		VkPushConstantRange pcr{VK_SHADER_STAGE_VERTEX_BIT, 0, 80};
		VkPipelineLayoutCreateInfo li{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
		// The shadow pipeline reads the MaterialTable (set 0) and the block
		// texture array (set 1) for alpha-cut shadows (PR #119).
		const std::array<VkDescriptorSetLayout, 2> layouts = {m_setLayout0, m_setLayout1};
		li.setLayoutCount = static_cast<uint32_t>(layouts.size());
		li.pSetLayouts = layouts.data();
		li.pushConstantRangeCount = 1;
		li.pPushConstantRanges = &pcr;
		if (vkCreatePipelineLayout(m_context->getDevice(), &li, nullptr, &m_shadowPipelineLayout) != VK_SUCCESS)
			throw std::runtime_error("shadow layout failed");
	}
	{
		std::array<VkDescriptorSetLayout, 3> layouts = {m_setLayout0, m_setLayout1, m_setLayout2};
		VkPushConstantRange pcr{VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(float) * 4};
		VkPipelineLayoutCreateInfo li{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
		li.setLayoutCount = 3;
		li.pSetLayouts = layouts.data();
		li.pushConstantRangeCount = 1;
		li.pPushConstantRanges = &pcr;
		if (vkCreatePipelineLayout(m_context->getDevice(), &li, nullptr, &m_waterPipelineLayout) != VK_SUCCESS)
			throw std::runtime_error("water layout failed");
	}
}

void WorldRenderer::createFrameUbos()
{
	for (uint32_t i = 0; i < kMaxFramesInFlight; ++i)
	{
		auto &f = m_frameUbos[i];
		f.ubo = createBuffer(m_context->getAllocator(), sizeof(FrameUBO), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,
							 VMA_MEMORY_USAGE_CPU_TO_GPU,
							 VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT |
								 VMA_ALLOCATION_CREATE_MAPPED_BIT);
		f.uboMapped = f.ubo.info.pMappedData;
		if (!f.uboMapped)
			f.uboMapped = mapBuffer(m_context->getAllocator(), f.ubo);

		f.drawDataBuffer = createBuffer(m_context->getAllocator(),
		                                kMaxDrawDataEntries * sizeof(VoxelDrawData),
		                                VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
		                                VMA_MEMORY_USAGE_CPU_TO_GPU,
		                                VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT |
		                                    VMA_ALLOCATION_CREATE_MAPPED_BIT);
		f.drawDataMapped = f.drawDataBuffer.info.pMappedData;
		if (!f.drawDataMapped)
			f.drawDataMapped = mapBuffer(m_context->getAllocator(), f.drawDataBuffer);

		VkDescriptorSetAllocateInfo alloc{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
		alloc.descriptorPool = m_descriptorPool;
		alloc.descriptorSetCount = 1;
		alloc.pSetLayouts = &m_setLayout0;
		if (vkAllocateDescriptorSets(m_context->getDevice(), &alloc, &f.descriptorSet0) != VK_SUCCESS)
			throw std::runtime_error("Failed to allocate frame set0");

		VkDescriptorBufferInfo frameBi{f.ubo.buffer, 0, sizeof(FrameUBO)};
		VkDescriptorBufferInfo matBi{m_materialUbo.buffer, 0, sizeof(materials::MaterialTableUBO)};
		VkDescriptorBufferInfo drawDataBi{f.drawDataBuffer.buffer, 0, kMaxDrawDataEntries * sizeof(VoxelDrawData)};
		VkWriteDescriptorSet writes[3]{};
		writes[0].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
		writes[0].dstSet = f.descriptorSet0;
		writes[0].dstBinding = 0;
		writes[0].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
		writes[0].descriptorCount = 1;
		writes[0].pBufferInfo = &frameBi;
		writes[1] = writes[0];
		writes[1].dstBinding = 1;
		writes[1].pBufferInfo = &matBi;
		writes[2] = writes[0];
		writes[2].dstBinding = 2;
		writes[2].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
		writes[2].pBufferInfo = &drawDataBi;
		vkUpdateDescriptorSets(m_context->getDevice(), 3, writes, 0, nullptr);
	}
}

void WorldRenderer::destroyFrameUbos()
{
	if (!m_context)
		return;
	for (auto &f : m_frameUbos)
	{
		if (f.ubo.buffer != VK_NULL_HANDLE)
			destroyBuffer(m_context->getAllocator(), f.ubo);
		if (f.drawDataBuffer.buffer != VK_NULL_HANDLE)
			destroyBuffer(m_context->getAllocator(), f.drawDataBuffer);
		f = {};
	}
}

void WorldRenderer::writeAmbientOcclusionDescriptors()
{
	const VkDescriptorImageInfo info{m_post.nearestSampler(), m_post.ambientOcclusion().view,
									 VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
	for (const auto &frame : m_frameUbos)
	{
		VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
		write.dstSet = frame.descriptorSet0;
		write.dstBinding = 3;
		write.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
		write.descriptorCount = 1;
		write.pImageInfo = &info;
		vkUpdateDescriptorSets(m_context->getDevice(), 1, &write, 0, nullptr);
	}
}

void WorldRenderer::writeSet1Descriptors()
{
	VkDescriptorImageInfo texInfo{};
	texInfo.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
	texInfo.imageView = m_textures.getImageView();
	texInfo.sampler = m_textures.getSampler();
	VkDescriptorImageInfo shadowInfo{};
	shadowInfo.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
	shadowInfo.imageView = m_shadow.arrayView();
	shadowInfo.sampler = m_shadow.sampler();
	const VkDescriptorBufferInfo reliefInfo{m_textures.surfaceBuffer(), 0, VK_WHOLE_SIZE};
	VkWriteDescriptorSet writes[3]{};
	writes[0].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
	writes[0].dstSet = m_set1;
	writes[0].dstBinding = 0;
	writes[0].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
	writes[0].descriptorCount = 1;
	writes[0].pImageInfo = &texInfo;
	writes[1] = writes[0];
	writes[1].dstBinding = 1;
	writes[1].pImageInfo = &shadowInfo;
	writes[2] = writes[0];
	writes[2].dstBinding = 2;
	writes[2].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
	writes[2].pImageInfo = nullptr;
	writes[2].pBufferInfo = &reliefInfo;
	vkUpdateDescriptorSets(m_context->getDevice(), 3, writes, 0, nullptr);
}

void WorldRenderer::writeMaterialDescriptors()
{
	const auto table = materials::buildGpuTable();
	if (m_materialMapped)
	{
		std::memcpy(m_materialMapped, &table, sizeof(table));
		// Explicit flush (review M16, the FrameUBO pattern): correct on
		// non-coherent memory too, not only the usual HOST_COHERENT pick.
		vmaFlushAllocation(m_context->getAllocator(), m_materialUbo.allocation, 0,
						   sizeof(materials::MaterialTableUBO));
	}
}

void WorldRenderer::createPipelines()
{
	VkVertexInputBindingDescription binding{};
	std::array<VkVertexInputAttributeDescription, 4> attrs{};
	const auto opaqueInput = makeVertexInput(binding, attrs);
	auto shadowInput = opaqueInput;
	shadowInput.vertexAttributeDescriptionCount = 3; // position, data and UV
	auto waterInput = opaqueInput;
	waterInput.vertexAttributeDescriptionCount = 2; // position and data
	const VkFormat colorFmt = m_post.hdrFormat();
	const VkFormat depthFmt = m_post.depthFormat();
	m_opaque.createPipeline(m_pipelineLayout, m_setLayout0, opaqueInput, colorFmt, depthFmt);
	m_shadow.createPipeline(m_shadowPipelineLayout, shadowInput);
	m_water.createPipeline(m_waterPipelineLayout, waterInput, colorFmt, depthFmt);
}

void WorldRenderer::destroyPipelines()
{
	m_water.destroyPipeline();
	m_opaque.destroyPipeline();
	m_shadow.destroyPipeline();
}

TextureAtlasLoadReport WorldRenderer::reloadResourcePack(const std::string &resourcePackRoot)
{
	if (!m_context || !m_imm)
		throw std::runtime_error("WorldRenderer::reloadResourcePack before init");
	// Failure-atomic: TextureManager keeps the previous atlas if rebuild throws.
	TextureManager replacement;
	ResourcePacks packs = openResourcePacks(resourcePackRoot);
    const TextureAtlasLoadReport report = replacement.initialize(*m_context, *m_imm, packs);
    auto mobTextures = m_mobs.prepareTextures(*m_imm, packs);
    // ImmediateCommands submits to the same graphics queue as scene frames.
    // Its upload fence covers prior submissions on that queue. Reload runs on
    // the render owner between frame submissions, so descriptor sets and old
    // atlas resources are safe to replace at this point.
    m_textures.swap(replacement);
    m_mobs.commitTextures(std::move(mobTextures));
	writeSet1Descriptors();
	return report;
}

VkExtent2D WorldRenderer::scaledSceneExtent(VkExtent2D output, float scale)
{
	const float clamped = std::clamp(scale, 0.5f, 1.0f);
	if (clamped >= 0.999f || output.width == 0 || output.height == 0)
		return output;
	const uint32_t w = std::max(1u, static_cast<uint32_t>(std::lround(static_cast<double>(output.width) * clamped)));
	const uint32_t h = std::max(1u, static_cast<uint32_t>(std::lround(static_cast<double>(output.height) * clamped)));
	return {w, h};
}

void WorldRenderer::applyRenderScale(float scale)
{
	if (!m_context)
		return;
	const float clamped = std::clamp(scale, 0.5f, 1.0f);
	m_appliedRenderScale = clamped;
	if (m_outputExtent.width == 0 || m_outputExtent.height == 0)
		return;
	const VkExtent2D sceneExt = scaledSceneExtent(m_outputExtent, m_appliedRenderScale);
	if (sceneExt.width == m_post.width() && sceneExt.height == m_post.height())
		return;
	m_context->waitIdle();
	m_post.resize(sceneExt.width, sceneExt.height, m_post.swapchainFormat(), m_post.swapchainColorSpace());
	writeAmbientOcclusionDescriptors();
	m_water.resize(sceneExt.width, sceneExt.height, m_post.depthFormat());
	m_water.writeSceneDescriptors(m_set2Water, m_water.sceneSampler());
}

void WorldRenderer::applyShadowMapSize(uint32_t size)
{
	if (!m_context || size == 0 || size == m_shadow.mapSize())
		return;
	// Deferred recreation trigger (issue #137): modeled on the resource-pack
	// reload — device idle, rebuild shadow resources, rewrite every receiver
	// descriptor that captured the old image view (WorldRenderer set1 + the
	// six MobRenderer per-model sets). Rare: user/preset action only.
	m_context->waitIdle();
	m_shadow.resizeShadowMap(size);
	writeSet1Descriptors();
	// resizeShadowMap recreated the SAMPLER too — mobs must rebind the new
	// handle, not their stale copy.
	m_mobs.refreshShadowBinding(m_shadow.arrayView(), m_shadow.sampler());
}

void WorldRenderer::init(VkContext &context, VkSwapchain &swapchain, ImmediateCommands &imm,
						 GpuResourceRetire &retire, const std::string &resourcePackRoot)
{
	try
	{
		initResources(context, swapchain, imm, retire, resourcePackRoot);
	}
	catch (...)
	{
		// Callers may destroy the context before this object (issue #579).
		shutdown();
		throw;
	}
}

void WorldRenderer::initResources(VkContext &context, VkSwapchain &swapchain, ImmediateCommands &imm,
								  GpuResourceRetire &retire, const std::string &resourcePackRoot)
{
	m_context = &context;
	m_imm = &imm;
	m_arenas.init(context.getAllocator(), retire, sizeof(Vertex), kMaxFramesInFlight);
	m_lightDir = glm::normalize(glm::vec3(0.4f, 1.0f, 0.2f));

	// Opened once for the block atlas and the mob textures, closed after the latter.
	std::optional<ResourcePacks> packs(openResourcePacks(resourcePackRoot));
	m_textures.initialize(context, imm, *packs);
	m_shadow.init(context);
	m_opaque.init(context);
	createDescriptors();

	m_materialUbo = createBuffer(m_context->getAllocator(), sizeof(materials::MaterialTableUBO),
								 VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT, VMA_MEMORY_USAGE_CPU_TO_GPU,
								 VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT |
									 VMA_ALLOCATION_CREATE_MAPPED_BIT);
	m_materialMapped = m_materialUbo.info.pMappedData;
	if (!m_materialMapped)
		m_materialMapped = mapBuffer(m_context->getAllocator(), m_materialUbo);
	writeMaterialDescriptors();

	const auto extent = swapchain.getExtent();
	m_outputExtent = extent;
	m_appliedRenderScale = std::clamp(m_postSettings.renderScale, 0.5f, 1.0f);
	const VkExtent2D sceneExt = scaledSceneExtent(extent, m_appliedRenderScale);
	m_water.init(context, imm, sceneExt.width, sceneExt.height, VK_FORMAT_D32_SFLOAT);
	m_post.init(context, imm, m_setLayout0, swapchain.getImageFormat(), swapchain.getColorSpace(),
				sceneExt.width, sceneExt.height, m_setLayout1, m_set1);
	createPipelineLayouts();
	m_sky.init(context, imm, m_setLayout0, m_post.cloudSetLayout(), m_post.hdrFormat(), m_post.depthFormat());
	m_overlays.init(context, imm, m_setLayout0, m_post.hdrFormat(), m_post.depthFormat());
	m_mobs.init(context, imm, m_setLayout0, m_shadow.arrayView(),
				m_shadow.sampler(), m_post.hdrFormat(), m_post.depthFormat(), *packs);
	packs.reset();
	m_mobStates.reserve(entities::kMaxMobCount);
	// Dropped items (issue #229): sample the SAME set-1 descriptors as the
	// terrain (block atlas + shadow array), so pack reloads / shadow resizes
	// rebind items automatically.
	m_items.init(context, imm, m_setLayout0, m_setLayout1,
				 m_post.hdrFormat(), m_post.depthFormat());
	m_itemStates.reserve(ItemEntityRenderer::kMaxItems);
	createPipelines();
	m_builtSceneKey = scenePipelineKey();
	++m_scenePipelineGeneration;
	createFrameUbos();
	writeAmbientOcclusionDescriptors();
	writeSet1Descriptors();
	m_water.writeSceneDescriptors(m_set2Water, m_water.sceneSampler());
	std::cout << "WorldRenderer ready (Shadow/Opaque/Water/Sky + post)\n";
}

void WorldRenderer::onSwapchainRecreate(VkSwapchain &swapchain)
{
	resizeOutput(swapchain.getExtent(), swapchain.getImageFormat(), swapchain.getColorSpace());
}

ScenePipelineKey WorldRenderer::scenePipelineKey() const
{
	return {m_post.hdrFormat(), m_post.depthFormat(), m_post.swapchainFormat(), m_post.swapchainColorSpace()};
}

void WorldRenderer::resizeOutput(VkExtent2D extent, VkFormat format, VkColorSpaceKHR colorSpace)
{
	m_context->waitIdle();
	m_outputExtent = extent;
	const VkExtent2D sceneExt = scaledSceneExtent(extent, m_appliedRenderScale);
	m_post.resize(sceneExt.width, sceneExt.height, format, colorSpace);
	writeAmbientOcclusionDescriptors();
	m_water.resize(sceneExt.width, sceneExt.height, m_post.depthFormat());
	m_water.writeSceneDescriptors(m_set2Water, m_water.sceneSampler());
	// Always refresh the images and water bindings above. Compare with the
	// last complete batch, not merely the previous (possibly failed) resize.
	const auto key = scenePipelineKey();
	if (m_builtSceneKey == key)
		return;
	m_builtSceneKey.reset();
	m_shadowGridOrigins.fill(std::nullopt);
	m_sky.recreatePipeline(m_post.hdrFormat(), m_post.depthFormat());
	destroyPipelines();
	createPipelines();
	m_overlays.recreatePipelines(m_post.hdrFormat(), m_post.depthFormat());
	// Mobs and items follow the same recreate contract (review M17): they
	// used to keep pipelines baked against the old HDR/depth formats —
	// harmless while the formats are constant, a trap the day they become
	// configurable.
	m_mobs.recreatePipelines(m_post.hdrFormat(), m_post.depthFormat());
	m_items.recreatePipelines(m_post.hdrFormat(), m_post.depthFormat());
	m_builtSceneKey = key;
	++m_scenePipelineGeneration;
}

void WorldRenderer::updateFrameUBO(uint32_t frameIndex, const Camera &camera, float aspectW, float aspectH,
									 float farPlane, float time, const ShaderParameters &params,
									 float shadowCascadeFar, bool underwater, float eyeSkylight, float seabedRange,
						const std::array<glm::vec4, 289> &waterGrid)
{
	m_post.setLegacyRays(m_postSettings.legacyRadialRays);
	m_time = time;
	const bool directionalShadows = camera.getMode() == CameraMode::PERSPECTIVE;

	const float dayTime = params.dayTime;
	const float sunAngle = dayTime * 6.2831853f - 1.5707963f;
	const glm::vec3 sunDir = glm::normalize(glm::vec3(std::cos(sunAngle), std::sin(sunAngle) * 0.85f + 0.15f, 0.35f));
	const glm::vec3 moonDir = -sunDir;
	m_lightDir = params.lightDirection;

	const auto qualityTier = m_postSettings.qualityPreset;
	const bool perfMode = qualityTier == GraphicsQualityPreset::Performance;
	const int activeCascades = perfMode ? 2 : kCascadeCount;
	const float cascadeFar = std::max(perfMode ? std::min(shadowCascadeFar, 96.f) : shadowCascadeFar, 64.f);
	const float aspect = (aspectH > 1e-5f) ? (aspectW / aspectH) : (16.f / 9.f);
	glm::vec4 splits{};
	std::array<float, kCascadeCount> halfExtents{};
	std::array<float, kCascadeCount> depthSpans{1.f, 1.f, 1.f};
	std::array<glm::ivec2, kCascadeCount> gridOffsets{};
	if (directionalShadows)
	{
		shadow::buildCascadeUBOFromFront(camera.renderEye(), camera.renderFront(), glm::vec3(0.f, 1.f, 0.f), m_lightDir,
									0.1f, cascadeFar, aspect, camera.getShadowFovYDegrees(), m_cascadeMatrices, splits,
									&halfExtents, m_shadow.mapSize(), &depthSpans, &gridOffsets, &m_shadowGridOrigins,
									activeCascades);
	}

	FrameUBO ubo{};
	std::copy(waterGrid.begin(), waterGrid.end(), ubo.waterGrid);
	ubo.view = camera.getViewMatrix();
	ubo.projection = camera.getProjectionMatrix(aspectW, aspectH, farPlane);
	ubo.cascadeMatrix0 = m_cascadeMatrices[0];
	ubo.cascadeMatrix1 = m_cascadeMatrices[1];
	ubo.cascadeMatrix2 = m_cascadeMatrices[2];
	ubo.viewPos = glm::vec4(camera.renderEye(), 1.0f);
	ubo.lightDirection = glm::vec4(m_lightDir, 0.0f);
	ubo.fogColor = glm::vec4(params.fogColor, params.automaticAtmosphere ? 1.f : 0.f);
	ubo.fogParams = glm::vec4(params.fogStart, params.fogEnd, params.fogDensity,
		params.fogHeightFalloff * (params.automaticAtmosphere ? params.regionalLayer.y : 1.f));
	packFrameLightVisual(params, ubo.lightParams, ubo.visualParams);
	ubo.visualParams.z = params.materialDebug;
	ubo.visualParams.w = params.shadowDebug; // shadow debug channel (issue #137)
	ubo.sunDir = glm::vec4(sunDir, params.automaticAtmosphere ? params.cloudMoisture : 0.5f);
	// Diagnostic views and the parallel overview show surfaces without AO.
	const bool ambientOcclusion = m_postSettings.ssaoEnabled && ubo.projection[3][3] != 1.f &&
								  params.materialDebug < 0.5f && params.shadowDebug < 0.5f;
	ubo.moonDir = glm::vec4(moonDir, ambientOcclusion ? lighting::clampSsaoIntensity(m_postSettings.ssaoIntensity) : 0.f);
	ubo.skyParams = glm::vec4(time, params.dayFactor, params.sunsetFactor, params.nightFactor);
	ubo.cascadeSplits = splits;
	// Receiver bias scales (issue #137): normalized-depth units per world
	// texel footprint — (2*halfExtent/res) / depthSpan. Doubling the map
	// resolution halves the bias; growing cascade footprint grows it.
	// The shader multiplies these by shadow::kReceiverBiasTexels (csm.inc.glsl
	// BIAS POLICY). cascadeTexelWorldSizes holds the plain XY world units per
	// texel, which size the normal offset, the filter and the density view.
	ubo.cascadeBiasScales = glm::vec4(
		(2.f * halfExtents[0] / float(m_shadow.mapSize())) / depthSpans[0],
		(2.f * halfExtents[1] / float(m_shadow.mapSize())) / depthSpans[1],
		(2.f * halfExtents[2] / float(m_shadow.mapSize())) / depthSpans[2],
		float(m_shadow.mapSize()));
	const float receiverTaps = qualityTier == GraphicsQualityPreset::Performance ? 1.f :
		qualityTier == GraphicsQualityPreset::Low ? 4.f :
		qualityTier == GraphicsQualityPreset::Medium ? 8.f : 12.f;
	ubo.cascadeTexelWorldSizes = glm::vec4(
		2.f * halfExtents[0] / float(m_shadow.mapSize()),
		2.f * halfExtents[1] / float(m_shadow.mapSize()),
		2.f * halfExtents[2] / float(m_shadow.mapSize()),
		receiverTaps);
	// Per-cascade snapped light-grid offsets (retained in FrameUBO layout;
	// PCF filter rotation now hashes world-space rest cells in csm.inc.glsl).
	// cascadeGridOffsets2.zw carries the water lattice center XZ.
	ubo.cascadeGridOffsets01 = glm::vec4(float(gridOffsets[0].x), float(gridOffsets[0].y),
										 float(gridOffsets[1].x), float(gridOffsets[1].y));
	ubo.cascadeGridOffsets2 = glm::vec4(float(gridOffsets[2].x), float(gridOffsets[2].y),
									  camera.getPosition().x, camera.getPosition().z);
	ubo.moonAmbient = glm::vec4(0.22f, 0.30f, 0.48f, params.moonAmbientStrength);
	// lightingParams.w = submerged perspective camera (orthographic overview
	// never enters underwater mode, and directionalShadows == perspective).
	ubo.lightingParams = glm::vec4(params.blockLightScale, params.emissiveScale,
		params.fogBaseY + (params.automaticAtmosphere ? params.regionalLayer.x : 0.f),
								underwater && directionalShadows ? 1.0f : 0.0f);
	ubo.waterParams = glm::vec4(params.waterWaveStrength, params.waterRefraction, params.waterSpecular,
								params.waterFoamStrength);
	ubo.waterSurfaceParams = glm::vec4(glm::clamp(params.waterRoughness, 0.04f, 0.35f),
									   params.waterDebugView, glm::smoothstep(0.02f, 0.45f, eyeSkylight), seabedRange);

	const float tierNumeric = static_cast<float>(qualityTierIndex(qualityTier));
	ubo.waterQuality = glm::vec4(
		qualityTier == GraphicsQualityPreset::Cinematic ? 26.f : qualityTier == GraphicsQualityPreset::High ? 14.f : 0.f,
		qualityTier == GraphicsQualityPreset::Cinematic ? 64.f : 40.f, 0.35f,
		m_postSettings.underwaterCaustics ? tierNumeric : -tierNumeric);

	std::memcpy(m_frameUbos[frameIndex].uboMapped, &ubo, sizeof(FrameUBO));
	// Explicit flush (review M16): VMA usually picks HOST_COHERENT memory for
	// CPU_TO_GPU, but on a non-coherent type the mapped write would be UB
	// without this — symmetric with the mob/item/indirect buffers.
	vmaFlushAllocation(m_context->getAllocator(), m_frameUbos[frameIndex].ubo.allocation, 0,
					   sizeof(FrameUBO));
    m_mobs.prepare(frameIndex, ubo, m_mobStates, directionalShadows);
	m_items.prepare(frameIndex, ubo, m_itemStates);
}

namespace
{
// Strength of the volumetric shafts. Follows the actual solar light,
// independent of viewport bounds.
float shaftSunVisibility(const FrameUBO &ubo)
{
	return glm::smoothstep(0.05f, 0.13f, ubo.sunDir.y) * ubo.waterSurfaceParams.z *
		   glm::max(0.f, glm::dot(glm::vec3(ubo.sunDir), glm::vec3(ubo.lightDirection)));
}

// March limit in shafts.frag.glsl.
constexpr float kShaftReach = 96.f;
} // namespace

std::array<shadow::ReceiverSlice, WorldRenderer::kCascadeCount> WorldRenderer::collectShadowReceivers(
	const std::vector<Chunk *> &chunks, const FrameUBO &ubo) const
{
	PROFILE_SCOPE("ShadowReceivers");
	shadow::ReceiverSlices receivers(ubo.projection, ubo.view, glm::vec3(ubo.viewPos), ubo.cascadeSplits);
	if (!m_postSettings.legacyRadialRays && !m_postSettings.underwater &&
		lighting::godRaysPassActive(m_postSettings.godRaysEnabled, shaftSunVisibility(ubo)))
		receivers.addAir(kShaftReach);
	for (const auto &mob : m_mobStates)
		receivers.addSphere(mob.position + glm::vec3(0.f, MobRenderer::kBoundsCenterY, 0.f), MobRenderer::kBoundsRadius);
	for (const auto &item : m_itemStates)
		receivers.addSphere(item.position + glm::vec3(0.f, 0.125f + item.bob, 0.f), ItemEntityRenderer::kBoundsRadius);

	const auto addDraws = [&](const Chunk::IndirectDraw *draws, uint32_t count) {
		for (uint32_t i = 0; i < count; ++i)
		{
			glm::vec3 min(draws[i].chunkOrigin);
			glm::vec3 max = min + glm::vec3(CHUNK_SIZE, CHUNK_HEIGHT, CHUNK_SIZE);
			if (draws[i].opaqueSection < Chunk::kOccupancySections)
			{
				min.y += static_cast<float>(draws[i].opaqueSection * Chunk::kOccupancySectionSize);
				max.y = min.y + static_cast<float>(Chunk::kOccupancySectionSize);
			}
			receivers.addBox(min, max);
		}
	};
	for (const Chunk *chunk : chunks)
	{
		if (!chunk)
			continue;
		const glm::vec3 origin = chunk->getPosition();
		if (!receivers.extends(origin, origin + glm::vec3(CHUNK_SIZE, CHUNK_HEIGHT, CHUNK_SIZE)))
			continue;
		if (chunk->hasRenderableOpaqueDraws())
			addDraws(chunk->cachedOpaqueDraws(), chunk->getCachedOpaqueDrawCount());
		if (chunk->hasRenderableWaterDraws())
			addDraws(chunk->cachedWaterDraws(), chunk->getCachedWaterDrawCount());
	}
	return receivers.slices();
}

void WorldRenderer::recordSceneAndPost(VkCommandBuffer cmd, uint32_t frameIndex, VkExtent2D extent,
									   VkImage targetImage, VkImageView targetView,
									   const std::vector<Chunk *> &chunks, const std::vector<Chunk *> &shadowChunks,
									   const VkClearColorValue &clearColor, VkGpuProfiler *gpu, bool linearUiTarget)
{
	const VkDescriptorSet set0 = m_frameUbos[frameIndex].descriptorSet0;
	auto *drawDataMapped = static_cast<VoxelDrawData *>(m_frameUbos[frameIndex].drawDataMapped);
	AllocatedBuffer &drawDataBuffer = m_frameUbos[frameIndex].drawDataBuffer;

	const auto *ubo = static_cast<const FrameUBO *>(m_frameUbos[frameIndex].uboMapped);
	const bool directionalShadows = ubo->cascadeSplits.w > 0.f;
	const bool solidOpaqueFastPath = m_textures.allSolidBlocksOpaque();
	const bool perfMode = m_postSettings.qualityPreset == GraphicsQualityPreset::Performance;
	const int activeCascades = perfMode ? 2 : kCascadeCount;
	const float detailMaxDistSq = perfMode ? (64.f * 64.f) : 0.f;
	const VkExtent2D sceneExt{m_post.width() ? m_post.width() : extent.width,
							  m_post.height() ? m_post.height() : extent.height};
	{
		PROFILE_SCOPE("Shadow");
		std::array<shadow::ReceiverSlice, kCascadeCount> receivers{};
		if (directionalShadows)
			receivers = collectShadowReceivers(chunks, *ubo);
		if (gpu) gpu->beginPass(cmd, GpuPass::Shadow);
		m_shadow.record(cmd, frameIndex, shadowChunks, m_cascadeMatrices, m_time, set0, m_set1, m_arenas, *ubo,
		                drawDataMapped, drawDataBuffer, directionalShadows ? &m_mobs : nullptr, gpu, directionalShadows,
		                receivers, solidOpaqueFastPath, perfMode, activeCascades);
		if (gpu) gpu->endPass(cmd, GpuPass::Shadow);
	}
	{
		PROFILE_SCOPE("Scene");
		m_opaque.recordDepth(cmd, sceneExt, set0, m_set1, m_pipelineLayout, m_post.sceneDepth(), chunks, *ubo,
							 frameIndex, m_arenas, drawDataMapped, drawDataBuffer, gpu, &m_mobs, &m_items,
							 detailMaxDistSq, solidOpaqueFastPath);
		auto ssao = m_postSettings;
		ssao.ssaoEnabled = ssao.ssaoEnabled && ubo->projection[3][3] != 1.f;
		m_post.recordSsao(cmd, ssao, ubo->projection, gpu);
		m_opaque.record(cmd, sceneExt, set0, m_set1, m_pipelineLayout, m_post.hdrColor(), m_post.sceneDepth(),
						chunks, m_overlays, clearColor, frameIndex, m_arenas, gpu, &m_mobs, &m_items);
	}
	{
		PROFILE_SCOPE("Water");
		if (gpu) gpu->beginPass(cmd, GpuPass::Water);
		m_water.record(cmd, frameIndex, sceneExt, set0, m_set1, m_set2Water, m_waterPipelineLayout, m_post.hdrColor(),
					   m_post.sceneDepth(), chunks, glm::vec3(ubo->viewPos), m_arenas, drawDataMapped, drawDataBuffer);
		if (gpu) gpu->endPass(cmd, GpuPass::Water);
	}
	// Telemetry for the benchmark's indirect peak: what the CPU-built
	// command lists demand per frame, across every consuming pass.
	m_lastIndirectCommands = m_shadow.lastCommands() + m_opaque.lastCommands() + m_water.lastCommands();
	{
		PROFILE_SCOPE("Sky");
		if (gpu) gpu->beginPass(cmd, GpuPass::Sky);
		// The parallel overview draws no clouds and the legacy mask needs its own ray.
		const bool halfClouds = m_postSettings.halfSizeClouds && !m_postSettings.legacyRadialRays &&
								ubo->projection[3][3] != 1.f;
		if (halfClouds)
			m_post.recordClouds(cmd, set0);
		m_sky.record(cmd, set0, sceneExt, m_post.hdrColor(),
                     m_postSettings.legacyRadialRays ? &m_post.godSource() : nullptr,
                     m_post.sceneDepth(), halfClouds ? m_post.cloudSet() : VK_NULL_HANDLE);
		if (gpu) gpu->endPass(cmd, GpuPass::Sky);
	}
	{
		PROFILE_SCOPE("Post");
		glm::vec4 sunClip =
			ubo->projection * ubo->view * glm::vec4(glm::vec3(ubo->sunDir), 0.f);
		glm::vec2 sunScreen(0.5f, 0.5f);
		float sunVisibility = 0.f;
		if (!m_postSettings.legacyRadialRays)
		{
			sunVisibility = shaftSunVisibility(*ubo);
		}
		else if (sunClip.w > 0.f && ubo->projection[3][3] == 0.f)
		{
			glm::vec3 ndc = glm::vec3(sunClip) / sunClip.w;
			// Negative-height scene viewport: ndc.y = +1 is framebuffer row 0,
			// so the post UV needs the vertical mirror — the positive-viewport
			// form mirrored the god-ray scattering center (issue #158).
			sunScreen = screenspace::ndcToFramebufferUv(glm::vec2(ndc));
			sunVisibility = glm::smoothstep(-0.10f, 0.04f, ubo->sunDir.y) * ubo->waterSurfaceParams.z;
			if (sunScreen.x < 0.f || sunScreen.x > 1.f || sunScreen.y < 0.f || sunScreen.y > 1.f)
				sunVisibility = 0.f;
		}
		// Single owner (review §4.6): the Engine writes postSettings().underwater
		// in the same frame step before updateFrameUBO; re-deriving it here from
		// the UBO created a second source of truth that could drift. The UBO
		// value remains the shader-side transport, not a CPU state owner.
		if (gpu) gpu->beginPass(cmd, GpuPass::Post);
		auto effectivePost = m_postSettings;
		if (ubo->projection[3][3] == 1.f)
		{
			// A parallel overview has no single submerged observer or sun pixel.
			effectivePost.underwater = false;
			effectivePost.ssaoEnabled = false;
			effectivePost.godRaysEnabled = false;
		}
		m_post.recordPost(cmd, targetImage, targetView, extent,
						  frameIndex, set0, effectivePost, sunScreen,
						  sunVisibility, m_time, ubo->projection, m_frameDt, gpu, linearUiTarget,
						  ubo->viewPos.y >= lighting::kCloudLayerBottom);
		if (gpu) gpu->endPass(cmd, GpuPass::Post);
	}
}

void WorldRenderer::recordSceneAndPlayerUi(VkCommandBuffer cmd, uint32_t frameIndex, VkExtent2D extent,
										  VkImage output, VkImageView view,
										  const std::vector<Chunk *> &chunks, const std::vector<Chunk *> &shadowChunks,
										  const VkClearColorValue &clearColor, VkGpuProfiler *gpu, gameui::Renderer *playerUi)
{
	const auto *linear = playerUi ? playerUi->linearTarget(frameIndex) : nullptr;
	recordSceneAndPost(cmd, frameIndex, extent, linear ? linear->image : output,
		linear ? linear->view : view, chunks, shadowChunks, clearColor, gpu, linear != nullptr);
	if (playerUi && playerUi->hasDraws(frameIndex))
	{
		PROFILE_SCOPE("GameUIDraw");
		playerUi->record(cmd, frameIndex, extent, output, view, gpu);
	}
}

void WorldRenderer::recordFrame(VkCommandBuffer cmd, uint32_t frameIndex, uint32_t imageIndex,
								  VkSwapchain &swapchain, const std::vector<Chunk *> &chunks,
								  const std::vector<Chunk *> &shadowChunks, const VkClearColorValue &clearColor,
								  const std::function<void(VkCommandBuffer)> &preRecord,
								  const std::function<void(VkCommandBuffer)> &uiDraw,
								  const std::function<void(VkCommandBuffer)> &postImGuiRecord,
								  VkGpuProfiler *gpu, uint64_t benchmarkTag, gameui::Renderer *playerUi)
{
	const VkExtent2D extent = swapchain.getExtent();
	const auto beginRendering = beginR();
	const auto endRendering = endR();
	if (!beginRendering || !endRendering)
		throw std::runtime_error("Dynamic rendering entry points unavailable");

	VkCommandBufferBeginInfo beginInfo{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
	if (vkBeginCommandBuffer(cmd, &beginInfo) != VK_SUCCESS)
		throw std::runtime_error("Failed to begin terrain command buffer");

	if (gpu) gpu->beginRecording(cmd, frameIndex, benchmarkTag);
	if (gpu) gpu->beginPass(cmd, GpuPass::Upload);
	if (preRecord)
		preRecord(cmd);
	if (gpu) gpu->endPass(cmd, GpuPass::Upload);

	const auto output = swapchain.getImages()[imageIndex];
	const auto view = swapchain.getImageViews()[imageIndex];
	recordSceneAndPlayerUi(cmd, frameIndex, extent, output, view, chunks, shadowChunks, clearColor, gpu, playerUi);

	recordDevUi(cmd, output, view, extent, uiDraw, gpu);

	// Post-ImGui recording (issue #191 review round 2): uploads whose
	// textures ImGui samples directly (biome map) commit here, so this
	// frame's ImGui pass recorded against the previous publication and the
	// new pixels+grid become visible to the NEXT UI build. Recorded outside
	// named GPU profiler passes: the copy is tiny and not worth reopening
	// the Upload pass after ImGui.
	if (postImGuiRecord)
		postImGuiRecord(cmd);

	vkbar::cmdTransitionColor(cmd, swapchain.getImages()[imageIndex], VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
							  VK_IMAGE_LAYOUT_PRESENT_SRC_KHR, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, 0,
							  VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT);

	if (gpu) gpu->endRecording(cmd);
	if (vkEndCommandBuffer(cmd) != VK_SUCCESS)
		throw std::runtime_error("Failed to end terrain command buffer");
}

void WorldRenderer::recordFrameToImage(VkCommandBuffer cmd, uint32_t frameIndex, VkImage targetImage,
									   VkImageView targetView, VkExtent2D extent,
									   const std::vector<Chunk *> &chunks, const std::vector<Chunk *> &shadowChunks,
									   const VkClearColorValue &clearColor,
									   const std::function<void(VkCommandBuffer)> &preRecord,
									   VkGpuProfiler *gpu, gameui::Renderer *playerUi,
									   const std::function<void(VkCommandBuffer)> &devUiDraw)
{
	// The caller owns the command-buffer lifecycle (submitAndWait begins and
	// ends it around this call), unlike recordFrame's VkFrameContext path.
	if (gpu) gpu->beginRecording(cmd, frameIndex, 0);
	if (gpu) gpu->beginPass(cmd, GpuPass::Upload);
	if (preRecord)
		preRecord(cmd);
	if (gpu) gpu->endPass(cmd, GpuPass::Upload);

	recordSceneAndPlayerUi(cmd, frameIndex, extent, targetImage, targetView, chunks, shadowChunks, clearColor, gpu, playerUi);
	recordDevUi(cmd, targetImage, targetView, extent, devUiDraw, gpu);
	// Target stays in COLOR_ATTACHMENT_OPTIMAL: the caller owns any further
	// transition (test readback to TRANSFER_SRC).
	if (gpu) gpu->endRecording(cmd);
}
