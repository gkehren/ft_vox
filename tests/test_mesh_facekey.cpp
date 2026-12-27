// Greedy mesher face-key contract (issue #106): the greedy merge phase must
// keep the exact merge/non-merge semantics of the rule-based mesher while
// classifying every slice face once. These deterministic scenes pin the
// contract (block identity, transparency pairs, water, biome tint, chunk
// borders, AO) and force the key path to stay byte-identical to a
// full-range build. CLI dev tools (not run by ctest):
//   test_mesh_facekey --hash-corpus [chunks] [stride]   per-chunk mesh hashes
//   test_mesh_facekey --bench-corpus [chunks] [stride] [repeats]  halo timings + geometry
#include <Chunk/Chunk.hpp>
#include <Chunk/ChunkLightHalo.hpp>
#include <Chunk/ChunkMeshResult.hpp>
#include <Chunk/ChunkMeshScratch.hpp>
#include <Chunk/TerrainGenerator.hpp>
#include <Renderer/Lighting.hpp>
#include <Renderer/MinecraftTextures.hpp>
#include <Renderer/TextureManager.hpp>
#include <Core/WorkloadTelemetry.hpp>

#include <algorithm>
#include <functional>
#include <array>
#include <set>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <map>
#include <iterator>
#include <limits>
#include <memory>
#include <string>
#include <thread>
#include <vector>


#include "TestMain.hpp"

static_assert(sizeof(Vertex) == 16, "Vertex must be padding-free for byte hashing");

// Friend probe declared in Chunk.hpp: private state and ranged build entry
// points for the equivalence checks.
struct ChunkStateProbe
{
	static std::array<uint32_t, CHUNK_SIZE * CHUNK_SIZE> &grassMut(Chunk &c)
	{
		return c.mutableWorldChunk()->ensureColumnStorage()->biomeGrassColors;
	}
	static std::array<uint32_t, CHUNK_SIZE * CHUNK_SIZE> &foliageMut(Chunk &c)
	{
		return c.mutableWorldChunk()->ensureColumnStorage()->biomeFoliageColors;
	}
	static const std::array<BiomeType, CHUNK_SIZE * CHUNK_SIZE> &biomes(const Chunk &c)
	{
		static const std::array<BiomeType, CHUNK_SIZE * CHUNK_SIZE> s_empty{};
		return c.worldChunk() ? c.worldChunk()->biomeTypes() : s_empty;
	}
	static void buildMeshRanged(Chunk &c, MeshBuildResult &out, uint64_t generation,
								uint64_t revision, int minY, int maxY)
	{
		c.buildMeshRanged(out, generation, revision, minY, maxY);
	}
	static void buildLODMeshRanged(Chunk &c, MeshBuildResult &out, int scanTopY)
	{
		c.buildLODMeshRanged(out, scanTopY);
	}
	static MeshBuildResult *pendingResult(const Chunk &c) { return c.m_pendingResult; }
};

// ---------------------------------------------------------------------------
// Quad decoding: greedy quads never share vertices (4 verts + 6 indices each,
// pushed sequentially), so quad i is vertices[4i..4i+3].
// ---------------------------------------------------------------------------

struct QuadView
{
	glm::ivec3 mn{0}; // local min corner (relative to chunk origin)
	glm::ivec3 mx{0}; // local max corner
	uint32_t normalIdx{0};
	uint32_t texture{0};
	bool biomeColor{false};
	uint32_t packedColor{0};
	int section{0};       // payload section this quad lives in
	uint32_t firstVertex{0}; // quad's first vertex index within that section
};

static uint32_t vNormal(const Vertex &v) { return v.packedData & 0x7; }
static uint32_t vTexture(const Vertex &v) { return (v.packedData >> 3) & 0xFF; }
static bool vBiome(const Vertex &v) { return (v.packedData >> 11) & 1; }
static uint32_t vAo(const Vertex &v) { return (v.packedData >> 12) & 0x3; }

static glm::ivec3 localPos(const Vertex &v, const Chunk &/*chunk*/)
{
	const glm::vec3 d = v.decodePosition();
	return {static_cast<int>(std::lround(d.x)), static_cast<int>(std::lround(d.y)),
			static_cast<int>(std::lround(d.z))};
}

static std::vector<QuadView> decodeQuads(const std::vector<Vertex> &verts,
										 const std::vector<uint32_t> &indices,
										 const Chunk &chunk, int section)
{
	std::vector<QuadView> quads;
	if (verts.size() % 4 != 0 || indices.size() != verts.size() / 4 * 6)
		return quads; // malformed: caller's count checks will fire
	quads.reserve(verts.size() / 4);
	for (size_t q = 0; q < verts.size() / 4; ++q)
	{
		QuadView quad;
		quad.section = section;
		quad.firstVertex = static_cast<uint32_t>(q * 4);
		quad.mn = glm::ivec3(std::numeric_limits<int>::max());
		quad.mx = glm::ivec3(std::numeric_limits<int>::lowest());
		for (int i = 0; i < 4; ++i)
		{
			const Vertex &v = verts[q * 4 + static_cast<size_t>(i)];
			const glm::ivec3 p = localPos(v, chunk);
			quad.mn = glm::min(quad.mn, p);
			quad.mx = glm::max(quad.mx, p);
		}
		const Vertex &v0 = verts[q * 4];
		quad.normalIdx = vNormal(v0);
		quad.texture = vTexture(v0);
		quad.biomeColor = vBiome(v0);
		quad.packedColor = v0.packedBiomeColor;
		quads.push_back(quad);
	}
	return quads;
}

static const Vertex &sectionVertex(const MeshBuildResult &r, const QuadView &quad, int i)
{
	return r.sections[static_cast<size_t>(quad.section)]
		.opaqueVertices[static_cast<size_t>(quad.firstVertex) + static_cast<size_t>(i)];
}

static size_t totalOpaqueIndices(const MeshBuildResult &r)
{
	size_t n = 0;
	for (const SectionMeshPayload &s : r.sections)
		n += s.opaqueIndices.size();
	return n;
}
static size_t totalOpaqueVertices(const MeshBuildResult &r)
{
	size_t n = 0;
	for (const SectionMeshPayload &s : r.sections)
		n += s.opaqueVertices.size();
	return n;
}
static size_t totalWaterIndices(const MeshBuildResult &r)
{
	size_t n = 0;
	for (const SectionMeshPayload &s : r.sections)
		n += s.waterIndices.size();
	return n;
}
static size_t totalWaterVertices(const MeshBuildResult &r)
{
	size_t n = 0;
	for (const SectionMeshPayload &s : r.sections)
		n += s.waterVertices.size();
	return n;
}

static size_t countQuads(const std::vector<QuadView> &quads, uint32_t normalIdx,
						 uint32_t texture)
{
	size_t n = 0;
	for (const QuadView &q : quads)
		if (q.normalIdx == normalIdx && q.texture == texture)
			++n;
	return n;
}

static const QuadView *findQuad(const std::vector<QuadView> &quads, uint32_t normalIdx,
								uint32_t texture, glm::ivec3 at)
{
	for (const QuadView &q : quads)
		if (q.normalIdx == normalIdx && q.texture == texture && q.mn == at)
			return &q;
	return nullptr;
}

// ---------------------------------------------------------------------------
// Scene plumbing
// ---------------------------------------------------------------------------

struct BuiltMesh
{
	MeshResultPool *pool{nullptr};
	MeshBuildResult *result{nullptr};

	std::vector<QuadView> opaque;
	std::vector<QuadView> water;

	// Quads compose seamlessly across sections: positions are chunk-space
	// and each section's payload holds whole quads (4 verts + 6 indices).
	void decode(const Chunk &chunk)
	{
		opaque.clear();
		water.clear();
		for (int s = 0; s < kChunkSectionCount; ++s)
		{
			const SectionMeshPayload &p = result->sections[static_cast<size_t>(s)];
			std::vector<QuadView> q = decodeQuads(p.opaqueVertices, p.opaqueIndices, chunk, s);
			opaque.insert(opaque.end(), q.begin(), q.end());
			q = decodeQuads(p.waterVertices, p.waterIndices, chunk, s);
			water.insert(water.end(), q.begin(), q.end());
		}
	}
	void release()
	{
		if (pool && result)
			pool->release(result);
		pool = nullptr;
		result = nullptr;
	}
};

// Direct worker-path build into a pooled block (no publish): the caller owns
// the block and releases it via BuiltMesh::release().
static BuiltMesh buildWithMetadataBounds(Chunk &chunk, MeshResultPool &pool)
{
	BuiltMesh m;
	m.pool = &pool;
	m.result = pool.acquire();
	chunk.buildMesh(*m.result, chunk.meshGeneration(), chunk.meshRevision());
	pool.finishBuild(m.result);
	m.decode(chunk);
	return m;
}

static BuiltMesh buildForcedFullRange(Chunk &chunk, MeshResultPool &pool)
{
	BuiltMesh m;
	m.pool = &pool;
	m.result = pool.acquire();
	m.result->beginBuild(&chunk, chunk.meshGeneration(), chunk.meshRevision());
	m.result->isLOD = false;
	ChunkStateProbe::buildMeshRanged(chunk, *m.result, chunk.meshGeneration(),
									 chunk.meshRevision(), 0, CHUNK_HEIGHT - 1);
	pool.finishBuild(m.result);
	m.decode(chunk);
	return m;
}

static BuiltMesh buildLodWithMetadata(Chunk &chunk, MeshResultPool &pool)
{
	BuiltMesh m;
	m.pool = &pool;
	m.result = pool.acquire();
	chunk.buildLODMesh(*m.result, chunk.meshGeneration(), chunk.meshRevision());
	pool.finishBuild(m.result);
	m.decode(chunk);
	return m;
}

static void expectIdentical(const BuiltMesh &a, const BuiltMesh &b, const char *what)
{
	CHECK(a.result->sections == b.result->sections &&
			  a.result->opaqueVertices == b.result->opaqueVertices &&
			  a.result->waterVertices == b.result->waterVertices,
			  what);
}

// Synthetic chunk: storage is created lazily by setVoxel (air-filled), so
// scenes are fully deterministic without invoking the terrain generator.
struct Scene
{
	MeshResultPool pool;
	Chunk chunk;

	explicit Scene(const glm::vec3 &origin = glm::vec3(0.0f)) : chunk(origin, ChunkState::UNLOADED, nullptr, nullptr, &pool) {}
};

static void fillSlab(Chunk &chunk, int x0, int z0, int w, int d, int y, TextureType type)
{
	for (int x = x0; x < x0 + w; ++x)
		for (int z = z0; z < z0 + d; ++z)
			chunk.setVoxel(x, y, z, type);
}

// Sky light varies around a floating fixture and splits its quads (issue
// #567). A roof in section 2 keeps everything below it at level 0, for the
// tests that check block identity and not light.
static void sealFromSky(Chunk &chunk)
{
	fillSlab(chunk, -1, -1, CHUNK_SIZE + 2, CHUNK_SIZE + 2, 40, BEDROCK);
}

// ---------------------------------------------------------------------------

static void testUniformSlabMerges()
{
	// A 4x4x1 slab in open air must merge into exactly 6 quads (top, bottom,
	// and four 4x1 sides); every AO corner is unoccluded.
	Scene s;
	fillSlab(s.chunk, 0, 0, 4, 4, 8, STONE);
	sealFromSky(s.chunk);

	BuiltMesh m = buildWithMetadataBounds(s.chunk, s.pool);
	CHECK(m.result->sections[0].opaqueVertices.size() == 24, "slab: 6 quads x 4 vertices");
	CHECK(m.result->sections[0].opaqueIndices.size() == 36, "slab: 6 quads x 6 indices");
	CHECK(totalWaterVertices(*m.result) == 0 && totalWaterIndices(*m.result) == 0,
		  "slab: no water geometry");

	const QuadView *top = findQuad(m.opaque, 2, STONE, glm::ivec3(0, 9, 0));
	CHECK(top != nullptr, "slab: one +Y top quad exists");
	if (top)
	{
		CHECK(top->mx == glm::ivec3(4, 9, 4), "slab: top quad merged to 4x4");
		for (int i = 0; i < 4; ++i)
			CHECK(vAo(sectionVertex(*m.result, *top, i)) == 3,
				  "slab: all-air neighborhood is fully unoccluded");
	}
	CHECK(findQuad(m.opaque, 3, STONE, glm::ivec3(0, 8, 0)) != nullptr &&
			  findQuad(m.opaque, 3, STONE, glm::ivec3(0, 8, 0))->mx == glm::ivec3(4, 8, 4),
		  "slab: one 4x4 -Y bottom quad");
	CHECK(countQuads(m.opaque, 0, STONE) == 1 && countQuads(m.opaque, 1, STONE) == 1,
		  "slab: each X side is a single merged quad");
	CHECK(countQuads(m.opaque, 4, STONE) == 1 && countQuads(m.opaque, 5, STONE) == 1,
		  "slab: each Z side is a single merged quad");

	m.release();
}

static void testBlockTypeBoundary()
{
	// Two half-slabs of different opaque types: no quad may cross the type
	// boundary, on any face orientation.
	Scene s;
	fillSlab(s.chunk, 0, 0, 2, 4, 8, STONE);
	fillSlab(s.chunk, 2, 0, 2, 4, 8, BRICKS);
	sealFromSky(s.chunk);

	BuiltMesh m = buildWithMetadataBounds(s.chunk, s.pool);
	const QuadView *topStone = findQuad(m.opaque, 2, STONE, glm::ivec3(0, 9, 0));
	const QuadView *topBricks = findQuad(m.opaque, 2, BRICKS, glm::ivec3(2, 9, 0));
	CHECK(topStone != nullptr && topStone->mx == glm::ivec3(2, 9, 4),
		  "type split: stone top quad stays 2x4");
	CHECK(topBricks != nullptr && topBricks->mx == glm::ivec3(4, 9, 4),
		  "type split: bricks top quad stays 2x4");
	CHECK(countQuads(m.opaque, 2, STONE) == 1 && countQuads(m.opaque, 2, BRICKS) == 1,
		  "type split: exactly two top quads");
	// The ±Z sides each split per type; ±X sides stay whole.
	CHECK(countQuads(m.opaque, 4, STONE) == 1 && countQuads(m.opaque, 4, BRICKS) == 1,
		  "type split: -Z side splits per type");
	CHECK(countQuads(m.opaque, 5, STONE) == 1 && countQuads(m.opaque, 5, BRICKS) == 1,
		  "type split: +Z side splits per type");
	CHECK(countQuads(m.opaque, 0, BRICKS) == 1 && countQuads(m.opaque, 1, STONE) == 1,
		  "type split: outer X sides stay whole");
	for (const QuadView &q : m.opaque)
		CHECK(!q.biomeColor && q.packedColor == 0,
			  "type split: plain blocks carry no biome tint");
	m.release();
}

static void testTransparencyPairs()
{
	{
		// Opaque | transparent: exactly one face between the pair and it
		// belongs to the opaque block. Same opaque pair: no face. Same
		// transparent pair: no face either.
		Scene s;
		s.chunk.setVoxel(3, 8, 0, STONE);
		s.chunk.setVoxel(4, 8, 0, GLASS);
		BuiltMesh m = buildWithMetadataBounds(s.chunk, s.pool);
		CHECK(findQuad(m.opaque, 0, STONE, glm::ivec3(4, 8, 0)) != nullptr,
			  "opaque|glass: stone +X face exists against glass");
		CHECK(findQuad(m.opaque, 1, GLASS, glm::ivec3(4, 8, 0)) == nullptr,
			  "opaque|glass: glass owns no -X face against stone");
		m.release();
	}
	{
		Scene s;
		s.chunk.setVoxel(3, 8, 0, STONE);
		s.chunk.setVoxel(4, 8, 0, STONE);
		BuiltMesh m = buildWithMetadataBounds(s.chunk, s.pool);
		CHECK(findQuad(m.opaque, 0, STONE, glm::ivec3(4, 8, 0)) == nullptr,
			  "stone|stone: no internal face");
		m.release();
	}
	{
		Scene s;
		s.chunk.setVoxel(3, 8, 0, GLASS);
		s.chunk.setVoxel(4, 8, 0, GLASS);
		BuiltMesh m = buildWithMetadataBounds(s.chunk, s.pool);
		CHECK(findQuad(m.opaque, 0, GLASS, glm::ivec3(4, 8, 0)) == nullptr &&
				  findQuad(m.opaque, 1, GLASS, glm::ivec3(4, 8, 0)) == nullptr,
			  "glass|glass: no internal face between same transparent type");
		// Air-facing quads of the same transparent type still merge.
		const QuadView *top = findQuad(m.opaque, 2, GLASS, glm::ivec3(3, 9, 0));
		CHECK(top != nullptr && top->mx == glm::ivec3(5, 9, 1),
			  "glass|glass: top faces merge into one 2x1 quad");
		m.release();
	}
	{
		// Transparent | opaque: the opaque side owns the shared face.
		Scene s;
		s.chunk.setVoxel(3, 8, 0, GLASS);
		s.chunk.setVoxel(4, 8, 0, STONE);
		BuiltMesh m = buildWithMetadataBounds(s.chunk, s.pool);
		CHECK(findQuad(m.opaque, 1, STONE, glm::ivec3(4, 8, 0)) != nullptr,
			  "glass|stone: stone -X face exists against glass");
		CHECK(findQuad(m.opaque, 0, GLASS, glm::ivec3(4, 8, 0)) == nullptr,
			  "glass|stone: glass owns no +X face against stone");
		m.release();
	}
	{
		// GLASS x=7 | WATER x=8 (in-section): GLASS (+X, -q side) owns the
		// interface face per legacy priority; WATER (-X) must emit nothing.
		Scene s;
		s.chunk.setVoxel(7, 8, 0, GLASS);
		s.chunk.setVoxel(8, 8, 0, WATER);
		BuiltMesh m = buildWithMetadataBounds(s.chunk, s.pool);
		CHECK(findQuad(m.opaque, 0, GLASS, glm::ivec3(8, 8, 0)) != nullptr,
			  "in-section glass|water: glass +X face exists at interface");
		CHECK(findQuad(m.water, 1, WATER, glm::ivec3(8, 8, 0)) == nullptr,
			  "in-section glass|water: water -X face is culled");
		m.release();
	}
	{
		// WATER x=7 | GLASS x=8 (in-section): WATER (+X, -q side) owns the
		// interface face per legacy priority; GLASS (-X) must emit nothing.
		Scene s;
		s.chunk.setVoxel(7, 8, 0, WATER);
		s.chunk.setVoxel(8, 8, 0, GLASS);
		BuiltMesh m = buildWithMetadataBounds(s.chunk, s.pool);
		CHECK(findQuad(m.water, 0, WATER, glm::ivec3(8, 8, 0)) != nullptr,
			  "in-section water|glass: water +X face exists at interface");
		CHECK(findQuad(m.opaque, 1, GLASS, glm::ivec3(8, 8, 0)) == nullptr,
			  "in-section water|glass: glass -X face is culled");
		m.release();
	}
}

static void testWater()
{
	{
		// Floating 4x4x2 water box in air: every quad is water; top/bottom
		// merge to 4x4, sides to 4x2; tint is the constant water color.
		Scene s;
		for (int y = 8; y < 10; ++y)
			fillSlab(s.chunk, 0, 0, 4, 4, y, WATER);

		BuiltMesh m = buildWithMetadataBounds(s.chunk, s.pool);
		CHECK(totalOpaqueVertices(*m.result) == 0 && totalOpaqueIndices(*m.result) == 0,
			  "water box: no opaque geometry");
		CHECK(totalWaterVertices(*m.result) == 24 && totalWaterIndices(*m.result) == 36,
			  "water box: 6 quads (top, bottom, four 4x2 sides)");
		const QuadView *top = findQuad(m.water, 2, WATER, glm::ivec3(0, 10, 0));
		CHECK(top != nullptr && top->mx == glm::ivec3(4, 10, 4),
			  "water box: top face merged 4x4");
		for (const SectionMeshPayload &p : m.result->sections)
			for (const Vertex &v : p.waterVertices)
			{
				CHECK(vBiome(v) && v.packedBiomeColor == 0xFFE6804Du,
					  "water box: constant water tint on every vertex");
			}
		m.release();
	}
	{
		// Water over stone: the stone top face stays visible through the
		// water (opaque buffer), and the water emits no face against stone.
		Scene s;
		fillSlab(s.chunk, 0, 0, 4, 4, 7, STONE);
		fillSlab(s.chunk, 0, 0, 4, 4, 8, WATER);
		sealFromSky(s.chunk);

		BuiltMesh m = buildWithMetadataBounds(s.chunk, s.pool);
		const QuadView *stoneTop = findQuad(m.opaque, 2, STONE, glm::ivec3(0, 8, 0));
		CHECK(stoneTop != nullptr && stoneTop->mx == glm::ivec3(4, 8, 4),
			  "water|stone: stone +Y face exists under water");
		CHECK(m.result->sections[0].opaqueVertices.size() == 24,
			  "water|stone: slab keeps all six faces (stone visible through water)");
		CHECK(findQuad(m.water, 3, WATER, glm::ivec3(0, 8, 0)) == nullptr,
			  "water|stone: water emits no -Y face against stone");
		const QuadView *waterTop = findQuad(m.water, 2, WATER, glm::ivec3(0, 9, 0));
		CHECK(waterTop != nullptr && waterTop->mx == glm::ivec3(4, 9, 4),
			  "water|stone: water top face still merged 4x4");
		CHECK(m.water.size() == 5, "water|stone: water keeps top + four sides only");
		m.release();
	}
}

static void testBiomeTintBoundary()
{
	{
		// A 4x1 grass run whose columns carry two grass colors must split
		// exactly at the color boundary; vertices carry their column color.
		Scene s;
		const uint32_t c1 = 0xFF5D9C42u;
		const uint32_t c2 = 0xFF7FB069u;
		auto &grass = ChunkStateProbe::grassMut(s.chunk);
		for (int x = 0; x < 4; ++x)
		{
			s.chunk.setVoxel(x, 8, 0, GRASS_TOP);
			grass[0 * CHUNK_SIZE + x] = (x < 2) ? c1 : c2;
		}

		BuiltMesh m = buildWithMetadataBounds(s.chunk, s.pool);
		CHECK(countQuads(m.opaque, 2, GRASS_TOP) == 2,
			  "tint: grass top face splits on color change");
		const QuadView *left = findQuad(m.opaque, 2, GRASS_TOP, glm::ivec3(0, 9, 0));
		const QuadView *right = findQuad(m.opaque, 2, GRASS_TOP, glm::ivec3(2, 9, 0));
		CHECK(left != nullptr && left->mx == glm::ivec3(2, 9, 1) && left->packedColor == c1,
			  "tint: left quad keeps column color 1");
		CHECK(right != nullptr && right->mx == glm::ivec3(4, 9, 1) && right->packedColor == c2,
			  "tint: right quad keeps column color 2");
		m.release();
	}
	{
		// Uniform colors merge back into a single quad.
		Scene s;
		auto &grass = ChunkStateProbe::grassMut(s.chunk);
		for (int x = 0; x < 4; ++x)
		{
			s.chunk.setVoxel(x, 8, 0, GRASS_TOP);
			grass[0 * CHUNK_SIZE + x] = 0xFF5D9C42u;
		}
		BuiltMesh m = buildWithMetadataBounds(s.chunk, s.pool);
		const QuadView *top = findQuad(m.opaque, 2, GRASS_TOP, glm::ivec3(0, 9, 0));
		CHECK(top != nullptr && top->mx == glm::ivec3(4, 9, 1),
			  "tint: equal colors merge the top face into one quad");
		m.release();
	}
	{
		// Foliage splits on the foliage color, not the grass color.
		Scene s;
		auto &grass = ChunkStateProbe::grassMut(s.chunk);
		auto &foliage = ChunkStateProbe::foliageMut(s.chunk);
		const uint32_t f1 = 0xFF3A7D2Cu;
		const uint32_t f2 = 0xFF62A83Bu;
		for (int x = 0; x < 2; ++x)
		{
			s.chunk.setVoxel(x, 8, 0, OAK_LEAVES);
			grass[0 * CHUNK_SIZE + x] = 0xFFFFFFFFu; // must be ignored
			foliage[0 * CHUNK_SIZE + x] = (x == 0) ? f1 : f2;
		}
		BuiltMesh m = buildWithMetadataBounds(s.chunk, s.pool);
		CHECK(countQuads(m.opaque, 2, OAK_LEAVES) == 2,
			  "tint: foliage top face splits on foliage color");
		const QuadView *first = findQuad(m.opaque, 2, OAK_LEAVES, glm::ivec3(0, 9, 0));
		CHECK(first != nullptr && first->packedColor == f1,
			  "tint: foliage quad carries foliage color");
		m.release();
	}
}

static void testChunkBorders()
{
	{
		// A solid neighbor column occludes the in-chunk face; a missing
		// (AIR) border exposes it; a transparent border does not occlude.
		Scene s;
		s.chunk.setVoxel(0, 8, 0, STONE);
		s.chunk.setVoxel(0, 9, 0, STONE);

		BuiltMesh open = buildWithMetadataBounds(s.chunk, s.pool);
		CHECK(findQuad(open.opaque, 1, STONE, glm::ivec3(0, 8, 0)) != nullptr,
			  "borders: -X face exists against AIR border");
		open.release();

		// West border column (x = -1) filled with the same opaque type.
		s.chunk.setVoxel(-1, 8, 0, STONE);
		s.chunk.setVoxel(-1, 9, 0, STONE);
		BuiltMesh occluded = buildWithMetadataBounds(s.chunk, s.pool);
		CHECK(findQuad(occluded.opaque, 1, STONE, glm::ivec3(0, 8, 0)) == nullptr,
			  "borders: solid neighbor occludes the -X face");
		occluded.release();

		// Transparent neighbor: the face must come back.
		s.chunk.setVoxel(-1, 8, 0, GLASS);
		s.chunk.setVoxel(-1, 9, 0, GLASS);
		BuiltMesh glass = buildWithMetadataBounds(s.chunk, s.pool);
		CHECK(findQuad(glass.opaque, 1, STONE, glm::ivec3(0, 8, 0)) != nullptr,
			  "borders: transparent neighbor keeps the -X face visible");
		glass.release();
	}
	{
		// Border voxels never own faces: border columns against in-chunk
		// air produce no geometry here (the neighbor chunk renders them).
		// An in-chunk block keeps the occupied span non-empty so the mesher
		// actually walks the border slices.
		Scene s;
		s.chunk.setVoxel(8, 8, 8, STONE);
		s.chunk.setVoxel(-1, 8, 0, STONE);
		s.chunk.setVoxel(CHUNK_SIZE, 8, 5, STONE);
		s.chunk.setVoxel(4, 8, -1, STONE);
		s.chunk.setVoxel(4, 8, CHUNK_SIZE, STONE);

		BuiltMesh m = buildWithMetadataBounds(s.chunk, s.pool);
		CHECK(m.opaque.size() == 6 && m.water.empty(),
			  "borders: only the in-chunk block's six faces exist");
		m.release();
	}
}

static void testOccupiedSpanEdges()
{
	// Content hugging the world floor and ceiling must not lose boundary
	// faces under the metadata-driven span.
	Scene s;
	fillSlab(s.chunk, 0, 0, 4, 4, 0, STONE);
	s.chunk.setVoxel(8, CHUNK_HEIGHT - 1, 8, BRICKS);
	s.chunk.setVoxel(8, CHUNK_HEIGHT - 2, 8, BRICKS);

	BuiltMesh m = buildWithMetadataBounds(s.chunk, s.pool);
	CHECK(findQuad(m.opaque, 2, STONE, glm::ivec3(0, 1, 0)) != nullptr,
		  "span edges: floor slab keeps its top face");
	CHECK(findQuad(m.opaque, 3, STONE, glm::ivec3(0, 0, 0)) != nullptr,
		  "span edges: floor slab keeps its bottom face");
	CHECK(findQuad(m.opaque, 2, BRICKS, glm::ivec3(8, CHUNK_HEIGHT, 8)) != nullptr,
		  "span edges: ceiling block keeps its top face");
	CHECK(findQuad(m.opaque, 3, BRICKS, glm::ivec3(8, CHUNK_HEIGHT - 2, 8)) != nullptr,
		  "span edges: ceiling column keeps its bottom face");
	m.release();
}

static void testCaveBorderSkylight()
{
	// A continuous roof crosses the chunk boundary. The outward face
	// samples the neighbour column below that roof, including at noon.
	Scene s;
	fillSlab(s.chunk, 0, 0, CHUNK_SIZE, CHUNK_SIZE, 25, STONE);
	for (int i = 0; i < CHUNK_SIZE; ++i)
	{
		s.chunk.setVoxel(-1, 25, i, STONE);
		s.chunk.setVoxel(CHUNK_SIZE, 25, i, STONE);
		s.chunk.setVoxel(i, 25, -1, STONE);
		s.chunk.setVoxel(i, 25, CHUNK_SIZE, STONE);
	}
	s.chunk.setVoxel(0, 6, 8, BRICKS);
	BuiltMesh mesh = buildWithMetadataBounds(s.chunk, s.pool);
	const QuadView *wall = findQuad(mesh.opaque, 1, BRICKS, glm::ivec3(0, 6, 8));
	CHECK(wall != nullptr, "cave border wall is visible");
	if (wall)
		for (int i = 0; i < 4; ++i)
			CHECK(((sectionVertex(*mesh.result, *wall, i).packedData >> 14) & 15u) == 0,
				  "sealed border face receives no skylight");
	mesh.release();
}

static void testEmissiveVertexLightFloor()
{
	Scene s;
	s.chunk.setVoxel(8, 8, 8, LAVA);
	BuiltMesh mesh = buildWithMetadataBounds(s.chunk, s.pool);
	uint8_t emR, emG, emB;
	lighting::unpackBlockLightRGB4(lighting::blockLightEmissionRGB4(LAVA), emR, emG, emB);
	const QuadView *top = findQuad(mesh.opaque, 2, LAVA, glm::ivec3(8, 9, 8));
	CHECK(top != nullptr, "emissive floor: lava top face exists");
	if (top)
		for (int i = 0; i < 4; ++i)
		{
			uint8_t sky, r, g, b;
			lighting::unpackLightBits(sectionVertex(*mesh.result, *top, i).packedData, sky, r, g, b);
			CHECK(r >= emR && g >= emG && b >= emB, "emissive floor: all channels retain the owner's emission");
		}
	mesh.release();
}

static void testAoCornerSampling()
{
	// The min vertex of an isolated quad has three exterior neighbors:
	// the two independent tangent-side cells and their common diagonal.
	// Keep the cell directly in front of the face open so it still emits.
	const auto probe = [](TextureType ownerType, glm::ivec3 owner, int d, int sign,
						  TextureType sideU, TextureType sideV, TextureType diagonal, uint32_t expected) {
		Scene s;
		glm::ivec3 exterior = owner;
		exterior[d] += sign;
		glm::ivec3 du(0), dv(0);
		du[(d + 1) % 3] = 1;
		dv[(d + 2) % 3] = 1;
		const auto place = [&](glm::ivec3 p, TextureType type) {
			if (type != AIR)
				s.chunk.setVoxel(p.x, p.y, p.z, type);
		};
		place(owner, ownerType);
		place(exterior - du, sideU);
		place(exterior - dv, sideV);
		place(exterior - du - dv, diagonal);
		glm::ivec3 minCorner = owner;
		if (sign > 0) ++minCorner[d];
		BuiltMesh m = buildWithMetadataBounds(s.chunk, s.pool);
		const bool fluid = ownerType == WATER;
		const auto *quad = findQuad(fluid ? m.water : m.opaque, 2 * d + (sign < 0), ownerType, minCorner);
		CHECK(quad != nullptr, "ao: isolated face still emitted");
		if (quad)
		{
			const auto &section = m.result->sections[static_cast<size_t>(quad->section)];
			const auto &vertices = fluid ? section.waterVertices : section.opaqueVertices;
			CHECK(localPos(vertices[quad->firstVertex], s.chunk) == minCorner,
				  "ao: sample the minimum-position vertex");
			// The water shaders never read vertex AO: fluid quads stay at 3.
			CHECK(vAo(vertices[quad->firstVertex]) == (fluid ? 3u : expected),
				  "ao: minimum corner matches exact independent tangent samples");
		}
		m.release();
	};

	for (const auto ownerType : {STONE, WATER})
		for (int d = 0; d < 3; ++d)
			for (int sign : {-1, 1})
				for (const auto origin : {glm::ivec3(5, 8, 5), glm::ivec3(0, 8, 0)})
				{
					probe(ownerType, origin, d, sign, AIR, AIR, AIR, 3);
					probe(ownerType, origin, d, sign, GLASS, GLASS, GLASS, 3);
					probe(ownerType, origin, d, sign, STONE, AIR, AIR, 2);
					probe(ownerType, origin, d, sign, AIR, STONE, AIR, 2);
					probe(ownerType, origin, d, sign, AIR, AIR, STONE, 2);
					probe(ownerType, origin, d, sign, STONE, STONE, AIR, 0);
				}
}

// Reference AO of one unit face at lattice corner (cu, cv), sampled straight
// from the voxels. `cell` is the face cell on the plane axes; `layer` is the
// voxel layer on the open side of the face.
static float referenceAo(const Chunk &chunk, int d, int layer, glm::ivec2 cell, glm::ivec2 corner)
{
	const auto solid = [&](int cu, int cv) {
		glm::ivec3 p;
		p[d] = layer;
		p[(d + 1) % 3] = cu;
		p[(d + 2) % 3] = cv;
		const TextureType type = chunk.sampleForMeshing(p.x, p.y, p.z);
		return type != AIR && !blockIsSmallDetail(type) && !TextureManager::isTransparent(type);
	};
	const int ou = corner.x == cell.x ? cell.x - 1 : cell.x + 1;
	const int ov = corner.y == cell.y ? cell.y - 1 : cell.y + 1;
	const bool side1 = solid(ou, cell.y), side2 = solid(cell.x, ov);
	return side1 && side2 ? 0.f : 3.f - float(side1 + side2 + solid(ou, ov));
}

// Reference sky light of one unit face at a lattice corner: the mean of the
// open cells around it, taken from the light field of the last build on this
// thread. The diagonal cell counts only if a side cell connects it.
static float referenceSky(const Chunk &chunk, int d, int layer, glm::ivec2 cell, glm::ivec2 corner)
{
	const auto at = [&](int cu, int cv) {
		glm::ivec3 p;
		p[d] = layer;
		p[(d + 1) % 3] = cu;
		p[(d + 2) % 3] = cv;
		return p;
	};
	const auto open = [&](glm::ivec3 p) {
		return p.y >= 0 && blockTransmitsSkyLight(chunk.sampleForMeshing(p.x, p.y, p.z));
	};
	const auto sky = [](glm::ivec3 p) {
		if (p.y < 0 || p.y >= CHUNK_HEIGHT)
			return p.y < 0 ? 0 : 15;
		return int(chunk_detail::s_skyLight[ChunkLightHalo::hidx(p.x, p.y, p.z)]);
	};
	const int ou = corner.x == cell.x ? cell.x - 1 : cell.x + 1;
	const int ov = corner.y == cell.y ? cell.y - 1 : cell.y + 1;
	const glm::ivec3 side1 = at(ou, cell.y), side2 = at(cell.x, ov), diagonal = at(ou, ov);
	int sum = sky(at(cell.x, cell.y)), count = 1;
	if (open(side1)) { sum += sky(side1); ++count; }
	if (open(side2)) { sum += sky(side2); ++count; }
	if ((open(side1) || open(side2)) && open(diagonal)) { sum += sky(diagonal); ++count; }
	return std::floor(float(sum) / float(count) + 0.5f);
}

static uint32_t vSky(const Vertex &v) { return (v.packedData >> 14) & 0xFu; }

// Value the rasterizer produces at a point of the quad plane, from the quad's
// own two indexed triangles. Negative when no triangle covers the point.
static float rasterized(const SectionMeshPayload &payload, size_t firstIndex, int d, glm::vec2 at,
						uint32_t (*attribute)(const Vertex &))
{
	for (size_t t = 0; t < 6; t += 3)
	{
		glm::vec2 p[3];
		float value[3];
		for (size_t i = 0; i < 3; ++i)
		{
			const Vertex &v = payload.opaqueVertices[payload.opaqueIndices[firstIndex + t + i]];
			const glm::vec3 pos = v.decodePosition();
			p[i] = {pos[(d + 1) % 3], pos[(d + 2) % 3]};
			value[i] = float(attribute(v));
		}
		const auto cross = [](glm::vec2 a, glm::vec2 b) { return a.x * b.y - a.y * b.x; };
		const float area = cross(p[1] - p[0], p[2] - p[0]);
		const float w1 = cross(at - p[0], p[2] - p[0]) / area;
		const float w2 = cross(p[1] - p[0], at - p[0]) / area;
		if (w1 >= -1e-4f && w2 >= -1e-4f && w1 + w2 <= 1.0001f)
			return value[0] + w1 * (value[1] - value[0]) + w2 * (value[2] - value[0]);
	}
	return -1.f;
}

// Unit faces the block pass must emit: one per open pair of cells, owned by
// the lower cell when both could own it.
static size_t countVisibleFaces(const Chunk &chunk)
{
	const auto inside = [](glm::ivec3 p) {
		return p.x >= 0 && p.x < CHUNK_SIZE && p.y >= 0 && p.y < CHUNK_HEIGHT && p.z >= 0 && p.z < CHUNK_SIZE;
	};
	const auto visible = [](TextureType owner, TextureType other) {
		return owner != AIR && (other == AIR || (TextureManager::isTransparent(other) && owner != other));
	};
	size_t faces = 0;
	for (int d = 0; d < 3; ++d)
		for (int y = -1; y < CHUNK_HEIGHT; ++y)
			for (int z = -1; z < CHUNK_SIZE; ++z)
				for (int x = -1; x < CHUNK_SIZE; ++x)
				{
					const glm::ivec3 a(x, y, z);
					glm::ivec3 b = a;
					++b[d];
					const TextureType ta = chunk.sampleForMeshing(a.x, a.y, a.z);
					const TextureType tb = chunk.sampleForMeshing(b.x, b.y, b.z);
					faces += (inside(a) && visible(ta, tb)) || (inside(b) && visible(tb, ta));
				}
	return faces;
}

// Issues #566 and #567: every merged quad must interpolate the AO and the sky
// light of the unit faces it replaced, at the four corners and the center of
// each of them. Returns the number of faces with a sky light gradient.
static size_t checkMergedShading(const char *label, Chunk &chunk, MeshResultPool &pool)
{
	BuiltMesh m = buildWithMetadataBounds(chunk, pool);
	size_t faces = 0, mergedFaces = 0, wrong = 0, wrongSky = 0, gradients = 0, backfacing = 0;
	std::set<std::array<int, 4>> unique;
	for (const SectionMeshPayload &payload : m.result->sections)
		for (size_t first = 0; first + 6 <= payload.opaqueIndices.size(); first += 6)
		{
			glm::vec3 corner[6];
			glm::ivec3 mn(std::numeric_limits<int>::max()), mx(std::numeric_limits<int>::lowest());
			for (size_t i = 0; i < 6; ++i)
			{
				const Vertex &v = payload.opaqueVertices[payload.opaqueIndices[first + i]];
				corner[i] = v.decodePosition();
				mn = glm::min(mn, localPos(v, chunk));
				mx = glm::max(mx, localPos(v, chunk));
			}
			const uint32_t normal = vNormal(payload.opaqueVertices[payload.opaqueIndices[first]]);
			const int d = int(normal / 2), u = (d + 1) % 3, v = (d + 2) % 3;
			const float sign = normal % 2 == 0 ? 1.f : -1.f;
			for (size_t t = 0; t < 6; t += 3)
				backfacing += glm::cross(corner[t + 1] - corner[t], corner[t + 2] - corner[t])[d] * sign <= 0.f;
			const int layer = sign > 0.f ? mn[d] : mn[d] - 1;
			const bool merged = (mx[u] - mn[u]) * (mx[v] - mn[v]) > 1;
			for (int cu = mn[u]; cu < mx[u]; ++cu)
				for (int cv = mn[v]; cv < mx[v]; ++cv)
				{
					++faces;
					unique.insert({int(normal), mn[d], cu, cv});
					mergedFaces += merged;
					float sum = 0.f, skySum = 0.f, skyMin = 15.f, skyMax = 0.f;
					for (const glm::ivec2 o : {glm::ivec2(0, 0), glm::ivec2(1, 0), glm::ivec2(1, 1), glm::ivec2(0, 1)})
					{
						const glm::ivec2 at(cu + o.x, cv + o.y);
						const float expected = referenceAo(chunk, d, layer, {cu, cv}, at);
						sum += expected;
						wrong += std::abs(rasterized(payload, first, d, glm::vec2(at), vAo) - expected) > 1e-3f;
						const float expectedSky = referenceSky(chunk, d, layer, {cu, cv}, at);
						skySum += expectedSky;
						skyMin = std::min(skyMin, expectedSky);
						skyMax = std::max(skyMax, expectedSky);
						wrongSky += std::abs(rasterized(payload, first, d, glm::vec2(at), vSky) - expectedSky) > 1e-3f;
					}
					// Merged faces are planar, so their center is the mean.
					gradients += skyMin < skyMax;
					if (merged)
					{
						const glm::vec2 center(cu + 0.5f, cv + 0.5f);
						wrong += std::abs(rasterized(payload, first, d, center, vAo) - sum / 4.f) > 1e-3f;
						wrongSky += std::abs(rasterized(payload, first, d, center, vSky) - skySum / 4.f) > 1e-3f;
					}
				}
		}
	const size_t visible = countVisibleFaces(chunk);
	CHECK(faces == visible, label << ": " << faces << " unit faces emitted, " << visible << " visible");
	CHECK(unique.size() == faces, label << ": quads overlap");
	CHECK(faces > 0 && mergedFaces > 0, label << ": scene exercises merged faces");
	CHECK(wrong == 0, label << ": " << wrong << " AO samples differ from the unit faces");
	CHECK(wrongSky == 0, label << ": " << wrongSky << " sky samples differ from the unit faces");
	CHECK(backfacing == 0, label << ": " << backfacing << " triangles face away from their normal");
	m.release();
	return gradients;
}

static void testMergedAoMatchesUnitFaces()
{
	{
		// A wall on a floor: the floor strip along the wall keeps one
		// gradient and still merges along it.
		Scene s;
		fillSlab(s.chunk, 0, 0, 8, 8, 8, STONE);
		for (int z = 0; z < 8; ++z)
			s.chunk.setVoxel(3, 9, z, BRICKS);
		checkMergedShading("ao merge wall", s.chunk, s.pool);
		BuiltMesh m = buildWithMetadataBounds(s.chunk, s.pool);
		const QuadView *strip = findQuad(m.opaque, 2, STONE, glm::ivec3(4, 9, 1));
		CHECK(strip != nullptr && strip->mx == glm::ivec3(5, 9, 7),
			  "ao merge wall: the contact strip merges along the wall");
		m.release();
	}
	{
		// Pits, pillars, cutouts and details, crossing the chunk borders and
		// the y=15/16 section seam.
		Scene s;
		uint32_t rng = 0x5EED566u;
		const auto next = [&rng] { rng = rng * 1664525u + 1013904223u; return rng >> 16; };
		const TextureType palette[] = {STONE, STONE, BRICKS, GLASS, OAK_LEAVES, AIR};
		for (int x = -1; x <= CHUNK_SIZE; ++x)
			for (int z = -1; z <= CHUNK_SIZE; ++z)
			{
				for (int y = 10; y < 15; ++y)
					s.chunk.setVoxel(x, y, z, STONE);
				for (int y = 15; y < 19; ++y)
					if (next() % 7 == 0)
						s.chunk.setVoxel(x, y, z, palette[next() % std::size(palette)]);
			}
		checkMergedShading("ao merge rubble", s.chunk, s.pool);
	}
}

static void testSkyLightOccluders()
{
	// The mesher reuses its AO occluder bits to skip cells without sky light.
	for (int i = 0; i < 256; ++i)
	{
		const auto type = static_cast<TextureType>(i);
		const bool occludes = type != AIR && !blockIsSmallDetail(type) && !TextureManager::isTransparent(type);
		CHECK(occludes != blockTransmitsSkyLight(type), "sky corners: AO occluders are the sky light blockers, type " << i);
	}
}

// Rubble under a roof with holes, repeated in world space so that neighbors
// agree. It crosses the y=15/16 section seam and the chunk borders.
static TextureType skyFixture(int x, int y, int z)
{
	if (y == 10)
		return STONE;
	if (y == 22)
		return (x * 7 + z * 13 + 400) % 29 < 3 ? AIR : STONE;
	if (y < 11 || y > 18)
		return AIR;
	const uint32_t h = (uint32_t(x + 64) * 73856093u ^ uint32_t(y) * 19349663u ^ uint32_t(z + 64) * 83492791u) >> 7;
	return h % 9 != 0 ? AIR : h % 4 == 0 ? OAK_LEAVES : h % 4 == 1 ? GLASS : STONE;
}

static std::unique_ptr<Chunk> makeSkyChunk(int cx, int cz, MeshResultPool *pool)
{
	auto chunk = std::make_unique<Chunk>(glm::vec3(float(cx * CHUNK_SIZE), 0.f, float(cz * CHUNK_SIZE)),
		ChunkState::UNLOADED, nullptr, nullptr, pool);
	for (int x = 0; x < CHUNK_SIZE; ++x)
		for (int z = 0; z < CHUNK_SIZE; ++z)
			for (int y = 10; y <= 22; ++y)
				if (const TextureType type = skyFixture(cx * CHUNK_SIZE + x, y, cz * CHUNK_SIZE + z); type != AIR)
					chunk->setVoxel(x, y, z, type);
	chunk->setState(ChunkState::GENERATED);
	return chunk;
}

static void testSkyLightCorners()
{
	{
		// A closed corner: bright shaft and dark room touch only along an edge.
		Scene s;
		fillSlab(s.chunk, 1, 1, 10, 10, 8, STONE);
		for (int y = 9; y <= 12; ++y)
			fillSlab(s.chunk, 1, 1, 10, 10, y, STONE);
		s.chunk.setVoxel(5, 9, 5, AIR); // sealed cell
		for (int y = 9; y <= 12; ++y)
			s.chunk.setVoxel(6, y, 6, AIR); // open shaft
		BuiltMesh m = buildWithMetadataBounds(s.chunk, s.pool);
		const QuadView *dark = findQuad(m.opaque, 2, STONE, glm::ivec3(5, 9, 5));
		const QuadView *lit = findQuad(m.opaque, 2, STONE, glm::ivec3(6, 9, 6));
		CHECK(dark && lit, "sky corners: both floors exist");
		if (dark && lit)
			for (int i = 0; i < 4; ++i)
			{
				CHECK(vSky(sectionVertex(*m.result, *dark, i)) == 0, "sky corners: no leak through a closed corner");
				CHECK(vSky(sectionVertex(*m.result, *lit, i)) == 15, "sky corners: walls do not darken a lit floor");
			}
		m.release();
	}
	{
		// The bottom layer has no open cells below it.
		Scene s;
		s.chunk.setVoxel(5, 0, 5, STONE);
		BuiltMesh m = buildWithMetadataBounds(s.chunk, s.pool);
		const QuadView *side = findQuad(m.opaque, 0, STONE, glm::ivec3(6, 0, 5));
		CHECK(side != nullptr, "sky corners: world floor side exists");
		if (side)
			for (int i = 0; i < 4; ++i)
				CHECK(vSky(sectionVertex(*m.result, *side, i)) == 15, "sky corners: the void does not darken the world floor");
		m.release();
	}

	// Two adjacent chunks with their real neighbors.
	MeshResultPool pool;
	std::unique_ptr<Chunk> grid[4][3];
	for (int x = 0; x < 4; ++x)
		for (int z = 0; z < 3; ++z)
			grid[x][z] = makeSkyChunk(x - 1, z - 1, &pool);
	std::vector<uint8_t> fields[2];
	for (int i = 0; i < 2; ++i)
	{
		const int x = i + 1;
		Chunk &c = *grid[x][1];
		ChunkLightHalo halo;
		c.rebuildBordersFromNeighbors(grid[x - 1][1].get(), grid[x + 1][1].get(), grid[x][0].get(), grid[x][2].get());
		fillLightHaloFromNeighbors(halo, &c, grid[x - 1][1].get(), grid[x + 1][1].get(), grid[x][0].get(), grid[x][2].get(),
			grid[x - 1][0].get(), grid[x + 1][0].get(), grid[x - 1][2].get(), grid[x + 1][2].get());
		c.setLightHalo(&halo);
		CHECK(checkMergedShading("sky corners halo", c, pool) > 100, "sky corners: the fixture has light gradients");
		fields[i] = chunk_detail::s_skyLight;
		c.setLightHalo(nullptr);
	}
	// Every corner on the shared border averages cells of these two columns
	// (z = 0 and 16 also use the diagonal chunks).
	size_t mismatches = 0;
	for (int y = 0; y < CHUNK_HEIGHT; ++y)
		for (int z = -1; z <= CHUNK_SIZE; ++z)
			for (int x = CHUNK_SIZE - 1; x <= CHUNK_SIZE; ++x)
				mismatches += fields[0][ChunkLightHalo::hidx(x, y, z)] != fields[1][ChunkLightHalo::hidx(x - CHUNK_SIZE, y, z)];
	CHECK(mismatches == 0, "sky corners: " << mismatches << " border cells differ between neighbors");
}

static void testSkyLightEditInvalidation()
{
	// Sections outside the dirty mask must already hold the right corners.
	const auto same = [](const SectionMeshPayload &a, const SectionMeshPayload &b) {
		return a.opaqueIndices == b.opaqueIndices && a.opaqueVertices.size() == b.opaqueVertices.size() &&
			   (a.opaqueVertices.empty() || std::memcmp(a.opaqueVertices.data(), b.opaqueVertices.data(),
														a.opaqueVertices.size() * sizeof(Vertex)) == 0);
	};
	for (const int roof : {47, 48, 49, 62, 63, 64})
		for (const bool dig : {true, false})
		{
			// A sealed hall with a central column that crosses three sections.
			Scene s;
			for (int y = 4; y <= roof; ++y)
				for (int x = -1; x <= CHUNK_SIZE; ++x)
					for (int z = -1; z <= CHUNK_SIZE; ++z)
						if (y == 4 || y == roof || x < 2 || x > 13 || z < 2 || z > 13 || (x == 7 && z == 7))
							s.chunk.setVoxel(x, y, z, STONE);
			if (!dig)
				s.chunk.setVoxel(9, roof, 9, AIR);
			BuiltMesh before = buildWithMetadataBounds(s.chunk, s.pool);
			s.chunk.takeDirtySections();
			s.chunk.setVoxel(9, roof, 9, dig ? AIR : STONE);
			const uint16_t mask = s.chunk.dirtySections();
			BuiltMesh after = buildWithMetadataBounds(s.chunk, s.pool);
			int changed = 0;
			for (size_t i = 0; i < size_t(kChunkSectionCount); ++i)
				if (!same(before.result->sections[i], after.result->sections[i]))
				{
					++changed;
					CHECK((mask >> i) & 1u, "sky corners: edit at y=" << roof << " leaves section " << i << " stale");
				}
			CHECK(changed > 1, "sky corners: the edit changes light in several sections");
			before.release();
			after.release();
		}
}

static void testAoDiagonal()
{
	// One dark corner must stay inside a single triangle, whichever quad
	// vertex, axis or sign it lands on: inside the chunk, on its borders and
	// on both sides of a section seam.
	for (int d = 0; d < 3; ++d)
		for (int sign : {-1, 1})
			for (const auto owner : {glm::ivec3(5, 8, 5), glm::ivec3(0, 8, 0),
									 glm::ivec3(CHUNK_SIZE - 1, 8, CHUNK_SIZE - 1),
									 glm::ivec3(5, 15, 5), glm::ivec3(5, 16, 5)})
				for (int cu : {-1, 1})
					for (int cv : {-1, 1})
					{
						Scene s;
						glm::ivec3 occluder = owner;
						occluder[d] += sign;
						occluder[(d + 1) % 3] += cu;
						occluder[(d + 2) % 3] += cv;
						s.chunk.setVoxel(owner.x, owner.y, owner.z, STONE);
						s.chunk.setVoxel(occluder.x, occluder.y, occluder.z, BRICKS);
						BuiltMesh m = buildWithMetadataBounds(s.chunk, s.pool);
						glm::ivec3 minCorner = owner;
						if (sign > 0) ++minCorner[d];
						const QuadView *quad = findQuad(m.opaque, 2 * d + (sign < 0), STONE, minCorner);
						CHECK(quad != nullptr, "ao diagonal: probed face emitted");
						if (quad)
						{
							const auto &indices = m.result->sections[size_t(quad->section)].opaqueIndices;
							int darkUses = 0;
							for (size_t i = 0; i < 6; ++i)
							{
								const uint32_t index = indices[quad->firstVertex / 4 * 6 + i];
								darkUses += vAo(m.result->sections[size_t(quad->section)].opaqueVertices[index]) == 2;
							}
							CHECK(darkUses == 1, "ao diagonal: the split avoids the dark corner");
						}
						m.release();
					}
}

// ---------------------------------------------------------------------------
// Section seam ownership (PR #117 review phases 13-15, 39): an interface
// between a y=15 and a y=16 voxel must classify exactly like the historical
// whole-chunk mesher no matter which section's pass visits the pair - one
// face, owned by the first-match block, emitted by its owner's section.
// ---------------------------------------------------------------------------

struct LegacyFace
{
	bool hasFace{false};
	bool negSide{false};    // face owned by the upper block, pointing -q
	TextureType owner{AIR}; // owning block type
};

static void testKeyPathMatchesFullRange(const char *label, Chunk &chunk,
										MeshResultPool &pool);

// The historical (#106) whole-chunk rules for one interface: at most one
// face per cell pair - the lower block's +q face when it is visible against
// the upper block, otherwise the upper block's -q face when visible against
// the lower block. Written independently of the Chunk classifier on
// purpose: it is the oracle the seam tests are judged against, so an error
// shared by the sectioned and full paths cannot hide it.
static LegacyFace classifyLegacyInterface(TextureType below, TextureType above)
{
	auto visible = [](TextureType t, TextureType backing)
	{
		return backing == AIR ||
			   (TextureManager::isTransparent(backing) && backing != t);
	};
	LegacyFace f;
	if (below != AIR && visible(below, above))
	{
		f.hasFace = true;
		f.owner = below;
	}
	else if (above != AIR && visible(above, below))
	{
		f.hasFace = true;
		f.negSide = true;
		f.owner = above;
	}
	return f;
}

static void checkSeamInterface(const char *label, TextureType below,
							   TextureType above, int x0, int z0, int w, int d_)
{
	Scene s;
	for (int x = x0; x < x0 + w; ++x)
		for (int z = z0; z < z0 + d_; ++z)
		{
			s.chunk.setVoxel(x, 15, z, below);
			s.chunk.setVoxel(x, 16, z, above);
		}
	sealFromSky(s.chunk);
	BuiltMesh m = buildWithMetadataBounds(s.chunk, s.pool);

	const LegacyFace expected = classifyLegacyInterface(below, above);
	size_t plane16 = 0, expectedFaces = 0, spurious = 0;
	auto inspect = [&](const std::vector<QuadView> &quads, bool waterStream)
	{
		for (const QuadView &q : quads)
		{
			// Horizontal faces only (side quads span y=15..16 or 16..17).
			if (q.mn.y != 16 || q.mx.y != 16)
				continue;
			++plane16;
			const bool plusY = q.normalIdx == 2;
			const bool rightStream = waterStream == (expected.owner == WATER);
			if (expected.hasFace &&
				((expected.negSide && !plusY) || (!expected.negSide && plusY)) &&
				q.texture == static_cast<uint32_t>(expected.owner) && rightStream &&
				q.section == (expected.negSide ? 1 : 0))
				++expectedFaces;
			else
				++spurious;
		}
	};
	inspect(m.opaque, false);
	inspect(m.water, true);

	CHECK(plane16 == (expected.hasFace ? 1 : 0) && expectedFaces == plane16 &&
			  spurious == 0,
		  label);
	m.release();
}

static void testSectionSeamOwnership()
{
	// The pair is visited by section 0's pass (slice 15) AND by section 1's
	// pass (the same slice, as its ySliceMin). The pre-review bug: section
	// 1's pass gated the first match away and classified a second, spurious
	// face owned by the upper block. 2x2 columns merge each interface face
	// into one quad, so any extra face or misplacement shows up as a count.
	struct Pair
	{
		const char *label;
		TextureType below;
		TextureType above;
	};
	const Pair pairs[] = {
		{"seam stone/water: stone top face only", STONE, WATER},
		{"seam water/stone: water top face only", WATER, STONE},
		{"seam glass/water: glass top face only", GLASS, WATER},
		{"seam water/glass: water top face only", WATER, GLASS},
		{"seam leaves/water: leaves top face only", OAK_LEAVES, WATER},
		{"seam water/leaves: water top face only", WATER, OAK_LEAVES},
		{"seam glass/leaves: glass top face only", GLASS, OAK_LEAVES},
		{"seam leaves/glass: leaves top face only", OAK_LEAVES, GLASS},
		{"seam stone/glass: stone top face only", STONE, GLASS},
		{"seam glass/stone: glass top face only", GLASS, STONE},
		{"seam water/water: no interface face", WATER, WATER},
		{"seam glass/glass: no interface face", GLASS, GLASS},
		{"seam stone/stone: no interface face", STONE, STONE},
	};
	for (const Pair &p : pairs)
		checkSeamInterface(p.label, p.below, p.above, 0, 0, 2, 2);

	// negSide emission at the seam: water floating ON the boundary plane
	// (air below at y=15, water at y=16) owns its bottom face at y=16 -
	// emitted by section 1's pass, which visits the y=15 slice only for
	// faces owned in section 1.
	checkSeamInterface("seam air/water: water bottom face owned at y=16",
					   AIR, WATER, 0, 0, 2, 2);

	// Merge-across-seam scenes (4x4): the interface face merges into ONE
	// quad placed in the owner's section, and no second face appears.
	checkSeamInterface("seam 4x4 stone/water: one merged stone top quad",
					   STONE, WATER, 0, 0, 4, 4);
	checkSeamInterface("seam 4x4 air/water: one merged water bottom quad",
					   AIR, WATER, 0, 0, 4, 4);

	// The seam scenes must also compose: a partial build of the sections the
	// owner lives in reproduces the full build byte for byte.
	{
		Scene s;
		for (int x = 0; x < 4; ++x)
			for (int z = 0; z < 4; ++z)
			{
				s.chunk.setVoxel(x, 15, z, WATER); // section 0 (y=15)
				s.chunk.setVoxel(x, 16, z, GLASS); // section 1 (y=16)
			}
		BuiltMesh meta = buildWithMetadataBounds(s.chunk, s.pool);
		CHECK(totalWaterIndices(*meta.result) > 0 &&
				  totalOpaqueIndices(*meta.result) > 0,
			  "seam composition scene: water and glass geometry present");
		testKeyPathMatchesFullRange("seam composition equivalence", s.chunk, s.pool);
		meta.release();
	}
}

static void testKeyPathMatchesFullRange(const char *label, Chunk &chunk,
										MeshResultPool &pool)
{
	// The key path runs on the metadata-derived span; a forced full-volume
	// build must produce byte-identical output (the clamped classification
	// rect is semantics-neutral).
	BuiltMesh meta = buildWithMetadataBounds(chunk, pool);
	BuiltMesh full = buildForcedFullRange(chunk, pool);
	expectIdentical(meta, full, "key path: metadata-bounds build matches forced full range");

	BuiltMesh lodMeta = buildLodWithMetadata(chunk, pool);
	CHECK(lodMeta.result != nullptr, label);
	meta.release();
	full.release();
	lodMeta.release();
}

static void testNoisyEditedChunk()
{
	// A dense mixed-type block pile with random edits: the strongest local
	// equivalence + determinism check (many quad boundaries in one chunk).
	MeshResultPool pool;
	TerrainGenerator tgen(4242);
	Chunk chunk(glm::vec3(0.0f), ChunkState::UNLOADED, nullptr, nullptr, &pool);
	CHECK(chunk.prepareVoxelStorageForGeneration(), "noisy: prepare");
	chunk.generateTerrain(tgen);

	uint32_t rng = 0x9E3779B9u;
	auto next = [&rng]()
	{ rng = rng * 1664525u + 1013904223u; return rng; };
	const TextureType palette[] = {STONE, BRICKS, GLASS, WATER, OAK_LEAVES, DIRT, COBBLESTONE, AIR};
	for (int i = 0; i < 1200; ++i)
	{
		const int x = static_cast<int>(next() % CHUNK_SIZE);
		const int z = static_cast<int>(next() % CHUNK_SIZE);
		const int y = static_cast<int>(next() % CHUNK_HEIGHT);
		chunk.setVoxel(x, y, z, palette[next() % std::size(palette)]);
	}

	BuiltMesh a = buildWithMetadataBounds(chunk, pool);
	BuiltMesh b = buildForcedFullRange(chunk, pool);
	expectIdentical(a, b, "noisy: metadata-bounds build matches forced full range");
	CHECK(totalOpaqueIndices(*a.result) > 0, "noisy: terrain emits geometry");

	// Rebuild determinism through the public path (publish + pending).
	CHECK(chunk.generateMesh(), "noisy: public mesh build publishes");
	const MeshBuildResult *published = ChunkStateProbe::pendingResult(chunk);
	CHECK(published != nullptr && published->sections == b.result->sections,
		  "noisy: public path reproduces the same payload");

	a.release();
	b.release();
}

static void testMultithreadedDeterminism()
{
	// The face-key workspace is thread-local scratch: concurrent builds of
	// the same chunk on different workers must agree byte for byte.
	MeshResultPool pool;
	TerrainGenerator tgen(9021);
	Chunk chunk(glm::vec3(0.0f), ChunkState::UNLOADED, nullptr, nullptr, &pool);
	CHECK(chunk.prepareVoxelStorageForGeneration(), "threads: prepare");
	chunk.generateTerrain(tgen);

	constexpr int kWorkers = 4;
	std::array<std::array<SectionMeshPayload, kChunkSectionCount>, kWorkers> sections{};
	{
		std::vector<MeshBuildResult *> results(kWorkers);
		for (int i = 0; i < kWorkers; ++i)
			results[i] = pool.acquire();
		std::vector<std::thread> workers;
		for (int i = 0; i < kWorkers; ++i)
		{
			workers.emplace_back([&chunk, &pool, i, &results]
			{
				chunk.buildMesh(*results[i], chunk.meshGeneration(), chunk.meshRevision());
				pool.finishBuild(results[i]);
			});
		}
		for (auto &w : workers)
			w.join();
		for (int i = 0; i < kWorkers; ++i)
		{
			sections[i] = results[i]->sections;
			pool.release(results[i]);
		}
	}
	for (int i = 1; i < kWorkers; ++i)
	{
		CHECK(sections[i] == sections[0],
			  "threads: worker builds are byte-identical");
	}
}

// ---------------------------------------------------------------------------
// Dev tools: hash corpus (before/after mesher changes) and bench corpus.
// ---------------------------------------------------------------------------

static uint64_t fnv1a(const void *data, size_t bytes, uint64_t h)
{
	const uint8_t *p = static_cast<const uint8_t *>(data);
	for (size_t i = 0; i < bytes; ++i)
	{
		h ^= p[i];
		h *= 1099511628211ull;
	}
	return h;
}

static uint64_t meshHash(const MeshBuildResult &r)
{
	uint64_t h = 1469598103934665603ull;
	for (const SectionMeshPayload &s : r.sections)
	{
		h = fnv1a(s.opaqueVertices.data(), s.opaqueVertices.size() * sizeof(Vertex), h);
		h = fnv1a(s.opaqueIndices.data(), s.opaqueIndices.size() * sizeof(uint32_t), h);
		h = fnv1a(s.waterVertices.data(), s.waterVertices.size() * sizeof(Vertex), h);
		h = fnv1a(s.waterIndices.data(), s.waterIndices.size() * sizeof(uint32_t), h);
	}
	// LOD payload (empty for full-quality builds).
	h = fnv1a(r.opaqueVertices.data(), r.opaqueVertices.size() * sizeof(Vertex), h);
	h = fnv1a(r.opaqueIndices.data(), r.opaqueIndices.size() * sizeof(uint32_t), h);
	h = fnv1a(r.waterVertices.data(), r.waterVertices.size() * sizeof(Vertex), h);
	h = fnv1a(r.waterIndices.data(), r.waterIndices.size() * sizeof(uint32_t), h);
	return h;
}

static size_t resultOpaqueVerts(const MeshBuildResult &r) { return totalOpaqueVertices(r); }
static size_t resultOpaqueIdx(const MeshBuildResult &r) { return totalOpaqueIndices(r); }
static size_t resultWaterVerts(const MeshBuildResult &r) { return totalWaterVertices(r); }
static size_t resultWaterIdx(const MeshBuildResult &r) { return totalWaterIndices(r); }

// One meshed chunk with a generated 4-neighborhood for border sampling.
struct CorpusChunk
{
	std::unique_ptr<ChunkLightHalo> halo;
	std::unique_ptr<Chunk> center;
	std::unique_ptr<Chunk> west, east, south, north;
};

static CorpusChunk makeCorpusChunk(TerrainGenerator &gen, int cx, int cz,
                                   bool withHalo = false, MeshResultPool *pool = nullptr)
{
	CorpusChunk c;
	auto make = [&](int x, int z)
	{
		auto chunk = std::make_unique<Chunk>(glm::vec3(float(x * CHUNK_SIZE), 0.f, float(z * CHUNK_SIZE)),
			ChunkState::UNLOADED, nullptr, nullptr, pool);
		if (!chunk->prepareVoxelStorageForGeneration())
			std::cerr << "FAIL: corpus prepare\n";
		chunk->generateTerrain(gen);
		return chunk;
	};
	c.center = make(cx, cz);
	c.west = make(cx - 1, cz);
	c.east = make(cx + 1, cz);
	c.south = make(cx, cz - 1);
	c.north = make(cx, cz + 1);
	c.center->rebuildBordersFromNeighbors(c.west.get(), c.east.get(),
										  c.south.get(), c.north.get());
	if (withHalo)
	{
		auto southWest = make(cx - 1, cz - 1);
		auto southEast = make(cx + 1, cz - 1);
		auto northWest = make(cx - 1, cz + 1);
		auto northEast = make(cx + 1, cz + 1);
		c.halo = std::make_unique<ChunkLightHalo>();
		fillLightHaloFromNeighbors(*c.halo, c.center.get(), c.west.get(), c.east.get(),
			c.south.get(), c.north.get(), southWest.get(), southEast.get(), northWest.get(), northEast.get());
		c.center->setLightHalo(c.halo.get());
	}
	return c;
}

static int runHashCorpus(int argc, char **argv)
{
	const int chunks = (argc > 2) ? std::max(1, std::atoi(argv[2])) : 12;
	const int stride = (argc > 3) ? std::max(2, std::atoi(argv[3])) : 97;
	constexpr int kSeeds[] = {1337, 4242, 9001};
	size_t rows = 0;

	MeshResultPool pool;
	for (const int seed : kSeeds)
	{
		TerrainGenerator gen(seed);
		for (int i = 0; i < chunks; ++i)
		{
			const int gx = (i % 5) - 2;
			const int gz = ((i / 5) % 5) - 2;
			const int cx = gx * stride;
			const int cz = gz * stride;
			CorpusChunk cc = makeCorpusChunk(gen, cx, cz);

			cc.center->generateMesh();
			const MeshBuildResult *m = ChunkStateProbe::pendingResult(*cc.center);
			CHECK(m != nullptr, "full mesh payload missing for seed " << seed << " at " << cx << "," << cz);
			if (!m)
				continue;
			const uint64_t hash = meshHash(*m);
			const size_t ov = resultOpaqueVerts(*m), oi = resultOpaqueIdx(*m);
			const size_t wv = resultWaterVerts(*m), wi = resultWaterIdx(*m);
			cc.center->generateLODMesh();
			const MeshBuildResult *lod = ChunkStateProbe::pendingResult(*cc.center);
			CHECK(lod != nullptr, "LOD payload missing for seed " << seed << " at " << cx << "," << cz);
			if (!lod)
				continue;
			// Publishing the LOD replaces the pending opaque result, so the
			// opaque payload was captured (sizes + hash) before that.
			++rows;
			std::cout << "HASH seed=" << seed << " chunk=(" << cx << "," << cz << ")"
					  << " opaque=" << ov << "/" << oi
					  << " water=" << wv << "/" << wi
					  << " lod=" << lod->opaqueVertices.size() << "/" << lod->opaqueIndices.size()
					  << " hash=0x" << std::hex << hash << std::dec
					  << " lodHash=0x" << std::hex << meshHash(*lod) << std::dec << "\n";
		}
	}

	// Edited/noisy corpus: terrain + random edits, one row per seed.
	for (const int seed : kSeeds)
	{
		TerrainGenerator gen(seed);
		CorpusChunk cc = makeCorpusChunk(gen, 0, 0);
		uint32_t rng = 0x9E3779B9u ^ static_cast<uint32_t>(seed);
		auto next = [&rng]
		{ rng = rng * 1664525u + 1013904223u; return rng; };
		const TextureType palette[] = {STONE, BRICKS, GLASS, WATER, OAK_LEAVES, DIRT, AIR};
		for (int i = 0; i < 600; ++i)
		{
			const int x = static_cast<int>(next() % CHUNK_SIZE);
			const int z = static_cast<int>(next() % CHUNK_SIZE);
			const int y = static_cast<int>(next() % CHUNK_HEIGHT);
			cc.center->setVoxel(x, y, z, palette[next() % std::size(palette)]);
		}
		cc.center->generateMesh();
		const MeshBuildResult *m = ChunkStateProbe::pendingResult(*cc.center);
		CHECK(m != nullptr, "edited mesh payload missing for seed " << seed);
		if (!m)
			continue;
		++rows;
		std::cout << "HASH seed=" << seed << " chunk=edited"
					  << " opaque=" << resultOpaqueVerts(*m) << "/" << resultOpaqueIdx(*m)
					  << " water=" << resultWaterVerts(*m) << "/" << resultWaterIdx(*m)
					  << " hash=0x" << std::hex << meshHash(*m) << std::dec << "\n";
	}
	CHECK(rows == std::size(kSeeds) * (static_cast<size_t>(chunks) + 1),
	      "hash corpus emitted " << rows << " rows instead of the full corpus");
	return testmain::exitCode();
}

// ---------------------------------------------------------------------------
// LOD side faces (issue #572).
// ---------------------------------------------------------------------------

// Unit faces of one stream, keyed by (axis * 2 + negative, cell). Also checks
// that every triangle winds toward its normal.
static std::map<std::array<int, 4>, uint32_t> lodUnitFaces(const std::vector<Vertex> &vertices,
														   const std::vector<uint32_t> &indices)
{
	std::map<std::array<int, 4>, uint32_t> faces;
	CHECK(indices.size() == vertices.size() / 4 * 6, "LOD quads own four vertices and six indices");
	for (size_t i = 0; i + 5 < indices.size(); i += 6)
	{
		const Vertex &first = vertices[indices[i]];
		const int normal = int(vNormal(first)), axis = normal / 2;
		glm::vec3 mn(1e9f), mx(-1e9f);
		for (size_t k = i; k < i + 6; ++k)
		{
			const glm::vec3 p = vertices[indices[k]].decodePosition();
			mn = glm::min(mn, p);
			mx = glm::max(mx, p);
		}
		for (size_t t = i; t < i + 6; t += 3)
		{
			const glm::vec3 a = vertices[indices[t]].decodePosition(), b = vertices[indices[t + 1]].decodePosition(),
							c = vertices[indices[t + 2]].decodePosition();
			CHECK(glm::cross(b - a, c - a)[axis] * (normal & 1 ? -1.f : 1.f) > 0.f, "LOD winding matches its normal");
		}
		CHECK(mn[axis] == mx[axis], "LOD quads are flat");
		glm::ivec3 lo(mn), hi(mx);
		if (!(normal & 1))
			--lo[axis];
		hi[axis] = lo[axis] + 1;
		for (int x = lo.x; x < hi.x; ++x)
			for (int y = lo.y; y < hi.y; ++y)
				for (int z = lo.z; z < hi.z; ++z)
					CHECK(faces.emplace(std::array<int, 4>{normal, x, y, z}, vTexture(first)).second,
						  "LOD faces do not overlap");
	}
	return faces;
}

struct LodFaces
{
	std::map<std::array<int, 4>, uint32_t> opaque, water;
};

static LodFaces buildLodFaces(Scene &s)
{
	MeshBuildResult *r = s.pool.acquire();
	s.chunk.buildLODMesh(*r, s.chunk.meshGeneration(), s.chunk.meshRevision());
	s.pool.finishBuild(r);
	LodFaces f{lodUnitFaces(r->opaqueVertices, r->opaqueIndices), lodUnitFaces(r->waterVertices, r->waterIndices)};
	s.pool.release(r);
	return f;
}

// Ground at `height` everywhere, neighbors included unless `borders` is false.
static void fillLodGround(Scene &s, int height, bool borders = true)
{
	const int lo = borders ? -1 : 0, hi = borders ? CHUNK_SIZE : CHUNK_SIZE - 1;
	for (int x = lo; x <= hi; ++x)
		for (int z = lo; z <= hi; ++z)
			for (int y = 0; y < height; ++y)
				s.chunk.setVoxel(x, y, z, STONE);
}

static void testLodSideFaces()
{
	using Key = std::array<int, 4>;
	const auto count = [](const auto &faces, auto &&match) {
		return std::count_if(faces.begin(), faces.end(), [&](const auto &f) { return match(f.first); });
	};
	{
		// Flat ground with known neighbors: tops only.
		Scene s;
		fillLodGround(s, 20);
		CHECK(buildLodFaces(s).opaque.size() == 256, "flat LOD ground has only top faces");

		// A cliff closes down to the lower columns, with side textures.
		for (int z = 0; z < CHUNK_SIZE; ++z)
			for (int y = 20; y < 40; ++y)
				s.chunk.setVoxel(5, y, z, y == 39 ? GRASS_TOP : DIRT);
		const LodFaces f = buildLodFaces(s);
		for (int z = 0; z < CHUNK_SIZE; ++z)
			for (int y = 20; y < 40; ++y)
				for (int normal : {0, 1})
				{
					const auto it = f.opaque.find(Key{normal, 5, y, z});
					CHECK(it != f.opaque.end() && it->second == uint32_t(y == 39 ? GRASS_SIDE : DIRT),
						  "LOD cliffs have textured sides");
				}
		CHECK(!f.opaque.count(Key{0, 5, 19, 3}), "LOD sides stop at the neighbor's top");
		// The ends of the ridge face lower neighbor chunks.
		CHECK(f.opaque.count(Key{5, 5, 30, 0}) && f.opaque.count(Key{4, 5, 30, 15}), "LOD sides cover chunk borders");
	}
	{
		// A cave is filled: no face below the surface.
		Scene s;
		fillLodGround(s, 40);
		for (int y = 10; y < 20; ++y)
			s.chunk.setVoxel(8, y, 8, AIR);
		CHECK(buildLodFaces(s).opaque.size() == 256, "LOD fills caves");
	}
	{
		// Unknown neighbors: a skirt of 16 blocks.
		Scene s;
		fillLodGround(s, 40, false);
		s.chunk.setVoxel(0, 39, 0, STONE);
		const LodFaces f = buildLodFaces(s);
		CHECK(f.opaque.size() == 256 + 4 * 16 * 16, "a missing neighbor gets a bounded skirt");
		CHECK(f.opaque.count(Key{1, 0, 24, 4}) && !f.opaque.count(Key{1, 0, 23, 4}), "the skirt is 16 blocks deep");
	}
	{
		// Canopy: real shape, open below, ground kept.
		Scene s;
		fillLodGround(s, 20);
		for (int x = 4; x <= 8; ++x)
			for (int z = 4; z <= 8; ++z)
				for (int y = 26; y < 28; ++y)
					s.chunk.setVoxel(x, y, z, OAK_LEAVES);
		for (int y = 20; y < 26; ++y)
			s.chunk.setVoxel(6, y, 6, OAK_LOG);
		const LodFaces f = buildLodFaces(s);
		CHECK(f.opaque.count(Key{1, 4, 26, 6}) && f.opaque.count(Key{3, 4, 26, 6}), "a LOD canopy has sides and an underside");
		CHECK(!f.opaque.count(Key{1, 4, 25, 6}), "a LOD canopy is not a pillar");
		CHECK(f.opaque.count(Key{2, 4, 19, 6}), "the ground below a LOD canopy is kept");
		CHECK(f.opaque.count(Key{0, 6, 22, 6}) && f.opaque.at(Key{0, 6, 22, 6}) == uint32_t(OAK_LOG), "LOD trunks have sides");
	}
	{
		// Water: surface, bed, and a side only above a lower known neighbor.
		Scene s;
		fillLodGround(s, 10);
		for (int x = -1; x <= CHUNK_SIZE; ++x)
			for (int z = -1; z <= CHUNK_SIZE; ++z)
				for (int y = 10; y < 14; ++y)
					s.chunk.setVoxel(x, y, z, WATER);
		LodFaces f = buildLodFaces(s);
		CHECK(f.water.size() == 256 && f.opaque.size() == 256, "LOD water has a surface and a bed, and no walls");
		for (int y = 10; y < 14; ++y)
			s.chunk.setVoxel(7, y, 7, AIR);
		f = buildLodFaces(s);
		CHECK(count(f.water, [](const Key &k) { return k[0] != 2; }) == 4 * 4, "LOD water has sides next to a dry column");
	}
	{
		// A full mesh next door can have an opening the LOD fills: the border
		// face behind it is kept.
		Scene s;
		fillLodGround(s, 40);
		for (int y = 26; y < 30; ++y)
			s.chunk.setVoxel(-1, y, 5, AIR);
		CHECK(buildLodFaces(s).opaque.count(Key{1, 0, 27, 5}), "LOD closes behind openings of a full neighbor");
	}
}

static double percentile(std::vector<double> &v, double p)
{
	if (v.empty())
		return 0.0;
	std::sort(v.begin(), v.end());
	const size_t idx = std::min(v.size() - 1,
								static_cast<size_t>(p * (v.size() - 1) + 0.5));
	return v[idx];
}

static int runBenchCorpus(int argc, char **argv)
{
	const int chunks = (argc > 2) ? std::max(1, std::atoi(argv[2])) : 12;
	const int stride = (argc > 3) ? std::max(2, std::atoi(argv[3])) : 97;
	const int repeats = (argc > 4) ? std::max(1, std::atoi(argv[4])) : 1;
	constexpr int kSeeds[] = {1337, 4242, 9001};

	telemetry::registry().beginCapture();
	MeshResultPool pool;
	std::vector<double> meshMs, lodMs;
	size_t lodIndices = 0;
	for (const int seed : kSeeds)
	{
		TerrainGenerator gen(seed);
		std::vector<double> perSeed;
		for (int i = 0; i < chunks; ++i)
		{
			const int gx = (i % 5) - 2;
			const int gz = ((i / 5) % 5) - 2;
			CorpusChunk cc = makeCorpusChunk(gen, gx * stride, gz * stride, true);
			const WorldChunk &record = *cc.center->worldChunk();
			int undergroundAir = 0;
			for (int z = 0; z < CHUNK_SIZE; ++z)
				for (int x = 0; x < CHUNK_SIZE; ++x)
				{
					const int height = record.heightMap()[x + z * CHUNK_SIZE];
					for (int y = std::max(1, height - 64); y <= height - 12; ++y)
						undergroundAir += cc.center->getVoxel(x, y, z).type == AIR;
				}

			std::vector<double> chunkMs;
			size_t vertices = 0, indices = 0;
			for (int repeat = 0; repeat < repeats; ++repeat)
			{
				MeshBuildResult *r = pool.acquire();
				const auto t0 = std::chrono::steady_clock::now();
				cc.center->buildMesh(*r, cc.center->meshGeneration(), cc.center->meshRevision());
				const auto t1 = std::chrono::steady_clock::now();
				vertices = totalOpaqueVertices(*r) + totalWaterVertices(*r);
				indices = totalOpaqueIndices(*r) + totalWaterIndices(*r);
				pool.finishBuild(r);
				pool.release(r);
				const double ms = std::chrono::duration<double, std::milli>(t1 - t0).count();
				chunkMs.push_back(ms);
				perSeed.push_back(ms);
				meshMs.push_back(ms);

				r = pool.acquire();
				const auto lod0 = std::chrono::steady_clock::now();
				cc.center->buildLODMesh(*r, cc.center->meshGeneration(), cc.center->meshRevision());
				lodMs.push_back(std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - lod0).count());
				if (repeat == 0)
					lodIndices += r->opaqueIndices.size() + r->waterIndices.size();
				pool.finishBuild(r);
				pool.release(r);
			}
			std::cout << "MESHCHUNK seed=" << seed << " x=" << gx * stride << " z=" << gz * stride
			          << " undergroundAir=" << undergroundAir << " vertices=" << vertices
			          << " indices=" << indices << " median=" << percentile(chunkMs, 0.5) << " ms\n";
		}
		std::cout << "MESH seed=" << seed << " median=" << percentile(perSeed, 0.5)
				  << " ms p95=" << percentile(perSeed, 0.95) << " ms\n";
	}

	std::cout << "LOD median=" << percentile(lodMs, 0.5) << " ms p95=" << percentile(lodMs, 0.95)
			  << " ms triangles/chunk=" << lodIndices / 3 / (size_t(chunks) * std::size(kSeeds)) << "\n";
	const telemetry::Snapshot snap = telemetry::registry().snapshot();
	std::cout << "STAGES";
	for (size_t s = 0; s < telemetry::StageCount; ++s)
	{
		const double calls = snap.stageCalls[telemetry::MeshFamily][s]
								 ? static_cast<double>(snap.stageCalls[telemetry::MeshFamily][s])
								 : 1.0;
		std::cout << " " << telemetry::stageNames[s] << "="
				  << (static_cast<double>(snap.stageNs[telemetry::MeshFamily][s]) / calls / 1000.0) << "us"
				  << "(n=" << snap.stageCalls[telemetry::MeshFamily][s] << ")";
	}
	std::cout << "\nMESH overall median=" << percentile(meshMs, 0.5)
			  << " ms p95=" << percentile(meshMs, 0.95) << " ms over " << meshMs.size()
			  << " builds\n";
	return meshMs.empty() ? 1 : 0;
}


// ---------------------------------------------------------------------------
// Edit benchmark (issue #107 validation): section-selective rebuilds vs
// whole-chunk rebuilds across the issue's edit scenarios.
// ---------------------------------------------------------------------------

struct EditBenchRow
{
	std::string scenario;
	double sectionMs{0};
	double fullMs{0};
	int sectionsRebuilt{0};
	size_t sectionStagedBytes{0};
	size_t fullBytes{0};
};

static size_t maskedPayloadBytes(const MeshBuildResult &r, uint16_t mask)
{
	size_t bytes = 0;
	for (int s = 0; s < kChunkSectionCount; ++s)
	{
		if (((mask >> s) & 1u) == 0)
			continue;
		const SectionMeshPayload &p = r.sections[static_cast<size_t>(s)];
		bytes += p.opaqueVertices.size() * sizeof(Vertex);
		bytes += p.opaqueIndices.size() * sizeof(uint32_t);
		bytes += p.waterVertices.size() * sizeof(Vertex);
		bytes += p.waterIndices.size() * sizeof(uint32_t);
	}
	return bytes;
}

static size_t totalPayloadBytes(const MeshBuildResult &r)
{
	return maskedPayloadBytes(r, kAllSectionMask);
}

static double medianOf(std::vector<double> &v)
{
	if (v.empty())
		return 0.0;
	std::sort(v.begin(), v.end());
	return v[v.size() / 2];
}

// Applies `edit` to the chunk (+ mirror for border edits), builds ONLY the
// dirty sections (repeat runs for a stable median), then a full rebuild.
static EditBenchRow measureEdit(const std::string &name, Chunk &chunk,
								const std::function<void()> &edit, int repeatBuilds)
{
	EditBenchRow row;
	row.scenario = name;

	chunk.takeDirtySections();
	edit();
	const uint16_t mask = chunk.takeDirtySections();
	row.sectionsRebuilt = 0;
	for (int s = 0; s < kChunkSectionCount; ++s)
		if ((mask >> s) & 1u)
			++row.sectionsRebuilt;

	MeshResultPool *pool = chunk.getMeshResultPool();
	MeshBuildResult *r = pool->acquire();

	// Section-selective rebuild timing (first build warms the workspace).
	std::vector<double> sectionMs;
	for (int i = 0; i < repeatBuilds; ++i)
	{
		const auto t0 = std::chrono::steady_clock::now();
		chunk.buildMesh(*r, chunk.meshGeneration(), chunk.meshRevision(), mask);
		const auto t1 = std::chrono::steady_clock::now();
		pool->finishBuild(r);
		sectionMs.push_back(std::chrono::duration<double, std::milli>(t1 - t0).count());
		if (i == 0)
			row.sectionStagedBytes = maskedPayloadBytes(*r, mask);
	}
	row.sectionMs = medianOf(sectionMs);

	// Whole-chunk rebuild timing on the same content.
	std::vector<double> fullMs;
	for (int i = 0; i < repeatBuilds; ++i)
	{
		const auto t0 = std::chrono::steady_clock::now();
		chunk.buildMesh(*r, chunk.meshGeneration(), chunk.meshRevision());
		const auto t1 = std::chrono::steady_clock::now();
		pool->finishBuild(r);
		fullMs.push_back(std::chrono::duration<double, std::milli>(t1 - t0).count());
		if (i == 0)
			row.fullBytes = totalPayloadBytes(*r);
	}
	row.fullMs = medianOf(fullMs);

	pool->release(r);
	return row;
}

static int runEditBench(int argc, char **argv)
{
	const int repeatBuilds = (argc > 2) ? std::max(1, std::atoi(argv[2])) : 5;
	MeshResultPool pool;

	// Initial generation throughput: full builds over generated chunks.
	{
		TerrainGenerator gen(1337);
		std::vector<double> genMs;
		CorpusChunk scene = makeCorpusChunk(gen, 0, 0, true, &pool);
		Chunk &warm = *scene.center;
		for (int i = 0; i < 8; ++i)
		{
			MeshBuildResult *r = pool.acquire();
			const auto t0 = std::chrono::steady_clock::now();
			warm.buildMesh(*r, warm.meshGeneration(), warm.meshRevision());
			const auto t1 = std::chrono::steady_clock::now();
			pool.finishBuild(r);
			pool.release(r);
			genMs.push_back(std::chrono::duration<double, std::milli>(t1 - t0).count());
		}
		std::cout << "EDITBENCH initial full build: median=" << medianOf(genMs)
				  << " ms over " << genMs.size() << " builds\n";
	}

	TerrainGenerator gen(1337);
	CorpusChunk scene = makeCorpusChunk(gen, 0, 0, true, &pool);
	Chunk &chunk = *scene.center;
	Chunk &west = *scene.west;

	// Warm the workspace once.
	{
		MeshBuildResult *r = pool.acquire();
		chunk.buildMesh(*r, chunk.meshGeneration(), chunk.meshRevision());
		pool.finishBuild(r);
		pool.release(r);
	}

	std::vector<EditBenchRow> rows;

	// 2. one edit in the middle of a section: place a block on the surface.
	{
		int surfaceY = -1;
		for (int y = CHUNK_HEIGHT - 2; y > 0; --y)
			if (chunk.getVoxel(8, y, 8).type != static_cast<uint8_t>(AIR) &&
					chunk.getVoxel(8, y + 1, 8).type == static_cast<uint8_t>(AIR))
			{
				surfaceY = y;
				break;
			}
		const int py = surfaceY + 1;
		rows.push_back(measureEdit(
			"mid-section place @(" + std::to_string(8) + "," + std::to_string(py) + ",8)",
			chunk, [&chunk, py]
			{ chunk.setVoxel(8, py, 8, BRICKS); }, repeatBuilds));
		chunk.takeDirtySections();
		chunk.setVoxel(8, py, 8, AIR); // revert
		chunk.takeDirtySections();
	}

	// 3. one edit at the y=15/16 boundary: place at the first layer of a
	// section on top of solid ground.
	{
		int boundaryY = -1;
		for (int y = 96; y > 16; y -= 16)
			if (chunk.getVoxel(4, y, 4).type != static_cast<uint8_t>(AIR))
			{
				boundaryY = y;
				break;
			}
		if (boundaryY > 0)
		{
			rows.push_back(measureEdit(
				"y-boundary place @(4," + std::to_string(boundaryY) + ",4)",
				chunk, [&chunk, boundaryY]
				{ chunk.setVoxel(4, boundaryY, 4, BRICKS); }, repeatBuilds));
			chunk.takeDirtySections();
			chunk.setVoxel(4, boundaryY, 4, AIR);
			chunk.takeDirtySections();
		}
	}

	// 4. one edit at the x/z chunk border: x=0 mirrors into the west
	// neighbor's border strip.
	{
		int surfaceY = -1;
		for (int y = CHUNK_HEIGHT - 2; y > 0; --y)
			if (chunk.getVoxel(0, y, 9).type != static_cast<uint8_t>(AIR) &&
					chunk.getVoxel(0, y + 1, 9).type == static_cast<uint8_t>(AIR))
			{
				surfaceY = y;
				break;
			}
		const int py = surfaceY + 1;
		rows.push_back(measureEdit(
			"chunk-border place @(0," + std::to_string(py) + ",9) + mirror",
			chunk, [&chunk, &west, py]
			{
				chunk.setVoxel(0, py, 9, BRICKS);
				west.setVoxel(CHUNK_SIZE, py, 9, BRICKS); // mirror write
			}, repeatBuilds));
		chunk.takeDirtySections();
		west.takeDirtySections();
		chunk.setVoxel(0, py, 9, AIR);
		west.setVoxel(CHUNK_SIZE, py, 9, AIR);
		chunk.takeDirtySections();
		west.takeDirtySections();
	}

	// 5. burst of edits in one section: 24 place/delete pairs at y=40.
	{
		rows.push_back(measureEdit(
			"burst 24 edits in section 2",
			chunk, [&chunk]
			{
				for (int i = 0; i < 12; ++i)
				{
					chunk.setVoxel(i, 40, i, BRICKS);
					chunk.setVoxel(i + 1, 41, i + 1, BRICKS);
				}
			}, repeatBuilds));
		chunk.takeDirtySections();
		for (int i = 0; i < 12; ++i)
		{
			chunk.setVoxel(i, 40, i, AIR);
			chunk.setVoxel(i + 1, 41, i + 1, AIR);
		}
		chunk.takeDirtySections();
	}

	// 6. edits distributed across many sections.
	{
		rows.push_back(measureEdit(
			"16 edits spread over 8 sections",
			chunk, [&chunk]
			{
				for (int s = 0; s < 8; ++s)
				{
					chunk.setVoxel(2 + s, s * 16 + 5, 2, BRICKS);
					chunk.setVoxel(13 - s, s * 16 + 9, 13, BRICKS);
				}
			}, repeatBuilds));
		chunk.takeDirtySections();
		for (int s = 0; s < 8; ++s)
		{
			chunk.setVoxel(2 + s, s * 16 + 5, 2, AIR);
			chunk.setVoxel(13 - s, s * 16 + 9, 13, AIR);
		}
		chunk.takeDirtySections();
	}

	std::cout << "EDITBENCH scenario | section ms | full ms | sections | staged KiB | full KiB\n";
	for (const EditBenchRow &r : rows)
	{
		std::cout << "EDITBENCH " << r.scenario << " | " << r.sectionMs << " | "
				  << r.fullMs << " | " << r.sectionsRebuilt << " | "
				  << (r.sectionStagedBytes / 1024.0) << " | "
				  << (r.fullBytes / 1024.0) << "\n";
	}
	return 0;
}

// ---------------------------------------------------------------------------

static void testSmallPlantGeometry()
{
    for (const auto type : {SHORT_GRASS, FERN, WILDFLOWER, DRY_SHRUB, SEAGRASS, LILY_PAD})
    {
        Scene s(glm::vec3(-16.f, 0.f, -32.f));
        // Plant on the first cell of a section: the section beneath still
        // owns and emits the support's entire top face.
        s.chunk.setVoxel(0, 15, 0, STONE);
        s.chunk.setVoxel(0, 16, 0, type);
        auto *r = s.pool.acquire();
        s.chunk.buildMesh(*r, s.chunk.meshGeneration(), s.chunk.meshRevision());
        s.pool.finishBuild(r);
        CHECK(r->sections[0].opaqueVertices.size() == 24, "plant does not hide the support cube");
        const auto &p = r->sections[1];
        const size_t quads = type == LILY_PAD ? 1u : 2u;
        CHECK(p.opaqueVertices.size() == quads * 4 && p.opaqueIndices.size() == quads * 12,
              "small plants emit only explicit double-sided planes");
        if (blockContainedMedium(type) == BlockMedium::None)
        {
            CHECK(p.waterVertices.empty(), "dry plants do not emit water stream");
        }
        else
        {
            CHECK(!p.waterVertices.empty(), "water-containing detail preserves water stream");
        }
        for (const auto &v : p.opaqueVertices)
        {
            const auto local = v.decodePosition();
            CHECK(local.x >= 0.f && local.x <= 1.f && local.z >= 0.f && local.z <= 1.f,
                  "detail geometry remains inside its owning column");
            CHECK(local.y >= 16.f && local.y < 17.f, "detail remains in its owning section");
            CHECK(vTexture(v) == static_cast<uint32_t>(type), "detail keeps its atlas layer");
            CHECK(vNormal(v) == 2u, "detail quads use the stylized upward lighting normal");
            CHECK(vBiome(v) == blockUsesGrassTint(type), "only grayscale plants receive grass tint");
        }
        for (uint32_t index : p.opaqueIndices)
            CHECK(index < p.opaqueVertices.size(), "detail indices are section local");
        for (size_t q = 0; q < quads; ++q)
            CHECK(p.opaqueIndices[q * 12] == p.opaqueIndices[q * 12 + 8] &&
                  p.opaqueIndices[q * 12 + 2] == p.opaqueIndices[q * 12 + 6],
                  "back triangles reverse the front winding");
        s.pool.release(r);
        r = s.pool.acquire();
        s.chunk.buildLODMesh(*r, s.chunk.meshGeneration(), s.chunk.meshRevision());
        s.pool.finishBuild(r);
        if (blockContainedMedium(type) == BlockMedium::None)
        {
            for (const auto &v : r->opaqueVertices)
                CHECK(vTexture(v) == STONE && v.decodePosition().y <= 16.f, "LOD omits the plant and preserves its support");
        }
        else
        {
            for (const auto &v : r->opaqueVertices)
                CHECK(vTexture(v) == STONE, "LOD omits detail geometry for underwater plant");
            CHECK(!r->waterVertices.empty(), "LOD preserves water volume for underwater plant");
            for (const auto &v : r->waterVertices)
                CHECK(vTexture(v) == WATER && v.decodePosition().y == 17.f, "LOD water top quad sits at top of water cell");
        }
        s.pool.release(r);
    }
}

static void testWaterWithEmbeddedDetails()
{
    // 1. Water continuity inside one chunk (issue #120 regression):
    // Scene A: solid volume of WATER (4x4x3, from x=2..5, y=4..6, z=2..5) on a STONE base (y=3)
    // Scene B: identical volume, but with (3, 5, 3) and (4, 6, 4) replaced by SEAGRASS.
    // (3, 5, 3) is an interior submerged cell; (4, 6, 4) is on the water surface.
    Scene sA, sB;
    for (int x = 2; x <= 5; ++x)
        for (int z = 2; z <= 5; ++z)
        {
            sA.chunk.setVoxel(x, 3, z, STONE);
            sB.chunk.setVoxel(x, 3, z, STONE);
            for (int y = 4; y <= 6; ++y)
            {
                sA.chunk.setVoxel(x, y, z, WATER);
                sB.chunk.setVoxel(x, y, z, WATER);
            }
        }
    sB.chunk.setVoxel(3, 5, 3, SEAGRASS); // interior underwater detail
    sB.chunk.setVoxel(4, 6, 4, SEAGRASS); // surface underwater detail

    auto *rA = sA.pool.acquire();
    auto *rB = sB.pool.acquire();
    sA.chunk.buildMesh(*rA, sA.chunk.meshGeneration(), sA.chunk.meshRevision());
    sB.chunk.buildMesh(*rB, sB.chunk.meshGeneration(), sB.chunk.meshRevision());
    sA.pool.finishBuild(rA);
    sB.pool.finishBuild(rB);

    // Fluid mesh representing the surrounding water volume must be equivalent at cell boundaries
    CHECK(totalWaterVertices(*rA) == totalWaterVertices(*rB),
          "water continuity: fluid vertices count identical between pure water and water+seagrass");
    CHECK(totalWaterIndices(*rA) == totalWaterIndices(*rB),
          "water continuity: fluid indices count identical between pure water and water+seagrass");

    // Scene B additionally contains only the detail geometry (2 seagrass * 2 cross quads * 4 verts = 16 verts)
    size_t opaqueA = 0, opaqueB = 0;
    for (const auto &sec : rA->sections) opaqueA += sec.opaqueVertices.size();
    for (const auto &sec : rB->sections) opaqueB += sec.opaqueVertices.size();
    CHECK(opaqueB == opaqueA + 16, "scene with seagrass additionally contains only the detail geometry");

    // 2. Section boundary continuity (y=15 / y=16 across section 0 and 1)
    // Scene C: water column crossing section boundary (y=14..17)
    // Scene D: same column with y=15 (top of section 0) replaced by SEAGRASS
    // Scene E: same column with y=16 (bottom of section 1) replaced by SEAGRASS
    Scene sC, sD, sE;
    for (int y = 14; y <= 17; ++y)
    {
        sC.chunk.setVoxel(4, y, 4, WATER);
        sD.chunk.setVoxel(4, y, 4, WATER);
        sE.chunk.setVoxel(4, y, 4, WATER);
    }
    sD.chunk.setVoxel(4, 15, 4, SEAGRASS);
    sE.chunk.setVoxel(4, 16, 4, SEAGRASS);

    auto *rC = sC.pool.acquire();
    auto *rD = sD.pool.acquire();
    auto *rE = sE.pool.acquire();
    sC.chunk.buildMesh(*rC, sC.chunk.meshGeneration(), sC.chunk.meshRevision());
    sD.chunk.buildMesh(*rD, sD.chunk.meshGeneration(), sD.chunk.meshRevision());
    sE.chunk.buildMesh(*rE, sE.chunk.meshGeneration(), sE.chunk.meshRevision());
    sC.pool.finishBuild(rC);
    sD.pool.finishBuild(rD);
    sE.pool.finishBuild(rE);

    // Fluid mesh at section boundaries must remain equivalent (no spurious internal water faces)
    CHECK(totalWaterVertices(*rC) == totalWaterVertices(*rD), "section seam water vertices equal (y=15 detail)");
    CHECK(totalWaterIndices(*rC) == totalWaterIndices(*rD), "section seam water indices equal (y=15 detail)");
    CHECK(totalWaterVertices(*rC) == totalWaterVertices(*rE), "section seam water vertices equal (y=16 detail)");
    CHECK(totalWaterIndices(*rC) == totalWaterIndices(*rE), "section seam water indices equal (y=16 detail)");

    // 3. Chunk X/Z border continuity
    // Water slab bordering chunk edge at x=15 and x=16 (border shell)
    Scene sBorderRef, sBorderDetail;

    for (int z = 4; z <= 7; ++z)
    {
        for (int y = 4; y <= 6; ++y)
        {
            sBorderRef.chunk.setVoxel(14, y, z, WATER);
            sBorderRef.chunk.setVoxel(15, y, z, WATER);
            sBorderDetail.chunk.setVoxel(14, y, z, WATER);
            // Replace x=15 with SEAGRASS on border
            sBorderDetail.chunk.setVoxel(15, y, z, (z == 5) ? SEAGRASS : WATER);

            // East neighbor provides border shell at x=16
            sBorderRef.chunk.setVoxel(16, y, z, WATER);
            sBorderDetail.chunk.setVoxel(16, y, z, WATER);
        }
    }

    auto *rBorderRef = sBorderRef.pool.acquire();
    auto *rBorderDetail = sBorderDetail.pool.acquire();
    sBorderRef.chunk.buildMesh(*rBorderRef, sBorderRef.chunk.meshGeneration(), sBorderRef.chunk.meshRevision());
    sBorderDetail.chunk.buildMesh(*rBorderDetail, sBorderDetail.chunk.meshGeneration(), sBorderDetail.chunk.meshRevision());
    sBorderRef.pool.finishBuild(rBorderRef);
    sBorderDetail.pool.finishBuild(rBorderDetail);

    CHECK(totalWaterVertices(*rBorderRef) == totalWaterVertices(*rBorderDetail),
          "chunk border water vertices equal with border seagrass");
    CHECK(totalWaterIndices(*rBorderRef) == totalWaterIndices(*rBorderDetail),
          "chunk border water indices equal with border seagrass");

    // 4. LOD behavior
    // Omitting detail geometry must preserve the water volume
    auto *rLodA = sA.pool.acquire();
    auto *rLodB = sB.pool.acquire();
    sA.chunk.buildLODMesh(*rLodA, sA.chunk.meshGeneration(), sA.chunk.meshRevision());
    sB.chunk.buildLODMesh(*rLodB, sB.chunk.meshGeneration(), sB.chunk.meshRevision());
    sA.pool.finishBuild(rLodA);
    sB.pool.finishBuild(rLodB);

    CHECK(rLodA->waterVertices.size() == rLodB->waterVertices.size(),
          "LOD water vertices match between pure water and water+seagrass");
    CHECK(rLodA->waterIndices.size() == rLodB->waterIndices.size(),
          "LOD water indices match between pure water and water+seagrass");
    CHECK(rLodA->opaqueVertices == rLodB->opaqueVertices, "LOD omits small detail geometry");

    // Clean up acquired results
    sA.pool.release(rA);
    sB.pool.release(rB);
    sC.pool.release(rC);
    sD.pool.release(rD);
    sE.pool.release(rE);
    sBorderRef.pool.release(rBorderRef);
    sBorderDetail.pool.release(rBorderDetail);
    sA.pool.release(rLodA);
    sB.pool.release(rLodB);
}

static void testWaterFilledKelpVariants()
{
	// Issue #120 review: the three water-containing details must behave
	// identically to plain WATER for the fluid mesher, while keeping their
	// own geometry. Stronger than count equality: the water vertex/index
	// vectors must be exactly equal (packedPos, packedData, UV, biome,
	// indices) between the reference and the variant scene.
	const TextureType details[] = {SEAGRASS, KELP, KELP_TOP};

	auto buildVolume = [](TextureType detail, int detailY, MeshBuildResult **outResult) -> Scene *
	{
		auto *s = new Scene();
		for (int x = 2; x <= 5; ++x)
			for (int z = 2; z <= 5; ++z)
			{
				s->chunk.setVoxel(x, 3, z, STONE);
				for (int y = 4; y <= 6; ++y)
					s->chunk.setVoxel(x, y, z, WATER);
			}
		if (detail != AIR)
			s->chunk.setVoxel(3, detailY, 3, detail);
		MeshBuildResult *r = s->pool.acquire();
		s->chunk.buildMesh(*r, s->chunk.meshGeneration(), s->chunk.meshRevision());
		s->pool.finishBuild(r);
		*outResult = r;
		return s;
	};

	auto sameWaterMesh = [](const MeshBuildResult &a, const MeshBuildResult &b) {
		for (size_t s = 0; s < a.sections.size(); ++s)
		{
			if (a.sections[s].waterVertices != b.sections[s].waterVertices)
				return false;
			if (a.sections[s].waterIndices != b.sections[s].waterIndices)
				return false;
		}
		return true;
	};

	// A) interior detail vs plain water, per detail type: exact fluid mesh.
	for (TextureType detail : details)
	{
		MeshBuildResult *rRef = nullptr, *rVar = nullptr;
		Scene *sRef = buildVolume(AIR, 5, &rRef);
		Scene *sVar = buildVolume(detail, 5, &rVar);
		CHECK(sameWaterMesh(*rRef, *rVar),
			  "water-filled variants: interior detail keeps the exact fluid mesh");
		sRef->pool.release(rRef);
		sVar->pool.release(rVar);
		delete sRef;
		delete sVar;
	}

	// B) surface detail (KELP_TOP is the natural top-of-column block): the
	// water top surface must be identical to the plain-water surface.
	{
		MeshBuildResult *rRef = nullptr, *rTop = nullptr;
		Scene *sRef = buildVolume(AIR, 6, &rRef);
		Scene *sTop = buildVolume(KELP_TOP, 6, &rTop);
		CHECK(sameWaterMesh(*rRef, *rTop),
			  "water-filled variants: KELP_TOP at the surface keeps the exact fluid surface");
		sRef->pool.release(rRef);
		sTop->pool.release(rTop);
		delete sRef;
		delete sTop;
	}

	// C) section seam (y=15/16) with KELP: the water mesh must stay identical
	// to the plain column.
	{
		auto buildColumn = [](TextureType detail, int detailY, MeshBuildResult **outResult) -> Scene *
		{
			auto *s = new Scene();
			for (int y = 14; y <= 17; ++y)
				s->chunk.setVoxel(4, y, 4, WATER);
			if (detail != AIR)
				s->chunk.setVoxel(4, detailY, 4, detail);
			MeshBuildResult *r = s->pool.acquire();
			s->chunk.buildMesh(*r, s->chunk.meshGeneration(), s->chunk.meshRevision());
			s->pool.finishBuild(r);
			*outResult = r;
			return s;
		};
		MeshBuildResult *rCol = nullptr, *rKelp = nullptr;
		Scene *sCol = buildColumn(AIR, 0, &rCol);
		Scene *sKelp = buildColumn(KELP, 15, &rKelp);
		CHECK(sameWaterMesh(*rCol, *rKelp),
			  "water-filled variants: KELP on the y=15/16 seam keeps the exact fluid mesh");
		sCol->pool.release(rCol);
		sKelp->pool.release(rKelp);
		delete sCol;
		delete sKelp;
	}

	// D) chunk border: KELP at x=15, neighbor shell at x=16 - no extra
	// internal water face compared to the border-plain reference.
	{
		Scene sRef, sDetail;
		for (int y = 4; y <= 6; ++y)
			for (int z = 2; z <= 5; ++z)
			{
				sRef.chunk.setVoxel(15, y, z, WATER);
				sDetail.chunk.setVoxel(15, y, z, WATER);
			}
		sDetail.chunk.setVoxel(15, 5, 3, KELP);
		MeshBuildResult *rRef = sRef.pool.acquire();
		MeshBuildResult *rDet = sDetail.pool.acquire();
		sRef.chunk.buildMesh(*rRef, sRef.chunk.meshGeneration(), sRef.chunk.meshRevision());
		sDetail.chunk.buildMesh(*rDet, sDetail.chunk.meshGeneration(), sDetail.chunk.meshRevision());
		sRef.pool.finishBuild(rRef);
		sDetail.pool.finishBuild(rDet);
		CHECK(sameWaterMesh(*rRef, *rDet),
			  "water-filled variants: KELP at the chunk border keeps the exact fluid mesh");
		sRef.pool.release(rRef);
		sDetail.pool.release(rDet);
	}

	// E) LOD: KELP_TOP at the top of the column must preserve the water
	// surface while omitting the detail geometry.
	{
		MeshBuildResult *rRef = nullptr, *rTop = nullptr;
		Scene *sRef = buildVolume(AIR, 6, &rRef);
		Scene *sTop = buildVolume(KELP_TOP, 6, &rTop);
		MeshBuildResult *lodRef = sRef->pool.acquire();
		MeshBuildResult *lodTop = sTop->pool.acquire();
		sRef->chunk.buildLODMesh(*lodRef, sRef->chunk.meshGeneration(), sRef->chunk.meshRevision());
		sTop->chunk.buildLODMesh(*lodTop, sTop->chunk.meshGeneration(), sTop->chunk.meshRevision());
		sRef->pool.finishBuild(lodRef);
		sTop->pool.finishBuild(lodTop);
		CHECK(lodRef->waterVertices == lodTop->waterVertices &&
				  lodRef->waterIndices == lodTop->waterIndices,
			  "water-filled variants: LOD keeps the exact water surface under KELP_TOP");
		CHECK(lodRef->opaqueVertices == lodTop->opaqueVertices,
			  "water-filled variants: LOD omits the KELP_TOP detail geometry");
		sRef->pool.release(lodRef);
		sTop->pool.release(lodTop);
		delete sRef;
		delete sTop;
	}

	// F) KELP geometry non-regression: the current representation is cross
	// quads (NOT a cube) - a lone KELP still emits its own detail quads.
	{
		CHECK(blockShape(KELP) == BlockShape::Cross,
			  "kelp geometry contract: KELP renders as a cross detail");
		CHECK(blockShape(KELP_TOP) == BlockShape::Cross,
			  "kelp geometry contract: KELP_TOP renders as a cross detail");
		CHECK(blockContainsWater(KELP) && blockContainsWater(KELP_TOP),
			  "kelp geometry contract: kelp still holds water");
		MeshBuildResult *r = nullptr;
		Scene *s = buildVolume(AIR, 0, &r);
		s->chunk.setVoxel(3, 7, 3, KELP); // lone kelp cell above the water
		MeshBuildResult *r2 = s->pool.acquire();
		s->chunk.buildMesh(*r2, s->chunk.meshGeneration(), s->chunk.meshRevision());
		s->pool.finishBuild(r2);
		size_t kelpVertices = 0;
		for (const auto &sec : r2->sections)
			for (const auto &v : sec.opaqueVertices)
			{
				if (vTexture(v) == KELP)
					++kelpVertices;
			}
		CHECK(kelpVertices > 0, "kelp geometry contract: lone KELP still emits its quads");
		s->pool.release(r2);
		s->pool.release(r);
		delete s;
	}
}

static void testIsolatedWaterVoxel()
{
	// Issue #120 review P1: a lone WATER voxel in the middle of the chunk
	// must emit exactly its six faces. The -X/-Z faces go through the
	// in-grid openness branch (unlike border faces), so this catches a
	// fluid-neighbor rule that drops the faces against AIR on the -q side.
	Scene s;
	s.chunk.setVoxel(8, 8, 8, WATER);
	BuiltMesh m = buildWithMetadataBounds(s.chunk, s.pool);
	CHECK(totalWaterVertices(*m.result) == 24 && totalWaterIndices(*m.result) == 36,
		  "lone water voxel: 6 quads (24 verts, 36 indices)");
	const glm::ivec3 mnByNormal[6] = {
		{9, 8, 8}, // +X
		{8, 8, 8}, // -X
		{8, 9, 8}, // +Y
		{8, 8, 8}, // -Y
		{8, 8, 9}, // +Z
		{8, 8, 8}, // -Z
	};
	for (int normalIdx = 0; normalIdx < 6; ++normalIdx)
	{
		const QuadView *q = findQuad(m.water, normalIdx, WATER, mnByNormal[normalIdx]);
		CHECK(q != nullptr, "lone water voxel: one face per normal direction");
		if (q)
		{
			// A face quad is a 1x1 tile: unit extent on the two tangent axes,
			// zero extent on the normal axis (mx is exclusive).
			const int dx = q->mx.x - q->mn.x;
			const int dy = q->mx.y - q->mn.y;
			const int dz = q->mx.z - q->mn.z;
			const bool single = (normalIdx < 2) ? (dx == 0 && dy == 1 && dz == 1)
			                    : (normalIdx < 4) ? (dx == 1 && dy == 0 && dz == 1)
			                                      : (dx == 1 && dy == 1 && dz == 0);
			CHECK(single, "lone water voxel: face is single-cell sized");
		}
	}
	CHECK(m.opaque.empty(), "lone water voxel: no opaque geometry");
	m.release();
}

static void testWaterSeamPartialVsFull()
{
	// Issue #120 review P1: fluid quads spanning the y=15/16 section seam
	// must be emitted by exactly one section and stay inside its Y span -
	// the partial (metadata-bounds) build must compose into the full build
	// byte for byte, and no fluid quad may cross a section boundary.
	Scene s;
	for (int x = 4; x <= 7; ++x)
		for (int z = 4; z <= 7; ++z)
			for (int y = 10; y <= 21; ++y)
				s.chunk.setVoxel(x, y, z, WATER);
	BuiltMesh meta = buildWithMetadataBounds(s.chunk, s.pool);
	BuiltMesh full = buildForcedFullRange(s.chunk, s.pool);
	expectIdentical(meta, full, "water seam: metadata-bounds build matches forced full range");
	for (const QuadView &q : meta.water)
		CHECK((q.mn.y / 16) == ((q.mx.y - 1) / 16),
			  "water seam: no fluid quad crosses a section boundary");
	CHECK(!meta.water.empty(), "water seam: fluid geometry present");
	meta.release();
	full.release();
}

int main(int argc, char **argv)
{
	if (argc > 1 && std::strcmp(argv[1], "--hash-corpus") == 0)
		return runHashCorpus(argc, argv);
	if (argc > 1 && std::strcmp(argv[1], "--bench-corpus") == 0)
		return runBenchCorpus(argc, argv);
	if (argc > 1 && std::strcmp(argv[1], "--edit-bench") == 0)
		return runEditBench(argc, argv);

    testSmallPlantGeometry();
    testWaterWithEmbeddedDetails();
    testWaterFilledKelpVariants();
    testIsolatedWaterVoxel();
    testWaterSeamPartialVsFull();
	testUniformSlabMerges();
	testBlockTypeBoundary();
	testTransparencyPairs();
	testWater();
	testBiomeTintBoundary();
	testChunkBorders();
	testOccupiedSpanEdges();
	testAoCornerSampling();
	testMergedAoMatchesUnitFaces();
	testSkyLightOccluders();
	testSkyLightCorners();
	testSkyLightEditInvalidation();
	testAoDiagonal();
	testCaveBorderSkylight();
	testEmissiveVertexLightFloor();
	testSectionSeamOwnership();
	testLodSideFaces();

	// Every scene must also build identically through the forced full-range
	// path (exercises the clamped classification rect of the key mesher).
	{
		Scene s;
		fillSlab(s.chunk, 0, 0, 4, 4, 8, STONE);
		testKeyPathMatchesFullRange("slab equivalence", s.chunk, s.pool);
	}
	{
		Scene s;
		fillSlab(s.chunk, 0, 0, 2, 4, 8, STONE);
		fillSlab(s.chunk, 2, 0, 2, 4, 8, BRICKS);
		s.chunk.setVoxel(5, 8, 5, GLASS);
		testKeyPathMatchesFullRange("type-split equivalence", s.chunk, s.pool);
	}
	{
		Scene s;
		for (int y = 8; y < 10; ++y)
			fillSlab(s.chunk, 0, 0, 4, 4, y, WATER);
		testKeyPathMatchesFullRange("water equivalence", s.chunk, s.pool);
	}
	{
		Scene s;
		auto &grass = ChunkStateProbe::grassMut(s.chunk);
		for (int x = 0; x < 4; ++x)
		{
			s.chunk.setVoxel(x, 8, 0, GRASS_TOP);
			grass[0 * CHUNK_SIZE + x] = (x < 2) ? 0xFF5D9C42u : 0xFF7FB069u;
		}
		testKeyPathMatchesFullRange("tint equivalence", s.chunk, s.pool);
	}
	{
		Scene s;
		fillSlab(s.chunk, 0, 0, 4, 4, 0, STONE);
		s.chunk.setVoxel(8, CHUNK_HEIGHT - 1, 8, BRICKS);
		testKeyPathMatchesFullRange("span-edge equivalence", s.chunk, s.pool);
	}
	{
		// Border-influenced scene: occlusion across x = -1 / CHUNK_SIZE.
		Scene s;
		s.chunk.setVoxel(0, 8, 0, STONE);
		s.chunk.setVoxel(-1, 8, 0, STONE);
		s.chunk.setVoxel(CHUNK_SIZE - 1, 12, 7, BRICKS);
		s.chunk.setVoxel(CHUNK_SIZE, 12, 7, GLASS);
		testKeyPathMatchesFullRange("border equivalence", s.chunk, s.pool);
	}

	testNoisyEditedChunk();
	testMultithreadedDeterminism();

	if (testmain::fails != 0)
	{
		std::cerr << testmain::fails << " check(s) failed\n";
		return 1;
	}
	std::cout << "All face-key mesher checks passed\n";
	return 0;
}
