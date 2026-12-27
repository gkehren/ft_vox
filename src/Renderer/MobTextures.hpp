#pragma once
#include <Renderer/ResourcePackReader.hpp>
#include <array>
#include <cstddef>
#include <memory>
#include <string>
#include <vector>

inline constexpr size_t kMaxMobTexelBytes = 64u * 1024u * 1024u;
inline constexpr size_t kMaxMobReloadAggregateBytes = 128u * 1024u * 1024u;

struct MobTextureReport
{
    int hits{}, misses{};
};
struct MobTexturePixels
{
    int width{}, height{};
    std::vector<uint8_t> rgba;
};
struct DecodedMobImage
{
    int width{}, height{};
    std::unique_ptr<uint8_t, void (*)(uint8_t *)> pixels{nullptr, nullptr};
};
inline constexpr std::array<const char *, 6> kMobTextures{
    {"cow/cow_temperate.png", "pig/pig_temperate.png", "sheep/sheep.png", "chicken/chicken_temperate.png",
     "sheep/sheep_wool.png", "sheep/sheep_wool_undercoat.png"}};
struct MobTexturePack
{
    std::array<MobTexturePixels, 6> images;
    MobTextureReport report;
};
/// Stream-decode a single mob texture (zero stb-to-vector copy). Throws if the
/// required default texture is missing or cannot decode.
DecodedMobImage loadSingleMobTexture(size_t index, ResourcePackReader &custom,
                                     ResourcePackReader &fallback, bool customRequested,
                                     MobTextureReport &report);
MobTexturePack loadMobTextures(ResourcePacks &packs);
MobTexturePack loadMobTextures(const std::string &customPath, const std::string &defaultPath);
