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
