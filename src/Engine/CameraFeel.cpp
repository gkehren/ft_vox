#include "CameraFeel.hpp"

#include <algorithm>
#include <cmath>

namespace
{
constexpr float kTwoPi = 6.28318530717958647692f;
constexpr float kEulerE = 2.71828182845904523536f;
} // namespace

void CameraFeel::reset()
{
	m_initialized = false;
	m_wasGrounded = true;
	m_prevVerticalVelocity = 0.0f;
	m_landingOffset = 0.0f;
	m_landingVelocity = 0.0f;
	m_bobPhase = 0.0f;
	m_bobAmplitude = 0.0f;
	m_rollScale = 0.0f;
	m_fovOffset = 0.0f;
}

CameraFeelOutput CameraFeel::update(const CameraFeelInput &input)
{
	if (!input.active || !std::isfinite(input.dt) || input.dt <= 0.0f)
	{
		if (!input.active)
			reset();
		return {};
	}

	const float dt = std::min(input.dt, 0.1f);
	const float speed = std::isfinite(input.horizontalSpeed) ? std::max(0.0f, input.horizontalSpeed) : 0.0f;
	const float vy = std::isfinite(input.verticalVelocity) ? input.verticalVelocity : 0.0f;

	// 1. Landing dip impulse on airborne -> grounded transition.
	if (m_initialized && !m_wasGrounded && input.grounded && !input.submerged)
	{
		const float impact = std::max(0.0f, -m_prevVerticalVelocity);
		if (impact > settings.landingThresholdSpeed)
		{
			const float span = std::max(settings.landingMaxImpactSpeed - settings.landingThresholdSpeed, 1e-3f);
			const float strength = std::clamp((impact - settings.landingThresholdSpeed) / span, 0.0f, 1.0f);
			const float targetDip = glm::mix(settings.landingMinDip, settings.landingMaxDip, strength);
			const float impulse = targetDip * kEulerE * settings.landingSpringOmega;
			m_landingVelocity = std::max(m_landingVelocity - impulse,
				-settings.landingMaxDip * 1.25f * kEulerE * settings.landingSpringOmega);
		}
	}
	m_initialized = true;
	m_wasGrounded = input.grounded;
	m_prevVerticalVelocity = vy;

	// Exact analytical integration of a critically damped spring toward 0.
	const float omega = std::max(settings.landingSpringOmega, 1.0f);
	const float expTerm = std::exp(-omega * dt);
	const float c1 = m_landingOffset;
	const float c2 = m_landingVelocity + omega * m_landingOffset;
	m_landingOffset = (c1 + c2 * dt) * expTerm;
	m_landingVelocity = (c2 - omega * (c1 + c2 * dt)) * expTerm;
	if (std::abs(m_landingOffset) < 1e-5f && std::abs(m_landingVelocity) < 1e-4f)
	{
		m_landingOffset = 0.0f;
		m_landingVelocity = 0.0f;
	}

	// 2. Subtle head-bobbing while walking/sprinting/crouching on solid ground.
	const bool movingOnGround = input.grounded && !input.submerged && speed > 0.15f;
	float targetBobAmp = 0.0f;
	float targetRoll = 0.0f;
	if (movingOnGround)
	{
		m_bobPhase = std::fmod(m_bobPhase + speed * dt * settings.bobFrequency, kTwoPi);
		const float speedNorm = std::clamp(speed / 4.6f, 0.0f, 1.0f);
		if (input.crouching)
		{
			targetBobAmp = settings.bobCrouchAmplitude * speedNorm;
			targetRoll = 0.0f;
		}
		else if (input.sprinting)
		{
			targetBobAmp = settings.bobSprintAmplitude;
			targetRoll = settings.sprintRollDegrees;
		}
		else
		{
			targetBobAmp = settings.bobWalkAmplitude * speedNorm;
			targetRoll = settings.walkRollDegrees * speedNorm;
		}
	}
	const float bobBlend = 1.0f - std::exp(-settings.bobSmoothRate * dt);
	m_bobAmplitude = glm::mix(m_bobAmplitude, targetBobAmp, bobBlend);
	m_rollScale = glm::mix(m_rollScale, targetRoll, bobBlend);

	const float bobX = std::cos(m_bobPhase) * m_bobAmplitude * settings.bobHorizontalRatio;
	const float bobY = std::sin(2.0f * m_bobPhase) * m_bobAmplitude;
	const float roll = std::cos(m_bobPhase) * m_rollScale;

	// 3. Smooth dynamic FOV boost while sprinting (kept across sprint-jumps).
	const bool wantsSprintFov = input.sprinting && !input.crouching && !input.submerged && speed > 4.8f;
	const float targetFov = wantsSprintFov ? settings.sprintFovBoostDegrees : 0.0f;
	const float fovBlend = 1.0f - std::exp(-settings.fovSmoothRate * dt);
	m_fovOffset = glm::mix(m_fovOffset, targetFov, fovBlend);
	if (std::abs(m_fovOffset) < 1e-4f && targetFov == 0.0f)
		m_fovOffset = 0.0f;

	CameraFeelOutput out;
	out.localOffset = glm::vec3(bobX, bobY + m_landingOffset, 0.0f);
	out.rollDegrees = roll;
	out.fovOffsetDegrees = m_fovOffset;
	return out;
}
