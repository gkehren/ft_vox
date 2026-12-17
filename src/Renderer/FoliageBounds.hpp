#pragma once

#include <glm/glm.hpp>

namespace foliage
{
// Shared conservative envelope for terrain.vert and shadow.vert. Both run
// Phase F wind (#451): max stock strength 0.16, weather multiplier
// <= 1.18, |sway| <= 1.15, |0.18*branch + ripple| <= 0.31.
// The orthogonal horizontal axes bound travel by
// 0.16 * 1.18 * hypot(1.15, 0.31) < 0.23 blocks, with less vertical motion.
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
