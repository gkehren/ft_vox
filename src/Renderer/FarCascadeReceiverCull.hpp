#pragma once

#include <glm/glm.hpp>

#include <algorithm>
#include <array>
#include <cmath>

namespace shadow
{
// An optional second broad phase, only for the last directional cascade.
// Project a conservative receiver pyramid to the light's XY plane. A
// sunward caster projects to the same XY even if it is behind or outside
// the camera; keep the existing cascade depth/caster tests independently.
class FarCascadeReceiverCull
{
public:
	FarCascadeReceiverCull() = default;

	FarCascadeReceiverCull(const glm::mat4 &projection, const glm::mat4 &view,
	                       const glm::vec3 &eye, const glm::mat4 &lightClip,
	                       float maxReceiverDepth, unsigned resolution,
	                       float chunkWidth, float chunkHeight)
	{
		// Contract: centered perspective camera and orthographic light.
		// Outside the supported precision range, leave admission unchanged.
		if (projection[2][3] != -1.f || projection[3][3] != 0.f ||
		    projection[2][0] != 0.f || projection[2][1] != 0.f ||
		    projection[0][0] <= 0.f || projection[1][1] <= 0.f ||
		    lightClip[0][3] != 0.f || lightClip[1][3] != 0.f ||
		    lightClip[2][3] != 0.f || lightClip[3][3] != 1.f ||
		    !std::isfinite(maxReceiverDepth) || maxReceiverDepth <= 0.f ||
		    glm::any(glm::greaterThan(glm::abs(eye), glm::vec3(100000.f))) ||
		    resolution == 0)
			return;

		// Start at the eye, not the last split, to include the preceding
		// blend band and all in-frustum volumetric air samples. The shaft
		// shader's ray origin and basis use this same eye / inverse rotation.
		const glm::dmat4 light(lightClip);
		const glm::dmat3 cameraToWorld = glm::transpose(glm::dmat3(view));
		std::array<glm::dvec2, 5> corners{};
		corners[0] = glm::dvec2(light * glm::dvec4(eye, 1));
		const double reach = maxReceiverDepth;
		for (unsigned i = 0; i < 4; ++i)
		{
			const glm::dvec3 local((i & 1 ? reach : -reach) / projection[0][0],
			                       (i & 2 ? reach : -reach) / projection[1][1], -reach);
			corners[i + 1] = glm::dvec2(light * glm::dvec4(glm::dvec3(eye) + cameraToWorld * local, 1));
		}
		for (const auto p : corners)
			if (!std::isfinite(p.x) || !std::isfinite(p.y))
				return;
		std::sort(corners.begin(), corners.end(), [](auto a, auto b) {
			return a.x < b.x || (a.x == b.x && a.y < b.y);
		});
		std::array<glm::dvec2, 10> hull{};
		unsigned count = 0;
		const auto append = [&](const glm::dvec2 &p, unsigned floor) {
			while (count >= floor + 2)
			{
				const auto a = hull[count - 1] - hull[count - 2];
				const auto b = p - hull[count - 1];
				if (a.x * b.y - a.y * b.x > 0.0)
					break;
				--count;
			}
			hull[count++] = p;
		};
		for (const auto p : corners)
			append(p, 0);
		const auto lowerCount = count;
		for (unsigned i = 4; i-- > 0;)
			append(corners[i], lowerCount - 1);
		if (count < 4 || count > m_planes.size() + 1)
			return;

		// The receiver shifts by at most kMaxFilterTexels + pad texels along its
		// normal, then samples a disk of kMaxFilterTexels: 9 texels in total.
		// Include hardware filtering plus raster/roundoff slack
		// (NDC texel = 2/resolution).
		constexpr double kPcfGuardTexels = 12.0;
		constexpr double kWorldDisplacementGuard = 1.0; // same as caster section tests
		for (unsigned i = 0; i + 1 < count; ++i)
		{
			const auto d = hull[i + 1] - hull[i];
			const double len = glm::length(d);
			if (!(len > 1e-8))
				return;
			const glm::dvec2 n(-d.y / len, d.x / len);
			const glm::dvec3 normal = glm::dvec3(glm::transpose(light) * glm::dvec4(n, 0, 0));
			const auto support = glm::max(normal, glm::dvec3(0)) *
				glm::dvec3(chunkWidth, chunkHeight, chunkWidth);
			const double guard = glm::dot(glm::abs(n), glm::dvec2(2.0 * kPcfGuardTexels / resolution)) +
				glm::dot(glm::abs(normal), glm::dvec3(kWorldDisplacementGuard));
			const double offset = glm::dot(glm::dvec2(light[3]) - hull[i], n) +
				glm::dot(support, glm::dvec3(1)) + guard;
			if (!std::isfinite(offset))
				return;
			m_planes[i] = {normal, offset};
		}
		m_count = count - 1;
	}

	bool accepts(const glm::vec3 &origin) const
	{
		for (unsigned i = 0; i < m_count; ++i)
			if (glm::dot(glm::dvec3(m_planes[i]), glm::dvec3(origin)) + m_planes[i].w < 0.0)
				return false;
		return true;
	}

	bool active() const { return m_count > 0; }

private:
	std::array<glm::dvec4, 5> m_planes{};
	unsigned m_count{0};
};
} // namespace shadow
