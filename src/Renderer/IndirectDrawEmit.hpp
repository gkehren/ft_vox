#pragma once

// Draw-time emitter for page-pair groups of indirect commands (issue #109
// review). Shared by OpaquePass / ShadowPass / WaterPass so the batching
// rules (multiDrawIndirect, maxDrawIndirectCount) exist in exactly one
// implementation instead of three that can drift.

#include "Renderer/IndirectDrawUtils.hpp"
#include "Renderer/VoxelDrawDataLayout.hpp"
#include "Chunk/Chunk.hpp"

#include <volk.h>

#include <algorithm>
#include <array>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <vector>

inline uint64_t drawPagePairKey(uint32_t vertexPage, uint32_t indexPage)
{
	return (uint64_t(vertexPage) << 32) | indexPage;
}

inline uint64_t drawPagePairKey(const Chunk::IndirectDraw &d)
{
	return drawPagePairKey(d.vertexPage, d.indexPage);
}

/// Sentinel key guaranteed never to match a live MeshArena page pair
/// (MeshArena::kNoPage == UINT32_MAX).
inline constexpr uint64_t kNoPagePairKey = ~uint64_t{0};

/// Stably groups `items[begin..end)` by a 64-bit page-pair key in O(N) time
/// when there are at most MaxKeys distinct keys (falling back to
/// std::stable_sort otherwise). Reuses `scratch` to avoid per-frame heap
/// allocations, and returns without copying when the subrange already has no
/// interleaved runs (fast path for single-page VD<=512 sessions). Key order
/// follows first appearance so front-to-back ordering is preserved within each
/// group and across first-seen groups (issue #609).
///
/// When `remapOut` is non-null, writes `remapOut[oldIdx] = newIdx` for every
/// element in `[begin, end)` (indexed relative to `items.data()`) so callers
/// with external command indices (such as SectionOcclusion) can remap in O(M).
template <size_t MaxKeys = 64, typename T, typename KeyFn>
void groupRangeByPagePairStable(std::vector<T> &items, size_t begin, size_t end, KeyFn &&keyOf,
								std::vector<T> &scratch, std::vector<uint32_t> *remapOut = nullptr)
{
	assert(begin <= end && end <= items.size());
	const size_t n = end - begin;
	if (remapOut && remapOut->size() < items.size())
		remapOut->resize(items.size());
	if (n <= 1)
	{
		if (remapOut && n == 1)
			(*remapOut)[begin] = static_cast<uint32_t>(begin);
		return;
	}

	std::array<uint64_t, MaxKeys> keys{};
	std::array<uint32_t, MaxKeys> counts{};
	size_t keyCount = 0;
	size_t prevIdx = MaxKeys;
	uint64_t prevKey = 0;
	bool interleaved = false;
	bool overflow = false;

	auto findKey = [&](uint64_t key) -> size_t {
		for (size_t k = 0; k < keyCount; ++k)
			if (keys[k] == key)
				return k;
		return keyCount;
	};

	for (size_t i = begin; i < end; ++i)
	{
		const uint64_t key = keyOf(items[i]);
		if (prevIdx < keyCount && key == prevKey)
		{
			++counts[prevIdx];
			continue;
		}
		const size_t idx = findKey(key);
		if (idx < keyCount)
		{
			interleaved = true;
			++counts[idx];
			prevIdx = idx;
		}
		else if (keyCount < MaxKeys)
		{
			keys[keyCount] = key;
			counts[keyCount] = 1;
			prevIdx = keyCount;
			++keyCount;
		}
		else
		{
			overflow = true;
			interleaved = true;
			break;
		}
		prevKey = key;
	}

	if (!interleaved)
	{
		if (remapOut)
			for (size_t i = begin; i < end; ++i)
				(*remapOut)[i] = static_cast<uint32_t>(i);
		return;
	}

	if (overflow)
	{
		if (!remapOut)
		{
			std::stable_sort(items.begin() + static_cast<ptrdiff_t>(begin),
							 items.begin() + static_cast<ptrdiff_t>(end),
							 [&](const T &a, const T &b) { return keyOf(a) < keyOf(b); });
			return;
		}
		std::vector<uint32_t> order(n);
		for (size_t i = 0; i < n; ++i)
			order[i] = static_cast<uint32_t>(begin + i);
		std::stable_sort(order.begin(), order.end(),
						 [&](uint32_t a, uint32_t b) { return keyOf(items[a]) < keyOf(items[b]); });
		scratch.resize(n);
		for (size_t i = 0; i < n; ++i)
		{
			scratch[i] = items[order[i]];
			(*remapOut)[order[i]] = static_cast<uint32_t>(begin + i);
		}
		if (begin == 0 && end == items.size())
			items.swap(scratch);
		else
			std::copy(scratch.begin(), scratch.end(), items.begin() + static_cast<ptrdiff_t>(begin));
		return;
	}

	std::array<uint32_t, MaxKeys> offsets{};
	uint32_t running = 0;
	for (size_t k = 0; k < keyCount; ++k)
	{
		offsets[k] = running;
		running += counts[k];
	}
	scratch.resize(n);
	size_t scatterIdx = MaxKeys;
	uint64_t scatterKey = 0;
	for (size_t i = begin; i < end; ++i)
	{
		const uint64_t key = keyOf(items[i]);
		if (!(scatterIdx < keyCount && key == scatterKey))
		{
			scatterIdx = findKey(key);
			scatterKey = key;
		}
		const uint32_t dstLocal = offsets[scatterIdx]++;
		scratch[dstLocal] = items[i];
		if (remapOut)
			(*remapOut)[i] = static_cast<uint32_t>(begin + dstLocal);
	}
	if (begin == 0 && end == items.size())
		items.swap(scratch);
	else
		std::copy(scratch.begin(), scratch.end(), items.begin() + static_cast<ptrdiff_t>(begin));
}

template <size_t MaxKeys = 64, typename T, typename KeyFn>
void groupByPagePairStable(std::vector<T> &items, KeyFn &&keyOf, std::vector<T> &scratch)
{
	groupRangeByPagePairStable<MaxKeys>(items, 0, items.size(), std::forward<KeyFn>(keyOf), scratch, nullptr);
}

/// Record `commandCount` consecutive VkDrawIndexedIndirectCommand entries
/// starting at `firstCommand`, split into batches of at most `maxBatch`
/// (batchLimit from indirectBatchLimit). With maxBatch == 1 this degrades to
/// one draw per command - the spec-legal fallback - without any extra branch
/// at the call sites.
inline void issueIndirectRange(VkCommandBuffer cmd, VkBuffer indirectBuffer,
							   size_t firstCommand, size_t commandCount, uint32_t maxBatch)
{
	size_t done = 0;
	while (done < commandCount)
	{
		const uint32_t batch =
			static_cast<uint32_t>(std::min<size_t>(commandCount - done, maxBatch));
		vkCmdDrawIndexedIndirect(cmd, indirectBuffer,
								 (firstCommand + done) * sizeof(VkDrawIndexedIndirectCommand),
								 batch, sizeof(VkDrawIndexedIndirectCommand));
		done += batch;
	}
}

struct PageBatch
{
	uint64_t key{0};
	uint32_t first{0};
	uint32_t count{0};
};

/// Result of emitGroupedIndirectDraws.
struct GroupedDraws
{
	/// Run path: number of valid contiguous same-key PageBatch entries.
	/// Fallback path: 0 — iterate contiguous same-key runs over `src` instead.
	size_t batchCount{0};
	/// True when > MaxBatches contiguous same-key runs forced the sequential
	/// fallback (src[0..count) and dst[0..count) preserve exact input order).
	bool usedFallback{false};
};

/// Emits `count` draw commands into `dst` and `drawDataOut` while preserving
/// the caller's exact near-to-far Early-Z order (issue #505). Merges only
/// *contiguous* draws sharing the same arena (vertexPage, indexPage) pair into
/// a single PageBatch instead of globally regrouping interleaved pages (which
/// would place farther draws ahead of nearer draws and defeat Early-Z/HSR).
/// When the number of contiguous runs exceeds MaxBatches, emits the remaining
/// draws sequentially in input order and sets usedFallback == true.
template <size_t MaxBatches = 128>
GroupedDraws emitGroupedIndirectDraws(
	Chunk::IndirectDraw *src, size_t count, uint32_t baseInstance,
	VkDrawIndexedIndirectCommand *dst, VoxelDrawData *drawDataOut,
	std::array<PageBatch, MaxBatches> &outBatches)
{
	if (count == 0)
		return {};

	auto writeEntry = [&](size_t dstIdx, const Chunk::IndirectDraw &d) {
		dst[dstIdx] = d.cmd;
		dst[dstIdx].firstInstance = static_cast<uint32_t>(baseInstance + dstIdx);
		if (drawDataOut)
		{
			drawDataOut[baseInstance + dstIdx].worldOrigin = d.chunkOrigin;
			drawDataOut[baseInstance + dstIdx].flags = 0;
		}
	};

	size_t batchCount = 0;
	uint64_t currentKey = 0;
	bool overflow = false;
	for (size_t i = 0; i < count; ++i)
	{
		writeEntry(i, src[i]);
		if (overflow)
			continue;
		const uint64_t key = (uint64_t(src[i].vertexPage) << 32) | src[i].indexPage;
		if (batchCount > 0 && key == currentKey)
		{
			++outBatches[batchCount - 1].count;
		}
		else if (batchCount < MaxBatches)
		{
			outBatches[batchCount] = {key, static_cast<uint32_t>(i), 1u};
			currentKey = key;
			++batchCount;
		}
		else
		{
			overflow = true;
		}
	}

	if (overflow)
		return {0, true};
	return {batchCount, false};
}

/// Visits every contiguous same-page-pair run produced by
/// emitGroupedIndirectDraws (both the PageBatch fast path and the >MaxBatches
/// fallback path), invoking `onRun(key, first, runCount)` for each run.
template <size_t MaxBatches = 128, typename Fn>
void forEachGroupedRun(const Chunk::IndirectDraw *src, size_t count, const GroupedDraws &grouped,
					   const std::array<PageBatch, MaxBatches> &batches, Fn &&onRun)
{
	if (count == 0)
		return;
	if (!grouped.usedFallback)
	{
		for (size_t b = 0; b < grouped.batchCount; ++b)
			onRun(batches[b].key, batches[b].first, static_cast<size_t>(batches[b].count));
		return;
	}
	size_t i = 0;
	while (i < count)
	{
		const uint64_t key = drawPagePairKey(src[i]);
		size_t j = i + 1;
		while (j < count && drawPagePairKey(src[j]) == key)
			++j;
		onRun(key, static_cast<uint32_t>(i), j - i);
		i = j;
	}
}

