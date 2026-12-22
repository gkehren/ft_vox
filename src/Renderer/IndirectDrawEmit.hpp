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

