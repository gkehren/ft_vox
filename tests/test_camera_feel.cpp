#include <Engine/CameraFeel.hpp>
#include "TestMain.hpp"

#include <algorithm>
#include <cmath>
#include <iostream>

static void landingDip()
{
	CameraFeel feel;
	// Airborne descending at 10 blocks/s, then land.
	feel.update({.dt = 1.0f / 60.0f, .verticalVelocity = -10.0f, .grounded = false, .active = true});
	float minDip = 0.0f;
	float maxOvershoot = 0.0f;
	for (int i = 0; i < 60; ++i)
	{
		const auto out = feel.update({.dt = 1.0f / 60.0f, .verticalVelocity = 0.0f, .grounded = true, .active = true});
		minDip = std::min(minDip, out.localOffset.y);
		maxOvershoot = std::max(maxOvershoot, out.localOffset.y);
	}
	CHECK_EXPR(minDip < -0.05f && minDip > -0.18f);
	CHECK_EXPR(maxOvershoot <= 1e-4f); // critically damped: no upward overshoot
	const auto settled = feel.update({.dt = 1.0f / 60.0f, .grounded = true, .active = true});
	CHECK_EXPR(std::abs(settled.localOffset.y) < 1e-3f);

	// Framerate invariance: 60 FPS and 144 FPS analytical springs produce the same peak dip.
	auto measurePeak = [](int fps) {
		CameraFeel f;
		const float dt = 1.0f / static_cast<float>(fps);
		f.update({.dt = dt, .verticalVelocity = -10.0f, .grounded = false, .active = true});
		float peak = 0.0f;
		for (int i = 0; i < fps / 2; ++i)
			peak = std::min(peak, f.update({.dt = dt, .verticalVelocity = 0.0f, .grounded = true, .active = true}).localOffset.y);
		return peak;
	};
	CHECK_EXPR(std::abs(measurePeak(60) - measurePeak(144)) < 0.005f);
}

static void headBobbing()
{
	CameraFeel feel;
	float maxWalkBob = 0.0f;
	for (int i = 0; i < 60; ++i)
	{
		const auto out = feel.update({.dt = 1.0f / 60.0f, .horizontalSpeed = 4.6f, .grounded = true, .active = true});
		maxWalkBob = std::max(maxWalkBob, std::abs(out.localOffset.y));
	}
	CHECK_EXPR(maxWalkBob > 0.01f && maxWalkBob <= feel.settings.bobWalkAmplitude + 1e-4f);

	// Stopping decays bob back to zero.
	CameraFeelOutput stopped{};
	for (int i = 0; i < 60; ++i)
		stopped = feel.update({.dt = 1.0f / 60.0f, .horizontalSpeed = 0.0f, .grounded = true, .active = true});
	CHECK_EXPR(std::abs(stopped.localOffset.y) < 1e-3f && std::abs(stopped.localOffset.x) < 1e-3f);
}

static void sprintFovAndInactive()
{
	CameraFeel feel;
	CameraFeelOutput out{};
	for (int i = 0; i < 60; ++i)
	{
		out = feel.update({.dt = 1.0f / 60.0f, .horizontalSpeed = 7.2f, .grounded = true,
			.sprinting = true, .active = true});
	}
	CHECK_EXPR(out.fovOffsetDegrees > 5.5f && out.fovOffsetDegrees <= feel.settings.sprintFovBoostDegrees + 1e-4f);

	// Deactivating immediately clears all offsets and roll.
	const auto disabled = feel.update({.dt = 1.0f / 60.0f, .horizontalSpeed = 7.2f, .grounded = true,
		.sprinting = true, .active = false});
	CHECK_EXPR(disabled.localOffset == glm::vec3(0.0f));
	CHECK_EXPR(disabled.rollDegrees == 0.0f);
	CHECK_EXPR(disabled.fovOffsetDegrees == 0.0f);
}

int main()
{
	landingDip();
	headBobbing();
	sprintFovAndInactive();
	if (!testmain::fails)
		std::cout << "PASS: camera feel\n";
	return testmain::exitCode();
}
