#include "Vulkan/VkFrame.hpp"
#include "Vulkan/SwapchainImageFences.hpp"

#include <stdexcept>

VkFrameContext::~VkFrameContext()
{
	shutdown();
}

void VkFrameContext::init(VkContext &context)
{
	m_context = &context;
	VkDevice device = m_context->getDevice();
	m_gpuProfiler.init(context, kMaxFramesInFlight);

	for (uint32_t i = 0; i < kMaxFramesInFlight; ++i)
	{
		VkCommandPoolCreateInfo poolInfo{};
		poolInfo.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
		poolInfo.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
		poolInfo.queueFamilyIndex = m_context->getGraphicsQueueFamily();
		if (vkCreateCommandPool(device, &poolInfo, nullptr, &m_frames[i].commandPool) != VK_SUCCESS)
			throw std::runtime_error("Failed to create command pool");

		VkCommandBufferAllocateInfo allocInfo{};
		allocInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
		allocInfo.commandPool = m_frames[i].commandPool;
		allocInfo.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
		allocInfo.commandBufferCount = 1;
		if (vkAllocateCommandBuffers(device, &allocInfo, &m_frames[i].commandBuffer) != VK_SUCCESS)
			throw std::runtime_error("Failed to allocate command buffer");

		VkSemaphoreCreateInfo semInfo{};
		semInfo.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
		if (vkCreateSemaphore(device, &semInfo, nullptr,
							  &m_frames[i].imageAvailable) != VK_SUCCESS)
			throw std::runtime_error("Failed to create frame semaphores");

		VkFenceCreateInfo fenceInfo{};
		fenceInfo.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
		fenceInfo.flags = VK_FENCE_CREATE_SIGNALED_BIT;
		if (vkCreateFence(device, &fenceInfo, nullptr, &m_frames[i].inFlight) != VK_SUCCESS)
			throw std::runtime_error("Failed to create frame fence");
	}

	// Inter-submission chain (review M1), created unsignaled: the first
	// submit only signals it, every later submit waits then re-signals.
	VkSemaphoreCreateInfo chainInfo{};
	chainInfo.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
	if (vkCreateSemaphore(device, &chainInfo, nullptr, &m_prevFrameDone) != VK_SUCCESS)
		throw std::runtime_error("Failed to create frame-chain semaphore");
	m_hasSubmitted = false;
}

void VkFrameContext::resetFrameChain()
{
	// Called after a device idle (swapchain recreate): start a fresh chain
	// so the next first-submit never waits on a stale signal state.
	// Transactional (issue #497): create the replacement before destroying
	// the existing semaphore so a creation failure never leaves a dangling handle.
	if (!m_context || m_context->getDevice() == VK_NULL_HANDLE)
		return;
	VkDevice device = m_context->getDevice();
	VkSemaphoreCreateInfo chainInfo{};
	chainInfo.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
	VkSemaphore replacement = VK_NULL_HANDLE;
	if (vkCreateSemaphore(device, &chainInfo, nullptr, &replacement) != VK_SUCCESS)
		throw std::runtime_error("Failed to recreate frame-chain semaphore");
	if (m_prevFrameDone != VK_NULL_HANDLE)
	{
		vkDestroySemaphore(device, m_prevFrameDone, nullptr);
		m_prevFrameDone = VK_NULL_HANDLE;
	}
	m_prevFrameDone = replacement;
	m_hasSubmitted = false;
}

void VkFrameContext::rebuildFrameSync()
{
	if (!m_context || m_context->getDevice() == VK_NULL_HANDLE)
		return;
	VkDevice device = m_context->getDevice();

	std::array<VkSemaphore, kMaxFramesInFlight> newSemaphores{};
	std::array<VkFence, kMaxFramesInFlight> newFences{};
	auto cleanupNew = [&]() {
		for (VkSemaphore sem : newSemaphores)
			if (sem != VK_NULL_HANDLE)
				vkDestroySemaphore(device, sem, nullptr);
		for (VkFence fence : newFences)
			if (fence != VK_NULL_HANDLE)
				vkDestroyFence(device, fence, nullptr);
	};

	VkSemaphoreCreateInfo semInfo{};
	semInfo.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
	VkFenceCreateInfo fenceInfo{};
	fenceInfo.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
	fenceInfo.flags = VK_FENCE_CREATE_SIGNALED_BIT;
	for (uint32_t i = 0; i < kMaxFramesInFlight; ++i)
	{
		if (vkCreateSemaphore(device, &semInfo, nullptr, &newSemaphores[i]) != VK_SUCCESS)
		{
			cleanupNew();
			throw std::runtime_error("Failed to recreate frame acquire semaphore");
		}
		if (vkCreateFence(device, &fenceInfo, nullptr, &newFences[i]) != VK_SUCCESS)
		{
			cleanupNew();
			throw std::runtime_error("Failed to recreate frame fence");
		}
	}

	for (uint32_t i = 0; i < kMaxFramesInFlight; ++i)
	{
		if (m_frames[i].inFlight != VK_NULL_HANDLE)
			vkDestroyFence(device, m_frames[i].inFlight, nullptr);
		if (m_frames[i].imageAvailable != VK_NULL_HANDLE)
			vkDestroySemaphore(device, m_frames[i].imageAvailable, nullptr);
		m_frames[i].inFlight = newFences[i];
		m_frames[i].imageAvailable = newSemaphores[i];
	}
}

void VkFrameContext::shutdown()
{
	if (!m_context || m_context->getDevice() == VK_NULL_HANDLE)
	{
		m_context = nullptr;
		return;
	}

	m_context->waitIdle();
	m_gpuProfiler.shutdown();
	VkDevice device = m_context->getDevice();

	for (auto &frame : m_frames)
	{
		if (frame.inFlight != VK_NULL_HANDLE)
			vkDestroyFence(device, frame.inFlight, nullptr);
		if (frame.imageAvailable != VK_NULL_HANDLE)
			vkDestroySemaphore(device, frame.imageAvailable, nullptr);
		if (frame.commandPool != VK_NULL_HANDLE)
			vkDestroyCommandPool(device, frame.commandPool, nullptr);
		frame = {};
	}
	for (VkSemaphore semaphore : m_renderFinishedByImage)
		if (semaphore != VK_NULL_HANDLE)
			vkDestroySemaphore(device, semaphore, nullptr);
	if (m_prevFrameDone != VK_NULL_HANDLE)
		vkDestroySemaphore(device, m_prevFrameDone, nullptr);
	m_prevFrameDone = VK_NULL_HANDLE;
	m_hasSubmitted = false;

	m_imagesInFlight.clear();
	m_renderFinishedByImage.clear();
	m_lifecycle.onSwapchainRecreate();
	m_context = nullptr;
	m_currentFrame = 0;
}

void VkFrameContext::ensureSwapchainImageSync(uint32_t imageCount, bool forceRebuild)
{
	if (!forceRebuild && m_renderFinishedByImage.size() == imageCount)
		return;

	VkDevice device = m_context->getDevice();
	// Transactional creation (issue #497): build the full replacement vector
	// before destroying old handles or mutating m_renderFinishedByImage so a
	// partial failure never leaves a partially-filled vector whose size causes
	// subsequent calls to return early.
	std::vector<VkSemaphore> next(imageCount, VK_NULL_HANDLE);
	VkSemaphoreCreateInfo semInfo{};
	semInfo.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
	for (VkSemaphore &semaphore : next)
	{
		if (vkCreateSemaphore(device, &semInfo, nullptr, &semaphore) != VK_SUCCESS)
		{
			for (VkSemaphore created : next)
				if (created != VK_NULL_HANDLE)
					vkDestroySemaphore(device, created, nullptr);
			throw std::runtime_error(
				"Failed to create per-swapchain-image semaphore");
		}
	}

	// A size change or forced rebuild means swapchain recreation. Engine
	// recreation waits the device, but waiting here keeps this owner correct
	// for test/legacy paths.
	m_context->waitIdle();
	for (VkSemaphore semaphore : m_renderFinishedByImage)
		if (semaphore != VK_NULL_HANDLE)
			vkDestroySemaphore(device, semaphore, nullptr);
	m_renderFinishedByImage = std::move(next);
}

void VkFrameContext::onSwapchainRecreate(uint32_t imageCount)
{
	// Engine recreation has already waited for the device. When the context was
	// poisoned by a post-acquire or submit failure, rebuild all per-frame WSI
	// sync primitives transactionally so no pending/signaled semaphore or
	// unsignaled fence is ever reused (issue #497).
	const bool wasPoisoned = m_lifecycle.isPoisoned();
	if (wasPoisoned && m_context)
	{
		m_context->waitIdle();
		rebuildFrameSync();
	}
	// Fence handles remain valid, but their association with images from the
	// old swapchain does not.
	m_imagesInFlight.assign(imageCount, VK_NULL_HANDLE);
	ensureSwapchainImageSync(imageCount, wasPoisoned);
	// Fresh inter-submission chain after the idle (review M1).
	resetFrameChain();
	m_lifecycle.onSwapchainRecreate();
}

bool VkFrameContext::beginFrame(VkSwapchain &swapchain, uint32_t &outImageIndex)
{
	if (!m_lifecycle.canAcquire())
		return false;

	VkDevice device = m_context->getDevice();
	FrameData &frame = m_frames[m_currentFrame];

	if (frame.inFlight == VK_NULL_HANDLE || frame.imageAvailable == VK_NULL_HANDLE)
	{
		m_lifecycle.onPostAcquireFailure();
		throw std::runtime_error("Frame sync unavailable (previous failure was not recoverable)");
	}
	// Checked (review §4.7): on VK_ERROR_DEVICE_LOST the fence is NOT
	// signaled; treating it as ready would reset and reuse corrupt state.
	if (vkWaitForFences(device, 1, &frame.inFlight, VK_TRUE, UINT64_MAX) != VK_SUCCESS)
	{
		m_lifecycle.onPostAcquireFailure();
		throw std::runtime_error("Failed to wait for frame fence (device lost?)");
	}
	// A slot fence is about to be reset for a different submission. An
	// association left behind would make that old image wait the new work.
	wsi::retireImageFence(m_imagesInFlight, frame.inFlight);
	m_gpuProfiler.onSlotReady(m_currentFrame);

	VkResult result = vkAcquireNextImageKHR(device, swapchain.getSwapchain(), UINT64_MAX, frame.imageAvailable,
											VK_NULL_HANDLE, &outImageIndex);

	if (result == VK_ERROR_OUT_OF_DATE_KHR)
	{
		m_lifecycle.onAcquireResult(wsi::AcquireStatus::OutOfDate);
		return false;
	}
	if (result == VK_SUBOPTIMAL_KHR)
	{
		// Latch recreation, but still submit and present the acquired image
		// before recreating at the next pre-acquire boundary (issue #497).
		m_lifecycle.onAcquireResult(wsi::AcquireStatus::Suboptimal);
	}
	else if (result != VK_SUCCESS)
	{
		m_lifecycle.onAcquireResult(wsi::AcquireStatus::Error);
		throw std::runtime_error("Failed to acquire swapchain image");
	}
	else
	{
		m_lifecycle.onAcquireResult(wsi::AcquireStatus::Success);
	}

	// Any failure after vkAcquireNextImageKHR succeeded leaves imageAvailable
	// pending/signaled; poison the frame context so all WSI sync state is
	// rebuilt after device idle instead of attempting fence-only recovery.
	try
	{
		if (m_imagesInFlight.size() != swapchain.getImageCount())
			m_imagesInFlight.assign(swapchain.getImageCount(), VK_NULL_HANDLE);
		ensureSwapchainImageSync(swapchain.getImageCount());

		if (m_imagesInFlight[outImageIndex] != VK_NULL_HANDLE &&
			vkWaitForFences(device, 1, &m_imagesInFlight[outImageIndex], VK_TRUE, UINT64_MAX) != VK_SUCCESS)
			throw std::runtime_error("Failed to wait for swapchain-image fence (device lost?)");
		m_imagesInFlight[outImageIndex] = frame.inFlight;

		if (vkResetFences(device, 1, &frame.inFlight) != VK_SUCCESS)
			throw std::runtime_error("Failed to reset frame fence");
		if (vkResetCommandBuffer(frame.commandBuffer, 0) != VK_SUCCESS)
			throw std::runtime_error("Failed to reset frame command buffer");
	}
	catch (...)
	{
		m_lifecycle.onPostAcquireFailure();
		throw;
	}
	return true;
}

bool VkFrameContext::submitAndPresent(VkSwapchain &swapchain, uint32_t imageIndex)
{
	FrameData &frame = m_frames[m_currentFrame];
	VkSemaphore renderFinished = m_renderFinishedByImage.at(imageIndex);

	// Inter-submission chain (review M1): wait on the previous submit's
	// completion at TOP_OF_PIPE so no GPU work of this frame (shadow map
	// writes included) can overlap the previous frame's reads of the shared
	// global targets. The acquire semaphore keeps its precise late stage.
	const VkSemaphore waitSemaphores[2] = {frame.imageAvailable, m_prevFrameDone};
	const VkPipelineStageFlags waitStages[2] = {
		VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT};
	const VkSemaphore signalSemaphores[2] = {renderFinished, m_prevFrameDone};
	VkSubmitInfo submit{};
	submit.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
	submit.waitSemaphoreCount = m_hasSubmitted ? 2u : 1u;
	submit.pWaitSemaphores = waitSemaphores;
	submit.pWaitDstStageMask = waitStages;
	submit.commandBufferCount = 1;
	submit.pCommandBuffers = &frame.commandBuffer;
	submit.signalSemaphoreCount = 2;
	submit.pSignalSemaphores = signalSemaphores;

	const VkResult submitResult = vkQueueSubmit(m_context->getGraphicsQueue(), 1, &submit, frame.inFlight);
	if (submitResult != VK_SUCCESS)
	{
		// A failed submit leaves the acquired imageAvailable semaphore in an
		// indeterminate pending/signaled state and never signals the fence.
		// Poison the frame context so callers rebuild all WSI sync state after
		// device idle instead of fence-only recovery (issue #497).
		wsi::retireImageFence(m_imagesInFlight, frame.inFlight);
		m_lifecycle.onSubmitFailure();
		throw std::runtime_error("Failed to submit frame command buffer");
	}
	m_hasSubmitted = true;

	m_gpuProfiler.markSubmitted(m_currentFrame);
	VkPresentInfoKHR present{};
	present.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR;
	present.waitSemaphoreCount = 1;
	present.pWaitSemaphores = &renderFinished;
	VkSwapchainKHR sc = swapchain.getSwapchain();
	present.swapchainCount = 1;
	present.pSwapchains = &sc;
	present.pImageIndices = &imageIndex;

	VkResult result = vkQueuePresentKHR(m_context->getPresentQueue(), &present);
	advanceFrame();

	if (result == VK_ERROR_OUT_OF_DATE_KHR)
		return m_lifecycle.onPresentResult(wsi::PresentStatus::OutOfDate);
	if (result == VK_SUBOPTIMAL_KHR)
		return m_lifecycle.onPresentResult(wsi::PresentStatus::Suboptimal);
	if (result != VK_SUCCESS)
	{
		m_lifecycle.onPresentResult(wsi::PresentStatus::Error);
		throw std::runtime_error("Failed to present");
	}
	return m_lifecycle.onPresentResult(wsi::PresentStatus::Success);
}
