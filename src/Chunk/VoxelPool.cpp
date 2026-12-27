#include "VoxelPool.hpp"
#include <Core/WorkloadTelemetry.hpp>
#include <algorithm>
#include <cassert>

VoxelPool::VoxelPool(size_t initialCapacity)
{
	if (initialCapacity > 0)
		reserve(initialCapacity);
}

VoxelPool::~VoxelPool()
{
	// unique_ptrs in m_storage automatically free all VoxelStorage blocks.
}

VoxelStorage *VoxelPool::acquire()
{
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		if (!m_freeList.empty())
		{
			VoxelStorage *s = m_freeList.back();
			m_freeList.pop_back();
			m_owned.at(s).leased = true;
			m_activeCount.fetch_add(1, std::memory_order_relaxed);
			return s;
		}
	}

	// Allocate uninitialized storage outside the mutex. Growing is an event,
	// not a gauge publication: the pool stays a low-level thread-safe
	// component and the main thread publishes the voxel.pool.* gauges as a
	// per-frame snapshot (issue #112 review).
	VoxelStorage *ptr = nullptr;
	{
		auto block = std::make_unique_for_overwrite<VoxelStorage>();
		ptr = block.get();
		std::lock_guard<std::mutex> lock(m_mutex);
		// Reserve before mutating m_storage/m_owned so an allocation failure
		// leaves pool state unchanged, and so unpin() (noexcept) never allocates.
		const size_t nextCount = m_storage.size() + 1;
		if (m_storage.capacity() < nextCount)
			m_storage.reserve(std::max(nextCount, m_storage.capacity() * 2));
		if (m_freeList.capacity() < nextCount)
			m_freeList.reserve(m_storage.capacity());
		m_owned.try_emplace(ptr, true);
		m_storage.push_back(std::move(block));
		m_activeCount.fetch_add(1, std::memory_order_relaxed);
	}
	telemetry::registry().add(telemetry::VoxelPoolGrow);
	return ptr;
}

void VoxelPool::release(VoxelStorage *storage)
{
	assert(storage != nullptr && "Cannot release null VoxelStorage");
	if (!storage)
		return;

	std::lock_guard<std::mutex> lock(m_mutex);

	// Two protection levels (issue #112 review, O(1) lookup #502):
	// Debug: a programming error is fatal and immediately visible.
	// Release: refuse invalid ownership without corrupting the pool.
	auto it = m_owned.find(storage);
	const bool owned = (it != m_owned.end());
	assert(owned && "VoxelStorage returned to wrong pool");
	if (!owned)
		return;

	const bool alreadyFree = !it->second.leased;
	assert(!alreadyFree && "Double release of VoxelStorage detected");
	if (alreadyFree)
		return;

	it->second.leased = false;
	if (it->second.pins.load(std::memory_order_acquire) == 0)
		recycleLocked(storage);
}

void VoxelPool::unpin(const VoxelStorage *storage) noexcept
{
	std::lock_guard<std::mutex> lock(m_mutex);
	auto it = m_owned.find(storage);
	assert(it != m_owned.end() && "VoxelSnapshot returned to wrong pool");
	// Release order pairs with the owner's acquire load in
	// WorldChunk::detachFromSnapshots(): every read made through the snapshot
	// happens before the owner's next in-place write.
	const uint32_t previous = it->second.pins.fetch_sub(1, std::memory_order_acq_rel);
	assert(previous > 0 && "VoxelSnapshot pin underflow");
	if (previous == 1 && !it->second.leased)
		recycleLocked(const_cast<VoxelStorage *>(storage));
}

std::atomic<uint32_t> &VoxelPool::pinCount(const VoxelStorage *storage)
{
	std::lock_guard<std::mutex> lock(m_mutex);
	return m_owned.at(storage).pins;
}

void VoxelPool::recycleLocked(VoxelStorage *storage) noexcept
{
	m_freeList.push_back(storage);

	// Guard against silent underflow if a broken lifecycle double-frees.
	const size_t active = m_activeCount.load(std::memory_order_relaxed);
	assert(active > 0 && "VoxelPool active count underflow");
	if (active > 0)
		m_activeCount.fetch_sub(1, std::memory_order_relaxed);
}

size_t VoxelPool::capacity() const
{
	std::lock_guard<std::mutex> lock(m_mutex);
	return m_storage.size();
}

size_t VoxelPool::activeCount() const
{
	return m_activeCount.load(std::memory_order_relaxed);
}

size_t VoxelPool::freeCount() const
{
	std::lock_guard<std::mutex> lock(m_mutex);
	return m_freeList.size();
}

void VoxelPool::reserve(size_t minCapacity)
{
	std::lock_guard<std::mutex> lock(m_mutex);
	if (m_storage.size() >= minCapacity)
		return;

	const size_t addCount = minCapacity - m_storage.size();
	m_storage.reserve(m_storage.size() + addCount);
	m_freeList.reserve(m_freeList.size() + addCount);
	m_owned.reserve(m_owned.size() + addCount);

	for (size_t i = 0; i < addCount; ++i)
	{
		auto block = std::make_unique_for_overwrite<VoxelStorage>();
		VoxelStorage *ptr = block.get();
		m_storage.push_back(std::move(block));
		m_freeList.push_back(ptr);
		m_owned.try_emplace(ptr, false);
	}
}

VoxelPool &VoxelPool::defaultPool()
{
	static VoxelPool s_defaultPool;
	return s_defaultPool;
}
