#include "Renderer/OpaqueSectionCull.hpp"
#include "TestMain.hpp"

#include <array>
#include <limits>
#include <span>

namespace
{
struct Draw
{
	glm::ivec3 chunkOrigin;
	unsigned opaqueSection;
};

using Cull = shadow::CascadeCasterCull<16>;
using Draws = std::span<const Draw>;

// Independent oracle: transform all eight padded corners, then reject
// only if every corner lies outside the same Vulkan homogeneous plane.
bool intersects(const glm::mat4 &clip, const Draw &draw)
{
	unsigned outside = 63;
	for (unsigned i = 0; i < 8; ++i)
	{
		auto corner = glm::vec3(draw.chunkOrigin) + glm::vec3(
			i & 1 ? 17.f : -1.f, draw.opaqueSection * 16.f + (i & 2 ? 17.f : -1.f), i & 4 ? 17.f : -1.f);
		// Avoid rounding w and z to equality at distant clip planes.
		const auto p = glm::dmat4(clip) * glm::dvec4(corner, 1.0);
		outside &= (p.x < -p.w) | ((p.x > p.w) << 1) | ((p.y < -p.w) << 2) |
		           ((p.y > p.w) << 3) | ((p.z < 0.f) << 4) | ((p.z > p.w) << 5);
	}
	return outside == 0;
}

void checkCamera(const glm::mat4 &clip)
{
	CHECK(opaque::validClip(clip), "valid camera accepted");
	const Cull camera(clip, 16, 256, 16);
	unsigned retained = 0;
	unsigned rejected = 0;
	for (int x = -8; x <= 8; ++x)
		for (int z = -8; z <= 8; ++z)
		{
			std::array<Draw, 16> cache{};
			for (unsigned i = 0; i < cache.size(); ++i)
				cache[i] = {{16 * x, 0, 16 * z}, i};
			const auto visible = opaque::visibleSections(camera, Draws(cache));
			std::size_t next = 0;
			for (const Draw &draw : cache)
			{
				if (!intersects(clip, draw))
				{
					++rejected;
					continue;
				}
				CHECK(next < visible.size() && &visible[next] == &draw, "visible section lost or reordered");
				++next;
				++retained;
			}
			CHECK(visible.size() == next, "unexpected section retained");
		}
	CHECK(retained > 0 && rejected > 0, "exercise both paths");
}
} // namespace

int main()
{
	glm::mat4 invalid(1.f);
	invalid[3][0] = std::numeric_limits<float>::quiet_NaN();
	CHECK(!opaque::validClip(invalid), "non-finite camera falls back to column culling");
	CHECK(!opaque::validClip(glm::mat4(0.f)), "singular camera falls back to column culling");

	// Both neighboring sections can intrude into this narrow band by wind.
	const Cull band(glm::ortho(-8.f, 8.f, 16.75f, 31.25f, 0.1f, 80.f), 16, 256, 16);
	const glm::ivec3 origin(-16, 0, -32);
	const Draw sparse[] = {{origin, 0}, {origin, 2}, {origin, 5}};
	const auto retained = opaque::visibleSections(band, Draws(sparse));
	CHECK(retained.size() == 2 && retained.data() == sparse, "preserve seam margin and sparse order");
	CHECK(opaque::visibleSections(band, Draws(sparse).last(1)).empty(), "reject off-screen single draw");
	CHECK(opaque::visibleSections(band, Draws{}).empty(), "empty cache");
	const Draw lod[] = {{origin, 16}};
	CHECK(opaque::visibleSections(band, Draws(lod)).size() == 1, "full-height LOD is column-culled only");

	const auto view = glm::lookAt(glm::vec3(-45.f, 88.f, 12.f), glm::vec3(3.f, 67.f, -8.f), glm::vec3(0, 1, 0));
	checkCamera(glm::perspective(glm::radians(80.f), 3440.f / 1440.f, 0.1f, 4000.f) * view);
	checkCamera(glm::perspective(glm::radians(80.f), 3440.f / 1440.f, 0.1f, 176.f) * view);
	checkCamera(glm::ortho(-54.f, 54.f, -36.f, 36.f, -120.f, 120.f) * view);
	return testmain::exitCode();
}
