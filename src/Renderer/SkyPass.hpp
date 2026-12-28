#pragma once

#include "Vulkan/VkContext.hpp"
#include "Vulkan/VkBuffer.hpp"
#include "Vulkan/VkImage.hpp"
#include "Vulkan/VkCommands.hpp"

#include <volk.h>
#include <cstdint>

/// Procedural sky cube draw into HDR + optional legacy god-source MRT (depth-tested, no depth write).
class SkyPass
{
public:
	void init(VkContext &context, ImmediateCommands &imm, VkDescriptorSetLayout frameSetLayout,
			  VkDescriptorSetLayout cloudSetLayout, VkFormat hdrFormat, VkFormat depthFormat);
	void shutdown();
	void recreatePipeline(VkFormat hdrFormat, VkFormat depthFormat);

	/// Load HDR and depth; render the optional comparison mask only when supplied.
	/// `cloudSet` holds this frame's half-size clouds (PostStack::recordClouds);
	/// without it, or with the mask, every sky pixel traces its own cloud ray.
	void record(VkCommandBuffer cmd, VkDescriptorSet frameSet0, VkExtent2D extent,
				AllocatedImage &hdr, const AllocatedImage *godSource, AllocatedImage &sceneDepth,
				VkDescriptorSet cloudSet);

private:
	void createGeometry(ImmediateCommands &imm);
	void createPipeline(VkFormat hdrFormat, VkFormat depthFormat);
	void destroyPipeline();

	VkContext *m_context{nullptr};
	VkDescriptorSetLayout m_frameSetLayout{VK_NULL_HANDLE};
	VkDescriptorSetLayout m_cloudSetLayout{VK_NULL_HANDLE};
	AllocatedBuffer m_vbo{};
	VkPipelineLayout m_layout{VK_NULL_HANDLE};
	VkPipeline m_pipeline{VK_NULL_HANDLE};
	VkPipeline m_halfCloudPipeline{VK_NULL_HANDLE};
	VkPipeline m_legacyPipeline{VK_NULL_HANDLE};
	VkFormat m_hdrFormat{VK_FORMAT_R16G16B16A16_SFLOAT};
	VkFormat m_depthFormat{VK_FORMAT_D32_SFLOAT};
};
