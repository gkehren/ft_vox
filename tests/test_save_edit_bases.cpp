// Saving without generating the chunk again (issue #598). A save keeps the
// edits that differ from the generated terrain. The chunk records the
// generated value of each edited voxel, and the save worker generates the
// chunk only when one is unknown. These tests compare the files with the ones
// written by the previous method, which always generated the chunk.
// CPU-only (links ft_vox_core only).

#include <Chunk/TerrainGenerator.hpp>
#include <Core/ThreadPool.hpp>
#include <World/VoxelWorld.hpp>
#include <World/WorldPersistence.hpp>
#include <World/WorldSave.hpp>
#include <utils.hpp>

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <map>
#include <memory>
#include <mutex>
#include <random>
#include <set>
#include <string>
#include <vector>

#include "TestMain.hpp"

struct VoxelWorldProbe
{
	static void load(VoxelWorld &world, glm::ivec3 coord)
	{
		world.ensureRecordCapacity(32, 0);
		world.loadChunkRecords(std::span(&coord, 1));
	}
	static void unload(VoxelWorld &world, glm::ivec3 coord) { world.retireChunks(std::span(&coord, 1)); }
	static size_t pendingEdits(const VoxelWorld &world) { return world.m_pendingEdits.size(); }
};

namespace
{
namespace fs = std::filesystem;
using worldsave::ChunkEdit;
using Edits = std::vector<ChunkEdit>;

constexpr int kSeed = 42;
constexpr int16_t kUnknown = ChunkEdit::kUnknownBase;

struct TempRoot
{
	fs::path path;
	explicit TempRoot(const std::string &tag)
		: path(fs::temp_directory_path() /
			   ("ft_vox_bases_" + tag + "_" +
				std::to_string(std::chrono::steady_clock::now().time_since_epoch().count())))
	{
		fs::create_directories(path);
	}
	~TempRoot()
	{
		std::error_code ec;
		fs::remove_all(path, ec);
	}
};

uint32_t indexOf(glm::ivec3 local)
{
	return static_cast<uint32_t>(WorldChunk::index(local.x, local.y, local.z));
}

glm::vec3 worldPos(glm::ivec3 chunk, glm::ivec3 local)
{
	return glm::vec3(chunk.x * CHUNK_SIZE + local.x, local.y, chunk.z * CHUNK_SIZE + local.z);
}

// The generated voxels of a chunk, computed apart from the code under test.
const std::vector<Voxel> &generated(glm::ivec3 chunk)
{
	static std::mutex mutex;
	static std::map<std::pair<int, int>, std::vector<Voxel>> cache;
	std::lock_guard lock(mutex);
	auto &voxels = cache[{chunk.x, chunk.z}];
	if (voxels.empty())
		voxels = TerrainGenerator(kSeed).generateChunk(chunk.x * CHUNK_SIZE, chunk.z * CHUNK_SIZE).voxels;
	return voxels;
}

TextureType baseAt(glm::ivec3 chunk, glm::ivec3 local)
{
	return static_cast<TextureType>(generated(chunk)[indexOf(local)].type);
}

// The previous method: ignore any recorded base and diff against the chunk.
Edits diffByGenerating(int32_t cx, int32_t cz, const Edits &values)
{
	Edits plain;
	for (const ChunkEdit &edit : values)
		plain.push_back({edit.localIndex, edit.blockType});
	return worldsave::diffEditsAgainstBase(
		reinterpret_cast<const uint8_t *>(generated({cx, 0, cz}).data()), plain);
}

std::map<std::string, std::string> chunkFiles(const fs::path &root)
{
	std::map<std::string, std::string> files;
	for (const auto &entry : fs::directory_iterator(root / "w" / "chunks"))
	{
		std::ifstream in(entry.path(), std::ios::binary);
		files[entry.path().filename().string()] = {std::istreambuf_iterator<char>(in), {}};
	}
	return files;
}

int topSolid(glm::ivec3 chunk, int x, int z)
{
	int y = CHUNK_HEIGHT - 1;
	while (y > 0 && baseAt(chunk, {x, y, z}) == AIR)
		--y;
	return y;
}

// One world and its save directory. `oracle` saves with the previous method.
struct Side
{
	TempRoot root;
	bool oracle;
	TerrainGenerator generator{kSeed};
	ThreadPool threads{1};
	std::unique_ptr<VoxelWorld> world;
	uint64_t regenerations{0}, saves{0};

	Side(const std::string &tag, bool useOracle) : root(tag), oracle(useOracle) { restart(); }

	void open()
	{
		std::string error;
		CHECK(world->openWorld(root.path.string(), "w", error), "world opens");
		if (oracle)
			world->worldPersistence()->setSerializeFnForTests(diffByGenerating);
	}
	void close()
	{
		CHECK(world->flushWorld(), "world flushes");
		const WorldPersistence::Status status = world->worldPersistence()->status();
		regenerations += status.baseRegenerations;
		saves += status.completed + status.deleted;
		CHECK(world->closeWorld(), "world closes");
	}
	void restart()
	{
		if (world)
			close();
		world = std::make_unique<VoxelWorld>(&generator, &threads);
		open();
	}
	void load(glm::ivec3 chunk)
	{
		if (!world->getChunk(chunk))
			VoxelWorldProbe::load(*world, chunk);
	}
	void generate(glm::ivec3 chunk)
	{
		load(chunk);
		world->generatePendingVoxelsSync(worldPos(chunk, {8, 80, 8}), 64);
		world->pump();
	}
	bool set(glm::ivec3 chunk, glm::ivec3 local, TextureType type)
	{
		const glm::vec3 pos = worldPos(chunk, local);
		if (type == AIR)
			return world->deleteVoxel(pos).accepted;
		world->deleteVoxel(pos); // placing needs an empty cell
		return world->placeVoxel(pos, type).accepted;
	}
	uint64_t regenerated() const { return world->worldPersistence()->status().baseRegenerations; }
	Edits saved(glm::ivec3 chunk) const
	{
		Edits out;
		worldsave::readChunkFile(root.path / "w" / "chunks" / worldsave::chunkFileName(chunk.x, chunk.z),
								 chunk.x, chunk.z, out);
		return out;
	}
	bool hasFile(glm::ivec3 chunk) const
	{
		return fs::exists(root.path / "w" / "chunks" / worldsave::chunkFileName(chunk.x, chunk.z));
	}
};

bool holds(const Edits &edits, std::vector<std::pair<glm::ivec3, TextureType>> expected)
{
	if (edits.size() != expected.size())
		return false;
	return std::ranges::all_of(expected, [&](const auto &want) {
		return std::ranges::any_of(edits, [&](const ChunkEdit &edit) {
			return edit.localIndex == indexOf(want.first) && edit.blockType == want.second;
		});
	});
}

constexpr glm::ivec3 kChunk{5, 0, 3};
constexpr glm::ivec3 kSky{3, 200, 7};

void testRecordedBases()
{
	std::cout << "== Recorded bases ==\n";
	TerrainGenerator generator(kSeed);
	VoxelPool voxels;
	BorderPool borders;
	const glm::vec3 origin = worldPos(kChunk, {0, 0, 0});
	WorldChunk chunk(origin, &voxels, &borders);
	const auto regenerate = [&](bool track) {
		chunk.reset(origin, WorldChunk::ResetMode::ForGeneration);
		chunk.setTrackPersistentEdits(track);
		CHECK(chunk.prepareVoxelStorageForGeneration() && chunk.generateTerrain(generator), "generated");
	};
	const glm::ivec3 solid{4, topSolid(kChunk, 4, 4), 4};
	const TextureType base = baseAt(kChunk, solid);
	const uint32_t index = indexOf(solid);

	regenerate(true);
	CHECK(chunk.recordedBase(index) == kUnknown, "an unedited voxel has no recorded base");
	chunk.setVoxel(solid.x, solid.y, solid.z, GLASS);
	CHECK(chunk.recordedBase(index) == base, "the first edit records the generated block");
	chunk.takePersistentEdits();
	chunk.setVoxel(solid.x, solid.y, solid.z, BRICKS);
	CHECK(chunk.recordedBase(index) == base, "a later edit does not record the earlier edit");
	chunk.setVoxel(solid.x, solid.y, solid.z, base);
	chunk.takePersistentEdits();
	chunk.setVoxel(solid.x, solid.y, solid.z, AIR);
	CHECK(chunk.recordedBase(index) == base, "a revert keeps the base");
	CHECK(chunk.recordedBase(index + 1) == kUnknown && chunk.recordedBase(index - 1) == kUnknown,
		  "neighboring indices are not confused");

	// Edited while no world was open: the current value is not the base.
	regenerate(false);
	chunk.setVoxel(solid.x, solid.y, solid.z, GLASS);
	chunk.setTrackPersistentEdits(true);
	chunk.setVoxel(solid.x, solid.y, solid.z, BRICKS);
	CHECK(chunk.recordedBase(index) == kUnknown, "an untracked edit leaves the base unknown");

	// Untouched before the world opened: still exactly the generated chunk.
	regenerate(false);
	chunk.setTrackPersistentEdits(true);
	chunk.setVoxel(solid.x, solid.y, solid.z, GLASS);
	CHECK(chunk.recordedBase(index) == base, "a pristine chunk can start tracking later");
	chunk.setTrackPersistentEdits(false);
	chunk.setTrackPersistentEdits(true);
	chunk.setVoxel(solid.x, solid.y, solid.z, BRICKS);
	CHECK(chunk.recordedBase(index) == kUnknown, "closing a world forgets the bases of an edited chunk");

	regenerate(true);
	CHECK(chunk.recordedBase(index) == kUnknown, "recycling clears the bases");
	CHECK(chunk.recordedBaseBytes() == 0, "a recycled chunk holds no base memory");

	// Bound: what is recorded stays valid, the rest is unknown.
	size_t known = 0, wrong = 0, edited = 0;
	for (uint32_t i = 0; i < WorldChunk::kMaxRecordedBases + 500; ++i, ++edited)
		chunk.setVoxel(i & 15, i >> 8, i >> 4 & 15, GLASS);
	for (uint32_t i = 0; i < edited; ++i)
	{
		const int16_t recorded = chunk.recordedBase(i);
		known += recorded != kUnknown;
		wrong += recorded != kUnknown && recorded != generated(kChunk)[i].type;
	}
	CHECK(known == WorldChunk::kMaxRecordedBases && wrong == 0, "the record is bounded and correct");
	CHECK(chunk.recordedBaseBytes() <= sizeof(VoxelStorage) / 2, "the record stays under half the voxels");
	chunk.reset(origin);
	CHECK(chunk.recordedBaseBytes() == 0, "an idle chunk holds no base memory");
}

void testDiffAgainstKnownBases()
{
	std::cout << "== Diff against known bases ==\n";
	const auto kept = worldsave::diffEditsAgainstKnownBases(
		{{9, STONE, AIR}, {4, DIRT, DIRT}, {2, AIR, STONE}, {CHUNK_VOLUME, STONE}});
	CHECK(kept && kept->size() == 2 && (*kept)[0].localIndex == 2 && (*kept)[1].localIndex == 9,
		  "keeps the differing edits in ascending order");
	CHECK(!worldsave::diffEditsAgainstKnownBases({{2, AIR, STONE}, {4, DIRT}}),
		  "one unknown base refuses the shortcut");
	CHECK(worldsave::diffEditsAgainstKnownBases({}).has_value(), "nothing to diff needs no base");
}

void testReloadAndRevertWithoutRegeneration()
{
	std::cout << "== Edit, reload, revert ==\n";
	Side side("reload", false);
	const glm::ivec3 solid{4, topSolid(kChunk, 4, 4), 4};
	const TextureType base = baseAt(kChunk, solid);

	side.generate(kChunk);
	side.set(kChunk, solid, AIR);
	side.set(kChunk, kSky, GLASS);
	CHECK(side.world->flushWorld(), "flush");
	CHECK(holds(side.saved(kChunk), {{solid, AIR}, {kSky, GLASS}}), "both edits saved");
	CHECK(side.regenerated() == 0, "saved without generating the chunk");

	// A persisted override must not become the base after a restart.
	side.restart();
	side.generate(kChunk);
	side.set(kChunk, kSky, BRICKS);
	CHECK(side.world->flushWorld(), "flush after restart");
	CHECK(holds(side.saved(kChunk), {{solid, AIR}, {kSky, BRICKS}}), "the reloaded edit was replaced");
	side.set(kChunk, solid, base);
	CHECK(side.world->flushWorld(), "flush after one revert");
	CHECK(holds(side.saved(kChunk), {{kSky, BRICKS}}), "the reverted edit left the file");

	VoxelWorldProbe::unload(*side.world, kChunk);
	side.generate(kChunk);
	side.set(kChunk, kSky, AIR);
	CHECK(side.world->flushWorld(), "flush after the last revert");
	CHECK(!side.hasFile(kChunk), "a fully reverted chunk has no file");
	side.set(kChunk, kSky, GLASS);
	CHECK(side.world->flushWorld(), "flush after editing again");
	CHECK(holds(side.saved(kChunk), {{kSky, GLASS}}), "the voxel can be edited again");
	CHECK(side.regenerated() == 0, "no save generated the chunk");

	// First flush after a restart changes nothing on disk. The bases it
	// brings must still serve a save made after the chunk is gone.
	side.restart();
	side.generate(kChunk);
	CHECK(side.world->flushWorld() && side.world->worldPersistence()->status().enqueued == 0,
		  "a reload alone saves nothing");
	side.set(kChunk, {1, 201, 1}, GLASS);
	VoxelWorldProbe::unload(*side.world, kChunk);
	CHECK(side.world->flushWorld() && side.regenerated() == 0, "unload save did not generate the chunk");
	CHECK(holds(side.saved(kChunk), {{kSky, GLASS}, {{1, 201, 1}, GLASS}}), "both edits saved on unload");
}

void testUnknownBaseFallsBack()
{
	std::cout << "== Unknown bases fall back to generation ==\n";
	const glm::ivec3 solid{4, topSolid(kChunk, 4, 4), 4};
	const TextureType base = baseAt(kChunk, solid);
	{
		// Accepted before the chunk is generated, saved before it ever is.
		Side side("early", false);
		side.load(kChunk);
		CHECK(side.world->placeVoxel(worldPos(kChunk, solid), base).accepted, "early no-op edit accepted");
		CHECK(side.world->placeVoxel(worldPos(kChunk, kSky), GLASS).accepted, "early edit accepted");
		CHECK(VoxelWorldProbe::pendingEdits(*side.world) >= 2, "the edits are deferred");
		VoxelWorldProbe::unload(*side.world, kChunk);
		CHECK(side.world->flushWorld(), "flush");
		CHECK(side.regenerated() == 1, "the chunk had to be generated");
		CHECK(holds(side.saved(kChunk), {{kSky, GLASS}}), "only the real edit is saved");
	}
	{
		// The world opens over a chunk that was already edited.
		Side side("late", false);
		side.close();
		side.generate(kChunk);
		side.set(kChunk, solid, GLASS);
		side.open();
		side.set(kChunk, solid, BRICKS);
		CHECK(side.world->flushWorld(), "flush");
		CHECK(holds(side.saved(kChunk), {{solid, BRICKS}}), "the new edit is saved");
		side.set(kChunk, solid, base);
		CHECK(side.world->flushWorld(), "flush after the revert");
		CHECK(!side.hasFile(kChunk), "the revert was compared with the real base");
	}
	{
		// Files may hold an override equal to the base. It is dropped at the
		// next save of the chunk, as before.
		Side side("redundant", false);
		side.close();
		fs::path tmp;
		CHECK(worldsave::writeChunkFileTmp(side.root.path / "w" / "chunks", kChunk.x, kChunk.z,
										   {{indexOf(solid), static_cast<uint8_t>(base)}}, tmp) ==
					  worldsave::SaveStatus::Ok &&
				  worldsave::commitChunkFile(tmp) == worldsave::SaveStatus::Ok,
			  "redundant override written");
		fs::remove_all(side.root.path / "w" / "checkpoints");
		side.open();
		CHECK(side.world->worldPersistence()->hasOverrides(kChunk.x, kChunk.z), "redundant override read");
		side.generate(kChunk);
		side.set(kChunk, kSky, GLASS);
		CHECK(side.world->flushWorld() && side.regenerated() == 1, "its base is unknown");
		CHECK(holds(side.saved(kChunk), {{kSky, GLASS}}), "the redundant override is gone");
		side.set(kChunk, kSky, BRICKS);
		CHECK(side.world->flushWorld() && side.regenerated() == 1, "the bases are known from then on");
	}
	{
		// Bases that contradict each other are not trusted.
		TempRoot root("conflict");
		WorldPersistence persistence;
		CHECK(persistence.openOrCreate(root.path, "w", kSeed, TerrainGenerator::kGeneratorVersion).ok, "open");
		const uint32_t index = indexOf(solid);
		persistence.captureChunkEdits(kChunk.x, kChunk.z, {{index, GLASS, static_cast<uint8_t>(base)}});
		persistence.captureChunkEdits(kChunk.x, kChunk.z, {{index, static_cast<uint8_t>(base), GLASS}});
		CHECK(persistence.flush(), "flush");
		CHECK(persistence.status().baseRegenerations == 1, "a contradiction generates the chunk");
		CHECK(persistence.overridesSnapshot(kChunk.x, kChunk.z).empty(), "the real base decides");
	}
}

// The same random operations on two worlds, one saving with the previous
// method. Every flush must leave the same files with the same bytes.
void testRandomOperationsMatchGeneration(uint32_t seed, bool editWhileClosed)
{
	std::mt19937 rng(seed);
	const auto roll = [&](int n) { return static_cast<int>(rng() % static_cast<uint32_t>(n)); };
	Side sides[2]{{"new" + std::to_string(seed), false}, {"old" + std::to_string(seed), true}};
	const std::vector<glm::ivec3> chunks{{0, 0, 0}, {5, 0, 3}, {6, 0, 3}, {-12, 0, 7}};
	const auto cell = [&](glm::ivec3 chunk) -> glm::ivec3 {
		switch (roll(6))
		{
		case 0: return {0, topSolid(chunk, 0, 0), 0};
		case 1: return {15, topSolid(chunk, 15, 15) + 1, 15};
		case 2: return {8, topSolid(chunk, 8, 8), 8};
		case 3: return {8, topSolid(chunk, 8, 8) - 3, 8};
		case 4: return {15, 200, 2};
		default: return {roll(16), 1 + roll(254), roll(16)};
		}
	};
	const auto edit = [&] {
		const glm::ivec3 chunk = chunks[roll(4)], local = cell(chunk);
		const TextureType types[]{AIR, GLASS, BRICKS, baseAt(chunk, local), baseAt(chunk, local)};
		const TextureType type = types[roll(5)];
		for (Side &side : sides)
			side.set(chunk, local, type);
	};
	std::set<std::string> filesSeen;
	const auto compare = [&](const char *when) {
		for (Side &side : sides)
			CHECK(side.world->flushWorld(), "flush");
		const auto files = chunkFiles(sides[0].root.path);
		CHECK(files == chunkFiles(sides[1].root.path), when);
		for (const auto &[name, bytes] : files)
			filesSeen.insert(name);
	};
	for (int step = 0; step < 600; ++step)
	{
		const int op = roll(100);
		const glm::ivec3 chunk = chunks[roll(4)];
		if (op < 60)
			edit();
		else if (op < 68)
			for (Side &side : sides)
				side.load(chunk); // edits now wait for generation
		else if (op < 80)
			for (Side &side : sides)
				side.generate(chunk);
		else if (op < 87)
			for (Side &side : sides)
				VoxelWorldProbe::unload(*side.world, chunk);
		else if (op < 90)
		{
			// A worker owns the chunk: edits wait, and a flush sees them.
			for (Side &side : sides)
				if (WorldChunk *record = side.world->getChunk(chunk))
					record->setInTransit(true);
			for (int i = 0; i < 6; ++i)
				edit();
			compare("same files while a chunk is in transit");
			for (Side &side : sides)
			{
				if (WorldChunk *record = side.world->getChunk(chunk))
					record->setInTransit(false);
				side.world->pump();
			}
		}
		else if (op < 97)
			compare("same files after a flush");
		else
		{
			for (Side &side : sides)
				for (const glm::ivec3 &coord : chunks)
					if (side.world->getChunk(coord))
						side.generate(coord); // a close refuses stranded edits
			if (roll(2))
				for (Side &side : sides)
					side.restart();
			else
			{
				for (Side &side : sides)
					side.close();
				for (int i = 0; editWhileClosed && i < 4; ++i)
					edit();
				for (Side &side : sides)
					side.open();
			}
		}
	}
	for (Side &side : sides)
		for (const glm::ivec3 &coord : chunks)
			side.generate(coord);
	compare("same files at the end");
	CHECK(filesSeen.size() == chunks.size(), "the run saved every chunk, and nothing else");

	// Reopening gives back the world that was closed.
	std::map<int, std::vector<uint8_t>> closed;
	const auto content = [&](int i) {
		std::vector<uint8_t> out(CHUNK_VOLUME);
		std::ranges::transform(sides[0].world->getChunk(chunks[i])->voxelStorage()->voxels, out.begin(),
							   &Voxel::type);
		return out;
	};
	for (int i = 0; i < 4; ++i)
		closed[i] = content(i);
	sides[0].restart();
	for (int i = 0; i < 4 && !editWhileClosed; ++i)
	{
		sides[0].generate(chunks[i]);
		CHECK(content(i) == closed[i], "the reopened chunk is the closed one");
	}

	// Revert everything: no file may remain.
	for (int i = 0; i < 4; ++i)
	{
		sides[0].generate(chunks[i]);
		for (const ChunkEdit &e : sides[0].saved(chunks[i]))
		{
			const glm::ivec3 local(e.localIndex & 15, e.localIndex >> 8, e.localIndex >> 4 & 15);
			sides[0].set(chunks[i], local, baseAt(chunks[i], local));
		}
	}
	CHECK(sides[0].world->flushWorld(), "flush after reverting all");
	CHECK(chunkFiles(sides[0].root.path).empty(), "a fully reverted world has no chunk file");
	std::cout << "  seed " << seed << ": " << sides[0].regenerations << " of "
			  << sides[0].saves << " saves generated the chunk, " << filesSeen.size() << " chunks saved\n";
}
} // namespace

int main()
{
	testRecordedBases();
	testDiffAgainstKnownBases();
	testReloadAndRevertWithoutRegeneration();
	testUnknownBaseFallsBack();
	std::cout << "== Random operations ==\n";
	for (uint32_t seed = 1; seed <= 6; ++seed)
		testRandomOperationsMatchGeneration(seed, seed % 2 == 0);

	std::cout << (testmain::fails == 0 ? "test_save_edit_bases: OK\n" : "test_save_edit_bases: FAILED\n");
	return testmain::exitCode();
}
