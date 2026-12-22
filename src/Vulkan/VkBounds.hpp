#pragma once

#include <cstdint>
#include <limits>
#include <optional>

namespace vkbounds
{
/// Overflow-safe align-up for any nonzero alignment (power-of-two or not).
/// Returns std::nullopt if alignment is 0 or the result would overflow uint64_t.
inline std::optional<uint64_t> checkedAlignUp(uint64_t value, uint64_t alignment) noexcept
{
	if (alignment == 0)
		return std::nullopt;
	const uint64_t rem = value % alignment;
	if (rem == 0)
		return value;
	const uint64_t pad = alignment - rem;
	if (value > std::numeric_limits<uint64_t>::max() - pad)
		return std::nullopt;
	return value + pad;
}

/// Overflow-safe containment check: [offset, offset + size) <= capacity.
inline bool checkedRangeFits(uint64_t offset, uint64_t size, uint64_t capacity) noexcept
{
	return offset <= capacity && size <= capacity - offset;
}
} // namespace vkbounds
