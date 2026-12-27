#pragma once

#include <Chunk/DrainageSamples.hpp>
#include <utils.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <unordered_map>
#include <vector>

/// Decoupled per-column terrain metadata for a single WorldChunk (issue #600).
///
/// Previously embedded inline in WorldChunk (~4,108 B, 93.7% of the struct),
/// so every idle pool slot carried 4+ KiB of unused column arrays. Extracting
/// it into a pointer-stable pool shrinks idle WorldChunk records ~15x while
/// keeping resident generated chunks unchanged.
struct ColumnStorage
{
	std::array<uint32_t, CHUNK_SIZE * CHUNK_SIZE> biomeGrassColors{};
	std::array<uint32_t, CHUNK_SIZE * CHUNK_SIZE> biomeFoliageColors{};
	std::array<BiomeType, CHUNK_SIZE * CHUNK_SIZE> biomeTypes{};
	DrainageSamples drainageSamples{};
	std::array<int, CHUNK_SIZE * CHUNK_SIZE> heightMap{};

	void reset()
	{
		biomeGrassColors.fill(0);
		biomeFoliageColors.fill(0);
		biomeTypes.fill(static_cast<BiomeType>(0));
		drainageSamples = {};
		heightMap.fill(0);
	}
};

/// Thread-safe, pointer-stable pool of ColumnStorage blocks (same contract as
/// VoxelPool / BorderPool / ChunkLightPool).
///
/// Growth beyond the free list allocates outside the mutex; free-list capacity
/// is reserved before inserting into m_owned so acquire() is strongly
/// exception-safe and release() never allocates. Invalid releases are fatal
/// asserts in Debug and refused without mutating the pool in Release.
class ColumnPool
{
public:
	explicit ColumnPool(size_t initialCapacity = 0)
	{
		if (initialCapacity > 0)
			reserve(initialCapacity);
	}

	~ColumnPool() = default;

	ColumnPool(const ColumnPool &) = delete;
	ColumnPool &operator=(const ColumnPool &) = delete;
	ColumnPool(ColumnPool &&) = delete;
	ColumnPool &operator=(ColumnPool &&) = delete;

	ColumnStorage *acquire()
	{
		{
			std::lock_guard<std::mutex> lock(m_mutex);
			if (!m_freeList.empty())
			{
				ColumnStorage *ptr = m_freeList.back();
				m_freeList.pop_back();
				m_owned.at(ptr).isFree = false;
				m_activeCount.fetch_add(1, std::memory_order_relaxed);
				return ptr;
			}
		}

		// Allocate outside the mutex; callers initialize (reset() or full
		// overwrite in generateTerrain()) before exposing column data.
		auto block = std::make_unique_for_overwrite<ColumnStorage>();
		ColumnStorage *ptr = block.get();
		std::lock_guard<std::mutex> lock(m_mutex);
		const size_t nextCount = m_owned.size() + 1;
		if (m_freeList.capacity() < nextCount)
			m_freeList.reserve(std::max(nextCount, m_freeList.capacity() * 2));
		m_owned.emplace(ptr, Entry{std::move(block), false});
		m_activeCount.fetch_add(1, std::memory_order_relaxed);
		return ptr;
	}

	void release(ColumnStorage *storage)
	{
		assert(storage != nullptr && "Cannot release null ColumnStorage");
		if (!storage)
			return;
		std::lock_guard<std::mutex> lock(m_mutex);
		auto it = m_owned.find(storage);
		const bool owned = (it != m_owned.end());
		assert(owned && "ColumnStorage returned to wrong pool");
		if (!owned)
			return;
		const bool alreadyFree = it->second.isFree;
		assert(!alreadyFree && "Double release of ColumnStorage detected");
		if (alreadyFree)
			return;
		it->second.isFree = true;
		m_freeList.push_back(storage);
		const size_t active = m_activeCount.load(std::memory_order_relaxed);
		assert(active > 0 && "ColumnPool active count underflow");
		if (active > 0)
			m_activeCount.fetch_sub(1, std::memory_order_relaxed);
	}

	size_t capacity() const
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		return m_owned.size();
	}

	size_t activeCount() const
	{
		return m_activeCount.load(std::memory_order_relaxed);
	}

	size_t freeCount() const
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		return m_freeList.size();
	}

	void reserve(size_t minCapacity)
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		if (m_owned.size() >= minCapacity)
			return;
		const size_t addCount = minCapacity - m_owned.size();
		m_freeList.reserve(m_owned.size() + addCount);
		m_owned.reserve(m_owned.size() + addCount);
		for (size_t i = 0; i < addCount; ++i)
		{
			auto block = std::make_unique<ColumnStorage>();
			ColumnStorage *ptr = block.get();
			m_owned.emplace(ptr, Entry{std::move(block), true});
			m_freeList.push_back(ptr);
		}
	}

	/// Fallback pool for standalone WorldChunk instances constructed without an explicit pool.
	static ColumnPool &defaultPool()
	{
		static ColumnPool s_defaultPool;
		return s_defaultPool;
	}

private:
	struct Entry
	{
		std::unique_ptr<ColumnStorage> owner;
		bool isFree{false};
	};

	mutable std::mutex m_mutex;
	std::vector<ColumnStorage *> m_freeList;
	std::unordered_map<const ColumnStorage *, Entry> m_owned;
	std::atomic<size_t> m_activeCount{0};
};
