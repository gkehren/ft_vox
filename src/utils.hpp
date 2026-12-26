#pragma once

#include <array>
#include <atomic>
#include <climits>
#include <filesystem>
#include <string>
#include <string_view>
#include <glm/glm.hpp>
#include <cassert>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <limits>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif
#ifdef __APPLE__
#include <mach-o/dyld.h>
#endif

/// Fixed vertical world height. Typed constant (review §4.1): the old
/// WORLD_HEIGHT macro and CHUNK_HEIGHT were two unlinked names for 256;
/// CHUNK_HEIGHT below now derives from this single definition.
inline constexpr int WORLD_HEIGHT = 256;

// ---------------------------------------------------------------------------
// Checked numeric conversions (issue #476): public entry points convert
// floating-point or unchecked integer inputs to int/uint64_t without
// finite/range validation, which is UB for NaN, infinity, or out-of-range
// values. These helpers centralize the finite+range gate so every boundary
// applies the same policy: reject (return false), never crash or wrap.
// ---------------------------------------------------------------------------

/// Horizontal world envelope: the authoritative simulation supports cell
/// coordinates in [SHRT_MIN, SHRT_MAX). The bounds are exactly representable
/// as double and float, so a position passing this gate floors to an
/// in-range int cell without UB.
inline constexpr double kWorldEnvelopeMinXZ = static_cast<double>(SHRT_MIN);          // -32768.0
inline constexpr double kWorldEnvelopeMaxXZ = static_cast<double>(SHRT_MAX);          //  32767.0 (exclusive)
inline constexpr float  kWorldEnvelopeMinXZFloat = static_cast<float>(SHRT_MIN);
inline constexpr float  kWorldEnvelopeMaxXZFloat = static_cast<float>(SHRT_MAX);

/// Vertical validation envelope for persisted / teleported / CLI-supplied
/// player positions: the world column plus margin for creative flight above
/// the build limit and below the void. Matches the worldsave::decodePlayerState
/// payload sanity bounds (issue #476 review finding 3: every entry point that
/// accepts a player Y must apply the same range, not just finiteness).
inline constexpr double kPlayerYMin = -64.0;
inline constexpr double kPlayerYMax = static_cast<double>(WORLD_HEIGHT) + 64.0; // 320.0

/// True when every component of `v` is finite (not NaN, not +/-inf).
inline bool isFiniteVec3(const glm::dvec3 &v)
{
	return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

inline bool isFiniteVec3(const glm::vec3 &v)
{
	return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

/// True when `v` is finite and inside the supported world envelope:
/// X/Z in [kWorldEnvelopeMinXZ, kWorldEnvelopeMaxXZ), Y in [minY, maxY).
/// Used at placement/query boundaries (e.g. GameSimulation::canPlaceVoxel).
inline bool isWithinWorldEnvelope(const glm::vec3 &v, float minY, float maxY)
{
	if (!isFiniteVec3(v))
		return false;
	return v.x >= kWorldEnvelopeMinXZFloat && v.x < kWorldEnvelopeMaxXZFloat &&
	       v.z >= kWorldEnvelopeMinXZFloat && v.z < kWorldEnvelopeMaxXZFloat &&
	       v.y >= minY && v.y < maxY;
}

/// Checked floor-to-int: writes floor(value) to `out` and returns true only
/// when value is finite and floor(value) lands in [min, max] inclusive.
/// Returns false (leaving `out` untouched) for NaN, +/-inf, or out-of-range.
inline bool checkedFloorToInt(double value, int min, int max, int &out)
{
	if (!std::isfinite(value))
		return false;
	const double f = std::floor(value);
	if (f < static_cast<double>(min) || f > static_cast<double>(max))
		return false;
	out = static_cast<int>(f);
	return true;
}

/// Checked ceil-to-int: writes ceil(value) to `out` and returns true only
/// when value is finite and ceil(value) lands in [min, max] inclusive.
inline bool checkedCeilToInt(double value, int min, int max, int &out)
{
	if (!std::isfinite(value))
		return false;
	const double c = std::ceil(value);
	if (c < static_cast<double>(min) || c > static_cast<double>(max))
		return false;
	out = static_cast<int>(c);
	return true;
}

/// Checked truncating float-to-int (static_cast<int> semantics): writes
/// static_cast<int>(value) to `out` and returns true only when value is
/// finite and the truncated result lands in [min, max] inclusive.
inline bool checkedTruncToInt(double value, int min, int max, int &out)
{
	if (!std::isfinite(value))
		return false;
	// Truncation toward zero; compare in double to avoid the UB cast.
	const double t = value < 0.0 ? std::ceil(value) : std::floor(value);
	if (t < static_cast<double>(min) || t > static_cast<double>(max))
		return false;
	out = static_cast<int>(t);
	return true;
}

inline bool checkedTruncToInt(float value, int min, int max, int &out)
{
	return checkedTruncToInt(static_cast<double>(value), min, max, out);
}

/// Checked double-to-uint64: writes static_cast<uint64_t>(value) to `out`
/// and returns true only when value is finite, non-negative, and <= max.
/// Issue #476 review finding 1: static_cast<double>(UINT64_MAX) rounds UP
/// to exactly 2^64, so a plain `value > static_cast<double>(max)` check
/// would let value == 2^64 through when max == UINT64_MAX and the
/// subsequent cast would be UB. Branch on the exact 2^64 boundary first.
inline bool checkedDoubleToUint64(double value, uint64_t max, uint64_t &out)
{
	if (!std::isfinite(value) || value < 0.0)
		return false;
	if (value >= 0x1p64) // 2^64: first double outside uint64_t range
		return false;
	if (value > static_cast<double>(max))
		return false;
	out = static_cast<uint64_t>(value);
	return true;
}

/// Clamping double-to-uint64: saturates at `max` instead of rejecting.
/// Never UB (issue #476 review finding 1): NaN/negative -> 0, +inf and
/// finite values >= 2^64 -> max. Clamping to static_cast<double>(UINT64_MAX)
/// first would NOT be safe: that cast rounds up to exactly 2^64, so huge
/// inputs would still produce 2^64 and the uint64_t cast would be UB.
inline uint64_t clampDoubleToUint64(double value, uint64_t max)
{
	if (std::isnan(value) || value <= 0.0)
		return 0;
	// +inf compares >= any finite bound, so this branch catches both +inf
	// and finite values >= 2^64. The cast below is then safe: 0 < value < 2^64.
	if (value >= 0x1p64) // 2^64
		return max;
	const uint64_t v = static_cast<uint64_t>(value);
	return v > max ? max : v;
}

/// Validate that an executable-side resource tree contains all required runtime
/// artifacts so a partial tree (e.g. shaders-only test output or a ZIP missing
/// fonts/SPIR-V) never shadows a complete working-directory tree (issue #498).
inline bool isCompleteResourceRoot(const std::filesystem::path &rootDir)
{
	constexpr std::array<std::string_view, 5> kRequiredFiles = {
		"default-resource-pack.zip",
		"fonts/source-sans-3/SourceSans3-Regular.ttf",
		"fonts/source-sans-3/SourceSans3-Semibold.ttf",
		"shaders/spv/terrain.vert.spv",
		"shaders/spv/terrain.frag.spv",
	};
	for (const std::string_view rel : kRequiredFiles)
	{
		std::error_code ec;
		if (!std::filesystem::is_regular_file(rootDir / rel, ec))
			return false;
	}
	return true;
}

/// Resolve the resource root given the running executable's directory.
/// Anchors on `<exeDir>/ressources/` only when the complete manifest is
/// present; otherwise falls back to `cwdFallback`.
inline std::string resolveResourceRoot(
	const std::filesystem::path &exeDir,
	const std::string &cwdFallback = "./ressources/")
{
	if (!exeDir.empty())
	{
		const std::filesystem::path candidate = exeDir / "ressources";
		if (isCompleteResourceRoot(candidate))
			return candidate.string() + "/";
	}
	return cwdFallback;
}

/// Resource root resolution (review §4.1, issue #498): prefer the directory of
/// the running executable so resources are found regardless of the working
/// directory; fall back to the historical CWD-relative layout when the
/// executable directory holds no complete ressources/ folder. Replaces the old
/// RES_PATH macro (CWD-relative only).
inline const std::string &resourceRootPath()
{
	static const std::string root = []
	{
		std::filesystem::path exeDir;
#ifdef _WIN32
		wchar_t buf[MAX_PATH];
		const DWORD n = GetModuleFileNameW(nullptr, buf, MAX_PATH);
		if (n > 0 && n < MAX_PATH)
			exeDir = std::filesystem::path(buf).parent_path();
#elif defined(__APPLE__)
		uint32_t size = 0;
		_NSGetExecutablePath(nullptr, &size);
		std::string buf(size, '\0');
		if (_NSGetExecutablePath(buf.data(), &size) == 0)
			exeDir = std::filesystem::path(buf).parent_path();
#else
		std::error_code ec;
		const std::filesystem::path exe = std::filesystem::read_symlink("/proc/self/exe", ec);
		if (!ec)
			exeDir = exe.parent_path();
#endif
		return resolveResourceRoot(exeDir);
	}();
	return root;
}

/// splitmix64 finalizer — shared by the grid-coordinate hash below.
inline uint64_t splitmix64Mix(uint64_t x)
{
	x += 0x9e3779b97f4a7c15ull;
	x = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9ull;
	x = (x ^ (x >> 27)) * 0x94d049bb133111ebull;
	return x ^ (x >> 31);
}

struct IVec3Hash
{
	std::size_t operator()(const glm::ivec3 &v) const
	{
		// Full 64-bit mix per axis (review §4.1): the old xor-shift combine
		// of std::hash<int> results produced collision patterns on regular
		// grid coordinates in the streaming unordered_maps.
		const uint64_t hx = splitmix64Mix(static_cast<uint32_t>(v.x));
		const uint64_t hy = splitmix64Mix(static_cast<uint32_t>(v.y) + 0x9e3779b97f4a7c15ull);
		const uint64_t hz = splitmix64Mix(static_cast<uint32_t>(v.z) + 0x517cc1b727220a95ull);
		return static_cast<std::size_t>(splitmix64Mix(hx ^ (hy * 0x9e3779b97f4a7c15ull) ^
													  (hz * 0x517cc1b727220a95ull)));
	}
};



struct VoxelDrawData
{
	glm::ivec3 worldOrigin;
	uint32_t flags;
};
static_assert(sizeof(VoxelDrawData) == 16, "VoxelDrawData must be 16 bytes");
static_assert(alignof(VoxelDrawData) >= 4, "VoxelDrawData must be at least 4-byte aligned");

struct Vertex
{
	// Packed position layout: chunk-local quantized at kPositionScale.
	// X/Z cover chunk-local 0..16 including greedy endpoints at boundaries;
	// Y covers the full chunk height (0..256). Out-of-range coordinates are
	// a meshing bug: packPosition asserts in Debug instead of wrapping.
	static constexpr uint32_t kXBits = 9;
	static constexpr uint32_t kYBits = 14;
	static constexpr uint32_t kZBits = 9;
	static constexpr uint32_t kXMask = (1u << kXBits) - 1u;
	static constexpr uint32_t kYMask = (1u << kYBits) - 1u;
	static constexpr uint32_t kZMask = (1u << kZBits) - 1u;
	static constexpr uint32_t kXMax = kXMask;	   // 511 -> 31.9375 at 1/16
	static constexpr uint32_t kYMax = kYMask;	   // 16383 -> 1023.9375
	static constexpr uint32_t kZMax = kZMask;

	uint32_t packedPos;        // 9 bits X (scale 16), 14 bits Y (scale 16), 9 bits Z (scale 16)
	// packedData (issue #110 layout, RGB block light #141): 0-2: normal,
	// 3-10: textureIndex, 11: useBiomeColor, 12-13: AO, 14-17: skyLight,
	// 18-21: blockLight R, 22-25: blockLight G, 26-29: blockLight B, 30-31: spare
	uint32_t packedData;
	uint16_t texCoordU;
	uint16_t texCoordV;
	uint32_t packedBiomeColor; // RGBA8

	static constexpr float kPositionScale = 16.0f;
	static constexpr float kInvPositionScale = 1.0f / 16.0f;

	/// Telemetry fallback counter (review §4.1): out-of-range coordinates
	/// are clamped (never silently wrapped) and counted in Release too, so
	/// a meshing bug is observable instead of producing mute artifacts.
	static std::atomic<uint32_t> &packPositionClampCount()
	{
		static std::atomic<uint32_t> count{0};
		return count;
	}

	static uint32_t packPosition(const glm::vec3 &localPos)
	{
		// Issue #476: lround(NaN/inf) is UB. Clamp non-finite inputs to 0
		// before rounding; the clampQ below still catches out-of-range
		// finite values and counts them.
		const float sx = std::isfinite(localPos.x) ? localPos.x : 0.0f;
		const float sy = std::isfinite(localPos.y) ? localPos.y : 0.0f;
		const float sz = std::isfinite(localPos.z) ? localPos.z : 0.0f;
		// Clamp the scaled value to long range before lround (issue #476:
		// lround of a huge finite float is also UB).
		constexpr float kLongMaxF = static_cast<float>(std::numeric_limits<long>::max() / 2);
		constexpr float kLongMinF = static_cast<float>(std::numeric_limits<long>::min() / 2);
		const float cx = std::clamp(sx * kPositionScale, kLongMinF, kLongMaxF);
		const float cy = std::clamp(sy * kPositionScale, kLongMinF, kLongMaxF);
		const float cz = std::clamp(sz * kPositionScale, kLongMinF, kLongMaxF);
		const long qx = std::lround(cx);
		const long qy = std::lround(cy);
		const long qz = std::lround(cz);
		assert(qx >= 0 && qx <= static_cast<long>(kXMax) && "chunk-local X outside packed range");
		assert(qy >= 0 && qy <= static_cast<long>(kYMax) && "chunk-local Y outside packed range");
		assert(qz >= 0 && qz <= static_cast<long>(kZMax) && "chunk-local Z outside packed range");

		const auto clampQ = [](long q, uint32_t max) -> uint32_t
		{
			if (q < 0 || q > static_cast<long>(max))
			{
				packPositionClampCount().fetch_add(1, std::memory_order_relaxed);
				return q < 0 ? 0u : max;
			}
			return static_cast<uint32_t>(q);
		};
		const uint32_t px = clampQ(qx, kXMax);
		const uint32_t py = clampQ(qy, kYMax);
		const uint32_t pz = clampQ(qz, kZMax);
		return px | (py << kXBits) | (pz << (kXBits + kYBits));
	}

	static glm::vec3 unpackPosition(uint32_t p)
	{
		const float x = static_cast<float>(p & kXMask) * kInvPositionScale;
		const float y = static_cast<float>((p >> kXBits) & kYMask) * kInvPositionScale;
		const float z = static_cast<float>((p >> (kXBits + kYBits)) & kZMask) * kInvPositionScale;
		return {x, y, z};
	}

	glm::vec3 decodePosition(const glm::vec3 &origin = {0.f, 0.f, 0.f}) const
	{
		return origin + unpackPosition(packedPos);
	}

	glm::vec2 decodeTexCoord() const
	{
		return {static_cast<float>(texCoordU), static_cast<float>(texCoordV)};
	}

	bool operator==(const Vertex &other) const
	{
		return packedPos == other.packedPos &&
		       packedData == other.packedData &&
		       texCoordU == other.texCoordU &&
		       texCoordV == other.texCoordV &&
		       packedBiomeColor == other.packedBiomeColor;
	}
};
static_assert(sizeof(Vertex) == 16, "Vertex must be 16 bytes");
// Vertex-input attribute offsets must match makeVertexInput (WorldRenderer):
// R32_UINT @0, R32_UINT @4, R16G16_UINT @8, R32_UINT @12.
static_assert(offsetof(Vertex, packedPos) == 0, "vertex attribute 0 offset");
static_assert(offsetof(Vertex, packedData) == 4, "vertex attribute 1 offset");
static_assert(offsetof(Vertex, texCoordU) == 8, "vertex attribute 2 offset");
static_assert(offsetof(Vertex, packedBiomeColor) == 12, "vertex attribute 3 offset");


inline void hash_combine(std::size_t &seed, uint32_t v)
{
	seed ^= std::hash<uint32_t>{}(v) + 0x9e3779b9 + (seed << 6) + (seed >> 2);
}

struct VertexHasher
{
	std::size_t operator()(const Vertex &vertex) const
	{
		size_t seed = 0;
		hash_combine(seed, vertex.packedPos);
		hash_combine(seed, vertex.packedData);
		hash_combine(seed, static_cast<uint32_t>(vertex.texCoordU) | (static_cast<uint32_t>(vertex.texCoordV) << 16u));
		hash_combine(seed, vertex.packedBiomeColor);
		return seed;
	}
};

static constexpr int CHUNK_SIZE = 16;										// Size of a chunk in voxels
static constexpr int CHUNK_HEIGHT = WORLD_HEIGHT;							// Height of a chunk in voxels (single definition above)
static constexpr int CHUNK_VOLUME = CHUNK_SIZE * CHUNK_HEIGHT * CHUNK_SIZE; // Total number of voxels in a chunk

/// Integer floor division by CHUNK_SIZE — the exact integer form of the
/// world->chunk convention below (review §4.3: WorldCollisionView used to
/// re-implement it privately). Correct for the full int range, no float
/// round-trip.
inline constexpr int floorDivChunk(int n)
{
	return n / CHUNK_SIZE - (n % CHUNK_SIZE < 0 ? 1 : 0);
}

/// Canonical world->chunk mapping (floor division; correct for negative
/// coordinates). The SINGLE definition of this convention (issue #206
/// review): VoxelWorld::worldToChunkCoord, WorldChunk::coord() and the
/// render-side reset guard all delegate here so the copies cannot drift.
/// Issue #476: non-finite or out-of-int-range input would make the
/// floor->int cast UB; such input maps to chunk (0,0,0).
inline glm::ivec3 worldToChunkCoord(const glm::vec3 &worldPos)
{
	constexpr float kIntMinF = static_cast<float>(std::numeric_limits<int>::min()) / 2.0f;
	constexpr float kIntMaxF = static_cast<float>(std::numeric_limits<int>::max()) / 2.0f;
	const auto safeFloorDiv = [](float v) -> int {
		if (!std::isfinite(v))
			return 0;
		const float scaled = v / static_cast<float>(CHUNK_SIZE);
		if (scaled < kIntMinF || scaled > kIntMaxF)
			return 0;
		return static_cast<int>(std::floor(scaled));
	};
	return {
		safeFloorDiv(worldPos.x),
		0,
		safeFloorDiv(worldPos.z)};
}

// Biome types based on temperature and humidity
enum BiomeType
{
	// Cold biomes
	BIOME_FROZEN_OCEAN, // Very cold, any humidity, below sea level
	BIOME_SNOWY_TUNDRA, // Very cold, low humidity
	BIOME_SNOWY_TAIGA,	// Cold, medium humidity (snowy forest)
	BIOME_ICE_SPIKES,	// Very cold, high humidity

	// Temperate biomes
	BIOME_OCEAN,		// Any temp, below sea level
	BIOME_BEACH,		// Coastal areas
	BIOME_PLAINS,		// Moderate temp, low humidity
	BIOME_FOREST,		// Moderate temp, medium humidity
	BIOME_BIRCH_FOREST, // Moderate temp, medium-high humidity
	BIOME_DARK_FOREST,	// Moderate temp, high humidity
	BIOME_SWAMP,		// Moderate temp, very high humidity
	BIOME_RIVER,		// River biome

	// Hot biomes
	BIOME_DESERT,	// Hot, very low humidity
	BIOME_SAVANNA,	// Hot, low humidity
	BIOME_JUNGLE,	// Hot, high humidity
	BIOME_BADLANDS, // Hot, medium humidity (mesa)

	// Elevation-based biomes
	BIOME_MOUNTAINS,	   // High elevation
	BIOME_SNOWY_MOUNTAINS, // Very high elevation

	// Phase 3 biome expansion — append-only to preserve existing ordinals
	BIOME_FLOWER_MEADOW,
	BIOME_CHERRY_GROVE,
	BIOME_AUTUMN_FOREST,
	BIOME_REDWOOD_FOREST,
	BIOME_MANGROVE_SWAMP,
	BIOME_BAMBOO_JUNGLE,
	BIOME_MOOR,
	BIOME_GLACIER,
	BIOME_FROZEN_RIVER,
	BIOME_VOLCANIC,
	BIOME_OASIS,
	BIOME_MUSHROOM_FIELDS,
	BIOME_CORAL_REEF,

	BIOME_COUNT
};

static_assert(BIOME_SNOWY_MOUNTAINS == 17,
			  "Existing BiomeType ordinals must remain stable");
static_assert(BIOME_FLOWER_MEADOW == 18,
			  "Phase 3 biomes must be appended after legacy biomes");
static_assert(BIOME_COUNT <= 256, "BiomeType values exceed uint8_t-compatible range");

static const char *const biomeTypeString[BIOME_COUNT] = {
	"Frozen Ocean",     // BIOME_FROZEN_OCEAN
	"Snowy Tundra",     // BIOME_SNOWY_TUNDRA
	"Snowy Taiga",      // BIOME_SNOWY_TAIGA
	"Ice Spikes",       // BIOME_ICE_SPIKES
	"Ocean",            // BIOME_OCEAN
	"Beach",            // BIOME_BEACH
	"Plains",           // BIOME_PLAINS
	"Forest",           // BIOME_FOREST
	"Birch Forest",     // BIOME_BIRCH_FOREST
	"Dark Forest",      // BIOME_DARK_FOREST
	"Swamp",            // BIOME_SWAMP
	"River",            // BIOME_RIVER
	"Desert",           // BIOME_DESERT
	"Savanna",          // BIOME_SAVANNA
	"Jungle",           // BIOME_JUNGLE
	"Badlands",         // BIOME_BADLANDS
	"Mountains",        // BIOME_MOUNTAINS
	"Snowy Mountains",  // BIOME_SNOWY_MOUNTAINS
	"Flower Meadow",    // BIOME_FLOWER_MEADOW
	"Cherry Grove",     // BIOME_CHERRY_GROVE
	"Autumn Forest",    // BIOME_AUTUMN_FOREST
	"Redwood Forest",   // BIOME_REDWOOD_FOREST
	"Mangrove Swamp",   // BIOME_MANGROVE_SWAMP
	"Bamboo Jungle",    // BIOME_BAMBOO_JUNGLE
	"Moor",             // BIOME_MOOR
	"Glacier",          // BIOME_GLACIER
	"Frozen River",     // BIOME_FROZEN_RIVER
	"Volcanic",         // BIOME_VOLCANIC
	"Oasis",            // BIOME_OASIS
	"Mushroom Fields",  // BIOME_MUSHROOM_FIELDS
	"Coral Reef",       // BIOME_CORAL_REEF
};

static_assert(sizeof(biomeTypeString) / sizeof(biomeTypeString[0]) == BIOME_COUNT,
			  "Every BiomeType needs a display name");

enum TextureType
{
	BEDROCK,
	BRICKS,
	COBBLESTONE,
	DIRT,
	GLASS,
	GRASS_TOP,
	GRASS_SIDE,
	GRAVEL,
	OAK_LEAVES,
	OAK_LOG_TOP,
	OAK_LOG,
	OAK_PLANKS,
	SAND,
	SNOW,
	STONE_BRICKS,
	STONE,
	// ORES
	COAL_ORE,
	COPPER_ORE,
	DIAMOND_ORE,
	EMERALD_ORE,
	GOLD_ORE,
	IRON_ORE,
	LAPIS_ORE,
	REDSTONE_ORE,
	WATER,
	// Append-only expansions (keep 0..WATER ordinals stable)
	// Wood / vegetation
	BIRCH_LOG,
	BIRCH_LOG_TOP,
	BIRCH_LEAVES,
	SPRUCE_LOG,
	SPRUCE_LOG_TOP,
	SPRUCE_LEAVES,
	JUNGLE_LOG,
	JUNGLE_LOG_TOP,
	JUNGLE_LEAVES,
	ACACIA_LOG,
	ACACIA_LOG_TOP,
	ACACIA_LEAVES,
	DARK_OAK_LOG,
	DARK_OAK_LOG_TOP,
	DARK_OAK_LEAVES,
	CACTUS,
	CACTUS_TOP,
	// Climate surfaces
	RED_SAND,
	SANDSTONE,
	RED_SANDSTONE,
	TERRACOTTA,
	ORANGE_TERRACOTTA,
	RED_TERRACOTTA,
	YELLOW_TERRACOTTA,
	WHITE_TERRACOTTA,
	BROWN_TERRACOTTA,
	COARSE_DIRT,
	PODZOL,
	CLAY,
	MUD,
	MOSS_BLOCK,
	// Ice / stone variants
	ICE,
	PACKED_ICE,
	BLUE_ICE,
	ANDESITE,
	DIORITE,
	GRANITE,
	DEEPSLATE,
	DEEPSLATE_TOP,
	TUFF,
	MOSSY_COBBLESTONE,
	// Phase 3 biome blocks (append-only)
	CHERRY_LOG,
	CHERRY_LOG_TOP,
	CHERRY_LEAVES,
	MANGROVE_LOG,
	MANGROVE_LOG_TOP,
	MANGROVE_ROOTS,
	MANGROVE_ROOTS_TOP,
	MANGROVE_LEAVES,
	BAMBOO_BLOCK,
	BAMBOO_BLOCK_TOP,
	BAMBOO_STALK,
	RED_MUSHROOM_BLOCK,
	BROWN_MUSHROOM_BLOCK,
	MUSHROOM_STEM,
	BASALT,
	BASALT_TOP,
	BLACKSTONE,
	MAGMA,
	TUBE_CORAL_BLOCK,
	BRAIN_CORAL_BLOCK,
	BUBBLE_CORAL_BLOCK,
	FIRE_CORAL_BLOCK,
	HORN_CORAL_BLOCK,
	// Phase 4 underground blocks (append-only)
	LAVA,
	DEEPSLATE_COAL_ORE,
	DEEPSLATE_COPPER_ORE,
	DEEPSLATE_DIAMOND_ORE,
	DEEPSLATE_EMERALD_ORE,
	DEEPSLATE_GOLD_ORE,
	DEEPSLATE_IRON_ORE,
	DEEPSLATE_LAPIS_ORE,
	DEEPSLATE_REDSTONE_ORE,
	DRIPSTONE_BLOCK,
	// Phase 5 aquatic blocks (append-only)
	KELP,
	KELP_TOP,
	SHORT_GRASS,
	FERN,
	WILDFLOWER,
	DRY_SHRUB,
	SEAGRASS,
	LILY_PAD,
	COUNT, // Keep last
	AIR	   // Keep after count beacuse AIR is not a texture
};

static_assert(CHERRY_LOG == MOSSY_COBBLESTONE + 1,
			  "Phase 3 TextureType entries must stay append-only");
static_assert(LAVA == HORN_CORAL_BLOCK + 1,
			  "Phase 4 TextureType entries must stay append-only");
static_assert(KELP == DRIPSTONE_BLOCK + 1,
			  "Phase 5 TextureType entries must stay append-only");
enum class BlockMedium : uint8_t
{
	None,
	Water,
	Lava,
};

inline constexpr BlockMedium blockContainedMedium(TextureType type)
{
	switch (type)
	{
	case WATER:
	case SEAGRASS:
	case KELP:
	case KELP_TOP:
		return BlockMedium::Water;
	case LAVA:
		return BlockMedium::Lava;
	default:
		return BlockMedium::None;
	}
}

inline constexpr bool blockHasFluid(TextureType type)
{
	return blockContainedMedium(type) != BlockMedium::None;
}

/// Fluid-occupancy view (issue #120 review): the water renderer only ever
/// emits the Water material, so the contained medium collapses to "does
/// this cell hold renderable water". Independent of BlockShape — a
/// cross-shaped KELP and a future waterlogged cube hold water exactly like
/// a plain WATER cell. Single name for this predicate (review §4.1): the
/// former blockIsWater duplicate was removed so the two cannot diverge.
inline constexpr bool blockContainsWater(TextureType type)
{
	return blockContainedMedium(type) == BlockMedium::Water;
}

struct Voxel
{
	uint8_t type; // Supports up to 256 block types (0-255)

	constexpr TextureType getTextureType() const { return static_cast<TextureType>(type); }
	constexpr BlockMedium containedMedium() const { return blockContainedMedium(static_cast<TextureType>(type)); }
	constexpr bool isWater() const { return containedMedium() == BlockMedium::Water; }
	constexpr bool hasFluid() const { return containedMedium() != BlockMedium::None; }
};
// Ensure TextureType fits in Voxel::type (uint8_t)
static_assert(static_cast<int>(AIR) <= 255, "TextureType values exceed uint8_t range for Voxel::type");
static_assert(sizeof(Voxel) == 1, "Voxel must be exactly 1 byte");


inline constexpr std::array<std::string_view, COUNT> textureTypeString = [] {
	std::array<std::string_view, COUNT> names{};
	names[BEDROCK] = "Bedrock";
	names[BRICKS] = "Bricks";
	names[COBBLESTONE] = "Cobblestone";
	names[DIRT] = "Dirt";
	names[GLASS] = "Glass";
	names[GRASS_TOP] = "Grass Top";
	names[GRASS_SIDE] = "Grass Side";
	names[GRAVEL] = "Gravel";
	names[OAK_LEAVES] = "Oak Leaves";
	names[OAK_LOG_TOP] = "Oak Log Top";
	names[OAK_LOG] = "Oak Log";
	names[OAK_PLANKS] = "Oak Planks";
	names[SAND] = "Sand";
	names[SNOW] = "Snow";
	names[STONE_BRICKS] = "Stone Bricks";
	names[STONE] = "Stone";
	names[COAL_ORE] = "Coal Ore";
	names[COPPER_ORE] = "Copper Ore";
	names[DIAMOND_ORE] = "Diamond Ore";
	names[EMERALD_ORE] = "Emerald Ore";
	names[GOLD_ORE] = "Gold Ore";
	names[IRON_ORE] = "Iron Ore";
	names[LAPIS_ORE] = "Lapis Ore";
	names[REDSTONE_ORE] = "Redstone Ore";
	names[WATER] = "Water";
	names[BIRCH_LOG] = "Birch Log";
	names[BIRCH_LOG_TOP] = "Birch Log Top";
	names[BIRCH_LEAVES] = "Birch Leaves";
	names[SPRUCE_LOG] = "Spruce Log";
	names[SPRUCE_LOG_TOP] = "Spruce Log Top";
	names[SPRUCE_LEAVES] = "Spruce Leaves";
	names[JUNGLE_LOG] = "Jungle Log";
	names[JUNGLE_LOG_TOP] = "Jungle Log Top";
	names[JUNGLE_LEAVES] = "Jungle Leaves";
	names[ACACIA_LOG] = "Acacia Log";
	names[ACACIA_LOG_TOP] = "Acacia Log Top";
	names[ACACIA_LEAVES] = "Acacia Leaves";
	names[DARK_OAK_LOG] = "Dark Oak Log";
	names[DARK_OAK_LOG_TOP] = "Dark Oak Log Top";
	names[DARK_OAK_LEAVES] = "Dark Oak Leaves";
	names[CACTUS] = "Cactus";
	names[CACTUS_TOP] = "Cactus Top";
	names[RED_SAND] = "Red Sand";
	names[SANDSTONE] = "Sandstone";
	names[RED_SANDSTONE] = "Red Sandstone";
	names[TERRACOTTA] = "Terracotta";
	names[ORANGE_TERRACOTTA] = "Orange Terracotta";
	names[RED_TERRACOTTA] = "Red Terracotta";
	names[YELLOW_TERRACOTTA] = "Yellow Terracotta";
	names[WHITE_TERRACOTTA] = "White Terracotta";
	names[BROWN_TERRACOTTA] = "Brown Terracotta";
	names[COARSE_DIRT] = "Coarse Dirt";
	names[PODZOL] = "Podzol";
	names[CLAY] = "Clay";
	names[MUD] = "Mud";
	names[MOSS_BLOCK] = "Moss Block";
	names[ICE] = "Ice";
	names[PACKED_ICE] = "Packed Ice";
	names[BLUE_ICE] = "Blue Ice";
	names[ANDESITE] = "Andesite";
	names[DIORITE] = "Diorite";
	names[GRANITE] = "Granite";
	names[DEEPSLATE] = "Deepslate";
	names[DEEPSLATE_TOP] = "Deepslate Top";
	names[TUFF] = "Tuff";
	names[MOSSY_COBBLESTONE] = "Mossy Cobblestone";
	names[CHERRY_LOG] = "Cherry Log";
	names[CHERRY_LOG_TOP] = "Cherry Log Top";
	names[CHERRY_LEAVES] = "Cherry Leaves";
	names[MANGROVE_LOG] = "Mangrove Log";
	names[MANGROVE_LOG_TOP] = "Mangrove Log Top";
	names[MANGROVE_ROOTS] = "Mangrove Roots";
	names[MANGROVE_ROOTS_TOP] = "Mangrove Roots Top";
	names[MANGROVE_LEAVES] = "Mangrove Leaves";
	names[BAMBOO_BLOCK] = "Bamboo Block";
	names[BAMBOO_BLOCK_TOP] = "Bamboo Block Top";
	names[BAMBOO_STALK] = "Bamboo Stalk";
	names[RED_MUSHROOM_BLOCK] = "Red Mushroom Block";
	names[BROWN_MUSHROOM_BLOCK] = "Brown Mushroom Block";
	names[MUSHROOM_STEM] = "Mushroom Stem";
	names[BASALT] = "Basalt";
	names[BASALT_TOP] = "Basalt Top";
	names[BLACKSTONE] = "Blackstone";
	names[MAGMA] = "Magma";
	names[TUBE_CORAL_BLOCK] = "Tube Coral Block";
	names[BRAIN_CORAL_BLOCK] = "Brain Coral Block";
	names[BUBBLE_CORAL_BLOCK] = "Bubble Coral Block";
	names[FIRE_CORAL_BLOCK] = "Fire Coral Block";
	names[HORN_CORAL_BLOCK] = "Horn Coral Block";
	names[LAVA] = "Lava";
	names[DEEPSLATE_COAL_ORE] = "Deepslate Coal Ore";
	names[DEEPSLATE_COPPER_ORE] = "Deepslate Copper Ore";
	names[DEEPSLATE_DIAMOND_ORE] = "Deepslate Diamond Ore";
	names[DEEPSLATE_EMERALD_ORE] = "Deepslate Emerald Ore";
	names[DEEPSLATE_GOLD_ORE] = "Deepslate Gold Ore";
	names[DEEPSLATE_IRON_ORE] = "Deepslate Iron Ore";
	names[DEEPSLATE_LAPIS_ORE] = "Deepslate Lapis Ore";
	names[DEEPSLATE_REDSTONE_ORE] = "Deepslate Redstone Ore";
	names[DRIPSTONE_BLOCK] = "Dripstone Block";
	names[KELP] = "Kelp";
	names[KELP_TOP] = "Kelp Top";
	names[SHORT_GRASS] = "Short Grass";
	names[FERN] = "Fern";
	names[WILDFLOWER] = "Wildflower";
	names[DRY_SHRUB] = "Dry Shrub";
	names[SEAGRASS] = "Seagrass";
	names[LILY_PAD] = "Lily Pad";
	return names;
}();

constexpr bool allTextureTypeNamesDefined()
{
	for (const std::string_view name : textureTypeString)
	{
		if (name.empty())
			return false;
	}
	return true;
}

static_assert(textureTypeString.size() == static_cast<std::size_t>(COUNT));
static_assert(allTextureTypeNamesDefined(),
			  "Every TextureType before COUNT must have a display name");

enum ChunkState
{
	UNLOADED,
	GENERATED,
	MESHED
};
