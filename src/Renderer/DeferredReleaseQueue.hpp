#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <deque>

/// Ticks an entry waits after push(): it matures on the third tick, which is
/// longer than the renderer's two frames in flight.
constexpr uint64_t kDeferredReleaseFrames = 3;
/// Mature entries always released in one tick, and the divisor applied to a
/// larger backlog. The proportional part keeps the backlog bounded (about
/// divisor * rate) for any sustained unload rate; a fixed cap would not.
constexpr size_t kDeferredReleaseMinBatch = 64;
constexpr size_t kDeferredReleaseBacklogDivisor = 8;

/// FIFO retirement queue with an independent age per entry (issue #603): a new
/// push never delays older entries. One tick is one release pass, normally a
/// frame. The delay is constant, so push order is also maturity order.
/// CPU-only and single-threaded.
template <typename T>
class DeferredReleaseQueue
{
public:
	void push(T item) { m_entries.push_back({item, m_tick + kDeferredReleaseFrames}); }

	/// Advance one tick, then pass this tick's batch of mature entries to
	/// release(item), oldest first. Returns the number released.
	template <typename Fn>
	size_t tick(Fn &&release)
	{
		++m_tick;
		const auto firstWaiting = std::partition_point(
			m_entries.begin(), m_entries.end(),
			[this](const Entry &entry) { return entry.readyTick <= m_tick; });
		const size_t mature = static_cast<size_t>(firstWaiting - m_entries.begin());
		const size_t batch = std::min(
			mature, std::max(kDeferredReleaseMinBatch, mature / kDeferredReleaseBacklogDivisor));
		for (size_t i = 0; i < batch; ++i)
		{
			const T item = m_entries.front().item;
			m_entries.pop_front();
			release(item);
		}
		return batch;
	}

	/// Release everything regardless of age. Teardown only.
	template <typename Fn>
	void drainAll(Fn &&release)
	{
		for (const Entry &entry : m_entries)
			release(entry.item);
		m_entries.clear();
	}

	size_t size() const { return m_entries.size(); }

private:
	struct Entry
	{
		T item;
		uint64_t readyTick;
	};
	std::deque<Entry> m_entries;
	uint64_t m_tick{0};
};
