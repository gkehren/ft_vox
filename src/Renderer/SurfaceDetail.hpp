#pragma once

#include "Renderer/ColorSpace.hpp"

#include <glm/glm.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <span>

namespace materials
{
constexpr uint32_t kMaxSurfaceDetailSize = 32;

inline uint32_t packSurfaceDetail(uint8_t u, uint8_t v, uint8_t roughness, uint8_t weight)
{
    return uint32_t(u) | (uint32_t(v) << 8) | (uint32_t(roughness) << 16) | (uint32_t(weight) << 24);
}

// Area-average authored linear bytes. Integer overlap weights include partial
// source texels when the authored and destination grids do not divide evenly.
// Cost is O(sourceSide^2) per layer, not O(targetSide^2): a 4096-square
// companion is integrated in full. Block averages would need an integral image
// if that ceiling ever becomes a real authoring target.
inline void boxFilterSurfaceDetail(std::span<const uint8_t> source, uint32_t sourceSide,
                                   std::span<uint8_t> target, uint32_t targetSide)
{
    if (sourceSide == 0 || targetSide == 0 ||
        source.size() < size_t(sourceSide) * sourceSide * 4 ||
        target.size() < size_t(targetSide) * targetSide * 4)
        return;
    const uint64_t area = uint64_t(sourceSide) * sourceSide;
    for (uint32_t y = 0; y < targetSide; ++y)
        for (uint32_t x = 0; x < targetSide; ++x)
        {
            const uint32_t left = x * sourceSide, right = left + sourceSide;
            const uint32_t top = y * sourceSide, bottom = top + sourceSide;
            std::array<uint64_t, 4> sum{};
            for (uint32_t sy = top / targetSide; sy * targetSide < bottom; ++sy)
                for (uint32_t sx = left / targetSide; sx * targetSide < right; ++sx)
                {
                    const uint32_t width = std::min(right, (sx + 1) * targetSide) -
                                           std::max(left, sx * targetSide);
                    const uint32_t height = std::min(bottom, (sy + 1) * targetSide) -
                                            std::max(top, sy * targetSide);
                    for (size_t c = 0; c < sum.size(); ++c)
                        sum[c] += uint64_t(width) * height * source[(sy * sourceSide + sx) * 4 + c];
                }
            for (size_t c = 0; c < sum.size(); ++c)
                target[(y * targetSide + x) * 4 + c] = static_cast<uint8_t>((sum[c] + area / 2) / area);
        }
}

// Wrapped central difference on resolved albedo, with pigment and cutout
// edges suppressed. Authored maps are the way to encode deliberate relief.
inline uint32_t fallbackSurfaceDetail(std::span<const uint8_t> rgba, uint32_t side, uint32_t x, uint32_t y)
{
    const auto pixel = [&](uint32_t px, uint32_t py) { return rgba.data() + (py * side + px) * 4; };
    const auto *centre = pixel(x, y);
    const auto rgb = [](const uint8_t *p) {
        return glm::vec3(p[0], p[1], p[2]) / 255.f;
    };
    const auto height = [&](const uint8_t *p) {
        return std::sqrt(glm::dot(colorspace::srgbToLinear(rgb(p)), colorspace::kRec709Luma));
    };
    const glm::vec3 base = rgb(centre);
    const float centreHeight = height(centre);
    const auto delta = [&](const uint8_t *p) {
        if (p[3] < 128 || centre[3] < 128)
            return 0.f;
        const glm::vec3 diff = rgb(p) - base;
        const glm::vec3 chroma = diff - glm::vec3(glm::dot(diff, colorspace::kRec709Luma));
        const float similarPigment = 1.f - glm::smoothstep(0.06f, 0.30f, glm::length(chroma));
        return (height(p) - centreHeight) * similarPigment;
    };
    const auto encode = [](float slope) {
        return static_cast<uint8_t>(128 + std::lround(127.f * std::clamp(slope, -1.f, 1.f)));
    };
    return packSurfaceDetail(
        encode(delta(pixel((x + 1) % side, y)) - delta(pixel((x + side - 1) % side, y))),
        encode(delta(pixel(x, (y + 1) % side)) - delta(pixel(x, (y + side - 1) % side))), 0, 0);
}
} // namespace materials
