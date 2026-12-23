// Regression test for issue #156: PostStack::resize() with a CHANGED swapchain
// {format, color space} destroys and recreates the fullscreen post pipelines.
// The descriptor set layouts, the descriptor pool/sets and the pipeline
// layouts are format-independent and must stay alive for the whole PostStack
// lifetime — before the fix, destroyPipelines() also destroyed the pipeline
// layouts while createPipelines() skipped their recreation (its guard keyed
// on the still-alive m_postSetLayout), so every rebuilt pipeline referenced a
// null layout (validation errors / crash at first bind).
//
// The test drives PostStack directly through the full pass chain (exposure →
// SSAO → bloom → god rays → composite → FXAA):
//   A (initial pair) → B (different supported pair) → A → extent-only resize
// renders real frames at every step into format-matched offscreen targets and
// REQUIRES the Vulkan validation layer: it runs only when Khronos validation
// is active and fails unless the layer stays silent through rendering AND the
// full teardown.
//
// Exit codes: 0 = pass, 1 = failure, 77 = environment skip (no Vulkan device,
// no second supported {format, color space} pair, or no validation layer).

#include "Renderer/PostStack.hpp"
#include "Renderer/WaterPass.hpp"
#include "Renderer/ScenePipelineKey.hpp"
#include "Renderer/FrameUBO.hpp"
#include "Renderer/ColorSpace.hpp"
#include "Vulkan/ImageBarrier.hpp"
#include "Vulkan/VkBuffer.hpp"
#include "Vulkan/VkImage.hpp"
#include "Vulkan/VkLoadLibrary.hpp"
#include "Vulkan/VkSwapchain.hpp"

#include <SDL3/SDL.h>
#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <string>
#include <utility>
#include <vector>

namespace
{
// #388: a change in any one input must invalidate the scene batch.
constexpr ScenePipelineKey kScene{VK_FORMAT_R16G16B16A16_SFLOAT, VK_FORMAT_D32_SFLOAT,
								  VK_FORMAT_B8G8R8A8_SRGB, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR};
static_assert(kScene == ScenePipelineKey{kScene.hdr, kScene.depth, kScene.output, kScene.colorSpace});
static_assert(kScene != ScenePipelineKey{VK_FORMAT_R32G32B32A32_SFLOAT, kScene.depth, kScene.output, kScene.colorSpace});
static_assert(kScene != ScenePipelineKey{kScene.hdr, VK_FORMAT_D16_UNORM, kScene.output, kScene.colorSpace});
static_assert(kScene != ScenePipelineKey{kScene.hdr, kScene.depth, VK_FORMAT_R8G8B8A8_SRGB, kScene.colorSpace});
static_assert(kScene != ScenePipelineKey{kScene.hdr, kScene.depth, kScene.output, VK_COLOR_SPACE_HDR10_ST2084_EXT});

constexpr uint32_t kW = 320;
constexpr uint32_t kH = 240;
constexpr uint32_t kBigW = kW * 2;
constexpr uint32_t kBigH = kH * 2;

/// Minimal stand-in for WorldRenderer's set0: FrameUBO x2 + draw-data SSBO.
/// The composite pass only reads binding 0 (frame.projection for the
/// underwater transport), but the set must be fully populated for
/// validation-clean binds against the composite pipeline layout.
struct FrameSet
{
	VkDescriptorSetLayout layout{VK_NULL_HANDLE};
	VkDescriptorPool pool{VK_NULL_HANDLE};
	VkDescriptorSet set{VK_NULL_HANDLE};
	AllocatedBuffer ubo0{};
	AllocatedBuffer ubo1{};
	AllocatedBuffer draws{};
};

FrameSet createFrameSet(VkContext &context)
{
	VkDevice device = context.getDevice();
	FrameSet fs{};

	std::array<VkDescriptorSetLayoutBinding, 3> bindings{};
	bindings[0] = {0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1,
				   VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
	bindings[1] = {1, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1,
				   VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
	bindings[2] = {2, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_VERTEX_BIT, nullptr};
	VkDescriptorSetLayoutCreateInfo li{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
	li.bindingCount = static_cast<uint32_t>(bindings.size());
	li.pBindings = bindings.data();
	if (vkCreateDescriptorSetLayout(device, &li, nullptr, &fs.layout) != VK_SUCCESS)
		throw std::runtime_error("frame set layout failed");

	std::array<VkDescriptorPoolSize, 2> ps{
		{{VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 2}, {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1}}};
	VkDescriptorPoolCreateInfo pi{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
	pi.poolSizeCount = 2;
	pi.pPoolSizes = ps.data();
	pi.maxSets = 1;
	if (vkCreateDescriptorPool(device, &pi, nullptr, &fs.pool) != VK_SUCCESS)
		throw std::runtime_error("frame set pool failed");
	VkDescriptorSetAllocateInfo ai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
	ai.descriptorPool = fs.pool;
	ai.descriptorSetCount = 1;
	ai.pSetLayouts = &fs.layout;
	if (vkAllocateDescriptorSets(device, &ai, &fs.set) != VK_SUCCESS)
		throw std::runtime_error("frame set alloc failed");

	auto makeBuffer = [&](VkDeviceSize size, VkBufferUsageFlags usage) {
		return createBuffer(context.getAllocator(), size, usage, VMA_MEMORY_USAGE_AUTO,
							VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT |
								VMA_ALLOCATION_CREATE_MAPPED_BIT);
	};
	fs.ubo0 = makeBuffer(sizeof(FrameUBO), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT);
	fs.ubo1 = makeBuffer(sizeof(FrameUBO), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT);
	fs.draws = makeBuffer(256, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);

	// Neutral frame state: identity transforms, no underwater, no fog.
	FrameUBO frame{};
	frame.view = glm::mat4(1.f);
	frame.projection = glm::mat4(1.f);
	std::memcpy(fs.ubo0.info.pMappedData, &frame, sizeof(frame));
	std::memcpy(fs.ubo1.info.pMappedData, &frame, sizeof(frame));
	std::memset(fs.draws.info.pMappedData, 0, 256);

	VkDescriptorBufferInfo b0{fs.ubo0.buffer, 0, sizeof(FrameUBO)};
	VkDescriptorBufferInfo b1{fs.ubo1.buffer, 0, sizeof(FrameUBO)};
	VkDescriptorBufferInfo b2{fs.draws.buffer, 0, VK_WHOLE_SIZE};
	const VkDescriptorType types[3] = {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
									   VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
									   VK_DESCRIPTOR_TYPE_STORAGE_BUFFER};
	VkDescriptorBufferInfo *infos[3] = {&b0, &b1, &b2};
	std::array<VkWriteDescriptorSet, 3> ws{};
	for (int i = 0; i < 3; ++i)
	{
		ws[i] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
		ws[i].dstSet = fs.set;
		ws[i].dstBinding = static_cast<uint32_t>(i);
		ws[i].descriptorCount = 1;
		ws[i].descriptorType = types[i];
		ws[i].pBufferInfo = infos[i];
	}
	vkUpdateDescriptorSets(device, 3, ws.data(), 0, nullptr);
	return fs;
}

void destroyFrameSet(VkContext &context, FrameSet &fs)
{
	if (fs.ubo0.buffer)
		destroyBuffer(context.getAllocator(), fs.ubo0);
	if (fs.ubo1.buffer)
		destroyBuffer(context.getAllocator(), fs.ubo1);
	if (fs.draws.buffer)
		destroyBuffer(context.getAllocator(), fs.draws);
	if (fs.pool)
		vkDestroyDescriptorPool(context.getDevice(), fs.pool, nullptr);
	if (fs.layout)
		vkDestroyDescriptorSetLayout(context.getDevice(), fs.layout, nullptr);
	fs = {};
}

/// Stand-in scene descriptor set (set 1, binding 1 = 1x1x3 shadow array
/// comparison sampler) so PostResizeFormats also exercises m_shaftPipe
/// creation, recording and resize recreation.
struct SceneSet
{
	VkDescriptorSetLayout layout{VK_NULL_HANDLE};
	VkDescriptorPool pool{VK_NULL_HANDLE};
	VkDescriptorSet set{VK_NULL_HANDLE};
	VkSampler shadowSampler{VK_NULL_HANDLE};
	AllocatedImage shadowArray{};
};

SceneSet createSceneSet(VkContext &context, ImmediateCommands &imm)
{
	SceneSet ss{};
	VkDevice device = context.getDevice();

	ss.shadowArray = createImage2DArray(
		context.getAllocator(), device, 1, 1, 3, VK_FORMAT_D32_SFLOAT,
		VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
		VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE, VK_IMAGE_ASPECT_DEPTH_BIT);

	imm.submitAndWait([&](VkCommandBuffer cmd) {
		VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
		b.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
		b.newLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL;
		b.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
		b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
		b.image = ss.shadowArray.image;
		b.subresourceRange = {VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, 0, 3};
		b.srcAccessMask = 0;
		b.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
		vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
							 VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0, nullptr, 0, nullptr, 1, &b);
	});

	VkSamplerCreateInfo si{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
	si.magFilter = si.minFilter = VK_FILTER_LINEAR;
	si.addressModeU = si.addressModeV = si.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER;
	si.borderColor = VK_BORDER_COLOR_FLOAT_OPAQUE_WHITE;
	si.compareEnable = VK_TRUE;
	si.compareOp = VK_COMPARE_OP_LESS_OR_EQUAL;
	if (vkCreateSampler(device, &si, nullptr, &ss.shadowSampler) != VK_SUCCESS)
		throw std::runtime_error("test shadow sampler failed");

	VkDescriptorSetLayoutBinding b{};
	b.binding = 1;
	b.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
	b.descriptorCount = 1;
	b.stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
	VkDescriptorSetLayoutCreateInfo lci{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
	lci.bindingCount = 1;
	lci.pBindings = &b;
	if (vkCreateDescriptorSetLayout(device, &lci, nullptr, &ss.layout) != VK_SUCCESS)
		throw std::runtime_error("test scene layout failed");

	VkDescriptorPoolSize ps{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1};
	VkDescriptorPoolCreateInfo pci{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
	pci.maxSets = 1;
	pci.poolSizeCount = 1;
	pci.pPoolSizes = &ps;
	if (vkCreateDescriptorPool(device, &pci, nullptr, &ss.pool) != VK_SUCCESS)
		throw std::runtime_error("test scene pool failed");

	VkDescriptorSetAllocateInfo ai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
	ai.descriptorPool = ss.pool;
	ai.descriptorSetCount = 1;
	ai.pSetLayouts = &ss.layout;
	if (vkAllocateDescriptorSets(device, &ai, &ss.set) != VK_SUCCESS)
		throw std::runtime_error("test scene set failed");

	VkDescriptorImageInfo di{ss.shadowSampler, ss.shadowArray.view, VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL};
	VkWriteDescriptorSet w{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
	w.dstSet = ss.set;
	w.dstBinding = 1;
	w.descriptorCount = 1;
	w.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
	w.pImageInfo = &di;
	vkUpdateDescriptorSets(device, 1, &w, 0, nullptr);
	return ss;
}

void destroySceneSet(VkContext &context, SceneSet &ss)
{
	if (ss.shadowArray.image)
		destroyImage(context.getAllocator(), context.getDevice(), ss.shadowArray);
	if (ss.shadowSampler)
		vkDestroySampler(context.getDevice(), ss.shadowSampler, nullptr);
	if (ss.pool)
		vkDestroyDescriptorPool(context.getDevice(), ss.pool, nullptr);
	if (ss.layout)
		vkDestroyDescriptorSetLayout(context.getDevice(), ss.layout, nullptr);
	ss = {};
}

/// Surface {format, color space} pairs the SDR post pipeline supports
/// (strict allowlist, Renderer/ColorSpace.hpp).
std::vector<VkSurfaceFormatKHR> supportedOutputPairs(VkContext &context)
{
	const SwapchainSupportDetails support =
		VkSwapchain::querySupport(context.getPhysicalDevice(), context.getSurface());
	std::vector<VkSurfaceFormatKHR> out;
	for (const VkSurfaceFormatKHR &f : support.formats)
	{
		if (colorspace::classifyOutputTransfer(f.format, f.colorSpace) !=
			colorspace::OutputTransfer::Unsupported)
			out.push_back(f);
	}
	return out;
}

/// Mean normalized RGB of a color-attachment image, via transfer readback.
/// Leaves the image in TRANSFER_SRC_OPTIMAL (it is discarded afterwards).
/// The GPU write is made visible to the CPU with vmaInvalidateAllocation
/// before any read of the mapped memory (correct for coherent and
/// non-coherent HOST memory alike).
double meanBrightness(VkContext &context, ImmediateCommands &imm,
					  AllocatedImage &img, uint32_t w, uint32_t h,
					  AllocatedBuffer &readback, size_t *badAlpha = nullptr)
{
	imm.submitAndWait([&](VkCommandBuffer cmd) {
		vkbar::cmdTransitionColor(cmd, img.image,
								  VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
								  VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
								  VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT,
								  VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
								  VK_PIPELINE_STAGE_TRANSFER_BIT);
		VkBufferImageCopy region{};
		region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
		region.imageExtent = {w, h, 1};
		vkCmdCopyImageToBuffer(cmd, img.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
							   readback.buffer, 1, &region);
	});
	if (!readback.info.pMappedData)
		return -1.0;
	vmaInvalidateAllocation(context.getAllocator(), readback.allocation, 0, VK_WHOLE_SIZE);
	const uint8_t *px = static_cast<const uint8_t *>(readback.info.pMappedData);
	double sum = 0.0;
	const size_t texels = size_t(w) * h;
	for (size_t i = 0; i < texels; ++i)
	{
		sum += (px[i * 4 + 0] + px[i * 4 + 1] + px[i * 4 + 2]) / (3.0 * 255.0);
		if (badAlpha && px[i * 4 + 3] != 255)
			++*badAlpha;
	}
	return sum / double(texels);
}

} // namespace

int main(int argc, char **argv)
{
	// Keep the resize regression on the retail shader; #406 runs separately.
	const bool finiteProbe = argc == 2 && std::strcmp(argv[1], "--finite-probe") == 0;
	// Issue #568: checks pixels, so it also runs without the validation layer.
	const bool ditherCheck = argc == 2 && std::strcmp(argv[1], "--output-dither") == 0;
	// Single failure ledger: every FAIL: message increments it, so the exit
	// code always reflects what was printed (a FAIL: can never coexist with
	// an OK).
	int failures = 0;
	auto failTest = [&](const std::string &msg) {
		std::cerr << "FAIL: " << msg << '\n';
		++failures;
	};

	bool sdlUp = false, libraryUp = false, deviceUp = false;
	SDL_Window *window = nullptr;
	VkContext context;
	ImmediateCommands imm;
	PostStack post;
	FrameSet frameSet{};
	SceneSet sceneSet{};
	AllocatedImage imgA{}, imgB{}, imgBig{};
	AllocatedBuffer readback{};

	auto teardown = [&]() {
		if (deviceUp)
		{
			context.waitIdle();
			post.shutdown();
			for (AllocatedImage *img : {&imgA, &imgB, &imgBig})
				if (img->image)
					destroyImage(context.getAllocator(), context.getDevice(), *img);
			if (readback.buffer)
				destroyBuffer(context.getAllocator(), readback);
			destroySceneSet(context, sceneSet);
			destroyFrameSet(context, frameSet);
			imm.shutdown();
			deviceUp = false;
		}
		// Always destroy any partially initialized Vulkan context before
		// unloading the shared library: VkContext::shutdown() is null-guarded,
		// so this is a no-op when init() never ran and cleans up instance/
		// surface when init() threw halfway (issue #163 review).
		context.shutdown();

		if (window)
		{
			SDL_DestroyWindow(window);
			window = nullptr;
		}
		if (libraryUp)
		{
			SDL_Vulkan_UnloadLibrary();
			libraryUp = false;
		}
		if (sdlUp)
		{
			SDL_Quit();
			sdlUp = false;
		}
	};
	auto skip = [&](const std::string &why) {
		teardown();
		std::cout << "SKIP: " << why << "\n";
		return 77;
	};

	if (!SDL_Init(SDL_INIT_VIDEO))
		return skip(std::string("SDL video init failed: ") + SDL_GetError());
	sdlUp = true;
	if (!loadVulkanLibrary(&std::cout))
		return skip("no Vulkan loader available");
	libraryUp = true;
	window = SDL_CreateWindow("ft_vox post resize test", kW, kH,
							  SDL_WINDOW_VULKAN | SDL_WINDOW_HIDDEN);
	if (!window)
		return skip(std::string("window creation failed: ") + SDL_GetError());
	try
	{
		context.init(window);
	}
	catch (const std::exception &e)
	{
		return skip(std::string("Vulkan device unavailable (") + e.what() + ")");
	}
	deviceUp = true;
	// The whole point of this test is a SILENT validation layer across the
	// destroy/recreate path — without the layer it loses its value, so skip
	// instead of reporting a hollow "pass" (FT_VOX_VALIDATION=1 requests the
	// layer, but does not guarantee it is installed).
	if (!context.isValidationEnabled() && !ditherCheck)
		return skip("PostResizeFormats requires the Khronos validation layer");

	try
	{
		imm.init(context);
		std::cout << "Device: " << context.getDeviceProperties().deviceName
				  << " (validation=yes"
				  << ", fragmentStoresAndAtomics=" << context.fragmentStoresAndAtomics() << ")\n";

		// --- Pair selection: A = initial, B = a DIFFERENT supported pair ----
		const std::vector<VkSurfaceFormatKHR> supported = supportedOutputPairs(context);
		if (supported.empty())
			return skip("surface exposes no SDR-supported {format, color space} pair");
		VkSurfaceFormatKHR pairA = supported.front();
		for (const VkSurfaceFormatKHR &f : supported)
			if (colorspace::classifyOutputTransfer(f.format, f.colorSpace) ==
				colorspace::OutputTransfer::HardwareSrgb)
			{
				pairA = f;
				break;
			}
		VkSurfaceFormatKHR pairB{};
		bool haveB = false;
		for (const VkSurfaceFormatKHR &f : supported)
		{
			if (f.format == pairA.format && f.colorSpace == pairA.colorSpace)
				continue;
			if (!haveB || f.format != pairB.format)
				pairB = f; // prefer an actual format change over color-space-only
			haveB = true;
		}
		if (!haveB && !finiteProbe)
			return skip("surface exposes only one supported {format, color space} pair");
		if (!haveB)
			pairB = pairA; // The finite probe needs only one color format.
		std::cout << "Pairs: A=" << pairA.format << "/" << pairA.colorSpace
				  << " B=" << pairB.format << "/" << pairB.colorSpace << "\n";

		// --- Stand-ins: frame + scene sets + format-matched offscreen outputs -
		frameSet = createFrameSet(context);
		sceneSet = createSceneSet(context, imm);
		auto makeOutput = [&](uint32_t w, uint32_t h, VkFormat fmt) {
			return createImage2D(context.getAllocator(), context.getDevice(), w, h, fmt,
								 VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT);
		};
		imgA = makeOutput(kW, kH, pairA.format);
		imgB = makeOutput(kW, kH, pairB.format);
		imgBig = makeOutput(kBigW, kBigH, pairA.format);
		readback = createBuffer(context.getAllocator(), size_t(kBigW) * kBigH * 4,
								VK_BUFFER_USAGE_TRANSFER_DST_BIT, VMA_MEMORY_USAGE_AUTO,
								VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT |
									VMA_ALLOCATION_CREATE_MAPPED_BIT);

		// --- PostStack on pair A, full post frames (including shafts) -------
		if (finiteProbe)
			post.injectNonFinitePost(0);
		post.init(context, imm, frameSet.layout, pairA.format, pairA.colorSpace, kW, kH,
				  sceneSet.layout, sceneSet.set);

		// Every recorded output state must match the requested pair; returns
		// false so callers can treat a mismatch as fatal for the sequence.
		auto requireState = [&](const char *when, VkFormat fmt, VkColorSpaceKHR cs,
								colorspace::OutputTransfer transfer) {
			if (post.swapchainFormat() == fmt && post.swapchainColorSpace() == cs &&
				post.outputTransfer() == transfer &&
				post.swapchainRequiresSrgbEncode() ==
					(transfer == colorspace::OutputTransfer::ShaderSrgb))
				return true;
			failTest(std::string(when) + ": PostStack output state mismatch");
			return false;
		};
		if (!requireState("after init", pairA.format, pairA.colorSpace,
						  colorspace::classifyOutputTransfer(pairA.format, pairA.colorSpace)))
			throw std::runtime_error("init must record the requested swapchain format/color space");

		PostProcessSettings settings{}; // bloom/SSAO/god rays/FXAA/auto-exposure on
		const glm::vec2 sunScreen{0.5f, 0.35f};
		glm::mat4 projection =
			glm::perspective(glm::radians(70.f), float(kW) / float(kH), 0.1f, 1000.f);
		uint32_t frameSlot = 0;
		// First frame of each target batch seeds the scene targets with valid
		// content; every later frame re-enters with them in
		// SHADER_READ_ONLY_OPTIMAL, exactly as the production pass graph
		// leaves them.
		bool sceneFresh = true;
		enum class DepthEdge { None, Right, Bottom, Corner };
		auto recordFrame = [&](AllocatedImage &out, VkExtent2D extent, DepthEdge edge = DepthEdge::None) {
			imm.submitAndWait([&](VkCommandBuffer cmd) {
				const bool fresh = sceneFresh;
				sceneFresh = false;
				const VkImageLayout sceneLayout = fresh ? VK_IMAGE_LAYOUT_UNDEFINED
														: VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
				const VkPipelineStageFlags srcStage = fresh
														  ? VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT
														  : VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
				const VkAccessFlags srcAccess = fresh ? VK_ACCESS_NONE
													  : VK_ACCESS_SHADER_READ_BIT;
				for (VkImage image : {post.hdrColor().image, post.indirectDiffuse().image, post.godSource().image})
				{
					// Match SkyPass: only the legacy path produces a radial mask.
					// Production frames never transition or clear that image.
					if (!settings.legacyRadialRays && image == post.godSource().image)
						continue;
					vkbar::cmdTransitionColor(cmd, image, sceneLayout,
											  VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
											  srcAccess, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
											  srcStage, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT);
				}
				vkbar::cmdTransitionDepth(cmd, post.sceneDepth().image, sceneLayout,
										  VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
										  srcAccess, VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
										  srcStage, VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT);
				if (fresh)
				{
					// Seed content through rendering-scope clears (loadOp =
					// CLEAR): the PostStack targets have no TRANSFER_DST
					// usage, so transfer clears would be invalid.
					const auto beginRendering = vkCmdBeginRendering ? vkCmdBeginRendering
																	: vkCmdBeginRenderingKHR;
					const auto endRendering = vkCmdEndRendering ? vkCmdEndRendering
																: vkCmdEndRenderingKHR;
					const VkExtent2D sceneExtent{post.hdrColor().width, post.hdrColor().height};
					VkClearValue gray{};
					gray.color = {{0.6f, 0.7f, 0.8f, 1.f}};
					for (VkImage image : {post.hdrColor().image, post.indirectDiffuse().image, post.godSource().image})
					{
						const VkImageView view = image == post.hdrColor().image
													 ? post.hdrColor().view
													 : (image == post.indirectDiffuse().image
															? post.indirectDiffuse().view
															: post.godSource().view);
						if (!settings.legacyRadialRays && view == post.godSource().view)
							continue;
						VkRenderingAttachmentInfo ca{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
						ca.imageView = view;
						ca.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
						ca.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
						ca.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
						ca.clearValue = view == post.indirectDiffuse().view ? VkClearValue{{0.f, 0.f, 0.f, 1.f}} : gray;
						const VkExtent2D attExtent = view == post.indirectDiffuse().view
														 ? VkExtent2D{post.indirectDiffuse().width, post.indirectDiffuse().height}
														 : sceneExtent;
						VkRenderingInfo ri{VK_STRUCTURE_TYPE_RENDERING_INFO};
						ri.renderArea = {{0, 0}, attExtent};
						ri.layerCount = 1;
						ri.colorAttachmentCount = 1;
						ri.pColorAttachments = &ca;
						beginRendering(cmd, &ri);
						endRendering(cmd);
					}
					VkRenderingAttachmentInfo da{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
					da.imageView = post.sceneDepth().view;
					da.imageLayout = VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL;
					da.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
					da.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
					da.clearValue.depthStencil = {1.f, 0};
					VkRenderingInfo dri{VK_STRUCTURE_TYPE_RENDERING_INFO};
					dri.renderArea = {{0, 0}, sceneExtent};
					dri.layerCount = 1;
					dri.pDepthAttachment = &da;
					beginRendering(cmd, &dri);
					if (edge != DepthEdge::None)
					{
						const bool right = edge != DepthEdge::Bottom;
						const bool bottom = edge != DepthEdge::Right;
						VkClearAttachment occluder{};
						occluder.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT;
						occluder.clearValue.depthStencil = {0.f, 0};
						VkClearRect rect{};
						rect.rect = {{right ? int(extent.width) - 1 : 0,
									  bottom ? int(extent.height) - 1 : 0},
									 {right ? 1u : extent.width, bottom ? 1u : extent.height}};
						rect.layerCount = 1;
						vkCmdClearAttachments(cmd, 1, &occluder, 1, &rect);
					}
					endRendering(cmd);
				}
				post.recordPost(cmd, out.image, out.view, extent, frameSlot % 2,
								frameSet.set, settings, sunScreen, 1.0f, 12.0f,
								projection, 1.f / 60.f);
			});
			++frameSlot;
		};

		// Capture fixed metering target identities; they must survive every
		// extent and format resize without recreation (issue #505).
		const std::array<VkImage, 3> lumBefore{
			post.meteringLumImage(0),
			post.meteringLumImage(1),
			post.meteringLumImage(2)};
		const VkImage lum1Before = post.meteringLum1Image();
		const auto checkMeteringIdentity = [&](const char *phase) {
			for (size_t i = 0; i < 3; ++i)
			{
				if (post.meteringLumImage(i) == VK_NULL_HANDLE ||
					post.meteringLumImage(i) != lumBefore[i])
					throw std::runtime_error(
						std::string("metering lum[") + std::to_string(i) +
						"] handle changed " + phase);
			}
			if (post.meteringLum1Image() == VK_NULL_HANDLE ||
				post.meteringLum1Image() != lum1Before)
				throw std::runtime_error(
					std::string("metering lum1 handle changed ") + phase);
		};

		if (ditherCheck)
		{
			// A flat dark field brightened by less than one 8-bit step at a
			// time. Rounding alone would give plateaus; with the dither the
			// mean follows every step, and equally on every output path.
			settings.autoExposureEnabled = settings.ssaoEnabled = settings.bloomEnabled = false;
			settings.godRaysEnabled = false;
			settings.filmGrain = settings.vignette = 0.f;
			struct Path { const char *name; bool pairB, fxaa, scaled; };
			constexpr int kSteps = 24;
			std::array<double, kSteps> reference{};
			bool haveReference = false;
			for (const Path path : {Path{"A direct", false, false, false}, Path{"A FXAA", false, true, false},
									Path{"A upscale", false, false, true}, Path{"A FXAA upscale", false, true, true},
									Path{"B direct", true, false, false}, Path{"B FXAA", true, true, false},
									Path{"B upscale", true, false, true}, Path{"B FXAA upscale", true, true, true}})
			{
				const VkSurfaceFormatKHR pair = path.pairB ? pairB : pairA;
				AllocatedImage &target = path.pairB ? imgB : imgA;
				post.resize(path.scaled ? kW / 2 : kW, path.scaled ? kH / 2 : kH, pair.format, pair.colorSpace);
				sceneFresh = true;
				settings.fxaaEnabled = path.fxaa;
				double previous = 0.0;
				for (int i = 0; i < kSteps; ++i)
				{
					settings.exposure = 0.03f * std::pow(1.01f, float(i));
					recordFrame(target, {kW, kH});
					const double mean = 255.0 * meanBrightness(context, imm, target, kW, kH, readback);
					const auto *px = static_cast<const uint8_t *>(readback.info.pMappedData);
					for (int c = 0; c < 3; ++c)
					{
						int lo = 255, hi = 0;
						for (size_t p = 0; p < size_t(kW) * kH; ++p)
						{
							lo = std::min(lo, int(px[p * 4 + c]));
							hi = std::max(hi, int(px[p * 4 + c]));
						}
						if (hi - lo > 3 || hi == lo) // noise of one step each way
							failTest(std::string("output dither ") + path.name + ": flat field spans " +
									 std::to_string(hi - lo) + " steps");
					}
					if (i == 0)
						std::cout << "Output dither " << path.name << ": starts at " << mean << "/255\n";
					else if (mean - previous < 0.01 || mean - previous > 0.6) // 10-bit input step
						failTest(std::string("output dither ") + path.name + ": step " + std::to_string(i) +
								 " changed the mean by " + std::to_string(mean - previous));
					previous = mean;
					if (!haveReference)
						reference[size_t(i)] = mean;
					else if (std::abs(mean - reference[size_t(i)]) > 0.3)
						failTest(std::string("output dither ") + path.name + ": mean " + std::to_string(mean) +
								 " differs from the direct path " + std::to_string(reference[size_t(i)]));
				}
				haveReference = true;
				settings.exposure = 0.f;
				recordFrame(target, {kW, kH});
				if (meanBrightness(context, imm, target, kW, kH, readback) != 0.0)
					failTest(std::string("output dither ") + path.name + ": black is not clean");
			}
			teardown();
			std::cout << (failures ? "FAILED\n" : "OK: output dither\n");
			return failures ? 1 : 0;
		}

		// 1. Two frames on the initial pair A.
		recordFrame(imgA, {kW, kH});
		recordFrame(imgA, {kW, kH});
		const double meanA0 = meanBrightness(context, imm, imgA, kW, kH, readback);

		// 2. Format/color-space change — the destroy/recreate branch under
		// test (issue #156). Every pipeline must come back valid.
		post.resize(kW, kH, pairB.format, pairB.colorSpace);
		sceneFresh = true; // recreated targets start UNDEFINED
		if (!requireState("after A->B resize", pairB.format, pairB.colorSpace,
						  colorspace::classifyOutputTransfer(pairB.format, pairB.colorSpace)))
			throw std::runtime_error("resize did not switch the recorded output pair");
		checkMeteringIdentity("after A->B resize");
		recordFrame(imgB, {kW, kH});
		recordFrame(imgB, {kW, kH});
		const double meanB = meanBrightness(context, imm, imgB, kW, kH, readback);

		// 3. Back to A.
		post.resize(kW, kH, pairA.format, pairA.colorSpace);
		sceneFresh = true;
		if (!requireState("after B->A resize", pairA.format, pairA.colorSpace,
						  colorspace::classifyOutputTransfer(pairA.format, pairA.colorSpace)))
			throw std::runtime_error("resize back did not switch the recorded output pair");
		checkMeteringIdentity("after B->A resize");
		recordFrame(imgA, {kW, kH});
		const double meanA1 = meanBrightness(context, imm, imgA, kW, kH, readback);

		// 4. Extent-only resize must keep working unchanged (same format).
		post.resize(kBigW, kBigH, pairA.format, pairA.colorSpace);
		sceneFresh = true;
		if (post.hdrColor().width != kBigW || post.hdrColor().height != kBigH)
			throw std::runtime_error("extent-only resize must recreate the post targets");
		checkMeteringIdentity("after extent-only resize");
		recordFrame(imgBig, {kBigW, kBigH});

		// Water bucketing must depend only on XZ distance so high camera altitudes
		// do not collapse distant chunks into the final bucket (issue #505).
		{
			const uint32_t b0 = WaterPass::distanceBucket(0.f, 0.f, 8.f, 8.f);
			const uint32_t b1 = WaterPass::distanceBucket(100.f, 0.f, 8.f, 8.f);
			const uint32_t b2 = WaterPass::distanceBucket(250.f, 0.f, 8.f, 8.f);
			const uint32_t bFar = WaterPass::distanceBucket(5000.f, 0.f, 8.f, 8.f);
			if (!(b0 == 0 && b1 > b0 && b2 > b1 && bFar == 31))
				throw std::runtime_error("WaterPass::distanceBucket failed XZ ordering");
		}

		// 5. Re-enter legacy after a production frame. The mask has not
		// been initialized yet, so discard and seed the synthetic scene.
		// Reuse its shader-read layout once, then return to production.
		if (post.godSource().image != VK_NULL_HANDLE)
			failTest("the legacy ray mask must not be allocated by default");
		settings.legacyRadialRays = true;
		post.setLegacyRays(true);
		// A resize with the mode on must recreate the mask (issue #576).
		post.resize(kW, kH, pairA.format, pairA.colorSpace);
		post.resize(kBigW, kBigH, pairA.format, pairA.colorSpace);
		if (post.godSource().width != kBigW || post.godSource().height != kBigH)
			failTest("the legacy ray mask must follow the scene size");
		sceneFresh = true;
		recordFrame(imgBig, {kBigW, kBigH});
		recordFrame(imgBig, {kBigW, kBigH});
		settings.legacyRadialRays = false;
		post.setLegacyRays(false);
		if (post.godSource().image != VK_NULL_HANDLE)
			failTest("the legacy ray mask must be released with its mode");
		recordFrame(imgBig, {kBigW, kBigH});

		// 5b. Internal render resolution scaling (sceneExtent < outputExtent):
		// exercise BOTH the CAS-sharpened upscale.frag path (fxaaEnabled = false,
		// useLdr && !aaEnabled) AND the single-pass FXAA+upscale path
		// (fxaaEnabled = true) across format pairs A and B.
		{
			const PostProcessSettings savedSettings = settings;
			settings.autoExposureEnabled = false;
			settings.exposure = 1.25f;
			settings.ssaoEnabled = false;
			settings.bloomEnabled = false;
			settings.godRaysEnabled = false;
			settings.filmGrain = 0.f;
			settings.vignette = 0.f;

			// Native reference at pair A (kBigW x kBigH).
			settings.fxaaEnabled = false;
			sceneFresh = true;
			recordFrame(imgBig, {kBigW, kBigH});
			const double nativeMeanA = meanBrightness(context, imm, imgBig, kBigW, kBigH, readback);

			// 50% scaled scene (kW x kH) -> kBigW x kBigH output on pair A:
			// exercises upscale.frag (fxaa=false) and FXAA+upscale (fxaa=true).
			post.resize(kW, kH, pairA.format, pairA.colorSpace);
			sceneFresh = true;
			settings.fxaaEnabled = false;
			recordFrame(imgBig, {kBigW, kBigH});
			const double casMeanA = meanBrightness(context, imm, imgBig, kBigW, kBigH, readback);
			settings.fxaaEnabled = true;
			recordFrame(imgBig, {kBigW, kBigH});
			const double fxaaUpMeanA = meanBrightness(context, imm, imgBig, kBigW, kBigH, readback);
			if (!(casMeanA > 0.01) || std::abs(casMeanA - nativeMeanA) > 0.03)
				failTest("CAS upscale at pair A drifted from native brightness (" +
						 std::to_string(casMeanA) + " vs " + std::to_string(nativeMeanA) + ")");
			if (!(fxaaUpMeanA > 0.01) || std::abs(fxaaUpMeanA - nativeMeanA) > 0.03)
				failTest("FXAA+upscale at pair A drifted from native brightness (" +
						 std::to_string(fxaaUpMeanA) + " vs " + std::to_string(nativeMeanA) + ")");

			// ~67% scaled scene -> kW x kH output on pair B (verifies ShaderSrgb /
			// second output format transfer after pipeline recreate).
			const uint32_t scaledW = std::max(1u, (kW * 2u) / 3u);
			const uint32_t scaledH = std::max(1u, (kH * 2u) / 3u);
			post.resize(scaledW, scaledH, pairB.format, pairB.colorSpace);
			sceneFresh = true;
			settings.fxaaEnabled = false;
			recordFrame(imgB, {kW, kH});
			const double casMeanB = meanBrightness(context, imm, imgB, kW, kH, readback);
			settings.fxaaEnabled = true;
			recordFrame(imgB, {kW, kH});
			const double fxaaUpMeanB = meanBrightness(context, imm, imgB, kW, kH, readback);
			if (!(casMeanB > 0.01) || std::abs(casMeanB - nativeMeanA) > 0.03)
				failTest("CAS upscale at pair B drifted from native brightness (" +
						 std::to_string(casMeanB) + " vs " + std::to_string(nativeMeanA) + ")");
			if (!(fxaaUpMeanB > 0.01) || std::abs(fxaaUpMeanB - nativeMeanA) > 0.03)
				failTest("FXAA+upscale at pair B drifted from native brightness (" +
						 std::to_string(fxaaUpMeanB) + " vs " + std::to_string(nativeMeanA) + ")");

			// Restore pair A @ kBigW x kBigH and prior settings for step 6 / finiteProbe.
			post.resize(kBigW, kBigH, pairA.format, pairA.colorSpace);
			sceneFresh = true;
			settings = savedSettings;
		}

		if (finiteProbe)
		{
			// The separate probe composite writes transparent black on any
			// non-finite intermediate, before conversion to the UNORM/sRGB
			// attachment. Disable FXAA so its alpha=1 cannot hide the signal.
			settings.fxaaEnabled = false;
			FrameUBO frame{};
			frame.view = glm::mat4(1.f);
			frame.projection = projection;
			frame.cascadeMatrix0 = frame.cascadeMatrix1 = frame.cascadeMatrix2 = glm::mat4(1.f);
			frame.sunDir = {0.f, 0.f, -1.f, 0.f};
			frame.cascadeSplits = {8.f, 24.f, 64.f, 3.f};
			frame.fogParams = {1.f, 200.f, 0.04f, 0.f};
			frame.fogColor = {0.4f, 0.5f, 0.6f, 0.f};
			frame.lightParams.z = 512.f;
			frame.waterSurfaceParams.z = 1.f;
			std::memcpy(frameSet.ubo0.info.pMappedData, &frame, sizeof(frame));
			vmaFlushAllocation(context.getAllocator(), frameSet.ubo0.allocation, 0, sizeof(frame));

			const auto probe = [&](AllocatedImage &target, VkExtent2D extent, int injection) {
				post.injectNonFinitePost(injection);
				recordFrame(target, extent);
				size_t nonFinite = 0;
				if (meanBrightness(context, imm, target, extent.width, extent.height, readback, &nonFinite) < 0.0)
					throw std::runtime_error("post finite probe: missing readback mapping");
				const auto *rgba = static_cast<const uint8_t *>(readback.info.pMappedData);
				if (injection && rgba[3] != 0)
					failTest("post finite probe: injected pixel was not masked");
				if (nonFinite != (injection ? 1u : 0u))
					failTest("post finite probe: expected " + std::to_string(injection ? 1 : 0) +
							 " masked pixel(s) for stage " + std::to_string(injection) +
							 ", got " + std::to_string(nonFinite));
			};
			for (int stage : {0, 1, 2, 3, 0})
				probe(imgBig, {kBigW, kBigH}, stage);
			post.resize(kW, kH, pairA.format, pairA.colorSpace);
			sceneFresh = true;
			probe(imgA, {kW, kH}, 0);
		}

		// 6. Rendered frames must carry actual content (a null-layout or
		// mismatched pipeline leaves the target cleared/garbage-free).
		for (const auto &[when, mean] : {std::pair<const char *, double>{"frame at A", meanA0},
										 {"frame at B", meanB},
										 {"frame back at A", meanA1}})
		{
			if (!(mean > 0.01))
				failTest(std::string(when) + " produced a near-black frame (mean " +
						 std::to_string(mean) + ")");
		}

		// In the shaft-only diagnostic, a near occluder confined to the last
		// odd row/column must change the result, including a corner-only hit.
		// Keep every other depth sample at the sky sentinel.
		settings.atmosphereDebug = 2;
		settings.godRaysEnabled = true;
		settings.godRaysExposure = 1.f;
		settings.fxaaEnabled = settings.ssaoEnabled = settings.bloomEnabled = false;
		settings.autoExposureEnabled = false;
		for (VkExtent2D extent : {VkExtent2D{5, 3}, VkExtent2D{321, 241}, VkExtent2D{1, 1}})
		{
			destroyImage(context.getAllocator(), context.getDevice(), imgBig);
			imgBig = {};
			imgBig = makeOutput(extent.width, extent.height, pairA.format);
			post.resize(extent.width, extent.height, pairA.format, pairA.colorSpace);
			projection = glm::perspective(glm::radians(70.f), float(extent.width) / extent.height, 0.1f, 1000.f);
			FrameUBO frame{};
			frame.view = glm::mat4(1.f);
			frame.projection = projection;
			frame.cascadeSplits = {8.f, 24.f, 64.f, 3.f};
			frame.sunDir = {0.f, 0.f, -1.f, 0.f};
			frame.fogParams = {0.f, 64.f, 2.f, 0.f};
			std::memcpy(frameSet.ubo0.info.pMappedData, &frame, sizeof(frame));
			vmaFlushAllocation(context.getAllocator(), frameSet.ubo0.allocation, 0, sizeof(frame));
			const auto renderShaft = [&](DepthEdge edge) {
				sceneFresh = true;
				recordFrame(imgBig, extent, edge);
				return meanBrightness(context, imm, imgBig, extent.width, extent.height, readback);
			};
			const double sky = renderShaft(DepthEdge::None);
			if (!(sky > 0.01))
				failTest("shaft footprint control rendered black");
			for (auto edge : {DepthEdge::Right, DepthEdge::Bottom, DepthEdge::Corner})
				if (!(renderShaft(edge) < sky))
					failTest("shaft footprint ignored near depth at the last image row/column/corner");
		}

		// Validation errors observed DURING this body are counted after the
		// teardown below, so destruction-time errors are covered too.
	}
	catch (const std::exception &e)
	{
		failTest(std::string("exception: ") + e.what());
	}

	// Explicit nominal teardown, THEN the validation verdict: VkContext's
	// error counter survives shutdown(), so errors raised while destroying
	// the post pipelines, the descriptors/layouts or the device itself are
	// caught here as well (issue #156 review).
	teardown();
	if (context.validationErrorCount() != 0)
		failTest("Vulkan validation reported " +
				 std::to_string(context.validationErrorCount()) + " error(s)");

	if (failures == 0 && finiteProbe)
		std::cout << "PostFiniteProbe: OK (fog, shafts, grade, reset, resize, validation clean)\n";
	else if (failures == 0)
		std::cout << "test_post_resize: OK (A->B->A format/color-space resize + extent resize, "
					 "full post frames, validation clean)\n";
	return failures == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
