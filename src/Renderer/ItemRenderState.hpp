#pragma once

#include <glm/glm.hpp>

#include <cstdint>

/// Derived per-item presentation state (the MobRenderState pattern): the
/// host interpolates the sim snapshot's previous/current positions, resolves
/// the atlas layer through the item registry (ItemId -> placeableBlock),
/// derives the presentation spin/bob from the authoritative age, and samples
/// the bridge's local light. Nothing here is persisted or authoritative.
struct ItemRenderState
{
    glm::vec3 position{0.0f};   // interpolated item feet position (world)
    uint32_t atlasLayer{0};     // block atlas layer (registry placeableBlock ordinal)
    float rotation{0.0f};       // Y spin, radians (presentation-only)
    float bob{0.0f};            // vertical bob offset (presentation-only)
    float localSkylight{-1.0f}; // < 0 = unassigned: host samples the bridge; renderer defaults 1
    glm::vec3 localBlockRgb{0.0f};
};

/// Keep the shipped gameplay anchor at the interpolated feet. The fixed
/// model lift and animated bob are presentation offsets, not motion through
/// the voxel light field. Explicit fixture light overrides take precedence.
template <typename LightSource>
inline void resolveItemRenderLight(ItemRenderState &item, const LightSource &source)
{
    if (item.localSkylight >= 0.0f)
        return;
    const auto light = source.sampleSmoothedLight(item.position);
    item.localSkylight = light.skylight;
    item.localBlockRgb = light.blockRgb;
}
