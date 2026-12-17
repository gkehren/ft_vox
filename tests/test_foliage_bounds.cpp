#include "Renderer/FoliageBounds.hpp"
#include "Renderer/ShadowCascades.hpp"
#include "TestMain.hpp"

namespace
{
void check(const glm::mat4 &clip)
{
	const shadow::CascadeCasterCull<16> cull(clip, 16, 256, 16);
	const auto crossing = cull.planeDistances({-16.f, 0.f, -48.f});
	CHECK(cull.intersectsChunk(crossing), "broad phase must admit the padded edge");
	CHECK(cull.intersectsSection(crossing, 4), "narrow phase must admit that edge's band");
	const auto outside = cull.planeDistances({-32.f, 0.f, -48.f});
	CHECK(!cull.intersectsChunk(outside), "separated column still rejected");
}
}

int main()
{
	// An outward-displaced vertex on the x=0 edge enters this volume.
	// An unpadded [-16,0] column and the view volume do not intersect.
	const auto ortho = glm::ortho(.05f, 64.f, 0.f, 128.f, .1f, 200.f);
	const glm::vec4 displaced(.082f, 80.f, -40.f, 1.f);
	CHECK((ortho * displaced).x >= -1.f, "the displaced vertex reaches the clip volume");
	check(ortho);

	// Horizontal side planes of a perspective projection produce the
	// same tight threshold at its nearest column edge (z = -48).
	const float fov = glm::radians(80.f);
	const auto projection = glm::perspective(fov, 1.f, .1f, 200.f);
	const float eyeX = .05f + 48.f * std::tan(fov * .5f);
	const glm::vec3 eye(eyeX, 80.f, 0.f);
	check(projection * glm::lookAt(eye, eye + glm::vec3(0.f, 0.f, -1.f), glm::vec3(0, 1, 0)));

	const shadow::CasterFootprint sweep({0.f, 1.f, 0.f}, 64.f, 0.f, 16.f);
	const float unpaddedRadius = 64.f + .708f * 16.f + 16.f;
	CHECK(sweep.contains({unpaddedRadius + 1.f, 0.f}), "residency sweep admits displaced corner");
	CHECK(!sweep.contains({unpaddedRadius + 2.f, 0.f}), "separated sweep control rejected");
	CHECK(foliage::planeMargin({1.f, 0.f, 0.f}) == foliage::kBoundsPad, "axis-aligned margin");
	return testmain::exitCode();
}
