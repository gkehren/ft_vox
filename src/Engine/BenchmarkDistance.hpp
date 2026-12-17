#pragma once

#include <cstdlib>
#include <optional>

// Keep the same decimal syntax and range for static runs and scripted switches.
inline std::optional<int> parseBenchmarkDistance(const char *arg)
{
	char *end = nullptr;
	const long value = std::strtol(arg, &end, 10);
	if (end == arg || *end != '\0' || value < 64 || value > 1024)
		return std::nullopt;
	return static_cast<int>(value);
}
