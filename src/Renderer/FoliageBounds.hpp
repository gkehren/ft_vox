#pragma once

#include <glm/glm.hpp>

namespace foliage
{
// Shared conservative envelope for terrain.vert and shadow.vert. Both run
// foliage_wind.inc.glsl: with max stock wind 0.14 and |sway| <= 1.08,
// |0.18*branch + ripple| <= 0.31, every axis moves less than 0.2 blocks.
// Keep the existing one-block section margin on the containing column as
// well so the broad phase cannot false-reject that padded geometry.
// Revisit this bound when the shared wind shader/material amplitude changes.
inline constexpr float kBoundsPad = 1.f;
inline constexpr float kHorizontalRadiusPad = 1.415f * kBoundsPad;

inline float planeMargin(const glm::vec3 &normal)
{
	return glm::dot(glm::abs(normal), glm::vec3(kBoundsPad));
}
} // namespace foliage
