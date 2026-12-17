#pragma once

#include <array>
#include <cstdint>

// Four world-aligned samples at local (0,0), (8,0), (0,8), (8,8).
// Signed downstream potential, zero for still or absent drainage.
// Generated alongside stage, never persisted or used by simulation.
struct DrainageSample
{
    int8_t x{}, z{};
    bool basin{};
};
using DrainageSamples = std::array<DrainageSample, 4>;


// The final ocean-stage ownership is deliberately neutral. A submerged
// mouth must overwrite any inland reach that already painted this site;
// geometry keeps the existing stage/height rules.
inline void publishDrainageLatticeSample(DrainageSamples *samples, int x, int z,
                                         DrainageSample sample)
{
    if (samples && (x == 0 || x == 8) && (z == 0 || z == 8))
        (*samples)[z / 8 * 2 + x / 8] = sample;
}
