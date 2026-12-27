#pragma once

#include <algorithm>
#include <array>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <unordered_map>
#include <vector>

#include <Chunk/VoxelPool.hpp>
#include <utils.hpp>

class Chunk;

// Transient cross-chunk skylight and block-light context (issue #141, review fix).
//
// Block light must not stop at chunk borders: during one chunk's mesh build
// skylight and RGB block light need up to 15 voxels of context beyond
// each border (the maximum 0..15 attenuation radius). One ChunkLightHalo holds
// the RING of neighbor voxel types around the center chunk - the center is
// always read from the Chunk itself. The light field computed over
// center+ring is only sampled inside the center chunk (plus the 1-voxel
// face-sampling shell), so nothing persistent is stored per chunk: mesh
// dispatch only captures a LightHaloSnapshot on the main thread, and the
// worker borrows a pooled halo, fills it and releases it within its job.
//
// Only the 4 side neighbors + 4 diagonals are needed: block light uses a
// 6-neighbour Manhattan BFS, and any path from a diagonal chunk into the
// center crosses the center-relative corner squares which the diagonals
// directly fill. Chunks two steps away or more can never contribute (their
// nearest cell is already 16+ steps out, i.e. attenuated to zero).
struct ChunkLightHalo
{
	static constexpr int kRadius = 15;
	static constexpr int kExtent = CHUNK_SIZE + 2 * kRadius; // 46
	static constexpr size_t kVolume =
		static_cast<size_t>(kExtent) * static_cast<size_t>(kExtent) * CHUNK_HEIGHT;

	// IMPORTANT: unwritten cells must read as AIR; the zero value of uint8_t
	// is BEDROCK (TextureType 0, opaque). Contract (review M14): the ring is
	// ALWAYS fully overwritten by fillLightHalo (every ring cell
	// written exactly once — neighbor bytes or AIR), so resetToAir() only
	// clears the CENTER columns, which the fill never writes and the consumer
	// reads from the Chunk. Clearing the full 529 KiB array was redundant
	// main-thread dispatch cost.
	std::array<uint8_t, kVolume> voxels;

	// Emissive sources found in the ring while filling, so the worker's
	// seeding pass does not rescan ~476K ring cells.
	struct Emissive
	{
		uint32_t hidx;
		uint16_t emRGB4;
	};
	std::vector<Emissive> emissives;

	void resetToAir()
	{
		// Center columns only (review M14): 16x16x256 = 64 KiB instead of the
		// full 46x46x256 = 529 KiB. The ring needs no reset — the fill writes
		// every ring cell exactly once. voxelAt() also answers AIR for center
		// cells without reading the array; this keeps direct hidx consumers
		// safe too.
		for (int z = 0; z < CHUNK_SIZE; ++z)
		{
			for (int y = 0; y < CHUNK_HEIGHT; ++y)
			{
				const size_t base = hidx(0, y, z);
				std::fill_n(voxels.begin() + base, CHUNK_SIZE, static_cast<uint8_t>(AIR));
			}
		}
		emissives.clear();
	}

	// Light-field index for center-relative coordinates:
	//   hidx = hx + kExtent * (y + CHUNK_HEIGHT * hz)
	// with hx = x + kRadius, hz = z + kRadius. The same indexing is used by
	// the thread-local block-light planes (Chunk.cpp) so face sampling can
	// read the 1-voxel shell outside the chunk without a special case.
	static size_t hidx(int x, int y, int z)
	{
		return static_cast<size_t>(x + kRadius) +
			   static_cast<size_t>(kExtent) *
				   (static_cast<size_t>(y) +
					static_cast<size_t>(CHUNK_HEIGHT) *
						static_cast<size_t>(z + kRadius));
	}

	// Ring voxel at center-relative coordinates. AIR outside the ring and
	// for center cells (never stored here).
	uint8_t voxelAt(int x, int y, int z) const
	{
		if (y < 0 || y >= static_cast<int>(CHUNK_HEIGHT))
			return static_cast<uint8_t>(AIR);
		if (x < -kRadius || x >= CHUNK_SIZE + kRadius ||
			z < -kRadius || z >= CHUNK_SIZE + kRadius)
			return static_cast<uint8_t>(AIR);
		if (x >= 0 && x < static_cast<int>(CHUNK_SIZE) &&
			z >= 0 && z < static_cast<int>(CHUNK_SIZE))
			return static_cast<uint8_t>(AIR); // center: read from the Chunk
		return voxels[hidx(x, y, z)];
	}
};

// Immutable capture of the 8 horizontal neighbors a halo is filled from
// (issue #599): west, east, south, north, then the southWest, southEast,
// northWest and northEast diagonals. Taking it only pins the neighbors'
// pooled voxel blocks, so mesh dispatch stays O(1) per neighbor and the
// strided copy runs on the worker. Later edits, unloads and recycling do not
// alter it (see VoxelSnapshot).
struct LightHaloSnapshot
{
	std::array<VoxelSnapshot, 8> neighbors;
};

// Fill the ring from a capture. Any thread. Empty entries contribute AIR.
void fillLightHalo(ChunkLightHalo &halo, const LightHaloSnapshot &snapshot);

// Synchronous capture + fill around `center`, for callers that own every
// chunk involved (tests, tools). Missing or unreadable (UNLOADED - their
// generation worker is still filling the backing) neighbors contribute AIR -
// their chunks dirty this one through the arrival/edit light rules when
// their content lands. A neighbor in transit for a MESH job is read
// normally: its voxels are immutable while the mesh worker owns it (edits
// are deferred), and treating it as AIR would blank halos whenever one batch
// dispatches two adjacent chunks (issue #141 review round 3).
void fillLightHaloFromNeighbors(ChunkLightHalo &halo, const Chunk *center,
								const Chunk *west, const Chunk *east,
								const Chunk *south, const Chunk *north,
								const Chunk *southWest, const Chunk *southEast,
								const Chunk *northWest, const Chunk *northEast);

// Pool of pointer-stable ChunkLightHalo blocks, borrowed by a worker for one
// job. Blocks in use are therefore bounded by the worker count, and at most
// `maxRetained` idle blocks (~544 KiB each) are kept: a release beyond the
// cap returns the memory (issue #599). Thread-safe; allocation and
// deallocation happen outside the mutex. Invalid releases are fatal asserts
// in Debug and refused without corrupting the pool in Release.
class LightHaloPool
{
public:
	explicit LightHaloPool(size_t maxRetained) : m_maxRetained(maxRetained) {}

	ChunkLightHalo *acquire()
	{
		{
			std::lock_guard<std::mutex> lock(m_mutex);
			if (!m_freeList.empty())
			{
				ChunkLightHalo *halo = m_freeList.back();
				m_freeList.pop_back();
				m_owned.at(halo).isFree = false;
				return halo;
			}
		}
		// Allocate indeterminate storage outside the mutex; borrowers must
		// fill the ring (fully overwritten) before exposing coordinates —
		// zero would be BEDROCK, not AIR.
		auto block = std::make_unique_for_overwrite<ChunkLightHalo>();
		ChunkLightHalo *ptr = block.get();
		std::lock_guard<std::mutex> lock(m_mutex);
		// Releases run in noexcept job cleanup: never allocate there.
		m_freeList.reserve(m_maxRetained);
		m_owned.emplace(ptr, Entry{std::move(block), false});
		return ptr;
	}

	void release(ChunkLightHalo *halo)
	{
		assert(halo != nullptr && "Cannot release null ChunkLightHalo");
		if (!halo)
			return;
		std::unique_ptr<ChunkLightHalo> excess; // freed after the lock
		std::lock_guard<std::mutex> lock(m_mutex);
		auto it = m_owned.find(halo);
		const bool owned = (it != m_owned.end());
		assert(owned && "ChunkLightHalo returned to wrong pool");
		if (!owned)
			return;
		const bool alreadyFree = it->second.isFree;
		assert(!alreadyFree && "Double release of ChunkLightHalo detected");
		if (alreadyFree)
			return;
		if (m_freeList.size() >= m_maxRetained)
		{
			excess = std::move(it->second.owner);
			m_owned.erase(it);
			return;
		}
		it->second.isFree = true;
		m_freeList.push_back(halo);
	}

	/// Blocks currently borrowed.
	size_t activeCount() const
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		return m_owned.size() - m_freeList.size();
	}
	/// Blocks currently allocated, borrowed or idle.
	size_t capacity() const
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		return m_owned.size();
	}

private:
	struct Entry
	{
		std::unique_ptr<ChunkLightHalo> owner;
		bool isFree{false};
	};

	const size_t m_maxRetained;
	mutable std::mutex m_mutex;
	std::vector<ChunkLightHalo *> m_freeList;
	// O(1) ownership and free-state tracking (issue #502).
	std::unordered_map<const ChunkLightHalo *, Entry> m_owned;
};
