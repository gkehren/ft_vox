#pragma once

#include <glm/glm.hpp>

/// Derived, presentation-only camera motion feel for walking mode:
/// - Critically damped landing dip proportional to vertical impact speed
/// - Subtle figure-8 head-bobbing while moving on solid ground
/// - Smooth sprint FOV kick
///
/// Never feeds back into authoritative simulation state (CPU-only core).
struct CameraFeelSettings
{
	float baseFovDegrees{80.0f};
	float sprintFovBoostDegrees{6.0f};
	float fovSmoothRate{10.0f};

	float bobFrequency{2.15f}; // radians per block travelled
	float bobWalkAmplitude{0.026f};
	float bobSprintAmplitude{0.042f};
	float bobCrouchAmplitude{0.012f};
	float bobHorizontalRatio{0.65f};
	float bobSmoothRate{12.0f};
	float sprintRollDegrees{0.35f};
	float walkRollDegrees{0.12f};

	float landingThresholdSpeed{2.5f};
	float landingMaxImpactSpeed{16.5f};
	float landingMinDip{0.035f};
	float landingMaxDip{0.16f};
	float landingSpringOmega{22.0f};
};

struct CameraFeelInput
{
	float dt{0.0f};
	float horizontalSpeed{0.0f};
	float verticalVelocity{0.0f};
	bool grounded{false};
	bool crouching{false};
	bool sprinting{false};
	bool submerged{false};
	bool active{true};
};

struct CameraFeelOutput
{
	/// Local camera offset: x = horizontal right, y = world up.
	glm::vec3 localOffset{0.0f};
	float rollDegrees{0.0f};
	float fovOffsetDegrees{0.0f};
};

class CameraFeel
{
public:
	CameraFeelSettings settings{};

	void reset();
	CameraFeelOutput update(const CameraFeelInput &input);

private:
	bool m_initialized{false};
	bool m_wasGrounded{true};
	float m_prevVerticalVelocity{0.0f};

	float m_landingOffset{0.0f};
	float m_landingVelocity{0.0f};

	float m_bobPhase{0.0f};
	float m_bobAmplitude{0.0f};
	float m_rollScale{0.0f};
	float m_fovOffset{0.0f};
};
