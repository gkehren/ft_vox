#include "MobTextures.hpp"
#include <stb_image/stb_image.h>
#include <limits>
#include <memory>
#include <stdexcept>

namespace
{
void freeStbiPixels(uint8_t *ptr)
{
    if (ptr)
        stbi_image_free(ptr);
}

constexpr std::array<const char *, 6> kMobAliases{
    {"cow/cow.png", "pig/pig.png", "sheep/sheep.png", "chicken.png",
     "sheep/sheep_fur.png", "sheep/sheep_wool_undercoat.png"}};
} // namespace

DecodedMobImage loadSingleMobTexture(size_t index, ResourcePackReader &custom,
                                     ResourcePackReader &fallback, bool customRequested,
                                     MobTextureReport &report)
{
    if (index >= kMobTextures.size())
        throw std::out_of_range("Mob texture index out of range");

    DecodedMobImage decoded{};
    std::vector<uint8_t> png;
    auto tryDecode = [&](ResourcePackReader &reader, const char *name) -> bool {
        if (!reader.readEntityTexture(name, png, ResourcePackReader::kDefaultEntityByteLimit))
            return false;
        if (png.size() > static_cast<size_t>(std::numeric_limits<int>::max()))
            return false;
        int w = 0, h = 0, c = 0;
        if (!stbi_info_from_memory(png.data(), int(png.size()), &w, &h, &c) || w < 1 || h < 1 ||
            w > 4096 || h > 4096)
            return false;
        // Both modern 64x64 and classic 64x32 cow/pig layouts are supported.
        if (w % 64 || (h != w && h * 2 != w) || (index >= 2 && h * 2 != w))
            return false;
        if (size_t(w) * size_t(h) * 4 > kMaxMobTexelBytes)
            return false;
        uint8_t *pixels = stbi_load_from_memory(png.data(), int(png.size()), &w, &h, &c, 4);
        if (!pixels)
            return false;
        decoded.width = w;
        decoded.height = h;
        decoded.pixels = {pixels, &freeStbiPixels};
        return true;
    };

    if (tryDecode(custom, kMobTextures[index]) || tryDecode(custom, kMobAliases[index]))
    {
        ++report.hits;
        return decoded;
    }

    if (customRequested)
        ++report.misses;
    if (!tryDecode(fallback, kMobTextures[index]))
        throw std::runtime_error(std::string("Missing default mob texture: ") + kMobTextures[index]);
    return decoded;
}

MobTexturePack loadMobTextures(const std::string &customPath, const std::string &defaultPath)
{
    ResourcePacks packs(customPath, defaultPath);
    return loadMobTextures(packs);
}

MobTexturePack loadMobTextures(ResourcePacks &packs)
{
    MobTexturePack result;
    size_t totalBytes = 0;
    for (size_t i = 0; i < kMobTextures.size(); ++i)
    {
        DecodedMobImage img = loadSingleMobTexture(i, packs.custom(), packs.bundled(), packs.customRequested(),
                                                   result.report);
        const size_t bytes = size_t(img.width) * size_t(img.height) * 4;
        if (bytes > kMaxMobTexelBytes - totalBytes)
            throw std::runtime_error("Mob texture pack exceeds 64 MiB aggregate CPU texel budget");
        totalBytes += bytes;
        result.images[i] = {img.width, img.height,
                            std::vector<uint8_t>(img.pixels.get(), img.pixels.get() + bytes)};
    }
    return result;
}
