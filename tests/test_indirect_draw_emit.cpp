// IndirectDrawEmit bucket grouping (issue #122 review): stability,
// firstInstance/drawData coherence, single-key fast path and the >128
// page-pair fallback. Header-only: no Vulkan device, no function loading.

#include "Renderer/IndirectDrawEmit.hpp"

#include <array>
#include <iostream>
#include <vector>


#include "TestMain.hpp"

namespace
{
Chunk::IndirectDraw makeDraw(uint32_t vertexPage, uint32_t indexPage, uint32_t firstIndex,
                             glm::ivec3 origin)
{
	Chunk::IndirectDraw d;
	d.cmd = {100u + firstIndex, 1, firstIndex, 0, 0};
	d.vertexPage = vertexPage;
	d.indexPage = indexPage;
	d.chunkOrigin = origin;
	return d;
}

uint64_t keyOf(uint32_t vertexPage, uint32_t indexPage)
{
	return (uint64_t(vertexPage) << 32) | indexPage;
}
} // namespace

int main()
{
	constexpr uint32_t base = voxel_draw::kWaterBase;
	// The helper indexes drawData[baseInstance + i]: the table must span the
	// whole layout. Heap-allocated once, reused by every scenario.
	std::vector<VoxelDrawData> drawData(voxel_draw::kEntryCount);
	std::vector<VkDrawIndexedIndirectCommand> dstBuf(voxel_draw::kCommandsPerPass);

	// A) Single bucket: one distinct page pair.
	{
		std::vector<Chunk::IndirectDraw> src = {
			makeDraw(1, 2, 0, {1, 0, 0}),
			makeDraw(1, 2, 1, {1, 0, 0}),
			makeDraw(1, 2, 2, {2, 0, 0}),
			makeDraw(1, 2, 3, {2, 0, 0}),
		};
		VkDrawIndexedIndirectCommand *dst = dstBuf.data();
		std::fill(dst, dst + 8, VkDrawIndexedIndirectCommand{});
		std::fill(drawData.begin(), drawData.begin() + base + 8, VoxelDrawData{});
		std::array<PageBatch, 128> batches{};
		const GroupedDraws g = emitGroupedIndirectDraws(src.data(), src.size(), base,
		                                                dst, drawData.data(), batches);
		CHECK(!g.usedFallback && g.batchCount == 1, "A: single bucket detected");
		CHECK(batches[0].key == keyOf(1, 2) && batches[0].first == 0 && batches[0].count == 4,
		      "A: single bucket covers everything");
		for (size_t i = 0; i < src.size(); ++i)
			CHECK(dst[i].firstIndex == src[i].cmd.firstIndex, "A: order preserved");
	}

	// B) Interleaved pages preserve exact near-to-far Early-Z order (issue #505):
	// A0 B0 A1 B1 A2 emits 5 contiguous runs in order, never reordering A2 ahead of B0.
	{
		std::vector<Chunk::IndirectDraw> src;
		for (uint32_t i = 0; i < 3; ++i)
			src.push_back(makeDraw(0, 0, i, {7, 0, 0}));          // A0 A1 A2
		for (uint32_t i = 0; i < 2; ++i)
			src.push_back(makeDraw(1, 1, 10 + i, {8, 0, 0}));     // B0 B1
		// Interleave: A0 B0 A1 B1 A2
		std::vector<Chunk::IndirectDraw> interleaved = {
			src[0], src[3], src[1], src[4], src[2]};
		VkDrawIndexedIndirectCommand *dst = dstBuf.data();
		std::fill(dst, dst + 8, VkDrawIndexedIndirectCommand{});
		std::fill(drawData.begin(), drawData.begin() + base + 8, VoxelDrawData{});
		std::array<PageBatch, 128> batches{};
		const GroupedDraws g = emitGroupedIndirectDraws(interleaved.data(), interleaved.size(), base,
		                                                dst, drawData.data(), batches);
		CHECK(!g.usedFallback && g.batchCount == 5, "B: interleaved preserves 5 contiguous runs");
		for (size_t i = 0; i < interleaved.size(); ++i)
		{
			CHECK(batches[i].first == i && batches[i].count == 1, "B: run bounds match input slot");
			CHECK(dst[i].firstIndex == interleaved[i].cmd.firstIndex,
			      "B: near-to-far order strictly preserved across interleaved pages");
		}
	}

	// C) Contiguous same-page runs still merge, and firstInstance/drawData
	// remain coherent with final positions.
	{
		std::vector<Chunk::IndirectDraw> input = {
			makeDraw(0, 0, 0, {100, 0, 0}),   // A0
			makeDraw(0, 0, 1, {100, 0, 0}),   // A1
			makeDraw(1, 1, 2, {200, 0, 0}),   // B0
			makeDraw(0, 0, 3, {100, 0, 0}),   // A2
		};
		VkDrawIndexedIndirectCommand *dst = dstBuf.data();
		std::fill(dst, dst + 8, VkDrawIndexedIndirectCommand{});
		std::fill(drawData.begin(), drawData.begin() + base + 8, VoxelDrawData{});
		std::array<PageBatch, 128> batches{};
		const GroupedDraws g = emitGroupedIndirectDraws(input.data(), input.size(), base,
		                                                dst, drawData.data(), batches);
		CHECK(g.batchCount == 3 && !g.usedFallback, "C: contiguous runs merged (AA B A)");
		CHECK(batches[0].first == 0 && batches[0].count == 2 &&
		      batches[1].first == 2 && batches[1].count == 1 &&
		      batches[2].first == 3 && batches[2].count == 1,
		      "C: merged run spans match");
		CHECK(dst[0].firstIndex == 0 && dst[1].firstIndex == 1 &&
		      dst[2].firstIndex == 2 && dst[3].firstIndex == 3,
		      "C: input order strictly preserved");
		CHECK(dst[0].firstInstance == base && dst[1].firstInstance == base + 1 &&
		      dst[2].firstInstance == base + 2 && dst[3].firstInstance == base + 3,
		      "C: firstInstance follows final slot");
		CHECK(drawData[base].worldOrigin == glm::ivec3(100, 0, 0) &&
		      drawData[base + 1].worldOrigin == glm::ivec3(100, 0, 0) &&
		      drawData[base + 2].worldOrigin == glm::ivec3(200, 0, 0) &&
		      drawData[base + 3].worldOrigin == glm::ivec3(100, 0, 0),
		      "C: drawData entries match their draws");
	}

	// D) Single-key fast path is consistent with a multi-bucket run of one
	// bucket: same dst, same firstInstance series.
	{
		std::vector<Chunk::IndirectDraw> src;
		for (uint32_t i = 0; i < 3; ++i)
			src.push_back(makeDraw(3, 4, i, {9, 0, 0}));
		VkDrawIndexedIndirectCommand *dst = dstBuf.data();
		std::fill(dst, dst + 8, VkDrawIndexedIndirectCommand{});
		std::fill(drawData.begin(), drawData.begin() + base + 8, VoxelDrawData{});
		std::array<PageBatch, 128> batches{};
		const GroupedDraws g = emitGroupedIndirectDraws(src.data(), src.size(), base,
		                                                dst, drawData.data(), batches);
		CHECK(g.batchCount == 1 && !g.usedFallback, "D: fast path");
		for (size_t i = 0; i < src.size(); ++i)
		{
			CHECK(dst[i].firstInstance == base + static_cast<uint32_t>(i),
			      "D: sequential firstInstance");
			CHECK(drawData[base + i].worldOrigin == glm::ivec3(9, 0, 0), "D: drawData filled");
		}
	}

	// E) Exactly MaxBatches distinct pairs: bucket path succeeds.
	{
		constexpr size_t kPairs = 128;
		std::vector<Chunk::IndirectDraw> src;
		for (size_t p = 0; p < kPairs; ++p)
			src.push_back(makeDraw(static_cast<uint32_t>(p), static_cast<uint32_t>(p),
			                       static_cast<uint32_t>(p), {static_cast<int>(p), 0, 0}));
		std::fill(drawData.begin(), drawData.end(), VoxelDrawData{});
		VkDrawIndexedIndirectCommand *dst = dstBuf.data();
		std::array<PageBatch, 128> batches{};
		const GroupedDraws g = emitGroupedIndirectDraws(src.data(), src.size(), base,
		                                                dst, drawData.data(), batches);
		CHECK(!g.usedFallback && g.batchCount == kPairs, "E: 128 buckets succeed");
		for (size_t p = 0; p < kPairs; ++p)
			CHECK(dst[p].firstIndex == p, "E: identity order (input already one per pair)");
	}

	// F) MaxBatches + 1 distinct runs: fallback preserves input near-to-far order.
	{
		constexpr size_t kPairs = 129;
		std::vector<Chunk::IndirectDraw> src;
		for (size_t p = 0; p < kPairs; ++p)
			src.push_back(makeDraw(static_cast<uint32_t>(p), static_cast<uint32_t>(p),
			                       static_cast<uint32_t>(p), {static_cast<int>(p), 0, 0}));
		// Shuffle deterministically to ensure fallback does NOT re-sort by key.
		std::vector<Chunk::IndirectDraw> shuffled;
		for (size_t i = 0; i < kPairs; ++i)
			shuffled.push_back(src[(i * 7919u) % kPairs]);
		std::fill(drawData.begin(), drawData.end(), VoxelDrawData{});
		VkDrawIndexedIndirectCommand *dst = dstBuf.data();
		std::array<PageBatch, 128> batches{};
		const GroupedDraws g = emitGroupedIndirectDraws(shuffled.data(), shuffled.size(), base,
		                                                dst, drawData.data(), batches);
		CHECK(g.usedFallback && g.batchCount == 0, "F: 129 runs take the fallback");
		for (size_t i = 0; i < kPairs; ++i)
		{
			CHECK(dst[i].firstIndex == shuffled[i].cmd.firstIndex,
			      "F: fallback preserves exact input order");
			CHECK(dst[i].firstInstance == base + static_cast<uint32_t>(i),
			      "F: sequential firstInstance");
			CHECK(drawData[base + i].worldOrigin == shuffled[i].chunkOrigin,
			      "F: drawData matches its draw");
		}
	}

	// G) groupByPagePairStable (issue #609): collapses interleaved runs into
	//    one contiguous batch per key, preserves first-appearance key order and
	//    intra-key relative order, no-ops on non-interleaved input, and falls
	//    back to stable_sort beyond MaxKeys.
	{
		std::vector<Chunk::IndirectDraw> scratch;
		const auto keyFn = [](const Chunk::IndirectDraw &d) { return drawPagePairKey(d); };

		// Interleaved: B0 A0 B1 C0 A1 B2 -> B0 B1 B2 A0 A1 C0
		std::vector<Chunk::IndirectDraw> draws = {
			makeDraw(2, 1, 10, {1, 0, 0}), // B0
			makeDraw(0, 0, 1,  {2, 0, 0}), // A0
			makeDraw(2, 1, 11, {3, 0, 0}), // B1
			makeDraw(1, 0, 20, {4, 0, 0}), // C0
			makeDraw(0, 0, 2,  {5, 0, 0}), // A1
			makeDraw(2, 1, 12, {6, 0, 0}), // B2
		};
		groupByPagePairStable(draws, keyFn, scratch);
		CHECK(draws.size() == 6 &&
		          draws[0].cmd.firstIndex == 10 && draws[1].cmd.firstIndex == 11 &&
		          draws[2].cmd.firstIndex == 12 && draws[3].cmd.firstIndex == 1 &&
		          draws[4].cmd.firstIndex == 2 && draws[5].cmd.firstIndex == 20,
		      "G: stable grouping preserves first-seen key order and intra-key order");

		// Emitting after grouping produces exactly 3 batches (one per page pair).
		VkDrawIndexedIndirectCommand *dst = dstBuf.data();
		std::array<PageBatch, 128> batches{};
		const GroupedDraws g = emitGroupedIndirectDraws(draws.data(), draws.size(), base,
		                                                dst, drawData.data(), batches);
		CHECK(!g.usedFallback && g.batchCount == 3 &&
		          batches[0].count == 3 && batches[1].count == 2 && batches[2].count == 1,
		      "G: emitGroupedIndirectDraws merges grouped output into 3 batches");

		// Already-contiguous input does not disturb order or copy into scratch.
		scratch.clear();
		groupByPagePairStable(draws, keyFn, scratch);
		CHECK(scratch.empty() && draws[0].cmd.firstIndex == 10 && draws[5].cmd.firstIndex == 20,
		      "G: non-interleaved fast path avoids scatter copy");

		// Overflow (> MaxKeys = 4) falls back to std::stable_sort cleanly.
		std::vector<Chunk::IndirectDraw> many;
		for (uint32_t k = 0; k < 6; ++k)
			many.push_back(makeDraw(5u - k, 0, k, {static_cast<int>(k), 0, 0}));
		many.push_back(makeDraw(5u, 0, 99, {99, 0, 0})); // duplicate key 5 to verify stability
		groupByPagePairStable<4>(many, keyFn, scratch);
		CHECK(many.size() == 7 && many[0].vertexPage == 0 &&
		          many[5].vertexPage == 5 && many[5].cmd.firstIndex == 0 &&
		          many[6].vertexPage == 5 && many[6].cmd.firstIndex == 99,
		      "G: >MaxKeys overflow falls back to stable_sort preserving intra-key order");

		// H) Subrange grouping + remapOut coherence (SectionOcclusion index remap).
		std::vector<Chunk::IndirectDraw> ring = {
			makeDraw(9, 9, 100, {0, 0, 0}), // prefix outside [1, 6)
			makeDraw(2, 0, 1,   {1, 0, 0}), // old 1 -> key 2
			makeDraw(0, 0, 2,   {2, 0, 0}), // old 2 -> key 0
			makeDraw(2, 0, 3,   {3, 0, 0}), // old 3 -> key 2
			makeDraw(1, 0, 4,   {4, 0, 0}), // old 4 -> key 1
			makeDraw(0, 0, 5,   {5, 0, 0}), // old 5 -> key 0
			makeDraw(8, 8, 200, {6, 0, 0}), // suffix outside [1, 6)
		};
		const auto orig = ring;
		std::vector<uint32_t> remap;
		groupRangeByPagePairStable(ring, 1, 6, keyFn, scratch, &remap);
		CHECK(ring[0].cmd.firstIndex == 100 && ring[6].cmd.firstIndex == 200,
		      "H: elements outside [begin, end) untouched");
		for (size_t oldIdx = 1; oldIdx < 6; ++oldIdx)
		{
			const uint32_t newIdx = remap[oldIdx];
			CHECK(newIdx >= 1 && newIdx < 6 &&
			          ring[newIdx].cmd.firstIndex == orig[oldIdx].cmd.firstIndex,
			      "H: remapOut maps every old index to its exact moved draw");
		}
		// Overflow remapOut path (>MaxKeys = 2).
		auto ringOverflow = orig;
		std::vector<uint32_t> remapOverflow;
		groupRangeByPagePairStable<2>(ringOverflow, 1, 6, keyFn, scratch, &remapOverflow);
		for (size_t oldIdx = 1; oldIdx < 6; ++oldIdx)
		{
			const uint32_t newIdx = remapOverflow[oldIdx];
			CHECK(newIdx >= 1 && newIdx < 6 &&
			          ringOverflow[newIdx].cmd.firstIndex == orig[oldIdx].cmd.firstIndex,
			      "H: overflow remapOut maps every old index accurately");
		}

		// I) forEachGroupedRun visits identical runs on batch and fallback paths.
		std::vector<Chunk::IndirectDraw> runsInput = {
			makeDraw(0, 0, 0, {0, 0, 0}),
			makeDraw(0, 0, 1, {0, 0, 0}),
			makeDraw(1, 0, 2, {1, 0, 0}),
			makeDraw(2, 0, 3, {2, 0, 0}),
			makeDraw(2, 0, 4, {2, 0, 0}),
		};
		std::array<PageBatch, 4> smallOk{};
		const GroupedDraws gOk = emitGroupedIndirectDraws(runsInput.data(), runsInput.size(), base,
		                                                  dstBuf.data(), drawData.data(), smallOk);
		std::vector<std::pair<uint32_t, size_t>> seenOk;
		forEachGroupedRun(runsInput.data(), runsInput.size(), gOk, smallOk,
		                  [&](uint64_t, uint32_t first, size_t cnt) { seenOk.emplace_back(first, cnt); });
		std::array<PageBatch, 2> smallFb{};
		const GroupedDraws gFb = emitGroupedIndirectDraws(runsInput.data(), runsInput.size(), base,
		                                                  dstBuf.data(), drawData.data(), smallFb);
		std::vector<std::pair<uint32_t, size_t>> seenFb;
		forEachGroupedRun(runsInput.data(), runsInput.size(), gFb, smallFb,
		                  [&](uint64_t, uint32_t first, size_t cnt) { seenFb.emplace_back(first, cnt); });
		CHECK(!gOk.usedFallback && gFb.usedFallback && seenOk == seenFb && seenOk.size() == 3 &&
		          seenOk[0] == std::make_pair(0u, size_t{2}) &&
		          seenOk[1] == std::make_pair(2u, size_t{1}) &&
		          seenOk[2] == std::make_pair(3u, size_t{2}),
		      "I: forEachGroupedRun matches identically on batch and fallback paths");
	}

	if (testmain::fails != 0)
	{
		std::cerr << testmain::fails << " check(s) failed\n";
		return 1;
	}
	std::cout << "PASS: indirect draw emit - bucket grouping stable, firstInstance/drawData "
	             "coherent, fallback safe\n";
	return 0;
}
