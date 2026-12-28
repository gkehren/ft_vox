#include "Vulkan/MeshArena.hpp"
#include "Vulkan/VkBounds.hpp"

#include <algorithm>
#include <limits>
#include <stdexcept>
#include <cassert>
#include <iostream>

void MeshArena::init(VmaAllocator allocator, GpuResourceRetire &retire, VkDeviceSize pageSize,
					 VkBufferUsageFlags usage, uint32_t alignment, telemetry::Gauge gauge,
					 uint32_t framesInFlight, VkDeviceSize maxPageSize)
{
	if (allocator == VK_NULL_HANDLE)
		throw std::invalid_argument("MeshArena::init: allocator must be valid");
	if (pageSize == 0 || pageSize > std::numeric_limits<uint32_t>::max())
		throw std::invalid_argument("MeshArena::init: pageSize must be in [1, UINT32_MAX]");
	if (maxPageSize > std::numeric_limits<uint32_t>::max())
		throw std::invalid_argument("MeshArena::init: maxPageSize must be <= UINT32_MAX");
	if (alignment == 0)
		throw std::invalid_argument("MeshArena::init: alignment must be nonzero");
	m_allocator = allocator;
	m_retire = &retire;
	m_pageSize = pageSize;
	m_maxPageSize = std::max(pageSize, maxPageSize);
	m_usage = usage;
	m_alignment = alignment;
	m_gauge = gauge;
	// framesInFlight + 1: a range retired during frame F's upload was last
	// referenced by frame F-1's commands; one extra frame of margin, in
	// line with GpuResourceRetire's own safety window.
	m_retireDelay = framesInFlight + 1;
}

void MeshArena::shutdown()
{
	for (Page &p : m_pages)
	{
		if (p.alive)
			destroyBuffer(m_allocator, p.buf);
		p = {};
	}
	m_pages.clear();
	m_retiringPages.clear();
	m_reusablePages.clear();
	m_pending.clear();
	m_pendingKeys.clear();
	m_frame = 0;
	m_highWater = 0;
	m_liveBytes = 0;
	m_liveBlocks = 0;
	m_failNextPages = 0;
	m_failNextAllocs = 0;
}

uint32_t MeshArena::createPage(uint32_t atLeastBytes)
{
	// Deterministic test hook: fail exactly as a VMA OOM would.
	if (m_failNextPages > 0)
	{
		--m_failNextPages;
		return kNoPage;
	}
	// Dedicated oversize pages round up to whole m_pageSize units so the
	// arena keeps a predictable page quantum. When m_maxPageSize > m_pageSize,
	// subsequent live pages grow geometrically (1x -> 2x -> 4x up to
	// m_maxPageSize) to keep high-VD worlds on fewer pages and fewer VB/IB
	// binds while keeping VD<=512 page 0 unchanged (issue #609).
	if (m_pageSize == 0)
		return kNoPage;
	VkDeviceSize minSize = m_pageSize;
	while (minSize < atLeastBytes)
	{
		if (minSize > std::numeric_limits<uint32_t>::max() / 2)
		{
			minSize = std::numeric_limits<uint32_t>::max();
			if (minSize < atLeastBytes)
				return kNoPage;
			break;
		}
		minSize *= 2;
	}

	uint32_t livePages = 0;
	for (const Page &existing : m_pages)
		if (existing.alive)
			++livePages;
	VkDeviceSize size = minSize;
	if (m_maxPageSize > m_pageSize && livePages > 0)
	{
		VkDeviceSize grown = m_pageSize;
		for (uint32_t i = 0; i < livePages && grown < m_maxPageSize; ++i)
			grown = std::min(m_maxPageSize, grown * 2);
		size = std::max(size, grown);
	}

	Page p;
	for (;;)
	{
		try
		{
			p.buf = createBuffer(m_allocator, size,
			                     VK_BUFFER_USAGE_TRANSFER_SRC_BIT |
			                         VK_BUFFER_USAGE_TRANSFER_DST_BIT | m_usage,
			                     VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE);
		}
		catch (const std::runtime_error &)
		{
			p.buf = {};
		}
		if (p.buf.buffer != VK_NULL_HANDLE)
			break;
		if (size <= minSize)
		{
			// VMA could not back even the minimum page: report failure so the
			// caller retries next frame.
			return kNoPage;
		}
		size = std::max(minSize, size / 2);
	}
	trackMeshBuffer(p.buf, m_gauge);
	telemetry::registry().add(telemetry::ArenaGrow);
	p.alive = true;
	p.freeList.emplace_back(0, static_cast<uint32_t>(size));
	if (!m_reusablePages.empty())
	{
		const uint32_t slot = m_reusablePages.back();
		m_reusablePages.pop_back();
		m_pages[static_cast<size_t>(slot)] = std::move(p);
		return slot;
	}
	const uint32_t slot = static_cast<uint32_t>(m_pages.size());
	m_pages.push_back(std::move(p));
	return slot;
}

bool MeshArena::allocate(uint32_t bytes, Range &out)
{
	out = {};
	if (bytes == 0)
		return true;
	if (m_failNextAllocs > 0)
	{
		--m_failNextAllocs;
		return false;
	}
	const auto aligned64 = vkbounds::checkedAlignUp(bytes, m_alignment);
	if (!aligned64 || *aligned64 > std::numeric_limits<uint32_t>::max())
		return false;
	const uint32_t aligned = static_cast<uint32_t>(*aligned64);

	for (size_t pi = 0; pi < m_pages.size(); ++pi)
	{
		Page &p = m_pages[pi];
		if (!p.alive)
			continue;
		for (size_t bi = 0; bi < p.freeList.size(); ++bi)
		{
			const auto [off, cap] = p.freeList[bi];
			const auto alignedOff64 = vkbounds::checkedAlignUp(off, m_alignment);
			if (!alignedOff64 || *alignedOff64 > std::numeric_limits<uint32_t>::max())
				continue;
			const uint32_t alignedOff = static_cast<uint32_t>(*alignedOff64);
			const uint32_t pad = alignedOff - off;
			if (pad > cap || aligned > cap - pad)
				continue;
			// First fit: shrink or remove the block, keeping the list
			// sorted by offset for O(1) coalescing on free.
			// Shrink the block, keeping any alignment padding free: the
			// page must be able to reconstruct its full capacity exactly
			// once every live range is freed, or it can never be released.
			const uint32_t restOff = alignedOff + aligned;
			const uint32_t restBytes = cap - pad - aligned;
			if (pad == 0)
			{
				if (restBytes == 0)
					p.freeList.erase(p.freeList.begin() + static_cast<long>(bi));
				else
					p.freeList[bi] = {restOff, restBytes};
			}
			else
			{
				p.freeList[bi] = {off, pad};
				if (restBytes > 0)
					p.freeList.insert(p.freeList.begin() + static_cast<long>(bi) + 1,
					                  {restOff, restBytes});
			}
			out.page = static_cast<uint32_t>(pi);
			out.offset = alignedOff;
			out.bytes = aligned;
			++m_liveBlocks;
			m_liveBytes += out.bytes;
			m_highWater = std::max(m_highWater, m_liveBytes);
			return true;
		}
	}

	// No existing block fits: grow by adding a page (never a blocking
	// realloc; issue #109 arena requirements).
	const uint32_t slot = createPage(aligned);
	if (slot == kNoPage)
		return false;
	Page &p = m_pages[static_cast<size_t>(slot)];
	out.page = slot;
	out.offset = 0;
	out.bytes = aligned;
	p.freeList.clear();
	p.freeList.emplace_back(aligned, static_cast<uint32_t>(p.buf.size) - aligned);
	++m_liveBlocks;
	m_liveBytes += out.bytes;
	m_highWater = std::max(m_highWater, m_liveBytes);
	return true;
}

void MeshArena::insertFree(uint32_t page, uint32_t offset, uint32_t bytes)
{
	Page &p = m_pages[static_cast<size_t>(page)];
	auto &list = p.freeList;
	auto it = std::lower_bound(list.begin(), list.end(), offset,
							   [](const FreeBlock &b, uint32_t off) { return b.first < off; });
	it = list.insert(it, {offset, bytes});
	// Coalesce with the previous and next blocks.
	if (it != list.begin())
	{
		auto prev = it - 1;
		if (prev->first + prev->second == offset)
		{
			prev->second += bytes;
			list.erase(it);
			it = prev;
		}
	}
	if (it + 1 != list.end() && it->first + it->second == (it + 1)->first)
	{
		it->second += (it + 1)->second;
		list.erase(it + 1);
	}
}

void MeshArena::retire(const Range &range)
{
	if (range.empty())
		return;
	// Double-retire detector (review §4.7, issue #506): O(1) lookup via
	// m_pendingKeys prevents duplicate insertion into the free list when
	// the delay expires — refuse it loudly in every build.
	const uint64_t key = rangeKey(range.page, range.offset);
	if (m_pendingKeys.contains(key))
	{
		std::cerr << "MeshArena double-retire refused: page=" << range.page
		          << " offset=" << range.offset << " bytes=" << range.bytes << std::endl;
		assert(false && "MeshArena::retire on an already-retired range");
		return;
	}
#ifndef NDEBUG
	// A range already fully covered by a free block is a double free too
	// (same detector as freeImmediate).
	const Page &p = m_pages[static_cast<size_t>(range.page)];
	for (const auto &[off, bytes] : p.freeList)
	{
		if (range.offset >= off && range.offset + range.bytes <= off + bytes)
		{
			std::cerr << "MeshArena retire of an already-free range: page=" << range.page
			          << " offset=" << range.offset << " bytes=" << range.bytes << std::endl;
			assert(false && "MeshArena::retire on an already-free range");
			return;
		}
	}
#endif
	m_pendingKeys.insert(key);
	m_pending.push_back({range, m_frame + m_retireDelay});
}

void MeshArena::freeImmediate(const Range &range)
{
	if (range.empty())
		return;
	Page &p = m_pages[static_cast<size_t>(range.page)];
#ifndef NDEBUG
	// Double-free detector (debug): a range already fully free must not be
	// freed again, or the free list exceeds the page capacity.
	for (const auto &[off, bytes] : p.freeList)
	{
		if (range.offset >= off && range.offset + range.bytes <= off + bytes)
		{
			std::cerr << "MeshArena double-free: page=" << range.page
			          << " offset=" << range.offset << " bytes=" << range.bytes
			          << std::endl;
			assert(false && "MeshArena::freeImmediate on an already-free range");
		}
	}
#endif
	if (m_liveBlocks > 0)
		--m_liveBlocks;
	m_liveBytes -= range.bytes;
	insertFree(range.page, range.offset, range.bytes);
	if (p.freeList.size() == 1 && p.freeList.front() == std::make_pair(0u, static_cast<uint32_t>(p.buf.size)))
		releasePage(range.page);
}

void MeshArena::beginFrame(uint64_t frameNumber)
{
	m_frame = frameNumber;
	// Release delayed frees whose safety delay has elapsed using O(N)
	// in-place compaction (issue #506).
	size_t writePending = 0;
	for (size_t i = 0; i < m_pending.size(); ++i)
	{
		const PendingFree entry = m_pending[i];
		if (entry.frame <= frameNumber)
		{
			const Range r = entry.range;
			m_pendingKeys.erase(rangeKey(r.page, r.offset));
			Page &p = m_pages[static_cast<size_t>(r.page)];
			if (!p.alive)
				continue;
			if (m_liveBlocks > 0)
				--m_liveBlocks;
			m_liveBytes -= r.bytes;
			insertFree(r.page, r.offset, r.bytes);
		}
		else
		{
			m_pending[writePending++] = entry;
		}
	}
	m_pending.resize(writePending);

	// Promote retired page slots once their safety window has elapsed so
	// m_pages stays bounded under repeated grow/drain streaming.
	size_t writeRetire = 0;
	for (size_t i = 0; i < m_retiringPages.size(); ++i)
	{
		const RetiringPage entry = m_retiringPages[i];
		if (entry.readyFrame <= frameNumber)
			m_reusablePages.push_back(entry.page);
		else
			m_retiringPages[writeRetire++] = entry;
	}
	m_retiringPages.resize(writeRetire);

	// Pages whose whole capacity is back in one free block have no live
	// range left; hand the buffer to the frame-aware retire queue.
	for (size_t pi = 0; pi < m_pages.size(); ++pi)
	{
		Page &p = m_pages[pi];
		if (p.alive && p.freeList.size() == 1 &&
			p.freeList.front() == std::make_pair(0u, static_cast<uint32_t>(p.buf.size)))
		{
			releasePage(static_cast<uint32_t>(pi));
		}
	}

	// Per-arena gauges are published by MeshArenas::beginFrame as a single
	// aggregate over the four streams.
}

void MeshArena::releasePage(uint32_t pageIndex)
{
	Page &p = m_pages[static_cast<size_t>(pageIndex)];
	// The retire queue delays the actual destruction past the frames that
	// may still bind this page.
	if (m_retire)
		m_retire->retireBuffer(std::move(p.buf));
	else
		destroyBuffer(m_allocator, p.buf);
	p.buf = {};
	p.freeList.clear();
	p.alive = false;
	m_retiringPages.push_back({pageIndex, m_frame + m_retireDelay});
}

VkBuffer MeshArena::pageBuffer(uint32_t page) const
{
	return m_pages[static_cast<size_t>(page)].buf.buffer;
}

MeshArena::Metrics MeshArena::metrics() const
{
	Metrics m;
	m.liveBlocks = m_liveBlocks;
	m.liveBytes = m_liveBytes;
	m.highWaterBytes = m_highWater;
	for (const Page &p : m_pages)
	{
		if (!p.alive)
			continue;
		++m.pages;
		uint64_t free = 0;
		for (const auto &[off, bytes] : p.freeList)
			free += bytes;
		m.freeBytes += free;
	}
	m.highWaterBytes = m_highWater;
	return m;
}

void MeshArenas::init(VmaAllocator allocator, GpuResourceRetire &retire, uint32_t vertexAlignment,
	                  uint32_t framesInFlight,
	                  VkDeviceSize opaqueVertexPageSize, VkDeviceSize opaqueIndexPageSize,
	                  VkDeviceSize waterVertexPageSize, VkDeviceSize waterIndexPageSize)
{
	// Pass framesInFlight through untouched: MeshArena::init derives the
	// retirement margin (framesInFlight + 1) in exactly one place. Adding it
	// here too would double the margin (issue #121 review).
	// Cap geometric growth at 2x base page size (256 MiB vertex / 128 MiB index)
	// so high-VD sessions use fewer pages without over-allocating 512 MiB tails
	// when a world sits just over 384 MiB (issue #609).
	constexpr VkDeviceSize kMaxPageU32 = std::numeric_limits<uint32_t>::max();
	const VkDeviceSize maxVertexPage =
		opaqueVertexPageSize <= kMaxPageU32 / 2 ? opaqueVertexPageSize * 2 : kMaxPageU32;
	const VkDeviceSize maxIndexPage =
		opaqueIndexPageSize <= kMaxPageU32 / 2 ? opaqueIndexPageSize * 2 : kMaxPageU32;
	opaqueVertex.init(allocator, retire, opaqueVertexPageSize,
					  VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, vertexAlignment,
					  telemetry::GpuOpaqueVertex, framesInFlight, maxVertexPage);
	opaqueIndex.init(allocator, retire, opaqueIndexPageSize,
					 VK_BUFFER_USAGE_INDEX_BUFFER_BIT, sizeof(uint32_t),
					 telemetry::GpuOpaqueIndex, framesInFlight, maxIndexPage);
	waterVertex.init(allocator, retire, waterVertexPageSize,
					 VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, vertexAlignment,
					 telemetry::GpuWaterVertex, framesInFlight);
	waterIndex.init(allocator, retire, waterIndexPageSize,
					VK_BUFFER_USAGE_INDEX_BUFFER_BIT, sizeof(uint32_t),
					telemetry::GpuWaterIndex, framesInFlight);
}

void MeshArenas::shutdown()
{
	opaqueVertex.shutdown();
	opaqueIndex.shutdown();
	waterVertex.shutdown();
	waterIndex.shutdown();
}

void MeshArenas::beginFrame(uint64_t frameNumber)
{
	opaqueVertex.beginFrame(frameNumber);
	opaqueIndex.beginFrame(frameNumber);
	waterVertex.beginFrame(frameNumber);
	waterIndex.beginFrame(frameNumber);

	// Aggregated arena telemetry (issue #109): the gauges describe the four
	// streams together; the high-water mark tracks the live total across
	// all arenas at the same instant (summing per-arena high-waters would
	// mix unrelated instants).
	const uint64_t currentLive = opaqueVertex.liveBytes() + opaqueIndex.liveBytes() +
	                             waterVertex.liveBytes() + waterIndex.liveBytes();
	m_totalHighWater = std::max(m_totalHighWater, currentLive);

	uint64_t freeBytes = 0;
	uint32_t pages = 0;
	for (const MeshArena *a : {&opaqueVertex, &opaqueIndex, &waterVertex, &waterIndex})
	{
		const auto m = a->metrics();
		freeBytes += m.freeBytes;
		pages += m.pages;
	}
	telemetry::registry().set(telemetry::ArenaPages, pages);
	telemetry::registry().set(telemetry::ArenaFreeBytes, freeBytes);
	telemetry::registry().set(telemetry::ArenaHighWater, m_totalHighWater);
}
