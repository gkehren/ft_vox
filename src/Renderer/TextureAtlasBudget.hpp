#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <stdexcept>

namespace texture_atlas
{
// A mixed pack promotes every layer to the largest rounded tile. Cap that
// normalization to keep the dense base and upload payloads bounded.
inline constexpr uint32_t kMaxLayerSize = 512;
inline constexpr size_t kMaxDecodedBytes = 128u * 1024u * 1024u;
inline constexpr size_t kMaxRawBlockBytes = 16u * 1024u * 1024u;
inline constexpr size_t kMaxCompanionRawBytes = 16u * 1024u * 1024u;
inline constexpr uint32_t kMaxCompanionDim = 2048;
inline constexpr size_t kMaxCompanionDecodedBytes = 16u * 1024u * 1024u;

inline uint32_t checkedLayerSize(uint32_t requested, uint32_t deviceLimit)
{
    const uint32_t limit = std::min(deviceLimit, kMaxLayerSize);
    if (requested > limit || limit < 16)
        throw std::runtime_error("Terrain atlas tile exceeds supported size (maximum 512 or device limit)");
    uint32_t size = 16;
    while (size < requested)
        size *= 2;
    if (size > limit)
        throw std::runtime_error("Rounded terrain atlas tile exceeds device limit");
    return size;
}

inline size_t checkedDecodedBytes(uint32_t width, uint32_t height, size_t used)
{
    if (used > kMaxDecodedBytes || width == 0 || height == 0 ||
        width > (kMaxDecodedBytes - used) / 4 / height)
        throw std::runtime_error("Terrain atlas decoded image budget exceeds 128 MiB");
    return size_t(width) * height * 4;
}

inline size_t checkedAtlasBytes(uint32_t layerSize, uint32_t layers)
{
    if (layerSize == 0 || layers == 0)
        throw std::runtime_error("Terrain atlas has zero dimensions");
    const size_t maxPixels = kMaxDecodedBytes / 4;
    if (size_t(layerSize) > maxPixels / layerSize)
        throw std::runtime_error("Terrain atlas layer exceeds 128 MiB budget");
    const size_t layerPixels = size_t(layerSize) * layerSize;
    if (size_t(layers) > maxPixels / layerPixels)
        throw std::runtime_error("Terrain atlas normalized buffer exceeds 128 MiB budget");
    return layerPixels * layers * 4;
}
}
