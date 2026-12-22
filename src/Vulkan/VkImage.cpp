#include "Vulkan/VkImage.hpp"

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <stdexcept>
#include <string>
#include <vector>

AllocatedImage createImage2D(VmaAllocator allocator,
							 VkDevice device,
							 uint32_t width,
							 uint32_t height,
							 VkFormat format,
							 VkImageUsageFlags usage,
							 VmaMemoryUsage memoryUsage,
							 uint32_t mipLevels,
							 VkSampleCountFlagBits samples,
							 VkImageAspectFlags aspect)
{
	if (allocator == VK_NULL_HANDLE || width == 0 || height == 0)
		throw std::runtime_error("createImage2D: invalid arguments");

	VkImageCreateInfo imageInfo{};
	imageInfo.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
	imageInfo.imageType = VK_IMAGE_TYPE_2D;
	imageInfo.extent = {width, height, 1};
	imageInfo.mipLevels = mipLevels;
	imageInfo.arrayLayers = 1;
	imageInfo.format = format;
	imageInfo.tiling = VK_IMAGE_TILING_OPTIMAL;
	imageInfo.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
	imageInfo.usage = usage;
	imageInfo.samples = samples;
	imageInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;

	VmaAllocationCreateInfo allocInfo{};
	allocInfo.usage = memoryUsage;
	allocInfo.flags = 0;

	AllocatedImage out{};
	out.format = format;
	out.width = width;
	out.height = height;
	out.mipLevels = mipLevels;
	out.arrayLayers = 1;

	if (vmaCreateImage(allocator, &imageInfo, &allocInfo, &out.image, &out.allocation, nullptr) != VK_SUCCESS)
		throw std::runtime_error("vmaCreateImage failed");

	VkImageViewCreateInfo viewInfo{};
	viewInfo.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
	viewInfo.image = out.image;
	viewInfo.viewType = VK_IMAGE_VIEW_TYPE_2D;
	viewInfo.format = format;
	viewInfo.subresourceRange.aspectMask = aspect;
	viewInfo.subresourceRange.baseMipLevel = 0;
	viewInfo.subresourceRange.levelCount = mipLevels;
	viewInfo.subresourceRange.baseArrayLayer = 0;
	viewInfo.subresourceRange.layerCount = 1;

	if (vkCreateImageView(device, &viewInfo, nullptr, &out.view) != VK_SUCCESS)
	{
		vmaDestroyImage(allocator, out.image, out.allocation);
		throw std::runtime_error("vkCreateImageView failed");
	}

	return out;
}

AllocatedImage createImage2DArray(VmaAllocator allocator,
								  VkDevice device,
								  uint32_t width,
								  uint32_t height,
								  uint32_t arrayLayers,
								  VkFormat format,
								  VkImageUsageFlags usage,
								  VmaMemoryUsage memoryUsage,
								  VkImageAspectFlags aspect)
{
	if (allocator == VK_NULL_HANDLE || width == 0 || height == 0 || arrayLayers == 0)
		throw std::runtime_error("createImage2DArray: invalid arguments");

	VkImageCreateInfo imageInfo{};
	imageInfo.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
	imageInfo.imageType = VK_IMAGE_TYPE_2D;
	imageInfo.extent = {width, height, 1};
	imageInfo.mipLevels = 1;
	imageInfo.arrayLayers = arrayLayers;
	imageInfo.format = format;
	imageInfo.tiling = VK_IMAGE_TILING_OPTIMAL;
	imageInfo.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
	imageInfo.usage = usage;
	imageInfo.samples = VK_SAMPLE_COUNT_1_BIT;
	imageInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;

	VmaAllocationCreateInfo allocInfo{};
	allocInfo.usage = memoryUsage;

	AllocatedImage out{};
	out.format = format;
	out.width = width;
	out.height = height;
	out.mipLevels = 1;
	out.arrayLayers = arrayLayers;

	if (vmaCreateImage(allocator, &imageInfo, &allocInfo, &out.image, &out.allocation, nullptr) != VK_SUCCESS)
		throw std::runtime_error("vmaCreateImage (array) failed");

	VkImageViewCreateInfo viewInfo{};
	viewInfo.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
	viewInfo.image = out.image;
	viewInfo.viewType = arrayLayers > 1 ? VK_IMAGE_VIEW_TYPE_2D_ARRAY : VK_IMAGE_VIEW_TYPE_2D;
	viewInfo.format = format;
	viewInfo.subresourceRange.aspectMask = aspect;
	viewInfo.subresourceRange.baseMipLevel = 0;
	viewInfo.subresourceRange.levelCount = 1;
	viewInfo.subresourceRange.baseArrayLayer = 0;
	viewInfo.subresourceRange.layerCount = arrayLayers;

	if (vkCreateImageView(device, &viewInfo, nullptr, &out.view) != VK_SUCCESS)
	{
		vmaDestroyImage(allocator, out.image, out.allocation);
		throw std::runtime_error("vkCreateImageView (array) failed");
	}

	return out;
}

VkImageView createImageView2DLayer(VkDevice device, VkImage image, VkFormat format,
								   VkImageAspectFlags aspect, uint32_t layer)
{
	VkImageViewCreateInfo viewInfo{};
	viewInfo.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
	viewInfo.image = image;
	viewInfo.viewType = VK_IMAGE_VIEW_TYPE_2D;
	viewInfo.format = format;
	viewInfo.subresourceRange.aspectMask = aspect;
	viewInfo.subresourceRange.baseMipLevel = 0;
	viewInfo.subresourceRange.levelCount = 1;
	viewInfo.subresourceRange.baseArrayLayer = layer;
	viewInfo.subresourceRange.layerCount = 1;

	VkImageView view = VK_NULL_HANDLE;
	if (vkCreateImageView(device, &viewInfo, nullptr, &view) != VK_SUCCESS)
		throw std::runtime_error("createImageView2DLayer failed");
	return view;
}

void destroyImage(VmaAllocator allocator, VkDevice device, AllocatedImage &image)
{
	if (device != VK_NULL_HANDLE && image.view != VK_NULL_HANDLE)
		vkDestroyImageView(device, image.view, nullptr);
	if (allocator != VK_NULL_HANDLE && image.image != VK_NULL_HANDLE)
		vmaDestroyImage(allocator, image.image, image.allocation);
	image = {};
}

void cmdTransitionImageLayout(VkCommandBuffer cmd,
							  VkImage image,
							  VkImageLayout oldLayout,
							  VkImageLayout newLayout,
							  VkImageAspectFlags aspect,
							  uint32_t mipLevels,
							  uint32_t arrayLayers)
{
	VkImageMemoryBarrier barrier{};
	barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
	barrier.oldLayout = oldLayout;
	barrier.newLayout = newLayout;
	barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
	barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
	barrier.image = image;
	barrier.subresourceRange.aspectMask = aspect;
	barrier.subresourceRange.baseMipLevel = 0;
	barrier.subresourceRange.levelCount = mipLevels;
	barrier.subresourceRange.baseArrayLayer = 0;
	barrier.subresourceRange.layerCount = arrayLayers;

	VkPipelineStageFlags srcStage = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
	VkPipelineStageFlags dstStage = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;

	if (oldLayout == VK_IMAGE_LAYOUT_UNDEFINED && newLayout == VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL)
	{
		barrier.srcAccessMask = 0;
		barrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
		srcStage = VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT;
		dstStage = VK_PIPELINE_STAGE_TRANSFER_BIT;
	}
	else if (oldLayout == VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL &&
			 newLayout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL)
	{
		barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
		barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
		srcStage = VK_PIPELINE_STAGE_TRANSFER_BIT;
		dstStage = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
	}
	else if (oldLayout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL &&
			 newLayout == VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL)
	{
		barrier.srcAccessMask = VK_ACCESS_SHADER_READ_BIT;
		barrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
		srcStage = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
		dstStage = VK_PIPELINE_STAGE_TRANSFER_BIT;
	}
	else if (oldLayout == VK_IMAGE_LAYOUT_UNDEFINED && newLayout == VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL)
	{
		barrier.srcAccessMask = 0;
		barrier.dstAccessMask =
			VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
		srcStage = VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT;
		dstStage = VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT;
	}
	else
	{
		// Conservative general path — MAXIMAL scopes (review §4.7): correct
		// for any transition but serializes everything. Reserved for layout
		// pairs not covered above; add an explicit case before relying on
		// this in a hot pass.
		barrier.srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT;
		barrier.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
	}

	vkCmdPipelineBarrier(cmd, srcStage, dstStage, 0, 0, nullptr, 0, nullptr, 1, &barrier);
}

void uploadImage2D(VmaAllocator allocator,
				   ImmediateCommands &imm,
				   AllocatedImage &image,
				   const void *pixels,
				   VkDeviceSize dataSize,
				   VkImageLayout finalLayout)
{
	if (!pixels || dataSize == 0)
		throw std::runtime_error("uploadImage2D: empty pixel data");
	if (image.mipLevels != 1 || image.arrayLayers != 1)
		throw std::runtime_error("uploadImage2D: image must be a single-mip, single-layer 2D image");

	// dataSize validation (review §4.7): the mip-chain path already rejects
	// a mismatch up front; this single-level path must do the same so a
	// caller bug cannot abort mid-recording or copy out of bounds.
	uint32_t texelBytes = 0;
	switch (image.format)
	{
	case VK_FORMAT_R8G8B8A8_UNORM:
	case VK_FORMAT_R8G8B8A8_SRGB:
	case VK_FORMAT_B8G8R8A8_UNORM:
	case VK_FORMAT_B8G8R8A8_SRGB:
		texelBytes = 4;
		break;
	case VK_FORMAT_R8_UNORM:
		texelBytes = 1;
		break;
	default:
		throw std::runtime_error("uploadImage2D: format not covered by the packed-size contract");
	}
	const VkDeviceSize expectedSize = VkDeviceSize(image.width) * image.height * texelBytes;
	if (dataSize != expectedSize)
		throw std::runtime_error("uploadImage2D: dataSize does not match the image extent");

	AllocatedBuffer staging = createBuffer(
		allocator,
		dataSize,
		VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
		VMA_MEMORY_USAGE_AUTO,
		VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT);

	try
	{
	// Prefer mapped pointer from allocation info when available
	void *mapped = staging.info.pMappedData;
	if (!mapped)
		mapped = mapBuffer(allocator, staging);
	std::memcpy(mapped, pixels, static_cast<size_t>(dataSize));
	const VkResult flushRes = vmaFlushAllocation(allocator, staging.allocation, 0, dataSize);
	if (!staging.info.pMappedData)
		unmapBuffer(allocator, staging);
	if (flushRes != VK_SUCCESS)
		throw std::runtime_error("uploadImage2D: vmaFlushAllocation failed (VkResult " +
								 std::to_string(flushRes) + ")");

	imm.submitAndWait([&](VkCommandBuffer cmd) {
		cmdTransitionImageLayout(cmd, image.image, VK_IMAGE_LAYOUT_UNDEFINED,
								 VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_ASPECT_COLOR_BIT,
								 image.mipLevels, image.arrayLayers);

		VkBufferImageCopy region{};
		region.bufferOffset = 0;
		region.bufferRowLength = 0;
		region.bufferImageHeight = 0;
		region.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
		region.imageSubresource.mipLevel = 0;
		region.imageSubresource.baseArrayLayer = 0;
		region.imageSubresource.layerCount = 1;
		region.imageOffset = {0, 0, 0};
		region.imageExtent = {image.width, image.height, 1};

		vkCmdCopyBufferToImage(cmd, staging.buffer, image.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);

		cmdTransitionImageLayout(cmd, image.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, finalLayout,
								 VK_IMAGE_ASPECT_COLOR_BIT, image.mipLevels, image.arrayLayers);
	});

	}
	catch (...) { destroyBuffer(allocator, staging); throw; }
	destroyBuffer(allocator, staging);
}

void uploadRgba8Image2DMipChain(VmaAllocator allocator,
								ImmediateCommands &imm,
								AllocatedImage &image,
								const void *mips,
								VkDeviceSize dataSize,
								VkImageLayout finalLayout)
{
	if (!mips || dataSize == 0)
		throw std::runtime_error("uploadRgba8Image2DMipChain: empty pixel data");
	// The name is the contract: one 2D layer of an RGBA8-family format
	// (4 bytes per texel — the size check below relies on it).
	switch (image.format)
	{
	case VK_FORMAT_R8G8B8A8_UNORM:
	case VK_FORMAT_R8G8B8A8_SRGB:
	case VK_FORMAT_B8G8R8A8_UNORM:
	case VK_FORMAT_B8G8R8A8_SRGB:
		break;
	default:
		throw std::runtime_error("uploadRgba8Image2DMipChain: image format must be an RGBA8/BGRA8 family format");
	}
	if (image.mipLevels <= 1 || image.arrayLayers != 1)
		throw std::runtime_error("uploadRgba8Image2DMipChain: image must be a single-layer 2D image with a mip chain");

	// Reject a mismatched chain up front — before any staging buffer or
	// command buffer exists — so a caller bug cannot abort mid-recording.
	VkDeviceSize chainSize = 0;
	for (uint32_t level = 0; level < image.mipLevels; ++level)
	{
		const uint64_t lw = std::max(image.width >> level, 1u);
		const uint64_t lh = std::max(image.height >> level, 1u);
		if (lw > UINT64_MAX / lh || (lw * lh) > UINT64_MAX / 4)
			throw std::runtime_error("uploadRgba8Image2DMipChain: mip level size overflow");
		const uint64_t levelBytes = lw * lh * 4;
		if (levelBytes > UINT64_MAX - chainSize)
			throw std::runtime_error("uploadRgba8Image2DMipChain: mip chain size overflow");
		chainSize += levelBytes;
	}
	if (chainSize != dataSize)
		throw std::runtime_error("uploadRgba8Image2DMipChain: dataSize does not match the image mip chain");

	// One tightly packed buffer for the whole chain; the regions below just
	// walk it level by level.
	AllocatedBuffer staging = createBuffer(
		allocator,
		dataSize,
		VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
		VMA_MEMORY_USAGE_AUTO,
		VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT);

	try
	{
		void *mapped = staging.info.pMappedData;
		if (!mapped)
			mapped = mapBuffer(allocator, staging);
		std::memcpy(mapped, mips, static_cast<size_t>(dataSize));
		const VkResult flushRes = vmaFlushAllocation(allocator, staging.allocation, 0, dataSize);
		if (!staging.info.pMappedData)
			unmapBuffer(allocator, staging);
		if (flushRes != VK_SUCCESS)
			throw std::runtime_error("uploadRgba8Image2DMipChain: vmaFlushAllocation failed (VkResult " +
									 std::to_string(flushRes) + ")");

		imm.submitAndWait([&](VkCommandBuffer cmd) {
			cmdTransitionImageLayout(cmd, image.image, VK_IMAGE_LAYOUT_UNDEFINED,
									 VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_ASPECT_COLOR_BIT,
									 image.mipLevels, image.arrayLayers);

			// One region per level; level L starts right after levels 0..L-1
			// and covers max(dim >> L, 1) texels per axis.
			std::vector<VkBufferImageCopy> regions(image.mipLevels);
			VkDeviceSize offset = 0;
			for (uint32_t level = 0; level < image.mipLevels; ++level)
			{
				VkBufferImageCopy &r = regions[level];
				r.bufferOffset = offset;
				r.bufferRowLength = 0;
				r.bufferImageHeight = 0;
				r.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
				r.imageSubresource.mipLevel = level;
				r.imageSubresource.baseArrayLayer = 0;
				r.imageSubresource.layerCount = 1;
				r.imageOffset = {0, 0, 0};
				r.imageExtent = {std::max(image.width >> level, 1u), std::max(image.height >> level, 1u), 1};
				offset += VkDeviceSize(r.imageExtent.width) * r.imageExtent.height * 4;
			}

			vkCmdCopyBufferToImage(cmd, staging.buffer, image.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
								   static_cast<uint32_t>(regions.size()), regions.data());

			cmdTransitionImageLayout(cmd, image.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, finalLayout,
									 VK_IMAGE_ASPECT_COLOR_BIT, image.mipLevels, image.arrayLayers);
		});
	}
	catch (...) { destroyBuffer(allocator, staging); throw; }
	destroyBuffer(allocator, staging);
}
