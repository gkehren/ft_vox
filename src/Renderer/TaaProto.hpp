#pragma once
#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <cstdlib>
#include <cstdint>
namespace taaproto
{
struct State
{
	bool taa{std::getenv("FT_VOX_PROTO_TAA") != nullptr};
	float sharpen{std::getenv("FT_VOX_PROTO_SHARP") ? float(std::atof(std::getenv("FT_VOX_PROTO_SHARP"))) : 0.f};
	float alpha{std::getenv("FT_VOX_PROTO_ALPHA") ? float(std::atof(std::getenv("FT_VOX_PROTO_ALPHA"))) : 0.1f};
	float gamma{std::getenv("FT_VOX_PROTO_GAMMA") ? float(std::atof(std::getenv("FT_VOX_PROTO_GAMMA"))) : 1.0f};
	int fixedJitter{-1}; // supersampled reference: index of the sample
	bool reset{true};
	uint32_t index{0};
	glm::dmat4 previous{1.0};
	glm::mat4 reproject{1.f};
	glm::vec2 jitter{0.f};
};
inline State g;
inline float halton(uint32_t i, uint32_t b) { float f = 1.f, r = 0.f; while (i) { f /= float(b); r += f * float(i % b); i /= b; } return r; }
inline void prepare(const glm::mat4 &view, glm::mat4 &projection, float w, float h)
{
	g.jitter = glm::vec2(0.f);
	if (!g.taa && g.fixedJitter < 0) return;
	const uint32_t i = g.fixedJitter >= 0 ? uint32_t(g.fixedJitter) + 1u : (g.index++ % 8u) + 1u;
	g.jitter = 2.f * (glm::vec2(halton(i, 2), halton(i, 3)) - 0.5f) / glm::vec2(w, h);
	// Standard MSAA sample positions, to bound what MSAA could reach.
	static constexpr float k4[4][2] = {{-.125f, -.375f}, {.375f, -.125f}, {-.375f, .125f}, {.125f, .375f}};
	static constexpr float k2[2][2] = {{.25f, .25f}, {-.25f, -.25f}};
	if (g.fixedJitter >= 200) g.jitter = 2.f * glm::vec2(k2[g.fixedJitter - 200][0], k2[g.fixedJitter - 200][1]) / glm::vec2(w, h);
	else if (g.fixedJitter >= 100) g.jitter = 2.f * glm::vec2(k4[g.fixedJitter - 100][0], k4[g.fixedJitter - 100][1]) / glm::vec2(w, h);
	const glm::dmat4 current = glm::dmat4(projection) * glm::dmat4(view);
	projection = glm::translate(glm::mat4(1.f), glm::vec3(g.jitter, 0.f)) * projection;
	g.reproject = glm::mat4(g.previous * glm::inverse(glm::dmat4(projection) * glm::dmat4(view)));
	g.previous = current;
}
}
