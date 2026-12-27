// Chunk load order (issue #608): drives a real VoxelWorld through randomized
// movement, turns, teleports and view-distance changes, and compares every
// dispatched coordinate with the algorithm the heap replaced (hash-tracked
// membership, consumed prefix, full sort on every reconciliation).
#include <World/VoxelWorld.hpp>

#include <algorithm>
#include <cmath>
#include <iostream>
#include <random>
#include <unordered_set>
#include <vector>

#include "TestMain.hpp"

namespace
{
using CoordSet = std::unordered_set<glm::ivec3, IVec3Hash>;

/// The previous VoxelWorld load queue. Its sort compared distances only, which
/// left the order of ties to the standard library; here ties use (z, x).
struct SortedQueueOracle
{
	ChunkDesiredFootprint footprint;
	std::vector<LoadCandidate> queue;
	size_t head{0};
	CoordSet enqueued;

	void reconcile(bool rebuild, const glm::vec3 &center, const glm::vec2 &forward,
				   const WorldStreamSettings &settings, const CoordSet &loaded)
	{
		const glm::ivec3 chunk(static_cast<int>(std::floor(center.x / CHUNK_SIZE)), 0,
							   static_cast<int>(std::floor(center.z / CHUNK_SIZE)));
		if (rebuild)
		{
			footprint = {};
			queue.clear();
			head = 0;
			enqueued.clear();
		}
		auto next = computeDesiredFootprintFull(chunk, center, forward, settings.streamFrontBias,
												settings.maxRenderDistance);
		const FootprintDiff diff = computeFootprintDiff(footprint, next);
		footprint = std::move(next);

		for (const glm::ivec3 &pos : diff.exiting)
			enqueued.erase(pos);
		for (const glm::ivec3 &pos : diff.entering)
			if (!loaded.contains(pos) && enqueued.insert(pos).second)
				queue.push_back({pos, 0.f});
		queue.erase(queue.begin(), queue.begin() + static_cast<std::ptrdiff_t>(head));
		head = 0;
		std::erase_if(queue, [this](const LoadCandidate &c) { return !enqueued.contains(c.pos); });
		for (LoadCandidate &c : queue)
			c.distSq = biasedLoadDistSq(center,
										glm::vec3(c.pos.x * CHUNK_SIZE + CHUNK_SIZE * 0.5f, 0.f,
												  c.pos.z * CHUNK_SIZE + CHUNK_SIZE * 0.5f),
										forward, settings.streamFrontBias);
		std::sort(queue.begin(), queue.end(), [](const LoadCandidate &a, const LoadCandidate &b) {
			if (a.distSq != b.distSq)
				return a.distSq < b.distSq;
			return a.pos.z != b.pos.z ? a.pos.z < b.pos.z : a.pos.x < b.pos.x;
		});
	}

	size_t pending() const { return queue.size() - head; }

	glm::ivec3 pop()
	{
		const glm::ivec3 pos = queue[head++].pos;
		enqueued.erase(pos);
		return pos;
	}
};

void runRandomWalk(uint32_t seed, bool symmetric)
{
	std::mt19937 rng(seed);
	const auto pick = [&rng](int lo, int hi) {
		return lo + static_cast<int>(rng() % static_cast<uint32_t>(hi - lo + 1));
	};
	// Symmetric walks stay on the 4-block grid without bias: many exact ties.
	const auto coord = [&](int range) {
		return symmetric ? static_cast<float>(pick(-range / 4, range / 4) * 4)
						 : static_cast<float>(pick(-range * 16, range * 16)) / 16.f + 0.03f;
	};

	VoxelWorld world(nullptr, nullptr);
	WorldStreamSettings settings;
	settings.maxRenderDistance = 192;
	settings.streamFrontBias = symmetric ? 0.f : 0.3f;
	glm::vec3 center(8.f, 80.f, 8.f);
	float yaw = 0.f;

	SortedQueueOracle oracle;
	CoordSet loaded;
	int kinds[4] = {};
	size_t dispatched = 0, interrupted = 0;
	bool sameOrder = true, sameCount = true, samePending = true, noDuplicate = true, noStale = true;

	const auto drainEvents = [&] {
		std::vector<glm::ivec3> loads;
		for (const WorldEvent &e : world.takeEvents())
		{
			if (e.kind == WorldEventKind::Unloaded)
				loaded.erase(e.coord);
			else if (e.kind == WorldEventKind::Loaded)
			{
				noDuplicate &= loaded.insert(e.coord).second;
				loads.push_back(e.coord);
			}
		}
		return loads;
	};

	for (int step = 0; step < 1500; ++step)
	{
		const int action = pick(0, 99);
		if (action < 70)
			center += glm::vec3(coord(12), 0.f, coord(12));
		else if (action < 85)
			yaw += static_cast<float>(pick(-180, 180)) * 0.0174533f;
		else if (action < 88)
			center += glm::vec3(coord(600), 0.f, coord(600));
		else if (action < 91)
			settings.maxRenderDistance = pick(2, 24) * 16;
		else if (action < 93 && !symmetric)
			settings.streamFrontBias = static_cast<float>(pick(0, 60)) / 100.f;
		// Remaining draws are stationary frames.

		const glm::vec2 forward(std::cos(yaw), std::sin(yaw));
		const StreamingUpdateKind kind = world.updateStreaming(center, forward, settings);
		++kinds[static_cast<int>(kind)];
		drainEvents();
		if (kind != StreamingUpdateKind::None)
		{
			interrupted += oracle.pending() > 0;
			oracle.reconcile(kind == StreamingUpdateKind::FullRebuild, center, forward, settings, loaded);
		}
		samePending &= world.pendingLoadCount() == oracle.pending();

		const size_t expected = std::min({static_cast<size_t>(pick(0, 48)), world.recordFreeCount(),
										  oracle.pending()});
		world.processChunkLoading(static_cast<int>(expected));
		const std::vector<glm::ivec3> loads = drainEvents();
		sameCount &= loads.size() == expected;
		for (const glm::ivec3 &pos : loads)
		{
			sameOrder &= oracle.pending() > 0 && oracle.pop() == pos;
			noStale &= oracle.footprint.contains(pos.x, pos.z);
		}
		dispatched += loads.size();
	}

	CHECK(sameOrder, "dispatch order equals the full-sort oracle, ties included");
	CHECK(sameCount, "every requested load is dispatched");
	CHECK(samePending, "pending count equals the oracle: nothing lost, no stale entry retained");
	CHECK(noDuplicate, "no loaded coordinate is dispatched again");
	CHECK(noStale, "only coordinates of the current footprint are dispatched");
	CHECK(dispatched > 5000 && interrupted > 200, "the walk reconciles a partly consumed queue");
	CHECK(kinds[static_cast<int>(StreamingUpdateKind::Incremental)] > 100 &&
			  kinds[static_cast<int>(StreamingUpdateKind::FullRebuild)] > 20 &&
			  (symmetric || kinds[static_cast<int>(StreamingUpdateKind::HeadingRebuild)] > 20),
		  "the walk covers every reconciliation path");

	// Drain at rest: the whole footprint ends up resident.
	for (int i = 0; i < 1000 && oracle.pending() > 0; ++i)
	{
		world.updateStreaming(center, {std::cos(yaw), std::sin(yaw)}, settings); // grows the record pool
		world.processChunkLoading(64);
		for (const glm::ivec3 &pos : drainEvents())
			sameOrder &= oracle.pending() > 0 && oracle.pop() == pos;
	}
	CHECK(sameOrder, "drain order equals the oracle");
	CHECK(world.pendingLoadCount() == 0 && oracle.pending() == 0, "queue drains completely");
	for (const glm::ivec3 &pos : footprintToCoordList(oracle.footprint))
		CHECK(loaded.contains(pos), "no desired chunk was lost");
}
}

int main()
{
	for (uint32_t seed = 1; seed <= 4; ++seed)
	{
		runRandomWalk(seed, false);
		runRandomWalk(seed, true);
	}
	std::cout << testmain::checks << " checks, " << testmain::fails << " failed\n";
	return testmain::exitCode();
}
