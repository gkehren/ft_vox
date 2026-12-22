#include "TextureManager.hpp"
#include "ResourcePackReader.hpp"
#include "ColorSpace.hpp"
#include "Renderer/TextureMips.hpp"
#include "Renderer/TextureAtlasBudget.hpp"
#include "Renderer/SurfaceDetail.hpp"

// Vendored stb: silence its internal conversion warnings (review M21 —
// first-party code stays under /W4, third-party noise is contained here).
#if defined(_MSC_VER)
#pragma warning(push)
#pragma warning(disable: 4244)
#endif
#define STB_IMAGE_IMPLEMENTATION
#include <stb_image/stb_image.h>
#if defined(_MSC_VER)
#pragma warning(pop)
#endif
#include <algorithm>
#include <cstring>
#include <iostream>
#include <memory>
#include <limits>
#include <stdexcept>
#include <vector>

namespace
{
struct DecodedLayer
{
	std::unique_ptr<stbi_uc, decltype(&stbi_image_free)> pixels{nullptr, stbi_image_free};
	int frameW{0};
	int frameH{0};
};

void nnScale(const unsigned char *src, int srcW, int srcH, uint8_t *dst, uint32_t dstW, uint32_t dstH)
{
	if (!src || srcW <= 0 || srcH <= 0 || !dst || dstW == 0 || dstH == 0)
		return;
	for (uint32_t y = 0; y < dstH; ++y)
	{
		const int sy = static_cast<int>((static_cast<uint64_t>(y) * static_cast<uint32_t>(srcH)) / dstH);
		for (uint32_t x = 0; x < dstW; ++x)
		{
			const int sx = static_cast<int>((static_cast<uint64_t>(x) * static_cast<uint32_t>(srcW)) / dstW);
			const size_t srcIdx =
				(static_cast<size_t>(sy) * static_cast<uint32_t>(srcW) + static_cast<uint32_t>(sx)) * 4;
			const size_t dstIdx = (static_cast<size_t>(y) * dstW + x) * 4;
			std::memcpy(dst + dstIdx, src + srcIdx, 4);
		}
	}
}

struct CpuAtlasBuild
{
	uint32_t layerSize{16};
	TextureAtlasLoadReport report{};
};

/// Decode all block layers into a CPU atlas using a streaming two-pass build
/// (issue #487): pass 1 validates metadata and bounds without retaining decoded
/// pixels; pass 2 decodes one layer at a time straight into the normalized atlas
/// and falls back to the bundled pack on any custom decode error (failing hard
/// if a required bundled layer cannot decode).
CpuAtlasBuild buildCpuAtlas(const std::string &packRoot, uint32_t deviceLimit, const VkImageFormatProperties &imageLimits,
                          std::vector<uint8_t> &atlasOut)
{
	CpuAtlasBuild built{};
	const uint32_t layers = static_cast<uint32_t>(TextureType::COUNT);
	built.report.requiredLayers = static_cast<int>(layers);
	built.report.packRequested = !packRoot.empty();

	// Default pack: ressources/default-resource-pack.zip
	const std::string defaultZipPath = resourceRootPath() + "default-resource-pack.zip";
	ResourcePackReader defaultPack(defaultZipPath);

	ResourcePackReader customPack;
	if (!packRoot.empty())
	{
		customPack.open(packRoot);
	}

	enum class LayerSource : uint8_t { None, Custom, DefaultPrimary, DefaultFallback };
	struct LayerPlan
	{
		LayerSource source{LayerSource::None};
		int frameW{0};
		int frameH{0};
	};

	auto probeRaw = [&](const std::vector<uint8_t> &raw, size_t &decodedBudgetUsed,
	                    int &outFrameW, int &outFrameH, bool throwOnLimit) -> bool {
		if (raw.empty() || raw.size() > static_cast<size_t>(std::numeric_limits<int>::max()))
			return false;
		int w = 0, h = 0, ch = 0;
		if (!stbi_info_from_memory(raw.data(), static_cast<int>(raw.size()), &w, &h, &ch) ||
		    w <= 0 || h <= 0)
			return false;
		int fw = 0, fh = 0;
		blockTextureFrameSize(w, h, fw, fh);
		try
		{
			texture_atlas::checkedLayerSize(static_cast<uint32_t>(std::max(fw, fh)), deviceLimit);
			const size_t bytes = texture_atlas::checkedDecodedBytes(
				static_cast<uint32_t>(w), static_cast<uint32_t>(h), decodedBudgetUsed);
			decodedBudgetUsed += bytes;
		}
		catch (const std::runtime_error &)
		{
			if (throwOnLimit)
				throw;
			return false;
		}
		outFrameW = fw;
		outFrameH = fh;
		return true;
	};

	// Pass 1: resolve source & metadata per layer without holding decoded RGBA buffers.
	std::vector<LayerPlan> plans(layers);
	std::vector<uint8_t> rawPng;
	uint32_t layerSize = 0;
	size_t decodedBytes = 0;

	for (uint32_t i = 0; i < layers; ++i)
	{
		const auto type = static_cast<TextureType>(i);
		const char *name = blockLayerFile(type);
		const char *fallback = blockLayerFallbackFile(type);
		if (!name)
			continue;

		LayerPlan &plan = plans[i];
		if (customPack.isValid() &&
		    customPack.readBlockTexture(name, rawPng, texture_atlas::kMaxRawBlockBytes))
		{
			if (probeRaw(rawPng, decodedBytes, plan.frameW, plan.frameH, /*throwOnLimit=*/true))
			{
				plan.source = LayerSource::Custom;
				layerSize = std::max(layerSize, static_cast<uint32_t>(std::max(plan.frameW, plan.frameH)));
				continue;
			}
			std::cerr << "Custom resource pack texture metadata invalid for '" << name
			          << "', falling back to default pack.\n";
		}

		if (defaultPack.isValid())
		{
			if (defaultPack.readBlockTexture(name, rawPng, texture_atlas::kMaxRawBlockBytes) &&
			    probeRaw(rawPng, decodedBytes, plan.frameW, plan.frameH, /*throwOnLimit=*/true))
			{
				plan.source = LayerSource::DefaultPrimary;
				layerSize = std::max(layerSize, static_cast<uint32_t>(std::max(plan.frameW, plan.frameH)));
				continue;
			}
			if (fallback &&
			    defaultPack.readBlockTexture(fallback, rawPng, texture_atlas::kMaxRawBlockBytes) &&
			    probeRaw(rawPng, decodedBytes, plan.frameW, plan.frameH, /*throwOnLimit=*/true))
			{
				plan.source = LayerSource::DefaultFallback;
				layerSize = std::max(layerSize, static_cast<uint32_t>(std::max(plan.frameW, plan.frameH)));
				continue;
			}
		}

		throw std::runtime_error(std::string("Missing or unreadable required bundled block texture: ") + name);
	}

	layerSize = texture_atlas::checkedLayerSize(layerSize, deviceLimit);
	const size_t totalAtlasBytes = texture_atlas::checkedAtlasBytes(layerSize, layers);
	if (texture_mips::mipLevelCount(layerSize) > imageLimits.maxMipLevels ||
	    VkDeviceSize(texture_mips::chainBytes(layerSize)) * layers > imageLimits.maxResourceSize)
		throw std::runtime_error("Terrain atlas exceeds device image limits");
	built.layerSize = layerSize;

	const size_t layerBytes = static_cast<size_t>(layerSize) * layerSize * 4;
	atlasOut.assign(totalAtlasBytes, 255);

	// Pass 2: stream-decode one layer at a time directly into atlasOut.
	// Count packHits ONLY after custom decode succeeds; on custom decode failure
	// fall back to the bundled layer, and fail hard if a required bundled layer
	// cannot decode.
	auto decodeIntoLayer = [&](const std::vector<uint8_t> &raw, uint32_t layerIdx) -> bool {
		if (raw.empty() || raw.size() > static_cast<size_t>(std::numeric_limits<int>::max()))
			return false;
		int w = 0, h = 0, ch = 0;
		DecodedLayer dl;
		dl.pixels.reset(stbi_load_from_memory(raw.data(), static_cast<int>(raw.size()), &w, &h, &ch, STBI_rgb_alpha));
		if (!dl.pixels || w <= 0 || h <= 0)
			return false;
		int fw = 0, fh = 0;
		blockTextureFrameSize(w, h, fw, fh);
		nnScale(dl.pixels.get(), fw, fh, atlasOut.data() + static_cast<size_t>(layerIdx) * layerBytes,
		        layerSize, layerSize);
		return true;
	};

	for (uint32_t i = 0; i < layers; ++i)
	{
		const auto type = static_cast<TextureType>(i);
		const char *name = blockLayerFile(type);
		const char *fallback = blockLayerFallbackFile(type);
		if (!name)
			continue;

		const LayerPlan &plan = plans[i];
		if (plan.source == LayerSource::Custom &&
		    customPack.readBlockTexture(name, rawPng, texture_atlas::kMaxRawBlockBytes) &&
		    decodeIntoLayer(rawPng, i))
		{
			++built.report.packHits;
			continue;
		}

		if (built.report.packRequested)
			++built.report.packMisses;

		bool decodedDefault = false;
		if (defaultPack.isValid())
		{
			if (defaultPack.readBlockTexture(name, rawPng, texture_atlas::kMaxRawBlockBytes) &&
			    decodeIntoLayer(rawPng, i))
			{
				decodedDefault = true;
			}
			else if (fallback &&
			         defaultPack.readBlockTexture(fallback, rawPng, texture_atlas::kMaxRawBlockBytes) &&
			         decodeIntoLayer(rawPng, i))
			{
				decodedDefault = true;
			}
		}
		if (!decodedDefault)
			throw std::runtime_error(std::string("Failed to decode required bundled block texture: ") + name);
	}

	// Release raw scratch capacity eagerly before companion/mip stages.
	std::vector<uint8_t>().swap(rawPng);

	if (built.report.packInvalid())
	{
		std::cerr << "Resource pack '" << packRoot
				  << "': no block overrides found. Using default block textures.\n";
	}
	else if (built.report.packIncomplete())
	{
		std::cerr << "Resource pack incomplete: " << built.report.packMisses << " of " << layers
				  << " block textures missing (default resource pack used for those).\n";
	}

	return built;
}
// Surface data is linear bytes, independent of the atlas color transfer.
std::vector<uint32_t> buildSurfaceAtlas(const std::string &packRoot, uint32_t albedoSize,
                                       std::span<const uint8_t> albedo)
{
    const uint32_t size = std::min(albedoSize, materials::kMaxSurfaceDetailSize);
    const uint32_t pixels = size * size;
    std::vector<uint32_t> result(1 + pixels * TextureType::COUNT);
    result[0] = size;
    ResourcePackReader customPack(packRoot);
    std::vector<uint8_t> raw, tile(pixels * 4), authored(pixels * 4);
    for (uint32_t layer = 0; layer < TextureType::COUNT; ++layer)
    {
        const auto type = static_cast<TextureType>(layer);
        const size_t start = size_t(layer) * albedoSize * albedoSize * 4;
        nnScale(albedo.data() + start, albedoSize, albedoSize, tile.data(), size, size);

        std::string name = blockLayerFile(type);
        name.replace(name.size() - 4, 4, "_surface.png");
        bool hasAuthored = false;
        if (customPack.isValid() &&
            customPack.readBlockTexture(name, raw, texture_atlas::kMaxCompanionRawBytes))
        {
            int w = 0, h = 0, channels = 0;
            // Accept a single square tile within companion decode budget.
            // Malformed or oversized companions fall back deterministically.
            if (stbi_info_from_memory(raw.data(), static_cast<int>(raw.size()), &w, &h, &channels) &&
                w > 0 && w == h && static_cast<uint32_t>(w) <= texture_atlas::kMaxCompanionDim &&
                size_t(w) * size_t(h) * 4 <= texture_atlas::kMaxCompanionDecodedBytes)
            {
                std::unique_ptr<stbi_uc, decltype(&stbi_image_free)> map(
                    stbi_load_from_memory(raw.data(), static_cast<int>(raw.size()), &w, &h, &channels,
                                          STBI_rgb_alpha),
                    stbi_image_free);
                if (map)
                {
                    materials::boxFilterSurfaceDetail(
                        {map.get(), size_t(w) * h * 4}, static_cast<uint32_t>(w), authored, size);
                    hasAuthored = true;
                }
            }
        }

        for (uint32_t y = 0; y < size; ++y)
            for (uint32_t x = 0; x < size; ++x)
            {
                const uint32_t index = y * size + x;
                const auto *channels = authored.data() + index * 4;
                result[1 + layer * pixels + index] = hasAuthored
                    ? materials::packSurfaceDetail(channels[0], channels[1], channels[2], channels[3])
                    : materials::fallbackSurfaceDetail(tile, size, x, y);
            }
    }
    return result;
}
} // namespace

TextureManager::~TextureManager()
{
	shutdown();
}

void TextureManager::shutdown()
{
	if (!m_context)
		return;
	destroyGpuResources();
	m_context = nullptr;
	m_layerSize = 0;
}

void TextureManager::destroyGpuResources()
{
	if (!m_context)
		return;
	if (m_sampler != VK_NULL_HANDLE)
	{
		vkDestroySampler(m_context->getDevice(), m_sampler, nullptr);
		m_sampler = VK_NULL_HANDLE;
	}
	if (m_surfaces.buffer != VK_NULL_HANDLE)
		destroyBuffer(m_context->getAllocator(), m_surfaces);
	if (m_image.image != VK_NULL_HANDLE)
		destroyImage(m_context->getAllocator(), m_context->getDevice(), m_image);
}

void TextureManager::nearestNeighborScale(const unsigned char *src, int srcW, int srcH,
										  uint8_t *dst, uint32_t dstW, uint32_t dstH)
{
	nnScale(src, srcW, srcH, dst, dstW, dstH);
}

TextureAtlasLoadReport TextureManager::initialize(VkContext &context, ImmediateCommands &imm,
												  const std::string &resourcePackRoot)
{
	const std::string packRoot = trimTrailingSlashes(resourcePackRoot);
	if (!packRoot.empty())
		std::cout << "Resource pack: " << packRoot << "\n";

	// 1) CPU decode — live GPU atlas is not touched yet.
	std::vector<uint8_t> atlas;
    constexpr uint32_t layers = static_cast<uint32_t>(TextureType::COUNT);
    VkImageFormatProperties imageLimits{};
    if (vkGetPhysicalDeviceImageFormatProperties(
            context.getPhysicalDevice(), colorspace::kAlbedoTextureFormat, VK_IMAGE_TYPE_2D,
            VK_IMAGE_TILING_OPTIMAL, VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
            0, &imageLimits) != VK_SUCCESS || layers > imageLimits.maxArrayLayers)
        throw std::runtime_error("Device does not support the terrain atlas image format and layer count");

    const uint32_t deviceLimit = std::min({imageLimits.maxExtent.width, imageLimits.maxExtent.height,
                                          context.getDeviceProperties().limits.maxImageDimension2D});
    const CpuAtlasBuild cpu = buildCpuAtlas(packRoot, deviceLimit, imageLimits, atlas);
    const uint32_t layerSize = cpu.layerSize;
    const uint32_t mipCount = texture_mips::mipLevelCount(layerSize);
    const size_t layerBytes = size_t(layerSize) * layerSize * 4;
    const size_t chainBytes = texture_mips::chainBytes(layerSize);
    const VkDeviceSize uploadBytes = VkDeviceSize(chainBytes) * layers;

    auto surfaceData = buildSurfaceAtlas(packRoot, layerSize, atlas);
    const VkDeviceSize surfaceBytes = surfaceData.size() * sizeof(uint32_t);

	// 2) Build replacement GPU resources into temps.
	AllocatedImage newImage{};
    AllocatedBuffer staging{};
    AllocatedBuffer newSurfaces{};
	VkSampler newSampler = VK_NULL_HANDLE;

	auto cleanupNew = [&]() {
        if (staging.buffer) destroyBuffer(context.getAllocator(), staging);
        if (newSurfaces.buffer) destroyBuffer(context.getAllocator(), newSurfaces);
		if (newSampler != VK_NULL_HANDLE)
		{
			vkDestroySampler(context.getDevice(), newSampler, nullptr);
			newSampler = VK_NULL_HANDLE;
		}
		if (newImage.image != VK_NULL_HANDLE)
			destroyImage(context.getAllocator(), context.getDevice(), newImage);
	};

	// Resolved once up front so the completion log can report it too.
	const auto aniso = texture_mips::resolveAnisotropy(context.samplerAnisotropyEnabled(),
													   context.getDeviceProperties().limits.maxSamplerAnisotropy);
	bool newAllSolidOpaque = true;

	try
	{
		// Static fragment data follows the albedo atlas into device-preferred memory.
		newSurfaces = createBuffer(context.getAllocator(), surfaceBytes,
								   VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
								   VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE);

		VkImageCreateInfo imageInfo{};
		imageInfo.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
		imageInfo.imageType = VK_IMAGE_TYPE_2D;
		imageInfo.extent = {layerSize, layerSize, 1};
		imageInfo.mipLevels = mipCount;
		imageInfo.arrayLayers = layers;
		imageInfo.format = colorspace::kAlbedoTextureFormat;
		imageInfo.tiling = VK_IMAGE_TILING_OPTIMAL;
		imageInfo.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
		imageInfo.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
		imageInfo.samples = VK_SAMPLE_COUNT_1_BIT;
		imageInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;

		VmaAllocationCreateInfo allocInfo{};
		allocInfo.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;

		newImage.format = colorspace::kAlbedoTextureFormat;
		newImage.width = layerSize;
		newImage.height = layerSize;
		newImage.mipLevels = mipCount;
		newImage.arrayLayers = layers;

		if (vmaCreateImage(context.getAllocator(), &imageInfo, &allocInfo, &newImage.image, &newImage.allocation,
						   nullptr) != VK_SUCCESS)
			throw std::runtime_error("Failed to create texture array image");

		VkImageViewCreateInfo viewInfo{};
		viewInfo.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
		viewInfo.image = newImage.image;
		viewInfo.viewType = VK_IMAGE_VIEW_TYPE_2D_ARRAY;
		viewInfo.format = colorspace::kAlbedoTextureFormat;
		viewInfo.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
		viewInfo.subresourceRange.baseMipLevel = 0;
		viewInfo.subresourceRange.levelCount = mipCount;
		viewInfo.subresourceRange.baseArrayLayer = 0;
		viewInfo.subresourceRange.layerCount = layers;

		if (vkCreateImageView(context.getDevice(), &viewInfo, nullptr, &newImage.view) != VK_SUCCESS)
			throw std::runtime_error("Failed to create texture array view");

		staging = createBuffer(
			context.getAllocator(), uploadBytes + surfaceBytes, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, VMA_MEMORY_USAGE_AUTO,
			VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT);
        {
            // Keep the exact mip builder and byte layout without retaining a
            // second full atlas alongside the mapped staging allocation.
            std::vector<uint8_t> layerChain(chainBytes);
            for (uint32_t layer = 0; layer < layers; ++layer)
            {
                texture_mips::generateLayerChain(layerSize, atlas.data() + layer * layerBytes,
                                                  layerChain.data());
                if (newAllSolidOpaque && !blockUsesAlphaCutout(static_cast<TextureType>(layer)))
                {
                    // Cutout threshold is 0.5 -> alpha byte < 128 (< 0.502) could discard
                    // under linear mip/texel filtering.
                    for (size_t a = 3; a < chainBytes; a += 4)
                    {
                        if (layerChain[a] < 128u)
                        {
                            newAllSolidOpaque = false;
                            break;
                        }
                    }
                }
                writeBuffer(context.getAllocator(), staging, layerChain.data(), chainBytes,
                            VkDeviceSize(layer) * chainBytes);
            }
        }
        std::vector<uint8_t>().swap(atlas);
        writeBuffer(context.getAllocator(), staging, surfaceData.data(), surfaceBytes, uploadBytes);
        std::vector<uint32_t>().swap(surfaceData);

		imm.submitAndWait([&](VkCommandBuffer cmd) {
			const VkBufferCopy surfaceCopy{uploadBytes, 0, surfaceBytes};
			vkCmdCopyBuffer(cmd, staging.buffer, newSurfaces.buffer, 1, &surfaceCopy);
			VkBufferMemoryBarrier surfaceReady{VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER};
			surfaceReady.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
			surfaceReady.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
			surfaceReady.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
			surfaceReady.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
			surfaceReady.buffer = newSurfaces.buffer;
			surfaceReady.size = surfaceBytes;
			vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
								 0, 0, nullptr, 1, &surfaceReady, 0, nullptr);

			cmdTransitionImageLayout(cmd, newImage.image, VK_IMAGE_LAYOUT_UNDEFINED,
									 VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_ASPECT_COLOR_BIT, mipCount,
									 layers);

			// One region per (layer, mip level); the staging buffer is laid out
			// layer-major/mip-minor (see texture_mips::buildMipChainAtlas).
			std::vector<VkBufferImageCopy> regions;
			regions.reserve(layers * mipCount);
			for (uint32_t layer = 0; layer < layers; ++layer)
			{
				for (uint32_t level = 0; level < mipCount; ++level)
				{
					VkBufferImageCopy &r = regions.emplace_back();
					r.bufferOffset = texture_mips::chainOffset(layerSize, level) + VkDeviceSize(layer) * chainBytes;
					r.bufferRowLength = 0;
					r.bufferImageHeight = 0;
					r.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
					r.imageSubresource.mipLevel = level;
					r.imageSubresource.baseArrayLayer = layer;
					r.imageSubresource.layerCount = 1;
					const uint32_t mipSize = std::max(layerSize >> level, 1u);
					r.imageOffset = {0, 0, 0};
					r.imageExtent = {mipSize, mipSize, 1};
				}
			}
			vkCmdCopyBufferToImage(cmd, staging.buffer, newImage.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
								   static_cast<uint32_t>(regions.size()), regions.data());

			cmdTransitionImageLayout(cmd, newImage.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
									 VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_ASPECT_COLOR_BIT, mipCount,
									 layers);
		});

		destroyBuffer(context.getAllocator(), staging);

		VkSamplerCreateInfo samplerInfo{};
		samplerInfo.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
		// NEAREST magnification preserves the pixel-art look up close; LINEAR
		// minification + LINEAR mip selection + anisotropy stabilize distant
		// terrain. Mips are generated CPU-side in linear light with
		// alpha-coverage preservation (see Renderer/TextureMips.hpp) so cutout
		// foliage keeps its silhouette at every level.
		samplerInfo.magFilter = VK_FILTER_NEAREST;
		samplerInfo.minFilter = VK_FILTER_LINEAR;
		samplerInfo.addressModeU = VK_SAMPLER_ADDRESS_MODE_REPEAT;
		samplerInfo.addressModeV = VK_SAMPLER_ADDRESS_MODE_REPEAT;
		samplerInfo.addressModeW = VK_SAMPLER_ADDRESS_MODE_REPEAT;
		// Feature-gated: capped at 8x, clamped to the device limit, and cleanly
		// disabled when samplerAnisotropy is unsupported — never a hard requirement.
		samplerInfo.anisotropyEnable = aniso.enabled ? VK_TRUE : VK_FALSE;
		samplerInfo.maxAnisotropy = aniso.maxAnisotropy;
		samplerInfo.borderColor = VK_BORDER_COLOR_INT_OPAQUE_BLACK;
		samplerInfo.unnormalizedCoordinates = VK_FALSE;
		samplerInfo.compareEnable = VK_FALSE;
		samplerInfo.mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR;
		samplerInfo.minLod = 0.0f;
		samplerInfo.maxLod = VK_LOD_CLAMP_NONE;
		samplerInfo.mipLodBias = 0.0f;
		if (vkCreateSampler(context.getDevice(), &samplerInfo, nullptr, &newSampler) != VK_SUCCESS)
			throw std::runtime_error("Failed to create texture sampler");
	}
	catch (...)
	{
		cleanupNew();
		// Live m_image / m_sampler unchanged.
		throw;
	}

	// 3) Commit: destroy previous live atlas only after the new one is fully ready.
	if (m_context)
		destroyGpuResources();

	m_context = &context;
	m_image = newImage;
	m_surfaces = newSurfaces;
	m_sampler = newSampler;
	m_layerSize = layerSize;
	m_allSolidBlocksOpaque = newAllSolidOpaque;
	m_lastReport = cpu.report;

	const std::string anisoText =
		aniso.enabled ? std::to_string(static_cast<int>(aniso.maxAnisotropy)) + std::string("x") : std::string("off");
	std::cout << "Texture array: " << layers << " layers (" << layerSize << "x" << layerSize << ", " << mipCount
			  << " mips, aniso " << anisoText << ", solidFastPath=" << (m_allSolidBlocksOpaque ? "on" : "off")
			  << "), surface detail " << surfaceBytes << " bytes\n";
	return m_lastReport;
}

void TextureManager::swap(TextureManager &other) noexcept {
    using std::swap;
    swap(m_context,other.m_context); swap(m_image,other.m_image); swap(m_sampler,other.m_sampler);
    swap(m_surfaces, other.m_surfaces);
    swap(m_layerSize,other.m_layerSize); swap(m_allSolidBlocksOpaque,other.m_allSolidBlocksOpaque);
    swap(m_lastReport,other.m_lastReport);
}
