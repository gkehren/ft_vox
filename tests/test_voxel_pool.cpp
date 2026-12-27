// VoxelPool contract (issue #112 review): pointer-stable reusable voxel
// backing with strict ownership. Covers acquire/release/reuse, reserve and
// high-water behavior, concurrency, foreign release and double release
// refusal (Release-safe), and pool growth events.
#include <Chunk/VoxelPool.hpp>
#include <Chunk/ColumnPool.hpp>
#include <Chunk/ChunkLightPool.hpp>
#include <Core/WorkloadTelemetry.hpp>

#include <algorithm>
#include <atomic>
#include <iostream>
#include <set>
#include <thread>
#include <vector>


#include "TestMain.hpp"

int main()
{
	// 1) Single acquire/release and reuse of the same block.
	{
		VoxelPool pool;
		VoxelStorage *first = pool.acquire();
		CHECK(first != nullptr, "acquire returns a block");
		pool.release(first);
		CHECK(pool.capacity() == 1, "one block retained after release");
		CHECK(pool.activeCount() == 0, "no active blocks after release");
		CHECK(pool.freeCount() == 1, "released block is in the free list");
		VoxelStorage *second = pool.acquire();
		CHECK(second == first, "reuse hands back the same block");
		CHECK(pool.capacity() == 1, "reuse does not grow the pool");
		pool.release(second);
	}

	// 2) Reserve pre-allocates and the pool behaves as a high-water cache:
	// capacity never shrinks and steady-state reuse does not grow it.
	{
		VoxelPool pool;
		pool.reserve(10);
		CHECK(pool.capacity() == 10, "reserve pre-allocates capacity");
		CHECK(pool.freeCount() == 10, "reserved blocks are free");
		std::vector<VoxelStorage *> held;
		held.reserve(10);
		for (int i = 0; i < 10; ++i)
			held.push_back(pool.acquire());
		CHECK(pool.freeCount() == 0, "all reserved blocks in use");
		CHECK(pool.capacity() == 10, "acquiring reserved blocks does not grow the pool");
		for (VoxelStorage *s : held)
			pool.release(s);
		CHECK(pool.capacity() == 10 && pool.freeCount() == 10,
			  "high-water capacity retained after release");
		// Reuse order hands back recently released blocks without growth.
		VoxelStorage *again = pool.acquire();
		CHECK(std::find(held.begin(), held.end(), again) != held.end(),
			  "reacquired block comes from the free list");
		pool.release(again);
	}

	// 3) Foreign release must be refused without corrupting either pool.
	// Release-only: in Debug the ownership assert fires (the programming
	// error must be immediately visible), so the graceful-refusal fallback
	// is exercised where it actually runs.
#ifdef NDEBUG
	{
		VoxelPool poolA;
		VoxelPool poolB;
		VoxelStorage *s = poolA.acquire();
		poolB.release(s);
		CHECK(poolA.activeCount() == 1, "foreign release leaves owner active count intact");
		CHECK(poolA.freeCount() == 0, "foreign release does not touch owner free list");
		CHECK(poolB.activeCount() == 0, "foreign release does not adopt the block");
		CHECK(poolB.freeCount() == 0, "foreign release does not pollute borrower free list");
		poolA.release(s);
		CHECK(poolA.freeCount() == 1, "owner release still works after refused foreign release");
	}

	// 4) Double release must be refused without duplicating the free entry.
	// Release-only for the same reason as above.
	{
		VoxelPool pool;
		VoxelStorage *s = pool.acquire();
		pool.release(s);
		pool.release(s);
		CHECK(pool.freeCount() == 1, "double release does not duplicate the free entry");
		CHECK(pool.activeCount() == 0, "double release does not drive active negative");
		VoxelStorage *t = pool.acquire();
		CHECK(t == s, "pool still hands out the block exactly once");
		pool.release(t);
	}
#endif

	// 5) Concurrent acquire/release stays balanced (used from the streaming
	// workers historically; now also from edit paths).
	{
		VoxelPool pool;
		constexpr int kThreads = 4;
		constexpr int kOpsPerThread = 2000;
		std::vector<std::thread> workers;
		for (int t = 0; t < kThreads; ++t)
		{
			workers.emplace_back([&pool]() {
				for (int i = 0; i < kOpsPerThread; ++i)
				{
					VoxelStorage *s = pool.acquire();
					s->voxels[0].type = 1;
					pool.release(s);
				}
			});
		}
		for (auto &w : workers)
			w.join();
		CHECK(pool.activeCount() == 0, "concurrent stress ends with 0 active");
		CHECK(pool.capacity() == pool.freeCount(), "concurrent stress keeps free list consistent");
	}

	// 5b) Snapshots keep a retired block out of circulation (issue #599).
	{
		VoxelPool pool;
		VoxelStorage *s = pool.acquire();
		s->voxels[7].type = 3;
		std::atomic<uint32_t> &pins = pool.pinCount(s);
		VoxelSnapshot first = pool.snapshot(s, pins, 0x5);
		VoxelSnapshot second = pool.snapshot(s, pins, 0x5);
		CHECK(pins.load() == 2, "each snapshot pins the block");
		VoxelSnapshot moved = std::move(first);
		CHECK(!first && moved && moved.data() == s->data() && moved.occupiedSections() == 0x5,
			  "a move transfers the pin");
		CHECK(pins.load() == 2, "a move does not change the pin count");
		pool.release(s);
		CHECK(pool.freeCount() == 0 && pool.activeCount() == 1, "a pinned block is not reusable after release");
		VoxelStorage *other = pool.acquire();
		CHECK(other != s, "the pool never hands out a pinned block");
		moved.reset();
		moved.reset();
		CHECK(pool.freeCount() == 0, "the remaining snapshot still holds the block");
		CHECK(second.data()[7].type == 3, "pinned bytes stay readable after release");
		second = VoxelSnapshot{};
		CHECK(pool.freeCount() == 1 && pool.activeCount() == 1, "the last snapshot recycles a retired block");
		VoxelSnapshot leased = pool.snapshot(other, pool.pinCount(other), 0);
		leased.reset();
		CHECK(pool.freeCount() == 1 && pool.activeCount() == 1, "unpinning a leased block does not free it");
		pool.release(other);
		CHECK(pool.freeCount() == 2 && pool.activeCount() == 0, "all blocks returned");
	}

	// 6) Growth events: growth beyond the free list is observable, reuse is
	// not counted as growth.
	{
		auto &registry = telemetry::registry();
		registry.beginCapture();
		VoxelPool pool;
		VoxelStorage *a = pool.acquire();
		VoxelStorage *b = pool.acquire();
		const auto afterGrowth = registry.snapshot();
		pool.release(a);
		VoxelStorage *reuse = pool.acquire();
		const auto afterReuse = registry.snapshot();
		CHECK(afterGrowth.events[telemetry::VoxelPoolGrow] == 2,
			  "each allocation beyond the free list is one grow event");
		CHECK(afterReuse.events[telemetry::VoxelPoolGrow] == 2,
			  "free-list reuse is not counted as growth");
		// Grow events are capture-interval events: beginCapture() clears
		// them and reuse after the boundary stays at zero.
		registry.beginCapture();
		CHECK(registry.snapshot().events[telemetry::VoxelPoolGrow] == 0,
			  "beginCapture clears grow events");
		pool.release(b);
		VoxelStorage *secondReuse = pool.acquire();
		CHECK(registry.snapshot().events[telemetry::VoxelPoolGrow] == 0,
			  "reuse after the capture boundary is still not growth");
		pool.release(reuse);
		pool.release(secondReuse);
	}

	// 7) Pointer stability: retained blocks keep their address for the pool
	// lifetime (chunks hold raw VoxelStorage pointers).
	{
		VoxelPool pool;
		std::set<VoxelStorage *> seen;
		std::vector<VoxelStorage *> held;
		for (int i = 0; i < 8; ++i)
		{
			VoxelStorage *s = pool.acquire();
			CHECK(seen.insert(s).second, "no duplicate live block handed out");
			held.push_back(s);
		}
		for (VoxelStorage *s : held)
			pool.release(s);
	}

	// 8) High-water O(1) release and ChunkLightPool trim (issue #502).
	{
		constexpr size_t kHighWater = 4096;
		VoxelPool pool;
		pool.reserve(kHighWater);
		std::vector<VoxelStorage *> held;
		held.reserve(kHighWater);
		for (size_t i = 0; i < kHighWater; ++i)
			held.push_back(pool.acquire());
		CHECK(pool.activeCount() == kHighWater, "high-water VoxelPool acquires all blocks");
		for (VoxelStorage *s : held)
			pool.release(s);
		CHECK(pool.activeCount() == 0 && pool.freeCount() == kHighWater,
		      "high-water VoxelPool releases all blocks cleanly");

		ChunkLightPool lightPool;
		constexpr size_t kLightCount = 512;
		std::vector<ChunkLightStorage *> lightHeld;
		lightHeld.reserve(kLightCount);
		for (size_t i = 0; i < kLightCount; ++i)
			lightHeld.push_back(lightPool.acquire());
		for (ChunkLightStorage *s : lightHeld)
			lightPool.release(s);
		CHECK(lightPool.capacity() == kLightCount && lightPool.freeCount() == kLightCount,
		      "ChunkLightPool tracks all free blocks before trim");
		lightPool.trim(64);
		CHECK(lightPool.capacity() == 64 && lightPool.freeCount() == 64 && lightPool.activeCount() == 0,
		      "ChunkLightPool trims down to targetFreeBlocks in O(k)");
	}

	// 9) ColumnPool contract (issue #600): acquire/release/reuse, reserve,
	// pointer stability, and concurrent stress.
	{
		static_assert(sizeof(ColumnStorage) >= 4096, "ColumnStorage carries the decoupled column arrays");
		ColumnPool colPool;
		colPool.reserve(4);
		CHECK(colPool.capacity() == 4 && colPool.activeCount() == 0 && colPool.freeCount() == 4,
			  "600: ColumnPool reserve pre-populates free list");
		ColumnStorage *a = colPool.acquire();
		ColumnStorage *b = colPool.acquire();
		CHECK(a && b && a != b && colPool.activeCount() == 2 && colPool.freeCount() == 2,
			  "600: ColumnPool hands out distinct blocks");
		a->reset();
		a->heightMap[0] = 77;
		colPool.release(a);
		ColumnStorage *reused = colPool.acquire();
		CHECK(reused == a && colPool.capacity() == 4 && colPool.activeCount() == 2,
			  "600: ColumnPool reuses freed blocks without growing");
		colPool.release(reused);
		colPool.release(b);
		CHECK(colPool.activeCount() == 0 && colPool.freeCount() == 4,
			  "600: ColumnPool returns all blocks");

		constexpr int kThreads = 4, kOps = 200;
		std::vector<std::thread> workers;
		for (int t = 0; t < kThreads; ++t)
		{
			workers.emplace_back([&colPool]() {
				for (int i = 0; i < kOps; ++i)
				{
					ColumnStorage *s = colPool.acquire();
					s->heightMap[0] = i;
					colPool.release(s);
				}
			});
		}
		for (auto &w : workers)
			w.join();
		CHECK(colPool.activeCount() == 0 && colPool.freeCount() == colPool.capacity(),
			  "600: ColumnPool concurrent stress keeps free list consistent");
	}

	if (testmain::fails != 0)
	{
		std::cerr << testmain::fails << " check(s) failed\n";
		return 1;
	}
	std::cout << "PASS: voxel pool - acquire/release/reuse, reserve high-water, foreign and "
			  << "double release refusal, concurrency, growth events\n";
	return 0;
}
