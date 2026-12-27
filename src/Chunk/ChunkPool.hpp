#pragma once

// Included FIRST: the pool sizing/growth constants (kChunkPoolMaxGrowPerCall
// default argument below) and estimateChunkPoolCapacity() live there, shared
// with RenderWorldBridge / the UI / the tests.
#include <Chunk/StreamHelpers.hpp>

#include <vector>
#include <unordered_set>
#include <mutex>
#include <memory>
#include <cstddef>
#include <atomic>
#include <array>
#include <glm/glm.hpp>
#include <Chunk/VoxelPool.hpp>
#include <Chunk/ChunkBorders.hpp>
#include <Chunk/ColumnPool.hpp>
#include <Chunk/ChunkGpuSlotPool.hpp>
#include <Chunk/ChunkMeshResult.hpp>
#include <Chunk/ChunkLightPool.hpp>

class Chunk;

/// Thread-safe object pool for Chunk instances with **pointer-stable** storage.
///
/// Storage is a list of heap-owned Chunks (`unique_ptr`), so capacity can grow
/// via ensureCapacity() without invalidating existing Chunk* handles held by
/// RenderWorldBridge.
///
/// When the free list is empty, acquire() returns nullptr (no heap spam).
/// Callers should ensureCapacity() from the stream distance settings and apply
/// load back-pressure when freeCount() is 0.
class ChunkPool
{
public:
	/// @param initialCapacity Number of chunks to pre-allocate (clamped to >= 1).
	explicit ChunkPool(size_t initialCapacity);
	~ChunkPool();

	ChunkPool(const ChunkPool &) = delete;
	ChunkPool &operator=(const ChunkPool &) = delete;

	/// Grow pool so capacity() >= minCapacity. Never shrinks. Thread-safe.
	/// Growth is incremental: at most maxGrowPerCall slots are allocated per
	/// call (0 = unlimited — synchronous bootstrap only), so callers must
	/// re-invoke every streaming tick until the target is reached. The step
	/// never crosses kMaxChunkPoolCapacity. Returns true if new chunks were
	/// allocated.
	bool ensureCapacity(size_t minCapacity,
						size_t maxGrowPerCall = kChunkPoolMaxGrowPerCall);

	/// Obtain a chunk reset to worldPosition, or nullptr if the free list is empty.
	/// Must call generateTerrain() before consuming voxel data.
	/// Thread-safe. Does not heap-allocate overflow chunks.
	Chunk *acquire(const glm::vec3 &worldPosition);

	/// Return a chunk to the free list (pool-owned). Rejects null,
	/// world-bound, foreign, or already-free pointers without resetting or
	/// mutating counters. GPU ranges are retired frame-aware (deferred) via
	/// Chunk::reset() so in-flight frames cannot observe freed buffers.
	/// Thread-safe.
	void release(Chunk *chunk);

	// --- Statistics (lock-free reads; freeCount may lag slightly under concurrent use) ---
	size_t capacity() const { return m_capacity.load(std::memory_order_relaxed); }
	size_t acquiredCount() const { return m_acquiredCount.load(std::memory_order_relaxed); }
	size_t freeCount() const
	{
		const size_t cap = m_capacity.load(std::memory_order_relaxed);
		const size_t acq = m_acquiredCount.load(std::memory_order_relaxed);
		return cap > acq ? cap - acq : 0;
	}
	/// How many times acquire() returned nullptr because the free list was empty.
	size_t rejectCount() const { return m_rejectCount.load(std::memory_order_relaxed); }
	/// Number of successful grow operations (ensureCapacity that allocated).
	size_t growEvents() const { return m_growEvents.load(std::memory_order_relaxed); }

	size_t voxelStorageCapacity() const { return m_voxelPool.capacity(); }
	size_t voxelStorageActive() const { return m_voxelPool.activeCount(); }
	size_t voxelStorageFree() const { return m_voxelPool.freeCount(); }
	VoxelPool &voxelPool() { return m_voxelPool; }
	const VoxelPool &voxelPool() const { return m_voxelPool; }
	size_t borderStorageCapacity() const { return m_borderPool.capacity(); }
	size_t borderStorageActive() const { return m_borderPool.activeCount(); }
	size_t borderStorageFree() const { return m_borderPool.freeCount(); }
	BorderPool &borderPool() { return m_borderPool; }
	const BorderPool &borderPool() const { return m_borderPool; }
	MeshResultPool &meshResultPool() { return m_meshPool; }
	const MeshResultPool &meshResultPool() const { return m_meshPool; }
	size_t lightStorageCapacity() const { return m_lightPool.capacity(); }
	size_t lightStorageActive() const { return m_lightPool.activeCount(); }
	size_t lightStorageFree() const { return m_lightPool.freeCount(); }
	ChunkLightPool &lightPool() { return m_lightPool; }
	const ChunkLightPool &lightPool() const { return m_lightPool; }
	size_t columnStorageCapacity() const { return m_columnPool.capacity(); }
	size_t columnStorageActive() const { return m_columnPool.activeCount(); }
	size_t columnStorageFree() const { return m_columnPool.freeCount(); }
	ColumnPool &columnPool() { return m_columnPool; }
	const ColumnPool &columnPool() const { return m_columnPool; }
	size_t gpuSlotStorageCapacity() const { return m_gpuSlotPool.capacity(); }
	size_t gpuSlotStorageActive() const { return m_gpuSlotPool.activeCount(); }
	size_t gpuSlotStorageFree() const { return m_gpuSlotPool.freeCount(); }
	ChunkGpuSlotPool &gpuSlotPool() { return m_gpuSlotPool; }
	const ChunkGpuSlotPool &gpuSlotPool() const { return m_gpuSlotPool; }

private:
	void publishTelemetry(); // caller holds m_mutex
	std::array<size_t, 3> m_telemetry{};
	void growUnlocked(size_t addCount); // caller holds m_mutex

	// Must be declared before m_storage so it outlives all Chunk destructors
	// (members destroy in reverse order): retiring chunks release their
	// VoxelStorage back into this pool.
	VoxelPool m_voxelPool;
	// Must also outlive m_storage Chunk destructors (issue #103).
	BorderPool m_borderPool;
	// Pooled per-column metadata for standalone Chunks and pooled GPU slot /
	// draw-cache tables (issue #600) — declared before m_storage so they
	// outlive every Chunk destructor.
	ColumnPool m_columnPool;
	ChunkGpuSlotPool m_gpuSlotPool;
	// Pooled chunk light storage (issue #128) - must outlive m_meshPool so that
	// MeshBuildResult destructors can release lightStorage back to m_lightPool.
	ChunkLightPool m_lightPool;
	// Pooled mesh build results (issue #104) - same lifetime rule: chunks
	// release attached results in their destructors.
	MeshResultPool m_meshPool;

	/// All pool-owned chunks; unique_ptr keeps addresses stable across vector growth.
	std::vector<std::unique_ptr<Chunk>> m_storage;
	std::vector<Chunk *> m_freeList;
	std::vector<const Chunk *> m_owned;
	std::unordered_set<const Chunk *> m_acquired;
	std::mutex m_mutex;

	std::atomic<size_t> m_capacity{0};
	std::atomic<size_t> m_acquiredCount{0};
	std::atomic<size_t> m_rejectCount{0};
	std::atomic<size_t> m_growEvents{0};
};
