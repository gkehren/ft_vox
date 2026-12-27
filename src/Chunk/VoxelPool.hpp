#pragma once

#include <array>
#include <memory>
#include <vector>
#include <mutex>
#include <unordered_map>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <atomic>
#include <utility>
#include <utils.hpp>

/// Decoupled voxel backing storage for a single chunk.
/// Size: exactly CHUNK_VOLUME bytes (65,536 voxels).
struct VoxelStorage
{
	std::array<Voxel, CHUNK_VOLUME> voxels;

	Voxel *data() { return voxels.data(); }
	const Voxel *data() const { return voxels.data(); }
	size_t size() const { return CHUNK_VOLUME; }
	Voxel &operator[](size_t idx) { return voxels[idx]; }
	const Voxel &operator[](size_t idx) const { return voxels[idx]; }
};

class VoxelPool;

/// Immutable view of one chunk's voxels at capture time (issue #599).
///
/// Pins the pooled block instead of copying it: while any snapshot is alive
/// the owning WorldChunk writes to a private copy (copy-on-write) and the
/// pool does not recycle the block, so another thread can read the bytes
/// without a lock while the chunk is edited, unloaded or recycled.
/// Captured by the record's owner thread (WorldChunk::snapshotVoxels), then
/// movable to and released on any thread. Must not outlive the VoxelPool.
class VoxelSnapshot
{
public:
	VoxelSnapshot() = default;
	~VoxelSnapshot() { reset(); }
	VoxelSnapshot(const VoxelSnapshot &) = delete;
	VoxelSnapshot &operator=(const VoxelSnapshot &) = delete;
	VoxelSnapshot(VoxelSnapshot &&other) noexcept { swap(other); }
	VoxelSnapshot &operator=(VoxelSnapshot &&other) noexcept
	{
		if (this != &other)
		{
			reset();
			swap(other);
		}
		return *this;
	}

	/// False for a missing or unreadable chunk: logically all AIR.
	explicit operator bool() const { return m_storage != nullptr; }
	const Voxel *data() const { return m_storage ? m_storage->data() : nullptr; }
	/// Bit S set <=> vertical section S held a non-air voxel at capture.
	uint16_t occupiedSections() const { return m_occupiedSections; }
	void reset() noexcept;

private:
	friend class VoxelPool;
	VoxelSnapshot(VoxelPool *pool, const VoxelStorage *storage, uint16_t occupiedSections)
		: m_pool(pool), m_storage(storage), m_occupiedSections(occupiedSections)
	{
	}
	void swap(VoxelSnapshot &other) noexcept
	{
		std::swap(m_pool, other.m_pool);
		std::swap(m_storage, other.m_storage);
		std::swap(m_occupiedSections, other.m_occupiedSections);
	}

	VoxelPool *m_pool{nullptr};
	const VoxelStorage *m_storage{nullptr};
	uint16_t m_occupiedSections{0};
};

/// Reusable pool of pointer-stable VoxelStorage blocks.
///
/// Backs active chunks with 64 KiB voxel memory on demand without allocating
/// storage for free pool chunk slots. Reuses returned blocks from a free list
/// so no steady-state heap allocation occurs during continuous streaming.
class VoxelPool
{
public:
	explicit VoxelPool(size_t initialCapacity = 0);
	~VoxelPool();

	VoxelPool(const VoxelPool &) = delete;
	VoxelPool &operator=(const VoxelPool &) = delete;
	VoxelPool(VoxelPool &&) = delete;
	VoxelPool &operator=(VoxelPool &&) = delete;

	/// Acquire a VoxelStorage block. Reuses from free list if available,
	/// or allocates a new block if free list is empty. Thread-safe.
	VoxelStorage *acquire();

	/// Return a VoxelStorage block to the pool for future reuse. Thread-safe.
	/// A block still pinned by snapshots only becomes reusable (and stops
	/// counting as active) when its last snapshot is released.
	void release(VoxelStorage *storage);

	/// Snapshot count of a leased block. The reference stays valid for as long
	/// as the pool owns the block; the lease holder caches it so its write path
	/// can test for sharing without taking the pool mutex.
	std::atomic<uint32_t> &pinCount(const VoxelStorage *storage);

	/// Pin a leased block. Only the lease holder may call this, on the thread
	/// that also writes and releases the block: a count it reads as zero can
	/// therefore not rise before its next write.
	VoxelSnapshot snapshot(const VoxelStorage *storage, std::atomic<uint32_t> &pins,
						   uint16_t occupiedSections)
	{
		pins.fetch_add(1, std::memory_order_relaxed);
		return VoxelSnapshot(this, storage, occupiedSections);
	}

	/// Total number of VoxelStorage blocks currently allocated in this pool.
	size_t capacity() const;

	/// Number of VoxelStorage blocks currently in use.
	size_t activeCount() const;

	/// Number of VoxelStorage blocks available in the free list.
	size_t freeCount() const;

	/// Pre-allocate up to minCapacity blocks. Thread-safe.
	void reserve(size_t minCapacity);

	/// Default global pool used by standalone chunks outside of ChunkPool.
	static VoxelPool &defaultPool();

private:
	friend class VoxelSnapshot;
	struct Entry
	{
		explicit Entry(bool isLeased) : leased(isLeased) {}
		bool leased; // held by a WorldChunk (guarded by m_mutex)
		std::atomic<uint32_t> pins{0};
	};
	void unpin(const VoxelStorage *storage) noexcept;
	void recycleLocked(VoxelStorage *storage) noexcept;

	mutable std::mutex m_mutex;
	std::vector<std::unique_ptr<VoxelStorage>> m_storage;
	std::vector<VoxelStorage *> m_freeList;
	// O(1) ownership and state tracking (issue #502). A block is in m_freeList
	// exactly when it is neither leased nor pinned. Kept outside the block so
	// VoxelStorage stays exactly CHUNK_VOLUME bytes.
	std::unordered_map<const VoxelStorage *, Entry> m_owned;
	std::atomic<size_t> m_activeCount{0};
};

inline void VoxelSnapshot::reset() noexcept
{
	if (!m_storage)
		return;
	m_pool->unpin(m_storage);
	m_pool = nullptr;
	m_storage = nullptr;
	m_occupiedSections = 0;
}
