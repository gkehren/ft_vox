#pragma once

#include <Vulkan/VkImage.hpp>
#include <Vulkan/VkCommands.hpp>
#include <Vulkan/VkContext.hpp>
#include <Renderer/MinecraftTextures.hpp>
#include <Renderer/ResourcePackReader.hpp>

#include <string>
#include <utils.hpp>

/// Vulkan 2D texture array atlas (one layer per TextureType, size from pack / assets).
/// Hot-reload is failure-atomic: a failed initialize leaves the previous atlas live.
class TextureManager
{
public:
	TextureManager() = default;
	~TextureManager();

	TextureManager(const TextureManager &) = delete;
	TextureManager &operator=(const TextureManager &) = delete;

	/// Build (or rebuild) the atlas from already opened packs, custom first and
	/// bundled for whatever it misses. `packs` is only read during the call.
	/// On failure after a successful prior init, the previous image/sampler remain valid.
	/// Returns pack hit/miss stats (atlas is still valid even if pack is invalid — default pack used).
	TextureAtlasLoadReport initialize(VkContext &context, ImmediateCommands &imm,
									  ResourcePacks &packs);
	void shutdown();
    void swap(TextureManager &other) noexcept;

	VkImageView getImageView() const { return m_image.view; }
	VkImage getImage() const { return m_image.image; }
	VkBuffer surfaceBuffer() const { return m_surfaces.buffer; }
	VkSampler getSampler() const { return m_sampler; }
	VkFormat getFormat() const { return m_image.format; }
	bool isValid() const { return m_image.image != VK_NULL_HANDLE; }
	uint32_t layerSize() const { return m_layerSize; }
	/// True when every non-transparent block texture layer has alpha >= cutout
	/// threshold across all mip levels, so solid-block draws can safely use
	/// early-Z / depth-only pipelines without alpha discard.
	bool allSolidBlocksOpaque() const { return m_allSolidBlocksOpaque; }
	const TextureAtlasLoadReport &lastLoadReport() const { return m_lastReport; }

	/// Transparency policy from kBlockLayers (single source of truth).
	static bool isTransparent(TextureType type) { return blockLayerIsTransparent(type); }

private:
	static void nearestNeighborScale(const unsigned char *src, int srcW, int srcH,
									 uint8_t *dst, uint32_t dstW, uint32_t dstH);
	void destroyGpuResources();

	VkContext *m_context{nullptr};
	AllocatedImage m_image{};
	AllocatedBuffer m_surfaces{};
	VkSampler m_sampler{VK_NULL_HANDLE};
	uint32_t m_layerSize{0};
	bool m_allSolidBlocksOpaque{false};
	TextureAtlasLoadReport m_lastReport{};
};
