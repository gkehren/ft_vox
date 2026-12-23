#include "Renderer/PostStack.hpp"
#include "Renderer/TaaProto.hpp"
#include "Renderer/PostDefaults.hpp"
#include "Renderer/Lighting.hpp"
#include "Renderer/ColorSpace.hpp"
#include "Renderer/GameUiRenderer.hpp"
#include "Vulkan/ImageBarrier.hpp"
#include "Vulkan/VkShader.hpp"
#include "Vulkan/VkUpload.hpp"
#include "utils.hpp"

#include <glm/glm.hpp>
#include <glm/gtc/matrix_inverse.hpp>

#include <array>
#include <cstring>
#include <iostream>
#include <stdexcept>
#include <algorithm>

namespace
{
std::string spvPath(const char *name) { return resolveSpvPath(name); }
auto beginR() { return vkCmdBeginRendering ? vkCmdBeginRendering : vkCmdBeginRenderingKHR; }
auto endR() { return vkCmdEndRendering ? vkCmdEndRendering : vkCmdEndRenderingKHR; }

struct ExtractPC
{
	float bloomThreshold;
	float pad[3]{};
};
struct BlurPC
{
	glm::vec4 data; // xy=source texel size, z unused, w=upsample
};
struct GodPC
{
	glm::vec4 p0;
	glm::vec4 p1;
	glm::vec4 p2;
};
struct ShaftPC
{
	glm::vec4 budget; // x=steps, y=sunVisibility, z=exposure, w=unused
};
struct SsaoPC
{
	glm::vec4 p0; // xy = inv full-res resolution, z = radius (view meters), w = unused
	glm::vec4 p1; // x = directions (4..8), y = steps (1..4), zw unused
	glm::mat4 invProj;
};
struct UpsamplePC
{
	glm::vec4 p0; // xy = inv full-res resolution, zw unused
	glm::mat4 invProj;
};
struct CompPC
{
	glm::vec4 p0;
	glm::vec4 p1;
	glm::vec4 p2;
	glm::vec4 p3;
	glm::vec4 p4; // x=filmGrain, y=vignette, z=encodeSrgb, w=ssaoDebugView (0=off,1=final,2=raw,3=normals)
	glm::vec4 p5; // x=useAutoExposure, yzw unused (issue #140)
	glm::vec4 p6; // x=waterSurfaceY (1e9 = unknown), y=causticTier, zw unused (issue #144)
};
/// Encoded LDR between composite and the final pass (issue #568). 10 bits per
/// channel take the same memory as 8 and leave no visible steps to dither.
/// Vulkan requires color-attachment and linear-filter support for it.
constexpr VkFormat kLdrFormat = VK_FORMAT_A2B10G10R10_UNORM_PACK32;

struct FxaaPC
{
	glm::vec4 p0; // xy=1/frameSize, z=decodeSrgbOut (1.0 = hardware-sRGB swapchain), w unused (issue #143)
};
struct DownPC
{
	glm::vec4 stepUV; // xy = 1/destination size: luminance tap spread in UV
	glm::vec4 params; // x = sourceIsLog (stage 0 samples HDR, later stages .r)
};
struct AdaptPC
{
	glm::vec4 p0; // x=dt, y=speedUp, z=speedDown, w=useSeed
	glm::vec4 p1; // x=seedExposure, y=middleGrey, z=compensationEv, w=minEv
	glm::vec4 p2; // x=maxEv
};
} // namespace

PostStack::~PostStack() { shutdown(); }

void PostStack::shutdown()
{
	if (!m_context)
		return;
	m_context->waitIdle();
	destroyPipelines();
	destroyTargets();
	destroyFixedTargets();
	destroyExposureBuffers();
	destroyLayoutsAndDescriptors();
	if (m_linearSampler)
		vkDestroySampler(m_context->getDevice(), m_linearSampler, nullptr);
	if (m_nearestSampler)
		vkDestroySampler(m_context->getDevice(), m_nearestSampler, nullptr);
	if (m_quadVBO.buffer)
		destroyBuffer(m_context->getAllocator(), m_quadVBO);
	destroyDefaultImages();
	m_linearSampler = m_nearestSampler = VK_NULL_HANDLE;
	m_context = nullptr;
}

void PostStack::createSamplers()
{
	VkSamplerCreateInfo si{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
	si.magFilter = si.minFilter = VK_FILTER_LINEAR;
	si.addressModeU = si.addressModeV = si.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
	si.mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR;
	if (vkCreateSampler(m_context->getDevice(), &si, nullptr, &m_linearSampler) != VK_SUCCESS)
		throw std::runtime_error("post sampler failed");

	si.magFilter = si.minFilter = VK_FILTER_NEAREST;
	si.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
	if (vkCreateSampler(m_context->getDevice(), &si, nullptr, &m_nearestSampler) != VK_SUCCESS)
		throw std::runtime_error("post nearest sampler failed");
}

void PostStack::createFullscreenQuad(ImmediateCommands &imm)
{
	const float verts[] = {
		-1, -1, 0, 0, 1, -1, 1, 0, -1, 1, 0, 1,
		1, -1, 1, 0, 1, 1, 1, 1, -1, 1, 0, 1,
	};
	m_quadVBO = createBuffer(m_context->getAllocator(), sizeof(verts),
							 VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_VERTEX_BUFFER_BIT,
							 VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE);
	uploadBuffer(m_context->getAllocator(), imm, m_quadVBO, verts, sizeof(verts));
}


void PostStack::createTargets(uint32_t w, uint32_t h)
{
	m_width = w;
	m_height = h;
	const uint32_t hw = std::max(1u, w / 2);
	const uint32_t hh = std::max(1u, h / 2);

	auto makeColor = [&](uint32_t W, uint32_t H, VkFormat fmt, VkImageUsageFlags extra = 0) {
		return createImage2D(m_context->getAllocator(), m_context->getDevice(), W, H, fmt,
							 VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | extra,
							 VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE);
	};

	m_hdr = makeColor(w, h, m_hdrFormat, VK_IMAGE_USAGE_TRANSFER_SRC_BIT);
	if (m_legacyRays)
		createGodSource();
	m_sceneDepth = createImage2D(m_context->getAllocator(), m_context->getDevice(), w, h, m_depthFormat,
								 VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT |
									 VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
								 VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE, 1, VK_SAMPLE_COUNT_1_BIT, VK_IMAGE_ASPECT_DEPTH_BIT);
	for (int level = 0; level < kBloomLevels; ++level)
		m_bloom[size_t(level)] = makeColor(std::max(1u, hw >> level), std::max(1u, hh >> level), m_hdrFormat);
	m_godRays = makeColor(hw, hh, m_hdrFormat);
	m_ssao = makeColor(hw, hh, VK_FORMAT_R8G8B8A8_UNORM); // r = AO, gb = encoded normal
	m_ssaoUp = makeColor(w, h, VK_FORMAT_R8_UNORM);		  // bilateral-upsampled final AO
	// LDR AA source (issue #143): full-res, sRGB-encoded composite output the
	// FXAA 3.11 pass samples. Written only when spatial AA is enabled.
	m_ldr = makeColor(w, h, kLdrFormat);
	{
		VkDevice dev = m_context->getDevice();
		for (auto &t : m_taa) t = makeColor(w, h, kLdrFormat);
		m_taaFresh = true;
		for (int i = 0; i < 2; ++i) // set i writes image i and reads image 1-i
		{
			const VkDescriptorImageInfo ii[4] = {
				{m_nearestSampler, m_ldr.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
				{m_linearSampler, m_taa[1 - i].view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
				{m_nearestSampler, m_sceneDepth.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
				{m_linearSampler, m_taa[i].view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}};
			for (uint32_t k = 0; k < 4; ++k)
			{
				VkWriteDescriptorSet wr{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
				wr.dstSet = k < 3 ? m_taaSets[i] : m_taaOut[i];
				wr.dstBinding = k < 3 ? k : 0; wr.descriptorCount = 1;
				wr.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER; wr.pImageInfo = &ii[k];
				vkUpdateDescriptorSets(dev, 1, &wr, 0, nullptr);
			}
		}
	}

	auto write1 = [&](VkDescriptorSet set, VkImageView view, VkSampler samp = VK_NULL_HANDLE) {
		VkDescriptorImageInfo ii{samp ? samp : m_linearSampler, view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
		VkWriteDescriptorSet w{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
		w.dstSet = set;
		w.dstBinding = 0;
		w.descriptorCount = 1;
		w.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
		w.pImageInfo = &ii;
		vkUpdateDescriptorSets(m_context->getDevice(), 1, &w, 0, nullptr);
	};
	write1(m_setExtract, m_hdr.view);
	for (size_t level = 0; level < m_bloom.size(); ++level)
		write1(m_setBlur[level], m_bloom[level].view);
	write1(m_setSsao, m_sceneDepth.view, m_nearestSampler);
	write1(m_setFxaa, m_ldr.view);

	// ssaoUpsample: b0 half-res AO+normals (linear), b1 full-res depth (nearest)
	{
		VkDescriptorImageInfo imgs[2] = {
			{m_linearSampler, m_ssao.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
			{m_nearestSampler, m_sceneDepth.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
		};
		std::array<VkWriteDescriptorSet, 2> ws{};
		for (int i = 0; i < 2; ++i)
		{
			ws[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
			ws[i].dstSet = m_setSsaoUp;
			ws[i].dstBinding = static_cast<uint32_t>(i);
			ws[i].descriptorCount = 1;
			ws[i].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
			ws[i].pImageInfo = &imgs[i];
		}
		vkUpdateDescriptorSets(m_context->getDevice(), 2, ws.data(), 0, nullptr);
	}

	writeGodRaysDescriptors();

	// Every frame-in-flight owns its composite set, so descriptor writes occur
	// only after that frame's fence has been waited.
	for (uint32_t frame = 0; frame < kFramesInFlight; ++frame)
		writeCompositeDescriptors(postCompositeSources(false, false, false),
								  frame);
}

void PostStack::createGodSource()
{
	m_godSource = createImage2D(m_context->getAllocator(), m_context->getDevice(), m_width, m_height, m_hdrFormat,
								VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
								VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE);
}

void PostStack::writeGodRaysDescriptors()
{
	// The shafts read only the depth; the mask slot must still be valid.
	const VkImageView mask = m_legacyRays ? m_godSource.view : m_defaultBlack.view;
	const VkDescriptorImageInfo imgs[2] = {
		{m_linearSampler, mask, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
		{m_nearestSampler, m_sceneDepth.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
	};
	std::array<VkWriteDescriptorSet, 2> ws{};
	for (int i = 0; i < 2; ++i)
	{
		ws[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
		ws[i].dstSet = m_setGodRays;
		ws[i].dstBinding = static_cast<uint32_t>(i);
		ws[i].descriptorCount = 1;
		ws[i].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
		ws[i].pImageInfo = &imgs[i];
	}
	vkUpdateDescriptorSets(m_context->getDevice(), 2, ws.data(), 0, nullptr);
}

void PostStack::setLegacyRays(bool enabled)
{
	if (!m_context || enabled == m_legacyRays)
		return;
	m_context->waitIdle();
	if (enabled)
		createGodSource();
	else
		destroyImage(m_context->getAllocator(), m_context->getDevice(), m_godSource);
	m_legacyRays = enabled;
	writeGodRaysDescriptors();
}

// Fixed-size auto-exposure metering targets (issue #505): independent of
// output extent and swapchain format, created once in init() and destroyed
// only in shutdown() so resizes avoid unnecessary VMA/view/descriptor churn.
void PostStack::createFixedTargets()
{
	auto makeLum = [&](uint32_t W, uint32_t H) {
		return createImage2D(m_context->getAllocator(), m_context->getDevice(), W, H,
							 VK_FORMAT_R32_SFLOAT,
							 VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT |
								 VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
							 VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE);
	};
	m_lum[0] = makeLum(64, 64);
	m_lum[1] = makeLum(16, 16);
	m_lum[2] = makeLum(4, 4);
	m_lum1 = makeLum(1, 1);

	auto write1Nearest = [&](VkDescriptorSet set, VkImageView view) {
		VkDescriptorImageInfo ii{m_nearestSampler, view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
		VkWriteDescriptorSet w{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
		w.dstSet = set;
		w.dstBinding = 0;
		w.descriptorCount = 1;
		w.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
		w.pImageInfo = &ii;
		vkUpdateDescriptorSets(m_context->getDevice(), 1, &w, 0, nullptr);
	};
	// R32F metering chain: NEAREST — linear filtering of 32-bit float formats
	// is an optional format feature, while nearest always works.
	write1Nearest(m_setLumSrc[0], m_lum[0].view);
	write1Nearest(m_setLumSrc[1], m_lum[1].view);

	// Adaptation sets: m_lum[2] sampler + shared history SSBO + per-slot snapshot SSBO.
	writeExposureDescriptors();
}

void PostStack::destroyFixedTargets()
{
	if (!m_context)
		return;
	destroyImage(m_context->getAllocator(), m_context->getDevice(), m_lum[0]);
	destroyImage(m_context->getAllocator(), m_context->getDevice(), m_lum[1]);
	destroyImage(m_context->getAllocator(), m_context->getDevice(), m_lum[2]);
	destroyImage(m_context->getAllocator(), m_context->getDevice(), m_lum1);
}

void PostStack::destroyTargets()
{
	if (!m_context)
		return;
	destroyImage(m_context->getAllocator(), m_context->getDevice(), m_hdr);
	destroyImage(m_context->getAllocator(), m_context->getDevice(), m_godSource);
	destroyImage(m_context->getAllocator(), m_context->getDevice(), m_sceneDepth);
	for (auto &level : m_bloom)
		destroyImage(m_context->getAllocator(), m_context->getDevice(), level);
	destroyImage(m_context->getAllocator(), m_context->getDevice(), m_godRays);
	destroyImage(m_context->getAllocator(), m_context->getDevice(), m_ssao);
	destroyImage(m_context->getAllocator(), m_context->getDevice(), m_ssaoUp);
	destroyImage(m_context->getAllocator(), m_context->getDevice(), m_ldr);
	for (auto &t : m_taa) destroyImage(m_context->getAllocator(), m_context->getDevice(), t);
}

// Issue #156: descriptor set layouts, the pool + sets and the pipeline
// layouts are independent of the swapchain format/color space, so they are
// created once here and destroyed only in shutdown(). A format change must
// never rebuild pipelines against destroyed layout handles.
void PostStack::createLayoutsAndDescriptors()
{
	// Every Vulkan result is checked (review §4.6): this function used to
	// ignore all of them while the rest of the renderer checks religiously —
	// a failed layout/pool silently became a null handle used later.
	const auto check = [](VkResult r, const char *what) {
		if (r != VK_SUCCESS)
			throw std::runtime_error(std::string("PostStack: ") + what + " failed");
	};
	VkDescriptorSetLayoutBinding b{0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
	VkDescriptorSetLayoutCreateInfo li{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
	li.bindingCount = 1;
	li.pBindings = &b;
	check(vkCreateDescriptorSetLayout(m_context->getDevice(), &li, nullptr, &m_postSetLayout),
		  "create post descriptor set layout");

	std::array<VkDescriptorSetLayoutBinding, 2> gb{};
	gb[0] = {0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
	gb[1] = {1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
	li.bindingCount = 2;
	li.pBindings = gb.data();
	check(vkCreateDescriptorSetLayout(m_context->getDevice(), &li, nullptr, &m_godSetLayout),
		  "create god-ray descriptor set layout");

	// Composite resources live on set 1; set 0 is the frame set (FrameUBO)
	// so the underwater medium transport can reconstruct world positions
	// and read the day-cycle terms (issue #144). Binding 5 is the live
	// scene depth for that transport; binding 6 the auto-exposure history
	// SSBO (issue #140, same single shared buffer the adapt pass writes).
	std::array<VkDescriptorSetLayoutBinding, 7> cb{};
	for (int i = 0; i < 6; ++i)
		cb[i] = {static_cast<uint32_t>(i), VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
	cb[6] = {6, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr}; // auto-exposure history (issue #140)
	li.bindingCount = static_cast<uint32_t>(cb.size());
	li.pBindings = cb.data();
	check(vkCreateDescriptorSetLayout(m_context->getDevice(), &li, nullptr, &m_compositeSetLayout),
		  "create composite descriptor set layout");

	// Exposure adaptation (issue #140): 4x4 log-lum sampler + shared
	// history SSBO + per-frame-in-flight snapshot SSBO (CPU readout).
	{
		std::array<VkDescriptorSetLayoutBinding, 3> eb{};
		eb[0] = {0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
		eb[1] = {1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
		eb[2] = {2, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
		li.bindingCount = 3;
		li.pBindings = eb.data();
		check(vkCreateDescriptorSetLayout(m_context->getDevice(), &li, nullptr, &m_exposureSetLayout),
			  "create exposure descriptor set layout");
	}

	std::array<VkDescriptorSetLayoutBinding, 2> ub{};
	ub[0] = {0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
	ub[1] = {1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
	li.bindingCount = 2;
	li.pBindings = ub.data();
	check(vkCreateDescriptorSetLayout(m_context->getDevice(), &li, nullptr, &m_ssaoUpLayout),
		  "create SSAO-up descriptor set layout");

	std::array<VkDescriptorPoolSize, 2> ps{{{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 38},
											{VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 6}}};
	VkDescriptorPoolCreateInfo pi{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
	pi.poolSizeCount = static_cast<uint32_t>(ps.size());
	pi.pPoolSizes = ps.data();
	pi.maxSets = 24;
	check(vkCreateDescriptorPool(m_context->getDevice(), &pi, nullptr, &m_postPool),
		  "create post descriptor pool");

	auto alloc = [&](VkDescriptorSetLayout lay, VkDescriptorSet &out) {
		VkDescriptorSetAllocateInfo ai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
		ai.descriptorPool = m_postPool;
		ai.descriptorSetCount = 1;
		ai.pSetLayouts = &lay;
		check(vkAllocateDescriptorSets(m_context->getDevice(), &ai, &out),
			  "allocate post descriptor set");
	};
	alloc(m_postSetLayout, m_setExtract);
	for (auto &set : m_setBlur)
		alloc(m_postSetLayout, set);
	alloc(m_postSetLayout, m_setSsao);
	alloc(m_ssaoUpLayout, m_setSsaoUp);
	alloc(m_postSetLayout, m_setLumSrc[0]);
	alloc(m_postSetLayout, m_setLumSrc[1]);
	alloc(m_godSetLayout, m_setGodRays);
	alloc(m_postSetLayout, m_setFxaa);
	for (VkDescriptorSet &set : m_setComposite)
		alloc(m_compositeSetLayout, set);
	for (VkDescriptorSet &set : m_exposureSets)
		alloc(m_exposureSetLayout, set);

	VkPushConstantRange pcr{VK_SHADER_STAGE_FRAGMENT_BIT, 0, 128};
	VkPipelineLayoutCreateInfo pl{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
	pl.setLayoutCount = 1;
	pl.pSetLayouts = &m_postSetLayout;
	pl.pushConstantRangeCount = 1;
	pl.pPushConstantRanges = &pcr;
	check(vkCreatePipelineLayout(m_context->getDevice(), &pl, nullptr, &m_postLayout1),
		  "create post pipeline layout");
	check(vkCreatePipelineLayout(m_context->getDevice(), &pl, nullptr, &m_ssaoLayout),
		  "create SSAO pipeline layout");

	pl.pSetLayouts = &m_godSetLayout;
	check(vkCreatePipelineLayout(m_context->getDevice(), &pl, nullptr, &m_godLayout),
		  "create god-ray pipeline layout");

	if (m_sceneLayout && m_sceneSet)
	{
		VkDescriptorSetLayout shafts[] = {m_frameSetLayout, m_sceneLayout, m_godSetLayout};
		pl.pSetLayouts = shafts;
		pl.setLayoutCount = 3;
		check(vkCreatePipelineLayout(m_context->getDevice(), &pl, nullptr, &m_shaftLayout),
			  "create volumetric shaft layout");
		pl.setLayoutCount = 1;
	}
	pl.pSetLayouts = &m_ssaoUpLayout;
	check(vkCreatePipelineLayout(m_context->getDevice(), &pl, nullptr, &m_ssaoUpPipeLayout),
		  "create SSAO-up pipeline layout");

	VkDescriptorSetLayout compositeSets[2] = {m_frameSetLayout, m_compositeSetLayout};
	pl.pSetLayouts = compositeSets;
	pl.setLayoutCount = 2;
	check(vkCreatePipelineLayout(m_context->getDevice(), &pl, nullptr, &m_compositeLayout),
		  "create composite pipeline layout");

	pl.pSetLayouts = &m_exposureSetLayout;
	pl.setLayoutCount = 1; // restore: the composite layout above needs two sets
	check(vkCreatePipelineLayout(m_context->getDevice(), &pl, nullptr, &m_exposureLayout),
		  "create exposure pipeline layout");
}

void PostStack::destroyLayoutsAndDescriptors()
{
	if (!m_context)
		return;
	auto dl = [&](VkPipelineLayout &l) {
		if (l)
			vkDestroyPipelineLayout(m_context->getDevice(), l, nullptr);
		l = VK_NULL_HANDLE;
	};
	dl(m_postLayout1);
	dl(m_shaftLayout);
	dl(m_godLayout);
	dl(m_ssaoLayout);
	dl(m_ssaoUpPipeLayout);
	dl(m_compositeLayout);
	dl(m_exposureLayout);
	// Destroying the pool frees every allocated set.
	if (m_postPool)
		vkDestroyDescriptorPool(m_context->getDevice(), m_postPool, nullptr);
	m_postPool = VK_NULL_HANDLE;
	auto dsl = [&](VkDescriptorSetLayout &l) {
		if (l)
			vkDestroyDescriptorSetLayout(m_context->getDevice(), l, nullptr);
		l = VK_NULL_HANDLE;
	};
	dsl(m_postSetLayout);
	dsl(m_godSetLayout);
	dsl(m_compositeSetLayout);
	dsl(m_exposureSetLayout);
	dsl(m_ssaoUpLayout);
	m_setExtract = m_setSsao = m_setSsaoUp = m_setGodRays = m_setFxaa = VK_NULL_HANDLE;
	m_setBlur.fill(VK_NULL_HANDLE);
	m_setLumSrc[0] = m_setLumSrc[1] = VK_NULL_HANDLE;
	for (VkDescriptorSet &set : m_setComposite)
		set = VK_NULL_HANDLE;
	for (VkDescriptorSet &set : m_exposureSets)
		set = VK_NULL_HANDLE;
}

void PostStack::createPipelines(VkFormat swapchainFormat, VkColorSpaceKHR swapchainColorSpace)
{
	m_swapchainFormat = swapchainFormat;
	m_swapchainColorSpace = swapchainColorSpace;
	m_outputTransfer = colorspace::classifyOutputTransfer(swapchainFormat, swapchainColorSpace);
	if (m_outputTransfer == colorspace::OutputTransfer::Unsupported)
		throw std::runtime_error(
			"PostStack: unsupported swapchain color space for the SDR sRGB pipeline "
			"(expected SRGB_NONLINEAR with an sRGB or UNORM 8-bit format)");
	m_swapchainRequiresSrgbEncode =
		colorspace::outputTransferRequiresShaderEncode(m_outputTransfer);

	{
		VkDevice dev = m_context->getDevice();
		if (!m_taaPool)
		{
			std::array<VkDescriptorSetLayoutBinding, 3> b{};
			for (uint32_t i = 0; i < 3; ++i) b[i] = {i, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
			VkDescriptorSetLayoutCreateInfo li{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
			li.bindingCount = 3; li.pBindings = b.data();
			vkCreateDescriptorSetLayout(dev, &li, nullptr, &m_taaSetLayout);
			VkDescriptorPoolSize ps{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 8};
			VkDescriptorPoolCreateInfo pi{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
			pi.maxSets = 4; pi.poolSizeCount = 1; pi.pPoolSizes = &ps;
			vkCreateDescriptorPool(dev, &pi, nullptr, &m_taaPool);
			const VkDescriptorSetLayout ls[4] = {m_taaSetLayout, m_taaSetLayout, m_postSetLayout, m_postSetLayout};
			VkDescriptorSet sets[4];
			VkDescriptorSetAllocateInfo ai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
			ai.descriptorPool = m_taaPool; ai.descriptorSetCount = 4; ai.pSetLayouts = ls;
			if (vkAllocateDescriptorSets(dev, &ai, sets) != VK_SUCCESS) throw std::runtime_error("taa sets");
			m_taaSets[0] = sets[0]; m_taaSets[1] = sets[1]; m_taaOut[0] = sets[2]; m_taaOut[1] = sets[3];
			const VkPushConstantRange r{VK_SHADER_STAGE_FRAGMENT_BIT, 0, 96};
			VkPipelineLayoutCreateInfo pl{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
			pl.setLayoutCount = 1; pl.pSetLayouts = &m_taaSetLayout; pl.pushConstantRangeCount = 1; pl.pPushConstantRanges = &r;
			vkCreatePipelineLayout(dev, &pl, nullptr, &m_taaLayout);
		}
	}
	auto load = [&](const char *n) { return loadScopedShaderModule(m_context->getDevice(), spvPath(n)); };
	ScopedShaderModule fsVert = load("fullscreen.vert.spv");
	ScopedShaderModule extractF = load("bloomExtract.frag.spv");
	ScopedShaderModule blurF = load("bloomBlur.frag.spv");
	ScopedShaderModule shafts = m_shaftLayout ? load("shafts.frag.spv") : ScopedShaderModule{};
	ScopedShaderModule godF = load("godRays.frag.spv");
	ScopedShaderModule ssaoF = load("ssao.frag.spv");
	ScopedShaderModule ssaoUpF = load("ssaoUpsample.frag.spv");
#ifdef FT_VOX_POST_FINITE_TEST_SPV
	ScopedShaderModule compF = m_injectNonFinitePost >= 0
		? loadScopedShaderModule(m_context->getDevice(), FT_VOX_POST_FINITE_TEST_SPV)
		: load("composite.frag.spv");
#else
	ScopedShaderModule compF = load("composite.frag.spv");
#endif
	ScopedShaderModule fxaaF = load("fxaa.frag.spv");
	ScopedShaderModule upscaleF = load("upscale.frag.spv");
	ScopedShaderModule downF = load("luminance_downsample.frag.spv");
	// exposure_adapt.frag writes SSBOs from the fragment stage: without
	// fragmentStoresAndAtomics the SPIR-V contract (NonWritable) would be
	// violated, so the pipeline is not created at all and the engine stays
	// on the manual exposure path (autoExposureActive gates recording).
	ScopedShaderModule adaptF;
	if (m_context->fragmentStoresAndAtomics())
		adaptF = load("exposure_adapt.frag.spv");

	VkVertexInputBindingDescription bind{0, 4 * sizeof(float), VK_VERTEX_INPUT_RATE_VERTEX};
	std::array<VkVertexInputAttributeDescription, 2> attrs = {{
		{0, 0, VK_FORMAT_R32G32_SFLOAT, 0},
		{1, 0, VK_FORMAT_R32G32_SFLOAT, 8},
	}};
	VkPipelineVertexInputStateCreateInfo vi{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
	vi.vertexBindingDescriptionCount = 1;
	vi.pVertexBindingDescriptions = &bind;
	vi.vertexAttributeDescriptionCount = 2;
	vi.pVertexAttributeDescriptions = attrs.data();

	VkPipelineInputAssemblyStateCreateInfo ia{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
	ia.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
	VkPipelineViewportStateCreateInfo vp{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
	vp.viewportCount = vp.scissorCount = 1;
	VkPipelineRasterizationStateCreateInfo rs{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
	rs.polygonMode = VK_POLYGON_MODE_FILL;
	rs.cullMode = VK_CULL_MODE_NONE;
	rs.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
	rs.lineWidth = 1.f;
	VkPipelineMultisampleStateCreateInfo ms{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
	ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
	VkPipelineDepthStencilStateCreateInfo ds{VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
	ds.depthTestEnable = VK_FALSE;
	VkPipelineColorBlendAttachmentState ba{};
	ba.colorWriteMask = 0xF;
	VkPipelineColorBlendStateCreateInfo cb{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
	cb.attachmentCount = 1;
	cb.pAttachments = &ba;
	std::array<VkDynamicState, 2> dynS = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
	VkPipelineDynamicStateCreateInfo dyn{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
	dyn.dynamicStateCount = 2;
	dyn.pDynamicStates = dynS.data();

	auto makeFS = [&](VkShaderModule frag, VkPipelineLayout layout, VkFormat colorFmt, VkPipeline &out) {
		VkPipelineShaderStageCreateInfo stages[2] = {
			{VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_VERTEX_BIT, fsVert, "main", nullptr},
			{VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_FRAGMENT_BIT, frag, "main", nullptr},
		};
		VkPipelineRenderingCreateInfo ri{VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO};
		ri.colorAttachmentCount = 1;
		ri.pColorAttachmentFormats = &colorFmt;
		VkGraphicsPipelineCreateInfo gi{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
		gi.pNext = &ri;
		gi.stageCount = 2;
		gi.pStages = stages;
		gi.pVertexInputState = &vi;
		gi.pInputAssemblyState = &ia;
		gi.pViewportState = &vp;
		gi.pRasterizationState = &rs;
		gi.pMultisampleState = &ms;
		gi.pDepthStencilState = &ds;
		gi.pColorBlendState = &cb;
		gi.pDynamicState = &dyn;
		gi.layout = layout;
		if (vkCreateGraphicsPipelines(m_context->getDevice(), VK_NULL_HANDLE, 1, &gi, nullptr, &out) != VK_SUCCESS)
			throw std::runtime_error("post pipeline failed");
	};

	const VkFormat ssaoFmt = VK_FORMAT_R8G8B8A8_UNORM; // half-res AO+normals
	const VkFormat ssaoUpFmt = VK_FORMAT_R8_UNORM;	 // full-res final AO

	try
	{
		// Precondition (issue #156): every layout the fullscreen pipelines
		// reference must exist BEFORE any vkCreateGraphicsPipelines call. A
		// null here is a layout-lifetime bug — fail with a clear name instead
		// of handing VK_NULL_HANDLE to the driver.
		auto requireLayout = [](VkPipelineLayout layout, const char *name) {
			if (layout == VK_NULL_HANDLE)
				throw std::runtime_error(std::string("PostStack: missing pipeline layout: ") + name);
		};
		requireLayout(m_postLayout1, "post");
		requireLayout(m_godLayout, "god rays");
		requireLayout(m_ssaoLayout, "ssao");
		requireLayout(m_ssaoUpPipeLayout, "ssao upsample");
		requireLayout(m_compositeLayout, "composite");
		// The adapt pipeline (and with it the exposure layout) only exists
		// when fragment SSBO stores are available.
		if (m_context->fragmentStoresAndAtomics())
			requireLayout(m_exposureLayout, "exposure");

		makeFS(extractF, m_postLayout1, m_hdrFormat, m_extractPipe);
		makeFS(blurF, m_postLayout1, m_hdrFormat, m_blurPipe);
		{
			// Weighted average of the kept level and the wider one: energy stays
			// constant whatever the level count.
			const VkPipelineColorBlendAttachmentState plain = ba;
			ba.blendEnable = VK_TRUE;
			ba.srcColorBlendFactor = ba.srcAlphaBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
			ba.dstColorBlendFactor = ba.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
			makeFS(blurF, m_postLayout1, m_hdrFormat, m_bloomUpPipe);
			ba = plain;
		}
		if (shafts) makeFS(shafts, m_shaftLayout, m_hdrFormat, m_shaftPipe);
		makeFS(godF, m_godLayout, m_hdrFormat, m_godRaysPipe);
		makeFS(ssaoF, m_ssaoLayout, ssaoFmt, m_ssaoPipe);
		makeFS(ssaoUpF, m_ssaoUpPipeLayout, ssaoUpFmt, m_ssaoUpPipe);
		makeFS(compF, m_compositeLayout, swapchainFormat, m_compositePipe);
		// Issue #143: same composite shader aimed at the UNORM LDR AA-source
		// target — a pipeline's rendering color format must match its
		// attachment, so the AA-on path gets its own pipeline.
		makeFS(compF, m_compositeLayout, kLdrFormat, m_compositeLdrPipe);
		makeFS(fxaaF, m_postLayout1, swapchainFormat, m_fxaaPipe);
		makeFS(upscaleF, m_postLayout1, swapchainFormat, m_upscalePipe);
		makeFS(load("taa_proto.frag.spv"), m_taaLayout, kLdrFormat, m_taaPipe);
		if (m_swapchainRequiresSrgbEncode)
		{
			makeFS(compF, m_compositeLayout, gameui::kLinearTargetFormat, m_compositeUiPipe);
			makeFS(fxaaF, m_postLayout1, gameui::kLinearTargetFormat, m_fxaaUiPipe);
			makeFS(upscaleF, m_postLayout1, gameui::kLinearTargetFormat, m_upscaleUiPipe);
		}
		const VkFormat lumFmt = VK_FORMAT_R32_SFLOAT;
		makeFS(downF, m_postLayout1, lumFmt, m_downsamplePipe);
		if (adaptF)
			makeFS(adaptF, m_exposureLayout, lumFmt, m_adaptPipe);
	}
	catch (...)
	{
		destroyPipelines();
		throw;
	}

	// Postcondition (issue #156): every enabled post pipeline was created.
	// Layout non-nullness is already guaranteed by the precondition above,
	// so this only verifies the vkCreateGraphicsPipelines results.
	for (VkPipeline pipe : {m_extractPipe, m_blurPipe, m_bloomUpPipe, m_godRaysPipe, m_ssaoPipe,
							m_ssaoUpPipe, m_compositePipe, m_compositeLdrPipe,
							m_fxaaPipe, m_upscalePipe, m_downsamplePipe})
	{
		if (!pipe)
			throw std::runtime_error("PostStack: null pipeline after createPipelines");
	}
	if (m_context->fragmentStoresAndAtomics() && !m_adaptPipe)
		throw std::runtime_error("PostStack: null exposure pipeline after createPipelines");
}

void PostStack::destroyPipelines()
{
	if (!m_context)
		return;
	auto d = [&](VkPipeline &p) {
		if (p)
			vkDestroyPipeline(m_context->getDevice(), p, nullptr);
		p = VK_NULL_HANDLE;
	};
	d(m_extractPipe);
	d(m_blurPipe);
	d(m_bloomUpPipe);
	d(m_shaftPipe);
	d(m_godRaysPipe);
	d(m_ssaoPipe);
	d(m_ssaoUpPipe);
	d(m_compositePipe);
	d(m_compositeLdrPipe);
	d(m_fxaaPipe);
	d(m_upscalePipe);
	d(m_compositeUiPipe);
	d(m_fxaaUiPipe);
	d(m_upscaleUiPipe);
	d(m_downsamplePipe);
	d(m_adaptPipe);
	// Pipeline layouts are owned by createLayoutsAndDescriptors and survive a
	// pipeline rebuild (issue #156) — destroyed only via shutdown().
}

void PostStack::init(VkContext &context, ImmediateCommands &imm, VkDescriptorSetLayout frameSetLayout,
					 VkFormat swapchainFormat, VkColorSpaceKHR swapchainColorSpace,
					 uint32_t width, uint32_t height, VkDescriptorSetLayout sceneLayout, VkDescriptorSet sceneSet)
{
	m_sceneLayout = sceneLayout;
	m_sceneSet = sceneSet;
	if (!m_sceneLayout || !m_sceneSet)
		std::cerr << "[PostStack] warning: initialized without scene descriptor set; shadow-aware shafts disabled\n";
	m_context = &context;
	m_frameSetLayout = frameSetLayout;
	createSamplers();
	createFullscreenQuad(imm);
	createDefaultImages(imm);
	createLayoutsAndDescriptors();
	createPipelines(swapchainFormat, swapchainColorSpace);
	createExposureBuffers();
	createFixedTargets();
	createTargets(width, height);
}

void PostStack::resize(uint32_t width, uint32_t height, VkFormat swapchainFormat,
					   VkColorSpaceKHR swapchainColorSpace)
{
	if (!m_context || (width == m_width && height == m_height &&
					   swapchainFormat == m_swapchainFormat && swapchainColorSpace == m_swapchainColorSpace))
		return;
	m_context->waitIdle();
	destroyTargets();
	if (swapchainFormat != m_swapchainFormat || swapchainColorSpace != m_swapchainColorSpace)
	{
		destroyPipelines();
		createPipelines(swapchainFormat, swapchainColorSpace);
	}
	createTargets(width, height);
}





void PostStack::destroyDefaultImages()
{
	if (!m_context)
		return;
	destroyImage(m_context->getAllocator(), m_context->getDevice(), m_defaultBlack);
	destroyImage(m_context->getAllocator(), m_context->getDevice(), m_defaultWhiteR8);
}

void PostStack::createDefaultImages(ImmediateCommands &imm)
{
	destroyDefaultImages();
	// 1×1 black HDR
	m_defaultBlack = createImage2D(m_context->getAllocator(), m_context->getDevice(), 1, 1, m_hdrFormat,
								   VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
								   VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE);
	// 1×1 white R8 (SSAO = 1)
	m_defaultWhiteR8 = createImage2D(m_context->getAllocator(), m_context->getDevice(), 1, 1, VK_FORMAT_R8_UNORM,
									 VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
									 VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE);

	// Clear via transfer (portable for R16F HDR and R8).
	imm.submitAndWait([&](VkCommandBuffer cmd) {
		vkbar::cmdTransitionColor(cmd, m_defaultBlack.image, VK_IMAGE_LAYOUT_UNDEFINED,
								  VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 0, VK_ACCESS_TRANSFER_WRITE_BIT,
								  VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT);
		vkbar::cmdTransitionColor(cmd, m_defaultWhiteR8.image, VK_IMAGE_LAYOUT_UNDEFINED,
								  VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 0, VK_ACCESS_TRANSFER_WRITE_BIT,
								  VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT);
		VkClearColorValue black{{0.f, 0.f, 0.f, 0.f}};
		VkClearColorValue white{{1.f, 1.f, 1.f, 1.f}};
		VkImageSubresourceRange r{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
		vkCmdClearColorImage(cmd, m_defaultBlack.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &black, 1, &r);
		vkCmdClearColorImage(cmd, m_defaultWhiteR8.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &white, 1, &r);
		vkbar::cmdTransitionColor(cmd, m_defaultBlack.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
								  VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_ACCESS_TRANSFER_WRITE_BIT,
								  VK_ACCESS_SHADER_READ_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
								  VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT);
		vkbar::cmdTransitionColor(cmd, m_defaultWhiteR8.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
								  VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_ACCESS_TRANSFER_WRITE_BIT,
								  VK_ACCESS_SHADER_READ_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
								  VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT);
	});
	for (PostCompositeSources &sources : m_lastCompositeSrc)
		sources = {true, true, true}; // force rewrite per frame
}

void PostStack::writeCompositeDescriptors(const PostCompositeSources &src,
									 uint32_t frameIndex)
{
	if (!m_context || frameIndex >= kFramesInFlight ||
		m_setComposite[frameIndex] == VK_NULL_HANDLE)
		return;
	VkImageView bloomView = src.bloomUseDefault ? m_defaultBlack.view : m_bloom[0].view;
	VkImageView godView = src.godRaysUseDefault ? m_defaultBlack.view : m_godRays.view;
	VkImageView ssaoView = src.ssaoUseDefault ? m_defaultWhiteR8.view : m_ssaoUp.view; // final AO
	VkImageView ssaoRawView = src.ssaoUseDefault ? m_defaultWhiteR8.view : m_ssao.view; // raw AO+normals
	VkDescriptorImageInfo imgs[6] = {
		{m_linearSampler, m_hdr.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
		{m_linearSampler, bloomView, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
		{m_linearSampler, godView, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
		{m_linearSampler, ssaoView, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
		{m_linearSampler, ssaoRawView, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
		{m_nearestSampler, m_sceneDepth.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
	};
	std::array<VkWriteDescriptorSet, 6> ws{};
	for (size_t i = 0; i < ws.size(); ++i)
	{
		ws[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
		ws[i].dstSet = m_setComposite[frameIndex];
		ws[i].dstBinding = static_cast<uint32_t>(i);
		ws[i].descriptorCount = 1;
		ws[i].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
		ws[i].pImageInfo = &imgs[i];
	}
	vkUpdateDescriptorSets(m_context->getDevice(), static_cast<uint32_t>(ws.size()), ws.data(), 0, nullptr);
	m_lastCompositeSrc[frameIndex] = src;
}


void PostStack::recordSsao(VkCommandBuffer cmd, const PostProcessSettings &settings, const glm::mat4 &projection,
						   VkGpuProfiler *profiler)
{
	constexpr VkPipelineStageFlags depthStages =
		VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
	constexpr VkAccessFlags depthAccess =
		VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
	if (!settings.ssaoEnabled)
	{
		vkbar::cmdTransitionDepth(cmd, m_sceneDepth.image, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
								  VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
								  VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT, depthAccess, depthStages, depthStages);
		// The lit shaders reference this image but do not read it.
		vkbar::cmdTransitionColor(cmd, m_ssaoUp.image, VK_IMAGE_LAYOUT_UNDEFINED,
								  VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, 0, VK_ACCESS_SHADER_READ_BIT,
								  VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT);
		return;
	}

	if (profiler)
		profiler->beginPass(cmd, GpuPass::Ssao);
	vkbar::cmdTransitionDepth(cmd, m_sceneDepth.image, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
							  VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
							  VK_ACCESS_SHADER_READ_BIT, depthStages, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT);
	const auto pass = [&](AllocatedImage &target, auto &&draw) {
		// The previous frame may still read the target.
		vkbar::cmdTransitionColor(cmd, target.image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
								  0, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
								  VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT);
		draw();
		vkbar::cmdTransitionColor(cmd, target.image, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
								  VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
								  VK_ACCESS_SHADER_READ_BIT, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
								  VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT);
	};
	const VkExtent2D full{m_width, m_height};
	const VkExtent2D half{std::max(1u, m_width / 2), std::max(1u, m_height / 2)};
	const glm::vec2 texel(1.f / static_cast<float>(m_width), 1.f / static_cast<float>(m_height));
	const glm::mat4 invProj = glm::inverse(projection);
	pass(m_ssao, [&] {
		SsaoPC pc{};
		pc.p0 = glm::vec4(texel, settings.ssaoRadius, 0.f); // w unused (shader reserves it)
		pc.p1 = glm::vec4(float(settings.ssaoDirections), float(settings.ssaoSteps), 0.f, 0.f);
		pc.invProj = invProj;
		fsDraw(cmd, m_ssaoPipe, m_ssaoLayout, m_setSsao, m_ssao.view, half, &pc, sizeof(pc));
	});
	// Depth-aware bilateral upsample to scene resolution.
	pass(m_ssaoUp, [&] {
		UpsamplePC pc{};
		pc.p0 = glm::vec4(texel, 0.f, 0.f);
		pc.invProj = invProj;
		fsDraw(cmd, m_ssaoUpPipe, m_ssaoUpPipeLayout, m_setSsaoUp, m_ssaoUp.view, full, &pc, sizeof(pc));
	});
	vkbar::cmdTransitionDepth(cmd, m_sceneDepth.image, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
							  VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL, 0, depthAccess,
							  VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, depthStages);
	if (profiler)
		profiler->endPass(cmd, GpuPass::Ssao);
}

void PostStack::recordPost(VkCommandBuffer cmd, VkImage swapchainImage, VkImageView swapchainView,
						   VkExtent2D extent, uint32_t frameIndex,
						   VkDescriptorSet frameSet0,
						   const PostProcessSettings &settings, const glm::vec2 &sunScreen,
						   float sunVisibility, float time, const glm::mat4 &projection,
						   float frameDt, VkGpuProfiler *profiler, bool linearUiTarget)
{
	// Scene/post internal targets live at sceneExt (may be scaled below the
	// display outputExt when renderScale < 1). Composite always renders 1:1
	// with sceneExt because it uses texelFetch on HDR/depth; FXAA or the CAS
	// upscaler brings m_ldr up to outputExt.
	const VkExtent2D sceneExt{m_width ? m_width : extent.width, m_height ? m_height : extent.height};
	const VkExtent2D outputExt = extent;
	const uint32_t hw = std::max(1u, sceneExt.width / 2);
	const uint32_t hh = std::max(1u, sceneExt.height / 2);
	const VkExtent2D half{hw, hh};

	// HDR + depth (and the legacy comparison mask when produced) → shader read
	vkbar::cmdTransitionColor(cmd, m_hdr.image, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
					VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT,
					VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT);
	if (settings.legacyRadialRays)
		vkbar::cmdTransitionColor(cmd, m_godSource.image, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
					VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT,
					VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT);
	vkbar::cmdTransitionDepth(cmd, m_sceneDepth.image, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
					VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT,
					VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT);

	// HDR luminance metering + exposure adaptation (issue #140). Meters the
	// raw scene HDR — before bloom/god-rays are added in composite — and
	// produces the exposure state the composite consumes.
	if (profiler)
		profiler->beginPass(cmd, GpuPass::Exposure);
	recordExposure(cmd, frameIndex, settings, frameDt);
	if (profiler)
		profiler->endPass(cmd, GpuPass::Exposure);

	// Bloom (skip when disabled)
	if (bloomActive(settings))
	{
		vkbar::cmdTransitionColor(cmd, m_bloom[0].image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
						0, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT);
		ExtractPC epc{};
		epc.bloomThreshold = settings.bloomThreshold;
		fsDraw(cmd, m_extractPipe, m_postLayout1, m_setExtract, m_bloom[0].view, half, &epc, sizeof(epc));
		vkbar::cmdTransitionColor(cmd, m_bloom[0].image, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
						VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT,
						VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT);

		// Down the chain, then back up (issue #570). Each upsample blends into
		// the level kept from the way down. Descriptors are fixed at resize.
		const int levels = std::clamp(settings.bloomBlurIterations, 1, kBloomLevels - 1);
		const auto filter = [&](int source, int target, VkPipeline pipe) {
			const auto &src = m_bloom[size_t(source)];
			auto &dst = m_bloom[size_t(target)];
			const bool up = target < source;
			vkbar::cmdTransitionColor(cmd, dst.image, up ? VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL : VK_IMAGE_LAYOUT_UNDEFINED,
				VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, 0,
				VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_COLOR_ATTACHMENT_READ_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
				VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT);
			BlurPC bpc{};
			bpc.data = glm::vec4(1.f / float(src.width), 1.f / float(src.height), 0.f, up ? 1.f : 0.f);
			fsDraw(cmd, pipe, m_postLayout1, m_setBlur[size_t(source)], dst.view, {dst.width, dst.height}, &bpc, sizeof(bpc),
				   VK_NULL_HANDLE, VK_NULL_HANDLE, up ? VK_ATTACHMENT_LOAD_OP_LOAD : VK_ATTACHMENT_LOAD_OP_DONT_CARE);
			vkbar::cmdTransitionColor(cmd, dst.image, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
				VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT,
				VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT);
		};
		for (int level = 0; level < levels; ++level)
			filter(level, level + 1, m_blurPipe);
		for (int level = levels; level > 0; --level)
			filter(level, level - 1, m_bloomUpPipe);
	}

	// Depth-aware god rays — composite samples only when this pass actually ran
	// (lighting::godRaysPassActive; never sample UNDEFINED/stale m_godRays at night).
	const bool godRaysProduced = !settings.underwater && (settings.legacyRadialRays || m_shaftPipe) &&
		lighting::godRaysPassActive(settings.godRaysEnabled, sunVisibility);
	if (godRaysProduced)
	{
		vkbar::cmdTransitionColor(cmd, m_godRays.image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
						0, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT);
		if (settings.legacyRadialRays)
		{
			GodPC gpc{};
			gpc.p0 = glm::vec4(sunScreen.x, sunScreen.y, settings.godRaysDensity, settings.godRaysWeight);
			gpc.p1 = glm::vec4(settings.godRaysDecay, settings.godRaysExposure, sunVisibility, time);
			gpc.p2 = glm::vec4(settings.godRaysDramaticBoost,
							   settings.godRaysDynamicBoostEnabled ? 1.f : 0.f,
							   settings.godRaysBoostPreview ? 1.f : 0.f,
							   settings.godRaysDepthOcclusion ? 1.f : 0.f);
			fsDraw(cmd, m_godRaysPipe, m_godLayout, m_setGodRays, m_godRays.view, half, &gpc, sizeof(gpc));
		}
		else
		{
			// 2x2 Bayer sub-step dithering spans 4 phases across each 2x2
			// half-res block (4/6/8 real samples per half-res pixel), keeping
			// Cinematic comfortably within the 0.05 ms post floor.
			const int steps = settings.qualityPreset == GraphicsQualityPreset::Cinematic ? 8 :
				settings.qualityPreset == GraphicsQualityPreset::High ? 6 : 4;
			ShaftPC spc{};
			spc.budget = glm::vec4(float(steps), sunVisibility, settings.godRaysExposure, 0.f);
			fsDraw(cmd, m_shaftPipe, m_shaftLayout, frameSet0, m_godRays.view, half,
				   &spc, sizeof(spc), m_sceneSet, m_setGodRays);
		}
		vkbar::cmdTransitionColor(cmd, m_godRays.image, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
						VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT,
						VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT);
	}

	// Composite — bind 1×1 defaults for skipped effects (no clear of half-res targets)
	const PostCompositeSources compositeSources =
		postCompositeSources(settings, godRaysProduced);
	if (frameIndex < kFramesInFlight &&
		compositeSources != m_lastCompositeSrc[frameIndex])
		writeCompositeDescriptors(compositeSources, frameIndex);

	// Composite + spatial AA / upscale (issue #143). With AA or renderScale < 1,
	// composite writes the tone-mapped/graded LDR into the scene-res sRGB-encoded
	// `m_ldr` target and either FXAA 3.11 or the lightweight CAS upscaler
	// renders the native-res swapchain from it. With AA off at native scale,
	// composite targets the swapchain directly (zero extra pass).
	const int ssaoDebugView = effectiveSsaoDebugView(settings);
	const bool aaEnabled = settings.fxaaEnabled && ssaoDebugView == 0 && settings.atmosphereDebug == 0;
	const bool needsUpscale = sceneExt.width != outputExt.width || sceneExt.height != outputExt.height;
	const bool useLdr = aaEnabled || needsUpscale;
	// The WSI acquire wait is at COLOR_ATTACHMENT_OUTPUT. The first swapchain
	// transition must have the same source stage to be chained to that wait.
	const auto outputStage = linearUiTarget ? VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT :
		VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
	vkbar::cmdTransitionColor(cmd, useLdr ? m_ldr.image : swapchainImage,
					VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
							0, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
							useLdr ? VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT : outputStage,
							VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT);
	CompPC cpc{};
	cpc.p0 = glm::vec4(settings.exposure, settings.bloomIntensity, settings.gamma,
					   static_cast<float>(settings.toneMapper));
	cpc.p1 = glm::vec4(bloomActive(settings) ? 1.f : 0.f,
					   0.f, // former in-composite FXAA flag (issue #143) — AA has its own pass
					   godRaysProduced ? 1.f : 0.f,
					   settings.postSaturation);
	cpc.p2 = glm::vec4(1.f / static_cast<float>(sceneExt.width),
					   1.f / static_cast<float>(sceneExt.height),
					   settings.postContrast,
					   0.f);
	cpc.p3 = glm::vec4(0.f,
					   settings.underwater ? 1.f : 0.f,
					   settings.underwaterStrength,
					   time);
	// encodeSrgb (p4.z): the swapchain needs a shader encode on the direct
	// UNORM path, and the LDR intermediate target ALWAYS stores encoded values
	// so FXAA / CAS sharpening operate on perceptual luma.
	cpc.p4 = glm::vec4(settings.filmGrain, settings.vignette,
					   ((m_swapchainRequiresSrgbEncode && !linearUiTarget) || useLdr) ? 1.0f : 0.0f,
					   static_cast<float>(ssaoDebugView));
	cpc.p5 = glm::vec4(autoExposureActive(settings) ? 1.0f : 0.0f, float(settings.atmosphereDebug), 0.f,
					   useLdr ? 0.f : 1.f); // w: this pass writes the final image, so it dithers
#ifdef FT_VOX_POST_FINITE_TEST_SPV
	if (m_injectNonFinitePost > 0)
		cpc.p5.z = static_cast<float>(m_injectNonFinitePost);
#endif
	// Camera-underwater medium transport (issue #144): local surface height
	// for the submersion blend, and the caustic quality tier from the preset
	// (Performance/Low off / Medium submerged / High both sides / Cinematic finer).
	cpc.p6 = glm::vec4(settings.underwaterSurfaceY,
					   settings.underwaterCaustics ? static_cast<float>(qualityTierIndex(settings.qualityPreset)) : 0.f, 0.f, 0.f);
	// Composite is timed as its own nested GpuPass inside Post (SSAO pattern)
	// so the underwater/composite cost is measurable separately. Set order:
	// frame set (FrameUBO) first, composite sources second.
	if (profiler)
		profiler->beginPass(cmd, GpuPass::Composite);
	if (useLdr)
		fsDraw(cmd, m_compositeLdrPipe, m_compositeLayout,
			   frameSet0, m_ldr.view, sceneExt,
			   &cpc, sizeof(cpc), m_setComposite[frameIndex % kFramesInFlight]);
	else
		fsDraw(cmd, linearUiTarget ? m_compositeUiPipe : m_compositePipe, m_compositeLayout,
			   frameSet0, swapchainView, outputExt,
			   &cpc, sizeof(cpc), m_setComposite[frameIndex % kFramesInFlight]);
	if (profiler)
		profiler->endPass(cmd, GpuPass::Composite);

	if (useLdr)
	{
		vkbar::cmdTransitionColor(cmd, m_ldr.image, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
						VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
						VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT,
						VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT);
		vkbar::cmdTransitionColor(cmd, swapchainImage, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
							0, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, outputStage, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT);
		const float decodeSrgbOut = (m_swapchainRequiresSrgbEncode && !linearUiTarget) ? 0.0f : 1.0f;
		if (aaEnabled && taaproto::g.taa && !needsUpscale)
		{
			if (profiler) profiler->beginPass(cmd, GpuPass::SpatialAA);
			const uint32_t i = m_taaIndex ^= 1u;
			if (m_taaFresh)
				vkbar::cmdTransitionColor(cmd, m_taa[1 - i].image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
					0, VK_ACCESS_SHADER_READ_BIT, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT);
			vkbar::cmdTransitionColor(cmd, m_taa[i].image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
				0, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT);
			struct { glm::mat4 m; glm::vec4 size, jitter; } tpc{taaproto::g.reproject,
				glm::vec4(1.f / float(sceneExt.width), 1.f / float(sceneExt.height), float(sceneExt.width), float(sceneExt.height)),
				glm::vec4(taaproto::g.jitter, (m_taaFresh || taaproto::g.reset) ? 1.f : 0.f, taaproto::g.alpha)};
			m_taaFresh = taaproto::g.reset = false;
			fsDraw(cmd, m_taaPipe, m_taaLayout, m_taaSets[i], m_taa[i].view, sceneExt, &tpc, sizeof(tpc));
			vkbar::cmdTransitionColor(cmd, m_taa[i].image, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
				VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT);
			FxaaPC upc{};
			upc.p0 = glm::vec4(1.f / float(sceneExt.width), 1.f / float(sceneExt.height), decodeSrgbOut, taaproto::g.sharpen);
			fsDraw(cmd, linearUiTarget ? m_upscaleUiPipe : m_upscalePipe, m_postLayout1, m_taaOut[i], swapchainView, outputExt, &upc, sizeof(upc));
			if (profiler) profiler->endPass(cmd, GpuPass::SpatialAA);
		}
		else if (aaEnabled)
		{
			// FXAA 3.11 spatial AA (issue #143), timed as its own GpuPass. When
			// sceneExt < outputExt, FXAA's linear sampling performs smooth
			// upscaling and edge-directed AA in a single pass.
			if (profiler)
				profiler->beginPass(cmd, GpuPass::SpatialAA);
			FxaaPC fpc{};
			fpc.p0 = glm::vec4(1.f / static_cast<float>(sceneExt.width),
							   1.f / static_cast<float>(sceneExt.height),
							   decodeSrgbOut,
							   settings.fxaaLegacyKernel ? 1.f : 0.f);
			fsDraw(cmd, linearUiTarget ? m_fxaaUiPipe : m_fxaaPipe, m_postLayout1, m_setFxaa, swapchainView, outputExt,
				   &fpc, sizeof(fpc));
			if (profiler)
				profiler->endPass(cmd, GpuPass::SpatialAA);
		}
		else
		{
			// Lightweight CAS-sharpened upscale when renderScale < 1 and AA is off.
			const float sharpen = (ssaoDebugView == 0 && settings.atmosphereDebug == 0) ? 0.35f : 0.0f;
			FxaaPC upc{};
			upc.p0 = glm::vec4(1.f / static_cast<float>(sceneExt.width),
							   1.f / static_cast<float>(sceneExt.height),
							   decodeSrgbOut,
							   sharpen);
			fsDraw(cmd, linearUiTarget ? m_upscaleUiPipe : m_upscalePipe, m_postLayout1, m_setFxaa, swapchainView, outputExt,
				   &upc, sizeof(upc));
		}
	}
}


// --- Auto exposure (issue #140) -------------------------------------------

bool PostStack::autoExposureActive(const PostProcessSettings &settings) const
{
	// Without fragment SSBO stores there is no adaptation state: fall back to
	// the deterministic manual path instead of failing device creation.
	return settings.autoExposureEnabled && m_context->fragmentStoresAndAtomics();
}

void PostStack::createExposureBuffers()
{
	// ONE shared adaptation history: the temporal state is a single logical
	// value, not a per-frame-in-flight one. Vulkan does not guarantee in-order
	// same-queue submission execution: cross-submission ordering relies on the
	// VkFrameContext m_prevFrameDone semaphore chain plus the pre-adapt buffer
	// barrier (see recordExposure). The per-frame-in-flight snapshots are
	// CPU-visible copies for the debug UI, read after that slot's fence has
	// been waited. All buffers persist across swapchain resize - the metering
	// chain has a fixed resolution, so adaptation survives resize by design.
	auto createStateBuffer = [&] {
		AllocatedBuffer buf = createBuffer(m_context->getAllocator(),
										   sizeof(autoexposure::ExposureGpuState),
										   VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
										   VMA_MEMORY_USAGE_AUTO,
										   VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT |
											   VMA_ALLOCATION_CREATE_MAPPED_BIT);
		void *mapped = buf.info.pMappedData ? buf.info.pMappedData : mapBuffer(m_context->getAllocator(), buf);
		const autoexposure::ExposureGpuState initial{}; // adaptedExposure = manual default
		std::memcpy(mapped, &initial, sizeof(initial));
		return buf;
	};
	m_exposureHistory = createStateBuffer();
	for (AllocatedBuffer &buf : m_exposureSnapshot)
		buf = createStateBuffer();
	m_forceSeed = true;

	// Composite sets bind the (persistent) history buffer once. Binding 6
	// since the underwater scene-depth sampler took binding 5 (issue #144);
	// it stays the same single shared history the adapt pass writes.
	for (uint32_t frame = 0; frame < kFramesInFlight; ++frame)
	{
		VkDescriptorBufferInfo bi{m_exposureHistory.buffer, 0, sizeof(autoexposure::ExposureGpuState)};
		VkWriteDescriptorSet w{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
		w.dstSet = m_setComposite[frame];
		w.dstBinding = 6;
		w.descriptorCount = 1;
		w.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
		w.pBufferInfo = &bi;
		vkUpdateDescriptorSets(m_context->getDevice(), 1, &w, 0, nullptr);
	}
}

void PostStack::destroyExposureBuffers()
{
	if (!m_context)
		return;
	if (m_exposureHistory.buffer)
		destroyBuffer(m_context->getAllocator(), m_exposureHistory);
	for (AllocatedBuffer &buf : m_exposureSnapshot)
	{
		if (buf.buffer)
			destroyBuffer(m_context->getAllocator(), buf);
	}
}

void PostStack::writeExposureDescriptors()
{
	for (uint32_t frame = 0; frame < kFramesInFlight; ++frame)
	{
		VkDescriptorImageInfo ii{m_nearestSampler, m_lum[2].view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
		VkDescriptorBufferInfo history{m_exposureHistory.buffer, 0, sizeof(autoexposure::ExposureGpuState)};
		VkDescriptorBufferInfo snapshot{m_exposureSnapshot[frame].buffer, 0, sizeof(autoexposure::ExposureGpuState)};
		VkWriteDescriptorSet ws[3]{};
		const VkDescriptorType types[3] = {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
										   VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
										   VK_DESCRIPTOR_TYPE_STORAGE_BUFFER};
		VkDescriptorBufferInfo *infos[3] = {nullptr, &history, &snapshot};
		for (int i = 0; i < 3; ++i)
		{
			ws[i] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
			ws[i].dstSet = m_exposureSets[frame];
			ws[i].dstBinding = static_cast<uint32_t>(i);
			ws[i].descriptorCount = 1;
			ws[i].descriptorType = types[i];
			ws[i].pImageInfo = i == 0 ? &ii : nullptr;
			ws[i].pBufferInfo = infos[i];
		}
		vkUpdateDescriptorSets(m_context->getDevice(), 3, ws, 0, nullptr);
	}
}

void PostStack::fsDraw(VkCommandBuffer cmd, VkPipeline pipe, VkPipelineLayout layout,
					   VkDescriptorSet set, VkImageView outView, VkExtent2D outExt,
					   const void *pc, uint32_t pcSize, VkDescriptorSet set1, VkDescriptorSet set2,
					   VkAttachmentLoadOp load)
{
	const auto beginRendering = beginR();
	const auto endRendering = endR();
	VkRenderingAttachmentInfo ca{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
	ca.imageView = outView;
	ca.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
	// DONT_CARE (review §4.6): every fullscreen pass writes every pixel of
	// its render area, so the old CLEAR paid a redundant clear pass per
	// post-pass (~10/frame). The bloom upsample blends, so it loads.
	ca.loadOp = load;
	ca.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
	ca.clearValue.color = {{0, 0, 0, 0}};
	VkRenderingInfo ri{VK_STRUCTURE_TYPE_RENDERING_INFO};
	ri.renderArea = {{0, 0}, outExt};
	ri.layerCount = 1;
	ri.colorAttachmentCount = 1;
	ri.pColorAttachments = &ca;
	beginRendering(cmd, &ri);
	VkViewport vport{0, 0, (float)outExt.width, (float)outExt.height, 0, 1};
	VkRect2D sc{{0, 0}, outExt};
	vkCmdSetViewport(cmd, 0, 1, &vport);
	vkCmdSetScissor(cmd, 0, 1, &sc);
	vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipe);
	const VkDescriptorSet sets[] = {set, set1, set2};
	const uint32_t count = set2 ? 3u : set1 ? 2u : 1u;
	vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, layout, 0, count, sets, 0, nullptr);
	if (pc && pcSize)
		vkCmdPushConstants(cmd, layout, VK_SHADER_STAGE_FRAGMENT_BIT, 0, pcSize, pc);
	VkDeviceSize off = 0;
	vkCmdBindVertexBuffers(cmd, 0, 1, &m_quadVBO.buffer, &off);
	vkCmdDraw(cmd, 6, 1, 0, 0);
	endRendering(cmd);
}

void PostStack::recordExposure(VkCommandBuffer cmd, uint32_t frameIndex,
							   const PostProcessSettings &settings, float frameDt,
							   bool probeOnly)
{
	if (frameIndex >= kFramesInFlight)
		return;

	const bool useAuto = autoExposureActive(settings);
	bool seed = false;
	if (!probeOnly)
	{
		seed = m_forceSeed || (useAuto && !m_lastAutoEnabled);
		m_forceSeed = false;
		m_lastAutoEnabled = useAuto;
	}
	if (!useAuto)
		return;

	// Long stalls (window drag, debugger break) must not slew the adaptation.
	const float dt = probeOnly ? 0.0f : std::clamp(frameDt, 0.0f, 0.1f);

	// HDR -> 64x64 -> 16x16 -> 4x4 log-luminance reduction. m_setExtract
	// already binds the HDR scene target; m_lum views feed the next stages.
	// Only the first stage converts luminance to log2; later stages average
	// the already-converted .r channel.
	const VkExtent2D sizes[3] = {{64, 64}, {16, 16}, {4, 4}};
	VkDescriptorSet srcSets[3] = {m_setExtract, m_setLumSrc[0], m_setLumSrc[1]};
	for (int i = 0; i < 3; ++i)
	{
		vkbar::cmdTransitionColor(cmd, m_lum[i].image, VK_IMAGE_LAYOUT_UNDEFINED,
								  VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
								  0, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
								  VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT);
		DownPC dpc{};
		dpc.stepUV = glm::vec4(1.f / float(sizes[i].width), 1.f / float(sizes[i].height), 0.f, 0.f);
		dpc.params = glm::vec4(i == 0 ? 0.f : 1.f, 0.f, 0.f, 0.f);
		fsDraw(cmd, m_downsamplePipe, m_postLayout1, srcSets[i], m_lum[i].view, sizes[i],
			   &dpc, sizeof(dpc));
		vkbar::cmdTransitionColor(cmd, m_lum[i].image, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
								  VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
								  VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT,
								  VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT);
	}

	// The history buffer was last written by the previous submission. Vulkan
	// does NOT guarantee in-order execution of submissions on one queue
	// (review M1): the cross-submission dependency is provided by the
	// frame-chain semaphore in VkFrameContext (each submit waits on the
	// previous one at TOP_OF_PIPE). Given that execution dependency, this
	// barrier supplies the MEMORY dependency for the read below and for the
	// read-modify-write the adapt pass performs.
	VkBufferMemoryBarrier pre{VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER};
	pre.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
	pre.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
	pre.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
	pre.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
	pre.buffer = m_exposureHistory.buffer;
	pre.offset = 0;
	pre.size = sizeof(autoexposure::ExposureGpuState);
	vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
						 VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0, nullptr, 1, &pre, 0, nullptr);

	// Adaptation: 4x4 meter -> target -> temporal adaptation -> history +
	// snapshot SSBOs (+1x1 R32F debug target carrying the same values).
	vkbar::cmdTransitionColor(cmd, m_lum1.image, VK_IMAGE_LAYOUT_UNDEFINED,
							  VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
							  0, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
							  VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT);
	AdaptPC apc{};
	apc.p0 = glm::vec4(dt, settings.autoExposureSpeedUp, settings.autoExposureSpeedDown, seed ? 1.f : 0.f);
	apc.p1 = glm::vec4(settings.exposure, settings.autoExposureMiddleGrey,
					   settings.exposureCompensation, settings.autoExposureMinEv);
	apc.p2 = glm::vec4(settings.autoExposureMaxEv, probeOnly ? 1.f : 0.f, 0.f, 0.f);
	fsDraw(cmd, m_adaptPipe, m_exposureLayout, m_exposureSets[frameIndex], m_lum1.view, {1, 1},
		   &apc, sizeof(apc));
	vkbar::cmdTransitionColor(cmd, m_lum1.image, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
							  VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
							  VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT,
							  VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT);

	// History + snapshot writes (adaptation) -> shader reads (composite and
	// the next frame's adaptation).
	VkBufferMemoryBarrier post[2]{};
	for (int i = 0; i < 2; ++i)
	{
		post[i] = {VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER};
		post[i].srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
		post[i].dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
		post[i].srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
		post[i].dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
		post[i].size = sizeof(autoexposure::ExposureGpuState);
	}
	post[0].buffer = m_exposureHistory.buffer;
	post[1].buffer = m_exposureSnapshot[frameIndex].buffer;
	vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
						 VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0, nullptr, 2, post, 0, nullptr);
}

void PostStack::refreshExposureReadout(uint32_t frameIndex)
{
	// On-demand debug readback (issue #140: no per-frame GPU->CPU traffic).
	// Call only after the frame slot's fence has been waited (beginFrame, or
	// a synchronous tooling submit), ideally throttled - see GameUI.
	if (frameIndex >= kFramesInFlight)
		return;
	AllocatedBuffer &snapshot = m_exposureSnapshot[frameIndex];
	if (!snapshot.buffer)
		return;
	if (void *mapped = snapshot.info.pMappedData)
	{
		vmaInvalidateAllocation(m_context->getAllocator(), snapshot.allocation, 0, VK_WHOLE_SIZE);
		std::memcpy(&m_exposureReadout, mapped, sizeof(m_exposureReadout));
	}
}

void PostStack::recordExposureProbe(VkCommandBuffer cmd, uint32_t frameIndex,
									const PostProcessSettings &settings)
{
	// Strict no-op for persistent history and CPU seed tracking (issue #488):
	// only metered/target/clamp snapshot outputs are refreshed.
	recordExposure(cmd, frameIndex, settings, 0.0f, /*probeOnly=*/true);
}
