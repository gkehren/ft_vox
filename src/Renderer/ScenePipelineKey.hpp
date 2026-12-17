#pragma once

#include <volk.h>

/// Inputs that can change across WorldRenderer::resizeOutput. Scene passes use
/// dynamic viewport/scissor, single sampling and a fixed shadow format. Include
/// sample count and any new specialization here if they become configurable.
/// Keep output transitions conservative, including color-space-only changes (#156).
struct ScenePipelineKey
{
	VkFormat hdr;
	VkFormat depth;
	VkFormat output;
	VkColorSpaceKHR colorSpace;

	bool operator==(const ScenePipelineKey &) const = default;
};
