#pragma once

#include <cmath>
#include <cstdint>

namespace remote_anim
{
/// Continuity-preserving animation phase in [0, 2*pi) computed in double
/// precision so snapshots crossing tick 3600 (or any arbitrary wrap interval)
/// never discontinuously snap item rotation/bob or mob gait.
inline float phaseRadians(uint64_t tick, double alpha, double radiansPerTick)
{
	constexpr double kTwoPi = 6.283185307179586476925286766559;
	if (!std::isfinite(alpha) || !std::isfinite(radiansPerTick))
		return 0.f;
	const double fullTicks = static_cast<double>(tick) + alpha;
	double phase = std::fmod(fullTicks * radiansPerTick, kTwoPi);
	if (phase < 0.0)
		phase += kTwoPi;
	return static_cast<float>(phase);
}
} // namespace remote_anim
