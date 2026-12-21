#pragma once
#include "VoxelCollision.hpp"
#include <utils.hpp>

namespace physics
{
// Physical behavior is an explicit gameplay policy, deliberately independent
// of render shape and transparency: moving a block from Cube to Cross must
// never silently change its collision medium.
inline Cell blockCell(TextureType type)
{
    // Defensive range check (issue #480): invalid block ordinals (negative,
    // COUNT sentinel, values > AIR) must never fail open as available solid
    // terrain — return an unknown (unavailable, non-solid) cell.
    const int raw = static_cast<int>(type);
    if (type != AIR && (raw < 0 || raw >= static_cast<int>(TextureType::COUNT)))
        return {};

    const BlockMedium contained = blockContainedMedium(type);
    Medium medium = Medium::Air;
    if (contained == BlockMedium::Water)
        medium = Medium::Water;
    else if (contained == BlockMedium::Lava)
        medium = Medium::Lava;

    switch (type)
    {
    case AIR:
    case SHORT_GRASS:
    case FERN:
    case WILDFLOWER:
    case DRY_SHRUB:
    case LILY_PAD:
    case WATER:
    case KELP:
    case KELP_TOP:
    case SEAGRASS:
    case LAVA:
        return {true, false, medium};

    default:
        return {true, true, medium};
    }
}
} // namespace physics
