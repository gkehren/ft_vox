#pragma once

#include <Chunk/ChunkMeshResult.hpp>
#include <Vulkan/MeshArena.hpp>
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

#include <glm/glm.hpp>

/// Published per-section GPU ranges (issue #107/#109). Immutable once
/// published: a rebuilt section allocates fresh ranges and swaps the
/// replacement slot in atomically.
struct ChunkSectionGpuSlot
{
	uint32_t vertexPage{MeshArena::kNoPage};
	uint32_t vertexOffset{0}; // bytes within its arena page
	uint32_t vertexSlotBytes{0};
	uint32_t vertexUsedBytes{0};
	uint32_t vertexBase{0}; // vertexOffset / sizeof(Vertex)
	uint32_t indexPage{MeshArena::kNoPage};
	uint32_t indexOffset{0}; // bytes within its arena page
	uint32_t indexSlotBytes{0};
	uint32_t indexUsedBytes{0};
	uint32_t indexCount{0}; // live indices (0 = empty section)
	uint32_t solidIndexCount{0};
	uint32_t detailIndexCount{0};

	bool empty() const
	{
		return vertexPage == MeshArena::kNoPage && indexPage == MeshArena::kNoPage;
	}
	bool hasVertexRange() const { return vertexPage != MeshArena::kNoPage; }
	bool hasIndexRange() const { return indexPage != MeshArena::kNoPage; }
};

/// Draw command entry cached per live section (issue #109 / #122): the passes
/// bind the shared mesh arenas once per page pair and submit one indirect draw
/// per live section. Each collected entry carries the arena pages its range
/// lives in so the pass can group contiguous commands under one bind.
struct ChunkIndirectDraw
{
	VkDrawIndexedIndirectCommand cmd{};
	uint32_t vertexPage{MeshArena::kNoPage};
	uint32_t indexPage{MeshArena::kNoPage};
	glm::ivec3 chunkOrigin{0};
	// Y-band index for camera and shadow culling. The section count denotes a
	// full-height LOD range. Water draws do not use this field.
	uint32_t opaqueSection{kChunkSectionCount};
	// Sub-range partition of [cmd.firstIndex, cmd.firstIndex + cmd.indexCount):
	//   [0, solidIndexCount)                       -> solid opaque faces
	//   [solidIndexCount, indexCount-detailCount)  -> cutout cube faces (leaves/glass)
	//   [indexCount-detailCount, indexCount)       -> small detail plants
	uint32_t solidIndexCount{0};
	uint32_t detailIndexCount{0};
};

/// Decoupled GPU section-slot and cached indirect-draw tables for a single
/// Chunk (issue #600).
///
/// Previously embedded inline in Chunk (~3,200 B, 93.7% of the struct), so
/// every idle ChunkPool handle carried 3.2 KiB of empty slot/draw tables.
/// Borrowed during Chunk::prepareGPUUpload() (ALLOCATE phase, so PUBLISH
/// stays infallible) and returned on releaseGPU() / releaseGPUDeferred() or
/// when a chunk becomes slotless.
struct ChunkGpuSlots
{
	static constexpr int kSections = kChunkSectionCount;

	std::array<ChunkSectionGpuSlot, kSections> sectionGpu{};
	std::array<ChunkSectionGpuSlot, kSections> sectionGpuWater{};
	std::array<ChunkIndirectDraw, kSections> cachedOpaqueDraws{};
	std::array<ChunkIndirectDraw, kSections> cachedWaterDraws{};

	void reset()
	{
		sectionGpu.fill({});
		sectionGpuWater.fill({});
		cachedOpaqueDraws.fill({});
		cachedWaterDraws.fill({});
	}
};

/// Thread-safe, pointer-stable pool of ChunkGpuSlots blocks (same contract as
/// ColumnPool / ChunkLightPool / BorderPool).
class ChunkGpuSlotPool
{
public:
	explicit ChunkGpuSlotPool(size_t initialCapacity = 0)
	{
		if (initialCapacity > 0)
			reserve(initialCapacity);
	}

	~ChunkGpuSlotPool() = default;

	ChunkGpuSlotPool(const ChunkGpuSlotPool &) = delete;
	ChunkGpuSlotPool &operator=(const ChunkGpuSlotPool &) = delete;
	ChunkGpuSlotPool(ChunkGpuSlotPool &&) = delete;
	ChunkGpuSlotPool &operator=(ChunkGpuSlotPool &&) = delete;

	ChunkGpuSlots *acquire()
	{
		{
			std::lock_guard<std::mutex> lock(m_mutex);
			if (!m_freeList.empty())
			{
				ChunkGpuSlots *ptr = m_freeList.back();
				m_freeList.pop_back();
				m_owned.at(ptr).isFree = false;
				m_activeCount.fetch_add(1, std::memory_order_relaxed);
				return ptr;
			}
		}

		auto block = std::make_unique<ChunkGpuSlots>();
		ChunkGpuSlots *ptr = block.get();
		std::lock_guard<std::mutex> lock(m_mutex);
		const size_t nextCount = m_owned.size() + 1;
		if (m_freeList.capacity() < nextCount)
			m_freeList.reserve(std::max(nextCount, m_freeList.capacity() * 2));
		m_owned.emplace(ptr, Entry{std::move(block), false});
		m_activeCount.fetch_add(1, std::memory_order_relaxed);
		return ptr;
	}

	void release(ChunkGpuSlots *slots)
	{
		assert(slots != nullptr && "Cannot release null ChunkGpuSlots");
		if (!slots)
			return;
		std::lock_guard<std::mutex> lock(m_mutex);
		auto it = m_owned.find(slots);
		const bool owned = (it != m_owned.end());
		assert(owned && "ChunkGpuSlots returned to wrong pool");
		if (!owned)
			return;
		const bool alreadyFree = it->second.isFree;
		assert(!alreadyFree && "Double release of ChunkGpuSlots detected");
		if (alreadyFree)
			return;
		it->second.isFree = true;
		m_freeList.push_back(slots);
		const size_t active = m_activeCount.load(std::memory_order_relaxed);
		assert(active > 0 && "ChunkGpuSlotPool active count underflow");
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
			auto block = std::make_unique<ChunkGpuSlots>();
			ChunkGpuSlots *ptr = block.get();
			m_owned.emplace(ptr, Entry{std::move(block), true});
			m_freeList.push_back(ptr);
		}
	}

	/// Fallback pool for standalone Chunk instances constructed without an explicit pool.
	static ChunkGpuSlotPool &defaultPool()
	{
		static ChunkGpuSlotPool s_defaultPool;
		return s_defaultPool;
	}

private:
	struct Entry
	{
		std::unique_ptr<ChunkGpuSlots> owner;
		bool isFree{false};
	};

	mutable std::mutex m_mutex;
	std::vector<ChunkGpuSlots *> m_freeList;
	std::unordered_map<const ChunkGpuSlots *, Entry> m_owned;
	std::atomic<size_t> m_activeCount{0};
};
