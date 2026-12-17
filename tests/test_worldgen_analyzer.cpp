// CPU-only unit tests for the multi-scale Worldgen Analyzer (issue #339, Epic #338 Phase A).
// Verifies:
// - Version 6 regression anchors
// - Canonical batch terrain sampling parity, cancellation, and scratch retention
// - CLI/config validation, minimum grid dimensions, and extreme coordinate guards (P2-06)
// - Nearest-rank quantiles across N=0,1,2,5,20,100 + extreme outliers (P2-03)
// - Active hydrology flow saturation populations (P2-04)
// - Synthetic rasterized hydrology connectivity (continuous, broken, non-monotonic) (P3-01)
// - Deterministic PNG/JSON/CSV outputs, longest chain, voxel audit denominators, and perf schema (P2-02, P3-03, P3-05)

#include "WorldgenAnalyzer.hpp"
#include "TestMain.hpp"

#include <Chunk/BiomeRegionGrid.hpp>
#include <Chunk/Drainage.hpp>
#include <Chunk/TerrainEcology.hpp>
#include <Chunk/TerrainGenerator.hpp>

#include <algorithm>
#include <array>
#include <utility>
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <limits>
#include <string>
#include <thread>
#include <vector>

struct TerrainReliefTestAccess
{
	static bool isGeologicalRock(TextureType t)
	{
		return t == STONE || t == ANDESITE || t == DIORITE || t == GRANITE ||
			   t == BASALT || t == BLACKSTONE || t == SANDSTONE || t == DRIPSTONE_BLOCK;
	}

	static void testExposure()
	{
		TerrainGenerator gen(1337);
		const auto geo = gen.sampleGeology(0, 0);
		auto material = [&](int y, float slope, TerrainGenerator::SurfaceMaterial soil, int water) {
			return gen.getVoxelTypeAt(0, y, 0, y, BIOME_MOUNTAINS, 0.f, 0.f, slope, 0.f, soil, water, geo);
		};
		CHECK(material(122, 1.f, {BIOME_PLAINS}, 64) == GRASS_TOP, "gentle mountain meadow");
		CHECK(material(122, 4.f, {BIOME_PLAINS}, 64) != GRASS_TOP, "rock overrides borrowed grass");
		CHECK(isGeologicalRock(gen.getVoxelTypeAt(0, 121, 0, 122, BIOME_PLAINS, 0.f, 0.f, 4.f, 1.f, {BIOME_MOUNTAINS}, 64, geo)),
			  "rock exposure continues into subsoil");
		CHECK(material(180, 1.f, {BIOME_MOUNTAINS, true}, 64) == SNOW, "snow overrides sediment");
		CHECK(material(110, 1.f, {BIOME_MOUNTAINS, true}, 112) == material(110, 1.f, {BIOME_MOUNTAINS}, 112),
			  "elevated bed overrides sediment");
		auto bankBlock = [&](float slope, int depth, bool sediment = true) {
			// A sandy desert borrows mountain rock before the sediment draw.
			const auto community = BIOME_MOUNTAINS;
			return gen.getVoxelTypeAt(0, 115 - depth, 0, 115, BIOME_DESERT, 0.6f, 0.f, slope,
									  float(depth), {community, sediment}, 90, geo);
		};
		const auto gentleDry = bankBlock(1.f, 0, false);
		const auto gentleSed = bankBlock(1.f, 0, true);
		CHECK(gentleDry != SAND && (gentleSed == SAND || gentleSed == GRAVEL), "gentle bank allows sediment");
		const auto steepTop = bankBlock(4.f, 0);
		CHECK(isGeologicalRock(steepTop) || steepTop == GRAVEL,
			  "borrowed mountain still exposes rock under sediment");
		CHECK(isGeologicalRock(bankBlock(4.f, 1)), "same exposure below sediment");
		float zero = 0.f, raw = 144.f, finalHeight = 75.f, bank = -0.8f, wet = 0.6f;
		TerrainGenerator::TerrainColumnBuffers b{&zero,&zero,&zero,&zero,&zero,&wet,&zero,&bank,&finalHeight,&raw};
		CHECK(gen.evaluateBiomeAt(b, 0) == BIOME_SWAMP, "incised valley uses final height");
	}

	static TextureType waterSurface(const TerrainGenerator &gen, BiomeType owner, BiomeType soil)
	{
		return gen.getVoxelTypeAt(0, 64, 0, 60, owner, -0.6f, 0.f, 0.f, -4.f, {soil}, 64, gen.sampleGeology(0, 0));
	}

	static std::vector<float> heights(const TerrainGenerator &gen, int x, int z, int w, int h)
	{
		std::array<std::vector<float>, 10> fields;
		for (auto &field : fields) field.resize(w * h);
		TerrainGenerator::TerrainColumnBuffers buffers{
			fields[0].data(), fields[1].data(), fields[2].data(), fields[3].data(),
			fields[4].data(), fields[5].data(), fields[6].data(), fields[7].data(),
			fields[8].data(), fields[9].data()};
		constexpr int offset = int(TerrainGenerator::NOISE_OFFSET);
		gen.sampleTerrainColumnFields(buffers, x + offset, z + offset, w, h);
		gen.calculateTerrainHeights(buffers, w, h);
		return std::move(fields[8]);
	}

	// P2-01 regression: verify SurfaceContext::surfaceBiome matches generateChunkBatch's
	// exact resolveSurfaceBiome(..., ridge, ...) arguments (raw temp/humidity + ridge),
	// and explicitly cover columns where ridge vs peaksValleys produce different communities.
	static void testSurfaceContextEcologyParity()
	{
		TerrainGenerator gen(202607);
		constexpr int W = 32, H = 32;
		constexpr int kStartX = 840, kStartZ = 70;
		std::array<std::vector<float>, 10> fields;
		for (auto &f : fields) f.resize(W * H);
		TerrainGenerator::TerrainColumnBuffers buffers{
			fields[0].data(), fields[1].data(), fields[2].data(), fields[3].data(),
			fields[4].data(), fields[5].data(), fields[6].data(), fields[7].data(),
			fields[8].data(), fields[9].data()};
		constexpr int offset = static_cast<int>(TerrainGenerator::NOISE_OFFSET);
		gen.sampleTerrainColumnFields(buffers, kStartX + offset, kStartZ + offset, W, H);
		gen.calculateTerrainHeights(buffers, W, H);
		gen.applyCanonicalErosion(buffers.heightMap, W, H, buffers.erosionTemp);
		gen.shapeRivers(buffers, kStartX, kStartZ, W, H);

		size_t checked = 0, ridgeVsPvDiffs = 0, mismatches = 0;
		for (int z = 3; z < H - 3; ++z)
		{
			for (int x = 3; x < W - 3; ++x)
			{
				const int idx = z * W + x;
				const int wx = kStartX + x, wz = kStartZ + z;
				const BiomeType biome = gen.evaluateBiomeAt(buffers, idx);
				const float altitude = buffers.heightMap[idx];
				const int height = std::clamp(static_cast<int>(std::round(altitude)),
											  1, CHUNK_HEIGHT - 32);
				const uint32_t hash = TerrainGenerator::treeHash(wx, wz, 202607 + 35000);
				const BiomeType chunkCommunity = TerrainGenerator::resolveSurfaceBiome(
					biome, height, altitude,
					buffers.temperature[idx], buffers.humidity[idx],
					buffers.erosion[idx], buffers.ridge[idx],
					buffers.weirdness[idx], hash);
				const BiomeType wrongPvCommunity = TerrainGenerator::resolveSurfaceBiome(
					biome, height, altitude,
					std::clamp(buffers.temperature[idx], -1.0f, 1.0f),
					std::clamp(buffers.humidity[idx], -1.0f, 1.0f),
					buffers.erosion[idx], buffers.peaksValleys[idx],
					buffers.weirdness[idx], hash);
				if (chunkCommunity != wrongPvCommunity)
					++ridgeVsPvDiffs;
				const auto ctx = gen.sampleSurfaceContext(wx, wz);
				++checked;
				if (ctx.surfaceBiome != chunkCommunity)
					++mismatches;
			}
		}
		CHECK(checked > 500 && ridgeVsPvDiffs > 0,
			  "ecology parity window covers columns where ridge vs peaksValleys diverge ("
				  << ridgeVsPvDiffs << " columns)");
		CHECK(mismatches == 0,
			  "SurfaceContext::surfaceBiome matches generateChunkBatch (raw t/wet + ridge) on 100% of columns");
	}
};

namespace
{

struct CanonicalFnv64
{
	uint64_t h = 14695981039346656037ull;
	void u8(uint8_t v)
	{
		h ^= v;
		h *= 1099511628211ull;
	}
	void u32(uint32_t v)
	{
		u8(static_cast<uint8_t>(v & 0xFFu));
		u8(static_cast<uint8_t>((v >> 8) & 0xFFu));
		u8(static_cast<uint8_t>((v >> 16) & 0xFFu));
		u8(static_cast<uint8_t>((v >> 24) & 0xFFu));
	}
	void i32(int32_t v) { u32(static_cast<uint32_t>(v)); }
	void f32(float v)
	{
		if (v == 0.0f) v = 0.0f;
		u32(std::bit_cast<uint32_t>(v));
	}
};

struct AnchorHashes
{
	uint64_t chunkHash{0};
	uint64_t sampleHash{0};
	uint64_t drainageHash{0};
	uint64_t geographyHash{0};
	uint64_t geologyHash{0};
};

AnchorHashes computeAnchorHashes(TerrainGenerator &gen, int cx, int cz)
{
	const ChunkData c = gen.generateChunk(cx, cz);
	CanonicalFnv64 ch;
	for (const auto &v : c.voxels) ch.u8(v.type);
	for (uint8_t b : c.borderVoxels) ch.u8(b);
	for (int h : c.heightMap) ch.i32(h);
	for (BiomeType b : c.biomes) ch.u8(static_cast<uint8_t>(b));
	for (uint32_t col : c.grassColors) ch.u32(col);
	for (uint32_t col : c.foliageColors) ch.u32(col);

	CanonicalFnv64 sh;
	CanonicalFnv64 gh;
	CanonicalFnv64 geoh;
	for (const auto &[ox, oz] : std::array<std::pair<int, int>, 4>{{{0, 0}, {7, 7}, {15, 0}, {0, 15}}})
	{
		const auto s = gen.getTerrainSample(cx + ox, cz + oz);
		const auto g = gen.sampleGeography(cx + ox, cz + oz);
		const auto geo = gen.sampleGeology(cx + ox, cz + oz);
		CHECK(s.regionId != 0 && s.geologyId != 0 && s.featureMask == 0,
			  "province and geology populated and future slots zero");
		CHECK(s.geologyId == geo.provinceId,
			  "sampleGeology provinceId matches getTerrainSample geologyId");
		CHECK(g.continentality == s.continentality && g.regionId == s.regionId &&
				  g.uplift == s.uplift && g.fragmentation == s.fragmentation &&
				  g.landFactor == s.landFactor && g.shelfFactor == s.shelfFactor,
			  "sampleGeography matches getTerrainSample bit-for-bit");
		sh.i32(s.postErosionHeight);
		sh.u8(static_cast<uint8_t>(s.biome));
		sh.f32(s.continentality);
		sh.f32(s.erosion);
		sh.f32(s.weirdness);
		sh.f32(s.temperature);
		sh.f32(s.humidity);
		sh.i32(s.waterLevel);
		for (float w : s.reliefWeights) sh.f32(w);

		gh.u32(s.regionId);
		gh.f32(s.uplift);
		gh.f32(s.fragmentation);
		gh.f32(s.landFactor);
		gh.f32(s.shelfFactor);

		geoh.u32(geo.provinceId);
		geoh.u8(static_cast<uint8_t>(geo.dominant));
		for (float w : geo.weights) geoh.f32(w);
		geoh.f32(geo.strataDipX);
		geoh.f32(geo.strataDipZ);
		geoh.f32(geo.strataWarp);
		geoh.f32(geo.hardness);
		geoh.f32(geo.karstPotential);
		geoh.f32(geo.volcanicPotential);
		geoh.f32(geo.mineralRichness);
		geoh.f32(geo.strataOffset);
		geoh.f32(geo.macroPatch);
		geoh.f32(geo.mesoPatch);
		geoh.f32(geo.finePatch);
	}

	CanonicalFnv64 dh;
	const int dcx = worldgen::drainageCell(cx);
	const int dcz = worldgen::drainageCell(cz);
	for (int dz = -1; dz <= 1; ++dz)
	{
		for (int dx = -1; dx <= 1; ++dx)
		{
			const auto n = gen.drainageNode(dcx + dx, dcz + dz);
			dh.i32(n.x); dh.i32(n.z); dh.i32(n.elevation); dh.i32(n.level);
			dh.i32(n.rank); dh.i32(n.dx); dh.i32(n.dz); dh.i32(n.flow);
			dh.u32(n.hash); dh.i32(n.runoff); dh.i32(n.discharge); dh.f32(n.bend); dh.f32(n.midGrade);
			dh.f32(n.firstGrade); dh.f32(n.lastGrade);
		}
	}
	return {ch.h, sh.h, dh.h, gh.h, geoh.h};
}

bool sameTerrainSample(const TerrainGenerator::TerrainSample &a,
					   const TerrainGenerator::TerrainSample &b)
{
	return a.postErosionHeight == b.postErosionHeight &&
		   a.biome == b.biome &&
		   a.continentality == b.continentality &&
		   a.erosion == b.erosion &&
		   a.weirdness == b.weirdness &&
		   a.temperature == b.temperature &&
		   a.humidity == b.humidity &&
		   a.waterLevel == b.waterLevel &&
		   a.reliefWeights == b.reliefWeights &&
		   a.regionId == b.regionId &&
		   a.uplift == b.uplift && a.fragmentation == b.fragmentation &&
		   a.landFactor == b.landFactor && a.shelfFactor == b.shelfFactor &&
		   a.geologyId == b.geologyId &&
		   a.featureMask == b.featureMask;
}

// ---------------------------------------------------------------------------
// Phase E regression anchors at the same coordinates as the v3 corpus.
// Compiler/architecture reproducibility note:
// These golden hashes serialize raw IEEE-754 float32 bits of FastNoise2/relief
// outputs and were captured on MSVC x64 Release (/O2, FastNoise2 AVX2/SSE).
// Cross-compiler FMA contraction (-ffp-contract=fast on GCC/Clang) or Debug
// builds can differ by 1 ULP in raw float bits; therefore the exact bit-level
// comparison against the v7 MSVC x64 Release corpus is asserted strictly
// on MSVC x64 Release without relaxing tolerances, while cache-reset, reverse
// order, cross-seed interleaving, reserved-zero, and kGeneratorVersion==11
// invariants are enforced unconditionally on every compiler and architecture.
// ---------------------------------------------------------------------------
void testV11NonRegression()
{
	CHECK(TerrainGenerator::kGeneratorVersion == 11,
		  "Phase I requires version 11");

	struct ReferenceAnchor
	{
		int seed, cx, cz;
		const char *label;
		uint64_t expectedChunkHash;
		uint64_t expectedSampleHash;
		uint64_t expectedDrainageHash;
		uint64_t expectedGeographyHash;
		uint64_t expectedGeologyHash;
	};

	// Captured with Phase I underground networks and veins (MSVC 14.52 x64 Release).
	// Sample, drainage, geography and geology hashes remain bit-for-bit identical to v8.
	constexpr ReferenceAnchor kCorpus[] = {
		{1337, 0, 0, "s1337_origin", 0x8449f090a52e849bull, 0x38e77898be4c4376ull, 0x02653072427928e4ull, 0x3bb83a87eeb4cfe8ull, 0x726e8b3d7ecd9572ull},
		{1337, 288, -32, "s1337_mountains", 0x27f441b122369653ull, 0x3a385af277d910a5ull, 0xb6503c922d67ce1cull, 0xbc763aef867ac0fcull, 0xab8b7e48fee2457bull},
		{1337, 464, -224, "s1337_river_steps", 0xaaab3b4caa39e535ull, 0x3d0311b904297a5full, 0x3f0cc6a4d065ff29ull, 0xdd19ff894e71c8fbull, 0x9ba8d0315ac057c5ull},
		{1337, -2208, -1600, "s1337_river_mouth", 0x4d3ea4a80df08a16ull, 0xc744c9ed5c926365ull, 0xef60fe062636e603ull, 0x92dc190a2a256e12ull, 0x4619425cd88cd404ull},
		{42, 384, 560, "s42_badlands", 0x686ee4f479d95bfcull, 0x5076a4ff6ca09209ull, 0x1cedb832b4ae2c42ull, 0x7a8f3c495f567434ull, 0x7ff8098c2d8d597cull},
		{42, 0, 0, "s42_forest", 0x3469d07e4cf52712ull, 0xc72432f1536e2c1bull, 0xa5785c3133263f4full, 0xedf191acad16e384ull, 0x70fa33d0901aeb83ull},
		{863251, -3072, 2048, "s863251_coast_highland", 0x555e3f93f4b67a83ull, 0xcf15c7427829d150ull, 0xa2f518ed7bcc343cull, 0xaffc05135cbf6c95ull, 0x48c2a36a64772d62ull},
		{-54321, -160, 320, "sneg54321_neg_seed", 0xc6a8318e40443852ull, 0x3be7eeaa901627a5ull, 0x46795c3bc99eeca1ull, 0xaa95514fae6e7561ull, 0xead55a39a17a7602ull},
	};

	std::array<AnchorHashes, std::size(kCorpus)> forward{};
	for (size_t i = 0; i < std::size(kCorpus); ++i)
	{
		const auto &a = kCorpus[i];
		TerrainGenerator gen(a.seed);
		forward[i] = computeAnchorHashes(gen, a.cx, a.cz);
#if defined(_MSC_VER) && defined(_M_X64) && defined(NDEBUG)
		CHECK(forward[i].chunkHash == a.expectedChunkHash,
			  "chunk fingerprint matches v11 reference: " << a.label << " got 0x" << std::hex << forward[i].chunkHash << "ull" << std::dec);
		CHECK(forward[i].sampleHash == a.expectedSampleHash,
			  "TerrainSample fingerprint matches v7 reference: " << a.label);
		CHECK(forward[i].drainageHash == a.expectedDrainageHash,
			  "DrainageNode fingerprint matches v7 reference: " << a.label << " got 0x" << std::hex << forward[i].drainageHash << "ull" << std::dec);
		CHECK(forward[i].geographyHash == a.expectedGeographyHash,
			  "Geography fingerprint matches v7 reference: " << a.label);
		CHECK(forward[i].geologyHash == a.expectedGeologyHash,
			  "Geology fingerprint matches v8 reference: " << a.label << " got 0x" << std::hex << forward[i].geologyHash << "ull" << std::dec);
#endif
	}

	// Reverse order + cache resets + cross-seed interleaving on the same thread.
	TerrainGenerator::resetDiagnosticCaches();
	for (size_t rev = std::size(kCorpus); rev-- > 0;)
	{
		const auto &a = kCorpus[rev];
		// Interleave a different seed on the same thread before re-evaluating.
		TerrainGenerator noiseGen(a.seed ^ 0x5A5A);
		(void)noiseGen.getTerrainSample(a.cx + 123, a.cz - 77);
		(void)noiseGen.sampleGeology(a.cx + 123, a.cz - 77);
		if ((rev & 1u) == 0u)
			TerrainGenerator::resetDiagnosticCaches();

		TerrainGenerator gen(a.seed);
		const AnchorHashes again = computeAnchorHashes(gen, a.cx, a.cz);
		CHECK(again.chunkHash == forward[rev].chunkHash &&
				  again.sampleHash == forward[rev].sampleHash &&
				  again.drainageHash == forward[rev].drainageHash &&
				  again.geographyHash == forward[rev].geographyHash &&
				  again.geologyHash == forward[rev].geologyHash,
			  "order, cache-reset, and cross-seed interleaving invariance: " << a.label);
	}
}

bool sameRelief(TerrainGenerator::ReliefSample a, TerrainGenerator::ReliefSample b)
{
	return a.height == b.height && a.slope == b.slope && a.ridge == b.ridge && a.valley == b.valley;
}

void testRegionalEcology()
{
	using namespace worldgen;
	const auto inland = baseClimate(0.6f, 0.f, 0.f, 0.f, 0.5f, 0.f);
	const auto peak = baseClimate(0.6f, 0.f, 0.f, 0.f, 0.5f, 100.f);
	const auto coast = baseClimate(0.6f, 0.f, 0.f, 0.f, -0.45f, 0.f);
	CHECK(peak.temperature < inland.temperature && peak.humidity < inland.humidity,
		  "elevation cools and dries the same air mass");
	CHECK(coast.temperature < inland.temperature && coast.humidity > inland.humidity,
		  "maritime moderation and moisture");
	CHECK(riparianMoisture(-0.2f, 0.f) == -0.2f &&
		  riparianMoisture(-0.2f, 0.5f) < riparianMoisture(-0.2f, 1.f) &&
		  riparianMoisture(1.f, 1.f) == 1.f, "bounded bank response");
	CHECK(spruceAffinity(-0.4f) == 1.f && spruceAffinity(-0.35f) > 0.f &&
		  spruceAffinity(-0.29f) == 0.f, "boreal species extend onto temperate soil");
	const auto prairie = ecotone(BIOME_PLAINS, -0.05f, 0.f, 0.f);
	const auto forest = ecotone(BIOME_FOREST, 0.05f, 0.f, 0.f);
	CHECK(prairie.neighbor == BIOME_FOREST && forest.neighbor == BIOME_PLAINS &&
		  prairie.weight > 0.f && prairie.weight < 0.5f &&
		  std::abs(prairie.weight - forest.weight) < 1e-6f, "two-sided woodland transition");
	CHECK(ecotone(BIOME_DESERT, -0.32f, 0.f, 0.f).weight == 0.f &&
		  ecotone(BIOME_PLAINS, -0.10f, 0.f, 0.f).weight > 0.f,
		  "dry margin is narrower than woodland margin");

	const auto compatible = [](BiomeType a, BiomeType b) {
		const auto &x = TerrainGenerator::getBiomeConfig(a);
		const auto &y = TerrainGenerator::getBiomeConfig(b);
		return canExchangeSurface(x.palette, x.hasSnow, y.palette, y.hasSnow);
	};
	CHECK(compatible(BIOME_DESERT, BIOME_SAVANNA), "dry soils may mix");
	for (auto protectedBiome : {BIOME_SNOWY_TUNDRA, BIOME_SNOWY_TAIGA, BIOME_GLACIER,
								BIOME_FROZEN_OCEAN, BIOME_OCEAN, BIOME_BEACH, BIOME_RIVER, BIOME_FROZEN_RIVER})
	{
		CHECK(!compatible(protectedBiome, BIOME_PLAINS) && !compatible(BIOME_PLAINS, protectedBiome),
			  "snow and shore policy stays local in both directions");
		CHECK(ecotone(protectedBiome, 0.f, 0.f, 0.f).weight == 0.f,
			  "protected lowland has no borrowed community");
	}
	TerrainGenerator gen(-54321);
	for (auto owner : {BIOME_OCEAN, BIOME_RIVER, BIOME_FROZEN_OCEAN, BIOME_FROZEN_RIVER})
	{
		const auto expected = owner == BIOME_OCEAN || owner == BIOME_RIVER ? WATER : ICE;
		for (auto soil : {BIOME_BEACH, BIOME_GLACIER, BIOME_PLAINS})
			CHECK(TerrainReliefTestAccess::waterSurface(gen, owner, soil) == expected,
				  "only the canonical water biome determines the ice crust");
	}

	// The cold/temperate transect crosses a chunk seam at X=528.
	int snow = 0, grass = 0, edges = 0;
	for (int cx : {512, 528})
	{
		const auto chunk = gen.generateChunk(cx, 0);
		for (int i = 0; i < CHUNK_SIZE * CHUNK_SIZE; ++i)
		{
			const int y = chunk.heightMap[i];
			const auto biome = chunk.biomes[i];
			const auto surface = chunk.voxels[y * CHUNK_SIZE * CHUNK_SIZE + i].type;
			CHECK(y < 100 && (biome == BIOME_SNOWY_TAIGA || biome == BIOME_FOREST),
				  "lowland forest and taiga fixture");
			if (i % CHUNK_SIZE && chunk.biomes[i - 1] != biome) ++edges;
			if (surface == SNOW) ++snow;
			if (surface == GRASS_TOP) ++grass;
			CHECK(biome != BIOME_FOREST || (surface != SNOW && surface != ICE && surface != PACKED_ICE),
				  "no snow or ice imported onto temperate soil");
			CHECK(biome != BIOME_SNOWY_TAIGA || surface != GRASS_TOP,
				  "no temperate grass imported onto snow");
		}
	}
	CHECK(snow > 50 && grass > 50 && edges > 0, "both sides of a live low-altitude boundary");

}

void testCommunityTransects()
{
	using namespace worldgen;
	for (float t : {0.f, 0.6f})
	{
		float previous = 0.f;
		for (int i = 0; i <= 240; ++i)
		{
			const float weight = mountainWeight(t, 108.f + i * 0.1f);
			CHECK(weight >= previous && weight <= 1.f && weight - previous < 0.007f,
				  "continuous mountain fraction on both sides");
			previous = weight;
		}
		CHECK(previous == 1.f && mountainWeight(t, 120.f) == 0.5f, "mountain midpoint");
	}
	CHECK(lowland(0.6f, -0.5f, 0.f, 0.f, 0.f, 121.f, 64.f) == BIOME_DESERT &&
		  lowland(0.6f, 0.f, 0.f, 0.f, 0.f, 121.f, 64.f) == BIOME_SAVANNA &&
		  lowland(0.6f, 0.5f, 0.f, 0.f, 0.f, 121.f, 64.f) == BIOME_JUNGLE &&
		  lowland(0.f, 0.1f, 0.f, 0.f, 0.f, 121.f, 64.f) == BIOME_FOREST,
		  "mountain foot uses regional community");
	TerrainGenerator warm(202607), cold(-54321);
	const auto bank = warm.getTerrainSample(6256, -6960);
	CHECK(warm.sampleRelief(6256, -6960).height > 120.f && bank.postErosionHeight < 102 &&
		  bank.biome == BIOME_PLAINS && warm.generateChunk(6256, -6960).biomes[0] == bank.biome,
		  "deeply incised bank leaves mountain band");
	// A second valley climbs out across the east shell of a river chunk.
	const auto west = warm.generateChunk(-4624, -6576);
	const auto east = warm.generateChunk(-4608, -6576);
	int exposed = 0;
	for (int z = 0; z < CHUNK_SIZE; ++z)
	{
		const auto column = warm.getTerrainSample(-4608, -6576 + z);
		const auto adjacent = warm.getTerrainSample(-4609, -6576 + z);
		if (column.biome != BIOME_MOUNTAINS ||
			std::abs(column.postErosionHeight - adjacent.postErosionHeight) <= 2) continue;
		const int y = east.heightMap[z * CHUNK_SIZE];
		const auto top = east.voxels[y * CHUNK_SIZE * CHUNK_SIZE + z * CHUNK_SIZE].type;
		CHECK(TerrainReliefTestAccess::isGeologicalRock(static_cast<TextureType>(top)) ||
			  top == GRAVEL || top == COBBLESTONE, "real cliff exposes rock");
		CHECK(west.borderVoxels[(y + 1) * 18 * 18 + (z + 1) * 18 + 17] == top,
			  "same cliff material in core and neighbor shell");
		++exposed;
	}
	CHECK(exposed > 0, "incised valley includes a steep mountain edge");
	TerrainGenerator ocean(1337);
	const auto bed = ocean.getTerrainSample(0, 0);
	const auto marine = ocean.generateChunk(0, 0);
	const auto floor = marine.voxels[bed.postErosionHeight * 256].type;
	CHECK(bed.biome == BIOME_OCEAN && (floor == SAND || floor == CLAY || floor == GRAVEL) &&
		  marine.voxels[64 * 256].type == WATER, "marine bed and open water");
	const auto frozen = cold.getTerrainSample(120, 512);
	const auto ice = cold.generateChunk(112, 512);
	CHECK(frozen.biome == BIOME_FROZEN_RIVER && frozen.waterLevel > 80 &&
		  ice.voxels[frozen.waterLevel * 256 + 8].type == ICE &&
		  ice.voxels[(frozen.waterLevel - 1) * 256 + 8].type == WATER &&
		  ice.voxels[frozen.postErosionHeight * 256 + 8].type == GRAVEL,
		  "elevated ice crust, water and canonical river bed");

	struct Counts { int seamShrubs{}, shrubs{}, redShrubs{}, cactus{}, savannaCactus{}, savannaBamboo{}, grass{}, sand{}, bamboo{}, acacia{}, trees{}; };
	auto survey = [](TerrainGenerator &gen, int x, int z) {
		Counts n;
		for (int dx = -32; dx <= 32; dx += 16)
			for (int dz = -32; dz <= 32; dz += 16)
			{
				const auto chunk = gen.generateChunk(x + dx, z + dz);
				const auto westNeighbor = gen.generateChunk(x + dx - CHUNK_SIZE, z + dz);
				for (int i = 0; i < 256; ++i)
				{
					const int y = chunk.heightMap[i];
					const auto soil = chunk.voxels[256 * y + i].type;
					n.grass += soil == GRASS_TOP;
					n.sand += soil == SAND;
					const auto plant = chunk.voxels[256 * (y + 1) + i].type;
					if (soil == SAND || soil == RED_SAND)
					{
						CHECK(plant != SHORT_GRASS && plant != FERN && plant != WILDFLOWER,
							  "no temperate ground cover on sand");
						if (i % CHUNK_SIZE == 0 && plant == DRY_SHRUB)
						{
							const int shell = (y + 1) * 18 * 18 + (i / CHUNK_SIZE + 1) * 18 + 17;
							CHECK(westNeighbor.borderVoxels[shell] == soil &&
								  westNeighbor.borderVoxels[shell + 18 * 18] == plant,
								  "shrub and sandy support match across chunk seam");
							++n.seamShrubs;
						}
						n.shrubs += plant == DRY_SHRUB && soil == SAND && chunk.biomes[i] == BIOME_DESERT;
						n.redShrubs += plant == DRY_SHRUB && soil == RED_SAND && chunk.biomes[i] == BIOME_BADLANDS;
					}
					for (int k = y + 1; k < std::min(y + 20, CHUNK_HEIGHT); ++k)
					{
						const auto type = chunk.voxels[256 * k + i].type;
						if (type == CACTUS)
						{
							++n.cactus;
							n.savannaCactus += chunk.biomes[i] == BIOME_SAVANNA;
							const auto below = chunk.voxels[256 * (k - 1) + i].type;
							CHECK(below == CACTUS || below == SAND || below == RED_SAND, "cactus rooted in sand");
						}
						const bool bamboo = type == BAMBOO_STALK || type == BAMBOO_BLOCK;
						n.bamboo += bamboo;
						n.savannaBamboo += bamboo && chunk.biomes[i] == BIOME_SAVANNA;
						n.acacia += type == ACACIA_LOG;
						n.trees += type == OAK_LOG || type == BIRCH_LOG || type == SPRUCE_LOG;
					}
				}
			}
		return n;
	};
	const auto dry = survey(warm, 528, -576);
	CHECK(dry.shrubs > 0, "desert shrubs on sand");
	const auto badlands = survey(warm, 416, 128);
	CHECK(dry.seamShrubs + badlands.seamShrubs > 0, "arid seam exercised");
	CHECK(badlands.redShrubs > 0, "badlands shrubs on red sand");
	CHECK(dry.cactus && dry.sand && dry.grass, "desert and savanna soils with cactus");
	const auto wet = survey(warm, 864, 128);
	CHECK(dry.savannaCactus > 0 && wet.savannaBamboo > 0,
		  "dry and humid sides extend different species into canonical savanna");
	CHECK(wet.acacia && wet.bamboo, "savanna and bamboo species across transition");
	const auto prairie = survey(cold, 320, -496), forest = survey(cold, 432, -352);
	std::cout << "Prairie / forest logs " << prairie.trees << " / " << forest.trees << "\n";
	CHECK(prairie.grass && forest.grass && forest.trees > prairie.trees && prairie.trees > 0,
		  "woodland density increases from scattered prairie trees");
}

void testStructuralGrid()
{
	using Gen = TerrainGenerator;
	constexpr int limit = Gen::kReliefColumnLimit;
	static_assert(limit == worldgen_analyzer::kSafeWorldCoordLimit);
	int transitions = 0, coasts = 0;
	for (int seed : {1337, 42, 202607, -54321})
	{
		Gen gen(seed);
		for (int edge : {-limit, limit})
		{
			const int outside = edge < 0 ? std::numeric_limits<int>::min() : std::numeric_limits<int>::max();
			const auto ref = gen.sampleRelief(edge, edge);
			CHECK(std::isfinite(ref.height) && std::isfinite(ref.slope) &&
				  sameRelief(ref, gen.sampleRelief(outside, edge)) &&
				  sameRelief(ref, gen.sampleRelief(edge, outside)), "relief clamps before cardinal offsets");
		}
		int boundary = -2048;
		const auto id = gen.provinceAt(boundary, -1536).id;
		while (boundary < 4096 && gen.provinceAt(boundary, -1536).id == id) ++boundary;
		CHECK(boundary < 4096, "found province transition");
		// Compare the seam to its flanks, allowing a sustained steep cliff.
		// The second pair straddles the rotated u=1 stencil boundary.
		for (auto [x, z] : std::array<std::pair<int,int>, 2>{{{boundary, -1536}, {1229, 922}}})
		{
			const auto west = gen.sampleRelief(x - 2, z);
			const auto a = gen.sampleRelief(x - 1, z);
			const auto b = gen.sampleRelief(x, z);
			const auto east = gen.sampleRelief(x + 1, z);
			for (auto field : {&Gen::ReliefSample::height, &Gen::ReliefSample::ridge,
							   &Gen::ReliefSample::valley})
			{
				const float flank = std::max(std::abs(a.*field - west.*field),
											 std::abs(east.*field - b.*field));
				const float slack = field == &Gen::ReliefSample::height ? 1.f : 0.02f;
				CHECK(std::abs(a.*field - b.*field) <= 2 * flank + slack,
					  "no isolated step at province or stencil boundary");
			}
		}
		for (auto [cx, cz] : std::array<std::pair<int,int>, 5>{{
				{boundary, -1536}, {1229, 922}, {-2304, -1637}, {0, 0}, {592, -96}}})
		for (auto [w, h] : std::array<std::pair<int,int>, 3>{{{5,5}, {32,18}, {47,29}}})
		{
			const int x0 = cx - w / 2, z0 = cz - h / 2;
			const auto grid = TerrainReliefTestAccess::heights(gen, x0, z0, w, h);
			for (int j = 1; j < h - 1; ++j)
			for (int i = 1; i < w - 1; ++i)
			{
				const int x = x0 + i, z = z0 + j, k = j * w + i;
				const auto r = gen.sampleRelief(x, z);
				const auto geo = gen.sampleGeography(x, z);
				coasts += geo.landFactor > 0 && geo.landFactor < 1;
				transitions += geo.regionId != gen.provinceAt(x - 1, z).id;
				float slope = 0;
				for (int d : {-w, -1, 1, w})
					slope = std::max(slope, std::abs(grid[k] - grid[k + d]));
				CHECK(grid[k] == r.height && slope == r.slope,
					  "structural grid parity seed=" << seed << " at " << x << "," << z);
				CHECK(r.ridge >= 0 && r.ridge <= 1 && r.valley >= 0 && r.valley <= 1,
					  "bounded structural signals");
			}
		}
	}
	CHECK(transitions && coasts, "grid corpus crosses provinces and coastal blends");
}

void testRegionalRelief()
{
	constexpr float inputs[] = {-1.f, -0.3f, -0.15f, 0.f, 0.18f, 0.38f, 0.62f, 0.75f, 1.f};
	for (float u : inputs)
	for (float f : inputs)
	for (float e : inputs)
	for (float w : inputs)
	{
		float sum = 0;
		for (float weight : worldgen::reliefWeights(u, f, e, w))
		{
			CHECK(weight >= 0 && weight <= 1, "finite unit weight");
			sum += weight;
		}
		CHECK(std::abs(sum - 1.f) <= 6 * std::numeric_limits<float>::epsilon(), "unit partition");
	}

	// Hold local noise constant and move only the province dimensions.
	const auto massif = worldgen::reliefWeights(0.9f, 0.f, 0.f, 0.f);
	const auto plateau = worldgen::reliefWeights(-0.3f, -0.8f, 0.f, -0.5f);
	const auto canyon = worldgen::reliefWeights(-0.3f, 0.8f, 0.f, -0.5f);
	CHECK(massif[2] == 1.f && plateau[1] == 1.f && canyon[3] == 1.f,
		  "uplift and fragmentation independently change the landform");

	TerrainGenerator gen(1337);
	int crests = 0, valleys = 0;
	for (int z = -2560; z < -512; z += 32)
	for (int x = -3072; x < -1024; x += 32)
	{
		const auto r = gen.sampleRelief(x, z);
		CHECK(r.height > 0.f && r.height < CHUNK_HEIGHT - worldgen::matureTree.height,
			  "continuous height leaves feature headroom");
		CHECK(r.slope >= 0.f && r.slope >= std::abs(r.height - gen.sampleRelief(x + 1, z).height),
			  "cardinal slope includes east sample");
		CHECK(r.ridge >= 0.f && r.ridge <= 1.f && r.valley >= 0.f && r.valley <= 1.f,
			  "bounded relief masks");
		crests += r.ridge > 0.7f && r.height > 150.f;
		valleys += r.valley > 0.7f && r.height < 120.f;
		const auto node = gen.drainageNode(worldgen::drainageCell(x), worldgen::drainageCell(z));
		CHECK(node.elevation == int(std::round(gen.sampleRelief(node.x, node.z).height)),
			  "drainage uses structural height");
	}
	CHECK(crests > 0 && valleys > 0, "high ridges and lowered valleys coexist");
}

void testProvinces()
{
	TerrainGenerator gen(1337);
	auto previous = gen.provinceAt(-8192, -1536);
	int transitions = 0;
	for (int x = -8191; x <= 8192; ++x)
	{
		const auto p = gen.provinceAt(x, -1536);
		CHECK(p.id != 0 && std::abs(p.uplift) <= 1.001f && std::abs(p.fragmentation) <= 1.001f,
			  "province traits stay bounded");
		CHECK(std::abs(p.uplift - previous.uplift) < 0.02f &&
			  std::abs(p.fragmentation - previous.fragmentation) < 0.02f,
			  "continuous traits across cell and province boundaries");
		if (p.id != previous.id)
		{
			++transitions;
			const auto s = gen.getTerrainSample(x, -1536);
			CHECK(s.regionId == p.id && s.uplift == p.uplift && s.fragmentation == p.fragmentation,
				  "canonical column exposes the same province");
		}
		previous = p;
	}
	CHECK(transitions >= 6 && transitions <= 24, "regional scale along a 16k transect");
	const auto a = gen.getTerrainSample(-6576, -2816);
	const auto b = gen.getTerrainSample(3968, 3584);
	CHECK(a.biome == BIOME_PLAINS && b.biome == BIOME_PLAINS && a.regionId != b.regionId &&
		  b.uplift - a.uplift > 1.5f && b.continentality - a.continentality > 0.2f,
		  "plains span contrasting provinces");
}

// ---------------------------------------------------------------------------
// P3-02: Regional thread_local cache determinism, multi-seed/multi-instance/
//        multi-thread invariance, and point/batch parity across boundaries.
// ---------------------------------------------------------------------------
void testProvinceCacheDeterminism()
{
	struct Probe
	{
		int seed, x, z;
	};
	// Positive/negative coordinates, multiple seeds, rotated cell edges
	// (0.8*x + 0.6*z == 1536*k -> e.g. (1229, 922)), and province transitions.
	std::vector<Probe> probes = {
		{1337, 0, 0},
		{1337, -1, -1},
		{1337, 1228, 921},
		{1337, 1229, 922},
		{1337, -1229, -922},
		{1337, -3328, 6144},
		{1337, 6848, -5376},
		{42, 0, 0},
		{42, -1536, 1536},
		{42, 3072, -2048},
		{4217, -768, 768},
		{4217, 2304, 1536},
		{863251, -3072, 2048},
		{863251, 1535, -1535},
		{-54321, -160, 320},
		{-54321, 1920, -1152},
	};

	// Locate a real province boundary on seed 1337 and include both sides.
	int boundaryX = 0;
	{
		TerrainGenerator g(1337);
		const uint32_t startId = g.provinceAt(-2048, -1536).id;
		for (int x = -2047; x <= 2048; ++x)
		{
			if (g.provinceAt(x, -1536).id != startId)
			{
				boundaryX = x;
				break;
			}
		}
		CHECK(boundaryX != 0, "found a real province boundary for cache/parity test");
		probes.push_back({1337, boundaryX - 1, -1536});
		probes.push_back({1337, boundaryX, -1536});
		probes.push_back({1337, boundaryX + 1, -1536});
	}

	auto sameGeo = [](const TerrainGenerator::GeographySample &a,
					  const TerrainGenerator::GeographySample &b) {
		return a.continentality == b.continentality &&
			   a.regionId == b.regionId &&
			   a.uplift == b.uplift &&
			   a.fragmentation == b.fragmentation &&
			   a.landFactor == b.landFactor &&
			   a.shelfFactor == b.shelfFactor;
	};

	// 1. Cold-cache baseline (explicit reset before every single probe).
	std::vector<TerrainGenerator::GeographySample> coldBaseline(probes.size());
	std::vector<TerrainGenerator::ReliefSample> relief(probes.size());
	for (size_t i = 0; i < probes.size(); ++i)
	{
		TerrainGenerator::resetDiagnosticCaches();
		TerrainGenerator gen(probes[i].seed);
		coldBaseline[i] = gen.sampleGeography(probes[i].x, probes[i].z);
		relief[i] = gen.sampleRelief(probes[i].x, probes[i].z);
		CHECK(coldBaseline[i].regionId != 0 &&
				  std::abs(coldBaseline[i].uplift) <= 1.001f &&
				  std::abs(coldBaseline[i].fragmentation) <= 1.001f &&
				  coldBaseline[i].landFactor >= 0.f && coldBaseline[i].landFactor <= 1.f &&
				  coldBaseline[i].shelfFactor >= 0.f && coldBaseline[i].shelfFactor <= 1.f,
			  "GeographySample fields stay within documented ranges");
	}

	// 2. Warm-cache repeated queries in the same cell.
	for (size_t i = 0; i < probes.size(); ++i)
	{
		TerrainGenerator gen(probes[i].seed);
		const auto first = gen.sampleGeography(probes[i].x, probes[i].z);
		const auto second = gen.sampleGeography(probes[i].x, probes[i].z);
		CHECK(sameGeo(first, coldBaseline[i]) && sameGeo(second, coldBaseline[i]),
			  "warm cache matches cold baseline bit-for-bit");
	}

	// 3. Reversed traversal order without cache reset.
	for (size_t rev = probes.size(); rev-- > 0;)
	{
		TerrainGenerator gen(probes[rev].seed);
		const auto got = gen.sampleGeography(probes[rev].x, probes[rev].z);
		CHECK(sameGeo(got, coldBaseline[rev]), "reversed traversal matches cold baseline");
	}

	// 4. Alternating between multiple seeds and multiple TerrainGenerator instances,
	//    plus returning to a previously visited cell after visiting distant cells.
	{
		TerrainGenerator genA(1337);
		TerrainGenerator genB(42);
		TerrainGenerator genC(-54321);
		TerrainGenerator genA2(1337);
		for (int round = 0; round < 3; ++round)
		{
			CHECK(sameGeo(genA.sampleGeography(probes[0].x, probes[0].z), coldBaseline[0]),
				  "instance A matches baseline");
			CHECK(sameGeo(genB.sampleGeography(probes[7].x, probes[7].z), coldBaseline[7]),
				  "seed B interleaving does not contaminate cache");
			CHECK(sameGeo(genC.sampleGeography(probes[14].x, probes[14].z), coldBaseline[14]),
				  "negative seed C interleaving does not contaminate cache");
			// Visit a distant cell on seed 1337, then return to origin on a second instance.
			(void)genA.sampleGeography(3968, 3584);
			CHECK(sameGeo(genA2.sampleGeography(probes[0].x, probes[0].z), coldBaseline[0]),
				  "revisiting cell on second instance matches baseline");
		}
	}

	for (size_t i = probes.size(); i-- > 0;)
	{
		const auto &p = probes[i];
		TerrainGenerator gen(p.seed);
		for (int repeat = 0; repeat < 2; ++repeat)
			CHECK(sameRelief(gen.sampleRelief(p.x, p.z), relief[i]), "reverse/interleaved warm relief");
	}

	// 5. Multi-threaded execution: 4 threads evaluate the corpus in distinct orders.
	{
		constexpr int kThreads = 4;
		std::array<bool, kThreads> ok{};
		std::vector<std::thread> workers;
		workers.reserve(kThreads);
		for (int t = 0; t < kThreads; ++t)
		{
			workers.emplace_back([&, t]() {
				if ((t & 1) == 0)
					TerrainGenerator::resetDiagnosticCaches();
				bool allMatch = true;
				for (size_t k = 0; k < probes.size(); ++k)
				{
					const size_t idx = (t % 2 == 0) ? k : (probes.size() - 1 - k);
					TerrainGenerator gen(probes[idx].seed);
					const auto got = gen.sampleGeography(probes[idx].x, probes[idx].z);
					const auto r = gen.sampleRelief(probes[idx].x, probes[idx].z);
					const auto &ref = relief[idx];
					if (!sameGeo(got, coldBaseline[idx]) || r.height != ref.height ||
						r.ridge != ref.ridge || r.valley != ref.valley || r.slope != ref.slope)
						allMatch = false;
				}
				ok[static_cast<size_t>(t)] = allMatch;
			});
		}
		for (auto &w : workers) w.join();
		for (int t = 0; t < kThreads; ++t)
			CHECK(ok[static_cast<size_t>(t)], "multi-thread geography evaluation matches baseline");
	}

	// 6. Point/batch parity straddling a real province boundary.
	{
		TerrainGenerator gen(1337);
		const BiomeRegionGrid grid = makeBiomeRegionGrid(float(boundaryX), -1536.f, 1.f, 16, 16);
		std::vector<TerrainGenerator::TerrainSample> batch;
		CHECK(gen.getTerrainSampleRegion(grid, batch), "boundary batch sampling succeeds");
		for (int z = 0; z < grid.height; ++z)
			for (int x = 0; x < grid.width; ++x)
			{
				const glm::ivec2 col = grid.columnAt(x, z);
				const auto &b = batch[static_cast<size_t>(z * grid.width + x)];
				const auto exact = gen.getTerrainSample(col.x, col.y);
				const auto geo = gen.sampleGeography(col.x, col.y);
				CHECK(sameTerrainSample(b, exact),
					  "boundary batch TerrainSample matches point query");
				CHECK(geo.continentality == b.continentality && geo.regionId == b.regionId &&
						  geo.uplift == b.uplift && geo.fragmentation == b.fragmentation &&
						  geo.landFactor == b.landFactor && geo.shelfFactor == b.shelfFactor,
					  "boundary sampleGeography matches batch TerrainSample");
			}
	}
}

void testCanonicalBatchSampleParity()
{
	TerrainGenerator gen(1337);
	struct Case
	{
		float cx, cz, step;
		int w, h;
	};
	constexpr Case kCases[] = {
		{0.0f, 0.0f, 1.0f, 32, 32},
		{-120.5f, 44.25f, 4.0f, 24, 24},
		{0.0f, 0.0f, 32.0f, 24, 24},
		{-2204.0f, -1594.0f, 1.0f, 17, 19}
	};

	for (const auto &c : kCases)
	{
		const BiomeRegionGrid grid = makeBiomeRegionGrid(c.cx, c.cz, c.step, c.w, c.h);
		std::vector<TerrainGenerator::TerrainSample> samples;
		std::vector<BiomeType> biomes;
		TerrainGenerator::BiomeRegionStats sampleStats{};
		TerrainGenerator::BiomeRegionStats biomeStats{};

		CHECK(gen.getTerrainSampleRegion(grid, samples, nullptr, {}, &sampleStats),
			  "getTerrainSampleRegion succeeds");
		CHECK(gen.getBiomeRegion(grid, biomes, nullptr, {}, &biomeStats),
			  "getBiomeRegion succeeds");
		CHECK(samples.size() == biomes.size(), "sample and biome region sizes match");
		CHECK(sampleStats.denseTiles == biomeStats.denseTiles &&
				  sampleStats.fallbackPixels == biomeStats.fallbackPixels,
			  "sample and biome region use identical dense/tiled execution");

		for (int z = 0; z < c.h; ++z)
		{
			for (int x = 0; x < c.w; ++x)
			{
				const size_t idx = static_cast<size_t>(z * c.w + x);
				const glm::ivec2 col = grid.columnAt(x, z);
				const auto exact = gen.getTerrainSample(col.x, col.y);
				CHECK(sameTerrainSample(samples[idx], exact),
					  "batch TerrainSample matches point getTerrainSample bit-for-bit");
				CHECK(samples[idx].biome == biomes[idx],
					  "batch TerrainSample biome matches getBiomeRegion");
			}
		}
	}

	{
		TerrainGenerator::BiomeRegionScratch scratch;
		const BiomeRegionGrid grid = makeBiomeRegionGrid(0.0f, 0.0f, 10.0f, 64, 64);
		std::vector<TerrainGenerator::TerrainSample> samples;
		int polls = 0;
		const bool ok = gen.getTerrainSampleRegion(
			grid, samples, &scratch, [&polls]() { return ++polls == 2; });
		CHECK(!ok, "cancelled getTerrainSampleRegion returns false");
		CHECK(samples.empty(), "cancelled getTerrainSampleRegion clears output");
		CHECK(scratch.temperature.capacity() <= TerrainGenerator::kMaxTileDensePoints,
			  "cancelled getTerrainSampleRegion respects scratch retention bound");
	}
}

// ---------------------------------------------------------------------------
// P2-03: Nearest-rank quantile synthetic verification (N = 0, 1, 2, 5, 20, 100 + outlier)
// ---------------------------------------------------------------------------
void testNearestRankQuantiles()
{
	// N = 0
	{
		const auto q = worldgen_analyzer::computeQuantiles({});
		CHECK(q.count == 0 && q.min == 0.0 && q.max == 0.0, "empty quantiles are zeroed");
	}
	// N = 1
	{
		const auto q = worldgen_analyzer::computeQuantiles({42.0});
		CHECK(q.count == 1 && q.min == 42.0 && q.p50 == 42.0 && q.p95 == 42.0 && q.p99 == 42.0 && q.max == 42.0,
			  "single-sample quantiles equal the sample");
	}
	// N = 2
	{
		const auto q = worldgen_analyzer::computeQuantiles({10.0, 20.0});
		CHECK(q.count == 2 && q.p50 == 10.0 && q.p95 == 20.0 && q.p99 == 20.0,
			  "2-sample nearest-rank captures upper sample at p95/p99");
	}
	// N = 5 with extreme outlier
	{
		const auto q = worldgen_analyzer::computeQuantiles({1.0, 2.0, 3.0, 4.0, 1000.0});
		CHECK(q.count == 5 && q.p50 == 3.0 && q.p95 == 1000.0 && q.p99 == 1000.0 && q.max == 1000.0,
			  "5-sample nearest-rank does not underestimate extreme outlier at p95/p99");
	}
	// N = 20 (1..20)
	{
		std::vector<double> v(20);
		for (size_t i = 0; i < 20; ++i) v[i] = static_cast<double>(i + 1);
		const auto q = worldgen_analyzer::computeQuantiles(v);
		CHECK(q.count == 20 && q.p50 == 10.0 && q.p95 == 19.0 && q.p99 == 20.0,
			  "20-sample nearest-rank: p50=10, p95=19, p99=20");
	}
	// N = 100 (1..100)
	{
		std::vector<double> v(100);
		for (size_t i = 0; i < 100; ++i) v[i] = static_cast<double>(i + 1);
		const auto q = worldgen_analyzer::computeQuantiles(v);
		CHECK(q.count == 100 && q.p05 == 5.0 && q.p50 == 50.0 && q.p90 == 90.0 && q.p95 == 95.0 && q.p99 == 99.0,
			  "100-sample nearest-rank matches exact 1-based ranks");
	}
}

// ---------------------------------------------------------------------------
// P2-04: Synthetic active flow saturation tests
// ---------------------------------------------------------------------------
void testRoutingAndReplay()
{
	using namespace worldgen;
	// The eastern receiver is lower, but a ridge at the midpoint
	// makes the southern valley the better route.
	resetDrainageCache();
	const auto synthetic = [](int x, int z) {
		const int i = drainageCell(x), j = drainageCell(z);
		const float h = i == 0 && j == 0 ? 110.f : i == 1 && j == 0 ? 80.f :
			i == 0 && j == 1 ? 95.f : 130.f;
		return worldgen::DrainageSample{h, 0.f};
	};
	const auto pass = [](int x, int) { return x > 220 ? 160.f : 100.f; };
	const auto route = Drainage(8123, 64, synthetic, pass).link(0,0);
	CHECK(route.dx == 0 && route.dz == 1, "route chooses the open saddle");
	resetDrainageCache();
	CHECK(passageCost(110,80,150) > passageCost(110,95,101) &&
		  passageCost(110,95,65) > passageCost(110,80,92), "prefer a valley to a ridge or fill");

	// P3-02: Synthetic tests covering adaptive third-exit routing fallback.
	{
		const auto threeExitsRelief = [](int x, int z) {
			const int i = drainageCell(x), j = drainageCell(z);
			float h = 150.f;
			if (i == 0 && j == 0) h = 120.f;
			else if (i == 1 && j == 0) h = 80.f;   // lowest (rank ~640)
			else if (i == 0 && j == -1) h = 110.f; // gentlest downhill (rank ~880)
			else if (i == 0 && j == 1) h = 95.f;   // third valid downhill exit
			else if (i == 1 && j == 1) h = 90.f;   // blocked by crossing diagonal against (1,0)
			return worldgen::DrainageSample{h, 0.f};
		};

		// Case A: Both low (1,0) and gentle (0,-1) exceed threshold 35 -> adaptive probes third exit (0,1).
		{
			resetDrainageCache();
			int midpointQueries = 0;
			const auto passA = [&](int x, int z) {
				++midpointQueries;
				if (x >= 280 && z <= 200) return 150.f; // toward (1,0): ridge, cost > 35
				if (z <= 40) return 155.f;               // toward (0,-1): ridge, cost > 35
				if (x <= 200 && z >= 280) return 104.f;  // toward (0,1): smooth valley, cost < 35
				return 90.f;
			};
			const auto routeA = Drainage(8123, 64, threeExitsRelief, passA).link(0, 0);
			CHECK(routeA.dx == 0 && routeA.dz == 1, "adaptive routing selects third low-cost valley exit");
			CHECK(midpointQueries == 3, "adaptive fallback samples only valid 3rd exit (3 midpoint queries total)");
		}

		// Case B1: Lowest exit already costs <= 35 -> no extra midpoint query.
		{
			resetDrainageCache();
			int midpointQueries = 0;
			const auto passB1 = [&](int x, int z) {
				++midpointQueries;
				if (x >= 280 && z <= 200) return 97.f;  // toward (1,0): cost 9.6 <= 35
				if (z <= 40) return 155.f;              // toward (0,-1): ridge
				if (x <= 200 && z >= 280) return 104.f; // toward (0,1): must not be queried
				return 90.f;
			};
			const auto routeB1 = Drainage(8123, 64, threeExitsRelief, passB1).link(0, 0);
			CHECK(routeB1.dx == 1 && routeB1.dz == 0, "keeps low exit when already below threshold");
			CHECK(midpointQueries == 2, "no adaptive probe when low exit cost <= 35");
		}

		// Case B2: Lowest exit > 35, but gentle exit <= 35 -> stops after 2 queries.
		{
			resetDrainageCache();
			int midpointQueries = 0;
			const auto passB2 = [&](int x, int z) {
				++midpointQueries;
				if (x >= 280 && z <= 200) return 150.f; // toward (1,0): ridge, cost > 35
				if (z <= 40) return 112.f;              // toward (0,-1): gentle saddle, cost 2.4 <= 35
				if (x <= 200 && z >= 280) return 104.f; // toward (0,1): must not be queried
				return 90.f;
			};
			const auto routeB2 = Drainage(8123, 64, threeExitsRelief, passB2).link(0, 0);
			CHECK(routeB2.dx == 0 && routeB2.dz == -1, "keeps gentle exit when cost <= 35");
			CHECK(midpointQueries == 2, "no adaptive probe when gentle exit cost <= 35");
		}

		// Case C: Diagonal (1,1) and uphill (-1,0) have ideal midpoints (cost ~0),
		// but violate crossing-diagonal and strict-descent rank constraints -> never probed or chosen.
		{
			resetDrainageCache();
			int midpointQueries = 0;
			bool forbiddenQueried = false;
			const auto passC = [&](int x, int z) {
				++midpointQueries;
				if (x >= 280 && z >= 280) { forbiddenQueried = true; return 102.f; } // (1,1) diag-blocked
				if (x <= 40) { forbiddenQueried = true; return 117.f; }               // (-1,0) uphill
				if (x >= 280 && z <= 200) return 150.f;                              // (1,0) cost > 35
				if (z <= 40) return 155.f;                                             // (0,-1) cost > 35
				if (x <= 200 && z >= 280) return 135.f;                              // (0,1) high cost, still < (1,0)
				return 90.f;
			};
			const auto routeC = Drainage(8123, 64, threeExitsRelief, passC).link(0, 0);
			CHECK(routeC.dx == 0 && routeC.dz == 1, "adaptive routing respects diagonal and uphill rank guards");
			CHECK(!forbiddenQueried && midpointQueries == 3,
				  "diagonal-blocked and uphill neighbors are never probed adaptively");
		}
		resetDrainageCache();
	}
	for (int cap : {catchmentCap, dischargeCap})
	{
		std::array<size_t, catchmentCap+1> bins{};
		CHECK(!worldgen_analyzer::computeActiveFlowSaturation(bins, cap).defined, "empty population");
		bins[cap] = 4;
		CHECK(worldgen_analyzer::computeActiveFlowSaturation(bins, cap).activeSaturationPct == 100, "full cap");
		bins[cap-1] = 1;
		bins[3] = 3;
		CHECK(worldgen_analyzer::computeActiveFlowSaturation(bins, cap).activeSaturationPct == 50, "mixed cap");
	}
	for (auto [seed,x,z] : std::array<std::array<int,3>,3>{{{987654,4,-22},{42,2,-2},{202607,0,15}}})
	{
		TerrainGenerator terrain(seed);
		const auto node = terrain.drainageNode(x,z);
		const int left = node.x - int(uint32_t(node.x) % 16);
		const int top = node.z - int(uint32_t(node.z) % 16);
		const auto anchor = computeAnchorHashes(terrain,left,top);
		TerrainGenerator::resetDiagnosticCaches();
		TerrainGenerator other(seed+1);
		for (int i=32;i>=0;--i) other.drainageNode(x+i,z-i);
		const auto replay = computeAnchorHashes(terrain,left,top);
		CHECK(anchor.chunkHash == replay.chunkHash && anchor.drainageHash == replay.drainageHash &&
			  anchor.sampleHash == replay.sampleHash, "hydrology anchor survives eviction");
	}

}

void testActiveFlowSaturation()
{
	// Empty active population -> undefined.
	{
		const std::array<size_t, worldgen::catchmentCap + 1> empty{};
		const auto s = worldgen_analyzer::computeActiveFlowSaturation(empty, 6);
		CHECK(!s.defined && s.activeNodes == 0 && s.activeSaturatedNodes == 0,
			  "0 active nodes -> saturation undefined");
	}
	// Partial saturation: 2/10 = 20%.
	{
		const std::array<size_t, worldgen::catchmentCap + 1> hist{0, 3, 2, 1, 1, 1, 2};
		const auto s = worldgen_analyzer::computeActiveFlowSaturation(hist, 6);
		CHECK(s.defined && s.activeNodes == 10 && s.activeSaturatedNodes == 2 &&
				  std::abs(s.activeSaturationPct - 20.0) < 1e-6,
			  "2/10 active saturated nodes = 20%");
	}
	// Full saturation: 5/5 = 100%.
	{
		const std::array<size_t, worldgen::catchmentCap + 1> hist{0, 0, 0, 0, 0, 0, 5};
		const auto s = worldgen_analyzer::computeActiveFlowSaturation(hist, 6);
		CHECK(s.defined && s.activeNodes == 5 && s.activeSaturatedNodes == 5 &&
				  std::abs(s.activeSaturationPct - 100.0) < 1e-6,
			  "5/5 active saturated nodes = 100%");
	}
}

// ---------------------------------------------------------------------------
// P3-01: Synthetic rasterized hydrology link connectivity tests
// ---------------------------------------------------------------------------
void testSyntheticRasterConnectivity()
{
	constexpr int W = 9, H = 9;
	// 1. Continuous monotonically descending path from (1,4) level 70 -> (7,4) level 66.
	{
		std::vector<int> wl(W * H, 0);
		wl[4 * W + 1] = 70; wl[4 * W + 2] = 70; wl[4 * W + 3] = 68;
		wl[4 * W + 4] = 68; wl[4 * W + 5] = 67; wl[4 * W + 6] = 66; wl[4 * W + 7] = 66;
		CHECK(worldgen_analyzer::checkRasterLinkConnectivity(wl, W, H, 1, 4, 7, 4, 66),
			  "continuous descending path is connected");
	}
	// 2. Broken path (dry gap at x=4).
	{
		std::vector<int> wl(W * H, 0);
		wl[4 * W + 1] = 70; wl[4 * W + 2] = 70; wl[4 * W + 3] = 68;
		wl[4 * W + 4] = 0; // dry gap
		wl[4 * W + 5] = 67; wl[4 * W + 6] = 66; wl[4 * W + 7] = 66;
		CHECK(!worldgen_analyzer::checkRasterLinkConnectivity(wl, W, H, 1, 4, 7, 4, 66),
			  "broken dry gap is detected as disconnected");
	}
	// 3. Non-monotonic path (uphill barrier at x=4: 68 -> 71 -> 67).
	{
		std::vector<int> wl(W * H, 0);
		wl[4 * W + 1] = 70; wl[4 * W + 2] = 70; wl[4 * W + 3] = 68;
		wl[4 * W + 4] = 71; // uphill barrier > curLvl (68)
		wl[4 * W + 5] = 67; wl[4 * W + 6] = 66; wl[4 * W + 7] = 66;
		CHECK(!worldgen_analyzer::checkRasterLinkConnectivity(wl, W, H, 1, 4, 7, 4, 66),
			  "non-monotonic uphill barrier is detected as disconnected");
	}
}

// ---------------------------------------------------------------------------
// P2-06: CLI / numeric bounds & minimum allowed grid dimensions
// ---------------------------------------------------------------------------
void testConfigBoundsAndMinimalGrid()
{
	std::string err;
	// Minimum allowed 4x4 grid must succeed cleanly without std::clamp UB,
	// marking local relief & prominence unavailable.
	{
		worldgen_analyzer::AnalyzerConfig cfg{};
		cfg.seed = 1337;
		cfg.width = 4;
		cfg.height = 4;
		cfg.step = 1;
		cfg.writeMaps = false;
		cfg.writeReport = false;
		worldgen_analyzer::AnalyzerReport rep{};
		CHECK(worldgen_analyzer::runAnalysis(cfg, rep, err),
			  "minimum 4x4 grid succeeds cleanly: " << err);
		CHECK(!rep.relief.localReliefAvailable && !rep.relief.prominenceAvailable,
			  "4x4 grid marks local relief and prominence unavailable");
		CHECK(rep.hydrology.rasterLinkConnectivityStatus ==
				  worldgen_analyzer::ConnectivityStatus::NoEligibleLinks,
			  "4x4 grid reports no_eligible_links rather than failure");
	}

	// Invalid configs rejected cleanly.
	{
		worldgen_analyzer::AnalyzerConfig bad{};
		bad.width = 3; bad.height = 3;
		CHECK(!worldgen_analyzer::validateAnalyzerConfig(bad, err), "width=3 rejected");

		bad = {};
		bad.step = 0;
		CHECK(!worldgen_analyzer::validateAnalyzerConfig(bad, err), "step=0 rejected");

		bad = {};
		bad.centerX = 20000000;
		CHECK(!worldgen_analyzer::validateAnalyzerConfig(bad, err), "extreme centerX rejected");

		bad = {};
		bad.centerZ = -20000000;
		CHECK(!worldgen_analyzer::validateAnalyzerConfig(bad, err), "extreme negative centerZ rejected");

		bad = {};
		bad.centerX = 7999000;
		bad.width = 256;
		bad.step = 64;
		CHECK(!worldgen_analyzer::validateAnalyzerConfig(bad, err), "window crossing safe limit rejected");

		bad = {};
		bad.chunkGrid = 100;
		CHECK(!worldgen_analyzer::validateAnalyzerConfig(bad, err), "chunkGrid=100 rejected");
	}

	// Invalid perf configs rejected cleanly.
	{
		worldgen_analyzer::PerfBenchmarkConfig pbad{};
		pbad.chunkGrid = 1;
		CHECK(!worldgen_analyzer::validatePerfConfig(pbad, err), "perf chunkGrid=1 rejected");

		pbad = {};
		pbad.mapIterations = 0;
		CHECK(!worldgen_analyzer::validatePerfConfig(pbad, err), "perf mapIterations=0 rejected");

		pbad = {};
		pbad.mapSize = 8;
		CHECK(!worldgen_analyzer::validatePerfConfig(pbad, err), "perf mapSize=8 rejected");

		pbad = {};
		pbad.pointSamples = 50000;
		CHECK(!worldgen_analyzer::validatePerfConfig(pbad, err), "perf pointSamples=50000 rejected");
	}
}

void testConnectedComponentsBoundaryCensoring()
{
	constexpr int W = 8, H = 8, kStep = 4;
	std::vector<uint8_t> labels(static_cast<size_t>(W) * H, 0);
	labels[0 * W + 0] = 1;
	labels[0 * W + 1] = 1;
	labels[2 * W + 2] = 1;
	labels[2 * W + 3] = 1;
	labels[3 * W + 2] = 1;
	labels[3 * W + 3] = 1;
	labels[5 * W + 5] = 1;

	const auto summary = worldgen_analyzer::computeLabelComponents(labels, W, H, kStep, 1);
	CHECK(summary.totalComponents == 3, "3 total components detected");
	CHECK(summary.interiorComponents == 2, "2 uncensored interior components detected");
	CHECK(summary.boundaryComponents == 1, "1 boundary-censored component detected");
	CHECK(summary.singleSampleInteriorComponents == 1, "1 single-sample interior speck detected");
	CHECK(summary.interiorAreaMin == 16, "interior min area = 1 * 4^2 = 16");
	CHECK(summary.interiorAreaMax == 64, "interior max area = 4 * 4^2 = 64");
	CHECK(summary.allMaxArea == 64, "largest component overall = 64");
}

void testLandmarkDiagnostics()
{
	using namespace worldgen_analyzer;
	for (const auto &site : std::array<std::array<int, 3>, 3>{{
		{1337, -391, 1045}, {-54321, 1016, 715}, {202607, -493, -434}}})
	{
		AnalyzerConfig cfg{};
		cfg.seed = site[0];
		cfg.centerX = site[1];
		cfg.centerZ = site[2];
		cfg.width = cfg.height = 128;
		cfg.step = 1;
		cfg.chunkGrid = 1;
		AnalyzerReport dense, spaced;
		std::string err;
		CHECK(runAnalysis(cfg, dense, err), "landmark analysis " << err);
		cfg.step = 16;
		cfg.width = cfg.height = 8;
		cfg.chunkGrid = 0;
		CHECK(runAnalysis(cfg, spaced, err), "sparse regional analysis " << err);
		CHECK(dense.landmarksComplete && dense.landmarks.size() == 1 &&
			  dense.landmarks == spaced.landmarks, "regional catalog independent of pixel cadence");
		if (dense.landmarks.empty()) continue;
		const auto &p = dense.landmarks.front();
		CHECK(p.x == site[1] && p.z == site[2] && p.minX == p.x - 24 &&
			  p.maxZ == p.z + (p.family == "arch" ? 10 : 16), "inclusive footprint");
		CHECK(formatReportJson(dense).find("\"family\":\"" + p.family + "\"") != std::string::npos,
			  "regional family serialized");

		// Independent v9 reference from the actual pre-composition voxel bytes.
		TerrainGenerator gen(cfg.seed);
		ChunkData chunk;
		chunk.voxels.resize(CHUNK_VOLUME);
		ChunkNeighborBorders shell;
		std::array<Voxel, CHUNK_VOLUME> before{};
		std::array<int, 256> substrate{};
		ChunkGenerationTarget target{std::span<Voxel, CHUNK_VOLUME>(chunk.voxels), &shell,
			chunk.biomes, chunk.heightMap, chunk.grassColors, chunk.foliageColors};
		target.beforeLandmark = &before;
		target.substrateHeights = &substrate;
		gen.generateChunkInto(p.x & ~15, p.z & ~15, target);
		uint64_t candidates = 0, air = 0, inflated = 0;
		for (int i = 0; i < 256; ++i)
		{
			for (int y = TerrainGenerator::BEDROCK_LEVEL + 1; y <= std::min(95, substrate[i] - 8); ++y)
			{
				++candidates;
				if (before[256 * y + i].type == AIR) ++air;
			}
			inflated += std::min(95, chunk.heightMap[i] - 8) - std::min(95, substrate[i] - 8);
		}
		CHECK(chunk.heightMap != substrate && (cfg.seed == 202607 || inflated > 0),
			  "landmark changes physical top, with a binding 95 cap at high altitude");
		CHECK(dense.voxelAudit.caveCandidateVoxels == candidates &&
			  std::abs(dense.voxelAudit.caveAirPct - 100.0 * double(air) / double(candidates)) < 1e-10,
			  "underground counts and air are independent of exposed rock and arch window");
	}
}

void testAnalyzerEndToEndDeterminismAndOutputs()
{
	namespace fs = std::filesystem;
	const fs::path tmpDir = fs::temp_directory_path() / "ft_vox_test_worldgen_analyzer";
	std::error_code ec;
	fs::remove_all(tmpDir, ec);

	worldgen_analyzer::AnalyzerConfig cfg{};
	cfg.seed = 1337;
	cfg.centerX = 464;
	cfg.centerZ = -224;
	cfg.width = 48;
	cfg.height = 48;
	cfg.step = 1;
	cfg.presetName = "local";
	cfg.outDir = (tmpDir / "run1").string();
	cfg.writeCsv = true;
	cfg.writeMaps = true;
	cfg.writeReport = true;
	cfg.chunkGrid = 2;
	cfg.chunkStride = 1;

	worldgen_analyzer::AnalyzerReport r1{}, r2{};
	std::string err;
	CHECK(worldgen_analyzer::runAnalysis(cfg, r1, err), "first analyzer run succeeds: " << err);

	cfg.outDir = (tmpDir / "run2").string();
	CHECK(worldgen_analyzer::runAnalysis(cfg, r2, err), "second analyzer run succeeds: " << err);

	CHECK(r1.generatorVersion == 11, "report records generator version 11");
	CHECK(r1.worldMinX == r2.worldMinX && r1.worldMaxX == r2.worldMaxX &&
			  r1.worldMinZ == r2.worldMinZ && r1.worldMaxZ == r2.worldMaxZ,
		  "report world bounds are deterministic");

	size_t links = 0;
	for (size_t count : r1.hydrology.orders) links += count;
	CHECK(links == r1.hydrology.activeLinks && links == r1.hydrology.nominalWidthBlocks.count,
		  "each active link has one order and one nominal width");
	// P2-04 invariant: active flow histogram sums exactly to activeNodes.
	size_t dischargeSum = 0;
	for (size_t c : r1.hydrology.dischargeHistogram) dischargeSum += c;
	CHECK(dischargeSum == r1.hydrology.activeNodes, "one discharge bin per active node");
	size_t activeHistSum = 0;
	for (size_t c : r1.hydrology.flowHistogramActive) activeHistSum += c;
	CHECK(activeHistSum == r1.hydrology.activeNodes,
		  "flowHistogramActive sums exactly to activeNodes");
	CHECK(r1.hydrology.activeFlowSaturation.activeNodes == r1.hydrology.activeNodes,
		  "activeFlowSaturation denominator matches activeNodes");

	// P3-01 / P3-03 invariant: voxel audit denominators populated and mutually exclusive.
	CHECK(r1.voxelAudit.enabled && r1.voxelAudit.chunksSampled == 4 &&
			  r1.voxelAudit.heightDeltaColumnsCompared == 16 &&
			  r1.voxelAudit.surfaceMaterialColumnsCompared == 16 &&
			  r1.voxelAudit.surfaceMaterialUnexplainedMismatches == 0 &&
			  r1.voxelAudit.surfaceMaterialExactMatches +
					  r1.voxelAudit.surfaceMaterialPossiblePerturb3d +
					  r1.voxelAudit.surfaceMaterialPossibleCave +
					  r1.voxelAudit.surfaceMaterialPossibleDecoration +
					  r1.voxelAudit.surfaceMaterialUnexplainedMismatches ==
				  r1.voxelAudit.surfaceMaterialColumnsCompared &&
			  r1.voxelAudit.caveCandidateVoxels > 0,
		  "voxel audit populates explicit denominators with mutually exclusive heuristic counters");

	// P3-05 invariant: longest chain deterministic.
	CHECK(r1.hydrology.longestChain.present == r2.hydrology.longestChain.present &&
			  r1.hydrology.longestChain.hops == r2.hydrology.longestChain.hops &&
			  r1.hydrology.longestChain.startX == r2.hydrology.longestChain.startX &&
			  r1.hydrology.longestChain.startZ == r2.hydrology.longestChain.startZ,
		  "longest drainage chain is deterministic");

	const char *kFiles[] = {
		"report.json", "summary.md", "samples.csv",
		"provinces.png", "geography.png", "geology.png", "potential_lithology.png", "materials.png",
		"height.png", "shaded_relief.png", "continentality.png",
		"climate.png", "biome.png", "relief_profile.png", "drainage.png"};
	constexpr uint8_t kPngSig[8] = {137, 80, 78, 71, 13, 10, 26, 10};

	for (const char *name : kFiles)
	{
		const fs::path p1 = tmpDir / "run1" / name;
		const fs::path p2 = tmpDir / "run2" / name;
		CHECK(fs::exists(p1) && fs::file_size(p1) > 0, "artifact written: " << name);
		CHECK(fs::exists(p2) && fs::file_size(p2) > 0, "second run artifact written: " << name);

		std::ifstream f1(p1, std::ios::binary);
		std::ifstream f2(p2, std::ios::binary);
		std::vector<uint8_t> b1((std::istreambuf_iterator<char>(f1)), {});
		std::vector<uint8_t> b2((std::istreambuf_iterator<char>(f2)), {});
		if (std::string_view(name).ends_with(".png"))
		{
			CHECK(b1.size() > 32 && std::memcmp(b1.data(), kPngSig, 8) == 0,
				  "valid PNG signature: " << name);
			CHECK(b1 == b2, "PNG output is byte-identical across runs: " << name);
		}
		else if (std::string_view(name) == "samples.csv")
		{
			CHECK(b1 == b2, "CSV output is byte-identical across runs");
		}
	}

	// Fast perf profile in unit tests (keeps CTest ~1-2s).
	worldgen_analyzer::PerfBenchmarkConfig pcfg{};
	pcfg.seed = 1337;
	pcfg.chunkGrid = 2;
	pcfg.microChunkSamples = 4;
	pcfg.pointSamples = 20;
	pcfg.mapIterations = 2;
	pcfg.mapSize = 64;
	const auto perf = worldgen_analyzer::runPerfBenchmark(pcfg);
	CHECK(perf.ok && perf.generatorVersion == 11 && !perf.cases.empty(),
		  "fast perf benchmark succeeds and records cases");
	CHECK(perf.drainageCacheBytesPerWorker == TerrainGenerator::drainageCacheBytes(),
		  "perf benchmark reports drainage cache footprint");
	CHECK(perf.provinceCacheBytesPerWorker == TerrainGenerator::provinceCacheBytes() &&
			  perf.provinceCacheBytesPerWorker > 0,
		  "perf benchmark automatically reports province cache footprint");
	CHECK(perf.geologyCacheBytesPerWorker == TerrainGenerator::geologyCacheBytes() &&
			  perf.geologyCacheBytesPerWorker > 0,
		  "perf benchmark automatically reports geology cache footprint");
	CHECK(perf.workerCacheBytesPerWorker == TerrainGenerator::workerCacheBytes() &&
			  perf.workerCacheBytesPerWorker ==
				  perf.drainageCacheBytesPerWorker + perf.provinceCacheBytesPerWorker +
					  perf.geologyCacheBytesPerWorker &&
			  perf.workerCacheBytesPerWorker <= 256u * 1024u,
		  "perf benchmark reports combined worker cache total within 256 KiB soft budget");

	const std::string perfJson = worldgen_analyzer::formatPerfJson(perf);
	CHECK(perfJson.find("\"schema_version\": 2") != std::string::npos &&
			  perfJson.find("\"quantile_method\": \"nearest_rank\"") != std::string::npos &&
			  perfJson.find("\"province_cache_per_worker\":") != std::string::npos &&
			  perfJson.find("\"worldgen_cache_total_per_worker\":") != std::string::npos &&
			  perfJson.find("micro_chunk_cold") != std::string::npos &&
			  perfJson.find("micro_chunk_warm") != std::string::npos &&
			  perfJson.find("micro_point_getBiomeAt_cold") != std::string::npos &&
			  perfJson.find("stream_chunk_adjacent_pass1_empty_cache") != std::string::npos &&
			  perfJson.find("stream_chunk_dispersed_pass2_reused_cache") != std::string::npos &&
			  perfJson.find("map_biome_256_zoom0.10_tiled_cold") != std::string::npos,
		  "perf JSON includes v2 schema, nearest_rank, micro, streaming, and map cases");

	fs::remove_all(tmpDir, ec);
}

void testLakeMeasurementSeparation()
{
	using namespace worldgen_analyzer;
	TerrainGenerator gen(42);

	// 1. Valid active terminal lake measurement.
	worldgen::DrainageNode realLake{};
	bool foundLake = false;
	for (int cz = -8; cz <= 8 && !foundLake; ++cz)
	{
		for (int cx = -8; cx <= 8 && !foundLake; ++cx)
		{
			const auto n = gen.drainageNode(cx, cz);
			if (n.active(TerrainGenerator::SEA_LEVEL) && n.terminal() && n.elevation > TerrainGenerator::SEA_LEVEL)
			{
				realLake = n;
				foundLake = true;
			}
		}
	}
	CHECK(foundLake, "found active inland terminal lake on seed 42");
	const LakeMeasurement validM = measureLake(gen, realLake);
	CHECK(validM.ok && validM.area > 0 && validM.depth > 0,
		  "valid lake measurement succeeds with positive area and depth");

	// 2. Genuinely empty basin (valid query at a dry column).
	worldgen::DrainageNode dryBasin{};
	bool foundDry = false;
	for (int cz = -4; cz <= 4 && !foundDry; ++cz)
	{
		for (int cx = -4; cx <= 4 && !foundDry; ++cx)
		{
			const auto n = gen.drainageNode(cx, cz);
			const auto s = gen.getTerrainSample(n.x, n.z);
			if (n.elevation > TerrainGenerator::SEA_LEVEL + 5 && s.waterLevel == 0)
			{
				dryBasin = n;
				dryBasin.dx = 0;
				dryBasin.dz = 0;
				foundDry = true;
			}
		}
	}
	CHECK(foundDry, "found dry column for empty basin measurement");
	const LakeMeasurement emptyM = measureLake(gen, dryBasin);
	CHECK(emptyM.ok && emptyM.area == 0 && emptyM.depth == 0,
		  "genuinely empty basin returns ok=true with zero area and depth");

	// 3. Query failure path (canonical getTerrainSampleRegion returns false).
	const LakeMeasurement failedM = measureLake(gen, realLake, []() { return true; });
	CHECK(!failedM.ok && failedM.area == 0 && failedM.depth == 0,
		  "failed canonical query returns ok=false rather than empty zero");

	// 4. Accounting: failed measurements never pollute distributions or arrive counts.
	HydrologyMetrics onlyFailed{};
	onlyFailed.activeChains = 4;
	std::vector<double> failedAreas, failedDepths;
	recordTerminalLakeMeasurement(onlyFailed, failedAreas, failedDepths, failedM);
	recordChainLakeArrival(onlyFailed, failedM);
	onlyFailed.lakeArea = computeQuantiles(std::move(failedAreas));
	onlyFailed.lakeDepth = computeQuantiles(std::move(failedDepths));
	onlyFailed.lakeMeasurementStatus = classifyLakeMeasurementStatus(onlyFailed);
	CHECK(onlyFailed.inlandTerminalLakes == 1 &&
			  onlyFailed.lakeMeasurementsSucceeded == 0 &&
			  onlyFailed.lakeMeasurementsEmpty == 0 &&
			  onlyFailed.lakeMeasurementsFailed == 1 &&
			  onlyFailed.chainsToUnmeasuredLake == 1 &&
			  onlyFailed.chainsToConnectedLake == 0 &&
			  onlyFailed.lakeArea.count == 0 &&
			  onlyFailed.lakeDepth.count == 0 &&
			  onlyFailed.lakeMeasurementStatus == "unavailable" &&
			  !onlyFailed.chainReachingOceanOrConnectedLakeAvailable,
		  "failed lake query does not pollute distributions or simulate a small basin");

	AnalyzerReport repFailed{};
	repFailed.config.width = 4;
	repFailed.config.height = 4;
	repFailed.config.step = 8;
	repFailed.hydrology = onlyFailed;
	const std::string jsonFailed = formatReportJson(repFailed);
	const std::string mdFailed = formatReportMarkdown(repFailed);
	CHECK(jsonFailed.find("\"lake_measurement_status\": \"unavailable\"") != std::string::npos &&
			  jsonFailed.find("\"lake_measurements_failed\": 1") != std::string::npos &&
			  jsonFailed.find("\"chains_to_unmeasured_lake\": 1") != std::string::npos &&
			  jsonFailed.find("\"chain_reaching_ocean_or_connected_lake_pct\": null") != std::string::npos &&
			  mdFailed.find("N/A (1 unmeasured)") != std::string::npos,
		  "JSON and Markdown report unavailable lake arrival proportion explicitly");

	// 5. Mixed accounting: valid + empty + failed stays partial with count == 2.
	HydrologyMetrics mixed{};
	std::vector<double> mixedAreas, mixedDepths;
	recordTerminalLakeMeasurement(mixed, mixedAreas, mixedDepths, validM);
	recordTerminalLakeMeasurement(mixed, mixedAreas, mixedDepths, emptyM);
	recordTerminalLakeMeasurement(mixed, mixedAreas, mixedDepths, failedM);
	mixed.lakeArea = computeQuantiles(std::move(mixedAreas));
	mixed.lakeDepth = computeQuantiles(std::move(mixedDepths));
	mixed.lakeMeasurementStatus = classifyLakeMeasurementStatus(mixed);
	CHECK(mixed.inlandTerminalLakes == 3 &&
			  mixed.lakeMeasurementsSucceeded == 2 &&
			  mixed.lakeMeasurementsEmpty == 1 &&
			  mixed.lakeMeasurementsFailed == 1 &&
			  mixed.lakeArea.count == 2 &&
			  mixed.lakeDepth.count == 2 &&
			  mixed.lakeArea.min == 0.0 &&
			  mixed.lakeArea.max == static_cast<double>(validM.area) &&
			  mixed.lakeMeasurementStatus == "partial",
		  "mixed lake measurements separate valid, empty, and failed counts");
}

void testRegionalGeologyAndStrata()
{
	auto sameGeology = [](const worldgen::GeologySample &a, const worldgen::GeologySample &b) {
		return a.provinceId == b.provinceId &&
			   a.dominant == b.dominant &&
			   a.weights == b.weights &&
			   a.strataDipX == b.strataDipX &&
			   a.strataDipZ == b.strataDipZ &&
			   a.strataWarp == b.strataWarp &&
			   a.hardness == b.hardness &&
			   a.karstPotential == b.karstPotential &&
			   a.volcanicPotential == b.volcanicPotential &&
			   a.mineralRichness == b.mineralRichness &&
			   a.strataOffset == b.strataOffset &&
			   a.macroPatch == b.macroPatch &&
			   a.mesoPatch == b.mesoPatch &&
			   a.finePatch == b.finePatch;
	};

	TerrainGenerator gen(1337);
	TerrainGenerator gen2(1337);

	// 1. Determinism, cache-reset invariance, multi-seed interleaving, order independence,
	//    negative/distant coordinates, and full GeologySample field coverage (P3-03).
	const std::array<std::pair<int, int>, 10> kCoords = {{
		{0, 0}, {-1, -1}, {-16, 16}, {15, -17},
		{-500000, -500000}, {500000, -123456}, {-2000000, 1500000},
		{-1280, 1280}, {2560, -2560}, {1181, 492}
	}};
	std::array<worldgen::GeologySample, 10> refSamples{};
	for (size_t i = 0; i < kCoords.size(); ++i)
	{
		const auto [x, z] = kCoords[i];
		const auto a = gen.sampleGeology(x, z);
		refSamples[i] = a;
		TerrainGenerator::resetDiagnosticCaches();
		const auto b = gen2.sampleGeology(x, z);
		CHECK(a.provinceId != 0 && sameGeology(a, b),
			  "sampleGeology is deterministic across all fields and cache resets");
		CHECK(worldgen::geologyProvinceId(x, z, 1337) == a.provinceId,
			  "geologyProvinceId matches sampleGeology.provinceId");
		CHECK(gen.getTerrainSample(x, z).geologyId == a.provinceId,
			  "TerrainSample.geologyId matches sampleGeology.provinceId");

		float sum = 0.f;
		for (float w : a.weights)
		{
			CHECK(w >= 0.f && w <= 1.f, "geology province weight in [0,1]");
			sum += w;
		}
		CHECK(std::abs(sum - 1.f) < 1e-4f, "geology province weights sum to 1");
		CHECK(a.strataDipX >= -0.1601f && a.strataDipX <= 0.1601f &&
				  a.strataDipZ >= -0.1601f && a.strataDipZ <= 0.1601f &&
				  a.strataWarp >= 0.f && a.strataWarp <= 1.f &&
				  a.hardness >= 0.f && a.hardness <= 1.f &&
				  a.karstPotential >= 0.f && a.karstPotential <= 1.f &&
				  a.volcanicPotential >= 0.f && a.volcanicPotential <= 1.f &&
				  a.mineralRichness >= -1.f && a.mineralRichness <= 1.f &&
				  a.macroPatch >= -1.f && a.macroPatch <= 1.f &&
				  a.mesoPatch >= -1.f && a.mesoPatch <= 1.f &&
				  a.finePatch >= -1.f && a.finePatch <= 1.f,
			  "all geology trait fields remain in documented bounds");
	}

	// Reverse + dispersed order + multi-seed interleaving on the same thread (no manual reset).
	TerrainGenerator gen42(42);
	TerrainGenerator genNeg(-54321);
	const std::array<size_t, 10> kDispersedOrder = {9, 2, 7, 0, 5, 8, 1, 6, 3, 4};
	for (size_t idx : kDispersedOrder)
	{
		const auto [x, z] = kCoords[idx];
		(void)gen42.sampleGeology(x, z);
		(void)genNeg.sampleGeology(x + 17, z - 31);
		const auto cur = gen.sampleGeology(x, z);
		CHECK(sameGeology(cur, refSamples[idx]),
			  "sampleGeology survives dispersed order and multi-seed interleaving on same thread");
		CHECK(worldgen::geologyProvinceId(x, z, 1337) == refSamples[idx].provinceId,
			  "geologyProvinceId survives multi-seed interleaving");
	}

	// Concurrent multi-thread evaluation (4 threads, mixed seeds and reverse/forward orders).
	{
		bool threadOk[4] = {true, true, true, true};
		std::thread workers[4];
		for (int t = 0; t < 4; ++t)
		{
			workers[t] = std::thread([&, t]() {
				TerrainGenerator local1337(1337);
				TerrainGenerator localOther(1337 + t * 97 + 1);
				for (int iter = 0; iter < 4; ++iter)
				{
					if ((iter + t) % 2 == 0)
						TerrainGenerator::resetDiagnosticCaches();
					for (size_t step = 0; step < kCoords.size(); ++step)
					{
						const size_t i = (t & 1) ? (kCoords.size() - 1 - step) : step;
						const auto [x, z] = kCoords[i];
						(void)localOther.sampleGeology(x + t * 19, z - t * 23);
						const auto got = local1337.sampleGeology(x, z);
						if (!sameGeology(got, refSamples[i]) ||
							worldgen::geologyProvinceId(x, z, 1337) != refSamples[i].provinceId)
							threadOk[t] = false;
					}
				}
			});
		}
		for (auto &w : workers) w.join();
		CHECK(threadOk[0] && threadOk[1] && threadOk[2] && threadOk[3],
			  "sampleGeology and geologyProvinceId are deterministic across concurrent threads");
	}

	// 2. Unbiased province site distribution across 6,400 independent Voronoi sites (P3-01).
	{
		std::array<size_t, worldgen::kGeologyProvinceCount> siteCounts{};
		constexpr int kSeeds[4] = {1337, 42, 863251, -54321};
		constexpr int kGridHalf = 20; // 40 x 40 = 1600 sites per seed -> 6400 total
		size_t totalSites = 0;
		for (int seed : kSeeds)
		{
			for (int iz = -kGridHalf; iz < kGridHalf; ++iz)
			{
				for (int ix = -kGridHalf; ix < kGridHalf; ++ix)
				{
					const auto &stencil = worldgen::ensureGeologyStencil(ix, iz, seed);
					// sites[4] is (i=0, j=0), the unique site for cell (ix, iz).
					++siteCounts[static_cast<size_t>(stencil.sites[4].primary)];
					++totalSites;
				}
			}
		}
		constexpr std::array<double, worldgen::kGeologyProvinceCount> kTargetPct = {
			25.0, 22.0, 23.0, 15.0, 15.0};
		for (size_t p = 0; p < worldgen::kGeologyProvinceCount; ++p)
		{
			const double pct = 100.0 * static_cast<double>(siteCounts[p]) / static_cast<double>(totalSites);
			CHECK(std::abs(pct - kTargetPct[p]) <= 2.5,
				  "geology site distribution unbiased for "
					  << worldgen::geologyProvinceName(static_cast<worldgen::GeologyProvince>(p))
					  << ": got " << pct << "% target " << kTargetPct[p] << "%");
		}
	}

	// 3. All 5 geological provinces reachable across a macro window and independent of climate.
	std::array<size_t, worldgen::kGeologyProvinceCount> counts{};
	size_t plainsGeoDistinct = 0;
	std::vector<uint32_t> plainsGeoIds;
	for (int gz = -6400; gz <= 6400; gz += 256)
	{
		for (int gx = -6400; gx <= 6400; gx += 256)
		{
			const auto g = gen.sampleGeology(gx, gz);
			++counts[static_cast<size_t>(g.dominant)];
			if (gen.getBiomeAt(gx, gz) == BIOME_PLAINS)
				plainsGeoIds.push_back(g.provinceId);
		}
	}
	for (size_t p = 0; p < worldgen::kGeologyProvinceCount; ++p)
		CHECK(counts[p] > 0, "all 5 geological provinces appear across macro window");
	std::sort(plainsGeoIds.begin(), plainsGeoIds.end());
	plainsGeoIds.erase(std::unique(plainsGeoIds.begin(), plainsGeoIds.end()), plainsGeoIds.end());
	plainsGeoDistinct = plainsGeoIds.size();
	CHECK(plainsGeoDistinct >= 4, "geological provinces vary independently of climate/biome");

	// 4. Continuity across real rotated geological grid boundaries along BOTH X and Z axes (P3-03).
	{
		// Inverse of u = (12x + 5z) / (13*1280), v = (12z - 5x) / (13*1280):
		// x = (12*u - 5*v) * 1280 / 13, z = (5*u + 12*v) * 1280 / 13.
		const std::array<std::pair<int, int>, 6> kRotatedCells = {{
			{1, 0}, {0, 1}, {-1, 0}, {0, -1}, {1, 1}, {-2, 3}
		}};
		float maxStrataStep = 0.f;
		float maxWeightStep = 0.f;
		float maxTraitStep = 0.f;
		auto checkStep = [&](const worldgen::GeologySample &a, const worldgen::GeologySample &b) {
			maxStrataStep = std::max(maxStrataStep, std::abs(b.strataOffset - a.strataOffset));
			for (size_t p = 0; p < worldgen::kGeologyProvinceCount; ++p)
				maxWeightStep = std::max(maxWeightStep, std::abs(b.weights[p] - a.weights[p]));
			maxTraitStep = std::max({maxTraitStep,
				std::abs(b.strataDipX - a.strataDipX),
				std::abs(b.strataDipZ - a.strataDipZ),
				std::abs(b.strataWarp - a.strataWarp),
				std::abs(b.hardness - a.hardness),
				std::abs(b.karstPotential - a.karstPotential),
				std::abs(b.volcanicPotential - a.volcanicPotential),
				std::abs(b.mineralRichness - a.mineralRichness)});
		};
		for (const auto &[uInt, vInt] : kRotatedCells)
		{
			const int bx = static_cast<int>(std::lround((12.0 * uInt - 5.0 * vInt) * (1280.0 / 13.0)));
			const int bz = static_cast<int>(std::lround((5.0 * uInt + 12.0 * vInt) * (1280.0 / 13.0)));
			// Step across boundary along X
			auto prevX = gen.sampleGeology(bx - 16, bz);
			for (int dx = -15; dx <= 16; ++dx)
			{
				const auto cur = gen.sampleGeology(bx + dx, bz);
				checkStep(prevX, cur);
				prevX = cur;
			}
			// Step across boundary along Z
			auto prevZ = gen.sampleGeology(bx, bz - 16);
			for (int dz = -15; dz <= 16; ++dz)
			{
				const auto cur = gen.sampleGeology(bx, bz + dz);
				checkStep(prevZ, cur);
				prevZ = cur;
			}
		}
		CHECK(maxStrataStep < 0.65f, "strataOffset varies smoothly across real rotated geology cell boundaries (X & Z)");
		CHECK(maxWeightStep < 0.01f, "geology province weights vary smoothly across rotated cell boundaries (X & Z)");
		CHECK(maxTraitStep < 0.01f, "all geology traits vary smoothly across rotated cell boundaries (X & Z)");
	}

	// 5. Targeted Badlands strata continuity regression across 4 chunk borders.
	size_t sameBand = 0, totalPairs = 0;
	for (int y = 78; y <= 93; ++y)
	{
		TextureType prev = worldgen::badlandsStrataAt(y, gen.sampleGeology(-32, 19));
		for (int x = -31; x <= 31; ++x)
		{
			const TextureType cur = worldgen::badlandsStrataAt(y, gen.sampleGeology(x, 19));
			if (cur == prev) ++sameBand;
			++totalPairs;
			prev = cur;
		}
	}
	const double continuityRatio = static_cast<double>(sameBand) / static_cast<double>(totalPairs);
	CHECK(continuityRatio >= 0.70,
		  "badlands strata exhibit >=70% horizontal continuity across cliff chunk borders");

	// 6. Distinct exposed lithology per province & strict deep ore-host preservation (P2-01).
	auto makePureGeo = [](worldgen::GeologyProvince p) {
		worldgen::GeologySample g{};
		g.provinceId = 1u + static_cast<uint32_t>(p);
		g.dominant = p;
		g.weights[static_cast<size_t>(p)] = 1.f;
		return g;
	};
	bool sawGranite = false, sawBasalt = false, sawDioriteKarst = false, sawSandstoneSed = false;
	const std::array<BiomeType, 5> kTestBiomes = {
		BIOME_PLAINS, BIOME_MOUNTAINS, BIOME_VOLCANIC, BIOME_BADLANDS, BIOME_DESERT};
	for (int y = 6; y < 220; ++y)
	{
		for (size_t p = 0; p < worldgen::kGeologyProvinceCount; ++p)
		{
			auto g = makePureGeo(static_cast<worldgen::GeologyProvince>(p));
			g.macroPatch = 0.4f;
			g.mesoPatch = 0.4f;
			const TextureType exposed = worldgen::rockStrataAt(y, g, BIOME_MOUNTAINS, 0.5f, true);
			if (y >= 24)
			{
				CHECK(exposed != DEEPSLATE && exposed != TUFF,
					  "deepslate and tuff stay strictly below y=24");
			}
			// Deep buried substrate MUST remain ore-host across ALL altitudes (including y >= 72),
			// ALL provinces, ALL biomes (including BIOME_VOLCANIC), and steep columns (exposedCliff=true).
			for (BiomeType b : kTestBiomes)
			{
				const TextureType deepFlat = worldgen::rockStrataAt(y, g, b, 5.0f, false);
				const TextureType deepCliff = worldgen::rockStrataAt(y, g, b, 10.5f, true);
				CHECK(blockIsOreHost(deepFlat),
					  "buried non-cliff rock (density >= 5) preserves ore-host semantics at all Y");
				CHECK(blockIsOreHost(deepCliff),
					  "deep rock under steep cliff (density >= 10.5) preserves ore-host semantics at all Y");
				if (y >= 24)
					CHECK(deepFlat != DEEPSLATE && deepFlat != TUFF &&
							  deepCliff != DEEPSLATE && deepCliff != TUFF,
						  "deep substrate above y=24 never leaks deepslate/tuff");
			}
			if (y >= 24 && y < 140)
			{
				if (p == static_cast<size_t>(worldgen::GeologyProvince::Granitic) && exposed == GRANITE)
					sawGranite = true;
				if (p == static_cast<size_t>(worldgen::GeologyProvince::Volcanic) && exposed == BASALT)
					sawBasalt = true;
				if (p == static_cast<size_t>(worldgen::GeologyProvince::Karst) && exposed == DIORITE)
					sawDioriteKarst = true;
				if (p == static_cast<size_t>(worldgen::GeologyProvince::Sedimentary) && exposed == SANDSTONE)
					sawSandstoneSed = true;
			}
		}
	}
	CHECK(sawGranite && sawBasalt && sawDioriteKarst && sawSandstoneSed,
		  "each geological province exposes its characteristic lithology");

	// 7. Canonical SurfaceContext & sampleSurfaceBlock semantics, resolution/border
	//    independence (P2-01 + P3-01), ecological transitions, sediment banks, and elevated water.
	{
		// 7a. Direct SurfaceContext -> sampleSurfaceBlock checks.
		const auto g0 = gen.sampleGeology(0, 0);
		TerrainGenerator::SurfaceContext plains{};
		plains.postErosionHeight = 74;
		plains.biome = BIOME_PLAINS;
		plains.surfaceBiome = BIOME_PLAINS;
		plains.temperature = 0.2f;
		plains.humidity = 0.1f;
		plains.waterLevel = 0;
		plains.effectiveWaterLevel = TerrainGenerator::SEA_LEVEL;
		plains.slope = 0.5f;
		plains.geology = g0;
		CHECK(gen.sampleSurfaceBlock(0, 0, plains) == GRASS_TOP,
			  "sampleSurfaceBlock returns GRASS_TOP on flat plains");

		// Ecological community override (plains column borrowing desert community).
		TerrainGenerator::SurfaceContext eco = plains;
		eco.surfaceBiome = BIOME_DESERT;
		CHECK(gen.sampleSurfaceBlock(0, 0, eco) == SAND,
			  "sampleSurfaceBlock honors canonical ecological surfaceBiome");

		// Sedimentary riverbank veneer.
		TerrainGenerator::SurfaceContext sed = plains;
		sed.sediment = true;
		const TextureType sedBlock = gen.sampleSurfaceBlock(0, 0, sed);
		CHECK(sedBlock == SAND || sedBlock == GRAVEL,
			  "sampleSurfaceBlock honors canonical riverbank sediment flag");

		// Elevated river: effectiveWaterLevel drives underwater bed even when height > SEA_LEVEL.
		TerrainGenerator::SurfaceContext elev = plains;
		elev.postErosionHeight = 95;
		elev.biome = BIOME_RIVER;
		elev.surfaceBiome = BIOME_RIVER;
		elev.waterLevel = 100;
		elev.effectiveWaterLevel = 100;
		const TextureType elevBed = gen.sampleSurfaceBlock(0, 0, elev);
		CHECK(elevBed == SAND || elevBed == GRAVEL || elevBed == CLAY,
			  "sampleSurfaceBlock uses effectiveWaterLevel on elevated river beds");

		// Snowy mountain peak.
		TerrainGenerator::SurfaceContext snowyPeak = plains;
		snowyPeak.postErosionHeight = 185;
		snowyPeak.biome = BIOME_SNOWY_MOUNTAINS;
		snowyPeak.surfaceBiome = BIOME_SNOWY_MOUNTAINS;
		snowyPeak.temperature = -0.5f;
		snowyPeak.slope = 1.0f;
		CHECK(gen.sampleSurfaceBlock(0, 0, snowyPeak) == SNOW,
			  "sampleSurfaceBlock returns SNOW on gentle high alpine peak");

		// 7b. Resolution independence & map/tile border independence (P3-01):
		// Same world coordinates must produce identical SurfaceContext (including exact
		// 1-block cardinal slope) and identical sampleSurfaceBlock across step=1, step=16,
		// and step=64 grids, including border pixels!
		const std::array<std::pair<int, int>, 4> kResCoords = {{
			{288, -32}, {464, -224}, {0, 0}, {-2208, -1600}
		}};
		for (const auto &[wx, wz] : kResCoords)
		{
			const auto ptCtx = gen.sampleSurfaceContext(wx, wz);
			const TextureType ptBlock = gen.sampleSurfaceBlock(wx, wz, ptCtx);

			// Verify step=1 (border pixel at (0,0)), step=16, and step=64 grids all match point query.
			for (float step : {1.0f, 16.0f, 64.0f})
			{
				// Construct a 4x4 grid where pixel (0,0) maps to (wx, wz) — tests border pixel too!
				const float centerX = static_cast<float>(wx) + 2.0f * step;
				const float centerZ = static_cast<float>(wz) + 2.0f * step;
				const BiomeRegionGrid grid = makeBiomeRegionGrid(centerX, centerZ, step, 4, 4);
				const glm::ivec2 mapped = grid.columnAt(0, 0);
				CHECK(mapped.x == wx && mapped.y == wz, "test grid pixel (0,0) hits target world coord");

				std::vector<TerrainGenerator::SurfaceContext> ctxs;
				CHECK(gen.getSurfaceContextRegion(grid, ctxs) && ctxs.size() == 16,
					  "getSurfaceContextRegion succeeds at step=" << step);
				const auto &c = ctxs[0];
				CHECK(c.biome == ptCtx.biome &&
						  c.surfaceBiome == ptCtx.surfaceBiome &&
						  c.sediment == ptCtx.sediment &&
						  c.postErosionHeight == ptCtx.postErosionHeight &&
						  c.waterLevel == ptCtx.waterLevel &&
						  c.effectiveWaterLevel == ptCtx.effectiveWaterLevel &&
						  c.slope == ptCtx.slope &&
						  gen.sampleSurfaceBlock(wx, wz, c) == ptBlock,
					  "SurfaceContext and sampleSurfaceBlock are resolution- and border-independent (step=" << step << ")");
			}
		}

		// 7c. Real-world ecological transition, riverbank sediment, and elevated water verification:
		// Check exact height/slope/waterLevel parity on chunk (464, -224) and verify real
		// elevated river, ecological community borrow, and riverbank sediment columns.
		const ChunkData cRiver = gen.generateChunk(464, -224);
		for (int lz = 0; lz < CHUNK_SIZE; ++lz)
		{
			for (int lx = 0; lx < CHUNK_SIZE; ++lx)
			{
				const int wx = 464 + lx, wz = -224 + lz;
				const auto ctx = gen.sampleSurfaceContext(wx, wz);
				const auto s = gen.getTerrainSample(wx, wz);
				CHECK(ctx.waterLevel == s.waterLevel && ctx.postErosionHeight == s.postErosionHeight &&
						  ctx.biome == s.biome,
					  "SurfaceContext preserves TerrainSample diagnostic waterLevel/height/biome");
				if (lx > 0 && lx < CHUNK_SIZE - 1 && lz > 0 && lz < CHUNK_SIZE - 1)
				{
					const int h = cRiver.heightMap[lz * CHUNK_SIZE + lx];
					const float chunkSlope = static_cast<float>(std::max({
						std::abs(cRiver.heightMap[lz * CHUNK_SIZE + (lx - 1)] - h),
						std::abs(cRiver.heightMap[lz * CHUNK_SIZE + (lx + 1)] - h),
						std::abs(cRiver.heightMap[(lz - 1) * CHUNK_SIZE + lx] - h),
						std::abs(cRiver.heightMap[(lz + 1) * CHUNK_SIZE + lx] - h)
					}));
					CHECK(ctx.slope == chunkSlope,
						  "SurfaceContext 1-block cardinal slope matches generateChunk bit-for-bit");
				}
			}
		}
		// Elevated river around known seed-1337 waterfall reach (2049, -1410).
		bool sawElevatedWater = false, sawEcoBorrow = false, sawSediment = false;
		{
			const BiomeRegionGrid elevGrid = makeBiomeRegionGrid(2049.f, -1410.f, 1.f, 32, 32);
			std::vector<TerrainGenerator::SurfaceContext> elevCtxs;
			CHECK(gen.getSurfaceContextRegion(elevGrid, elevCtxs), "elevated river SurfaceContext region succeeds");
			for (const auto &c : elevCtxs)
			{
				if (c.effectiveWaterLevel > TerrainGenerator::SEA_LEVEL) sawElevatedWater = true;
				if (c.surfaceBiome != c.biome) sawEcoBorrow = true;
				if (c.sediment) sawSediment = true;
			}
		}
		// Scan known seed-202607 riparian bank (400, 348) at step=1 and ecotone (864, 92)
		// to verify real ecological community borrow and riverbank sediment deposits.
		{
			TerrainGenerator genEco(202607);
			for (const auto &[cx, cz, st] : std::array<std::tuple<float, float, float>, 2>{{{400.f, 348.f, 1.f}, {864.f, 92.f, 2.f}}})
			{
				const BiomeRegionGrid ecoGrid = makeBiomeRegionGrid(cx, cz, st, 64, 64);
				std::vector<TerrainGenerator::SurfaceContext> ecoCtxs;
				CHECK(genEco.getSurfaceContextRegion(ecoGrid, ecoCtxs), "ecological SurfaceContext region succeeds");
				for (const auto &c : ecoCtxs)
				{
					if (c.surfaceBiome != c.biome) sawEcoBorrow = true;
					if (c.sediment) sawSediment = true;
				}
			}
			if (!sawSediment)
			{
				// Seed-42 badlands/desert river at (800, -1756) has low humidity (< 0.25)
				// and active riparian banks (river < -0.90) that deposit sediment.
				const BiomeRegionGrid aridRiverGrid = makeBiomeRegionGrid(800.f, -1756.f, 1.f, 64, 64);
				std::vector<TerrainGenerator::SurfaceContext> aridCtxs;
				CHECK(gen42.getSurfaceContextRegion(aridRiverGrid, aridCtxs), "arid riverbank SurfaceContext region succeeds");
				for (const auto &c : aridCtxs)
					if (c.sediment) sawSediment = true;
			}
		}
		CHECK(sawElevatedWater, "SurfaceContext captures elevated river effectiveWaterLevel > SEA_LEVEL");
		CHECK(sawEcoBorrow, "SurfaceContext captures real ecological surfaceBiome transitions");
		CHECK(sawSediment, "SurfaceContext captures real riverbank sediment deposits");

		// 7d. True tiled path verification for sampleRegionTileImpl<3>() (P3-02):
		// Dense domain of 40x40 at step=16 spans 640x640 > kMaxDenseDomainPoints (516^2),
		// forcing multi-tile execution across negative & positive world coordinates.
		{
			auto sameSurfaceContext = [&](const TerrainGenerator::SurfaceContext &a,
										  const TerrainGenerator::SurfaceContext &b) {
				return a.biome == b.biome &&
					   a.surfaceBiome == b.surfaceBiome &&
					   a.sediment == b.sediment &&
					   a.hasSurfacePerturbation == b.hasSurfacePerturbation &&
					   a.postErosionHeight == b.postErosionHeight &&
					   a.waterLevel == b.waterLevel &&
					   a.effectiveWaterLevel == b.effectiveWaterLevel &&
					   a.temperature == b.temperature &&
					   a.humidity == b.humidity &&
					   a.slope == b.slope &&
					   sameGeology(a.geology, b.geology);
			};

			constexpr int kW = 40, kH = 40;
			const BiomeRegionGrid tiledGrid = makeBiomeRegionGrid(-256.f, -192.f, 16.f, kW, kH);
			std::vector<TerrainGenerator::SurfaceContext> regionCtxs;
			TerrainGenerator::BiomeRegionStats regionStats{};
			CHECK(gen.getSurfaceContextRegion(tiledGrid, regionCtxs, nullptr, {}, &regionStats),
				  "tiled getSurfaceContextRegion succeeds");
			CHECK(regionCtxs.size() == static_cast<size_t>(kW * kH) &&
					  regionStats.denseTiles > 1 && regionStats.fallbackPixels == 0,
				  "getSurfaceContextRegion actually exercises multi-tile Halo=3 path (tiles="
					  << regionStats.denseTiles << ")");

			// Also evaluate a sub-tile straddling internal tile boundaries.
			const TerrainGenerator::BiomeRegionTile subTile{6, 6, 12, 12};
			std::vector<TerrainGenerator::SurfaceContext> tileCtxs;
			CHECK(gen.getSurfaceContextRegionTile(tiledGrid, subTile, tileCtxs) &&
					  tileCtxs.size() == static_cast<size_t>(subTile.width * subTile.height),
				  "getSurfaceContextRegionTile succeeds across tile boundary");

			// Compare map corners, edges, internal tile borders (around x/z = 7,8,15,16),
			// and interior negative/positive coordinates against point sampleSurfaceContext().
			const std::array<std::pair<int, int>, 14> kProbePixels = {{
				{0, 0}, {kW - 1, 0}, {0, kH - 1}, {kW - 1, kH - 1},
				{7, 7}, {8, 7}, {7, 8}, {8, 8},
				{15, 16}, {16, 15}, {16, 16},
				{0, 17}, {17, 0}, {25, 29}
			}};
			for (const auto &[px, pz] : kProbePixels)
			{
				const glm::ivec2 col = tiledGrid.columnAt(px, pz);
				const auto ptCtx = gen.sampleSurfaceContext(col.x, col.y);
				const auto &regCtx = regionCtxs[static_cast<size_t>(pz * kW + px)];
				CHECK(sameSurfaceContext(ptCtx, regCtx) &&
						  gen.sampleSurfaceBlock(col.x, col.y, ptCtx) ==
							  gen.sampleSurfaceBlock(col.x, col.y, regCtx),
					  "tiled SurfaceContext matches point query bit-for-bit at pixel ("
						  << px << "," << pz << ") world (" << col.x << "," << col.y << ")");
				if (px >= subTile.x && px < subTile.x + subTile.width &&
					pz >= subTile.z && pz < subTile.z + subTile.height)
				{
					const auto &subCtx = tileCtxs[static_cast<size_t>(
						(pz - subTile.z) * subTile.width + (px - subTile.x))];
					CHECK(sameSurfaceContext(ptCtx, subCtx) &&
							  gen.sampleSurfaceBlock(col.x, col.y, ptCtx) ==
								  gen.sampleSurfaceBlock(col.x, col.y, subCtx),
						  "getSurfaceContextRegionTile matches point & full region across tile seam");
				}
			}
		}
	}

	// 8. Worker cache accounting includes geology stencil and stays well within 256 KiB.
	CHECK(TerrainGenerator::geologyCacheBytes() > 0 &&
			  TerrainGenerator::workerCacheBytes() ==
				  TerrainGenerator::drainageCacheBytes() +
					  TerrainGenerator::provinceCacheBytes() +
					  TerrainGenerator::geologyCacheBytes() &&
			  TerrainGenerator::workerCacheBytes() < 256u * 1024u,
		  "worker cache accounting includes geology stencil within budget");
}

} // namespace

int main()
{
	testV11NonRegression();
	testProvinces();
	testRegionalRelief();
	testStructuralGrid();
	testRegionalEcology();
	testCommunityTransects();
	testRegionalGeologyAndStrata();
	TerrainReliefTestAccess::testExposure();
	TerrainReliefTestAccess::testSurfaceContextEcologyParity();
	testProvinceCacheDeterminism();
	testCanonicalBatchSampleParity();
	testNearestRankQuantiles();
	testRoutingAndReplay();
	testActiveFlowSaturation();
	testSyntheticRasterConnectivity();
	testConfigBoundsAndMinimalGrid();
	testConnectedComponentsBoundaryCensoring();
	testLandmarkDiagnostics();
	testAnalyzerEndToEndDeterminismAndOutputs();
	testLakeMeasurementSeparation();

	if (testmain::fails != 0)
	{
		std::cerr << testmain::fails << " check(s) failed\n";
		return 1;
	}
	std::cout << "PASS: WorldgenAnalyzer v8 regression, geology, bounds, quantiles, hydrology, and outputs\n";
	return 0;
}
