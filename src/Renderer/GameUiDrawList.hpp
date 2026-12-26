#pragma once

#include <Renderer/GameUiGeometry.hpp>
#include <utils.hpp>

#include <algorithm>
#include <array>
#include <cstdint>
#include <span>

namespace gameui
{
struct AtlasIcon
{
	uint64_t generation{};
	uint32_t layer{};
};

// Colors are authored in sRGB with linear alpha.
//
// Primitive modes encoded in `params.w`:
//   0 = standard: flat/SDF rounded box (layer == -1), font glyph (layer == -2),
//       or flat block-atlas sprite (layer >= 0; params.z > 0.5 tints grayscale foliage).
//   1 = soft outer drop shadow around a rounded box (layer == -1; params.x = radius, params.y = spread).
//   2 = 3D isometric voxel block icon (layer = side atlas layer, uv.x = top atlas layer,
//       uv.y = tint flags: bit0 = grass-top tint, bit1 = foliage tint, bit2 = translucent sheen).
struct Quad
{
	glm::vec4 rect{};
	glm::vec4 uv{};
	glm::vec4 color{};
	glm::vec4 color2{};
	glm::vec4 borderColor{};
	glm::vec4 params{}; // x: corner radius, y: border width / spread, z: bevel (>0 raised, <0 sunken), w: mode
	int32_t layer{};    // -1 solid/SDF, -2 font coverage, otherwise a block-atlas layer
};

struct Batch
{
	Clip clip;
	uint32_t first;
	uint32_t count;
};

class DrawList
{
public:
	static constexpr uint32_t kMaxQuads = 4096;
	// Reserve one of the 32 draws for UNORM output encoding.
	static constexpr uint32_t kMaxBatches = 31;

	void reset(glm::vec2 logicalSize, uint64_t atlasGeneration)
	{
		m_size = logicalSize;
		m_atlasGeneration = atlasGeneration;
		m_count = m_batchCount = 0;
		m_dropped = 0;
	}

	Clip bounds() const { return {{0.f, 0.f, m_size.x, m_size.y}}; }
	glm::vec2 size() const { return m_size; }
	uint64_t atlasGeneration() const { return m_atlasGeneration; }
	uint32_t dropped() const { return m_dropped; }
	std::span<const Quad> quads() const { return {m_quads.data(), m_count}; }
	std::span<const Batch> batches() const { return {m_batches.data(), m_batchCount}; }

	void panel(glm::vec4 rect, glm::vec4 color, Clip clip)
	{
		append({rect, {}, color, color, {}, {}, -1}, clip);
	}

	void box(glm::vec4 rect, glm::vec4 topColor, glm::vec4 bottomColor, glm::vec4 borderColor,
		float radius, float borderWidth, float bevel, Clip clip)
	{
		append({rect, {}, topColor, bottomColor, borderColor,
			{std::max(0.f, radius), std::max(0.f, borderWidth), bevel, 0.f}, -1}, clip);
	}

	void shadow(glm::vec4 rect, glm::vec4 color, float radius, float spread, Clip clip)
	{
		if (color.a <= 0.f || !(spread > 0.f))
			return;
		const glm::vec4 expanded{rect.x - spread, rect.y - spread, rect.z + spread, rect.w + spread};
		append({expanded, {}, color, color, {}, {std::max(0.f, radius), spread, 0.f, 1.f}, -1}, clip);
	}

	void glyph(glm::vec4 rect, glm::vec4 uv, glm::vec4 color, Clip clip)
	{
		append({rect, uv, color, color, {}, {}, -2}, clip);
	}

	void icon(glm::vec4 rect, AtlasIcon icon, glm::vec4 color, Clip clip, float tintFlags = 0.f)
	{
		if (icon.generation != m_atlasGeneration ||
		    icon.layer >= static_cast<uint32_t>(TextureType::COUNT))
			return;
		append({rect, {0.f, 0.f, 1.f, 1.f}, color, color, {}, {0.f, 0.f, tintFlags, 0.f},
			static_cast<int32_t>(icon.layer)}, clip);
	}

	void blockIcon(glm::vec4 rect, AtlasIcon sideIcon, uint32_t topLayer, float tintFlags,
		glm::vec4 color, Clip clip)
	{
		if (sideIcon.generation != m_atlasGeneration ||
		    sideIcon.layer >= static_cast<uint32_t>(TextureType::COUNT) ||
		    topLayer >= static_cast<uint32_t>(TextureType::COUNT))
			return;
		append({rect, {static_cast<float>(topLayer), tintFlags, 0.f, 0.f}, color, color, {},
			{0.f, 0.f, 0.f, 2.f}, static_cast<int32_t>(sideIcon.layer)}, clip);
	}

private:
	void append(const Quad &quad, Clip clip)
	{
		clip = clip.intersect(bounds());
		if (clip.intersect({quad.rect}).empty())
			return;
		const bool newBatch = m_batchCount == 0 || !(m_batches[m_batchCount - 1].clip == clip);
		if (m_count == kMaxQuads || (newBatch && m_batchCount == kMaxBatches))
		{
			++m_dropped;
			return;
		}
		if (newBatch)
			m_batches[m_batchCount++] = {clip, m_count, 0};
		m_quads[m_count++] = quad;
		++m_batches[m_batchCount - 1].count;
	}

	std::array<Quad, kMaxQuads> m_quads{};
	std::array<Batch, kMaxBatches> m_batches{};
	glm::vec2 m_size{};
	uint64_t m_atlasGeneration{};
	uint32_t m_count{}, m_batchCount{}, m_dropped{};
};
} // namespace gameui
