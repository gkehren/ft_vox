#pragma once

#include "Renderer/ShadowCascades.hpp"

#include <cmath>
#include <cstddef>
#include <span>

namespace opaque
{
// Fail open if the frame has no usable clip transform. Validate once
// per frame, outside the draw loop.
inline bool validClip(const glm::mat4 &clip)
{
	const float det = glm::determinant(clip);
	return std::isfinite(det) && det != 0.f;
}

// The shadow helper tests a generic Vulkan clip volume (including Z in
// [0,w]). Pass the camera's projection * view, not a light-space matrix.
// The same one-block margin protects section seams and displaced foliage.
template <std::size_t SectionCount, class Draw>
std::span<const Draw> visibleSections(const shadow::CascadeCasterCull<SectionCount> &camera,
                                      std::span<const Draw> draws)
{
	// The committed LOD range spans the whole column. Do not infer bounds
	// from (possibly newer) voxel occupancy or a pending replacement mesh.
	if (draws.empty() || draws.front().opaqueSection >= SectionCount)
		return draws;

	const auto distances = camera.planeDistances(glm::vec3(draws.front().chunkOrigin));
	const auto visible = [&](const Draw &draw) {
		return camera.intersectsSection(distances, draw.opaqueSection);
	};

	// ChunkGpu builds the cache in ascending section order. Each plane's
	// support distance is affine in section Y, so the accepted bands form
	// one interval, even with holes in the cache. Fully retained columns
	// need only two tests and the caller keeps its contiguous copy.
	while (!draws.empty() && !visible(draws.front()))
		draws = draws.subspan(1);
	while (draws.size() > 1 && !visible(draws.back()))
		draws = draws.first(draws.size() - 1);
	return draws;
}
} // namespace opaque
