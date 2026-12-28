#pragma once

#include "Renderer/FoliageBounds.hpp"
#include "Renderer/ShadowCascades.hpp"

#include <glm/glm.hpp>
#include <glm/gtc/matrix_access.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>

/// Which part of each shadow cascade the frame can sample, and which casters
/// can darken it (issues #393 and #610). Both answers are conservative and
/// come from the current frame only, so a cascade that is skipped or trimmed
/// never changes a pixel and never lags behind the camera.
namespace shadow
{
/// The receiver tests need a centered perspective camera within the range
/// where world positions keep sub-block precision.
inline bool supportedReceiverCamera(const glm::mat4 &projection, const glm::vec3 &eye)
{
	return projection[2][3] == -1.f && projection[3][3] == 0.f &&
	       projection[2][0] == 0.f && projection[2][1] == 0.f &&
	       projection[0][0] > 0.f && projection[1][1] > 0.f &&
	       !glm::any(glm::greaterThan(glm::abs(eye), glm::vec3(100000.f)));
}

/// World-space planes through the eye, normals pointing into the view.
inline std::array<glm::vec3, 4> viewSideNormals(const glm::mat4 &projection, const glm::mat4 &view)
{
	const glm::mat3 cameraToWorld = glm::transpose(glm::mat3(view));
	const float x = projection[0][0], y = projection[1][1];
	return {cameraToWorld * glm::normalize(glm::vec3(x, 0.f, -1.f)),
	        cameraToWorld * glm::normalize(glm::vec3(-x, 0.f, -1.f)),
	        cameraToWorld * glm::normalize(glm::vec3(0.f, y, -1.f)),
	        cameraToWorld * glm::normalize(glm::vec3(0.f, -y, -1.f))};
}

inline glm::vec3 viewFront(const glm::mat4 &view)
{
	return -glm::vec3(glm::row(view, 2));
}

/// View-depth interval of one cascade that holds receivers.
struct ReceiverSlice
{
	float nearDepth{0.f};
	float farDepth{-1.f};
	bool empty() const { return farDepth < nearDepth; }
};

/// Collects everything that samples the shadow map this frame: terrain, water,
/// mobs, dropped items and the air crossed by light shafts. A new consumer of
/// csm.inc.glsl must be added here, or its cascade may be left cleared.
class ReceiverSlices
{
public:
	/// `splits` is FrameUBO::cascadeSplits: far bounds, then the cascade count.
	ReceiverSlices(const glm::mat4 &projection, const glm::mat4 &view, const glm::vec3 &eye,
	               const glm::vec4 &splits)
		: m_eye(eye), m_front(viewFront(view)), m_count(std::clamp(int(splits.w), 0, kCascadeCount))
	{
		for (int c = 0; c < m_count; ++c)
		{
			m_splitStart[c] = c == 0 ? 0.f : splits[c - 1];
			// The shader blends into the next cascade over the end of the
			// previous one (sampleDirectionalShadow).
			const float previous = c < 2 ? 0.1f : splits[c - 2];
			const float band = c == 0 ? 0.f : kCascadeBlendFraction * std::max(splits[c - 1] - previous, 1.f);
			m_bounds[c] = {m_splitStart[c] - band - kDepthSlack, splits[c] + kDepthSlack};
		}
		if (m_count > 0)
			m_reach = splits[m_count - 1];
		if (supportedReceiverCamera(projection, eye))
			m_sides = viewSideNormals(projection, view);
		else
			m_slices = m_bounds; // fail open
	}

	/// True when adding the box would widen a slice. Lets the caller skip the
	/// sections of a chunk whose whole column is already covered.
	bool extends(const glm::vec3 &min, const glm::vec3 &max) const
	{
		const ReceiverSlice depths = visibleDepths(min, max);
		for (int c = 0; c < m_count; ++c)
		{
			const ReceiverSlice part = clip(depths, c);
			if (!part.empty() && (m_slices[c].empty() || part.nearDepth < m_slices[c].nearDepth ||
			                      part.farDepth > m_slices[c].farDepth))
				return true;
		}
		return false;
	}

	void addBox(const glm::vec3 &min, const glm::vec3 &max)
	{
		const ReceiverSlice depths = visibleDepths(min, max);
		for (int c = 0; c < m_count; ++c)
			merge(c, clip(depths, c));
	}

	void addSphere(const glm::vec3 &center, float radius) { addBox(center - radius, center + radius); }

	/// Light shafts sample the air of the whole view up to `reach`, whatever
	/// stands in it. csmSamplePointLit does not blend cascades.
	void addAir(float reach)
	{
		const float end = std::min(reach, m_reach);
		for (int c = 0; c < m_count; ++c)
			if (m_splitStart[c] < end)
				merge(c, clip({m_splitStart[c] - kDepthSlack, end + kDepthSlack}, c));
	}

	const std::array<ReceiverSlice, kCascadeCount> &slices() const { return m_slices; }

private:
	static constexpr float kDepthSlack = 0.25f; // blocks, for interpolated view depth

	ReceiverSlice clip(const ReceiverSlice &depths, int c) const
	{
		return {std::max(depths.nearDepth, m_bounds[c].nearDepth), std::min(depths.farDepth, m_bounds[c].farDepth)};
	}

	void merge(int c, const ReceiverSlice &part)
	{
		if (part.empty())
			return;
		auto &slice = m_slices[c];
		slice = slice.empty() ? part
		                      : ReceiverSlice{std::min(slice.nearDepth, part.nearDepth),
		                                      std::max(slice.farDepth, part.farDepth)};
	}

	/// Depth range of a box, empty when it is out of view or shadow range.
	ReceiverSlice visibleDepths(const glm::vec3 &min, const glm::vec3 &max) const
	{
		const glm::vec3 center = 0.5f * (min + max) - m_eye;
		const glm::vec3 extent = 0.5f * (max - min) + foliage::kBoundsPad;
		// Receivers fade out by horizontal distance too (receiverRange).
		const glm::vec2 gap = glm::max(glm::abs(glm::vec2(center.x, center.z)) - glm::vec2(extent.x, extent.z), 0.f);
		if (glm::dot(gap, gap) >= m_reach * m_reach)
			return {};
		for (const auto &side : m_sides)
			if (glm::dot(side, center) + glm::dot(glm::abs(side), extent) < 0.f)
				return {};
		const float depth = glm::dot(m_front, center);
		const float radius = glm::dot(glm::abs(m_front), extent);
		return {depth - radius, depth + radius};
	}

	glm::vec3 m_eye;
	glm::vec3 m_front;
	int m_count;
	float m_reach{0.f};
	std::array<float, kCascadeCount> m_splitStart{};
	std::array<glm::vec3, 4> m_sides{};
	std::array<ReceiverSlice, kCascadeCount> m_bounds{};
	std::array<ReceiverSlice, kCascadeCount> m_slices{};
};

/// Rejects casters whose shadow cannot reach the receivers of one cascade: the
/// view between the slice depths, swept toward the light. It never looks at the
/// camera frustum alone, so a caster behind or beside the camera stays as long
/// as it stands between a receiver and the light.
template <std::size_t SectionCount>
class ShadowReceiverCull
{
public:
	static constexpr std::size_t kMaxPlanes = 11; // 5 hull edges, 4 view sides, near, far
	using PlaneValues = std::array<double, kMaxPlanes>;

	ShadowReceiverCull() = default;

	ShadowReceiverCull(const glm::mat4 &projection, const glm::mat4 &view, const glm::vec3 &eye,
	                   const glm::mat4 &lightClip, const ReceiverSlice &slice, unsigned resolution,
	                   float width, float height, float sectionHeight)
		: m_width(width), m_height(height), m_sectionHeight(sectionHeight)
	{
		// Outside the supported range, leave admission unchanged.
		if (!supportedReceiverCamera(projection, eye) ||
		    lightClip[0][3] != 0.f || lightClip[1][3] != 0.f ||
		    lightClip[2][3] != 0.f || lightClip[3][3] != 1.f ||
		    !std::isfinite(slice.farDepth) || slice.farDepth <= 0.f || resolution == 0)
			return;

		if (!addLightHull(projection, view, eye, glm::dmat4(lightClip), slice.farDepth, resolution))
		{
			m_count = 0;
			return;
		}

		// A caster is a receiver point moved toward the light. A plane whose
		// inside faces the light therefore still bounds it after the move.
		const glm::dvec3 towardLight = -glm::normalize(glm::dvec3(glm::row(lightClip, 2)));
		const double lightScale = std::min(glm::length(glm::dvec3(glm::row(lightClip, 0))),
		                                   glm::length(glm::dvec3(glm::row(lightClip, 1))));
		const double filterGuard = 2.0 * kFilterGuardTexels / (resolution * lightScale);
		const auto addViewPlane = [&](const glm::vec3 &inward, double offset) {
			const glm::dvec3 normal(inward);
			if (glm::dot(normal, towardLight) >= 0.0)
				addPlane(normal, offset - glm::dot(normal, glm::dvec3(eye)) + filterGuard);
		};
		for (const auto &side : viewSideNormals(projection, view))
			addViewPlane(side, 0.0);
		const glm::vec3 front = viewFront(view);
		addViewPlane(front, -double(slice.nearDepth));
		addViewPlane(-front, double(slice.farDepth));
	}

	/// Distances of a chunk origin, to reuse for all its sections.
	PlaneValues planeDistances(const glm::vec3 &origin) const
	{
		PlaneValues distances{};
		for (unsigned i = 0; i < m_count; ++i)
			distances[i] = glm::dot(m_planes[i].normal, glm::dvec3(origin)) + m_planes[i].offset;
		return distances;
	}

	bool intersectsChunk(const PlaneValues &distances) const
	{
		for (unsigned i = 0; i < m_count; ++i)
			if (distances[i] + std::max(m_planes[i].normal.y, 0.0) * m_height < 0.0)
				return false;
		return true;
	}

	/// Requires intersectsChunk(distances). LOD ranges carry the sentinel
	/// section index and cover the full height, so they are chunk-culled only.
	bool intersectsSection(const PlaneValues &distances, std::size_t section) const
	{
		if (section >= SectionCount)
			return true;
		const double bottom = double(section) * m_sectionHeight;
		for (unsigned i = 0; i < m_count; ++i)
		{
			const double y = m_planes[i].normal.y;
			if (distances[i] + y * (y >= 0.0 ? bottom + m_sectionHeight : bottom) < 0.0)
				return false;
		}
		return true;
	}

	bool active() const { return m_count > 0; }

private:
	// The receiver shifts by at most kMaxFilterTexels + pad texels along its
	// normal, then samples a disk of kMaxFilterTexels: 9 texels in total.
	// Include hardware filtering plus raster/roundoff slack.
	static constexpr double kFilterGuardTexels = 12.0;

	struct Plane
	{
		glm::dvec3 normal;
		double offset; // includes the horizontal chunk support and caster padding
	};

	void addPlane(const glm::dvec3 &normal, double offset)
	{
		m_planes[m_count++] = {normal, offset + (std::max(normal.x, 0.0) + std::max(normal.z, 0.0)) * m_width +
		                                   foliage::planeMargin(glm::vec3(normal))};
	}

	/// Planes parallel to the light around the receiver pyramid, seen from the
	/// light. The pyramid starts at the eye, which covers any slice start.
	bool addLightHull(const glm::mat4 &projection, const glm::mat4 &view, const glm::vec3 &eye,
	                  const glm::dmat4 &light, double reach, unsigned resolution)
	{
		const glm::dmat3 cameraToWorld = glm::transpose(glm::dmat3(view));
		std::array<glm::dvec2, 5> corners{};
		corners[0] = glm::dvec2(light * glm::dvec4(eye, 1));
		for (unsigned i = 0; i < 4; ++i)
		{
			const glm::dvec3 local((i & 1 ? reach : -reach) / projection[0][0],
			                       (i & 2 ? reach : -reach) / projection[1][1], -reach);
			corners[i + 1] = glm::dvec2(light * glm::dvec4(glm::dvec3(eye) + cameraToWorld * local, 1));
		}
		for (const auto p : corners)
			if (!std::isfinite(p.x) || !std::isfinite(p.y))
				return false;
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
		if (count < 4 || count > corners.size() + 1)
			return false;

		for (unsigned i = 0; i + 1 < count; ++i)
		{
			const auto d = hull[i + 1] - hull[i];
			const double len = glm::length(d);
			if (!(len > 1e-8))
				return false;
			const glm::dvec2 n(-d.y / len, d.x / len);
			const glm::dvec3 normal = glm::dvec3(glm::transpose(light) * glm::dvec4(n, 0, 0));
			// NDC texel = 2/resolution.
			const double guard = glm::dot(glm::abs(n), glm::dvec2(2.0 * kFilterGuardTexels / resolution));
			const double offset = glm::dot(glm::dvec2(light[3]) - hull[i], n) + guard;
			if (!std::isfinite(offset))
				return false;
			addPlane(normal, offset);
		}
		return true;
	}

	std::array<Plane, kMaxPlanes> m_planes{};
	unsigned m_count{0};
	double m_width{0.0};
	double m_height{0.0};
	double m_sectionHeight{0.0};
};
} // namespace shadow
