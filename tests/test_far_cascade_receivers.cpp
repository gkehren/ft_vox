#include "Renderer/FarCascadeReceiverCull.hpp"
#include "TestMain.hpp"

#include <glm/gtc/matrix_transform.hpp>

int main()
{
	const auto camera = glm::perspective(glm::radians(80.f), 2.f, .1f, 4000.f);
	const glm::vec3 eye(-55.f, 44.f, -77.f);
	const auto view = glm::lookAt(eye, eye + glm::vec3(0, 0, -1), glm::vec3(0, 1, 0));
	const auto light = glm::ortho(-600.f, 600.f, -600.f, 600.f, -500.f, 500.f);
	const shadow::FarCascadeReceiverCull cull(camera, view, eye, light, 160.f, 1024, 16, 16);
	CHECK(cull.active(), "valid perspective / ortho sun produces a hull");
	CHECK(cull.accepts(eye + glm::vec3(0, 0, 250)), "offscreen sunward caster projects onto visible receivers");
	CHECK(cull.accepts(eye + glm::vec3(0, -16, -150)), "caster near preceding cascade blend");
	CHECK(!cull.accepts(eye + glm::vec3(440, 0, -160)), "reject unrelated shadow-map corner");
	const float top = 160.f * std::tan(glm::radians(40.f));
	CHECK(cull.accepts(eye + glm::vec3(0, top + 2.f, -160)), "PCF guard retains a nearby caster");
	CHECK(!cull.accepts(eye + glm::vec3(0, top + 35.f, -160)), "separated caster past PCF guard");

	// Angled sun: a caster translated toward it must remain admitted,
	// including when it leaves the camera footprint or rises high above it.
	const auto sun = glm::normalize(glm::vec3(.8f, .5f, .3f));
	const auto projected = light * glm::lookAt(sun, glm::vec3(0), glm::vec3(0, 1, 0));
	const shadow::FarCascadeReceiverCull angled(camera, view, eye, projected, 160.f, 1024, 16, 16);
	CHECK(angled.active(), "angled sun produces a hull");
	CHECK(angled.accepts(eye + glm::vec3(-12, 0, -144) + 390.f * sun), "tall offscreen sunward caster");
	const shadow::FarCascadeReceiverCull unavailable(glm::mat4(1), view, eye, light, 160.f, 1024, 16, 16);
	CHECK(!unavailable.active() && unavailable.accepts({1000, 1000, 1000}), "unsupported view fails open");
	return testmain::exitCode();
}
