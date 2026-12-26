#pragma once

/// Cascaded shadow map math: splits, frustum-slice light matrices, bias/blend helpers.
/// Used by WorldRenderer / ShadowPass and unit tests.

#include "Renderer/FoliageBounds.hpp"

#include <glm/glm.hpp>
#include <glm/gtc/matrix_access.hpp>
#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <optional>

namespace shadow
{

inline constexpr int kCascadeCount = 3;
// A caster can reach the receiver from one world height above and up
// to the UI limit horizontally. Budget the diagonal plus filtering room.
inline constexpr float kMaxCasterReach = 320.f;
inline constexpr float kLightDepthPad = 424.f;

/// Conservative chunk and section tests against one Vulkan clip volume.
/// Project the chunk origin to per-plane distances once, then reuse them for
/// all its committed draws.
template <std::size_t SectionCount>
class CascadeCasterCull
{
public:
	using PlaneValues = std::array<float, 6>;

	CascadeCasterCull(const glm::mat4 &clip, float width, float height, float sectionHeight)
	{
		const auto w = glm::row(clip, 3);
		const auto z = glm::row(clip, 2);
		const std::array planes{w + glm::row(clip, 0), w - glm::row(clip, 0),
		                        w + glm::row(clip, 1), w - glm::row(clip, 1), z, w - z};
		for (std::size_t i = 0; i < planes.size(); ++i)
		{
			auto p = planes[i];
			const float length = glm::length(glm::vec3(p));
			if (length > 1e-6f)
				p /= length;

			m_normals[i] = glm::vec3(p);
			const glm::vec3 support(p.x >= 0.f ? width : 0.f, p.y >= 0.f ? height : 0.f,
			                        p.z >= 0.f ? width : 0.f);
			const float padding = foliage::planeMargin(m_normals[i]);
			m_chunkOffsets[i] = p.w + glm::dot(m_normals[i], support) + padding;
			const float horizontal = glm::dot(m_normals[i], glm::vec3(support.x, 0.f, support.z));
			for (std::size_t section = 0; section < SectionCount; ++section)
			{
				const float y = sectionHeight * static_cast<float>(section + (p.y >= 0.f ? 1 : 0));
				m_sectionOffsets[section][i] = p.w + horizontal + p.y * y + padding;
			}
		}
	}

	/// Signed distance from the chunk origin to each cascade plane. Project
	/// once per chunk: every committed draw of that chunk reuses the result.
	PlaneValues planeDistances(const glm::vec3 &origin) const
	{
		PlaneValues distances;
		for (std::size_t i = 0; i < distances.size(); ++i)
			distances[i] = glm::dot(m_normals[i], origin);
		return distances;
	}

	bool intersectsChunk(const PlaneValues &distances) const { return intersects(distances, m_chunkOffsets); }

	/// Requires intersectsChunk(distances). LOD ranges carry the sentinel
	/// section index and cover the full height, so they are chunk-culled only.
	bool intersectsSection(const PlaneValues &distances, std::size_t section) const
	{
		return section >= SectionCount || intersects(distances, m_sectionOffsets[section]);
	}

private:
	static bool intersects(const PlaneValues &distances, const PlaneValues &offsets)
	{
		bool inside = true;
		for (std::size_t i = 0; i < distances.size(); ++i)
			inside &= distances[i] + offsets[i] >= 0.f;
		return inside;
	}

	std::array<glm::vec3, 6> m_normals;
	PlaneValues m_chunkOffsets;
	std::array<PlaneValues, SectionCount> m_sectionOffsets;
};

// Minkowski sum of the receiver disk and a bounded segment toward the sun.
// Include the chunk circumradius plus a PCF margin in the broad phase.
struct CasterFootprint
{
	glm::vec2 axis;
	float reach;
	float radius;

	CasterFootprint(glm::vec3 light, float farSplit, float extra, float chunkSize)
		: axis(light.x, light.z), reach(std::clamp(extra, 0.f, kMaxCasterReach)),
		  radius(std::max(farSplit, 64.f) + 0.708f * chunkSize + 16.f + foliage::kHorizontalRadiusPad)
	{
		axis /= std::max(glm::length(axis), 1e-6f);
	}

	bool contains(glm::vec2 offset) const
	{
		const auto delta = offset - axis * std::clamp(glm::dot(offset, axis), 0.f, reach);
		return glm::dot(delta, delta) <= radius * radius;
	}
};

inline constexpr float kCascadeLambda = 0.65f;
inline constexpr float kDefaultFovYDegrees = 80.0f;
inline constexpr float kCascadeBlendFraction = 0.12f; // soft blend band as fraction of split gap
inline constexpr uint32_t kShadowMapSize = 1024;

/// Practical cascade split distances in view space (near → far).
/// cascadeSplits[i] is the far bound of cascade i; cascade 0 starts at nearPlane.
inline std::array<float, kCascadeCount> computeCascadeSplits(float nearPlane, float farPlane,
															 float lambda = kCascadeLambda,
															 int activeCount = kCascadeCount)
{
	std::array<float, kCascadeCount> splits{};
	const int count = std::clamp(activeCount, 1, kCascadeCount);
	const float n = std::max(nearPlane, 0.01f);
	const float f = std::max(farPlane, n + 1.0f);
	const float ratio = f / n;
	for (int i = 0; i < count; ++i)
	{
		const float p = static_cast<float>(i + 1) / static_cast<float>(count);
		const float logSplit = n * std::pow(ratio, p);
		const float uniSplit = n + (f - n) * p;
		splits[i] = lambda * logSplit + (1.0f - lambda) * uniSplit;
	}
	for (int i = 1; i < count; ++i)
		splits[i] = std::max(splits[i], splits[i - 1] + 1.0f);
	splits[count - 1] = f;
	for (int i = count; i < kCascadeCount; ++i)
		splits[i] = f;
	return splits;
}

/// Stable light-space up vector (avoids lookAt singularity when sun is near vertical).
inline glm::vec3 stableLightUp(const glm::vec3 &lightDir)
{
	const glm::vec3 dir = glm::normalize(lightDir);
	glm::vec3 up(0.0f, 1.0f, 0.0f);
	if (std::abs(glm::dot(dir, up)) > 0.95f)
		up = glm::vec3(0.0f, 0.0f, 1.0f);
	// Orthonormalize against light dir
	const glm::vec3 right = glm::normalize(glm::cross(up, dir));
	return glm::normalize(glm::cross(dir, right));
}

/// Build 8 corners of a view-frustum slice [sliceNear, sliceFar] in world space.
/// Camera basis: position + front (view -Z), right, up. fovY in radians.
inline void frustumSliceCornersWorld(const glm::vec3 &camPos, const glm::vec3 &front,
									 const glm::vec3 &right, const glm::vec3 &up,
									 float fovYRadians, float aspect,
									 float sliceNear, float sliceFar,
									 std::array<glm::vec3, 8> &outCorners)
{
	const float tanHalf = std::tan(fovYRadians * 0.5f);
	const float hn = sliceNear * tanHalf;
	const float wn = hn * aspect;
	const float hf = sliceFar * tanHalf;
	const float wf = hf * aspect;

	const glm::vec3 fc = camPos + front * sliceFar;
	const glm::vec3 nc = camPos + front * sliceNear;

	// Near plane: TL, TR, BR, BL
	outCorners[0] = nc + up * hn - right * wn;
	outCorners[1] = nc + up * hn + right * wn;
	outCorners[2] = nc - up * hn + right * wn;
	outCorners[3] = nc - up * hn - right * wn;
	// Far plane
	outCorners[4] = fc + up * hf - right * wf;
	outCorners[5] = fc + up * hf + right * wf;
	outCorners[6] = fc - up * hf + right * wf;
	outCorners[7] = fc - up * hf - right * wf;
}

/// Light-space ortho extent (half-width of XY AABB) for testing coverage progression.
struct CascadeBounds
{
	glm::mat4 lightView{1.0f};
	glm::mat4 lightProj{1.0f};
	glm::mat4 lightViewProj{1.0f};
	float halfExtentX{0.f};
	float halfExtentY{0.f};
	float zNear{0.f};
	float zFar{0.f};
	/// Snapped view-anchor coordinate in the ABSOLUTE light-frame texel grid
	/// (issue #137): receivers add this to their local shadow-map texel to get
	/// a world-stable absolute texel for filter rotation.
	glm::ivec2 gridOffset{0, 0};
	bool finite{false};
};

/// Persistent hysteresis-stabilized local origin for one cascade's texel grid.
///
/// Keeping the snapping pivot near the camera eliminates the world-origin lever
/// arm (|pos| * dAngle/dt) that otherwise drags the shadow texel grid across
/// geometry at 10-300+ texels/sec during the day/night cycle. When the camera
/// moves beyond `recenterDistance`, the origin advances in the current light
/// frame by an exact integer multiple of that cascade's `texel` size in XY (and
/// directly in light Z), so every fixed world point keeps the exact same
/// fractional shadow-map texel phase across the recenter (0.000 texel pop).
/// Large jumps (teleports / scene switches) reset directly to the camera.
inline constexpr float kGridOriginRecenterDistance = 32.f;

inline glm::vec3 updateCascadeGridOrigin(std::optional<glm::vec3> &origin, const glm::vec3 &camPos,
										 const glm::mat3 &lightRot, float texel,
										 float recenterDistance = kGridOriginRecenterDistance)
{
	if (!origin)
	{
		origin = glm::floor(camPos + 0.5f);
		return *origin;
	}
	const float dist = glm::distance(camPos, *origin);
	if (dist > recenterDistance)
	{
		const float teleportDistance = std::max(recenterDistance * 8.f, 256.f);
		if (dist > teleportDistance || !(texel > 1e-6f))
		{
			origin = glm::floor(camPos + 0.5f);
		}
		else
		{
			const glm::vec3 deltaLight = lightRot * (camPos - *origin);
			const glm::vec3 snappedDelta(std::floor(deltaLight.x / texel + 0.5f) * texel,
										 std::floor(deltaLight.y / texel + 0.5f) * texel,
										 deltaLight.z);
			*origin = *origin + glm::transpose(lightRot) * snappedDelta;
		}
	}
	return *origin;
}

/// Frustum-slice cascade matrix with a WORLD-STABLE texel grid (issue #137).
///
/// Stability comes from three properties:
/// 1. The light rotation is built around a persistent per-cascade local origin
///    (no camera-following translation, no world-origin lever-arm amplification
///    when the sun rotates, and phase-preserving whole-texel recentering when
///    the camera travels beyond kGridOriginRecenterDistance).
/// 2. The ortho extent is the analytic slice bounding-sphere radius — it
///    depends only on the slice range, fov, aspect and resolution, so the box
///    neither breathes nor suffers float jitter when the camera moves/rotates.
/// 3. The view anchor is the sphere center snapped to the texel grid in the
///    light frame relative to the cascade's origin, so the view (and the texel
///    grid it defines) only ever moves in whole-texel steps: a fixed world
///    point keeps its fractional texel position under camera translation AND
///    rotation, including across recenter boundaries.
inline CascadeBounds computeFrustumSliceCascade(const glm::vec3 &camPos, const glm::vec3 &front,
												const glm::vec3 &right, const glm::vec3 &up,
												const glm::vec3 &lightDir,
												float fovYRadians, float aspect,
												float sliceNear, float sliceFar,
												uint32_t shadowMapResolution = kShadowMapSize,
												std::optional<glm::vec3> *persistentOrigin = nullptr)
{
	CascadeBounds out{};
	const glm::vec3 dir = glm::normalize(lightDir);
	const glm::vec3 lightUp = stableLightUp(dir);

	std::array<glm::vec3, 8> corners{};
	frustumSliceCornersWorld(camPos, front, right, up, fovYRadians, aspect, sliceNear, sliceFar, corners);

	// Pure light rotation (lookAt from the origin).
	const glm::mat3 lightRot(glm::lookAt(dir, glm::vec3(0.f), lightUp));

	// Analytic slice bounding-sphere radius centered on the view axis. Exact
	// enclosing radius of the 8 frustum corners and bit-for-bit invariant to
	// camera position and orientation (no world-coordinate subtraction noise).
	const glm::vec3 sphereCenter = camPos + front * (0.5f * (sliceNear + sliceFar));
	const float tanHalf = std::tan(fovYRadians * 0.5f);
	const float hf = sliceFar * tanHalf;
	const float wf = hf * aspect;
	const float halfDepth = 0.5f * (sliceFar - sliceNear);
	float radius = std::sqrt(halfDepth * halfDepth + hf * hf + wf * wf);
	radius += std::max(4.f, radius * 24.f / float(std::max(1u, shadowMapResolution))); // filter-radius margin

	const float texel = (2.f * radius) / static_cast<float>(std::max(1u, shadowMapResolution));

	const glm::vec3 gridOrigin = persistentOrigin
		? updateCascadeGridOrigin(*persistentOrigin, camPos, lightRot, texel)
		: glm::vec3(0.f);

	// Snap (sphereCenter - gridOrigin) to the texel grid in the light frame,
	// then map it back to a world anchor for the view. Keeping gridOrigin near
	// the camera prevents |pos| * dAngle/dt lever-arm swimming during day/night
	// sun motion while whole-texel recentering preserves exact texel-locking.
	const glm::vec3 absCenter = lightRot * (sphereCenter - gridOrigin);
	const int gridX = static_cast<int>(std::floor(absCenter.x / texel));
	const int gridY = static_cast<int>(std::floor(absCenter.y / texel));
	const glm::vec3 snappedAbs(float(gridX) * texel, float(gridY) * texel, absCenter.z);
	out.gridOffset = {gridX, gridY};
	const glm::vec3 worldAnchor = gridOrigin + glm::transpose(lightRot) * snappedAbs;

	// Light view: eye on the *sun side* of the anchor. lightDir is "toward
	// the sun" (same as terrain.frag N·L), so the light arrives from +dir.
	// (anchor - dir put the camera on the anti-sun side → inverted self-shadow.)
	const float pullBack = radius + kLightDepthPad + 16.f;
	out.lightView = glm::lookAt(worldAnchor + dir * pullBack, worldAnchor, lightUp);
	out.halfExtentX = radius;
	out.halfExtentY = radius;

	// Depth bounds from the corners in the final view frame (Z is not part
	// of the XY texel grid; pads keep inter-slice casters).
	float minZ = std::numeric_limits<float>::max();
	float maxZ = std::numeric_limits<float>::lowest();
	for (const auto &c : corners)
	{
		const float z = (out.lightView * glm::vec4(c, 1.f)).z;
		minZ = std::min(minZ, z);
		maxZ = std::max(maxZ, z);
	}
	// RH light view looks down -Z. Casters toward the sun increase Z.
	minZ -= 16.f;
	maxZ += kLightDepthPad;

	// GLM RH lookAt: view looks down -Z, so scene points have negative eye Z.
	// glm::ortho(zNear, zFar) expects positive distances (maps eye.z ∈ [-zFar,-zNear]).
	// Closest corner → least-negative Z (maxZ); farthest → most-negative Z (minZ).
	float zNearDist = -maxZ;
	float zFarDist = -minZ;
	if (zNearDist > zFarDist)
		std::swap(zNearDist, zFarDist);
	zNearDist = std::max(zNearDist, 0.1f);
	if (zFarDist <= zNearDist + 1.f)
		zFarDist = zNearDist + 1.f;
	out.zNear = zNearDist;
	out.zFar = zFarDist;

	out.lightProj = glm::ortho(-radius, radius, -radius, radius, zNearDist, zFarDist);
	out.lightViewProj = out.lightProj * out.lightView;
	out.finite = std::isfinite(out.halfExtentX) && std::isfinite(out.halfExtentY) &&
				 std::isfinite(out.lightViewProj[0][0]) && std::isfinite(out.lightViewProj[3][3]);
	return out;
}

/// Fill cascade matrices + splits for FrameUBO. Uses frustum-slice orthos (not camera spheres).
/// front/right/up must be orthonormal camera basis; fovYDegrees matches Camera perspective (80°).
inline void buildCascadeUBO(const glm::vec3 &camPos, const glm::vec3 &front, const glm::vec3 &right,
							const glm::vec3 &up, const glm::vec3 &lightDir,
							float nearPlane, float farPlane, float aspect, float fovYDegrees,
							std::array<glm::mat4, kCascadeCount> &outMatrices, glm::vec4 &outSplits,
							std::array<float, kCascadeCount> *outHalfExtents = nullptr,
							uint32_t shadowMapResolution = kShadowMapSize,
							std::array<float, kCascadeCount> *outDepthSpans = nullptr,
							std::array<glm::ivec2, kCascadeCount> *outGridOffsets = nullptr,
							std::array<std::optional<glm::vec3>, kCascadeCount> *persistentOrigins = nullptr,
							int activeCount = kCascadeCount)
{
	const int count = std::clamp(activeCount, 1, kCascadeCount);
	const auto splits = computeCascadeSplits(nearPlane, farPlane, kCascadeLambda, count);
	const float fovY = glm::radians(fovYDegrees);
	const glm::vec3 f = glm::normalize(front);
	const glm::vec3 r = glm::normalize(right);
	const glm::vec3 u = glm::normalize(up);
	float prev = nearPlane;
	for (int i = 0; i < count; ++i)
	{
		std::optional<glm::vec3> *cascadeOrigin =
			persistentOrigins ? &(*persistentOrigins)[static_cast<size_t>(i)] : nullptr;
		const CascadeBounds b = computeFrustumSliceCascade(
			camPos, f, r, u, lightDir, fovY, std::max(aspect, 0.1f), prev, splits[i],
			shadowMapResolution, cascadeOrigin);
		outMatrices[i] = b.lightViewProj;
		if (outHalfExtents)
			(*outHalfExtents)[i] = std::max(b.halfExtentX, b.halfExtentY);
		if (outDepthSpans)
			(*outDepthSpans)[i] = std::max(b.zFar - b.zNear, 1.0f);
		if (outGridOffsets)
			(*outGridOffsets)[i] = b.gridOffset;
		// Include the entire blend band sampled from the preceding split.
		const float start = i == 0 ? nearPlane : splits[i - 1];
		prev = splits[i] - kCascadeBlendFraction * (splits[i] - start);
	}
	for (int i = count; i < kCascadeCount; ++i)
	{
		outMatrices[i] = outMatrices[count - 1];
		if (outHalfExtents)
			(*outHalfExtents)[i] = (*outHalfExtents)[count - 1];
		if (outDepthSpans)
			(*outDepthSpans)[i] = (*outDepthSpans)[count - 1];
		if (outGridOffsets)
			(*outGridOffsets)[i] = (*outGridOffsets)[count - 1];
	}
	outSplits = glm::vec4(splits[0], splits[1], splits[2], static_cast<float>(count));
}

/// Convenience: build camera basis from position + front + worldUp (same as typical free-look).
inline void buildCascadeUBOFromFront(const glm::vec3 &camPos, const glm::vec3 &front,
									 const glm::vec3 &worldUp, const glm::vec3 &lightDir,
									 float nearPlane, float farPlane, float aspect, float fovYDegrees,
									 std::array<glm::mat4, kCascadeCount> &outMatrices, glm::vec4 &outSplits,
									 std::array<float, kCascadeCount> *outHalfExtents = nullptr,
									 uint32_t shadowMapResolution = kShadowMapSize,
									 std::array<float, kCascadeCount> *outDepthSpans = nullptr,
									 std::array<glm::ivec2, kCascadeCount> *outGridOffsets = nullptr,
									 std::array<std::optional<glm::vec3>, kCascadeCount> *persistentOrigins = nullptr,
									 int activeCount = kCascadeCount)
{
	const glm::vec3 f = glm::normalize(front);
	glm::vec3 r = glm::cross(f, glm::normalize(worldUp));
	if (glm::dot(r, r) < 1e-8f)
		r = glm::cross(f, glm::vec3(0.f, 0.f, 1.f));
	r = glm::normalize(r);
	const glm::vec3 u = glm::normalize(glm::cross(r, f));
	buildCascadeUBO(camPos, f, r, u, lightDir, nearPlane, farPlane, aspect, fovYDegrees,
					outMatrices, outSplits, outHalfExtents, shadowMapResolution, outDepthSpans,
					outGridOffsets, persistentOrigins, activeCount);
}

/// Legacy overload kept for older call sites / tests — builds a default forward camera.
inline void buildCascadeUBO(const glm::vec3 &cameraPos, const glm::vec3 &lightDir,
							float nearPlane, float farPlane,
							std::array<glm::mat4, kCascadeCount> &outMatrices,
							glm::vec4 &outSplits)
{
	buildCascadeUBOFromFront(cameraPos, glm::vec3(0.f, 0.f, -1.f), glm::vec3(0.f, 1.f, 0.f), lightDir,
							 nearPlane, farPlane, 16.f / 9.f, kDefaultFovYDegrees, outMatrices, outSplits,
							 nullptr);
}

/// Receiver bias and filter policy (issue #565), mirrored by the CSM_*
/// constants of csm.inc.glsl. See the BIAS POLICY and FILTER POLICY there.
/// Lengths in texels scale with the cascade footprint, so they shrink when
/// the shadow map resolution grows.
inline constexpr float kReceiverBiasTexels = 0.5f;
inline constexpr float kNormalOffsetPadTexels = 1.0f;
inline constexpr float kPenumbraRadius = 0.25f; // world units
inline constexpr float kMinFilterTexels = 1.5f;
inline constexpr float kMaxFilterTexels = 4.0f;
inline constexpr float kTransmissionDepth = 1.5f; // world units

/// PCF disk radius in texels for a cascade with this world-space texel size.
inline float receiverFilterTexels(float texel)
{
	return std::clamp(kPenumbraRadius / std::max(texel, 1e-3f), kMinFilterTexels, kMaxFilterTexels);
}

/// World-space receiver shift along the geometric normal of a lit surface.
inline float receiverNormalOffset(float texel, float filterTexels, float nDotL)
{
	const float ndl = std::clamp(nDotL, 0.0f, 1.0f);
	return texel * (filterTexels + kNormalOffsetPadTexels) * std::sqrt(1.0f - ndl * ndl);
}

/// Cascade blend weight in [0,1] for soft transition near split (matches terrain.frag).
/// viewDepth in same space as splits; returns 1 = fully this cascade, lower = blend toward next.
inline float cascadeBlendWeight(float viewDepth, float splitEnd, float splitStart, float blendFraction)
{
	const float gap = std::max(splitEnd - splitStart, 1.0f);
	const float band = gap * std::clamp(blendFraction, 0.01f, 0.5f);
	const float edge = splitEnd - band;
	if (viewDepth <= edge)
		return 1.0f;
	if (viewDepth >= splitEnd)
		return 0.0f;
	return 1.0f - (viewDepth - edge) / band;
}


} // namespace shadow
