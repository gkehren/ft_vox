#pragma once

#include "Renderer/ColorSpace.hpp"

#include <cstdint>
#include <span>

namespace materials
{
constexpr uint32_t kMaxSurfaceDetailSize = 32;

inline uint32_t packSurfaceDetail(uint8_t u, uint8_t v, uint8_t roughness, uint8_t weight)
{
    return uint32_t(u) | (uint32_t(v) << 8) | (uint32_t(roughness) << 16) | (uint32_t(weight) << 24);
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
