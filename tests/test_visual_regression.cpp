/// Deterministic visual-regression harness for the Vulkan graphics pipeline
/// (issue #142).
///
/// Renders a fixed set of scenes offscreen through the PRODUCTION
/// WorldRenderer pass graph (Shadow → Opaque → Water → Sky → Post) with
/// pinned world seed, camera, dayTime and animation time, then compares the
/// readback against committed tolerant references in
/// tests/visual-references/ (never bit-exact across GPU vendors).
///
/// An additional self-contained numeric check (no references) validates the
/// SSAO camera-motion stability (issue #138): the noon_terrain setup is
/// rendered at two nearby poses with SSAO on and off, and the AO-on motion
/// delta must stay within the no-AO parallax baseline.
///
/// Usage:
///   ft_vox_visual_tests [--update-references] [--smoke]
///                       [--scene NAME]... [--refs DIR] [--out DIR]
///
/// Exit codes: 0 = pass, 1 = failure, 77 = environment skip (no Vulkan).
/// Run from the repository root so ./ressources/ resolves (ctest does).

#include "VisualHarness.hpp"
#include "RenderingCapture.hpp"
#include "VisualImage.hpp"

#include "Chunk/TerrainGenerator.hpp"
#include "Renderer/BiomeFog.hpp"
#include "Renderer/ScreenSpace.hpp"
#include "Renderer/ResourcePackReader.hpp"
#include "World/WorldCollisionView.hpp"
#include "utils.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <cstdlib>
#include <numeric>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <span>
#include <string>
#include <vector>

namespace fs = std::filesystem;
using visual::CompareThresholds;
using visual::ImageMetrics;
using visual::RgbaImage;

namespace
{

/// Derive a scene's atmosphere exactly like the engine does every frame
/// (Engine::tickDayCycle): the day-time derivation followed by the view-
/// distance fog scaling. Scenes must pin the same shader parameters the
/// runtime renders with for the same settings — deriving only from dayTime
/// here would silently diverge from the engine whenever the automatic
/// atmosphere scales with the view distance.
void deriveSceneAtmosphere(ShaderParameters &shader, int maxRenderDistance)
{
	updateAtmosphereFromDayTime(shader);
	scaleAtmosphereForViewDistance(shader, maxRenderDistance);
}

// ---------------------------------------------------------------------------
// Small image-stat helpers for targeted per-scene invariants (issue #142 §6).
// ---------------------------------------------------------------------------

struct RegionStats
{
	double meanLuma = 0.0;
	double minLuma = 255.0;
	double maxLuma = 0.0;
	double meanR = 0.0;
	double meanG = 0.0;
	double meanB = 0.0;
};

/// Stats over row range [y0, y1).
RegionStats rowStats(const RgbaImage &image, uint32_t y0, uint32_t y1)
{
	RegionStats s;
	long long count = 0;
	y0 = std::min(y0, image.height);
	y1 = std::min(y1, image.height);
	for (uint32_t y = y0; y < y1; ++y)
	{
		for (uint32_t x = 0; x < image.width; ++x)
		{
			const uint8_t *p = &image.pixels[(size_t(y) * image.width + x) * 4];
			const double luma = 0.2126 * p[0] + 0.7152 * p[1] + 0.0722 * p[2];
			s.meanLuma += luma;
			s.meanR += p[0];
			s.meanG += p[1];
			s.meanB += p[2];
			s.minLuma = std::min(s.minLuma, luma);
			s.maxLuma = std::max(s.maxLuma, luma);
			++count;
		}
	}
	if (count)
	{
		s.meanLuma /= count;
		s.meanR /= count;
		s.meanG /= count;
		s.meanB /= count;
	}
	return s;
}

void need(bool condition, std::vector<std::string> &errors, const std::string &message)
{
	if (!condition)
		errors.push_back(message);
}

// ---------------------------------------------------------------------------
// Deterministic spot finders: pure TerrainGenerator sampling, no chunk state,
// so a given seed always resolves the same camera anchor.
// ---------------------------------------------------------------------------

glm::ivec2 findLandColumn(TerrainGenerator &gen, int minHeight, int maxHeight, int laneZ)
{
	for (int x = 0; x <= 8192; x += 8)
	{
		const int h = gen.getTerrainSample(x, laneZ).postErosionHeight;
		if (h >= minHeight && h <= maxHeight)
			return {x, laneZ};
	}
	return {0, laneZ};
}

glm::ivec2 findShoreCrossing(TerrainGenerator &gen, int &outLane)
{
	// A low beach (not a cliff) followed by a persistent body of water: the
	// next four samples must sit below sea level and get deeper. The land
	// must ALSO stay low behind the beach, so a camera standing in the
	// water looking at the coast sees shore + terrain, not a cliff wall.
	// Several lanes are probed; sea shape varies wildly per lane.
	for (int lane : {24, 40, 8, 56, 16, 48, 32, 0, 64})
	{
		for (int x = 16; x <= 16384; x += 8)
		{
			const int land = gen.getTerrainSample(x, lane).postErosionHeight;
			if (land < TerrainGenerator::SEA_LEVEL + 2 || land > TerrainGenerator::SEA_LEVEL + 10)
				continue;
			const int behind1 = gen.getTerrainSample(x - 8, lane).postErosionHeight;
			const int behind2 = gen.getTerrainSample(x - 16, lane).postErosionHeight;
			if (behind1 > TerrainGenerator::SEA_LEVEL + 16 || behind2 > TerrainGenerator::SEA_LEVEL + 26)
				continue;
			bool water = true;
			for (int step = 1; step <= 4; ++step)
			{
				const int h = gen.getTerrainSample(x + 8 * step, lane).postErosionHeight;
				if (h > TerrainGenerator::SEA_LEVEL - 2 || (step == 4 && h > TerrainGenerator::SEA_LEVEL - 4))
					water = false;
			}
			if (water)
			{
				outLane = lane;
				return {x, lane};
			}
		}
	}
	return {0, 0};
}

glm::ivec2 findDeepWaterColumn(TerrainGenerator &gen, int laneZ)
{
	for (int x = 0; x <= 16384; x += 8)
	{
		if (gen.getTerrainSample(x, laneZ).postErosionHeight <= TerrainGenerator::SEA_LEVEL - 8)
			return {x, laneZ};
	}
	return {0, laneZ};
}

/// Shallow submerged shelf: seabed 6-10 blocks under the waterline on the
/// lane and still shelf-like a few samples toward -X, so a submerged camera
/// frames the vegetated floor, the water column and the surface above at
/// once (the underwater scene's flooded-forest framing).
glm::ivec2 findSeabedShelf(TerrainGenerator &gen, int laneZ, int &outDepth)
{
	for (int x = 64; x <= 16384; x += 8)
	{
		const int h = gen.getTerrainSample(x, laneZ).postErosionHeight;
		if (h > TerrainGenerator::SEA_LEVEL - 6 || h < TerrainGenerator::SEA_LEVEL - 10)
			continue;
		bool shelf = true;
		for (int step = 1; step <= 3 && shelf; ++step)
		{
			const int ahead = gen.getTerrainSample(x - 8 * step, laneZ).postErosionHeight;
			shelf = ahead <= TerrainGenerator::SEA_LEVEL - 5 && ahead >= TerrainGenerator::SEA_LEVEL - 11;
		}
		if (!shelf)
			continue;
		outDepth = TerrainGenerator::SEA_LEVEL - h;
		return {x, laneZ};
	}
	outDepth = 0;
	return {0, laneZ};
}

/// Chunk-aligned anchor for the sealed cave room (cave_emissive and the
/// auto_exposure scenes): thick rock so the carved room stays sealed; the
/// room is centered inside one chunk (local 8, 38, 8) so light BFS never
/// crosses a border.
glm::vec3 findCaveAnchor(TerrainGenerator &gen)
{
	const glm::ivec2 col = findLandColumn(gen, 85, 130, 8);
	const int baseX = (col.x / CHUNK_SIZE) * CHUNK_SIZE;
	const int baseZ = (col.y / CHUNK_SIZE) * CHUNK_SIZE;
	return glm::vec3(float(baseX + 8), 38.f, float(baseZ + 8));
}

/// Carve the squashed-sphere cavity (dy weighted 1.2): the floor ends up
/// around y = 34 near the center, stepping up towards the rim. Light-source
/// fixtures (lava/magma) are added by the caller, if any.
void carveCaveRoom(RenderWorldBridge &chunks, const glm::vec3 &anchor)
{
	const int cx = int(anchor.x), cy = int(anchor.y), cz = int(anchor.z);
	for (int dz = -6; dz <= 6; ++dz)
		for (int dx = -6; dx <= 6; ++dx)
			for (int dy = -5; dy <= 4; ++dy)
			{
				const float room = float(dx * dx + dz * dz) + float(dy * dy) * 1.44f;
				if (room <= 30.f)
					chunks.deleteVoxel(glm::vec3(float(cx + dx), float(cy + dy), float(cz + dz)));
			}
}

float yawToward(const glm::vec3 &from, const glm::vec3 &to)
{
	return glm::degrees(std::atan2(to.z - from.z, to.x - from.x));
}

/// The deterministic audit lake (water_shore family + audit + water surface
/// scenes): closed basin at fixed world coordinates around (20, 108, 0), so
/// every consumer sees identical geometry regardless of surrounding terrain.
/// Shelves 104 / 102 / 98 give shallow→deep bands, a stone cliff + oak cross
/// the reflection, a stone bridge spans overhead and seagrass/kelp populate
/// the floor. Requires an area build covering [-24..40]x[-28..28].
void buildAuditLake(VisualHarness &h)
{
	for (int x = -24; x <= 40; ++x)
		for (int z = -28; z <= 28; ++z)
			for (int y = 98; y <= 125; ++y)
			{
				TextureType block = AIR;
				int floor = x < -12 ? 104 : (x < -6 ? 102 : 98);
				if (y <= floor)
					block = SAND;
				else if (y <= 104)
					block = WATER;
				if (x >= -20 && x <= -17 && y <= 115)
					block = STONE;
				if (x >= -14 && x <= -12 && z >= -5 && z <= -3 && y <= 115)
					block = OAK_LOG;
				if (x >= -16 && x <= -10 && z >= -7 && z <= -1 && y >= 114 && y <= 118)
					block = OAK_LEAVES;
				if (x >= -2 && x <= 2 && z >= -10 && z <= 10 && y == 110)
					block = STONE;
				if (x == 8 && z % 4 == 0 && y == 99)
					block = SEAGRASS;
				if (x == 10 && z % 5 == 0 && y >= 99 && y <= 102)
					block = y == 102 ? KELP_TOP : KELP;
				h.chunks().placeVoxel(glm::vec3(float(x), float(y), float(z)), block);
			}
}

/// Highest active voxel in a column of the loaded world — the real surface
/// (post perturbation/vegetation), unlike the sample-based approximation.
int groundHeightAt(RenderWorldBridge &chunks, int x, int z)
{
	for (int y = CHUNK_HEIGHT - 1; y > 0; --y)
		if (chunks.isVoxelActive(glm::vec3(float(x), float(y), float(z))))
			return y;
	return TerrainGenerator::SEA_LEVEL;
}

// ---------------------------------------------------------------------------
// Scene descriptions.
// ---------------------------------------------------------------------------

struct SceneRun
{
	VisualHarness &harness;
	std::vector<entities::MobRenderState> mobs;
	bool worldEdited = false;
	/// Free-form anchor a spot() lambda can leave for its fixture().
	glm::vec3 anchor{0.0f};
	/// Derived dropped-item presentation (issue #229): the item_entities
	/// scene fills this; every other scene renders with no items.
	std::vector<ItemRenderState> items{};
};

struct SceneSpec
{
	const char *name = "";
	int seed = 0;
	float dayTime = 0.25f;
	/// Pinned animation time (water waves, foliage wind, star twinkle, grain).
	float time = 0.0f;
	int areaRadiusChunks = 6;
	bool underwater = false;
	/// Render through the dedicated spatial-AA pass (issue #143): golden
	/// scenes keep the shipping default (FXAA 3.11 on); the aa_silhouette A/B
	/// pair opts out to pin the composite-straight-to-swapchain bypass path.
	bool fxaa = true;
	/// Render through the AUTO exposure path (issue #140) instead of the
	/// fixed manual exposure the existing golden references were captured
	/// with. See the double-render block in main for how the bit-identical
	/// determinism check is preserved for adapting scenes.
	bool autoExposure = false;
	/// Render an extra base frame with no mobs (entity/terrain consistency).
	bool mobDeltaBase = false;
	CompareThresholds thresholds{};
	/// Camera placement from terrain samples (runs before the area build).
	std::function<void(SceneRun &)> spot;
	/// Optional world fixture: voxel edits / mobs (runs after the build).
	std::function<void(SceneRun &)> fixture;
	/// Targeted numeric assertions on the actual (and optional mob-free) image.
	std::function<std::vector<std::string>(const RgbaImage &actual, const RgbaImage &mobFreeBase)> invariants;
};

/// Shared noon terrain viewpoint (noon_terrain + auto_exposure_noon): a fixed
/// camera over sunlit mixed terrain with tight fog for long shadows.
void spotNoonTerrain(SceneRun &run)
{
	VisualHarness &h = run.harness;
	const glm::ivec2 col = findLandColumn(h.terrain(), 70, 100, 8);
	const float ground = float(h.terrain().getTerrainSample(col.x, col.y).postErosionHeight);
	h.camera().setPosition(glm::vec3(col.x + 10.f, ground + 29.f, col.y + 10.f));
	h.camera().setYawPitch(225.f, -28.f); // look back across the anchor column
	h.shader().fogStart = 60.f;
	h.shader().fogEnd = 135.f;
}

/// Shared AA-silhouette viewpoint (aa_silhouette + aa_silhouette_off, issue
/// #143): an elevated side view of the diagonal staircase fixture below, so
/// its top edge crosses the frame as one pronounced line against the bright
/// noon sky while the sky keeps the upper third of the frame.
void spotAaSilhouette(SceneRun &run)
{
	VisualHarness &h = run.harness;
	const glm::ivec2 col = findLandColumn(h.terrain(), 70, 100, 8);
	const float ground = float(h.terrain().getTerrainSample(col.x, col.y).postErosionHeight);
	run.anchor = glm::vec3(float(col.x), ground, float(col.y));
	// Camera sits past the high end of the staircase, looking back along the
	// perpendicular of the (+X, -Z) ascent: near steps low in frame, far steps
	// climbing past eye height into the sky.
	h.camera().setPosition(glm::vec3(col.x + 36.f, ground + 12.f, col.y + 4.f));
	h.camera().setYawPitch(-135.f, -4.f);
	h.shader().fogStart = 80.f;
	h.shader().fogEnd = 200.f; // keep the silhouette crisp against the sky
}

/// Shared AA-silhouette fixture (issue #143): a 32-step stone staircase
/// climbing diagonally (+X while -Z, one block higher per step) out of a
/// flattened grass pad, with oak-leaf clusters attached beside the silhouette.
/// The pad makes the whole fixture independent of local terrain detail, so
/// both A/B scenes see byte-identical geometry.
void fixtureAaSilhouette(SceneRun &run)
{
	RenderWorldBridge &chunks = run.harness.chunks();
	const int sx = int(run.anchor.x), base = int(run.anchor.y), sz = int(run.anchor.z);
	// Flatten a pad around the staircase: clear everything above the pad
	// plane (vegetation included), fill hollows up to it, cap with grass.
	for (int x = sx - 3; x <= sx + 34; ++x)
		for (int z = sz - 34; z <= sz + 6; ++z)
		{
			const int ground = groundHeightAt(chunks, x, z);
			for (int y = base + 1; y <= ground; ++y)
				chunks.placeVoxel(glm::vec3(float(x), float(y), float(z)), AIR);
			for (int y = ground + 1; y < base; ++y)
				chunks.placeVoxel(glm::vec3(float(x), float(y), float(z)), DIRT);
			chunks.placeVoxel(glm::vec3(float(x), float(base), float(z)), GRASS_TOP);
		}
	// One stone column per step; step i tops out at base + 1 + i, so even
	// the first step breaks the pad line and the last clears the camera.
	for (int i = 0; i < 32; ++i)
		for (int y = base; y <= base + 1 + i; ++y)
			chunks.placeVoxel(glm::vec3(float(sx + i), float(y), float(sz - i)), STONE);
	// Leaf clusters attached beside the silhouette (face-adjacent to steps 12
	// and 22 without eroding the steps): organic borders the FXAA span search
	// must smooth without eating into the hard staircase line.
	const auto leafBlob = [&](const glm::ivec3 &center) {
		for (int dz = -1; dz <= 1; ++dz)
			for (int dy = -1; dy <= 1; ++dy)
				for (int dx = -1; dx <= 1; ++dx)
					if (std::abs(dx) + std::abs(dy) + std::abs(dz) <= 2)
						chunks.placeVoxel(glm::vec3(float(center.x + dx), float(center.y + dy),
													float(center.z + dz)),
										  OAK_LEAVES);
	};
	leafBlob(glm::ivec3(sx + 12, base + 14, sz - 10));
	leafBlob(glm::ivec3(sx + 22, base + 24, sz - 20));
	run.worldEdited = true;
}

/// Shared AA-close-up viewpoint (aa_closeup + aa_closeup_off, issue #143):
/// a stone wall 3-4 m in front of the camera fills the lower frame with
/// nearest-magnified, high-contrast block texels. Pins the acceptance
/// criterion that spatial AA must NOT soften crisp pixel-art texture detail
/// while it smooths silhouettes (review P2: the early exit only protects
/// low-contrast regions, so magnified-texel borders must be checked).
void spotAaCloseup(SceneRun &run)
{
	VisualHarness &h = run.harness;
	const glm::ivec2 col = findLandColumn(h.terrain(), 70, 100, 8);
	const float ground = float(h.terrain().getTerrainSample(col.x, col.y).postErosionHeight);
	run.anchor = glm::vec3(float(col.x), ground, float(col.y));
	h.camera().setPosition(glm::vec3(col.x + 0.5f, ground + 3.2f, col.y + 0.5f));
	h.camera().setYawPitch(0.f, -12.f); // yaw 0 = +X: level gaze onto the wall
	h.shader().fogStart = 80.f;
	h.shader().fogEnd = 200.f;
}

/// Shared AA-close-up fixture: a 13x7 stone wall at +X with an oak-leaf
/// parapet, so one view mixes hard geometric wall edges, magnified stone
/// texels and an organic leaf border against the sky.
void fixtureAaCloseup(SceneRun &run)
{
	RenderWorldBridge &chunks = run.harness.chunks();
	const int sx = int(run.anchor.x), base = int(run.anchor.y), sz = int(run.anchor.z);
	// Clear a corridor between camera and wall (vegetation would occlude).
	for (int x = sx + 1; x <= sx + 3; ++x)
		for (int z = sz - 8; z <= sz + 8; ++z)
			for (int y = base + 1; y <= base + 9; ++y)
				chunks.placeVoxel(glm::vec3(float(x), float(y), float(z)), AIR);
	// The wall itself (single thickness) + leaf parapet on top.
	for (int z = sz - 6; z <= sz + 6; ++z)
	{
		for (int y = base + 1; y <= base + 7; ++y)
			chunks.placeVoxel(glm::vec3(float(sx + 4), float(y), float(z)), STONE);
		chunks.placeVoxel(glm::vec3(float(sx + 4), float(base + 8), float(z)), OAK_LEAVES);
	}
	run.worldEdited = true;
}

std::vector<SceneSpec> buildSceneTable()
{
	std::vector<SceneSpec> scenes;

	// --- lod_relief ---------------------------------------------------------
	// LOD meshes from 48 blocks on, over a wooded slope (issue #572). Without
	// side faces, trunks, canopies and steps show the sky through them.
	scenes.push_back({});
	SceneSpec &lod = scenes.back();
	lod.name = "lod_relief";
	lod.seed = -54321;
	lod.dayTime = 0.37f;
	lod.time = 11.0f;
	lod.spot = [](SceneRun &run) {
		run.harness.camera().setPosition({496.f, 116.f, -116.f});
		run.harness.camera().setYawPitch(90.f, -30.f);
	};
	lod.fixture = [](SceneRun &run) { run.harness.simplifyDistantChunks(48.f); };

	// --- noon_terrain -------------------------------------------------------
	// Grass/stone/sand/foliage in direct sun with visible shadows: color
	// space, mips/filtering, fog, CSM and the base post stack.
	scenes.push_back({});
	SceneSpec &noon = scenes.back();
	noon.name = "noon_terrain";
	noon.seed = 4217;
	noon.dayTime = 0.30f; // full day factor, sun low enough for long shadows
	noon.time = 11.0f;
	noon.spot = spotNoonTerrain;
	noon.invariants = [](const RgbaImage &actual, const RgbaImage &) {
		std::vector<std::string> errors;
		// Top 5% rows stay genuinely sky/clouds for this fixed camera. The wider
		// 15% band used before issue #136 was dominated by tree canopy and
		// distant terrain, whose nearest-sampling aliasing speckle the mip chain
		// removed (band luma 96.6 -> 91.0 at 5%, 74.0 at 15%); ground luma is
		// unchanged (79.7 -> 79.9), so 5% keeps healthy margins on both checks.
		const RegionStats sky = rowStats(actual, 0, actual.height * 5 / 100);
		const RegionStats ground = rowStats(actual, actual.height * 60 / 100, actual.height);
		need(sky.meanLuma > 80.0, errors, "sky band too dark for noon (mean luma " + std::to_string(sky.meanLuma) + ")");
		need(ground.maxLuma - ground.minLuma > 30.0, errors,
			 "ground shows no lit/shadowed dynamic range (spread " + std::to_string(ground.maxLuma - ground.minLuma) + ")");
		need(ground.meanLuma < sky.meanLuma, errors, "ground brighter than sky at noon");
		return errors;
	};

	// --- cascade_transition -------------------------------------------------
	// Geometry crossing the first/second CSM split with a fixed camera:
	// shadow seams and cascade filtering changes.
	scenes.push_back({});
	SceneSpec &cascade = scenes.back();
	cascade.name = "cascade_transition";
	cascade.seed = 4217;
	cascade.dayTime = 0.27f; // lower sun: longer shadows across the split
	cascade.time = 7.0f;
	cascade.spot = [](SceneRun &run) {
		VisualHarness &h = run.harness;
		const glm::ivec2 col = findLandColumn(h.terrain(), 70, 100, 8);
		const float ground = float(h.terrain().getTerrainSample(col.x, col.y).postErosionHeight);
		h.camera().setPosition(glm::vec3(float(col.x), ground + 45.f, float(col.y)));
		h.camera().setYawPitch(0.f, -40.f); // steep view: near ground → horizon
		h.shader().fogStart = 60.f;
		h.shader().fogEnd = 135.f;
	};
	cascade.invariants = [](const RgbaImage &actual, const RgbaImage &) {
		std::vector<std::string> errors;
		const RegionStats ground = rowStats(actual, actual.height * 25 / 100, actual.height);
		need(ground.maxLuma - ground.minLuma > 25.0, errors,
			 "terrain shows no shadow dynamic range (spread " + std::to_string(ground.maxLuma - ground.minLuma) + ")");
		return errors;
	};

	// --- cave_emissive ------------------------------------------------------
	// Hand-carved dark room with a lava pool and magma ring: block-light
	// propagation, emissive blocks, bloom and dark-scene exposure.
	scenes.push_back({});
	SceneSpec &cave = scenes.back();
	cave.name = "cave_emissive";
	cave.seed = 9001;
	cave.dayTime = 0.25f; // irrelevant inside the enclosed room
	cave.time = 3.0f;
	cave.areaRadiusChunks = 3;
	cave.spot = [](SceneRun &run) {
		VisualHarness &h = run.harness;
		run.anchor = findCaveAnchor(h.terrain());
		h.camera().setPosition(run.anchor + glm::vec3(-3.2f, 1.5f, -3.2f));
		h.camera().setYawPitch(45.f, -12.f); // look across the lava pool
	};
	cave.fixture = [](SceneRun &run) {
		RenderWorldBridge &chunks = run.harness.chunks();
		carveCaveRoom(chunks, run.anchor);
		// Lava pool embedded in the center floor (top face exposed by the
		// y=34 cavity), magma ring on the first carved step around it.
		const int cx = int(run.anchor.x), cy = int(run.anchor.y), cz = int(run.anchor.z);
		for (int dz = -4; dz <= 4; ++dz)
			for (int dx = -4; dx <= 4; ++dx)
			{
				const int d2 = dx * dx + dz * dz;
				if (d2 <= 6)
					chunks.placeVoxel(glm::vec3(float(cx + dx), float(cy - 5), float(cz + dz)), LAVA);
				else if (d2 <= 16)
					chunks.placeVoxel(glm::vec3(float(cx + dx), float(cy - 4), float(cz + dz)), MAGMA);
			}
		run.worldEdited = true;
	};
	cave.invariants = [](const RgbaImage &actual, const RgbaImage &) {
		std::vector<std::string> errors;
		const RegionStats all = rowStats(actual, 0, actual.height);
		const RegionStats floorBand = rowStats(actual, actual.height * 55 / 100, actual.height * 92 / 100);
		need(all.meanLuma < 140.0, errors, "cave not dark (mean luma " + std::to_string(all.meanLuma) + ")");
		need(all.maxLuma > 180.0, errors, "no emissive peak from lava (max luma " + std::to_string(all.maxLuma) + ")");
		need(floorBand.meanLuma > all.meanLuma, errors, "lava band not brighter than cave average");
		return errors;
	};

	// --- water_shore --------------------------------------------------------
	// Shoreline crossing viewed from shallow water toward a low beach:
	// refraction, absorption, foam and the #120 water semantics.
	scenes.push_back({});
	SceneSpec &shore = scenes.back();
	shore.name = "water_shore";
	shore.seed = 4217;
	shore.dayTime = 0.35f;
	shore.time = 11.0f;
	shore.spot = [](SceneRun &run) {
		VisualHarness &h = run.harness;
		int lane = 0;
		const glm::ivec2 shore = findShoreCrossing(h.terrain(), lane);
		if (shore.x == 0)
			throw std::runtime_error("no usable shore crossing found on any lane for seed");
		// Stand in the water just off the low beach and look BACK at the
		// coast so a single frame spans deep water → shallow →
		// foam/shoreline → terrain, with the horizon beyond.
		h.camera().setPosition(glm::vec3(float(shore.x + 12), float(TerrainGenerator::SEA_LEVEL) + 10.f,
										float(lane)));
		h.camera().setYawPitch(180.f, -16.f); // face the shore (-X), over the beach
		h.shader().fogStart = 70.f;
		h.shader().fogEnd = 150.f;
	};
	shore.invariants = [](const RgbaImage &actual, const RgbaImage &) {
		std::vector<std::string> errors;
		const RegionStats sky = rowStats(actual, 0, actual.height * 10 / 100);
		need(sky.meanLuma > 80.0, errors, "sky band too dark for day scene");
        // The fixed camera spans blue water on the left and a pale sand
        // bank near the centre. Sample both separately because an average
        // over full rows mixes different materials across the shoreline.
        double waterBlue = 0.0, sandWarmth = 0.0;
        size_t samples = 0;
        for (uint32_t y = actual.height * 58 / 100; y < actual.height * 72 / 100; ++y)
            for (uint32_t x = 0; x < actual.width / 10; ++x)
            {
                const auto *water = actual.pixels.data() + (size_t(y) * actual.width + x) * 4;
                const auto *sand = water + (actual.width * 54 / 100) * 4;
                waterBlue += int(water[2]) - int(water[0]);
                sandWarmth += int(sand[0]) - int(sand[2]);
                ++samples;
            }
        need(waterBlue > 10.0 * samples, errors, "open water has a blue-shifted band");
        need(sandWarmth > 10.0 * samples, errors, "exposed sand bank has a warm band");
		return errors;
	};

	// --- sunset -------------------------------------------------------------
	// Low sun in frame, long shadows, warm fog and god rays.
	scenes.push_back({});
	SceneSpec &sunset = scenes.back();
	sunset.name = "sunset";
	sunset.seed = 4217;
	sunset.dayTime = 0.77f; // sunset atmosphere factors dominate the day fill
	sunset.time = 21.0f;
	sunset.spot = [](SceneRun &run) {
		VisualHarness &h = run.harness;
		const glm::ivec2 col = findLandColumn(h.terrain(), 70, 100, 8);
		const float ground = float(h.terrain().getTerrainSample(col.x, col.y).postErosionHeight);
		h.camera().setPosition(glm::vec3(float(col.x + 6), ground + 12.f, float(col.y)));
		h.camera().setYawPitch(180.f, 0.f); // face the sun on the horizon
		h.shader().fogStart = 45.f;
		h.shader().fogEnd = 120.f;
	};
	sunset.invariants = [](const RgbaImage &actual, const RgbaImage &) {
		std::vector<std::string> errors;
		const RegionStats all = rowStats(actual, 0, actual.height);
		need(all.meanR > all.meanB, errors, "sunset grade is not warm (R " + std::to_string(all.meanR) + " vs B " +
											   std::to_string(all.meanB) + ")");
		return errors;
	};

	// --- midnight -----------------------------------------------------------
	// Moon and stars over dark terrain: night readability and exposure floor.
	scenes.push_back({});
	SceneSpec &midnight = scenes.back();
	midnight.name = "midnight";
	midnight.seed = 4217;
	midnight.dayTime = 0.0f; // deepest night, moon toward -Z
	midnight.time = 33.0f;
	midnight.areaRadiusChunks = 5;
	midnight.spot = [](SceneRun &run) {
		VisualHarness &h = run.harness;
		const glm::ivec2 col = findLandColumn(h.terrain(), 70, 100, 8);
		const float ground = float(h.terrain().getTerrainSample(col.x, col.y).postErosionHeight);
		h.camera().setPosition(glm::vec3(float(col.x), ground + 14.f, float(col.y)));
		h.camera().setYawPitch(-90.f, 25.f); // moon azimuth, raised
		h.shader().fogStart = 30.f;
		h.shader().fogEnd = 90.f;
	};
	midnight.invariants = [](const RgbaImage &actual, const RgbaImage &) {
		std::vector<std::string> errors;
		const RegionStats all = rowStats(actual, 0, actual.height);
		need(all.meanLuma < 100.0, errors, "night scene too bright (mean luma " + std::to_string(all.meanLuma) + ")");
		need(all.meanLuma > 1.0, errors, "night scene crushed to black");
		need(all.maxLuma > 30.0, errors, "no moon/star highlights (max luma " + std::to_string(all.maxLuma) + ")");
		return errors;
	};

	// --- mob_lighting -------------------------------------------------------
	// The four passive mobs on lit terrain beside shadow: entity/terrain
	// lighting consistency. A mob-free base frame proves the mobs actually
	// contribute pixels.
	scenes.push_back({});
	SceneSpec &mob = scenes.back();
	mob.name = "mob_lighting";
	mob.seed = 4217;
	mob.dayTime = 0.33f;
	mob.time = 5.0f;
	mob.areaRadiusChunks = 4;
	mob.mobDeltaBase = true;
	mob.spot = [](SceneRun &run) {
		VisualHarness &h = run.harness;
		const glm::ivec2 col = findLandColumn(h.terrain(), 70, 100, 8);
		run.anchor = glm::vec3(float(col.x), 0.f, float(col.y));
		// Rough pre-build placement: the fixture re-seats camera and mobs on
		// the real voxel surface once the area exists.
		h.camera().setPosition(glm::vec3(float(col.x - 10), 90.f, float(col.y)));
		h.camera().setYawPitch(0.f, -14.f);
		h.shader().fogStart = 60.f;
		h.shader().fogEnd = 135.f;
	};
	mob.fixture = [](SceneRun &run) {
		VisualHarness &h = run.harness;
		RenderWorldBridge &chunks = h.chunks();
		const int z = int(run.anchor.z);
		glm::vec3 mobCenter(0.f);
		float topGround = 0.f;
		for (size_t k = 0; k < entities::kMobSpeciesCount; ++k)
		{
			const int mx = int(run.anchor.x) + 2 + int(k) * 3;
			const int ground = groundHeightAt(chunks, mx, z);
			topGround = std::max(topGround, float(ground));
			const glm::vec3 feet(float(mx) + 0.5f, float(ground) + 1.f, float(z) + 0.5f);
			run.mobs.push_back({entities::MobSpecies(k), feet, 25.f * float(k), 0.f, 0.f, 0.f, 0.f});
			mobCenter = feet;
		}
		const glm::vec3 eye(run.anchor.x + 7.f, topGround + 6.f, float(z) - 8.f);
		h.camera().setPosition(eye);
		h.camera().setYawPitch(yawToward(eye, mobCenter - glm::vec3(4.5f, 0.f, 0.f)), -33.f);
	};
	mob.invariants = [](const RgbaImage &actual, const RgbaImage &mobFree) {
		std::vector<std::string> errors;
		need(mobFree.valid(), errors, "mob-free base frame missing");
		if (!mobFree.valid())
			return errors;
		// The mobs are small in frame (~0.5% of pixels): assert on the count
		// of strongly-changed pixels, not the frame-wide mean.
		const ImageMetrics delta = visual::compareImages(actual, mobFree, 20);
		need(delta.comparable() && delta.hotPixels > 400, errors,
			 "mobs barely changed pixels (hot pixels " + std::to_string(delta.hotPixels) + ", want > 400)");

		// Ensure mob pixels are properly lit by local skylight / direct sun (issue #128)
		double mobLumaSum = 0.0;
		size_t mobPxCount = 0;
		for (size_t p = 0; p < actual.pixels.size(); p += 4)
		{
			const int dr = std::abs(int(actual.pixels[p]) - int(mobFree.pixels[p]));
			const int dg = std::abs(int(actual.pixels[p + 1]) - int(mobFree.pixels[p + 1]));
			const int db = std::abs(int(actual.pixels[p + 2]) - int(mobFree.pixels[p + 2]));
			if (dr > 20 || dg > 20 || db > 20)
			{
				mobLumaSum += 0.2126 * actual.pixels[p] + 0.7152 * actual.pixels[p + 1] + 0.0722 * actual.pixels[p + 2];
				++mobPxCount;
			}
		}
		const double avgMobLuma = mobPxCount > 0 ? (mobLumaSum / double(mobPxCount)) : 0.0;
		need(avgMobLuma > 25.0, errors,
			 "sunlit mob pixels too dark: " + std::to_string(avgMobLuma) + " <= 25.0");
		return errors;
	};

	// --- item_entities ------------------------------------------------------
	// Dropped item mini-cubes on lit terrain (issue #229, Epic #223 Phase F):
	// per-instance block-atlas layers, derived local light, presentation
	// spin. An entity-free base frame proves the items contribute pixels.
	scenes.push_back({});
	SceneSpec &itemScene = scenes.back();
	itemScene.name = "item_entities";
	itemScene.seed = 4217;
	itemScene.dayTime = 0.33f;
	itemScene.time = 5.0f;
	itemScene.areaRadiusChunks = 4;
	itemScene.mobDeltaBase = true; // entity-free base (no mobs AND no items)
	itemScene.spot = [](SceneRun &run) {
		VisualHarness &h = run.harness;
		const glm::ivec2 col = findLandColumn(h.terrain(), 70, 100, 8);
		const float ground = float(h.terrain().getTerrainSample(col.x, col.y).postErosionHeight);
		run.anchor = glm::vec3(float(col.x), ground, float(col.y));
		// Rough pre-build placement; the fixture flattens a pad and re-seats
		// camera + items on it (terrain-independent, the aa_silhouette pattern).
		h.camera().setPosition(glm::vec3(float(col.x - 4), ground + 3.f, float(col.y)));
		h.camera().setYawPitch(0.f, -10.f);
		h.shader().fogStart = 60.f;
		h.shader().fogEnd = 135.f;
	};
	itemScene.fixture = [](SceneRun &run) {
		VisualHarness &h = run.harness;
		RenderWorldBridge &chunks = h.chunks();
		const int sx = int(run.anchor.x), base = int(run.anchor.y), sz = int(run.anchor.z);
		// Flatten a grass pad: clear above the plane, fill hollows, cap grass.
		// The cap must clear the base cell first: placeVoxel into a non-AIR
		// cell is a no-op, so columns whose natural top == base would keep
		// their natural texture (patchy ground).
		for (int x = sx - 6; x <= sx + 12; ++x)
			for (int z = sz - 6; z <= sz + 6; ++z)
			{
				const int ground = groundHeightAt(chunks, x, z);
				for (int y = base + 1; y <= ground; ++y)
					chunks.placeVoxel(glm::vec3(float(x), float(y), float(z)), AIR);
				for (int y = ground + 1; y < base; ++y)
					chunks.placeVoxel(glm::vec3(float(x), float(y), float(z)), DIRT);
				chunks.placeVoxel(glm::vec3(float(x), float(base), float(z)), AIR);
				chunks.placeVoxel(glm::vec3(float(x), float(base), float(z)), GRASS_TOP);
			}
		run.worldEdited = true;
		// Eight block items in a 4x2 cluster on the pad, close to the camera
		// so the 0.25-block cubes read clearly.
		const TextureType blocks[8] = {STONE, COBBLESTONE, DIRT, OAK_LOG,
									   SAND,  BRICKS,      GRAVEL, OAK_PLANKS};
		for (int k = 0; k < 8; ++k)
		{
			ItemRenderState st;
			st.position = glm::vec3(float(sx + 2 + (k % 4)) + 0.5f, float(base) + 1.0f,
									float(sz - 1 + (k / 4) * 2) + 0.5f);
			st.atlasLayer = static_cast<uint32_t>(blocks[k]);
			st.rotation = 0.6f * float(k); // pinned presentation spin
			st.bob = 0.0f;
			st.localSkylight = -1.f; // harness resolves from the bridge
			run.items.push_back(st);
		}
		// Close camera on the cluster: near cubes ~40 px, far row recedes
		// (perspective + frustum culling exercised).
		h.camera().setPosition(glm::vec3(float(sx) + 0.75f, float(base) + 1.1f, float(sz) + 0.5f));
		h.camera().setYawPitch(0.f, -6.f);
	};
	itemScene.invariants = [](const RgbaImage &actual, const RgbaImage &entityFree) {
		std::vector<std::string> errors;
		need(entityFree.valid(), errors, "entity-free base frame missing");
		if (!entityFree.valid())
			return errors;
		const ImageMetrics delta = visual::compareImages(actual, entityFree, 20);
		need(delta.comparable() && delta.hotPixels > 150, errors,
			 "items barely changed pixels (hot pixels " + std::to_string(delta.hotPixels) + ", want > 150)");
		double itemLumaSum = 0.0;
		size_t itemPxCount = 0;
		for (size_t p = 0; p < actual.pixels.size(); p += 4)
		{
			const int dr = std::abs(int(actual.pixels[p]) - int(entityFree.pixels[p]));
			const int dg = std::abs(int(actual.pixels[p + 1]) - int(entityFree.pixels[p + 1]));
			const int db = std::abs(int(actual.pixels[p + 2]) - int(entityFree.pixels[p + 2]));
			if (dr > 20 || dg > 20 || db > 20)
			{
				itemLumaSum += 0.2126 * actual.pixels[p] + 0.7152 * actual.pixels[p + 1] + 0.0722 * actual.pixels[p + 2];
				++itemPxCount;
			}
		}
		const double avgItemLuma = itemPxCount > 0 ? (itemLumaSum / double(itemPxCount)) : 0.0;
		need(avgItemLuma > 20.0, errors,
			 "sunlit item pixels too dark: " + std::to_string(avgItemLuma) + " <= 20.0");
		return errors;
	};

	// --- item_population ----------------------------------------------------
	// 128 dropped items (stabilization Phase 6): mixed atlas layers over a
	// large grass pad, camera pulled back — the instanced draw at a
	// normal-heavy population. The entity-free base proves the contribution;
	// the hot-pixel floor is far above the 8-item item_entities scene.
	scenes.push_back({});
	SceneSpec &itemPop = scenes.back();
	itemPop.name = "item_population";
	itemPop.seed = 4217;
	itemPop.dayTime = 0.33f;
	itemPop.time = 5.0f;
	itemPop.areaRadiusChunks = 4;
	itemPop.mobDeltaBase = true;
	itemPop.spot = [](SceneRun &run) {
		VisualHarness &h = run.harness;
		const glm::ivec2 col = findLandColumn(h.terrain(), 70, 100, 8);
		const float ground = float(h.terrain().getTerrainSample(col.x, col.y).postErosionHeight);
		run.anchor = glm::vec3(float(col.x), ground, float(col.y));
		h.camera().setPosition(glm::vec3(float(col.x - 6), ground + 5.f, float(col.y + 2)));
		h.camera().setYawPitch(0.f, -15.f);
		h.shader().fogStart = 60.f;
		h.shader().fogEnd = 135.f;
	};
	itemPop.fixture = [](SceneRun &run) {
		VisualHarness &h = run.harness;
		RenderWorldBridge &chunks = h.chunks();
		const int sx = int(run.anchor.x), base = int(run.anchor.y), sz = int(run.anchor.z);
		for (int x = sx - 4; x <= sx + 28; ++x)
			for (int z = sz - 6; z <= sz + 10; ++z)
			{
				const int ground = groundHeightAt(chunks, x, z);
				for (int y = base + 1; y <= ground; ++y)
					chunks.placeVoxel(glm::vec3(float(x), float(y), float(z)), AIR);
				for (int y = ground + 1; y < base; ++y)
					chunks.placeVoxel(glm::vec3(float(x), float(y), float(z)), DIRT);
				chunks.placeVoxel(glm::vec3(float(x), float(base), float(z)), AIR);
				chunks.placeVoxel(glm::vec3(float(x), float(base), float(z)), GRASS_TOP);
			}
		run.worldEdited = true;
		const TextureType blocks[8] = {STONE, COBBLESTONE, DIRT, OAK_LOG,
									   SAND,  BRICKS,      GRAVEL, OAK_PLANKS};
		// 16 x 8 grid, 1.5-block spacing: 128 items receding across the pad.
		for (int k = 0; k < 128; ++k)
		{
			ItemRenderState st;
			st.position = glm::vec3(float(sx) + 1.5f * float(k % 16) + 0.5f, float(base) + 1.0f,
									float(sz) - 2.f + 1.5f * float(k / 16) + 0.5f);
			st.atlasLayer = static_cast<uint32_t>(blocks[k % 8]);
			st.rotation = 0.6f * float(k % 16);
			st.bob = 0.0f;
			st.localSkylight = -1.f;
			run.items.push_back(st);
		}
		h.camera().setPosition(glm::vec3(float(sx) - 5.f, float(base) + 5.f, float(sz) + 2.f));
		h.camera().setYawPitch(0.f, -15.f);
	};
	itemPop.invariants = [](const RgbaImage &actual, const RgbaImage &entityFree) {
		std::vector<std::string> errors;
		need(entityFree.valid(), errors, "entity-free base frame missing");
		if (!entityFree.valid())
			return errors;
		const ImageMetrics delta = visual::compareImages(actual, entityFree, 20);
		need(delta.comparable() && delta.hotPixels > 2000, errors,
			 "128 items barely changed pixels (hot pixels " + std::to_string(delta.hotPixels) +
				 ", want > 2000)");
		return errors;
	};

	// --- item_max_population ------------------------------------------------
	// 1024 dropped items (stabilization Phase 6) — the sim/renderer population
	// cap: a 32 x 32 grid over a large pad, elevated camera. The single
	// instanced draw must stay validation-clean at the cap; the hot-pixel
	// floor proves the whole population contributes.
	scenes.push_back({});
	SceneSpec &itemMax = scenes.back();
	itemMax.name = "item_max_population";
	itemMax.seed = 4217;
	itemMax.dayTime = 0.33f;
	itemMax.time = 5.0f;
	itemMax.areaRadiusChunks = 4;
	itemMax.mobDeltaBase = true;
	itemMax.spot = [](SceneRun &run) {
		VisualHarness &h = run.harness;
		const glm::ivec2 col = findLandColumn(h.terrain(), 70, 100, 8);
		const float ground = float(h.terrain().getTerrainSample(col.x, col.y).postErosionHeight);
		run.anchor = glm::vec3(float(col.x), ground, float(col.y));
		h.camera().setPosition(glm::vec3(float(col.x - 6), ground + 12.f, float(col.y + 0.5f)));
		h.camera().setYawPitch(0.f, -25.f);
		h.shader().fogStart = 80.f;
		h.shader().fogEnd = 200.f;
	};
	itemMax.fixture = [](SceneRun &run) {
		VisualHarness &h = run.harness;
		RenderWorldBridge &chunks = h.chunks();
		const int sx = int(run.anchor.x), base = int(run.anchor.y), sz = int(run.anchor.z);
		for (int x = sx - 2; x <= sx + 34; ++x)
			for (int z = sz - 16; z <= sz + 18; ++z)
			{
				const int ground = groundHeightAt(chunks, x, z);
				for (int y = base + 1; y <= ground; ++y)
					chunks.placeVoxel(glm::vec3(float(x), float(y), float(z)), AIR);
				for (int y = ground + 1; y < base; ++y)
					chunks.placeVoxel(glm::vec3(float(x), float(y), float(z)), DIRT);
				chunks.placeVoxel(glm::vec3(float(x), float(base), float(z)), AIR);
				chunks.placeVoxel(glm::vec3(float(x), float(base), float(z)), GRASS_TOP);
			}
		run.worldEdited = true;
		const TextureType blocks[8] = {STONE, COBBLESTONE, DIRT, OAK_LOG,
									   SAND,  BRICKS,      GRAVEL, OAK_PLANKS};
		for (int k = 0; k < 1024; ++k)
		{
			ItemRenderState st;
			st.position = glm::vec3(float(sx) + float(k % 32) + 0.5f, float(base) + 1.0f,
									float(sz) - 15.f + float(k / 32) + 0.5f);
			st.atlasLayer = static_cast<uint32_t>(blocks[k % 8]);
			st.rotation = 0.6f * float(k % 32);
			st.bob = 0.0f;
			st.localSkylight = -1.f;
			run.items.push_back(st);
		}
		h.camera().setPosition(glm::vec3(float(sx) - 6.f, float(base) + 12.f, float(sz) + 0.5f));
		h.camera().setYawPitch(0.f, -25.f);
	};
	itemMax.invariants = [](const RgbaImage &actual, const RgbaImage &entityFree) {
		std::vector<std::string> errors;
		need(entityFree.valid(), errors, "entity-free base frame missing");
		if (!entityFree.valid())
			return errors;
		const ImageMetrics delta = visual::compareImages(actual, entityFree, 20);
		// Overview distance: far rows are a few pixels per 0.25-block cube.
		// The floor is 20x the 8-item scene's (>150) — the whole population
		// must contribute, calibrated on the canonical GPU (measured ~4k).
		need(delta.comparable() && delta.hotPixels > 3000, errors,
			 "1024 items barely changed pixels (hot pixels " + std::to_string(delta.hotPixels) +
				 ", want > 3000)");
		return errors;
	};

	// --- underwater ---------------------------------------------------------
	// Submerged camera looking up toward the shore: absorption, surface
	// from below and the underwater post tint.
	scenes.push_back({});
	SceneSpec &underwater = scenes.back();
	underwater.name = "underwater";
	underwater.seed = 4217;
	underwater.dayTime = 0.35f;
	underwater.time = 11.0f;
	underwater.areaRadiusChunks = 4;
	underwater.underwater = true;
	underwater.spot = [](SceneRun &run) {
		VisualHarness &h = run.harness;
		int depth = 0;
		const glm::ivec2 col = findSeabedShelf(h.terrain(), 40, depth);
		if (col.x == 0)
			throw std::runtime_error("no vegetated seabed shelf found on lane 40 for seed");
		run.anchor = glm::vec3(float(col.x), float(TerrainGenerator::SEA_LEVEL) - 4.f, float(col.y));
		h.camera().setPosition(run.anchor);
		h.camera().setYawPitch(180.f, 6.f); // along the shelf, surface filling the top
		h.shader().fogStart = 20.f;
		h.shader().fogEnd = 70.f;
		if (const char *ssaoDbg = std::getenv("FT_VOX_SSAO_DEBUG"))
			h.post().ssaoDebugView = int(atoi(ssaoDbg));
	};
	underwater.fixture = [](SceneRun &run) {
		WorldCollisionView world(run.harness.world());
		const glm::ivec3 eye(int(run.anchor.x), int(run.anchor.y), int(run.anchor.z));
		if (world.sample(eye).solid || world.sample(eye + glm::ivec3(0, 1, 0)).solid)
			throw std::runtime_error("underwater anchor is no longer submerged air");
		int plants = 0;
		for (int dz = -14; dz <= 14; ++dz)
			for (int dx = -14; dx <= 14; ++dx)
				for (int dy = -10; dy <= 2; ++dy)
				{
					TextureType type = STONE;
					const auto c = world.sampleWithType(eye + glm::ivec3(dx, dy, dz), &type);
					if (!c.solid && (type == KELP || type == KELP_TOP || type == SEAGRASS))
						++plants;
				}
		if (plants == 0)
			throw std::runtime_error(
				"underwater lost its vegetated seabed: the scene must stay a flooded forest");
	};
	underwater.invariants = [](const RgbaImage &actual, const RgbaImage &) {
		std::vector<std::string> errors;
		const RegionStats all = rowStats(actual, 0, actual.height);
		need(all.meanB > all.meanR, errors, "underwater frame not blue-shifted");
		need(all.meanLuma > 2.0 && all.meanLuma < 200.0, errors,
			 "underwater exposure out of range (mean luma " + std::to_string(all.meanLuma) + ")");
		return errors;
	};

	// --- auto_exposure_noon --------------------------------------------------
	// The exact noon_terrain viewpoint/atmosphere through the AUTO exposure
	// path (issue #140): same pinned meter, adaptation seeded from the manual
	// exposure. Existing golden references stay pinned to fixed exposure; auto
	// mode gets dedicated scenes. See the double-render block in main for the
	// off->on seeding that keeps the bit-identical check meaningful here.
	scenes.push_back({});
	SceneSpec &autoNoon = scenes.back();
	autoNoon.name = "auto_exposure_noon";
	autoNoon.seed = 4217;
	autoNoon.dayTime = 0.30f;
	autoNoon.time = 11.0f;
	autoNoon.autoExposure = true;
	autoNoon.spot = spotNoonTerrain;

	// --- auto_exposure_cave --------------------------------------------------
	// The cave_emissive room positioning with the lava kept out: a sealed,
	// unlit interior whose meter reads near the clipping floor, so the
	// adapted exposure climbs toward the max-EV clamp (+1 EV with defaults).
	scenes.push_back({});
	SceneSpec &autoCave = scenes.back();
	autoCave.name = "auto_exposure_cave";
	autoCave.seed = 9001;
	autoCave.dayTime = 0.25f; // irrelevant inside the enclosed room
	autoCave.time = 3.0f;
	autoCave.areaRadiusChunks = 3;
	autoCave.autoExposure = true;
	autoCave.spot = [](SceneRun &run) {
		VisualHarness &h = run.harness;
		run.anchor = findCaveAnchor(h.terrain());
		h.camera().setPosition(run.anchor + glm::vec3(-3.2f, 1.5f, -3.2f));
		h.camera().setYawPitch(45.f, -12.f); // look across the (dark) room
	};
	autoCave.fixture = [](SceneRun &run) {
		carveCaveRoom(run.harness.chunks(), run.anchor);
		run.worldEdited = true;
	};

	// --- underwater_deep ----------------------------------------------------
	// Noon sun over a deep water column, camera looking horizontally across
	// open water: per-pixel distance extinction (the nearby seafloor stays
	// clear, the same floor further out washes toward the scatter color)
	// and world-anchored caustics on the directly-lit floor.
	scenes.push_back({});
	SceneSpec &underwaterDeep = scenes.back();
	underwaterDeep.name = "underwater_deep";
	underwaterDeep.seed = 4217;
	underwaterDeep.dayTime = 0.5f; // noon in this engine's day cycle: direct sun for caustics
	underwaterDeep.time = 11.0f;
	underwaterDeep.areaRadiusChunks = 4;
	underwaterDeep.underwater = true;
	underwaterDeep.spot = [](SceneRun &run) {
		VisualHarness &h = run.harness;
		const glm::ivec2 col = findDeepWaterColumn(h.terrain(), 40);
		h.camera().setPosition(glm::vec3(float(col.x), float(TerrainGenerator::SEA_LEVEL) - 8.f, float(col.y)));
		// Nearly horizontal, slightly down: the seafloor fills the lower
		// half of the frame (nearby at the bottom, tens of meters away just
		// below the mid line) and open water the upper half.
		h.camera().setYawPitch(180.f, -6.f);
		h.shader().fogStart = 20.f;
		h.shader().fogEnd = 70.f;
	};
	underwaterDeep.invariants = [](const RgbaImage &actual, const RgbaImage &) {
		std::vector<std::string> errors;
		const RegionStats all = rowStats(actual, 0, actual.height);
		need(all.meanB > all.meanR, errors, "underwater frame not blue-shifted");
		need(all.meanLuma > 2.0 && all.meanLuma < 200.0, errors,
			 "underwater exposure out of range (mean luma " + std::to_string(all.meanLuma) + ")");
		// NOTE: the former directional falloff invariant (far band more
		// blue-shifted than near band) is covered by water_shallow_top's
		// shelf ladder and the water_surface_terms optical-path check, both
		// of which measure the transport on geometrically clean bands. On
		// THIS seeded terrain the deep band is dominated by the pillar field
		// (structures towering toward the camera), so row bands cannot be
		// mapped to distance bands reliably. The medium-presence checks stay.
		const RegionStats medium = rowStats(actual, actual.height * 70 / 100, actual.height * 97 / 100);
		need(medium.meanB > medium.meanR, errors,
			 "underwater medium not visible (blue-red gap " + std::to_string(medium.meanB - medium.meanR) + ")");
		return errors;
	};

	// --- aa_silhouette -------------------------------------------------------
	// AA-sensitive geometry (issue #143): the shared 32-step diagonal stone
	// staircase with attached leaf clusters against the noon sky. Locks the
	// dedicated FXAA 3.11 output on long diagonal voxel edges, foliage
	// borders and hard sky contrast; the pass is on by default, so no
	// settings override is needed. References are generated explicitly with
	// `ft_vox_visual_tests --update-references --scene aa_silhouette`.
	scenes.push_back({});
	SceneSpec &aaSilhouette = scenes.back();
	aaSilhouette.name = "aa_silhouette";
	aaSilhouette.seed = 4217;
	aaSilhouette.dayTime = 0.5f; // noon: maximum sky/ground contrast behind the edge
	aaSilhouette.time = 13.0f;
	aaSilhouette.spot = spotAaSilhouette;
	aaSilhouette.fixture = fixtureAaSilhouette;

	// --- aa_silhouette_off ---------------------------------------------------
	// Exactly the aa_silhouette inputs (same seed/dayTime/camera/fixture) with
	// the spatial-AA pass disabled through SceneSpec::fxaa (issue #143): the
	// A/B pair locks the composite-straight-to-swapchain bypass path and makes
	// the AA on/off delta reviewable from an identical camera.
	scenes.push_back({});
	SceneSpec &aaSilhouetteOff = scenes.back();
	aaSilhouetteOff.name = "aa_silhouette_off";
	aaSilhouetteOff.seed = 4217;
	aaSilhouetteOff.dayTime = 0.5f;
	aaSilhouetteOff.time = 13.0f;
	aaSilhouetteOff.fxaa = false;
	aaSilhouetteOff.spot = spotAaSilhouette;
	aaSilhouetteOff.fixture = fixtureAaSilhouette;

	// --- aa_closeup ----------------------------------------------------------
	// Close-range pixel-art check (issue #143): the nearest-magnified stone
	// wall + leaf parapet must stay crisp with the AA pass on (default), i.e.
	// FXAA's edge work must not bleed into interior texel borders.
	scenes.push_back({});
	SceneSpec &aaCloseup = scenes.back();
	aaCloseup.name = "aa_closeup";
	aaCloseup.seed = 4217;
	aaCloseup.dayTime = 0.5f;
	aaCloseup.time = 13.0f;
	aaCloseup.spot = spotAaCloseup;
	aaCloseup.fixture = fixtureAaCloseup;

	// --- aa_closeup_off ------------------------------------------------------
	// The identical close-up with the AA pass bypassed (issue #143 A/B pair).
	scenes.push_back({});
	SceneSpec &aaCloseupOff = scenes.back();
	aaCloseupOff.name = "aa_closeup_off";
	aaCloseupOff.seed = 4217;
	aaCloseupOff.dayTime = 0.5f;
	aaCloseupOff.time = 13.0f;
	aaCloseupOff.fxaa = false;
	aaCloseupOff.spot = spotAaCloseup;
	aaCloseupOff.fixture = fixtureAaCloseup;

	// --- water surface family (water surface rework) ---------------------------
	// All six share the deterministic audit lake (buildAuditLake) so camera
	// placement is coordinate-exact, and each pins one acceptance criterion.

	// water_shallow_top: vertical view over the 104/102/98 shelf ladder: the
	// floor must stay readable at the shallow end and wash toward the scatter
	// teal with depth (monotone absorption along one axis).
	scenes.push_back({});
	SceneSpec &shallowTop = scenes.back();
	shallowTop.name = "water_shallow_top";
	shallowTop.seed = 4217;
	shallowTop.dayTime = 0.35f;
	shallowTop.time = 11.0f;
	shallowTop.areaRadiusChunks = 4;
	shallowTop.spot = [](SceneRun &run) {
		// Camera BEFORE the area build: buildArea centers on the camera, and
		// the audit-lake coordinates are absolute — a camera left over from a
		// previous scene would bootstrap the wrong footprint (fixed camera in
		// spot(), world fixture in fixture(), per the SceneSpec contract).
		VisualHarness &h = run.harness;
		h.camera().setPosition({-9.f, 109.f, 0.f}); // over the 102 shelf
		h.camera().setYawPitch(180.f, -85.f);		 // straight down, frame top = shallow (-X)
		h.shader().fogStart = 300.f;
		h.shader().fogEnd = 900.f;
	};
	shallowTop.fixture = [](SceneRun &run) {
		buildAuditLake(run.harness);
		run.harness.remeshEditedChunks();
	};
	shallowTop.invariants = [](const RgbaImage &actual, const RgbaImage &) {
		std::vector<std::string> errors;
		// Frame top rows = the 104/102 shallow shelves, bottom rows = the 98
		// deep floor. Deeper bands must be more blue-shifted and darker
		// (Beer-Lambert along the view axis), and the shallow floor keeps a
		// readable warm component (near-sand chroma).
		bool waterFound = false;
		double shallowGap = 255.0, deepGap = -255.0;
		for (int pct = 30; pct <= 80; pct += 5)
		{
			const RegionStats band =
				rowStats(actual, actual.height * pct / 100, actual.height * (pct + 5) / 100);
			const double gap = band.meanB - band.meanR;
			if (band.meanB > band.meanR)
			{
				waterFound = true;
				shallowGap = std::min(shallowGap, gap);
				deepGap = std::max(deepGap, gap);
			}
		}
		need(waterFound, errors, "no water band (blue-shifted) in the vertical view");
		need(deepGap > shallowGap + 2.0, errors,
			 "absorption not monotone with depth (shallow gap " + std::to_string(shallowGap) + " vs deep " +
				 std::to_string(deepGap) + ")");
		return errors;
	};

	// water_shallow_grazing: a natural shoreline from water level at a
	// grazing angle: contact foam band, readable floor at the rives and a
	// continuous surface without grid seams.
	scenes.push_back({});
	SceneSpec &shallowGrazing = scenes.back();
	shallowGrazing.name = "water_shallow_grazing";
	shallowGrazing.seed = 4217;
	shallowGrazing.dayTime = 0.35f;
	shallowGrazing.time = 11.0f;
	shallowGrazing.areaRadiusChunks = 5;
	shallowGrazing.spot = [](SceneRun &run) {
		VisualHarness &h = run.harness;
		int lane = 0;
		const glm::ivec2 shore = findShoreCrossing(h.terrain(), lane);
		if (shore.x == 0)
			throw std::runtime_error("no usable shore crossing for water_shallow_grazing");
		// Eye height 0.4 m above the surface plane (water tops at SEA_LEVEL),
		// looking ALONG the coast: beach strip on one side, open water on the
		// other, foam line running through the frame.
		h.camera().setPosition(glm::vec3(float(shore.x + 21), float(TerrainGenerator::SEA_LEVEL) + 1.4f,
										float(lane)));
		h.camera().setYawPitch(90.f, -4.f);
		h.shader().fogStart = 300.f;
		h.shader().fogEnd = 900.f;
	};
	shallowGrazing.invariants = [](const RgbaImage &actual, const RgbaImage &) {
		std::vector<std::string> errors;
		const RegionStats sky = rowStats(actual, 0, actual.height * 8 / 100);
		need(sky.meanLuma > 80.0, errors, "sky band too dark for day scene");
		bool waterFound = false;
		double waterLuma = 255.0, landLuma = 0.0;
		for (int pct = 35; pct <= 90; pct += 5)
		{
			const RegionStats band =
				rowStats(actual, actual.height * pct / 100, actual.height * (pct + 5) / 100);
			landLuma = std::max(landLuma, band.meanLuma);
			if (band.meanB > band.meanR)
			{
				waterFound = true;
				waterLuma = std::min(waterLuma, band.meanLuma);
			}
		}
		need(waterFound, errors, "no water band in the grazing view");
		need(landLuma > waterLuma + 5.0, errors, "no shore geometry brighter than the water");
		return errors;
	};

	// water_deep_horizon: open water to the horizon from just above the
	// surface: the far field must stay water (not overwritten sky) and the
	// surface must not fragment into grid seams near the horizon.
	scenes.push_back({});
	SceneSpec &deepHorizon = scenes.back();
	deepHorizon.name = "water_deep_horizon";
	deepHorizon.seed = 4217;
	deepHorizon.dayTime = 0.5f;
	deepHorizon.time = 11.0f;
	deepHorizon.areaRadiusChunks = 5;
	deepHorizon.spot = [](SceneRun &run) {
		VisualHarness &h = run.harness;
		const glm::ivec2 col = findDeepWaterColumn(h.terrain(), 40);
		h.camera().setPosition(glm::vec3(float(col.x), float(TerrainGenerator::SEA_LEVEL) + 6.f, float(col.y)));
		h.camera().setYawPitch(180.f, -2.f); // flat gaze across open water
		h.shader().fogStart = 300.f;
		h.shader().fogEnd = 900.f;
	};
	deepHorizon.invariants = [](const RgbaImage &actual, const RgbaImage &) {
		std::vector<std::string> errors;
		const RegionStats sky = rowStats(actual, 0, actual.height * 10 / 100);
		need(sky.meanLuma > 80.0, errors, "sky band too dark for noon scene");
		// With pitch -2 the horizon sits near 52% of the frame; everything
		// below 55% must be water surface all the way to the far plane.
		const RegionStats farWater = rowStats(actual, actual.height * 55 / 100, actual.height * 70 / 100);
		need(farWater.meanB > farWater.meanR + 8.0, errors,
			 "horizon band is not water (blue-red gap " + std::to_string(farWater.meanB - farWater.meanR) + ")");
		// NOTE: no darkness criterion here — at grazing incidence Fresnel
		// drives the far water reflectance toward 1, so the far field is
		// legitimately almost as bright as the sky it mirrors. The blue-gap
		// check above proves the pixels are water, not overwritten sky.
		// Continuity: adjacent-row means inside the water field must stay
		// smooth — greedy-rectangle seams or horizon fragmentation would spike.
		double previous = -1.0;
		double maxJump = 0.0;
		for (int pct = 56; pct <= 90; ++pct)
		{
			const RegionStats row = rowStats(actual, actual.height * pct / 100, actual.height * (pct + 1) / 100);
			if (previous >= 0.0)
				maxJump = std::max(maxJump, std::abs(row.meanLuma - previous));
			previous = row.meanLuma;
		}
		need(maxJump < 24.0, errors, "water field not continuous toward the horizon (max row jump " +
										 std::to_string(maxJump) + ")");
		return errors;
	};

	// water_reflect_edge: the audit-lake cliff + oak reflected at a grazing
	// angle so the mirrored geometry runs off the LEFT frame edge — pins SSR
	// edge confidence fades (no black bands, no hard switch to the fallback).
	scenes.push_back({});
	SceneSpec &reflectEdge = scenes.back();
	reflectEdge.name = "water_reflect_edge";
	reflectEdge.seed = 4217;
	reflectEdge.dayTime = 0.35f;
	reflectEdge.time = 11.0f;
	reflectEdge.areaRadiusChunks = 4;
	reflectEdge.spot = [](SceneRun &run) {
		// Camera before the area build (see water_shallow_top).
		VisualHarness &h = run.harness;
		h.camera().setPosition({2.f, 106.6f, 6.f});
		h.camera().setYawPitch(196.f, -7.f); // cliff + oak ahead, wall running to the frame edge
		h.shader().fogStart = 300.f;
		h.shader().fogEnd = 900.f;
	};
	reflectEdge.fixture = [](SceneRun &run) {
		buildAuditLake(run.harness);
		run.harness.remeshEditedChunks();
	};

	// water_sky_gap: a wall floats over a pool, with open sky between it and the
	// far shore. Its reflection must survive that gap (issue #571).
	scenes.push_back({});
	SceneSpec &skyGap = scenes.back();
	skyGap.name = "water_sky_gap";
	skyGap.seed = 1337;
	skyGap.dayTime = 0.4f;
	skyGap.time = 11.0f;
	skyGap.areaRadiusChunks = 4;
	skyGap.spot = [](SceneRun &run) {
		run.harness.camera().setPosition({8.5f, 182.4f, 30.5f});
		run.harness.camera().setYawPitch(-90.f, -2.f);
		run.harness.post().qualityPreset = GraphicsQualityPreset::High; // Medium does not march
		run.harness.shader().waterWaveStrength = 0.f; // calm water, whole reflection
		run.harness.shader().fogStart = 300.f;
		run.harness.shader().fogEnd = 900.f;
	};
	skyGap.fixture = [](SceneRun &run) {
		run.worldEdited = true;
		auto &chunks = run.harness.chunks();
		for (int z = -16; z <= 34; ++z)
			for (int x = -20; x <= 37; ++x)
			{
				const bool shore = x == -20 || x == 37 || z == -16 || z == 34;
				chunks.placeVoxel(glm::vec3(x, 178, z), STONE);
				chunks.placeVoxel(glm::vec3(x, 179, z), shore ? STONE : WATER);
				chunks.placeVoxel(glm::vec3(x, 180, z), shore ? STONE : WATER);
				if (x >= 0 && x <= 16 && z == 10)
					for (int y = 184; y <= 190; ++y)
						chunks.placeVoxel(glm::vec3(x, y, z), RED_SANDSTONE);
			}
	};

	skyGap.invariants = [](const RgbaImage &actual, const RgbaImage &) {
		std::vector<std::string> errors;
		// The orange wall removes green from the water below it only.
		const auto green = [&](int from, int to) {
			double sum = 0.0;
			int count = 0;
			for (int y = actual.height * 62 / 100; y < actual.height * 70 / 100; ++y)
				for (int x = actual.width * from / 100; x < actual.width * to / 100; ++x, ++count)
					sum += actual.pixels[(size_t(y) * actual.width + x) * 4 + 1];
			return sum / std::max(count, 1);
		};
		const double wall = green(40, 60), open = green(5, 20);
		need(wall < open - 15.0, errors, "the wall behind the sky gap is not reflected (green " +
											 std::to_string(wall) + " vs " + std::to_string(open) + ")");
		return errors;
	};

	// water_cave_pool: sealed cave room, water puddle on the floor, glowstone
	// strip in the ceiling: the surface must reflect the DARK cave (no fake
	// bright sky) while the floor stays readable from the local light.
	scenes.push_back({});
	SceneSpec &cavePool = scenes.back();
	cavePool.name = "water_cave_pool";
	cavePool.seed = 9001;
	cavePool.dayTime = 0.25f;
	cavePool.time = 3.0f;
	cavePool.areaRadiusChunks = 3;
	cavePool.spot = [](SceneRun &run) {
		run.anchor = findCaveAnchor(run.harness.terrain());
		run.harness.camera().setPosition(run.anchor + glm::vec3(3.4f, 2.2f, 3.4f));
		run.harness.camera().setYawPitch(225.f, -14.f); // across the pool toward the far wall
	};
	cavePool.fixture = [](SceneRun &run) {
		VisualHarness &h = run.harness;
		RenderWorldBridge &chunks = h.chunks();
		carveCaveRoom(chunks, run.anchor);
		const int cx = int(run.anchor.x), cy = int(run.anchor.y), cz = int(run.anchor.z);
		for (int dz = -6; dz <= 6; ++dz)
			for (int dx = -6; dx <= 6; ++dx)
				for (int dy = -5; dy <= 4; ++dy)
				{
					const glm::vec3 p(float(cx + dx), float(cy + dy), float(cz + dz));
					const float room = float(dx * dx + dz * dz) + float(dy * dy) * 1.44f;
					if (room > 30.f)
						continue;
					if (dy <= -3 && dx + dz <= 0)
						chunks.placeVoxel(p, WATER); // puddle filling the low half
					else if (dy == 4 && dx * dx + dz * dz <= 2)
						chunks.placeVoxel(p, MAGMA); // emissive ceiling strip
				}
		run.worldEdited = true;
	};
	cavePool.invariants = [](const RgbaImage &actual, const RgbaImage &) {
		std::vector<std::string> errors;
		const RegionStats all = rowStats(actual, 0, actual.height);
		need(all.meanLuma < 140.0, errors, "cave pool scene not dark (mean luma " +
											  std::to_string(all.meanLuma) + ")");
		// No fake sky: no bright saturated-blue band. The water surface in a
		// sealed cave must mirror the dim cave, never the analytic day sky.
		for (int pct = 20; pct <= 90; pct += 10)
		{
			const RegionStats band =
				rowStats(actual, actual.height * pct / 100, actual.height * (pct + 10) / 100);
			need(!(band.meanB > 120.0 && band.meanB - band.meanR > 55.0),
				 errors, "bright blue band in the cave pool (fake sky reflection)");
		}
		return errors;
	};

	// water_cave_lava: the same room with the puddle split into water (near)
	// and lava (far): the emissive lava must show up in the water reflection
	// (warm tint) while the rest of the cave stays dark.
	scenes.push_back({});
	SceneSpec &caveLava = scenes.back();
	caveLava.name = "water_cave_lava";
	caveLava.seed = 9001;
	caveLava.dayTime = 0.25f;
	caveLava.time = 3.0f;
	caveLava.areaRadiusChunks = 3;
	caveLava.spot = [](SceneRun &run) {
		run.anchor = findCaveAnchor(run.harness.terrain());
		run.harness.camera().setPosition(run.anchor + glm::vec3(-4.2f, 2.0f, -4.2f));
		run.harness.camera().setYawPitch(45.f, -10.f); // water in the foreground, lava beyond
	};
	caveLava.fixture = [](SceneRun &run) {
		VisualHarness &h = run.harness;
		RenderWorldBridge &chunks = h.chunks();
		carveCaveRoom(chunks, run.anchor);
		const int cx = int(run.anchor.x), cy = int(run.anchor.y), cz = int(run.anchor.z);
		for (int dz = -6; dz <= 6; ++dz)
			for (int dx = -6; dx <= 6; ++dx)
				for (int dy = -5; dy <= 4; ++dy)
				{
					const glm::vec3 p(float(cx + dx), float(cy + dy), float(cz + dz));
					const float room = float(dx * dx + dz * dz) + float(dy * dy) * 1.44f;
					if (room > 30.f)
						continue;
					if (dy <= -3)
					{
						if (dx + dz <= -2)
							chunks.placeVoxel(p, WATER); // near half: water
						else if (dx + dz >= 3)
							chunks.placeVoxel(p, LAVA); // far half: lava pool
					}
					else if (dy == 4 && dx * dx + dz * dz <= 2)
						chunks.placeVoxel(p, MAGMA);
				}
		run.worldEdited = true;
	};
	caveLava.invariants = [](const RgbaImage &actual, const RgbaImage &) {
		std::vector<std::string> errors;
		const RegionStats all = rowStats(actual, 0, actual.height);
		need(all.meanLuma < 150.0, errors, "cave lava scene not dark (mean luma " +
											  std::to_string(all.meanLuma) + ")");
		need(all.maxLuma > 180.0, errors, "no emissive lava peak");
		// The lower band holds the pools: with lava opposite the water the
		// shared local-lighting must keep them readable, not crushed.
		const RegionStats pools = rowStats(actual, actual.height * 55 / 100, actual.height * 90 / 100);
		need(pools.meanLuma > all.meanLuma * 0.9, errors, "pool band darker than the cave average");
		return errors;
	};

	// Look straight down a flooded shaft. The centre sees lava through 20 m
	// of water, a long enough path to turn orange emission green with RGB
	// extinction alone. Sample the centre to exclude the dark stone walls.
	scenes.push_back({});
	SceneSpec &shaft = scenes.back();
	shaft.name = "cave_submerged_lava";
	shaft.seed = 9001;
	shaft.dayTime = 0.25f;
	shaft.time = 3.f;
	shaft.areaRadiusChunks = 2;
	shaft.spot = [](SceneRun &run) {
		run.anchor = findCaveAnchor(run.harness.terrain());
		run.harness.camera().setPosition(run.anchor + glm::vec3(0.5f, 2.f, 0.5f));
		run.harness.camera().setYawPitch(0.f, -89.f);
	};
	shaft.fixture = [](SceneRun &run) {
		auto &chunks = run.harness.chunks();
		for (int z = -4; z <= 4; ++z)
			for (int x = -4; x <= 4; ++x)
				for (int y = -20; y <= 4; ++y) {
					const bool wall = std::abs(x) == 4 || std::abs(z) == 4 || y == 4;
					const auto type = wall ? STONE : y == -20 ? LAVA : y <= 0 ? WATER : AIR;
					const glm::vec3 pos = run.anchor + glm::vec3(x, y, z);
					chunks.deleteVoxel(pos);
					if (type != AIR) chunks.placeVoxel(pos, type);
				}
		run.worldEdited = true;
	};
	shaft.invariants = [](const RgbaImage &image, const RgbaImage &) {
		int warm = 0;
		for (int y = -8; y < 8; ++y)
			for (int x = -8; x < 8; ++x) {
				const auto *rgb = &image.pixels[4 * ((image.height / 2 + y) * image.width + image.width / 2 + x)];
				if (rgb[0] > 45 && rgb[0] > rgb[1] + 8 && rgb[1] > rgb[2]) ++warm;
			}
		std::vector<std::string> errors;
		need(warm >= 192, errors, "submerged lava must retain a visible orange core");
		return errors;
	};

	// Natural flooded cavern from the reported world, independent of save files.
	scenes.push_back({});
	SceneSpec &lake = scenes.back();
	lake.name = "deep_cave_lake";
	lake.seed = 863251;
	lake.dayTime = 0.3f;
	lake.time = 11.f;
	lake.areaRadiusChunks = 5;
	lake.spot = [](SceneRun &run) {
		run.harness.camera().setPosition(glm::vec3(-1633.5f, 36.1f, -1080.5f));
		run.harness.camera().setYawPitch(315.f, -16.f);
		run.harness.post().exposure = 4.f;
		run.harness.post().qualityPreset = GraphicsQualityPreset::High;
	};

	// Natural underground basin with walkable banks, framed from the western
	// bank of the hidden cavern system. Fixed exposure reveals the shoreline
	// without editing terrain or placing artificial lights. The v2 anchor
	// (504.5, 36.5, 14.5) is open to the sky since generator 11, so the scene
	// anchors on a sealed pocket instead, and it refuses to run if that roof
	// opens: a cave scene that can see the sky is not a cave scene.
	scenes.push_back({});
	auto &basin = scenes.back();
	basin.name = "cave_basin";
	basin.seed = 863251;
	basin.dayTime = 0.5f;
	basin.time = 11.f;
	basin.areaRadiusChunks = 5;
	constexpr int basinX = -1654, basinY = 22, basinZ = -1082;
	basin.spot = [](SceneRun &run) {
		run.harness.camera().setPosition({float(basinX) + 0.5f, float(basinY) + 0.2f,
										  float(basinZ) + 0.5f});
		run.harness.camera().setYawPitch(180.f, -10.f);
		run.harness.post().exposure = 6.f;
	};
	basin.fixture = [](SceneRun &run) {
		WorldCollisionView world(run.harness.world());
		auto cell = [&](int x, int y, int z) { return world.sample(glm::ivec3(x, y, z)); };
		// The anchor must stay swimmable air above a floor, the cavern must keep a
		// roof over the camera and the pocket must keep its water. A cave scene
		// that can see the sky, or that lost its basin, no longer tests anything.
		if (cell(basinX, basinY, basinZ).solid || cell(basinX, basinY + 1, basinZ).solid)
			throw std::runtime_error("cave_basin anchor is no longer air");
		if (!cell(basinX, basinY - 1, basinZ).solid)
			throw std::runtime_error("cave_basin lost its floor");
		bool roof = true;
		for (int dy = 2; dy <= 9 && roof; ++dy)
			roof = cell(basinX, basinY + dy, basinZ).solid;
		if (!roof)
			throw std::runtime_error("cave_basin lost its roof: the scene must stay enclosed");
		int water = 0;
		for (int dz = -7; dz <= 7; ++dz)
			for (int dx = -7; dx <= 7; ++dx)
				for (int dy = -2; dy <= 3; ++dy)
					if (cell(basinX + dx, basinY + dy, basinZ + dz).medium
							== physics::Medium::Water)
						++water;
		if (water == 0)
			throw std::runtime_error("cave_basin no longer frames its flooded basin");
	};

	// Automatic fog at a short view distance, using the same view scaling
	// as the game. Select actual generated biomes and face the low sun.
	auto addFogScene = [&](const char *name, bool cold) {
		scenes.push_back({});
		auto &scene = scenes.back();
		scene.name = name;
		scene.seed = 4217;
		scene.dayTime = cold ? 0.25f : 0.75f;
		scene.time = 11.f;
		scene.areaRadiusChunks = 8;
		scene.spot = [cold](SceneRun &run) {
			auto &h = run.harness;
			for (int x = -8192; x <= 8192; x += 64)
			{
				const auto sample = h.terrain().getTerrainSample(x, 8);
				const auto biome = sample.biome;
				const bool match = cold ? biome == BIOME_SNOWY_TAIGA || biome == BIOME_SNOWY_TUNDRA
				                        : biome == BIOME_SAVANNA || biome == BIOME_DESERT;
				if (!match) continue;
				h.camera().setPosition({float(x), float(sample.postErosionHeight + 16), 8.f});
				h.camera().setYawPitch(cold ? 12.f : 168.f, -11.f);
				h.renderSettings().maxRenderDistance = 128;
				deriveSceneAtmosphere(h.shader(), 128);
				return;
			}
			throw std::runtime_error("fog scene could not locate its biome");
		};
	};
	addFogScene("fog_frost_dawn", true);
	addFogScene("fog_dry_sunset", false);

	// A straight sight line from open sky to a wall beyond skylight BFS
	// range. Keep the whole fixture above terrain and the aperture centered.
	scenes.push_back({});
	auto &mouth = scenes.back();
	mouth.name = "fog_cave_entrance";
	mouth.seed = 1337;
	mouth.dayTime = 0.5f;
	mouth.areaRadiusChunks = 5;
	mouth.spot = [](SceneRun &run) {
		auto &h = run.harness;
		h.camera().setPosition({8.5f, 182.5f, 56.5f});
		h.camera().setYawPitch(-90.f, 0.f);
		h.shader().fogStart = 16.f;
		h.shader().fogEnd = 80.f;
	};
	mouth.fixture = [](SceneRun &run) {
		run.worldEdited = true;
		auto &chunks = run.harness.chunks();
		for (int z = -14; z <= 8; ++z)
			for (int x = -12; x <= 12; ++x)
				for (int y = -10; y <= 10; ++y)
					if (z == -14 || std::abs(x) > 6 || std::abs(y) > 5)
						chunks.placeVoxel(glm::vec3(8 + x, 182 + y, z), STONE);
	};
	mouth.invariants = [](const RgbaImage &image, const RgbaImage &) {
		std::vector<std::string> errors;
		double mean = 0.0;
		for (int y = -4; y <= 4; ++y)
			for (int x = -4; x <= 4; ++x)
			{
				const auto *p = &image.pixels[((image.height / 2 + y) * image.width + image.width / 2 + x) * 4];
				mean += (0.2126 * p[0] + 0.7152 * p[1] + 0.0722 * p[2]) / 81.0;
			}
		need(mean > 55.0 && mean < 200.0, errors, "unexpected distant cave luma " + std::to_string(mean));
		return errors;
	};

	// Skylight falls off from every open edge of a roof on posts, so the floor
	// shows one-block steps if the corners stop interpolating (issue #567).
	scenes.push_back({});
	auto &overhang = scenes.back();
	overhang.name = "skylight_overhang";
	overhang.seed = 1337;
	overhang.dayTime = 0.5f;
	overhang.areaRadiusChunks = 5;
	overhang.spot = [](SceneRun &run) {
		run.harness.camera().setPosition({8.5f, 185.5f, 30.5f});
		run.harness.camera().setYawPitch(-90.f, -9.f);
	};
	overhang.fixture = [](SceneRun &run) {
		run.worldEdited = true;
		auto &chunks = run.harness.chunks();
		for (int z = -12; z <= 26; ++z)
			for (int x = -10; x <= 26; ++x)
			{
				chunks.placeVoxel(glm::vec3(x, 180, z), STONE);
				if (x < -6 || x > 22 || z < -8 || z > 18)
					continue;
				chunks.placeVoxel(glm::vec3(x, 187, z), STONE);
				if ((x == -6 || x == 8 || x == 22) && (z == -8 || z == 5 || z == 18))
					for (int y = 181; y < 187; ++y)
						chunks.placeVoxel(glm::vec3(x, y, z), STONE);
			}
	};

	// Natural v7 hydrology reaches replacing the obsolete v3 coordinates on seed 1337
	// (P2-01): each fixture asserts its geographic preconditions before rendering so
	// future terrain changes surface stale coordinates immediately.
	auto yawForward = [](float yawDeg) {
		const float rad = glm::radians(yawDeg);
		return glm::vec2(std::cos(rad), std::sin(rad));
	};
	auto checkActiveConfluence = [](TerrainGenerator &gen, int cx0, int cz0) {
		for (int dz = -2; dz <= 2; ++dz)
			for (int dx = -2; dx <= 2; ++dx)
			{
				const auto center = gen.drainageNode(cx0 + dx, cz0 + dz);
				if (!center.active(TerrainGenerator::SEA_LEVEL))
					continue;
				int inflows = 0;
				for (int oz = -1; oz <= 1; ++oz)
					for (int ox = -1; ox <= 1; ++ox)
					{
						if (ox == 0 && oz == 0)
							continue;
						const auto src = gen.drainageNode(cx0 + dx + ox, cz0 + dz + oz);
						if (src.active(TerrainGenerator::SEA_LEVEL) && src.dx == -ox && src.dz == -oz)
							++inflows;
					}
				if (inflows >= 2)
					return true;
			}
		return false;
	};
	auto checkOceanOutlet = [](TerrainGenerator &gen, int cx0, int cz0) {
		for (int dz = -2; dz <= 2; ++dz)
			for (int dx = -2; dx <= 2; ++dx)
			{
				const auto src = gen.drainageNode(cx0 + dx, cz0 + dz);
				if (!src.active(TerrainGenerator::SEA_LEVEL) || src.terminal())
					continue;
				const auto dst = gen.drainageNode(cx0 + dx + src.dx, cz0 + dz + src.dz);
				if (dst.level <= TerrainGenerator::SEA_LEVEL || dst.elevation <= TerrainGenerator::SEA_LEVEL)
					return true;
			}
		return false;
	};

	auto addReach = [&](const char *name, int seed, glm::vec3 eye, float yaw, float pitch,
						int areaRadiusChunks, auto &&precondition) {
		scenes.push_back({});
		auto &s = scenes.back();
		s.name = name;
		s.seed = seed;
		s.dayTime = 0.38f;
		s.time = 7.f;
		s.areaRadiusChunks = areaRadiusChunks;
		s.spot = [=](SceneRun &run) {
			precondition(run.harness.terrain(), eye, yaw);
			run.harness.camera().setPosition(eye);
			run.harness.camera().setYawPitch(yaw, pitch);
		};
		s.invariants = [](const RgbaImage &actual, const RgbaImage &) {
			std::vector<std::string> errors;
			const RegionStats sky = rowStats(actual, 0, int(actual.height) * 8 / 100);
			need(sky.meanLuma > 90.0, errors, "sky band too dark for daytime hydrology view");
			int blueWaterPixels = 0;
			const int startY = int(actual.height) * 20 / 100;
			const int total = std::max(1, (int(actual.height) - startY) * int(actual.width));
			for (int y = startY; y < int(actual.height); ++y)
				for (int x = 0; x < int(actual.width); ++x)
				{
					const uint8_t *p = &actual.pixels[(size_t(y) * actual.width + size_t(x)) * 4];
					if (int(p[2]) > int(p[0]) + 15)
						++blueWaterPixels;
				}
			need(blueWaterPixels * 100 >= total * 2, errors,
				 "insufficient visible water/ice pixels in hydrology scene");
			return errors;
		};
	};
	addReach(
		"river_steps", -54321, {331.f, 129.f, 588.f}, 135.f, -37.f, 10,
		[&](TerrainGenerator &gen, glm::vec3 eye, float yaw) {
			const glm::vec2 fwd = yawForward(yaw);
			const glm::vec2 right(-fwd.y, fwd.x);
			int wetElevated = 0;
			int minWater = 9999;
			int maxWater = -9999;
			for (float d = 16.f; d <= 220.f; d += 4.f)
				for (float w = -32.f; w <= 32.f; w += 4.f)
				{
					const glm::vec2 p(eye.x + fwd.x * d + right.x * w, eye.z + fwd.y * d + right.y * w);
					const auto s = gen.getTerrainSample(int(std::lround(p.x)), int(std::lround(p.y)));
					if (s.waterLevel > TerrainGenerator::SEA_LEVEL && s.waterLevel > s.postErosionHeight)
					{
						++wetElevated;
						minWater = std::min(minWater, s.waterLevel);
						maxWater = std::max(maxWater, s.waterLevel);
					}
				}
			if (wetElevated < 15 || (maxWater - minWater) < 12)
				throw std::runtime_error("river_steps precondition failed: missing stepped elevated river drop");
		});
	addReach(
		"river_lake", 42, {797.f, 164.f, -610.f}, 90.f, -43.f, 12,
		[&](TerrainGenerator &gen, glm::vec3 eye, float yaw) {
			const glm::vec2 fwd = yawForward(yaw);
			const glm::vec2 right(-fwd.y, fwd.x);
			int lakeCols = 0;
			int minWater = 9999;
			int maxWater = -9999;
			for (float d = 40.f; d <= 280.f; d += 4.f)
				for (float w = -120.f; w <= 120.f; w += 4.f)
				{
					const glm::vec2 p(eye.x + fwd.x * d + right.x * w, eye.z + fwd.y * d + right.y * w);
					const auto s = gen.getTerrainSample(int(std::lround(p.x)), int(std::lround(p.y)));
					if (s.waterLevel > TerrainGenerator::SEA_LEVEL && s.waterLevel > s.postErosionHeight + 2)
					{
						++lakeCols;
						minWater = std::min(minWater, s.waterLevel);
						maxWater = std::max(maxWater, s.waterLevel);
					}
				}
			if (lakeCols < 40 || maxWater <= TerrainGenerator::SEA_LEVEL)
				throw std::runtime_error("river_lake precondition failed: missing continental elevated lake basin");
		});
	addReach(
		"river_confluence", 1337, {3019.f, 211.f, 3304.f}, 90.f, -73.f, 12,
		[&](TerrainGenerator &gen, glm::vec3 eye, float yaw) {
			const int cx = worldgen::drainageCell(int(std::lround(eye.x)));
			const int cz = worldgen::drainageCell(int(std::lround(eye.z)));
			if (!checkActiveConfluence(gen, cx, cz))
				throw std::runtime_error("river_confluence precondition failed: no active drainage confluence");
			const glm::vec2 fwd = yawForward(yaw);
			const glm::vec2 right(-fwd.y, fwd.x);
			int wetElevated = 0;
			for (float d = 0.f; d <= 160.f; d += 4.f)
				for (float w = -100.f; w <= 100.f; w += 4.f)
				{
					const glm::vec2 p(eye.x + fwd.x * d + right.x * w, eye.z + fwd.y * d + right.y * w);
					const auto s = gen.getTerrainSample(int(std::lround(p.x)), int(std::lround(p.y)));
					if (s.waterLevel > TerrainGenerator::SEA_LEVEL && s.waterLevel > s.postErosionHeight)
						++wetElevated;
				}
			if (wetElevated < 20)
				throw std::runtime_error("river_confluence precondition failed: insufficient river columns in view");
		});
	addReach(
		"river_mouth", 202607, {-2868.f, 138.f, 1126.f}, 170.f, -39.f, 12,
		[&](TerrainGenerator &gen, glm::vec3 eye, float yaw) {
			const int cx = worldgen::drainageCell(int(std::lround(eye.x)));
			const int cz = worldgen::drainageCell(int(std::lround(eye.z)));
			if (!checkOceanOutlet(gen, cx, cz))
				throw std::runtime_error("river_mouth precondition failed: no active ocean outlet reach");
			const glm::vec2 fwd = yawForward(yaw);
			const glm::vec2 right(-fwd.y, fwd.x);
			int riverCols = 0;
			int seaCols = 0;
			for (float d = 16.f; d <= 280.f; d += 4.f)
				for (float w = -140.f; w <= 140.f; w += 4.f)
				{
					const glm::vec2 p(eye.x + fwd.x * d + right.x * w, eye.z + fwd.y * d + right.y * w);
					const auto s = gen.getTerrainSample(int(std::lround(p.x)), int(std::lround(p.y)));
					if (s.waterLevel > TerrainGenerator::SEA_LEVEL && s.waterLevel > s.postErosionHeight)
						++riverCols;
					else if (s.waterLevel == TerrainGenerator::SEA_LEVEL &&
							 s.postErosionHeight < TerrainGenerator::SEA_LEVEL)
						++seaCols;
				}
			if (riverCols < 15 || seaCols < 30)
				throw std::runtime_error("river_mouth precondition failed: missing river-to-sea estuary transition");
		});

	// Flight across the old raw-depth 0.999 cutoff. Keep the seabed in
	// view on both sides of the cutoff and all the way to the screen edges.
	scenes.push_back({});
	auto &flight = scenes.back();
	flight.name = "water_flight";
	flight.seed = 863251;
	flight.dayTime = 0.f;
	flight.time = 11.f;
	flight.areaRadiusChunks = 10;
	flight.spot = [](SceneRun &run) {
		auto &h = run.harness;
		const auto col = findDeepWaterColumn(h.terrain(), 40);
		if (col.x == 0 && h.terrain().getTerrainSample(col.x, col.y).postErosionHeight > TerrainGenerator::SEA_LEVEL - 8)
			throw std::runtime_error("water_flight precondition failed: no deep water column found");
		int submerged = 0;
		int deepCols = 0;
		int total = 0;
		for (int x = col.x - 160; x <= col.x + 16; x += 8)
		{
			const auto s = h.terrain().getTerrainSample(x, col.y);
			++total;
			if (s.waterLevel == TerrainGenerator::SEA_LEVEL && s.postErosionHeight < TerrainGenerator::SEA_LEVEL)
				++submerged;
			if (s.postErosionHeight <= TerrainGenerator::SEA_LEVEL - 8)
				++deepCols;
		}
		if (submerged < total - 1 || deepCols < 3)
			throw std::runtime_error("water_flight precondition failed: insufficient open-ocean seabed span");
		h.camera().setPosition({float(col.x + 64), float(TerrainGenerator::SEA_LEVEL + 48), float(col.y)});
		h.camera().setYawPitch(180.f, -38.f);
		h.renderSettings().minRenderDistance = 80;
	};
	flight.invariants = [](const RgbaImage &actual, const RgbaImage &) {
		std::vector<std::string> errors;
		const int h = int(actual.height);
		const RegionStats waterBand = rowStats(actual, h * 55 / 100, h * 95 / 100);
		need(waterBand.meanB > waterBand.meanR + 4.0, errors,
			 "water_flight lower band lost water blue dominance");
		double minRowLuma = 255.0;
		double maxRowLuma = 0.0;
		double prevRowLuma = -1.0;
		double maxRowStep = 0.0;
		for (int y = h * 40 / 100; y < h * 95 / 100; ++y)
		{
			const RegionStats row = rowStats(actual, y, y + 1);
			minRowLuma = std::min(minRowLuma, row.meanLuma);
			maxRowLuma = std::max(maxRowLuma, row.meanLuma);
			if (prevRowLuma >= 0.0)
				maxRowStep = std::max(maxRowStep, std::abs(row.meanLuma - prevRowLuma));
			prevRowLuma = row.meanLuma;
		}
		need((maxRowLuma - minRowLuma) > 1.5, errors,
			 "water_flight seabed gradient too flat (depth absorption lost)");
		need(maxRowStep < 4.0, errors,
			 "water_flight optical discontinuity step=" + std::to_string(maxRowStep));
		return errors;
	};

	return scenes;
}

// ---------------------------------------------------------------------------
// Reference/artifact IO.
// ---------------------------------------------------------------------------

std::string formatMetrics(const ImageMetrics &m, const CompareThresholds &t, bool pass)
{
	std::ostringstream out;
	out << "mean_abs=" << m.meanAbsError << " (max " << t.maxMeanAbsError << ")\n"
		<< "rms=" << m.rmsError << " (max " << t.maxRmsError << ")\n"
		<< "max_abs=" << m.maxAbsError << "\n"
		<< "hot_pixels=" << m.hotPixels << " ratio=" << m.hotPixelRatio << " (max " << t.maxHotPixelRatio
		<< ", threshold " << t.hotPixelThreshold << ")\n"
		<< "verdict=" << (pass ? "PASS" : "FAIL") << "\n";
	return out.str();
}

void writeText(const fs::path &path, const std::string &text)
{
	fs::create_directories(path.parent_path());
	std::ofstream file(path, std::ios::binary);
	file << text;
}

// ---------------------------------------------------------------------------
// AO camera-motion stability (issue #138): render the noon_terrain setup at
// two nearby camera poses under three configurations — SSAO on (composited
// frame), SSAO off (parallax baseline), and the isolated final-AO buffer via
// the SSAO debug view. The composited no-AO delta is the parallax baseline
// for a smoke comparison; the isolated AO-buffer delta is the targeted
// crawl/shimmer measure (its absolute motion delta must stay small — the
// composited comparison alone cannot separate AO noise from the overall
// darkening AO applies). Purely numeric — no reference images involved.
// ---------------------------------------------------------------------------

// Production-pipeline material gallery and AO/optical contract probe.
int runMaterialSurfaceChecks(VisualHarness &h, const fs::path &out)
{
    const long validation = h.validationErrors();
    std::vector<std::string> errors;
    h.beginScene(4217);
    h.shader() = ShaderParameters{};
    h.renderSettings() = RenderSettings{};
    h.post() = PostProcessSettings{};
    h.post().autoExposureEnabled = false;
    h.camera().setPosition({-26.f, 223.5f, -15.5f});
    h.camera().setYawPitch(0.f, -12.f);
    h.buildArea(h.camera().getPosition(), 2);

    const std::array types{OAK_LOG, STONE, SAND, SNOW, ICE, MUD, OAK_LEAVES, COPPER_ORE, LAVA};
    for (int x = -24; x <= -9; ++x)
        for (int z = -26; z <= -5; ++z)
            h.chunks().placeVoxel({float(x), 219.f, float(z)}, STONE);
    for (size_t i = 0; i < types.size(); ++i)
        for (int dz = 0; dz < 2; ++dz)
            for (int x = -16; x <= -14; ++x)
                h.chunks().placeVoxel({float(x), 220.f, float(-25 + int(i) * 2 + dz)}, types[i]);
    h.remeshEditedChunks();

    const auto setTime = [&](float time) {
        h.shader().dayTime = time;
        deriveSceneAtmosphere(h.shader(), h.renderSettings().maxRenderDistance);
    };
    const fs::path dir = out / "material_surface";
    fs::create_directories(dir);
    setTime(0.52f);
    const auto lit = h.renderFrame(5.f, {});
    const auto tags = h.surfaceTagCounts();
    need(lit.valid() && tags[0] > 0 && tags[1] > 0 && tags[2] > 0 && tags[3] == 0 && tags[4] == 0,
         errors, "gallery writes only exact clear/sky, diffuse and lava tags");
    need(visual::writePng((dir / "gallery_day.png").string(), lit), errors, "capture day gallery");
    need(h.renderFrame(5.f, {}).pixels == lit.pixels, errors, "gallery repeat including negative chunk seams");
    h.renderer().overlays().setHighlight({true, {-16.f, 220.f, -9.f}, {1.f, 1.f, 1.f}});
    const auto outlined = h.renderFrame(5.f, {});
    h.renderer().overlays().setHighlight({});
    need(visual::compareImages(lit, outlined, 3).hotPixels > 0 && h.surfaceTagCounts() == tags,
         errors, "a visible overlay on lava preserves the opaque surface tags");


    {
        const auto shader = h.shader();
        const auto post = h.post();
        const auto render = h.renderSettings();
        h.shader().automaticAtmosphere = false;
        h.shader().fogDensity = 0.f;
        h.shader().fogStart = 0.f;
        h.shader().fogEnd = 4.f;
        h.shader().fogColor = {1.f, 0.f, 1.f};
        h.post().fxaaEnabled = h.post().godRaysEnabled = h.post().bloomEnabled = false;

        // Every shadow mode must write untagged pixels on this terrain-only
        // draw, even when the camera is outside and haze is nearly opaque.
        for (int mode = 1; mode <= 4; ++mode)
        {
            h.shader().shadowDebug = float(mode);
            need(h.renderFrame(5.f, {}).valid(), errors, "shadow diagnostic frame");
            const auto debugTags = h.surfaceTagCounts();
            need(debugTags[0] == lit.pixelCount() && debugTags[1] == 0 &&
                 debugTags[2] == 0 && debugTags[3] == 0, errors,
                 "shadow diagnostic is untagged in mode " + std::to_string(mode));
        }

        h.shader() = shader;
        h.post() = post;
        h.renderSettings() = render;
        need(h.renderFrame(5.f, {}).valid() && h.surfaceTagCounts() == tags, errors,
             "normal surface tags survive toggling shadow diagnostics");
    }

    // A flat companion with a hard roughness override must reach terrain
    // through the production reload, and resetting the pack restores bits.
    const auto pack = dir / "partial_pack";
    fs::create_directories(pack);
    const auto relief = pack / "stone_surface.png";
    visual::RgbaImage companion{16, 16, std::vector<uint8_t>(16 * 16 * 4)};
    for (size_t i = 0; i < companion.pixels.size(); i += 4)
    {
        companion.pixels[i] = companion.pixels[i + 1] = 128;
        companion.pixels[i + 2] = 48;
        companion.pixels[i + 3] = 255;
    }
    need(visual::writePng(relief.string(), companion), errors, "write optional surface map");
    // Match the albedo exactly, as a representative legacy pack with one override.
    const auto stone = pack / "stone.png";
    ResourcePackReader defaultPack(resourceRootPath() + "default-resource-pack.zip");
    std::vector<uint8_t> png;
    if (defaultPack.readBlockTexture("stone.png", png))
    {
        std::ofstream stream(stone, std::ios::binary);
        stream.write(reinterpret_cast<const char *>(png.data()), static_cast<std::streamsize>(png.size()));
    }
    h.shader().materialDebug = 3.f;
    h.camera().setPosition({-17.f, 221.8f, -21.5f});
    h.camera().setYawPitch(0.f, -35.f);
    const auto fallback = h.renderFrame(5.f, {});
    h.renderer().reloadResourcePack(pack.string());
    const auto custom = h.renderFrame(5.f, {});
    need(visual::compareImages(fallback, custom, 8).hotPixels > 20,
         errors, "partial pack surface map overrides fallback roughness");
    h.renderer().reloadResourcePack("");
    need(h.renderFrame(5.f, {}).pixels == fallback.pixels, errors, "pack reset restores relief deterministically");
    h.camera().setPosition({-26.f, 223.5f, -15.5f});
    h.camera().setYawPitch(0.f, -12.f);

    h.shader().materialDebug = 8.f;
    need(visual::writePng((dir / "gallery_dampness.png").string(), h.renderFrame(5.f, {})),
         errors, "capture dampness and patina view");
    h.shader().materialDebug = 0.f;
    setTime(0.77f);
    need(visual::writePng((dir / "gallery_backlit.png").string(), h.renderFrame(5.f, {})),
         errors, "capture backlit gallery");
    setTime(0.f);
    need(visual::writePng((dir / "gallery_night.png").string(), h.renderFrame(5.f, {})),
         errors, "capture night gallery");

    h.camera().setPosition({-22.8f, 222.9f, -15.5f});
    h.camera().setYawPitch(0.f, -17.f);
    setTime(0.52f);
    need(visual::writePng((dir / "gallery_close_day.png").string(), h.renderFrame(5.f, {})),
         errors, "capture close day gallery");
    setTime(0.64f);
    need(visual::writePng((dir / "gallery_close_low_sun.png").string(), h.renderFrame(5.f, {})),
         errors, "capture close low-sun gallery");
    h.camera().setPosition({-26.f, 223.5f, -15.5f});
    h.camera().setYawPitch(0.f, -12.f);

    // Disable outdoor ambient. Residual cave fill can move diffuse pixels,
    // so inspect the tagged lava peak and the 99.9th percentile on diffuse.
    setTime(0.52f);
    h.shader().ambientStrength = 0.f;
    h.shader().moonAmbientStrength = 0.f;
    // Leaves introduce their own diffuse sky term, so clear the leaf fixture
    // for the isolated-emission assertion.
    for (int x = -16; x <= -14; ++x)
        for (int z = -13; z <= -12; ++z)
            h.chunks().placeVoxel({float(x), 220.f, float(z)}, STONE);
    h.remeshEditedChunks();
    h.post().fxaaEnabled = false; // Measure surface pixels without mixing tags at silhouettes.
    h.post().ssaoEnabled = false;
    const auto aoOff = h.renderFrame(5.f, {});
    const auto aoTags = h.surfaceTags();
    h.post().ssaoEnabled = true;
    const auto aoOn = h.renderFrame(5.f, {});
    std::vector<int> diffuseDeltas;
    int lavaMax = 0;
    size_t lavaPixels = 0;
    const bool comparable = aoOff.valid() && aoOn.valid() && aoTags == h.surfaceTags() &&
                            aoOff.pixelCount() == aoTags.size() && aoOn.pixelCount() == aoTags.size();
    if (comparable)
        for (size_t i = 0; i < aoTags.size(); ++i)
        {
            int delta = 0;
            for (size_t c = 0; c < 3; ++c)
                delta = std::max(delta, std::abs(int(aoOn.pixels[i * 4 + c]) - int(aoOff.pixels[i * 4 + c])));
            if (aoTags[i] == 1)
                diffuseDeltas.push_back(delta);
            if (aoTags[i] == 2)
            {
                ++lavaPixels;
                lavaMax = std::max(lavaMax, delta);
            }
        }
    std::sort(diffuseDeltas.begin(), diffuseDeltas.end());
    const int diffuseP999 = diffuseDeltas.empty() ? 255 : diffuseDeltas[(diffuseDeltas.size() * 999 - 1) / 1000];
    std::cout << "[material-surface] AO delta in 8-bit RGB: lava max " << lavaMax
              << ", diffuse p99.9 " << diffuseP999 << '\n';
    need(comparable && lavaPixels > 20 && lavaMax <= 1 && diffuseP999 <= 1,
         errors, "SSAO preserves tagged lava and diffuse pixels with outdoor ambient disabled");

    // Issue #385 probes:
    // (1) Tag-boundary non-leak across terrain (1), lava (2) and water (3) silhouettes
    //     for screen-space AO.
    // (2) Low-sky lava fixture where cave ambient makes indirect non-zero so the
    //     AO of kSurfaceLava is exercised at runtime.
    {
        const float savedAmbient = h.shader().ambientStrength;
        const float savedMoonAmbient = h.shader().moonAmbientStrength;
        const float savedEmissive = h.shader().emissiveScale;
        const glm::vec3 savedLightDir = h.shader().lightDirection;
        const float savedExposure = h.post().exposure;
        const float savedSsaoRadius = h.post().ssaoRadius;
        const float savedSsaoIntensity = h.post().ssaoIntensity;
        const bool savedAutoExposure = h.post().autoExposureEnabled;
        const bool savedBloom = h.post().bloomEnabled;
        const bool savedGodRays = h.post().godRaysEnabled;
        const float savedGrain = h.post().filmGrain;

        // Probe 1: flat STONE floor beside LAVA and WATER with a tall STONE wall
        // behind x = -13 blocking direct sunlight onto the seam while keeping
        // x = -13 open to the sky with vAO = 1.0 so SSAO drives a strong drop.
        // High ambient + low exposure with darker STONE keeps indirect diffuse
        // above lava blocklight and off the ACES highlight shoulder.
        for (int x = -24; x <= -9; ++x)
            for (int z = -26; z <= -5; ++z)
                for (int y = 220; y <= 227; ++y)
                    h.chunks().deleteVoxel({float(x), float(y), float(z)});
        for (int x = -19; x <= -11; ++x)
            for (int z = -20; z <= -10; ++z)
            {
                h.chunks().placeVoxel({float(x), 220.f, float(z)}, STONE);
                TextureType top = STONE;
                if (x >= -17 && x <= -14 && z >= -19 && z <= -17)
                    top = WATER;
                else if (x >= -17 && x <= -14 && z >= -16 && z <= -12)
                    top = LAVA;
                h.chunks().placeVoxel({float(x), 221.f, float(z)}, top);
            }
        // Floating canopy at y = 223 (full AIR gap at y = 222) keeps vAO = 1.0
        // on the STONE, WATER and LAVA top faces while driving strong SSAO
        // right across the tag boundary, matching the low-sky lava probe.
        for (int x = -17; x <= -12; ++x)
            for (int z = -20; z <= -10; ++z)
                h.chunks().placeVoxel({float(x), 223.f, float(z)}, STONE);
        h.remeshEditedChunks();

        setTime(0.52f);
        h.shader().ambientStrength = 3.0f;
        h.shader().moonAmbientStrength = 0.0f;
        h.shader().emissiveScale = 0.0f;
        h.shader().lightDirection = glm::normalize(glm::vec3(0.82f, 0.57f, 0.0f));
        h.post().autoExposureEnabled = false;
        h.post().exposure = 0.55f;
        h.post().ssaoRadius = 4.0f;
        h.post().ssaoIntensity = 0.85f;
        h.post().fxaaEnabled = false;
        h.post().bloomEnabled = false;
        h.post().godRaysEnabled = false;
        h.post().filmGrain = 0.f;
        h.camera().setPosition({-20.5f, 222.8f, -15.5f});
        h.camera().setYawPitch(0.f, -20.f);

        h.post().ssaoEnabled = false;
        const auto boundOff = h.renderFrame(5.f, {});
        const auto boundTags = h.surfaceTags();
        h.post().ssaoEnabled = true;
        const auto boundOn = h.renderFrame(5.f, {});
        const bool boundOk = boundOff.valid() && boundOn.valid() && boundTags == h.surfaceTags() &&
                             boundOff.pixelCount() == boundTags.size() && boundOn.pixelCount() == boundTags.size();
        need(visual::writePng((dir / "tag_boundary_off.png").string(), boundOff), errors, "write tag_boundary_off.png");
        need(visual::writePng((dir / "tag_boundary_on.png").string(), boundOn), errors, "write tag_boundary_on.png");

        size_t waterBorderCount = 0;
        int waterBorderMaxDelta = 0;
        size_t lavaBorderCount = 0;
        size_t lavaInteriorCount = 0;
        int lavaBorderMaxDrop = 0;
        int lavaInteriorMaxDrop = 0;
        int diffuseMaxDrop = 0;
        if (boundOk)
        {
            const int w = int(boundOff.width);
            const int hh = int(boundOff.height);
            auto tagAt = [&](int x, int y) -> uint8_t {
                if (x < 0 || y < 0 || x >= w || y >= hh) return 0;
                return boundTags[size_t(y) * size_t(w) + size_t(x)];
            };
            auto lumaDrop = [&](size_t i) -> int {
                int best = 0;
                for (size_t c = 0; c < 3; ++c)
                    best = std::max(best, int(boundOff.pixels[i * 4 + c]) - int(boundOn.pixels[i * 4 + c]));
                return best;
            };
            auto absDelta = [&](size_t i) -> int {
                int best = 0;
                for (size_t c = 0; c < 3; ++c)
                    best = std::max(best, std::abs(int(boundOn.pixels[i * 4 + c]) - int(boundOff.pixels[i * 4 + c])));
                return best;
            };
            for (int y = 0; y < hh; ++y)
            {
                for (int x = 0; x < w; ++x)
                {
                    const size_t i = size_t(y) * size_t(w) + size_t(x);
                    const uint8_t tag = boundTags[i];
                    if (tag == 1)
                        diffuseMaxDrop = std::max(diffuseMaxDrop, lumaDrop(i));
                    bool nearOther = false;
                    bool nearDiffuse = false;
                    for (int dy = -1; dy <= 1; ++dy)
                        for (int dx = -1; dx <= 1; ++dx)
                        {
                            if (dx == 0 && dy == 0) continue;
                            const uint8_t nt = tagAt(x + dx, y + dy);
                            if (nt != tag && (nt == 1 || nt == 2 || nt == 3))
                                nearOther = true;
                            if (nt == 1)
                                nearDiffuse = true;
                        }
                    if (tag == 3 && nearOther)
                    {
                        ++waterBorderCount;
                        waterBorderMaxDelta = std::max(waterBorderMaxDelta, absDelta(i));
                    }
                    else if (tag == 2)
                    {
                        if (nearDiffuse)
                        {
                            ++lavaBorderCount;
                            lavaBorderMaxDrop = std::max(lavaBorderMaxDrop, lumaDrop(i));
                        }
                        else
                        {
                            // Require at least 2 px margin from any non-lava tag for interior baseline.
                            bool interior = true;
                            for (int dy = -2; dy <= 2 && interior; ++dy)
                                for (int dx = -2; dx <= 2; ++dx)
                                    if (tagAt(x + dx, y + dy) != 2) { interior = false; break; }
                            if (interior)
                            {
                                ++lavaInteriorCount;
                                lavaInteriorMaxDrop = std::max(lavaInteriorMaxDrop, lumaDrop(i));
                            }
                        }
                    }
                }
            }
        }
        std::cout << "[ambient-occlusion] tag-boundary: water border " << waterBorderCount
                  << " max delta " << waterBorderMaxDelta
                  << ", lava border " << lavaBorderCount << " max drop " << lavaBorderMaxDrop
                  << " vs interior " << lavaInteriorCount << " max drop " << lavaInteriorMaxDrop
                  << ", diffuse max drop " << diffuseMaxDrop << '\n';
        // Water refracts the occluded floor below it, which can move one step.
        need(boundOk && waterBorderCount > 20 && waterBorderMaxDelta <= 1,
             errors, "SSAO does not leak onto adjacent water silhouettes");
        need(boundOk && lavaBorderCount > 20 && lavaInteriorCount > 20 &&
                 diffuseMaxDrop >= 7 && lavaBorderMaxDrop <= lavaInteriorMaxDrop + 4,
             errors, "SSAO of terrain does not leak onto adjacent lava silhouettes");

        // Probe 2: sealed low-sky lava room so skylight = 0 leaves non-zero cave
        // ambient in indirect; SSAO must darken kSurfaceLava.
        // Clear first because VoxelWorld::placeVoxel refuses to overwrite non-AIR.
        for (int x = -24; x <= -10; ++x)
            for (int z = -24; z <= -10; ++z)
                for (int y = 219; y <= 227; ++y)
                    h.chunks().deleteVoxel({float(x), float(y), float(z)});
        for (int x = -24; x <= -10; ++x)
            for (int z = -24; z <= -10; ++z)
                for (int y = 219; y <= 226; ++y)
                {
                    const bool shell = (x == -24 || x == -10 || z == -24 || z == -10 || y == 219 || y == 226);
                    // Floating canopy 1 block above lava keeps lava top-face vAO = 1.0
                    // so SSAO drops below vertexVisibility and exercises kSurfaceLava.
                    const bool canopy = (x >= -16 && x <= -12 && z >= -20 && z <= -14 && y == 222);
                    const bool lavaSlab = (x >= -16 && x <= -12 && z >= -20 && z <= -14 && y == 220);
                    if (shell || canopy)
                        h.chunks().placeVoxel({float(x), float(y), float(z)}, STONE);
                    else if (lavaSlab)
                        h.chunks().placeVoxel({float(x), float(y), float(z)}, LAVA);
                }
        h.remeshEditedChunks();

        h.shader().ambientStrength = 0.0f;
        h.shader().moonAmbientStrength = 0.0f;
        h.shader().emissiveScale = 0.0f;
        h.post().autoExposureEnabled = false;
        h.post().exposure = 60.0f;
        h.post().ssaoRadius = 4.0f;
        h.post().ssaoIntensity = 0.85f;
        h.post().fxaaEnabled = false;
        h.post().bloomEnabled = false;
        h.post().godRaysEnabled = false;
        h.post().filmGrain = 0.f;
        h.camera().setPosition({-19.5f, 221.8f, -17.0f});
        h.camera().setYawPitch(0.f, -18.f);

        h.post().ssaoEnabled = false;
        const auto lowOff = h.renderFrame(5.f, {});
        const auto lowTags = h.surfaceTags();
        h.post().ssaoEnabled = true;
        const auto lowOn = h.renderFrame(5.f, {});
        const bool lowOk = lowOff.valid() && lowOn.valid() && lowTags == h.surfaceTags() &&
                           lowOff.pixelCount() == lowTags.size() && lowOn.pixelCount() == lowTags.size();
        need(visual::writePng((dir / "lava_low_sky_off.png").string(), lowOff), errors, "write lava_low_sky_off.png");
        need(visual::writePng((dir / "lava_low_sky_on.png").string(), lowOn), errors, "write lava_low_sky_on.png");

        size_t lowLavaPixels = 0;
        int lowLavaMaxDrop = 0;
        int lowLavaMaxRise = 0;
        if (lowOk)
            for (size_t i = 0; i < lowTags.size(); ++i)
                if (lowTags[i] == 2)
                {
                    ++lowLavaPixels;
                    for (size_t c = 0; c < 3; ++c)
                    {
                        const int d = int(lowOff.pixels[i * 4 + c]) - int(lowOn.pixels[i * 4 + c]);
                        lowLavaMaxDrop = std::max(lowLavaMaxDrop, d);
                        lowLavaMaxRise = std::max(lowLavaMaxRise, -d);
                    }
                }
        std::cout << "[ambient-occlusion] low-sky lava: pixels " << lowLavaPixels
                  << " max drop " << lowLavaMaxDrop << " max rise " << lowLavaMaxRise << '\n';
        need(lowOk && lowLavaPixels > 100 && lowLavaMaxDrop >= 4 && lowLavaMaxRise <= 1,
             errors, "SSAO darkens the indirect light of low-sky lava");

        h.shader().ambientStrength = savedAmbient;
        h.shader().moonAmbientStrength = savedMoonAmbient;
        h.shader().emissiveScale = savedEmissive;
        h.shader().lightDirection = savedLightDir;
        h.post().exposure = savedExposure;
        h.post().ssaoRadius = savedSsaoRadius;
        h.post().ssaoIntensity = savedSsaoIntensity;
        h.post().autoExposureEnabled = savedAutoExposure;
        h.post().bloomEnabled = savedBloom;
        h.post().godRaysEnabled = savedGodRays;
        h.post().filmGrain = savedGrain;
    }

    // Synthetic alpha-cutout lava pack check (PR #421 / #418):
    // Verify opaque/shadow cutout consistency across two animation times (t=0, t=12)
    // while bundled opaque lava and ordinary foliage (OAK_LEAVES) stay unchanged.
    {
        for (int x = -24; x <= -9; ++x)
            for (int z = -26; z <= -5; ++z)
                for (int y = 220; y <= 226; ++y)
                    h.chunks().deleteVoxel({float(x), float(y), float(z)});
        for (int x = -16; x <= -15; ++x)
        {
            for (int z = -17; z <= -16; ++z)
                h.chunks().placeVoxel({float(x), 222.f, float(z)}, LAVA);
            for (int z = -13; z <= -12; ++z)
                h.chunks().placeVoxel({float(x), 222.f, float(z)}, OAK_LEAVES);
        }
        h.remeshEditedChunks();

        setTime(0.52f);
        h.shader().ambientStrength = 0.f;
        h.shader().moonAmbientStrength = 0.f;
        h.shader().lightDirection = glm::normalize(glm::vec3(0.35f, 0.90f, 0.0f));
        h.post().fxaaEnabled = false;
        h.post().ssaoEnabled = false;
        h.post().bloomEnabled = false;
        h.post().godRaysEnabled = false;
        h.post().filmGrain = 0.f;
        h.camera().setPosition({-21.f, 224.5f, -15.5f});
        h.camera().setYawPitch(0.f, -35.f);

        const auto lavaMaskOf = [](const std::vector<uint8_t> &surfaceTags) {
            std::vector<uint8_t> mask(surfaceTags.size(), 0);
            for (size_t i = 0; i < surfaceTags.size(); ++i)
                mask[i] = (surfaceTags[i] == 2) ? 1 : 0;
            return mask;
        };
        const auto countOne = [](const std::vector<uint8_t> &mask) {
            size_t count = 0;
            for (uint8_t v : mask)
                count += v;
            return count;
        };

        // 1. Bundled opaque lava + foliage baseline at two animation times.
        const auto bundledT0 = h.renderFrame(0.f, {});
        const auto bundledTagsT0 = h.surfaceTags();
        const auto bundledLavaMaskT0 = lavaMaskOf(bundledTagsT0);
        const size_t bundledLavaCount = countOne(bundledLavaMaskT0);
        const auto bundledT12 = h.renderFrame(12.f, {});
        const auto bundledTagsT12 = h.surfaceTags();
        const auto bundledLavaMaskT12 = lavaMaskOf(bundledTagsT12);
        need(bundledT0.valid() && bundledT12.valid() && bundledLavaCount > 50,
             errors, "bundled lava/foliage fixture renders non-trivial lava surface");
        need(bundledLavaMaskT0 == bundledLavaMaskT12,
             errors, "bundled opaque lava cutout mask is time-invariant");

        // 2. Synthetic half-transparent lava_still.png pack (u<0.5 opaque, u>=0.5 alpha=0).
        const auto lavaPack = dir / "lava_cutout_pack";
        fs::create_directories(lavaPack);
        visual::RgbaImage lavaCutout{16, 16, std::vector<uint8_t>(16 * 16 * 4)};
        for (int y = 0; y < 16; ++y)
            for (int x = 0; x < 16; ++x)
            {
                const size_t idx = static_cast<size_t>((y * 16 + x) * 4);
                lavaCutout.pixels[idx + 0] = 255;
                lavaCutout.pixels[idx + 1] = 110;
                lavaCutout.pixels[idx + 2] = 20;
                lavaCutout.pixels[idx + 3] = (x < 8) ? 255 : 0;
            }
        need(visual::writePng((lavaPack / "lava_still.png").string(), lavaCutout),
             errors, "write synthetic alpha-cutout lava_still.png");
        h.renderer().reloadResourcePack(lavaPack.string());

        const auto cutoutT0 = h.renderFrame(0.f, {});
        const auto cutoutTagsT0 = h.surfaceTags();
        const auto cutoutLavaMaskT0 = lavaMaskOf(cutoutTagsT0);
        const size_t cutoutLavaCount = countOne(cutoutLavaMaskT0);

        const auto cutoutT12 = h.renderFrame(12.f, {});
        const auto cutoutTagsT12 = h.surfaceTags();
        const auto cutoutLavaMaskT12 = lavaMaskOf(cutoutTagsT12);

        need(cutoutT0.valid() && cutoutT12.valid(), errors, "synthetic lava cutout frames render");
        need(cutoutLavaCount > 10 && cutoutLavaCount < bundledLavaCount * 3 / 4,
             errors, "alpha-cutout lava discards transparent half (" + std::to_string(cutoutLavaCount) +
                     " vs bundled " + std::to_string(bundledLavaCount) + ")");
        need(cutoutLavaMaskT0 == cutoutLavaMaskT12,
             errors, "alpha-cutout lava visibility mask stays invariant across animation times");

        // Check shadow agreement on diffuse floor pixels (tag == 1) and foliage invariance:
        // Compare each animation time against its own bundled control (isolating the
        // lava cutout shadow from moving cloud/wind state), and assert that the
        // unshadowed-by-cutout floor mask stays consistent between t=0 and t=12 while
        // the right-hand OAK_LEAVES region stays pixel-identical to bundled.
        std::vector<uint8_t> unshadowMaskT0(cutoutTagsT0.size(), 0);
        std::vector<uint8_t> unshadowMaskT12(cutoutTagsT12.size(), 0);
        size_t shadowMaskMismatch = 0;
        size_t foliageChanged = 0;
        for (size_t i = 0; i < cutoutTagsT0.size(); ++i)
        {
            const uint32_t px = static_cast<uint32_t>(i % cutoutT0.width);
            if (bundledTagsT0[i] == 1 && cutoutTagsT0[i] == 1)
            {
                const int b0 = int(bundledT0.pixels[i * 4 + 0]);
                const int c0 = int(cutoutT0.pixels[i * 4 + 0]);
                if (c0 - b0 >= 20)
                    unshadowMaskT0[i] = 1;
                if (px >= cutoutT0.width * 65 / 100 && std::abs(c0 - b0) > 0)
                    ++foliageChanged;
            }
            if (bundledTagsT12[i] == 1 && cutoutTagsT12[i] == 1)
            {
                const int b12 = int(bundledT12.pixels[i * 4 + 0]);
                const int c12 = int(cutoutT12.pixels[i * 4 + 0]);
                if (c12 - b12 >= 20)
                    unshadowMaskT12[i] = 1;
                if (px >= cutoutT12.width * 65 / 100 && std::abs(c12 - b12) > 0)
                    ++foliageChanged;
            }
            if (unshadowMaskT0[i] != unshadowMaskT12[i])
                ++shadowMaskMismatch;
        }
        const size_t unshadowCountT0 = countOne(unshadowMaskT0);
        const size_t unshadowCountT12 = countOne(unshadowMaskT12);
        need(unshadowCountT0 > 20 && unshadowCountT12 > 20, errors,
             "cutout lava shadow caster lets sunlight through transparent half (t0=" +
             std::to_string(unshadowCountT0) + ", t12=" + std::to_string(unshadowCountT12) + ")");
        need(shadowMaskMismatch <= std::max<size_t>(4, unshadowCountT0 / 20), errors,
             "cutout lava shadow footprint stays aligned across animation times (mismatch=" +
             std::to_string(shadowMaskMismatch) + " of " + std::to_string(unshadowCountT0) + ")");
        need(foliageChanged == 0, errors,
             "ordinary foliage shadow/appearance unchanged by lava cutout pack (changed=" +
             std::to_string(foliageChanged) + ")");

        // 3. Reloading default pack restores bundled opaque lava bit-for-bit.
        h.renderer().reloadResourcePack("");
        const auto restoredT0 = h.renderFrame(0.f, {});
        need(restoredT0.pixels == bundledT0.pixels,
             errors, "restoring bundled pack restores opaque lava and foliage identically");
    }

    // The following harness cases also set their own parameters.
    h.shader() = ShaderParameters{};
    h.post() = PostProcessSettings{};
    h.renderSettings() = RenderSettings{};
    need(h.lastNonFiniteSamples() == 0 && h.validationErrors() == validation,
         errors, "material gallery is finite and Vulkan-validation clean");
    for (const auto &error : errors)
        std::cerr << "  FAIL material_surface: " << error << '\n';
    if (errors.empty())
        std::cout << "  PASS material_surface (gallery, surface tags, AO separation)\n";
    return static_cast<int>(errors.size());
}

// Gameplay item rendering checks (stabilization Phase 6): semantic assertions
// on the derived dropped-item path that a still golden cannot express —
// interpolation moves pixels, frustum culling removes them entirely, the
// world-reload epoch barrier leaves no stale instances, a resource-pack
// reload rebinds the shared atlas without changing output, and the population
// cap records cleanly. No golden files are read or updated. Runs with the
// full suite or via --scene item_rendering_checks.
int runItemRenderingChecks(VisualHarness &harness, const fs::path &outDir)
{
	int failures = 0;
	const long validationBefore = harness.validationErrors();
	std::vector<std::string> errors;

	// A small lit pad with a 4x4 item cluster (the item_entities pattern).
	harness.beginScene(4217);
	harness.shader() = ShaderParameters{};
	harness.renderSettings() = RenderSettings{};
	harness.post() = PostProcessSettings{};
	harness.post().autoExposureEnabled = false;
	harness.shader().dayTime = 0.33f;
	deriveSceneAtmosphere(harness.shader(), harness.renderSettings().maxRenderDistance);
	const glm::ivec2 col = findLandColumn(harness.terrain(), 70, 100, 8);
	const float ground = float(harness.terrain().getTerrainSample(col.x, col.y).postErosionHeight);
	const int sx = col.x, base = int(ground), sz = col.y;
	harness.camera().setPosition(glm::vec3(float(sx) - 4.f, ground + 3.f, float(sz) + 0.5f));
	harness.camera().setYawPitch(0.f, -10.f);
	harness.buildArea(harness.camera().getPosition(), 3);
	{
		RenderWorldBridge &chunks = harness.chunks();
		for (int x = sx - 4; x <= sx + 10; ++x)
			for (int z = sz - 4; z <= sz + 4; ++z)
			{
				const int g = groundHeightAt(chunks, x, z);
				for (int y = base + 1; y <= g; ++y)
					chunks.placeVoxel(glm::vec3(float(x), float(y), float(z)), AIR);
				for (int y = g + 1; y < base; ++y)
					chunks.placeVoxel(glm::vec3(float(x), float(y), float(z)), DIRT);
				chunks.placeVoxel(glm::vec3(float(x), float(base), float(z)), AIR);
				chunks.placeVoxel(glm::vec3(float(x), float(base), float(z)), GRASS_TOP);
			}
		harness.remeshEditedChunks();
	}
	const glm::vec3 camPos = harness.camera().getPosition();

	std::vector<ItemRenderState> items;
	const TextureType blocks[4] = {STONE, DIRT, SAND, BRICKS};
	for (int k = 0; k < 16; ++k)
	{
		ItemRenderState st;
		st.position = glm::vec3(float(sx) + float(k % 4) + 0.5f, float(base) + 1.0f,
								float(sz) - 1.5f + float(k / 4) + 0.5f);
		st.atlasLayer = static_cast<uint32_t>(blocks[k % 4]);
		st.rotation = 0.6f * float(k);
		st.localSkylight = -1.f;
		items.push_back(st);
	}
	const auto renderWith = [&](const std::vector<ItemRenderState> &it) {
		return harness.renderFrame(5.0f, {}, it);
	};

	const visual::RgbaImage baseFrame = renderWith({});
	const visual::RgbaImage frameA = renderWith(items);
	need(baseFrame.valid() && frameA.valid(), errors, "item check renders valid");
	if (baseFrame.valid() && frameA.valid())
	{
		const ImageMetrics delta = visual::compareImages(frameA, baseFrame, 20);
		need(delta.comparable() && delta.hotPixels > 100, errors,
			 "items contribute pixels (hot " + std::to_string(delta.hotPixels) + ")");

		// 1. Interpolation: previous -> current positions (+ spin) must move
		// pixels; a renderer ignoring the interpolated state renders identical.
		std::vector<ItemRenderState> itemsB = items;
		for (ItemRenderState &st : itemsB)
		{
			st.position.y += 0.5f;
			st.rotation += 0.7f;
		}
		const visual::RgbaImage frameB = renderWith(itemsB);
		const ImageMetrics interp = visual::compareImages(frameA, frameB, 20);
		need(frameB.valid() && interp.comparable() && interp.hotPixels > 100, errors,
			 "interpolation changes pixels (hot " + std::to_string(interp.hotPixels) + ")");

		// 2. Frustum culling: the whole population behind the camera must
		// contribute ZERO pixels and report zero visible instances.
		std::vector<ItemRenderState> behind = items;
		for (size_t k = 0; k < behind.size(); ++k)
			behind[k].position = glm::vec3(camPos.x - 10.f - float(k) * 0.5f, camPos.y, camPos.z);
		const visual::RgbaImage culled = renderWith(behind);
		need(culled.valid() && culled.pixels == baseFrame.pixels, errors,
			 "culled items render bit-identical to the entity-free base");
		need(harness.renderer().visibleItems() == 0, errors,
			 "visibleItems() == 0 when the population is behind the camera");

		// 3. Atlas / resource-pack reload: the production failure-atomic
		// reload rebinds set 1 (items sample the shared atlas descriptors);
		// the same item state must render bit-identical, validation-clean.
		const visual::RgbaImage beforeReload = renderWith(items);
		harness.renderer().reloadResourcePack("");
		const visual::RgbaImage afterReload = renderWith(items);
		need(beforeReload.valid() && afterReload.valid() &&
				 beforeReload.pixels == afterReload.pixels,
			 errors, "resource-pack reload keeps item output bit-identical");

		// 4. Population cap: 1024 instances prepare/record cleanly and the
		// visible count never exceeds the cap.
		std::vector<ItemRenderState> maxItems;
		maxItems.reserve(1024);
		for (int k = 0; k < 1024; ++k)
		{
			ItemRenderState st;
			st.position = glm::vec3(float(sx) + float(k % 32) + 0.5f, float(base) + 1.0f,
									float(sz) - 15.f + float(k / 32) + 0.5f);
			st.atlasLayer = static_cast<uint32_t>(blocks[k % 4]);
			st.rotation = 0.6f * float(k % 32);
			st.localSkylight = -1.f;
			maxItems.push_back(st);
		}
		const visual::RgbaImage maxFrame = renderWith(maxItems);
		need(maxFrame.valid(), errors, "1024-item frame renders");
		need(harness.renderer().visibleItems() <= 1024, errors,
			 "visibleItems() respects the population cap");
	}

	// 5. Epoch reset / world reload: after beginScene (the reload-world
	// ordering) an empty item list must render bit-identical to a FRESH empty
	// frame — no stale instance slice survives the world transition.
	harness.beginScene(4217);
	harness.shader() = ShaderParameters{};
	harness.renderSettings() = RenderSettings{};
	harness.post() = PostProcessSettings{};
	harness.post().autoExposureEnabled = false;
	harness.shader().dayTime = 0.33f;
	deriveSceneAtmosphere(harness.shader(), harness.renderSettings().maxRenderDistance);
	harness.camera().setPosition(camPos);
	harness.camera().setYawPitch(0.f, -10.f);
	harness.buildArea(camPos, 3);
	{
		RenderWorldBridge &chunks = harness.chunks();
		for (int x = sx - 4; x <= sx + 10; ++x)
			for (int z = sz - 4; z <= sz + 4; ++z)
			{
				const int g = groundHeightAt(chunks, x, z);
				for (int y = base + 1; y <= g; ++y)
					chunks.placeVoxel(glm::vec3(float(x), float(y), float(z)), AIR);
				for (int y = g + 1; y < base; ++y)
					chunks.placeVoxel(glm::vec3(float(x), float(y), float(z)), DIRT);
				chunks.placeVoxel(glm::vec3(float(x), float(base), float(z)), AIR);
				chunks.placeVoxel(glm::vec3(float(x), float(base), float(z)), GRASS_TOP);
			}
		harness.remeshEditedChunks();
	}
	const visual::RgbaImage afterReset = renderWith({});
	need(afterReset.valid() && baseFrame.valid() && afterReset.pixels == baseFrame.pixels, errors,
		 "epoch reset: no stale item instances survive the world transition");

	need(harness.lastNonFiniteSamples() == 0, errors, "non-finite HDR samples in item frames");
	need(harness.validationErrors() - validationBefore == 0, errors,
		 "validation errors during item rendering checks: " +
			 std::to_string(harness.validationErrors() - validationBefore));

	if (!errors.empty())
	{
		++failures;
		std::cerr << "  FAIL item-rendering-checks:\n";
		for (const std::string &e : errors)
			std::cerr << "    - " << e << "\n";
		fs::create_directories(outDir / "item_rendering_checks");
		std::string report;
		for (const auto &e : errors)
			report += e + "\n";
		writeText(outDir / "item_rendering_checks" / "errors.txt", report);
	}
	else
		std::cout << "  PASS item-rendering-checks (interpolation, culling, atlas reload, cap, epoch reset)\n";
	return failures;
}

int runAoMotionCheck(VisualHarness &harness, const std::vector<SceneSpec> &scenes,
					 const fs::path &outDir)
{
	const SceneSpec *motionScene = nullptr;
	for (const SceneSpec &scene : scenes)
		if (std::string(scene.name) == "noon_terrain")
			motionScene = &scene;
	if (!motionScene)
		return 0;

		std::vector<std::string> errors;
		RgbaImage aoBase, aoMoved, rawBase, rawMoved, dbgBase, dbgMoved;
	try
	{
		harness.beginScene(motionScene->seed);
		SceneRun run{harness, {}, false};
		harness.shader() = ShaderParameters{};
		harness.renderSettings() = RenderSettings{};
		harness.post() = PostProcessSettings{};
		// The AO determinism check compares bit-identical reruns of the same
		// pose - auto exposure would advance the adaptation between frames.
		harness.post().autoExposureEnabled = false;
		harness.post().underwater = motionScene->underwater;
		harness.shader().dayTime = motionScene->dayTime;
		deriveSceneAtmosphere(harness.shader(), harness.renderSettings().maxRenderDistance);
		if (motionScene->spot)
			motionScene->spot(run);
		harness.buildArea(harness.camera().getPosition(), motionScene->areaRadiusChunks);
		if (motionScene->fixture)
			motionScene->fixture(run);
		if (run.worldEdited)
			harness.remeshEditedChunks();

		// Second pose: 0.125 world units strafed along the camera right
		// vector, derived from yaw exactly like Camera::updateCameraVectors.
		const glm::vec3 basePos = harness.camera().getPosition();
		const float yawRad = glm::radians(harness.camera().getYaw());
		const glm::vec3 right(-std::sin(yawRad), 0.0f, std::cos(yawRad));
		const glm::vec3 movedPos = basePos + right * 0.125f;

		// Every pose/state renders twice: the bit-identical guard keeps
		// nondeterminism out of the metric (same contract as the scenes).
		const bool ssaoDefault = harness.post().ssaoEnabled;
		harness.post().ssaoEnabled = true;
		aoBase = harness.renderFrame(motionScene->time, run.mobs);
		const RgbaImage aoBaseRepeat = harness.renderFrame(motionScene->time, run.mobs);
		harness.camera().setPosition(movedPos);
		aoMoved = harness.renderFrame(motionScene->time, run.mobs);
		const RgbaImage aoMovedRepeat = harness.renderFrame(motionScene->time, run.mobs);
		harness.camera().setPosition(basePos);
		harness.post().ssaoEnabled = false;
		rawBase = harness.renderFrame(motionScene->time, run.mobs);
		const RgbaImage rawBaseRepeat = harness.renderFrame(motionScene->time, run.mobs);
		harness.camera().setPosition(movedPos);
		rawMoved = harness.renderFrame(motionScene->time, run.mobs);
		const RgbaImage rawMovedRepeat = harness.renderFrame(motionScene->time, run.mobs);
		harness.camera().setPosition(basePos);
		harness.post().ssaoEnabled = ssaoDefault;

		// Final-AO buffer (debug view isolates the AO term from lighting).
		// The composited comparison below cannot fully separate AO crawling
		// from parallax darkening (AO multiplies the frame and lowers its
		// amplitudes), so this absolute metric on the AO output itself is the
		// targeted crawl measure; the composited ratio stays as a smoke check.
		const int debugViewDefault = harness.post().ssaoDebugView;
		harness.post().ssaoEnabled = true;
		harness.post().ssaoDebugView = 1; // AO (final) grayscale
		dbgBase = harness.renderFrame(motionScene->time, run.mobs);
		const RgbaImage dbgBaseRepeat = harness.renderFrame(motionScene->time, run.mobs);
		harness.camera().setPosition(movedPos);
		dbgMoved = harness.renderFrame(motionScene->time, run.mobs);
		const RgbaImage dbgMovedRepeat = harness.renderFrame(motionScene->time, run.mobs);
		harness.camera().setPosition(basePos);
		harness.post().ssaoDebugView = debugViewDefault;

		need(aoBase.valid() && aoMoved.valid() && rawBase.valid() && rawMoved.valid() &&
				 dbgBase.valid() && dbgMoved.valid(),
			 errors, "render produced an invalid image");
		if (dbgBase.valid() && dbgBaseRepeat.valid() &&
			!std::equal(dbgBase.pixels.begin(), dbgBase.pixels.end(), dbgBaseRepeat.pixels.begin()))
			errors.push_back("AO-debug base pose frames differ (nondeterministic render)");
		if (dbgMoved.valid() && dbgMovedRepeat.valid() &&
			!std::equal(dbgMoved.pixels.begin(), dbgMoved.pixels.end(), dbgMovedRepeat.pixels.begin()))
			errors.push_back("AO-debug moved pose frames differ (nondeterministic render)");
		if (aoBase.valid() && aoBaseRepeat.valid() &&
			!std::equal(aoBase.pixels.begin(), aoBase.pixels.end(), aoBaseRepeat.pixels.begin()))
			errors.push_back("AO-on base pose frames differ (nondeterministic render)");
		if (aoMoved.valid() && aoMovedRepeat.valid() &&
			!std::equal(aoMoved.pixels.begin(), aoMoved.pixels.end(), aoMovedRepeat.pixels.begin()))
			errors.push_back("AO-on moved pose frames differ (nondeterministic render)");
		if (rawBase.valid() && rawBaseRepeat.valid() &&
			!std::equal(rawBase.pixels.begin(), rawBase.pixels.end(), rawBaseRepeat.pixels.begin()))
			errors.push_back("AO-off base pose frames differ (nondeterministic render)");
		if (rawMoved.valid() && rawMovedRepeat.valid() &&
			!std::equal(rawMoved.pixels.begin(), rawMoved.pixels.end(), rawMovedRepeat.pixels.begin()))
			errors.push_back("AO-off moved pose frames differ (nondeterministic render)");

			if (errors.empty())
			{
				const ImageMetrics aoOn = visual::compareImages(aoBase, aoMoved, 20);
				const ImageMetrics aoOff = visual::compareImages(rawBase, rawMoved, 20);
				need(aoOn.comparable() && aoOff.comparable(), errors, "motion frames not comparable");
				if (aoOn.comparable() && aoOff.comparable())
				{
					// Smoke PASS: AO-on composited motion delta stays within
					// the no-AO parallax baseline plus 15% / 1-LSB slack.
					const bool pass = aoOn.meanAbsError <= aoOff.meanAbsError * 1.15 + 1.0 / 255.0;

					// Targeted metrics on the isolated AO buffer (grayscale —
					// red channel), per pixel: a global MAE bound alone can
					// hide a small strongly-unstable region, so also bound
					// the tail (p99) and the fraction of moving pixels.
					std::vector<double> aoDeltas;
					aoDeltas.reserve(dbgBase.pixelCount());
					for (size_t i = 0; i + 3 < dbgBase.pixels.size(); i += 4)
						aoDeltas.push_back(std::abs(double(dbgBase.pixels[i]) - double(dbgMoved.pixels[i])) / 255.0);
					std::sort(aoDeltas.begin(), aoDeltas.end());
					const auto fractionAbove = [&](double threshold255) {
						if (aoDeltas.empty())
							return 0.0;
						const auto it = std::lower_bound(aoDeltas.begin(), aoDeltas.end(), threshold255 / 255.0);
						return double(aoDeltas.end() - it) / double(aoDeltas.size());
					};
					const double aoMean = aoDeltas.empty()
											  ? 0.0
											  : std::accumulate(aoDeltas.begin(), aoDeltas.end(), 0.0) / double(aoDeltas.size());
					const double aoP99 = aoDeltas.empty()
											 ? 0.0
											 : aoDeltas[size_t(0.99 * double(aoDeltas.size() - 1))];
					const double fracAbove10 = fractionAbove(10.0);
					const double fracAbove20 = fractionAbove(20.0);
					const bool dbgPass = aoMean <= 20.0 / 255.0 && aoP99 <= 40.0 / 255.0 && fracAbove20 <= 0.01;

					const double aoOn255 = aoOn.meanAbsError * 255.0;
					const double aoOff255 = aoOff.meanAbsError * 255.0;
					const double ratio =
						aoOff.meanAbsError > 1e-12 ? aoOn.meanAbsError / aoOff.meanAbsError : 0.0;
					std::ostringstream line;
					line << std::fixed << std::setprecision(3);
					line << "[motion] " << motionScene->name << " aoOn=" << aoOn255
						 << "/255 aoOff=" << aoOff255 << "/255 ratio=" << ratio
						 << " aoDebug: mean=" << aoMean * 255.0 << " p99=" << aoP99 * 255.0
						 << " frac>10=" << fracAbove10 * 100.0 << "%"
						 << " frac>20=" << fracAbove20 * 100.0 << "% -> "
						 << (pass && dbgPass ? "PASS" : "FAIL");
					std::cout << line.str() << "\n";
					need(pass, errors, "AO-on motion delta exceeds the no-AO baseline (AO crawling/shimmer)");
					need(dbgPass, errors,
						 "isolated AO buffer motion metrics out of bounds (mean/p99/moving-fraction)");
				}
			}
	}
	catch (const std::exception &e)
	{
		errors.push_back(std::string("exception: ") + e.what());
	}

	if (errors.empty())
		return 0;

	for (const std::string &error : errors)
		std::cerr << "  FAIL ao_motion: " << error << "\n";
	const fs::path checkOut = outDir / "ao_motion";
	visual::writePng((checkOut / "ao_on_base.png").string(), aoBase);
	visual::writePng((checkOut / "ao_on_moved.png").string(), aoMoved);
	visual::writePng((checkOut / "ao_off_base.png").string(), rawBase);
	visual::writePng((checkOut / "ao_off_moved.png").string(), rawMoved);
	std::string report;
	for (const std::string &error : errors)
		report += error + "\n";
	writeText(checkOut / "errors.txt", report);
	return 1;
}


// --- slow-pan temporal capture (issue #143) --------------------------------
// The core acceptance criterion of the spatial-AA pass is "materially less
// stair-stepping/crawling during camera motion", which a still golden cannot
// express. This explicit diagnostic mode renders the aa_silhouette fixture
// through a slow deterministic yaw sweep at the requested resolution with the
// AA pass OFF and ON rendered back-to-back per yaw step (identical camera
// path), and produces:
//   <out>/pan-<height>/fxaa_{off,on}/frame_%03d.png   (every 2nd frame, for
//                                                     side-by-side video)
//   <out>/pan-<height>/summary.txt                    (temporal metrics,
//                                                     per-pass GPU averages,
//                                                     strict-gate verdict)
// Metric: mean |frame-to-frame luma delta|, overall and restricted to an
// edge ROI rebuilt PER TRANSITION as edges(OFF[t-1]) OR edges(OFF[t])
// (4-neighbour luma step > 24/255). The ROI derives ONLY from the FXAA-off
// reference pair so it follows the silhouettes across the pan while keeping
// OFF and ON comparable (they weight identical pixel sets). Crawling lives
// exactly where content is stable but its rasterized edge jumps between
// texel staircases, so AA shows up as a drop in the edge-band number while
// the overall mean confirms no global smoothing regression.
// Gating: in --strict mode the capture FAILS when the edge-band improvement
// is below kMinEdgeGainPct (review P1: an AA that stops improving temporal
// stability must fail the gate, not pass silently). Validation-error count
// and HDR non-finite scans are checked unconditionally. Memory stays O(1)
// frames: only the previous OFF/ON pair is held. Never reads or rewrites
// golden references.
int runPanCapture(VisualHarness &h, uint32_t height, const fs::path &out, bool strict)
{
	constexpr int kFrames = 48;			 // yaw steps per pass (consecutive renders)
	constexpr float kSweepDeg = 6.0f;	 // total yaw sweep across the sequence
	constexpr double kMinEdgeGainPct = 10.0; // --strict gate on edge-band improvement
	const uint32_t width = height * 16 / 9;
	const fs::path base = out / ("pan-" + std::to_string(height));
	fs::create_directories(base);
	const long validationBefore = h.validationErrors();

	// Same world/viewpoint as the aa_silhouette goldens (seed 4217, noon), so
	// the capture and the golden A/B pair show the same staircase + foliage
	// silhouettes. Yaw/pitch base mirrors spotAaSilhouette.
	h.beginScene(4217);
	SceneRun run{h, {}, false};
	h.shader() = ShaderParameters{};
	h.renderSettings() = RenderSettings{};
	h.post() = PostProcessSettings{};
	h.post().autoExposureEnabled = false; // fixed exposure: temporal deltas come from geometry only
	h.shader().dayTime = 0.5f;
	deriveSceneAtmosphere(h.shader(), h.renderSettings().maxRenderDistance);
	spotAaSilhouette(run);
	h.buildArea(h.camera().getPosition(), 8);
	fixtureAaSilhouette(run);
	h.remeshEditedChunks();

	// Issue #160: four deterministic mobs on the flattened pad at medium/far
	// ranges (16-52 m in front of the camera, offset off the staircase
	// diagonal, feet on the pad plane). A 64-px skin is only a few pixels tall
	// at the far end — exactly where the old nearest-only mip-0 path crawled —
	// so the temporal metrics now also measure entity texel stability.
	const float padTop = float(run.anchor.y) + 1.f;
	const glm::vec3 eye = h.camera().getPosition();
	constexpr float kDiag = 0.70710678f; // |cos/sin(-135 deg)| in XZ
	std::vector<entities::MobRenderState> panMobs;
	{
		const float alongs[entities::kMobSpeciesCount] = {16.f, 26.f, 36.f, 52.f};
		const float laterals[entities::kMobSpeciesCount] = {2.f, -1.5f, 1.f, 0.f};
		for (size_t k = 0; k < entities::kMobSpeciesCount; ++k)
		{
			const glm::vec3 feet(eye.x - kDiag * alongs[k] + kDiag * laterals[k], padTop,
								eye.z - kDiag * alongs[k] - kDiag * laterals[k]);
			panMobs.push_back(
				{entities::MobSpecies(k), feet, 25.f * float(k), 0.f, 0.f, 0.f, 0.f});
		}
	}

	const float baseYaw = h.camera().getYaw();
	const float pitch = -4.0f;
	auto yawAt = [&](int i) {
		const float t = kFrames > 1 ? float(i) / float(kFrames - 1) : 0.0f;
		return baseYaw + kSweepDeg * (t - 0.5f); // sweep centered on the golden viewpoint
	};

	const auto lumaAtPx = [](const std::vector<uint8_t> &px, size_t i) {
		return (px[i] * 299 + px[i + 1] * 587 + px[i + 2] * 114) / 1000;
	};

	// Edge ROI for one transition: 4-neighbour luma step > 24/255 on EITHER
	// reference (OFF) frame of the pair. Rebuilt per transition.
	size_t maskCount = 0;
	std::vector<uint8_t> edgeMask;
	auto buildEdgeMask = [&](const visual::RgbaImage &a, const visual::RgbaImage &b) {
		edgeMask.assign(size_t(a.width) * a.height, 0);
		maskCount = 0;
		auto mark = [&](const visual::RgbaImage &f) {
			for (uint32_t y = 1; y + 1 < f.height; ++y)
				for (uint32_t x = 1; x + 1 < f.width; ++x)
				{
					const size_t p = size_t(y) * f.width + x;
					if (edgeMask[p])
						continue;
					const size_t i = p * 4;
					const int c = lumaAtPx(f.pixels, i);
					if (std::abs(c - lumaAtPx(f.pixels, i - 4)) > 24 ||
						std::abs(c - lumaAtPx(f.pixels, i + 4)) > 24 ||
						std::abs(c - lumaAtPx(f.pixels, i - size_t(f.width) * 4)) > 24 ||
						std::abs(c - lumaAtPx(f.pixels, i + size_t(f.width) * 4)) > 24)
					{
						edgeMask[p] = 1;
						++maskCount;
					}
				}
		};
		mark(a);
		mark(b);
	};

	struct PassAccum
	{
		double sumAll = 0.0, sumEdge = 0.0;
		double aaMs = 0.0, compositeMs = 0.0, postMs = 0.0;
		double mobMs = 0.0; // color + 3 cascade shadow passes (issue #160 evidence)
	};
	PassAccum offAcc, onAcc;
	double maskPixelsTotal = 0.0; // Σ_t maskCount_t — shared ROI denominator
	long long nonFinite = 0;
	size_t transitions = 0;
	visual::RgbaImage prevOff, prevOn;
	bool havePrev = false;

	for (int i = 0; i < kFrames; ++i)
	{
		h.camera().setYawPitch(yawAt(i), pitch);
		h.setFrameSlot(uint32_t(i) & 1u);

		// Back-to-back OFF/ON renders per yaw step: no temporal renderer state
		// is involved (manual exposure, pinned time), so interleaving keeps the
		// two sequences pixel-comparable while the edge ROI is built from the
		// OFF pair alone below.
		h.post().fxaaEnabled = false;
		visual::RgbaImage off = h.renderFrame(13.0f, panMobs);
		nonFinite += h.lastNonFiniteSamples();
		const GpuFrameSample &offGpu = h.gpuSample();
		const auto gpuMs = [&](const GpuFrameSample &g, GpuPass p) {
			return g.present[size_t(p)] ? g.ms[size_t(p)] : 0.0f;
		};
		const auto mobGpuMs = [&](const GpuFrameSample &g) {
			double sum = gpuMs(g, GpuPass::Mobs);
			for (int c = 0; c < 3; ++c)
				sum += gpuMs(g, GpuPass(uint32_t(GpuPass::MobShadow0) + c));
			return sum;
		};
		offAcc.compositeMs += gpuMs(offGpu, GpuPass::Composite);
		offAcc.postMs += gpuMs(offGpu, GpuPass::Post);
		offAcc.mobMs += mobGpuMs(offGpu);

		h.post().fxaaEnabled = true;
		visual::RgbaImage on = h.renderFrame(13.0f, panMobs);
		nonFinite += h.lastNonFiniteSamples();
		const GpuFrameSample &onGpu = h.gpuSample();
		onAcc.aaMs += gpuMs(onGpu, GpuPass::SpatialAA);
		onAcc.compositeMs += gpuMs(onGpu, GpuPass::Composite);
		onAcc.postMs += gpuMs(onGpu, GpuPass::Post);
		onAcc.mobMs += mobGpuMs(onGpu);

		if (havePrev)
		{
			buildEdgeMask(prevOff, off);
			maskPixelsTotal += double(maskCount);
			const size_t pxCount = size_t(off.width) * off.height;
			for (size_t p = 0; p < pxCount; ++p)
			{
				const int dOff = std::abs(lumaAtPx(prevOff.pixels, p * 4) - lumaAtPx(off.pixels, p * 4));
				const int dOn = std::abs(lumaAtPx(prevOn.pixels, p * 4) - lumaAtPx(on.pixels, p * 4));
				offAcc.sumAll += double(dOff);
				onAcc.sumAll += double(dOn);
				if (edgeMask[p])
				{
					offAcc.sumEdge += double(dOff);
					onAcc.sumEdge += double(dOn);
				}
			}
			++transitions;
		}
		if (i % 2 == 0)
		{
			char name[32];
			const fs::path offDir = base / "fxaa_off";
			const fs::path onDir = base / "fxaa_on";
			fs::create_directories(offDir);
			fs::create_directories(onDir);
			std::snprintf(name, sizeof(name), "frame_%03d.png", i / 2);
			visual::writePng((offDir / name).string(), off);
			visual::writePng((onDir / name).string(), on);
		}
		prevOff = std::move(off);
		prevOn = std::move(on);
		havePrev = true;
	}

	const double pxTotal = double(transitions) * double(size_t(width) * height);
	const double offAll = offAcc.sumAll / pxTotal;
	const double onAll = onAcc.sumAll / pxTotal;
	const double offEdge = offAcc.sumEdge / maskPixelsTotal;
	const double onEdge = onAcc.sumEdge / maskPixelsTotal;
	const double allGain = 100.0 * (1.0 - onAll / offAll);
	const double edgeGain = 100.0 * (1.0 - onEdge / offEdge);

	const uint32_t timed = uint32_t(kFrames);
	std::ostringstream report;
	report << "slow-pan capture (issue #143): " << width << "x" << height
		   << ", " << kFrames << " yaw steps, sweep " << kSweepDeg
		   << " deg, seed 4217 (aa_silhouette viewpoint), " << panMobs.size()
		   << " mobs at 16-52 m for entity texel stability (issue #160)\n";
	report << "fxaa_off: mean inter-frame luma delta all=" << offAll
		   << "/255 edge-band=" << offEdge
		   << "/255 | GPU ms: composite=" << offAcc.compositeMs / timed
		   << " aa=" << offAcc.aaMs / timed << " post=" << offAcc.postMs / timed
		   << " mobs=" << offAcc.mobMs / timed << "\n";
	report << "fxaa_on: mean inter-frame luma delta all=" << onAll
		   << "/255 edge-band=" << onEdge
		   << "/255 | GPU ms: composite=" << onAcc.compositeMs / timed
		   << " aa=" << onAcc.aaMs / timed << " post=" << onAcc.postMs / timed
		   << " mobs=" << onAcc.mobMs / timed << "\n";
	report << "FXAA on vs off: overall temporal delta " << allGain << "% lower, "
		   << "edge-band temporal delta " << edgeGain << "% lower\n";

	int result = 0;
	if (h.validationErrors() != validationBefore)
	{
		report << "FAIL: " << h.validationErrors() - validationBefore
			   << " new Vulkan validation error(s) during the capture\n";
		result = 1;
	}
	if (nonFinite > 0)
	{
		report << "FAIL: " << nonFinite << " non-finite (NaN/Inf) HDR sample(s)\n";
		result = 1;
	}
	if (strict && result == 0 && edgeGain < kMinEdgeGainPct)
	{
		report << "FAIL strict gate: FXAA edge-band temporal improvement "
			   << edgeGain << "% is below the required " << kMinEdgeGainPct << "%\n";
		result = 1;
	}
	if (strict && result == 0)
		report << "strict gate PASSED (edge-band improvement >= " << kMinEdgeGainPct << "%)\n";

	const std::string text = report.str();
	std::cout << text;
	std::ofstream(base / "summary.txt") << text;
	return result;
}

// Explicit diagnostic mode: never reads or rewrites golden references.
int runWaterAudit(VisualHarness &h, const fs::path &out) {
    fs::create_directories(out);
    h.beginScene(4217);
    h.camera().setPosition({20.f, 108.f, 0.f});
    h.camera().setYawPitch(180.f, -12.f);
    h.buildArea(h.camera().getPosition(), 4);
    buildAuditLake(h);
    h.remeshEditedChunks();
    int errors = 0;
    const long baseline = h.validationErrors();
    // Pin the deterministic manual-exposure path (issue #140): temporal
    // adaptation would desimplify the identical-frame determinism guard and
    // pollute the SSR on/off deltas. GPU costs are exposure-independent.
    h.post().autoExposureEnabled = false;
    // Optional surface-term diagnostics over the same poses: FT_VOX_WATER_DEBUG
    // = 1 wave normal / 2 optical distance / 3 Fresnel / 4 SSR confidence.
    if (const char *waterDbg = std::getenv("FT_VOX_WATER_DEBUG"))
        h.shader().waterDebugView = float(std::atoi(waterDbg));
    // Three interleaved sweeps (ascending / descending / ascending preset
    // order) average out GPU clock ramp and thermal drift that biased a
    // single ordered pass; the published number is the median sweep mean.
    auto medianOf3 = [](double a, double b, double c) {
        return a + b + c - std::max(a, std::max(b, c)) - std::min(a, std::min(b, c));
    };
    const int sweepOrder[3][4] = {{0, 1, 2, 3}, {3, 2, 1, 0}, {0, 1, 2, 3}};
    double sweepWater[3][4] = {};
    double sweepFrame[3][4] = {};
    double sweepPass[3][4][size_t(GpuPass::Count)] = {};
    int sweepSamples[3][4] = {};
    for (int sweep = 0; sweep < 3; ++sweep)
        for (int position = 0; position < 4; ++position) {
            const int tier = sweepOrder[sweep][position];
            h.post().applyPreset(static_cast<GraphicsQualityPreset>(tier));
            h.post().autoExposureEnabled = false; // applyPreset re-enables it; keep the audit deterministic
            h.renderer().applyShadowMapSize(h.post().shadowMapSize);
            h.shader().dayTime = 0.35f;
            deriveSceneAtmosphere(h.shader(), h.renderSettings().maxRenderDistance);
            double water = 0, frame = 0;
            double passMs[size_t(GpuPass::Count)] = {};
            int samples = 0;
            for (int i = 0; i < 12; ++i) {
                const auto img = h.renderFrame(11.f, {});
                if (!img.valid() || h.lastNonFiniteSamples()) ++errors;
                if (sweep == 2 && i == 11 &&
                    !visual::writePng((out / ("tier_" + std::to_string(tier) + ".png")).string(), img))
                    ++errors;
                const auto &gpu = h.gpuSample();
                if (i >= 4 && gpu.present[size_t(GpuPass::Water)] && gpu.present[size_t(GpuPass::Frame)]) {
                    water += gpu.ms[size_t(GpuPass::Water)]; frame += gpu.ms[size_t(GpuPass::Frame)]; ++samples;
                    for (size_t p = 0; p < size_t(GpuPass::Count); ++p)
                        if (gpu.present[p]) passMs[p] += gpu.ms[p];
                }
            }
            if (samples == 0) ++errors;
            sweepWater[sweep][tier] = water / std::max(samples, 1);
            sweepFrame[sweep][tier] = frame / std::max(samples, 1);
            for (size_t p = 0; p < size_t(GpuPass::Count); ++p)
                sweepPass[sweep][tier][p] = passMs[p] / std::max(samples, 1);
            sweepSamples[sweep][tier] = samples;
        }
    std::ostringstream report;
    report << "tier,width,height,water_ms,frame_ms,shadow_ms,opaque_ms,sky_ms,ssao_ms,post_ms,samples\n";
    for (int tier = 0; tier < 4; ++tier) {
        std::cout << "tier " << tier << " sweep means (ms): water "
                  << sweepWater[0][tier] << '/' << sweepWater[1][tier] << '/' << sweepWater[2][tier]
                  << ", frame " << sweepFrame[0][tier] << '/' << sweepFrame[1][tier] << '/'
                  << sweepFrame[2][tier] << '\n';
        const int totalSamples = sweepSamples[0][tier] + sweepSamples[1][tier] + sweepSamples[2][tier];
        auto medianPass = [&](size_t p) {
            return medianOf3(sweepPass[0][tier][p], sweepPass[1][tier][p], sweepPass[2][tier][p]);
        };
        report << tier << ',' << h.extent().width << ',' << h.extent().height << ','
               << medianOf3(sweepWater[0][tier], sweepWater[1][tier], sweepWater[2][tier]) << ','
               << medianOf3(sweepFrame[0][tier], sweepFrame[1][tier], sweepFrame[2][tier]) << ','
               << medianPass(size_t(GpuPass::Shadow)) << ','
               << medianPass(size_t(GpuPass::Opaque)) << ','
               << medianPass(size_t(GpuPass::Sky)) << ','
               << medianPass(size_t(GpuPass::Ssao)) << ','
               << medianPass(size_t(GpuPass::Post)) << ','
               << totalSamples << '\n';
    }
    // Isolate SSR from the High+ floor caustics.
    h.post().underwaterCaustics = false;
    h.post().qualityPreset = GraphicsQualityPreset::Medium;
    const auto skyOnly = h.renderFrame(11.f, {});
    h.post().qualityPreset = GraphicsQualityPreset::High;
    const auto ssr = h.renderFrame(11.f, {});
    const auto repeated = h.renderFrame(11.f, {});
    if (ssr.pixels != repeated.pixels) { ++errors; std::cerr << "SSR is not deterministic\n"; }
    h.post().qualityPreset = GraphicsQualityPreset::Low;
    const auto unshadowed = h.renderFrame(11.f, {});
    const auto shadowDelta = visual::compareImages(skyOnly, unshadowed, 2);
    if (shadowDelta.hotPixels < 10) { ++errors; std::cerr << "Water shadows did not change scene pixels\n"; }
    h.post().qualityPreset = GraphicsQualityPreset::High;
    auto delta = visual::compareImages(ssr, skyOnly, 2);
    if (delta.hotPixels < 10) { ++errors; std::cerr << "SSR did not change scene pixels\n"; }
    visual::writePng((out / "ssr_difference.png").string(), visual::makeDiffImage(ssr, skyOnly));

    // Temporal stability probe: freeze time so wave animation cannot mask
    // crawling, strafe the camera 0.125 world units and measure the frame
    // pair with SSR (High) and without (Medium; water shadows stay on in
    // both, so SSR is the only difference). The SSR-off pair is the
    // parallax baseline — mirrored views legitimately move more than the
    // direct view under the same strafe. Repeated at wave strength 0.25;
    // the gating probe below covers the 0.45 extreme.
    const float defaultWaveStrength = h.shader().waterWaveStrength;
    const glm::vec3 anchorPos = h.camera().getPosition();
    const float anchorYaw = glm::radians(h.camera().getYaw());
    const glm::vec3 strafedPos =
        anchorPos + glm::vec3(-std::sin(anchorYaw), 0.0f, std::cos(anchorYaw)) * 0.125f;
    auto frozenStrafeDelta = [&](bool ssrOn, float waveStrength) {
        h.shader().waterWaveStrength = waveStrength;
        h.post().qualityPreset = ssrOn ? GraphicsQualityPreset::High : GraphicsQualityPreset::Medium;
        const auto anchor = h.renderFrame(11.f, {});
        const auto anchorRepeat = h.renderFrame(11.f, {});
        h.camera().setPosition(strafedPos);
        const auto strafed = h.renderFrame(11.f, {});
        h.camera().setPosition(anchorPos);
        if (!anchor.valid() || !strafed.valid() || anchorRepeat.pixels != anchor.pixels ||
            h.lastNonFiniteSamples())
            ++errors;
        return visual::compareImages(strafed, anchor, 8);
    };
    auto stabilityCheck = [&](const char *label, const auto &on, const auto &off) {
        if (!on.comparable() || !off.comparable())
        {
            ++errors;
            std::cerr << label << ": stability frames incomparable\n";
            return;
        }
        std::cout << "stability " << label << ": on mean=" << on.meanAbsError
                  << " hot=" << on.hotPixelRatio << " | off mean=" << off.meanAbsError
                  << " hot=" << off.hotPixelRatio << '\n';
        // Measured SSR-on overhead on the reference GPU is ~1.5% hot / 0.0015
        // mean over the SSR-off baseline; the bounds keep a ~3x margin while
        // still catching explosive crawling or shimmer.
        if (on.hotPixelRatio > off.hotPixelRatio + 0.05 ||
            on.meanAbsError > off.meanAbsError + 0.006)
        {
            ++errors;
            std::cerr << label << ": SSR unstable under frozen-time strafe\n";
        }
    };
    const auto onDefault = frozenStrafeDelta(true, defaultWaveStrength);
    const auto offDefault = frozenStrafeDelta(false, defaultWaveStrength);
    const auto onHighWave = frozenStrafeDelta(true, 0.25f);
    const auto offHighWave = frozenStrafeDelta(false, 0.25f);
    stabilityCheck("wave_default", onDefault, offDefault);
    stabilityCheck("wave_0.25", onHighWave, offHighWave);

    // Gating regression probe: with wave strength well above the default
    // (the slider reaches 0.5), a top face must keep both its scene
    // reflection and its shadow reception — gating on the wave-animated
    // shading normal would silently drop SSR and CSM reception across much
    // of the surface.
    h.shader().waterWaveStrength = 0.45f;
    h.post().qualityPreset = GraphicsQualityPreset::Low;
    const auto highWaveUnshadowed = h.renderFrame(11.f, {});
    h.post().qualityPreset = GraphicsQualityPreset::Medium;
    const auto highWaveSky = h.renderFrame(11.f, {});
    h.post().qualityPreset = GraphicsQualityPreset::High;
    const auto highWaveSsr = h.renderFrame(11.f, {});
    h.shader().waterWaveStrength = defaultWaveStrength;
    h.post().qualityPreset = GraphicsQualityPreset::High;
    const auto ssrWaveDelta = visual::compareImages(highWaveSsr, highWaveSky, 2);
    const auto shadowWaveDelta = visual::compareImages(highWaveSky, highWaveUnshadowed, 2);
    std::cout << "wave 0.45 deltas (hot pixels): ssr " << ssrWaveDelta.hotPixels << " vs default "
              << delta.hotPixels << " | shadows " << shadowWaveDelta.hotPixels << " vs default "
              << shadowDelta.hotPixels << '\n';
    // Reference margins (RTX 4070 Ti, 1080p, measured): with geometric
    // gating the wave-0.45 SSR delta keeps ~61% of the default-wave delta
    // (the rest is legitimate wave-tilt fade) while shading-normal gating
    // collapses it to ~15% — the SSR leg is the primary detector at a 40%
    // threshold. The shadow leg is a safety net for shadow-reception
    // collapse and is not confounded by wave tilt (fixed ~90% of default).
    if ((ssrWaveDelta.comparable() && delta.comparable() &&
         double(ssrWaveDelta.hotPixels) < double(delta.hotPixels) * 0.4) ||
        (shadowWaveDelta.comparable() && shadowDelta.comparable() &&
         double(shadowWaveDelta.hotPixels) < double(shadowDelta.hotPixels) * 0.5))
    {
        ++errors;
        std::cerr << "water SSR or shadow contribution collapses at wave strength 0.45 (gating must use the geometric normal)\n";
    }
    visual::writePng((out / "ssr_wave045_difference.png").string(),
                     visual::makeDiffImage(highWaveSsr, highWaveSky));

    h.post().underwaterCaustics = true;
    const char *names[] = {"lake", "river_edge", "bridge", "shore", "foreground", "sunset", "moon", "surface_crossing", "kelp"};
    for (int scene = 0; scene < 9; ++scene) {
        h.shader().dayTime = scene == 5 ? 0.77f : scene == 6 ? 0.0f : 0.35f;
        deriveSceneAtmosphere(h.shader(), h.renderSettings().maxRenderDistance);
        for (int i = 0; i < 12; ++i) {
            float y = scene == 7 ? 104.5f + float(i - 6) * 0.15f : scene == 8 ? 102.f : 108.f;
            float x = scene == 2 ? 5.f : scene == 3 ? 0.f : 20.f;
            float z = scene == 1 ? 12.f : scene == 4 ? -6.f : 0.f;
            h.camera().setPosition({x, y, z + float(i) * 0.06f});
            h.camera().setYawPitch(180.f + float(i) * 0.15f, scene == 8 ? -20.f : -12.f);
            h.post().underwater = y < 105.f;
            const auto img = h.renderFrame(11.f + float(i) / 30.f, {});
            if (!img.valid() || h.lastNonFiniteSamples()) ++errors;
            if (!visual::writePng((out / (std::string(names[scene]) + "_" + std::to_string(i) + ".png")).string(), img)) ++errors;
        }
    }
    // Underwater composite cost per quality tier (issue #144): fixed pose
    // fully below the lake surface, same three interleaved sweeps and
    // median-of-sweep-means methodology as the tier table above. The nested
    // Composite pass is recorded next to Post so the underwater path cost
    // is reported separately from the water pass.
    h.camera().setPosition({20.f, 102.f, 0.f});
    h.camera().setYawPitch(180.f, -12.f);
    h.post().underwater = true;
    h.post().underwaterSurfaceY = 105.f; // lake water tops at y = 104
    h.shader().dayTime = 0.35f;
    deriveSceneAtmosphere(h.shader(), h.renderSettings().maxRenderDistance);
    double sweepPost[3][4] = {};
    double sweepComposite[3][4] = {};
    int sweepUnderwaterSamples[3][4] = {};
    for (int sweep = 0; sweep < 3; ++sweep)
        for (int position = 0; position < 4; ++position) {
            const int tier = sweepOrder[sweep][position];
            h.post().applyPreset(static_cast<GraphicsQualityPreset>(tier));
            h.post().autoExposureEnabled = false; // applyPreset re-enables it; keep the audit deterministic
            h.renderer().applyShadowMapSize(h.post().shadowMapSize);
            double post = 0, composite = 0;
            int samples = 0;
            for (int i = 0; i < 12; ++i) {
                const auto img = h.renderFrame(11.f, {});
                if (!img.valid() || h.lastNonFiniteSamples()) ++errors;
                if (sweep == 2 && tier == 2 && i == 11 &&
                    !visual::writePng((out / "underwater_tier_2.png").string(), img))
                    ++errors;
                const auto &gpu = h.gpuSample();
                if (i >= 4 && gpu.present[size_t(GpuPass::Post)] &&
                    gpu.present[size_t(GpuPass::Composite)] && gpu.present[size_t(GpuPass::Frame)]) {
                    post += gpu.ms[size_t(GpuPass::Post)]; composite += gpu.ms[size_t(GpuPass::Composite)]; ++samples;
                }
            }
            if (samples == 0) ++errors;
            sweepPost[sweep][tier] = post / std::max(samples, 1);
            sweepComposite[sweep][tier] = composite / std::max(samples, 1);
            sweepUnderwaterSamples[sweep][tier] = samples;
        }
    std::ostringstream underwaterReport;
    underwaterReport << "tier,width,height,post_ms,composite_ms,samples\n";
    for (int tier = 0; tier < 4; ++tier) {
        const double medianPost = medianOf3(sweepPost[0][tier], sweepPost[1][tier], sweepPost[2][tier]);
        const double medianComposite =
            medianOf3(sweepComposite[0][tier], sweepComposite[1][tier], sweepComposite[2][tier]);
        const int totalSamples = sweepUnderwaterSamples[0][tier] + sweepUnderwaterSamples[1][tier] +
                                 sweepUnderwaterSamples[2][tier];
        std::cout << "underwater tier " << tier << " median (ms): post " << medianPost
                  << ", composite " << medianComposite << '\n';
        underwaterReport << tier << ',' << h.extent().width << ',' << h.extent().height << ','
                         << medianPost << ',' << medianComposite << ',' << totalSamples << '\n';
    }
    // underwater.csv is written while the underwater state is still set; the
    // flag is restored right after because every earlier audit section runs
    // above water.
    writeText(out / "underwater.csv", underwaterReport.str());
    h.post().underwater = false;
    if (h.validationErrors() != baseline) ++errors;
    writeText(out / "timings.csv", report.str());
    std::cout << report.str() << "water audit errors=" << errors << '\n';
    return errors ? 1 : 0;
}

// Temporal auto-exposure adaptation check (issue #140). GPU-exercised: drives
// the production metering + exposure_adapt passes over many consecutive
// frames in a sealed dark room and validates the CPU debug readout
// (WorldRenderer::exposureReadout, copied from the frame slot's SSBO during
// recordExposure after the slot's fence was waited).
//
// The render path performs no per-frame readback: each sample refreshes the
// debug readout explicitly after the (synchronous) render, so it observes
// exactly the state the sampled frame produced.
// ---------------------------------------------------------------------------
// Underwater optical-path check (issue #144 review): two poses in the same
// open-water column, both looking up at the surface, differing ONLY in depth
// below it. With the water-distance fix the extinction path ends at the
// surface plane, so the near-surface view must stay far clearer than the
// deep one — the flat-tint or full-scene-distance models cannot produce this.
int runUnderwaterOpticsCheck(VisualHarness &harness)
{
	std::vector<std::string> errors;
	const float kTime = 11.0f;

	harness.beginScene(4217);
	harness.shader() = ShaderParameters{};
	harness.renderSettings() = RenderSettings{};
	harness.post() = PostProcessSettings{};
	harness.post().autoExposureEnabled = false; // deterministic manual exposure
	harness.shader().dayTime = 0.5f;
	deriveSceneAtmosphere(harness.shader(), harness.renderSettings().maxRenderDistance);
	harness.shader().fogStart = 20.f;
	harness.shader().fogEnd = 70.f;
	harness.post().underwater = true;

	const glm::ivec2 col = findDeepWaterColumn(harness.terrain(), 40);
	harness.camera().setPosition(glm::vec3(float(col.x), float(TerrainGenerator::SEA_LEVEL) - 4.f, float(col.y)));
	harness.camera().setYawPitch(180.f, 30.f);
	harness.buildArea(harness.camera().getPosition(), 4);
	harness.renderFrame(kTime, {}); // warmup + harness surface scan
	const float surfaceY = harness.post().underwaterSurfaceY;
	need(surfaceY < 1e8, errors, "water surface scan failed (sentinel)");

	const auto poseStats = [&](float depthBelowSurface) {
		harness.camera().setPosition(glm::vec3(float(col.x), surfaceY - depthBelowSurface, float(col.y)));
		harness.camera().setYawPitch(180.f, 30.f);
		const RgbaImage img = harness.renderFrame(kTime, {});
		need(img.valid() && harness.lastNonFiniteSamples() == 0, errors,
			 "non-finite or invalid underwater frame at depth " + std::to_string(depthBelowSurface));
		return rowStats(img, 0, img.height);
	};
	const RegionStats nearSurface = poseStats(0.75f);
	const RegionStats deepWater = poseStats(8.0f);

	// Less attenuation near the surface (luma): with the surface-plane
	// extinction the path of an upward view ray ends at the boundary, so the
	// deep view looks at the same underside through much more water and must
	// stay measurably dimmer. (The former blue-shift proxy saturated once the
	// extinction stopped running the full scene distance: both views end on
	// the boundary tint, so the luma clarity gap is the physical signal.)
	need(nearSurface.meanLuma > deepWater.meanLuma + 4.0, errors,
		 "near-surface view not clearer than deep view (near luma " + std::to_string(nearSurface.meanLuma) +
			 " vs deep " + std::to_string(deepWater.meanLuma) + ")");

	for (const std::string &e : errors)
		std::cerr << "  FAIL underwater-optics: " << e << std::endl;
	if (errors.empty())
		std::cout << "  underwater-optics OK (near luma " << nearSurface.meanLuma << " vs deep "
				  << deepWater.meanLuma << ")" << std::endl;
	return errors.empty() ? 0 : 1;
}

// Underwater + auto-exposure integration (issue #144 review): the metering
// pass reads the raw HDR before composite, so the medium must not feed back
// into its own exposure. Static deep-water scene, auto exposure on: the
// adapted exposure must stay finite and bounded while the medium stays
// visibly in effect (no runaway darkening -> brighter exposure loop).
int runUnderwaterAutoExposureCheck(VisualHarness &harness)
{
	std::vector<std::string> errors;
	const float kTime = 11.0f;

	harness.beginScene(4217);
	harness.shader() = ShaderParameters{};
	harness.renderSettings() = RenderSettings{};
	harness.post() = PostProcessSettings{}; // auto exposure on by default
	harness.shader().dayTime = 0.5f;
	deriveSceneAtmosphere(harness.shader(), harness.renderSettings().maxRenderDistance);
	harness.shader().fogStart = 20.f;
	harness.shader().fogEnd = 70.f;
	harness.post().underwater = true;

	const glm::ivec2 col = findDeepWaterColumn(harness.terrain(), 40);
	harness.camera().setPosition(glm::vec3(float(col.x), float(TerrainGenerator::SEA_LEVEL) - 6.f, float(col.y)));
	harness.camera().setYawPitch(180.f, 20.f);
	harness.buildArea(harness.camera().getPosition(), 4);

	float minAdapted = std::numeric_limits<float>::max();
	float maxAdapted = 0.f;
	for (int i = 0; i < 40; ++i)
	{
		harness.renderer().setFrameDt(1.f / 60.f);
		const RgbaImage img = harness.renderFrame(kTime, {});
		need(img.valid() && harness.lastNonFiniteSamples() == 0, errors,
			 "non-finite or invalid frame " + std::to_string(i) + " (underwater + auto exposure)");
		harness.refreshExposureReadout();
		const float adapted = harness.renderer().exposureReadout().adaptedExposure;
		need(std::isfinite(adapted) && adapted > 0.f && adapted < 64.f, errors,
			 "adapted exposure out of sane band at frame " + std::to_string(i) + " ("
				 + std::to_string(adapted) + ")");
		minAdapted = std::min(minAdapted, adapted);
		maxAdapted = std::max(maxAdapted, adapted);
	}
	// Converged, no oscillation runaway: last-frame spread stays tight.
	need(maxAdapted / std::max(minAdapted, 1e-4f) < 4.0f, errors,
		 "adapted exposure swung too far across the sequence (ratio "
			 + std::to_string(maxAdapted / std::max(minAdapted, 1e-4f)) + ")");

	const RgbaImage finalImg = harness.renderFrame(kTime, {});
	const RegionStats all = rowStats(finalImg, 0, finalImg.height);
	need(all.meanB > all.meanR, errors, "underwater medium not visible under auto exposure (not blue-shifted)");
	need(all.meanLuma > 2.0 && all.meanLuma < 200.0, errors,
		 "final underwater luma out of range under auto exposure (mean luma " + std::to_string(all.meanLuma) + ")");

	for (const std::string &e : errors)
		std::cerr << "  FAIL underwater-exposure: " << e << std::endl;
	if (errors.empty())
		std::cout << "  underwater-exposure OK (adapted exposure " << minAdapted << ".." << maxAdapted
				  << ", final luma " << all.meanLuma << ")" << std::endl;
	return errors.empty() ? 0 : 1;
}

// God-ray sun alignment (issue #158): the CPU-side sun projection feeding the
// god-ray pass must follow the negative-height scene viewport convention
// (ndc.y = +1 is framebuffer row 0), via screenspace::ndcToFramebufferUv.
// Reuses the sunset setup with the camera pitched down so the projected sun
// sits clearly off the vertical center, renders god rays on/off, and verifies
// on the positive luma delta that the ray energy converges around the
// projected sun rather than around its vertical mirror - the exact position
// the old `ndc.y * 0.5 + 0.5` mapping produced. Also pins the off-frame
// gating: with the sun behind the camera the pass must be bit-identical to
// disabled rays. Purely numeric - no golden references involved. Fails under
// the old mapping; artifacts in <out>/godray_alignment.
int runGodRayAlignmentCheck(VisualHarness &harness, const std::vector<SceneSpec> &scenes,
                            const fs::path &outDir)
{
    const SceneSpec *sunset = nullptr;
    for (const SceneSpec &scene : scenes)
        if (std::string(scene.name) == "sunset")
            sunset = &scene;
    if (!sunset)
        return 0;

    std::vector<std::string> errors;
    const float kTime = sunset->time;
    RgbaImage raysOn[2], raysOff[2];
    glm::vec2 sunUv{0.5f}, mirrorUv{0.5f};
    int variantCount = 0;

    try
    {
        harness.beginScene(sunset->seed);
        SceneRun run{harness, {}, false};
        harness.shader() = ShaderParameters{};
        harness.renderSettings() = RenderSettings{};
        harness.post() = PostProcessSettings{};
        harness.post().autoExposureEnabled = false; // deterministic manual exposure
		harness.shader().dayTime = sunset->dayTime;
		deriveSceneAtmosphere(harness.shader(), harness.renderSettings().maxRenderDistance);
		sunset->spot(run);
		harness.post().legacyRadialRays = true; // #158 radial comparison only
		// Elevated open-sky vantage replacing the forest-floored golden
		// viewpoint: from y=200 the sky around the sun is unoccluded in the
		// god-ray source MRT, and pitching down 16 deg pushes the low sunset
		// sun (elevation ~2.6 deg) to uv y ~0.30 — far from its vertical
		// mirror, which the old mapping aimed the rays at.
		harness.camera().setPosition(harness.camera().getPosition() + glm::vec3(0.f, 130.f, 0.f));
		harness.camera().setYawPitch(180.f, -16.f);
		harness.shader().fogStart = 300.f;
		harness.shader().fogEnd = 900.f;
		harness.buildArea(harness.camera().getPosition(), sunset->areaRadiusChunks);

        // The same projection WorldRenderer::updateFrameUBO packs for this
        // frame (VisualHarness::renderFrame uses computeCameraFarPlane and
        // raw extent dimensions as the aspect inputs).
        const VkExtent2D extent = harness.extent();
        const float farPlane = computeCameraFarPlane(harness.renderSettings().maxRenderDistance);
        const glm::mat4 projection = harness.camera().getProjectionMatrix(
            float(extent.width), float(extent.height), farPlane);
        const glm::vec4 sunClip = projection * harness.camera().getViewMatrix() *
                                  glm::vec4(harness.camera().getPosition() +
                                                harness.shader().sunDirection * 500.f,
                                            1.f);
        need(sunClip.w > 0.f, errors, "sun behind the camera in the alignment setup");
        if (sunClip.w <= 0.f)
        {
            for (const std::string &e : errors)
                std::cerr << "  FAIL godray-alignment: " << e << std::endl;
            return 1;
        }
        sunUv = screenspace::ndcToFramebufferUv(glm::vec2(sunClip) / sunClip.w);
        mirrorUv = {sunUv.x, 1.f - sunUv.y};
        // The discriminator needs a clearly off-center sun; otherwise the
        // mirrored candidate collapses onto the true position.
        need(std::abs(mirrorUv.y - sunUv.y) > 0.25f && std::abs(sunUv.x - 0.5f) < 0.45f &&
                 sunUv.x > 0.05f && sunUv.x < 0.95f && sunUv.y > 0.05f && sunUv.y < 0.95f,
             errors, "test setup: sun not clearly off-center (uv " + std::to_string(sunUv.x) + ", " +
                         std::to_string(sunUv.y) + ")");
        std::cout << "[godray-alignment] projected sun uv (" << sunUv.x << ", " << sunUv.y
                  << "), mirrored candidate (" << mirrorUv.x << ", " << mirrorUv.y << ")" << std::endl;

        // Delta measurement on the composited LDR frames (fixed exposure +
        // pinned animation time): w = max(0, luma(on) - luma(off)) isolates
        // the ray contribution per pixel.
        const auto measure = [&](bool depthOcclusion, const char *label) {
            harness.post().godRaysDepthOcclusion = depthOcclusion;
            harness.post().godRaysEnabled = true;
            const RgbaImage on = harness.renderFrame(kTime, {});
            const RgbaImage onRepeat = harness.renderFrame(kTime, {});
            harness.post().godRaysEnabled = false;
            const RgbaImage off = harness.renderFrame(kTime, {});
            harness.post().godRaysEnabled = true;

            need(on.valid() && off.valid(), errors, std::string(label) + ": invalid render");
            need(harness.lastNonFiniteSamples() == 0, errors,
                 std::string(label) + ": non-finite HDR samples");
            need(on.pixels == onRepeat.pixels, errors, std::string(label) + ": nondeterministic render");
            if (!on.valid() || !off.valid())
                return;
            if (variantCount < 2)
            {
                raysOn[variantCount] = on;
                raysOff[variantCount] = off;
            }
            ++variantCount;

            const size_t pxCount = size_t(on.width) * on.height;
            std::vector<double> weights(pxCount, 0.0);
            double weightSum = 0.0;
            long long energized = 0;
            for (size_t p = 0; p < pxCount; ++p)
            {
                const size_t i = p * 4;
                const double delta =
                    (0.2126 * on.pixels[i] + 0.7152 * on.pixels[i + 1] + 0.0722 * on.pixels[i + 2]) -
                    (0.2126 * off.pixels[i] + 0.7152 * off.pixels[i + 1] + 0.0722 * off.pixels[i + 2]);
                if (delta <= 0.0)
                    continue;
                weights[p] = delta;
                weightSum += delta;
                if (delta > 4.0)
                    ++energized;
            }
            // Vacuity guard: the rays must visibly change the frame before any
            // centroid/band claim is meaningful.
            need(weightSum > 0.0 && energized > static_cast<long long>(pxCount / 200), errors,
                 std::string(label) + ": god-ray contribution too small to measure (energized pixels " +
                     std::to_string(energized) + ")");
            if (weightSum <= 0.0)
                return;

            // Energy-weighted centroid of the ray contribution must sit closer
            // to the projected sun than to its vertical mirror.
            double wx = 0.0, wy = 0.0;
            for (size_t p = 0; p < pxCount; ++p)
            {
                wx += weights[p] * double(p % on.width);
                wy += weights[p] * double(p / on.width);
            }
            const glm::vec2 centroidUv(float(wx / weightSum / double(on.width)),
                                       float(wy / weightSum / double(on.height)));
            const float dSun = glm::distance(centroidUv, sunUv);
            const float dMirror = glm::distance(centroidUv, mirrorUv);
            std::cout << "[godray-alignment] " << label << ": centroid (" << centroidUv.x << ", "
                      << centroidUv.y << ") dSun=" << dSun << " dMirror=" << dMirror << std::endl;
            need(dSun < dMirror, errors,
                 std::string(label) +
                     ": ray energy converges closer to the mirrored sun than to the projected sun "
                     "(viewport-convention regression)");
            need(dSun < 0.30f, errors,
                 std::string(label) + ": ray centroid too far from the projected sun (dSun " +
                     std::to_string(dSun) + ")");

            // Independent signal: the horizontal band at the sun's height must
            // hold clearly more ray energy than the band at the mirrored
            // height (the old mapping inverted this).
            const auto bandEnergy = [&](float vCenter) {
                const int yCenter = int(vCenter * float(on.height));
                const uint32_t y0 = uint32_t(std::max(0, yCenter - int(on.height) * 5 / 100));
                const uint32_t y1 = uint32_t(std::min(int(on.height), yCenter + int(on.height) * 5 / 100));
                double sum = 0.0;
                for (uint32_t y = y0; y < y1; ++y)
                    for (uint32_t x = 0; x < on.width; ++x)
                        sum += weights[size_t(y) * on.width + x];
                return sum;
            };
            const double sunBand = bandEnergy(sunUv.y);
            const double mirrorBand = bandEnergy(mirrorUv.y);
            need(sunBand > mirrorBand * 1.2, errors,
                 std::string(label) + ": mirrored sun band holds more ray energy than the sun band (sun " +
                     std::to_string(sunBand) + " vs mirror " + std::to_string(mirrorBand) + ")");
        };
        measure(true, "depth_occlusion");
        measure(false, "no_depth_occlusion");

        // Off-frame gating (issue #158 acceptance): camera turned away from
        // the sun - sun behind the camera - sunVisibility must stay 0 and the
        // pass must produce bit-identical output to disabled rays.
        harness.post().godRaysDepthOcclusion = true;
        harness.camera().setYawPitch(0.f, -24.f); // sunDir.x < 0: sun fully behind
        harness.post().godRaysEnabled = true;
        const RgbaImage awayOn = harness.renderFrame(kTime, {});
        harness.post().godRaysEnabled = false;
        const RgbaImage awayOff = harness.renderFrame(kTime, {});
        harness.post().godRaysEnabled = true;
        harness.camera().setYawPitch(180.f, -24.f);
        need(awayOn.valid() && awayOff.valid(), errors, "away-gating: invalid render");
        need(awayOn.pixels == awayOff.pixels, errors,
             "away-gating: rays produced for an off-frame sun (visibility gating regression)");

        // Production shafts use the shadow map even when the solar disk leaves
        // the frame. Sweep the right boundary with a fixed, elevated observer.
        // Synthetic operating point: fogDensity = 2.0 (~33x derived) isolates
        // shaft contribution in the 4x diagnostic view; fxaaEnabled is restored
        // after the probe.
        const bool savedFxaa = harness.post().fxaaEnabled;
        harness.post().legacyRadialRays = false;
        harness.post().atmosphereDebug = 2;
        harness.post().fxaaEnabled = false;
        harness.shader().dayTime = 0.32f;
        deriveSceneAtmosphere(harness.shader(), harness.renderSettings().maxRenderDistance);
        harness.shader().fogDensity = 2.f;
        const glm::vec3 sun = harness.shader().sunDirection;
        const auto dir = outDir / "shaft_sweep";
        fs::create_directories(dir);
        bool crossed = false;
        double previous = 0.0;
        for (int step = 0; step <= 16; ++step)
        {
            harness.camera().setYawPitch(glm::degrees(std::atan2(sun.z, sun.x)) + 42.f + step * 2.f, 0.f);
            const glm::vec4 clip = projection * harness.camera().getViewMatrix() * glm::vec4(sun, 0.f);
            const bool outside = std::abs(clip.x) > clip.w;
            const auto frame = harness.renderFrame(kTime, {});
            need(frame.valid() && !harness.lastNonFiniteSamples(), errors, "invalid shaft sweep frame");
            if (!frame.valid()) break;
            double energy = 0.0;
            for (size_t i = 0; i < frame.pixels.size(); i += 4) energy += frame.pixels[i];
            need(energy > 0.0, errors, "outdoor shafts vanished during rotation");
            if (previous > 0.0 && outside && !crossed)
            {
                need(energy > previous * 0.65 && energy < previous * 1.35, errors,
                     "shaft energy jumped at viewport boundary");
                crossed = true;
            }
            if (step == 0) need(!outside, errors, "shaft sweep must begin inside frame");
            previous = energy;
            need(visual::writePng((dir / (std::to_string(step) + ".png")).string(), frame),
                 errors, "save shaft sweep");
        }
        need(crossed, errors, "shaft sweep never crossed viewport boundary");

        // A floating roof lies above the horizontal measurement ray. It
        // changes CSM visibility along that ray without shortening its depth
        // or covering the observer. Compare a small central patch.
        const glm::ivec3 eye(glm::floor(harness.camera().getPosition()));
        harness.camera().setYawPitch(-25.f, 0.f);
        const auto centerEnergy = [&](const char *name) {
            const auto frame = harness.renderFrame(kTime, {});
            need(frame.valid() && !harness.lastNonFiniteSamples(), errors, "invalid volume probe");
            if (!frame.valid()) return 0;
            need(visual::writePng((dir / name).string(), frame), errors, "save volume probe");
            int sum = 0;
            for (int y = -4; y <= 4; ++y)
                for (int x = -4; x <= 4; ++x)
                    sum += frame.pixels[4 * ((frame.height / 2 + y) * frame.width + frame.width / 2 + x)];
            return sum;
        };
        const int clear = centerEnergy("open.png");
        for (int x = 16; x <= 68; ++x)
            for (int z = -24; z <= 8; ++z)
                harness.chunks().placeVoxel(glm::vec3(eye + glm::ivec3(x, 10, z)), STONE);
        harness.remeshEditedChunks();
        const int shaded = centerEnergy("shaded.png");
        std::cout << "[shafts] open/shaded center energy " << clear << "/" << shaded << std::endl;
        need(clear > 0 && shaded < clear * 0.9, errors, "overhead caster must attenuate shaft energy");

        // Translation stability check (P2-3): small camera translations under
        // the overhead caster must not cause frame-to-frame shaft flicker.
        {
            const glm::vec3 basePos = harness.camera().getPosition();
            double prevEnergy = 0.0;
            double maxRelDelta = 0.0;
            for (int step = 0; step < 5; ++step)
            {
                harness.camera().setPosition(basePos + glm::vec3(0.f, 0.f, step * 0.25f));
                const auto f = harness.renderFrame(kTime, {});
                need(f.valid() && !harness.lastNonFiniteSamples(), errors, "invalid stability frame");
                if (!f.valid()) break;
                double e = 0.0;
                for (size_t i = 0; i < f.pixels.size(); i += 4) e += f.pixels[i];
                if (step > 0 && prevEnergy > 0.0)
                    maxRelDelta = std::max(maxRelDelta, std::abs(e - prevEnergy) / prevEnergy);
                prevEnergy = e;
            }
            harness.camera().setPosition(basePos);
            std::cout << "[shafts] translation stability maxRelDelta=" << maxRelDelta << std::endl;
            need(maxRelDelta < 0.08, errors, "shaft energy flickered under camera translation");
        }

        harness.post().underwater = true;
        need(centerEnergy("submerged.png") == 0, errors, "water camera must suppress shafts");
        harness.post().underwater = false;
        harness.post().atmosphereDebug = 0;
        harness.post().fxaaEnabled = savedFxaa;

        // Regional contrast & biome/chunk-boundary continuity check (P2-C):
        // Exercises the full live path: WorldChunk::biomeTypes ->
        // RenderWorldBridge::sampleEnvironment -> atmosphere::applyEnvironment
        // -> FrameUBO -> GPU composite/sky.
        {
            const glm::vec3 savedPos = harness.camera().getPosition();
            harness.camera().setYawPitch(120.f, -8.f);
            harness.shader().dayTime = 0.5f;
            harness.shader().automaticAtmosphere = true;
            deriveSceneAtmosphere(harness.shader(), harness.renderSettings().maxRenderDistance);

            auto bandRB = [](const RgbaImage &img) {
                double sumR = 0.0, sumB = 0.0;
                const uint32_t y0 = img.height / 3u;
                const uint32_t y1 = (img.height * 2u) / 3u;
                const double count = double(std::max<uint32_t>(1u, (y1 - y0) * img.width));
                for (uint32_t y = y0; y < y1; ++y)
                    for (uint32_t x = 0; x < img.width; ++x)
                    {
                        const size_t idx = 4 * (size_t(y) * img.width + x);
                        sumR += img.pixels[idx + 0];
                        sumB += img.pixels[idx + 2];
                    }
                return (sumR - sumB) / count;
            };

            const auto chunks = harness.chunks().activeChunksSnapshot();
            std::vector<std::array<BiomeType, CHUNK_SIZE * CHUNK_SIZE>> savedBiomes;
            savedBiomes.reserve(chunks.size());
            for (Chunk *c : chunks)
                savedBiomes.push_back(c->worldChunk()->biomeTypes());

            for (Chunk *c : chunks)
                c->worldChunk()->ensureColumnStorage()->biomeTypes.fill(BIOME_GLACIER);
            const auto coldFrame = harness.renderFrame(kTime, {});

            for (Chunk *c : chunks)
                c->worldChunk()->ensureColumnStorage()->biomeTypes.fill(BIOME_DESERT);
            const auto warmFrame = harness.renderFrame(kTime, {});

            need(coldFrame.valid() && warmFrame.valid() && !harness.lastNonFiniteSamples(),
                 errors, "invalid regional contrast frame");
            if (coldFrame.valid() && warmFrame.valid())
            {
                const double coldRB = bandRB(coldFrame);
                const double warmRB = bandRB(warmFrame);
                std::cout << "[atmosphere] regional horizon R-B glacier=" << coldRB
                          << " desert=" << warmRB << std::endl;
                need(warmRB > coldRB + 8.0, errors,
                     "regional atmosphere must distinguish cold and warm horizons");
            }

            // Paint a sharp glacier/desert biome split along a chunk boundary
            // and step the camera across it: the spatial environment kernel
            // must produce a smooth, seam-free frame-to-frame transition.
            const float seamX = float(int(std::floor(savedPos.x / 16.f)) * 16);
            for (Chunk *c : chunks)
                c->worldChunk()->ensureColumnStorage()->biomeTypes.fill(
                    c->getPosition().x < seamX ? BIOME_GLACIER : BIOME_DESERT);
            RgbaImage prevFrame;
            double maxStepDiff = 0.0;
            for (int s = -2; s <= 2; ++s)
            {
                const glm::vec3 p(seamX + s * 0.5f, savedPos.y, savedPos.z);
                harness.camera().setPosition(p);
                const auto f = harness.renderFrame(kTime, {});
                need(f.valid() && !harness.lastNonFiniteSamples(), errors, "invalid seam continuity frame");
                if (f.valid() && prevFrame.valid() && f.pixels.size() == prevFrame.pixels.size())
                {
                    double diff = 0.0;
                    const size_t n = f.pixels.size() / 4;
                    for (size_t i = 0; i < n; ++i)
                        for (int ch = 0; ch < 3; ++ch)
                            diff += std::abs(int(f.pixels[i * 4 + ch]) - int(prevFrame.pixels[i * 4 + ch]));
                    maxStepDiff = std::max(maxStepDiff, diff / double(n * 3));
                }
                prevFrame = f;
            }
            for (size_t i = 0; i < chunks.size(); ++i)
                chunks[i]->worldChunk()->ensureColumnStorage()->biomeTypes = savedBiomes[i];
            harness.camera().setPosition(savedPos);
            std::cout << "[atmosphere] biome/chunk-boundary continuity maxStepDiff=" << maxStepDiff << "/255" << std::endl;
            need(maxStepDiff < 6.0, errors, "fog discontinuity detected across biome/chunk boundary");
        }
    }
    catch (const std::exception &e)
    {
        errors.push_back(std::string("exception: ") + e.what());
    }

    if (!errors.empty())
    {
        // Failure artifacts: raw on/off frames plus a marked delta image
        // (grayscale ray contribution; green = projected sun, red = mirrored
        // candidate).
        const fs::path checkOut = outDir / "godray_alignment";
        fs::create_directories(checkOut);
        const char *labels[2] = {"depth_occlusion", "no_depth_occlusion"};
        const auto put = [&](RgbaImage &img, int x, int y, uint8_t r, uint8_t g, uint8_t b) {
            if (x < 0 || y < 0 || x >= int(img.width) || y >= int(img.height))
                return;
            uint8_t *px = &img.pixels[(size_t(y) * img.width + x) * 4];
            px[0] = r;
            px[1] = g;
            px[2] = b;
            px[3] = 255;
        };
        const auto marker = [&](RgbaImage &img, const glm::vec2 &uv, uint8_t r, uint8_t g, uint8_t b) {
            const int cx = int(uv.x * float(img.width)), cy = int(uv.y * float(img.height));
            for (int d = -5; d <= 5; ++d)
            {
                put(img, cx + d, cy, r, g, b);
                put(img, cx, cy + d, r, g, b);
            }
        };
        for (int v = 0; v < 2 && v < variantCount; ++v)
        {
            visual::writePng((checkOut / (std::string(labels[v]) + "_rays_on.png")).string(), raysOn[v]);
            visual::writePng((checkOut / (std::string(labels[v]) + "_rays_off.png")).string(), raysOff[v]);
            RgbaImage marked = raysOn[v];
            double maxW = 0.0;
            for (size_t p = 0; p + 3 < marked.pixels.size() && p + 3 < raysOff[v].pixels.size(); p += 4)
            {
                const double delta = double(raysOn[v].pixels[p + 1]) - double(raysOff[v].pixels[p + 1]);
                maxW = std::max(maxW, delta);
            }
            for (size_t p = 0; p + 3 < marked.pixels.size() && p + 3 < raysOff[v].pixels.size(); p += 4)
            {
                const double delta = double(raysOn[v].pixels[p + 1]) - double(raysOff[v].pixels[p + 1]);
                const uint8_t w = uint8_t(std::min(255.0, std::max(0.0, delta) / std::max(maxW, 1.0) * 255.0));
                marked.pixels[p] = w;
                marked.pixels[p + 1] = w;
                marked.pixels[p + 2] = w;
                marked.pixels[p + 3] = 255;
            }
            marker(marked, sunUv, 0, 255, 0);
            marker(marked, mirrorUv, 255, 0, 0);
            visual::writePng((checkOut / (std::string(labels[v]) + "_delta_marked.png")).string(), marked);
        }
        for (const std::string &e : errors)
            std::cerr << "  FAIL godray-alignment: " << e << std::endl;
        return 1;
    }
    std::cout << "  godray-alignment OK (ray energy centered on the projected sun, occlusion on/off,"
                 " off-frame gating intact)" << std::endl;
    return 0;
}

// Water surface-term diagnostics (water surface rework): renders the audit lake
// through the water pass's dedicated diagnostic views and checks the surface
// terms numerically, per the acceptance criteria:
//   view 1 — wave normal: top faces must encode a mostly-up normal (world
//            anchored, fragment-level) with bounded local gradients, proving
//            continuity across greedy rectangles (a seam would show as long
//            straight discontinuity lines).
//   view 2 — optical path (green channel): must grow from the steep
//            near field toward the far/grazing field (distance-based
//            absorption input) and stay finite.
//   view 3 — Fresnel: must stay small in the steep near field and grow
//            toward grazing (monotone, bounded).
// Debug values travel the normal post chain (fixed manual exposure, ACES,
// sRGB, mild grade/grain/vignette), so all checks are directional with
// margins; bands are restricted to the central columns to avoid the vignette.
int runWaterSurfaceTermsCheck(VisualHarness &harness)
{
	std::vector<std::string> errors;
	const float kTime = 11.0f;

	harness.beginScene(4217);
	harness.shader() = ShaderParameters{};
	harness.renderSettings() = RenderSettings{};
	harness.post() = PostProcessSettings{};
	harness.post().autoExposureEnabled = false; // fixed chain for directional checks
	harness.shader().dayTime = 0.35f;
	deriveSceneAtmosphere(harness.shader(), harness.renderSettings().maxRenderDistance);
	harness.shader().fogStart = 300.f;
	harness.shader().fogEnd = 900.f;
	harness.camera().setPosition({20.f, 108.f, 0.f});
	harness.camera().setYawPitch(180.f, -12.f);
	harness.buildArea(harness.camera().getPosition(), 4);
	buildAuditLake(harness);
	harness.remeshEditedChunks();

	// Central water columns: rows 60-90% are open water at this pose; central
	// columns avoid the vignette corners and the wall/tree silhouettes.
	auto waterBand = [&](const RgbaImage &img, int pct0, int pct1) {
		RegionStats s;
		long long count = 0;
		for (uint32_t y = uint32_t(img.height * pct0 / 100); y < uint32_t(img.height * pct1 / 100); ++y)
			for (uint32_t x = img.width * 3 / 10; x < img.width * 7 / 10; ++x)
			{
				const uint8_t *p = &img.pixels[(size_t(y) * img.width + x) * 4];
				s.meanLuma += 0.2126 * p[0] + 0.7152 * p[1] + 0.0722 * p[2];
				s.meanR += p[0];
				s.meanG += p[1];
				s.meanB += p[2];
				++count;
			}
		if (count)
		{
			s.meanLuma /= count;
			s.meanR /= count;
			s.meanG /= count;
			s.meanB /= count;
		}
		return s;
	};

	// --- view 1: wave normal -------------------------------------------------
	harness.shader().waterDebugView = 1.0f;
	const RgbaImage normals = harness.renderFrame(kTime, {});
	need(normals.valid() && harness.lastNonFiniteSamples() == 0, errors, "normal view invalid/non-finite");
	if (normals.valid())
	{
		const RegionStats up = waterBand(normals, 60, 90);
		need(up.meanG > up.meanR + 6.0 && up.meanG > up.meanB + 6.0, errors,
			 "wave-normal view does not read as mostly-up on top faces "
			 "(rgb " + std::to_string(up.meanR) + "/" + std::to_string(up.meanG) + "/" + std::to_string(up.meanB) + ")");
		// Continuity: mean |adjacent-pixel luma delta| stays small inside the
		// open-water band; mesh-rectangle seams would spike one direction.
		auto gradient = [&](const RgbaImage &img, int pct0, int pct1, bool horizontal) {
			double sum = 0.0;
			long long count = 0;
			const uint32_t y0 = uint32_t(img.height * pct0 / 100), y1 = uint32_t(img.height * pct1 / 100);
			const uint32_t x0 = img.width * 3 / 10, x1 = img.width * 7 / 10;
			for (uint32_t y = y0; y < y1; ++y)
				for (uint32_t x = x0; x + 1 < x1; ++x)
				{
					const size_t i = (size_t(y) * img.width + x) * 4;
					const size_t j = horizontal ? i + 4 : i + size_t(img.width) * 4;
					const int d = std::abs(int(img.pixels[i + 1]) - int(img.pixels[j + 1])); // green = ny
					sum += double(d);
					++count;
				}
			return count ? sum / double(count) : 0.0;
		};
		const double gradX = gradient(normals, 60, 90, true);
		const double gradY = gradient(normals, 60, 89, false);
		need(gradX < 10.0 && gradY < 10.0, errors,
			 "wave-normal field not continuous (mean gradient x " + std::to_string(gradX) + " y " +
				 std::to_string(gradY) + ", want < 10)");
	}

	// --- view 2: optical path (green channel) --------------------------------
	harness.shader().waterDebugView = 2.0f;
	const RgbaImage optical = harness.renderFrame(kTime, {});
	need(optical.valid() && harness.lastNonFiniteSamples() == 0, errors, "optical view invalid/non-finite");
	if (optical.valid())
	{
		const RegionStats nearField = waterBand(optical, 85, 95); // steep view, short path
		const RegionStats farField = waterBand(optical, 55, 65);  // toward grazing, long path
		need(nearField.meanG > 0.0, errors, "optical path collapsed to zero in the near field");
		need(farField.meanG >= nearField.meanG - 1.0, errors,
			 "optical path not monotone toward grazing (near " + std::to_string(nearField.meanG) +
				 " vs far " + std::to_string(farField.meanG) + ")");
	}

	// The same six-block column seen from either side of raw depth 0.999
	// must retain its optical length. Sample the center of the flat shelf.
	const auto shadedPost = harness.post();
	harness.post().ssaoEnabled = false;
	harness.post().godRaysEnabled = false;
	harness.post().bloomEnabled = false;
	harness.post().fxaaEnabled = false;
	auto flightColumn = [&](float altitude) {
		// Compensate for the camera's one-degree pitch limit so both
		// samples target the same uncluttered shelf column.
		harness.camera().setPosition({12.5f + altitude * std::tan(glm::radians(1.f)), 105.f + altitude, -8.5f});
		harness.camera().setYawPitch(180.f, -89.f);
		const auto frame = harness.renderFrame(kTime, {});
		if (!frame.valid() || harness.lastNonFiniteSamples() != 0) return -1;
		return int(frame.pixels[(size_t(frame.height / 2) * frame.width + frame.width / 2) * 4 + 1]);
	};
	const int low = flightColumn(40.f);
	const int high = flightColumn(120.f);
	harness.post() = shadedPost;
	need(low > 0 && high > 0 && std::abs(low - high) < 6, errors,
		 "flight changed optical thickness (" + std::to_string(low) + " vs " + std::to_string(high) + ")");
	harness.camera().setPosition({20.f, 108.f, 0.f});
	harness.camera().setYawPitch(180.f, -12.f);

	// --- view 3: Fresnel -----------------------------------------------------
	harness.shader().waterDebugView = 3.0f;
	const RgbaImage fres = harness.renderFrame(kTime, {});
	need(fres.valid() && harness.lastNonFiniteSamples() == 0, errors, "fresnel view invalid/non-finite");
	if (fres.valid())
	{
		const RegionStats nearField = waterBand(fres, 85, 95);
		const RegionStats farField = waterBand(fres, 55, 65);
		// Grazing raises Fresnel by orders of magnitude; the steep near field
		// sits near F0 and must stay visibly darker than the far field.
		need(nearField.meanLuma < farField.meanLuma + 1.0, errors,
			 "Fresnel not monotone toward grazing (near " + std::to_string(nearField.meanLuma) +
				 " vs far " + std::to_string(farField.meanLuma) + ")");
		need(nearField.meanLuma < 120.0, errors,
			 "Fresnel far too high in the steep near field (luma " +
				 std::to_string(nearField.meanLuma) + ")");
	}
	harness.shader().waterDebugView = 0.0f;

	// Flat waves make distortion exactly zero. Even at silhouettes the
	// nominal refraction path must match an explicit zero strength.
	harness.shader().waterWaveStrength = 0.f;
	harness.shader().waterRefraction = 0.f;
	const auto flat = harness.renderFrame(kTime, {});
	harness.shader().waterRefraction = 0.1f;
	need(flat.valid() && flat.pixels == harness.renderFrame(kTime, {}).pixels, errors,
		 "zero distortion altered a lake silhouette");
	harness.post().qualityPreset = GraphicsQualityPreset::High;
	harness.post().underwaterCaustics = false;
	harness.camera().setPosition({12.5f, 108.f, -8.5f});
	harness.camera().setYawPitch(180.f, -80.f);
	const auto aboveOff = harness.renderFrame(kTime, {});
	harness.post().underwaterCaustics = true;
	const auto aboveOn = harness.renderFrame(kTime, {});
	need(aboveOn.valid() && !harness.lastNonFiniteSamples() &&
		 visual::compareImages(aboveOff, aboveOn, 1).hotPixels > 10, errors,
		 "normal-gated caustics missing through surface");
	harness.camera().setPosition({12.5f, 102.f, -8.5f});
	harness.camera().setYawPitch(180.f, -80.f);
	harness.post().underwater = true;
	harness.post().qualityPreset = GraphicsQualityPreset::High;
	harness.post().fxaaEnabled = false;
	harness.post().underwaterCaustics = false;
	const auto plain = harness.renderFrame(kTime, {});
	harness.post().underwaterCaustics = true;
	const auto floor = harness.renderFrame(kTime, {});
	need(floor.valid() && !harness.lastNonFiniteSamples() &&
		 visual::compareImages(plain, floor, 1).hotPixels > 10, errors,
		 "normal-gated caustics missing on submerged floor");

	const auto originalExtent = harness.extent();
	const auto pipelines = harness.renderer().scenePipelineGeneration();
	harness.resizeOutput({1, 1});
	harness.post().underwaterCaustics = false;
	const auto noCaustic = harness.renderFrame(kTime, {});
	harness.post().underwaterCaustics = true;
	const auto degenerate = harness.renderFrame(kTime, {});
	need(degenerate.valid() && !harness.lastNonFiniteSamples() &&
		 noCaustic.pixels == degenerate.pixels, errors, "caustics leaked through a missing depth derivative");
	harness.resizeOutput(originalExtent);
	need(pipelines > 0 && harness.renderer().scenePipelineGeneration() == pipelines, errors,
		 "extent-only resize rebuilt scene pipelines");

	// Isolate the middle of a submerged vertical wall from its floor and
	// silhouette. Only the caustic term varies between the two frames.
	for (int z = -12; z <= -5; ++z)
		for (int y = 99; y <= 104; ++y)
		{
			harness.chunks().placeVoxel({13, y, z}, AIR);
			harness.chunks().placeVoxel({13, y, z}, STONE);
		}
	harness.remeshEditedChunks();
	harness.camera().setPosition({18.f, 102.f, -8.5f});
	harness.camera().setYawPitch(180.f, 0.f);
	harness.post().underwaterCaustics = false;
	const auto wallOff = harness.renderFrame(kTime, {});
	harness.post().underwaterCaustics = true;
	const auto wallOn = harness.renderFrame(kTime, {});
	int wallDelta = 0;
	for (unsigned y = wallOn.height / 2 - 8; y <= wallOn.height / 2 + 8; ++y)
		for (unsigned x = wallOn.width / 2 - 8; x <= wallOn.width / 2 + 8; ++x)
		{
			const auto i = 4 * (size_t(y) * wallOn.width + x);
			wallDelta = std::max(wallDelta, std::abs(int(wallOn.pixels[i]) - int(wallOff.pixels[i])));
		}
	std::cout << "[caustics] wall max red delta " << wallDelta << std::endl;
	need(wallOn.valid() && !harness.lastNonFiniteSamples() && wallDelta <= 1, errors,
		 "caustics leaked onto a vertical wall");

	// Follow actual SSR/refraction branches through the production water
	// pipeline. The HDR marker identifies water independently of tonemapping.
	for (const auto extent : {originalExtent, VkExtent2D{641, 359}})
	{
		harness.resizeOutput(extent);
		harness.post().underwater = false;
		harness.shader().waterWaveStrength = 0.25f;
		harness.shader().waterRefraction = 0.1f;
		harness.camera().setPosition({20.f, 108.f, 0.f});
		harness.camera().setYawPitch(180.f, -12.f);
		for (int mode : {5, 6, 7})
		{
			harness.shader().waterDebugView = float(mode);
			const auto image = harness.renderFrame(kTime, {});
			const auto counts = harness.waterDiagnostics();
			std::cout << "[water footprints] " << extent.width << "x" << extent.height << " mode "
					  << mode << " counts " << counts[0] << "/" << counts[1] << "/" << counts[2] << std::endl;
			need(image.valid() && !harness.lastNonFiniteSamples() &&
				 counts[0] && counts[1] && (mode == 6 || counts[2]), errors,
				 "water footprint fixture did not exercise a required branch");
		}
	}
	harness.resizeOutput(originalExtent);

	// --- underside transmitted-sky direction ---------------------------------
	// Camera just below the surface, underwater composite OFF so the raw
	// water-pass output is inspected directly: the boundary background is
	// analyticSkyRadiance of the OUTGOING direction (-V, camera -> surface ->
	// outside). Regression guard for the sign — with the wrong sign every
	// upward ray samples the sub-horizon half of the gradient (h clamps to 0
	// -> pure horizon radiance), so the near-zenith and grazing views return
	// the SAME color, while the correct sign returns the ~2.6x darker zenith
	// radiance (luma ~0.23) for the steep view and the bright horizon
	// radiance (~0.60) for the grazing view.
	{
		harness.beginScene(4217);
		harness.shader() = ShaderParameters{};
		harness.renderSettings() = RenderSettings{};
		harness.post() = PostProcessSettings{};
		harness.post().autoExposureEnabled = false;
		harness.post().underwater = false; // inspect the raw transmitted term
		harness.shader().dayTime = 0.5f;   // noon: maximum zenith/horizon separation
		deriveSceneAtmosphere(harness.shader(), harness.renderSettings().maxRenderDistance);
		harness.shader().fogStart = 300.f;
		harness.shader().fogEnd = 900.f;
		const glm::ivec2 col = findDeepWaterColumn(harness.terrain(), 40);
		const glm::vec3 eye(float(col.x), float(TerrainGenerator::SEA_LEVEL) - 1.2f, float(col.y));
		harness.buildArea(eye, 4); // world must exist or the check measures bare sky
		// Band mean restricted to sky-transmitted pixels (B well above R):
		// excludes kelp silhouettes, whose position differs between the two
		// pitches and would pollute a plain mean.
		const auto undersideStats = [&](float pitchDegrees) {
			harness.camera().setPosition(eye);
			harness.camera().setYawPitch(180.f, pitchDegrees);
			const RgbaImage img = harness.renderFrame(kTime, {});
			need(img.valid() && harness.lastNonFiniteSamples() == 0, errors,
				 "underside sky view invalid/non-finite at pitch " + std::to_string(pitchDegrees));
			RegionStats s;
			long long count = 0, blue = 0;
			for (uint32_t y = uint32_t(img.height * 40 / 100); y < uint32_t(img.height * 60 / 100); ++y)
				for (uint32_t x = img.width * 3 / 10; x < img.width * 7 / 10; ++x)
				{
					const uint8_t *p = &img.pixels[(size_t(y) * img.width + x) * 4];
					++count;
					if (p[2] <= p[0] + 20)
						continue; // kelp / structure, not transmitted sky
					++blue;
					s.meanLuma += 0.2126 * p[0] + 0.7152 * p[1] + 0.0722 * p[2];
					s.meanR += p[0];
					s.meanG += p[1];
					s.meanB += p[2];
				}
			need(count > 0 && blue > count * 3 / 10, errors,
				 "underside sky view: too few transmitted-sky pixels at pitch " +
					 std::to_string(pitchDegrees));
			if (blue)
			{
				s.meanLuma /= blue;
				s.meanR /= blue;
				s.meanG /= blue;
				s.meanB /= blue;
			}
			return s;
		};
		const auto undersideImg = [&](float pitchDegrees) {
			harness.camera().setPosition(eye);
			harness.camera().setYawPitch(180.f, pitchDegrees);
			return harness.renderFrame(kTime, {});
		};
		visual::writePng((fs::path("build/qa-sign") / "us_zenith.png").string(), undersideImg(50.f));
		visual::writePng((fs::path("build/qa-sign") / "us_horizon.png").string(), undersideImg(8.f));
		const RegionStats zenithView = undersideStats(50.f);
		const RegionStats horizonView = undersideStats(8.f);
		need(horizonView.meanLuma > zenithView.meanLuma + 15.0, errors,
			 "underside transmitted sky not direction-dependent (zenith luma " +
				 std::to_string(zenithView.meanLuma) + " vs horizon luma " +
				 std::to_string(horizonView.meanLuma) +
				 " — the outgoing sky direction looks inverted)");
	}

	for (const std::string &e : errors)
		std::cerr << "  FAIL water-surface-terms: " << e << std::endl;
	if (errors.empty())
		std::cout << "  water-surface-terms OK (normals/up-gradient continuity, monotone optical path, "
					 "monotone Fresnel, underside sky direction)" << std::endl;
	return errors.empty() ? 0 : 1;
}

int runAdaptationCheck(VisualHarness &harness)
{
	std::vector<std::string> errors;
	const float kTime = 3.0f; // pinned animation time — fully static scene

	harness.beginScene(9001);
	harness.shader() = ShaderParameters{};
	harness.renderSettings() = RenderSettings{};
	harness.post() = PostProcessSettings{}; // auto exposure on (defaults)
	harness.shader().dayTime = 0.25f;		// irrelevant inside the sealed room
	deriveSceneAtmosphere(harness.shader(), harness.renderSettings().maxRenderDistance);

	// cave_emissive positioning, no light sources: the meter sits far below
	// middle grey, so exposure must climb toward the max-EV clamp.
	const glm::vec3 anchor = findCaveAnchor(harness.terrain());
	harness.camera().setPosition(anchor + glm::vec3(-3.2f, 1.5f, -3.2f));
	harness.camera().setYawPitch(45.f, -12.f);
	harness.buildArea(harness.camera().getPosition(), 3);
	carveCaveRoom(harness.chunks(), anchor);
	harness.remeshEditedChunks();

	// One rendered frame = one adaptation step at the given dt. The submit
	// is synchronous, so an on-demand refresh afterwards observes exactly
	// THIS frame's state (renderExposure performs no per-frame readback).
	const auto step = [&](float dt) {
		harness.renderer().setFrameDt(dt);
		harness.renderFrame(kTime, {});
		harness.refreshExposureReadout();
		return harness.renderer().exposureReadout();
	};

	// Rising-edge re-seed (PostStack::recordExposure: seed on
	// useAuto && !m_lastAutoEnabled, and the adapt pass is skipped entirely
	// while auto is off): one manual frame re-arms the edge, the next auto
	// frame seeds the adaptation from the manual exposure.
	harness.post().autoExposureEnabled = false;
	step(1.f / 60.f); // discarded manual frame
	harness.post().autoExposureEnabled = true;
	step(1.f / 60.f); // seed frame: adaptation starts from the manual exposure

	if (harness.lastNonFiniteSamples() > 0)
		errors.push_back("non-finite HDR samples in the dark-room frames");

	// --- Monotonic approach, no overshoot (40 observed states, ~1.3 s) ---
	std::vector<float> adaptedLog;
	float targetExposure = 0.0f;
	for (int i = 0; i < 40; ++i)
	{
		const auto s = step(1.f / 30.f);
		adaptedLog.push_back(std::log2(std::max(s.adaptedExposure, 1e-6f)));
		targetExposure = s.targetExposure;
	}
	const float targetLog = std::log2(std::max(targetExposure, 1e-6f));
	for (size_t i = 1; i < adaptedLog.size(); ++i)
	{
		if (adaptedLog[i] < adaptedLog[i - 1] - 1e-5f)
		{
			errors.push_back("adapted exposure is not monotonic toward the target (sample " +
							 std::to_string(i) + ")");
			break;
		}
	}
	if (targetLog < adaptedLog.back() - 1e-3f)
		errors.push_back("adapted exposure overshot the target (adapted log2 " +
						 std::to_string(adaptedLog.back()) + " > target " +
						 std::to_string(targetLog) + ")");
	if (!(targetLog > adaptedLog.front()))
		errors.push_back("the dark room did not drive adaptation upward (target log2 " +
						 std::to_string(targetLog) + ")");

	// --- Frame-split independence: identical simulated time, two splits ---
	// Both runs re-seed from the same manual exposure via the off->on toggle,
	// then integrate the same simulated second: the per-step alpha
	// 1 - exp(-speed*dt) is the exact exponential integral, so 30x1/30 and
	// 60x1/60 must land on the same value modulo GPU fp32 rounding.
	const auto reseedAndRun = [&](int frames, float dt) {
		harness.post().autoExposureEnabled = false;
		step(1.f / 60.f); // re-arm the rising edge
		harness.post().autoExposureEnabled = true;
		step(1.f / 60.f); // seed frame: identical start state for both splits
		for (int i = 0; i < frames; ++i)
			step(dt);
		return harness.renderer().exposureReadout().adaptedExposure;
	};
	const float end30 = reseedAndRun(30, 1.f / 30.f);
	const float end60 = reseedAndRun(60, 1.f / 60.f);
	if (std::abs(end30 - end60) / std::max(end30, end60) > 5e-3f)
		errors.push_back("frame-split independence violated: 30x1/30s ended at " +
						 std::to_string(end30) + ", 60x1/60s at " + std::to_string(end60));

	// --- Limit reporting: clampState must flag the max-EV clamp in the dark ---
	// With the default maxEv=+4 the room is not PROVABLY dark enough to hit
	// the clamp, so force a small clamp: the precondition check below asserts
	// metered <= -1 EV, which makes the raw target (-metered) >= +1 EV and
	// therefore guarantees the raw target rides the maxEv=+1 clamp.
	harness.post().autoExposureMaxEv = 1.0f;
	step(1.f / 60.f); // first pass with maxEv=+1 (state observed below)
	const auto limit = step(1.f / 60.f); // readout reflects the maxEv=+1 state
	if (limit.meteredLogLum > -1.0f)
		errors.push_back("the sealed room is not dark (metered " +
						 std::to_string(limit.meteredLogLum) + " EV) — clamp check vacuous");
	if (limit.clampState != 2u)
		errors.push_back("dark scene must report the max-EV clamp (clampState " +
						 std::to_string(limit.clampState) + ", want 2)");
	harness.post().autoExposureMaxEv = 4.0f;

	// --- Frame-in-flight slot alternation: the runtime alternates slots
	// 0,1,0,1..., but the adaptation history is a SINGLE logical value. Two
	// runs with identical dt sequences - one on a fixed slot, one alternating
	// - must produce the same adaptation; a per-slot independent history
	// would make the alternating run diverge (stale double-stepped state).
	// Both runs end with one extra step so the same adaptation step count is
	// observed regardless of the slot pattern.
	const auto reseedRunSlots = [&](bool alternate) {
		harness.setFrameSlot(0);
		harness.post().autoExposureEnabled = false;
		step(1.f / 60.f); // re-arm the rising edge
		harness.post().autoExposureEnabled = true;
		step(1.f / 60.f); // seed frame: identical start state for both runs
		for (int i = 0; i < 24; ++i)
		{
			if (alternate)
				harness.setFrameSlot(uint32_t(i) & 1u);
			step(1.f / 30.f);
		}
		// The refresh observes exactly the last step's state, whatever the
		// slot pattern - the two runs are directly comparable.
		return step(1.f / 30.f).adaptedExposure;
	};
	const float fixedSlotEnd = reseedRunSlots(false);
	const float altSlotEnd = reseedRunSlots(true);
	harness.setFrameSlot(0);
	if (std::abs(fixedSlotEnd - altSlotEnd) / std::max(fixedSlotEnd, altSlotEnd) > 1e-3f)
		errors.push_back("alternating frame-in-flight slots changed the adaptation (" +
						 std::to_string(fixedSlotEnd) + " vs " + std::to_string(altSlotEnd) +
						 "): the history must be a single logical state, not per-slot");

	// --- dt <= 0 must leave the exposure strictly unchanged (paused frames):
	// consecutive dt=0 frames must observe identical readouts. If a zero step
	// ever snapped to the target, each frame would advance and the readouts
	// would differ.
	{
		harness.setFrameSlot(0);
		harness.post().autoExposureEnabled = false;
		step(1.f / 60.f);
		harness.post().autoExposureEnabled = true;
		step(1.f / 60.f); // seed
		step(1.f / 30.f); // a real step so we are NOT at the target
		const float frozenA = step(0.f).adaptedExposure;
		const float frozenB = step(0.f).adaptedExposure;
		const float frozenC = step(-1.f).adaptedExposure; // negative dt: no-op too
		if (!(frozenA == frozenB && frozenB == frozenC))
			errors.push_back("dt<=0 frames changed the exposure (" +
							 std::to_string(frozenA) + ", " + std::to_string(frozenB) + ", " +
							 std::to_string(frozenC) + "): zero steps must be strict no-ops");
		harness.post().exposure = 0.75f;
		harness.renderer().resetExposure();
		if (std::abs(step(0.f).adaptedExposure - 0.75f) > 1e-5f)
			errors.push_back("world transition retained exposure from the previous session");
	}

	for (const std::string &error : errors)
		std::cerr << "  FAIL auto-exposure-adaptation: " << error << "\n";
	if (errors.empty())
	{
		std::cout << "  PASS auto-exposure-adaptation\n";
		return 0;
	}
	return 1;
}

// Synthetic-meter check (issue #140): injects known HDR values directly into
// the metering chain (no world rendering) and validates the meter reading
// exactly. Uniform greys pin the luminance weights + log2 + clip plumbing
// end to end; the 25/75 vertical split pins the exact 16-texelFetch mean of
// the final reduction stage — the historical central-2x2 sampling bias would
// read -4 EV here instead of the exact -2 EV.
int runExposureMeterCheck(VisualHarness &harness)
{
	std::vector<std::string> errors;
	if (!harness.renderer().autoExposureSupported())
	{
		std::cout << "  SKIP auto-exposure-meter: fragmentStoresAndAtomics unavailable" << std::endl;
		return 0;
	}
	PostProcessSettings settings{}; // auto exposure on (defaults)

	// Judge only the errors the probes themselves may raise: the harness
	// tolerates an init-time baseline (e.g. overlay-injected errors).
	const auto validationBefore = harness.validationErrors();

	const VkClearColorValue grey1{{1.f, 1.f, 1.f, 1.f}};
	const VkClearColorValue grey4{{4.f, 4.f, 4.f, 1.f}};
	const VkClearColorValue greyQuarter{{0.25f, 0.25f, 0.25f, 1.f}};
	const VkClearColorValue darkGrey{{0.015625f, 0.015625f, 0.015625f, 1.f}};
	const VkClearColorValue lum16{{16.f, 16.f, 16.f, 1.f}};
	const VkClearColorValue lumSixteenth{{1.f / 16.f, 1.f / 16.f, 1.f / 16.f, 1.f}};
	struct Case
	{
		const char *name;
		const VkClearColorValue &full;
		const VkClearColorValue *quarter; // null: uniform frame
		float wantEv;
	};
	const Case cases[] = {
		{"grey 1.0", grey1, nullptr, 0.f},		 // log2(1) = 0
		{"grey 4.0", grey4, nullptr, 2.f},		 // log2(4) = +2
		{"grey 0.25", greyQuarter, nullptr, -2.f}, // log2(0.25) = -2
		{"dark grey", darkGrey, nullptr, -6.f}, // default gain must stop at 2x
		// left quarter at +4 EV, rest at -4 EV, blocks never straddle the
		// boundary: the exact meter mean is (4 + 3*(-4)) / 4 = -2 EV.
		{"quarter 25/75 split", lumSixteenth, &lum16, -2.f},
	};
	for (const Case &c : cases)
	{
		const auto st = harness.exposureMeterProbe(c.full, c.quarter, settings);
		// Check the GPU target too: metering alone did not catch the old
		// white-key/16x-gain default that washed out the live game.
		const float expectedTarget = std::exp2(autoexposure::targetLogExposure(c.wantEv, {}));
		if (std::abs(st.targetExposure - expectedTarget) > 0.005f * expectedTarget)
			errors.push_back(std::string(c.name) + ": GPU exposure target differs from default policy");
		if (std::abs(st.meteredLogLum - c.wantEv) > 5e-3f)
			errors.push_back(std::string(c.name) + ": metered " +
							 std::to_string(st.meteredLogLum) + " EV, want " +
							 std::to_string(c.wantEv) + " EV");
	}
	if (harness.validationErrors() != validationBefore)
		errors.push_back("validation errors raised during the meter probes");

	for (const std::string &error : errors)
		std::cerr << "  FAIL auto-exposure-meter: " << error << std::endl;
	if (errors.empty())
	{
		std::cout << "  PASS auto-exposure-meter" << std::endl;
		return 0;
	}
	return 1;
}

// ---------------------------------------------------------------------------
// Worldgen v3/v4 visual comparison gallery (issue #339, Epic #338 Phase A).
// Opt-in via `--worldgen-baseline --out <dir>`: renders 8 fixed deterministic
// landscape vistas across the Epic #338 fixed seed set and writes a JSON
// manifest with coordinates, surface biome/height, and GPU frame timings.
// Normal `VisualRegression` runs never execute this path.
// ---------------------------------------------------------------------------

enum class WorldgenCameraMode
{
	Fixed,
	Adaptive
};

std::string jsonEscapeVisual(const std::string &s)
{
	std::string out;
	out.reserve(s.size() + 8);
	for (char c : s)
	{
		switch (c)
		{
		case '"': out += "\\\""; break;
		case '\\': out += "\\\\"; break;
		case '\n': out += "\\n"; break;
		case '\r': out += "\\r"; break;
		case '\t': out += "\\t"; break;
		default: out.push_back(c); break;
		}
	}
	return out;
}

int runWorldgenBaselineCapture(VisualHarness &harness, const fs::path &outDir,
							   WorldgenCameraMode cameraMode, bool ecology, bool hydrology, bool geology, bool vegetation, bool landmarks, bool underground, bool exploration)
{
	struct BaselineView
	{
		const char *name;
		int seed;
		glm::vec3 eye;
		float yaw;
		float pitch;
		float dayTime;
		int radiusChunks;
		const char *category;
	};

	const BaselineView baselineViews[] = {
		// Phase J (#348) re-anchored this gallery. The v3 anchors were picked on
		// the v3 world; after Phases B-I several of them sit over open ocean or
		// inside raised terrain, so they no longer show the landform in their
		// category name. Each entry below is a coordinate verified on the final
		// generator (11) by the phase gallery that owns that landform, and the
		// v3 sheet stays committed as historical evidence.
		{"s1337_glacier_torrent", 1337, {6960.f, 221.f, -5240.f}, -135.f, -31.f, 0.38f, 9, "mountain_range"},
		{"s1337_river_junction", 1337, {3019.f, 211.f, 3304.f}, 90.f, -73.f, 0.38f, 12, "river_hierarchy"},
		{"s42_regional_lake", 42, {797.f, 164.f, -610.f}, 90.f, -43.f, 0.38f, 12, "inland_lake"},
		{"s202607_estuary", 202607, {-2868.f, 138.f, 1126.f}, 170.f, -39.f, 0.38f, 12, "coast_river_mouth"},
		{"s42_badlands_cliff", 42, {800.f, 124.f, -1756.f}, -45.f, -24.f, 0.37f, 10, "arid_badlands"},
		{"s42_snowy_forest", 42, {0.f, 114.f, -24.f}, 35.f, -22.f, 0.38f, 9, "forest_stands"},
		{"s42_volcanic_region", 42, {806.f, 196.f, -1458.f}, -45.f, -26.f, 0.37f, 10, "rare_volcanic"},
		{"s1337_rocky_coast", 1337, {7504.f, 134.f, -3408.f}, 90.f, -33.f, 0.38f, 9, "rocky_coast"},
	};

	const BaselineView ecologyViews[] = {
		{"forest_prairie", -54321, {400.f, 132.f, -468.f}, 90.f, -32.f, 0.37f, 9, "forest_prairie"},
		{"cold_temperate", -54321, {496.f, 116.f, -116.f}, 90.f, -34.f, 0.37f, 9, "cold_temperate"},
		{"dry_wet", 202607, {864.f, 102.f, 92.f}, 90.f, -33.f, 0.37f, 9, "savanna_bamboo"},
		{"mountain_lowland", -54321, {838.f, 169.f, 776.f}, 180.f, -19.f, 0.37f, 10, "mountain_lowland"},
		{"riparian", 202607, {400.f, 114.f, 348.f}, 90.f, -35.f, 0.37f, 9, "riparian"},
	};
	const BaselineView waterViews[] = {
		{"alpine_source", 202607, {162.f, 191.f, 4928.f}, 90.f, -39.f, 0.38f, 10, "tarn"},
		{"estuary", 202607, {-2868.f, 138.f, 1126.f}, 170.f, -39.f, 0.38f, 12, "split_mouth"},
		{"regional_lake", 42, {797.f, 164.f, -610.f}, 90.f, -43.f, 0.38f, 12, "lake"},
		{"tributaries", 1337, {3019.f, 211.f, 3304.f}, 90.f, -73.f, 0.38f, 12, "junction"},
		{"frozen_falls", -54321, {331.f, 129.f, 588.f}, 135.f, -37.f, 0.38f, 10, "falls"},
		{"torrent", 1337, {6960.f, 221.f, -5240.f}, -135.f, -31.f, 0.38f, 9, "mountain_torrent"},
		{"meanders", 1337, {3019.f, 244.f, 3120.f}, 90.f, -78.f, 0.38f, 11, "lowland"},
		{"closed_basin", 202607, {142.f, 168.f, 5879.f}, 90.f, -52.f, 0.38f, 11, "terminal"},
		{"rocky_coast", 1337, {7504.f, 134.f, -3408.f}, 90.f, -33.f, 0.38f, 9, "rocky_coast"},
		{"reef", 1337, {1152.f, 91.f, -8096.f}, 90.f, -41.f, 0.38f, 9, "reef"},
		{"deep_ocean", 1337, {-832.f, 117.f, -368.f}, 90.f, -47.f, 0.38f, 9, "deep_ocean"},
		{"ice", -54321, {122.f, 143.f, 459.f}, 90.f, -42.f, 0.38f, 9, "frozen_river"},
	};
	const BaselineView geologyViews[] = {
		{"badlands_cliff", 42, {800.f, 124.f, -1756.f}, -45.f, -24.f, 0.37f, 10, "sedimentary_badlands_cliff"},
		// Phase J (#348): the final terrain top here is Y195 (landmark rock added by Phase H),
		// so the v8 camera height sat inside solid voxels. Same viewpoint, lifted clear.
		{"mountain_rock_face", 42, {868.f, 214.f, -1112.f}, -45.f, -22.f, 0.37f, 10, "mountain_rock_face"},
		{"volcanic_region", 42, {806.f, 196.f, -1458.f}, -45.f, -26.f, 0.37f, 10, "volcanic_region"},
		{"province_transition", 42, {692.f, 174.f, -1700.f}, 0.f, -24.f, 0.37f, 10, "sedimentary_granitic_transition"},
	};
	const BaselineView vegetationViews[] = {
		{"mixed_forest_clearing", 42, {0.f, 114.f, -24.f}, 35.f, -22.f, 0.38f, 9, "mixed_forest_and_clearing"},
		{"old_growth_stands", -54321, {496.f, 116.f, -116.f}, 90.f, -30.f, 0.37f, 9, "old_growth_boreal_temperate"},
		{"forest_edge_meadow", -54321, {400.f, 130.f, -468.f}, 90.f, -28.f, 0.37f, 9, "forest_edge_and_meadow"},
		{"dryland_savanna", 202607, {864.f, 102.f, 92.f}, 90.f, -30.f, 0.37f, 9, "dryland_savanna_heldout"},
		{"riparian_wetland", 202607, {400.f, 110.f, 348.f}, 90.f, -32.f, 0.37f, 9, "riparian_wetland_heldout"},
		{"mangrove_roots", 1337, {122.f, 70.f, 1016.f}, 58.f, -14.f, 0.37f, 9, "submerged_mangrove_roots"},
	};
	const BaselineView landmarkViews[] = {
		{"arch_valley", 1337, {-430.f, 119.f, 962.f}, 65.f, -16.f, 0.37f, 9, "sedimentary_arch"},
		{"arch_window", 1337, {-388.f, 91.f, 1014.f}, 96.f, 5.f, 0.37f, 7, "span_detail"},
		{"basalt_ridge", -54321, {1060.f, 119.f, 655.f}, 126.f, -18.f, 0.37f, 9, "volcanic_joints"},
		{"granite_tor", 202607, {-538.f, 148.f, -491.f}, 52.f, -18.f, 0.37f, 9, "upland_granite"},
	};
	const BaselineView undergroundViews[] = {
		{"chamber", 1337, {26.5f, 21.5f, -20.5f}, 10.f, 4.f, 0.37f, 5, "deep_chamber"},
		{"lake", 1337, {52.5f, 23.5f, 8.5f}, 90.f, -16.f, 0.37f, 5, "cave_lake"},
		{"vein", 1337, {-32.5f, 51.5f, 4.5f}, 0.f, 0.f, 0.37f, 5, "exposed_ore"},
		{"entrance", 1337, {6074.5f, 53.5f, -6184.5f}, 45.f, 48.f, 0.37f, 5, "karst_mouth"},
		{"transition", 42, {715.5f, 31.5f, -1691.5f}, 0.f, -6.f, 0.37f, 5, "bedding_transition"},
		{"gallery", 1337, {-70.5f, 37.5f, 49.5f}, 12.f, -4.f, 0.37f, 5, "gallery_junction"},
	};
	// P2-03 (PR #373): ordinary-landscape / exploration samples. Every position
	// is derived from the seed alone, before any observation: the same four
	// independent spatial samples on four Epic #338 seeds the phase galleries
	// never used - three fixed seeds (4217, 863251, 9001) and one held-out seed
	// (733199). Official classification: fixed = 1337, 42, 4217, 863251, 9001;
	// held-out = 202607, 733199, -54321.
	//   W0 (0,0) geographic origin, yaw 0   W1 (+512,0) east, yaw 90
	//   W2 (0,+1024) north, yaw 180         W3 (-1088,-1088) south-west, yaw 0
	// (0,0) is where generation starts, not a verified spawn point.
	// Each view requests y = 0 so the adaptive camera lifts it to the sampled
	// surface + 8 blocks with a -8 deg pitch: a raised vantage point chosen so
	// the camera is not buried in terrain, not a standing eye height. The samples
	// are separate scenes rebuilt around each waypoint, so they say nothing about
	// continuity: the three official flythrough routes (issue #348) are NOT
	// executed by this path. Capture with `--camera-mode adaptive` (fixed mode
	// would put the camera underground).
	const BaselineView explorationViews[] = {
		{"s4217_spawn_origin", 4217, {0.f, 0.f, 0.f}, 0.f, -8.f, 0.38f, 9, "ordinary_landscape"},
		{"s4217_transect_east512", 4217, {512.f, 0.f, 0.f}, 90.f, -8.f, 0.38f, 9, "ordinary_landscape"},
		{"s4217_transect_north1024", 4217, {0.f, 0.f, 1024.f}, 180.f, -8.f, 0.38f, 9, "ordinary_landscape"},
		{"s4217_transect_sw1536", 4217, {-1088.f, 0.f, -1088.f}, 0.f, -8.f, 0.38f, 9, "ordinary_landscape"},
		{"s863251_spawn_origin", 863251, {0.f, 0.f, 0.f}, 0.f, -8.f, 0.38f, 9, "ordinary_landscape"},
		{"s863251_transect_east512", 863251, {512.f, 0.f, 0.f}, 90.f, -8.f, 0.38f, 9, "ordinary_landscape"},
		{"s863251_transect_north1024", 863251, {0.f, 0.f, 1024.f}, 180.f, -8.f, 0.38f, 9, "ordinary_landscape"},
		{"s863251_transect_sw1536", 863251, {-1088.f, 0.f, -1088.f}, 0.f, -8.f, 0.38f, 9, "ordinary_landscape"},
		{"s9001_spawn_origin", 9001, {0.f, 0.f, 0.f}, 0.f, -8.f, 0.38f, 9, "ordinary_landscape"},
		{"s9001_transect_east512", 9001, {512.f, 0.f, 0.f}, 90.f, -8.f, 0.38f, 9, "ordinary_landscape"},
		{"s9001_transect_north1024", 9001, {0.f, 0.f, 1024.f}, 180.f, -8.f, 0.38f, 9, "ordinary_landscape"},
		{"s9001_transect_sw1536", 9001, {-1088.f, 0.f, -1088.f}, 0.f, -8.f, 0.38f, 9, "ordinary_landscape"},
		{"s733199_spawn_origin", 733199, {0.f, 0.f, 0.f}, 0.f, -8.f, 0.38f, 9, "ordinary_landscape"},
		{"s733199_transect_east512", 733199, {512.f, 0.f, 0.f}, 90.f, -8.f, 0.38f, 9, "ordinary_landscape"},
		{"s733199_transect_north1024", 733199, {0.f, 0.f, 1024.f}, 180.f, -8.f, 0.38f, 9, "ordinary_landscape"},
		{"s733199_transect_sw1536", 733199, {-1088.f, 0.f, -1088.f}, 0.f, -8.f, 0.38f, 9, "ordinary_landscape"},
	};
	const std::span<const BaselineView> kViews = underground
		? std::span<const BaselineView>(undergroundViews) : exploration
		? std::span<const BaselineView>(explorationViews) : landmarks
		? std::span<const BaselineView>(landmarkViews) : vegetation
		? std::span<const BaselineView>(vegetationViews) : geology
		? std::span<const BaselineView>(geologyViews) : hydrology
		? std::span<const BaselineView>(waterViews) : ecology
		? std::span<const BaselineView>(ecologyViews) : std::span<const BaselineView>(baselineViews);

	const char *modeStr = (cameraMode == WorldgenCameraMode::Fixed) ? "fixed" : "adaptive";
	std::error_code dirEc;
	fs::create_directories(outDir, dirEc);
	if (dirEc)
	{
		std::cerr << "FAIL: cannot create output directory " << outDir << ": " << dirEc.message() << "\n";
		return 1;
	}

	std::vector<std::string> viewEntries;
	viewEntries.reserve(std::size(kViews));
	int failures = 0;

	for (size_t i = 0; i < std::size(kViews); ++i)
	{
		const auto &v = kViews[i];
		std::cout << "[worldgen-baseline:" << modeStr << "] " << v.name << " (seed " << v.seed
				  << ", pos=(" << v.eye.x << "," << v.eye.y << "," << v.eye.z << "))\n";

		std::string status = "success";
		std::string errorReason;
		glm::vec3 actualEye = v.eye;
		glm::ivec3 cameraVoxel(
			static_cast<int>(std::floor(v.eye.x)),
			static_cast<int>(std::floor(v.eye.y)),
			static_cast<int>(std::floor(v.eye.z)));
		int anchorGroundY = 0;
		const char *anchorBiome = "unknown";
		bool belowTerrain = false;
		bool insideSolidVoxel = false;
		bool voxelOccupancyVerified = false;
		const char *cameraMedium = "unknown";
		float gpuFrameMs = 0.f;

		try
		{
			const long beforeVal = harness.validationErrors();
			harness.beginScene(v.seed);
			harness.post() = PostProcessSettings{};
			harness.post().autoExposureEnabled = false;
			harness.renderSettings() = RenderSettings{};
			harness.shader() = ShaderParameters{};
			if (underground && std::string_view(v.name) != "entrance" &&
			    std::string_view(v.name) != "chamber")
				harness.post().exposure = 6.f;
			harness.shader().dayTime = v.dayTime;
			deriveSceneAtmosphere(harness.shader(), harness.renderSettings().maxRenderDistance);

			const auto sample = harness.terrain().getTerrainSample(
				static_cast<int>(std::floor(v.eye.x)), static_cast<int>(std::floor(v.eye.z)));
			anchorGroundY = sample.postErosionHeight;
			anchorBiome = biomeTypeString[static_cast<size_t>(sample.biome)];

			if (cameraMode == WorldgenCameraMode::Adaptive)
			{
				actualEye.y = std::max(v.eye.y, static_cast<float>(sample.postErosionHeight + 8));
			}
			else
			{
				// Fixed mode (P3-02): never move the camera; report if below terrain.
				actualEye = v.eye;
			}
			belowTerrain = (actualEye.y <= static_cast<float>(sample.postErosionHeight + 1));
			cameraVoxel = glm::ivec3(
				static_cast<int>(std::floor(actualEye.x)),
				static_cast<int>(std::floor(actualEye.y)),
				static_cast<int>(std::floor(actualEye.z)));

			harness.camera().setPosition(actualEye);
			harness.camera().setYawPitch(v.yaw, v.pitch);
			harness.buildArea(actualEye, v.radiusChunks);

			// P3-03: Verify real volumetric voxel occupancy at the camera position
			// after buildArea() using the existing WorldCollisionView / blockCell rules.
			{
				WorldCollisionView collisionView(harness.world());
				const physics::Cell cell = collisionView.sample(cameraVoxel);
				voxelOccupancyVerified = cell.available;
				if (cell.available)
				{
					insideSolidVoxel = cell.solid;
					switch (cell.medium)
					{
					case physics::Medium::Air: cameraMedium = "air"; break;
					case physics::Medium::Water: cameraMedium = "water"; break;
					case physics::Medium::Lava: cameraMedium = "lava"; break;
					}
				}
			}

			if (belowTerrain && voxelOccupancyVerified && !insideSolidVoxel)
			{
				std::cout << "  note: camera eye.y=" << actualEye.y
						  << " is at/below 2D postErosionHeight=" << anchorGroundY
						  << " but in open voxel space (medium=" << cameraMedium << ")\n";
			}

			const RgbaImage first = harness.renderFrame(7.f, {});
			const RgbaImage second = harness.renderFrame(7.f, {});
			const auto gpu = harness.gpuSample();
			gpuFrameMs = gpu.present[static_cast<size_t>(GpuPass::Frame)]
							 ? gpu.ms[static_cast<size_t>(GpuPass::Frame)]
							 : 0.f;

			if (!first.valid() || !second.valid() ||
				!std::equal(first.pixels.begin(), first.pixels.end(), second.pixels.begin()))
			{
				status = "failed";
				errorReason = "invalid or nondeterministic capture";
			}
			else if (harness.lastNonFiniteSamples() > 0 || harness.validationErrors() != beforeVal)
			{
				status = "failed";
				errorReason = "HDR NaN/Inf or Vulkan validation error";
			}
			else if (!voxelOccupancyVerified)
			{
				status = "failed";
				errorReason = "camera voxel occupancy could not be verified at (" +
							  std::to_string(cameraVoxel.x) + "," + std::to_string(cameraVoxel.y) + "," +
							  std::to_string(cameraVoxel.z) + ")";
			}
			else if (insideSolidVoxel)
			{
				status = "failed";
				errorReason = "camera is inside a solid voxel at (" +
							  std::to_string(cameraVoxel.x) + "," + std::to_string(cameraVoxel.y) + "," +
							  std::to_string(cameraVoxel.z) + ") (mode=" + std::string(modeStr) + ")";
			}
			else
			{
				const fs::path pngPath = outDir / (std::string(v.name) + ".png");
				if (!visual::writePng(pngPath.string(), second))
				{
					status = "failed";
					errorReason = "failed writing PNG " + pngPath.string();
				}
				else
				{
					std::cout << "  OK " << pngPath.string() << " (gpu=" << gpuFrameMs
							  << " ms, biome=" << anchorBiome << ", groundY=" << anchorGroundY
							  << ", voxel_ok=true, solid=false, medium=" << cameraMedium << ")\n";
				}
			}
		}
		catch (const std::exception &e)
		{
			status = "failed";
			errorReason = std::string("exception: ") + e.what();
		}

		if (status != "success")
		{
			std::cerr << "  FAIL " << v.name << ": " << errorReason << "\n";
			++failures;
		}

		std::ostringstream entry;
		entry << "    {\"name\":\"" << v.name << "\",\"category\":\"" << v.category
			  << "\",\"status\":\"" << status << "\""
			  << ",\"error\":" << (errorReason.empty() ? "null" : ("\"" + jsonEscapeVisual(errorReason) + "\""))
			  << ",\"seed\":" << v.seed
			  << ",\"camera_mode\":\"" << modeStr << "\""
			  << ",\"requested_eye\":[" << v.eye.x << "," << v.eye.y << "," << v.eye.z << "]"
			  << ",\"actual_eye\":[" << actualEye.x << "," << actualEye.y << "," << actualEye.z << "]"
			  << ",\"camera_voxel\":[" << cameraVoxel.x << "," << cameraVoxel.y << "," << cameraVoxel.z << "]"
			  << ",\"below_terrain\":" << (belowTerrain ? "true" : "false")
			  << ",\"inside_solid_voxel\":" << (insideSolidVoxel ? "true" : "false")
			  << ",\"voxel_occupancy_verified\":" << (voxelOccupancyVerified ? "true" : "false")
			  << ",\"camera_medium\":\"" << cameraMedium << "\""
			  << ",\"yaw\":" << v.yaw << ",\"pitch\":" << v.pitch
			  << ",\"day_time\":" << v.dayTime
			  << ",\"radius_chunks\":" << v.radiusChunks
			  << ",\"anchor_ground_y\":" << anchorGroundY
			  << ",\"anchor_biome\":\"" << anchorBiome << "\""
			  << ",\"gpu_frame_ms\":" << gpuFrameMs << "}";
		viewEntries.push_back(entry.str());
	}

	std::ostringstream manifest;
	manifest << "{\n"
			 << "  \"schema_version\": 2,\n"
			 << "  \"generator_version\": " << TerrainGenerator::kGeneratorVersion << ",\n"
			 << "  \"camera_mode\": \"" << modeStr << "\",\n"
			 << "  \"width\": " << harness.extent().width << ",\n"
			 << "  \"height\": " << harness.extent().height << ",\n"
			 << "  \"views_total\": " << viewEntries.size() << ",\n"
			 << "  \"views_failed\": " << failures << ",\n"
			 << "  \"views\": [\n";
	for (size_t i = 0; i < viewEntries.size(); ++i)
	{
		manifest << viewEntries[i] << (i + 1 < viewEntries.size() ? ",\n" : "\n");
	}
	manifest << "  ]\n}\n";

	const fs::path manifestPath = outDir / "views_manifest.json";
	std::ofstream mf(manifestPath, std::ios::binary);
	if (!mf)
	{
		std::cerr << "FAIL: cannot open manifest for writing: " << manifestPath << "\n";
		return 1;
	}
	const std::string manifestStr = manifest.str();
	mf.write(manifestStr.data(), static_cast<std::streamsize>(manifestStr.size()));
	mf.flush();
	if (!mf)
	{
		std::cerr << "FAIL: error writing manifest: " << manifestPath << "\n";
		return 1;
	}
	return failures == 0 ? 0 : 1;
}

void checkWorkload(const std::string &name, SceneRun &run)
{
	auto &h = run.harness;
	const glm::ivec3 eye(glm::floor(h.camera().getPosition()));
	const glm::ivec3 anchor(glm::floor(run.anchor));
	const auto require = [&](bool ok, const char *why) {
		if (!ok)
			throw std::runtime_error(name + ": " + why);
	};
	WorldCollisionView world(h.world());
	auto block = [&](glm::ivec3 pos) {
		TextureType type = AIR;
		require(world.sampleWithType(pos, &type).available, "unloaded fixture probe");
		return type;
	};
	// Pin the results of historical location searches. Never chase a new
	// search result when comparing renderer revisions.
	if (name == "sunset") require(eye == glm::ivec3(2870, 82, 8), "backlit foliage moved");
	if (name == "midnight") require(eye == glm::ivec3(2864, 84, 8), "night vista moved");
	if (name == "fog_frost_dawn") require(eye == glm::ivec3(-7168, 101, 8), "snow column moved");
	if (name == "water_shore") require(eye == glm::ivec3(11492, 74, 16), "shore moved");
	if (name == "underwater_deep") require(eye == glm::ivec3(0, 56, 40), "ocean moved");
	if (name == "water_cave_lava" || name == "cave_emissive")
		require(anchor == glm::ivec3(136, 38, 8), "cave anchor moved");
	if (name == "forest" || name == "meadow" || name == "mountains" || name == "dry")
	{
		int low = WORLD_HEIGHT, high = 0, dry = 0, canopy = 0, open = 0;
		for (int z = -48; z <= 48; z += 6)
			for (int x = -48; x <= 48; x += 6)
			{
				const auto sample = h.terrain().getTerrainSample(eye.x + x, eye.z + z);
				const int y = int(sample.postErosionHeight);
				low = std::min(low, y);
				high = std::max(high, y);
				if (sample.biome == BIOME_SAVANNA || sample.biome == BIOME_DESERT || sample.biome == BIOME_BADLANDS)
					++dry;
				bool leaves = false;
				for (int dy = 3; dy <= 30; ++dy)
				{
					const auto t = block({eye.x + x, y + dy, eye.z + z});
					leaves |= t == OAK_LEAVES || t == BIRCH_LEAVES || t == SPRUCE_LEAVES ||
							  t == ACACIA_LEAVES || t == DARK_OAK_LEAVES || t == CHERRY_LEAVES;
				}
				canopy += leaves;
				open += !leaves && (sample.biome == BIOME_PLAINS || sample.biome == BIOME_FLOWER_MEADOW);
			}
		std::cout << "terrain probes " << low << ".." << high << " dry=" << dry
				  << " canopy=" << canopy << " prairie=" << open << std::endl;
		if (name == "mountains") require(high >= 160 && high - low >= 40, "missing mountain relief");
		if (name == "dry") require(dry >= 50, "missing dry region");
		if (name == "forest") require(canopy >= 90, "sparse canopy");
		if (name == "meadow") require(canopy >= 30 && open >= 60, "missing prairie or woodland edge");
	}
	else if (name == "underwater_deep")
		require(world.waterSurfaceAbove(eye) >= float(eye.y + 6), "eye must be at least six blocks submerged");
	else if (name == "water_shallow_top")
		require(block({-9, 104, 0}) == WATER && block({-9, 102, 0}) == SAND &&
				block({4, 99, 0}) == WATER, "shallow shelf or deep floor missing");
	else if (name == "water_cave_lava")
		require(block(anchor + glm::ivec3(-2, -3, -1)) == WATER &&
				block(anchor + glm::ivec3(2, -3, 1)) == LAVA, "split water/lava floor missing");
	else if (name == "cave_emissive")
	{
		for (int z = -4; z <= 4; z += 4)
			for (int x = -4; x <= 4; x += 4)
			{
				bool roof = false;
				for (int y = anchor.y + 5; y < WORLD_HEIGHT && !roof; ++y)
					roof = world.sample({anchor.x + x, y, anchor.z + z}).solid;
				require(roof, "cave open to sky");
			}
		require(block(anchor - glm::ivec3(0, 5, 0)) == LAVA, "missing central lava");
	}
	else if (name == "sky")
		require(eye.y > WORLD_HEIGHT && h.camera().getPitch() > 35.f, "sky coverage lost");
	else if (name == "sunset_open")
	{
		require(h.shader().dayTime == 0.77f && h.camera().getPitch() == 5.f, "missing sunset horizon");
		for (int x = 0; x < 96; x += 2)
			for (int z = -x; z <= x; z += 4)
				require(block(eye + glm::ivec3(-x, 0, z)) == AIR, "blocked western horizon");
	}
	else if (name == "sunset" || name == "midnight")
		require(h.shader().dayTime == (name == "sunset" ? 0.77f : 0.f), "wrong lighting phase");
	// plains, river_lake, fog_frost_dawn and water_shore have preconditions
	// in their existing fixture or deterministic location search.
}

const std::vector<std::string> renderingMatrix = {
	"meadow", "mountains", "forest", "dry", "sky", "fog_frost_dawn", "sunset", "midnight",
	"water_shore", "river_lake", "water_cave_lava", "underwater_deep", "water_shallow_top",
	"cave_emissive", "plains", "sunset_open"};

#include "IntegrationMotion.inl"

// Separate from timed captures so longer paths and PNG writes never enter
// benchmark intervals.
// Matched poses isolate water from geography. Real reaches below exercise
// the generator, publication and lighting path without metadata overrides.
void checkGeneratedWaterCurrent(VisualHarness &h)
{
	// This frame's water must come from the generated stepped reach around
	// the center of the image, not just some resident chunk behind the camera.
	h.shader().waterDebugView = 12.f;
	const auto check = [&](bool enabled) {
		h.setWaterGridEnabled(enabled);
		const auto image = h.renderFrame(11.f, {});
		if (!image.valid() || h.lastNonFiniteSamples())
			throw std::runtime_error("invalid generated river current witness");
		return h.waterCurrentReadback(int(image.width * 0.40f), int(image.height * 0.24f),
									  int(image.width * 0.60f), int(image.height * 0.88f));
	};
	const auto actual = check(true);
	const auto neutral = check(false);
	h.setWaterGridEnabled(true);
	h.shader().waterDebugView = 0.f;
	std::cout << "[generated water] visible=" << actual.waterPixels
			  << " flowing=" << actual.flowingPixels << " neutral=" << neutral.flowingPixels
			  << " mean current (XZ)=" << actual.sumDirection.x / std::max<size_t>(1, actual.flowingPixels)
			  << ',' << actual.sumDirection.y / std::max<size_t>(1, actual.flowingPixels) << '\n';
	// The v11 reach drains toward positive X and negative Z at this pose.
	// Use a broad signed tolerance rather than freezing driver-specific pixels.
	const double n = static_cast<double>(actual.flowingPixels);
	if (actual.waterPixels < 100 || actual.waterPixels != neutral.waterPixels ||
		actual.flowingPixels < 100 || neutral.flowingPixels != 0 ||
		actual.sumDirection.x < 0.15 * n || actual.sumDirection.y > -0.15 * n)
		throw std::runtime_error("the visible generated reach did not show the expected downstream current");
}

void checkWaterReview(VisualHarness &h)
{
	const long validation = h.validationErrors();
	h.beginScene(4217);
	h.shader() = ShaderParameters{};
	h.renderSettings() = RenderSettings{};
	h.post() = PostProcessSettings{};
	h.post().applyPreset(GraphicsQualityPreset::High);
	h.post().autoExposureEnabled = h.post().fxaaEnabled = h.post().godRaysEnabled = false;
	h.post().bloomEnabled = false;
	h.post().filmGrain = 0.f;
	h.shader().dayTime = 0.5f;
	deriveSceneAtmosphere(h.shader(), h.renderSettings().maxRenderDistance);
	h.shader().fogStart = 300.f;
	h.shader().fogEnd = 900.f;
	h.camera().setMode(CameraMode::PERSPECTIVE);
	h.camera().setPosition({20.f, 108.f, 0.f});
	h.buildArea(h.camera().getPosition(), 3);
	buildAuditLake(h);
	// Submerged wall, at an oblique angle under the centre of the frame.
	for (int z = -11; z <= 11; ++z)
		for (int y = 99; y <= 103; ++y)
		{
			h.chunks().placeVoxel({13, y, z}, AIR);
			if (!h.chunks().placeVoxel({13, y, z}, STONE))
				throw std::runtime_error("could not build submerged wall");
		}
	h.remeshEditedChunks();
	const float time = 3.25f;
	const auto original = h.extent();
	auto toggle = [&](bool on) {
		h.post().underwaterCaustics = on;
		auto image = h.renderFrame(time, {});
		if (!image.valid() || h.lastNonFiniteSamples())
			throw std::runtime_error("invalid caustic review frame");
		return image;
	};
	auto redDelta = [](const RgbaImage &off, const RgbaImage &on) {
		int maxDelta = 0, sumDelta = 0;
		constexpr int r = 9;
		for (int y = int(off.height) / 2 - r; y < int(off.height) / 2 + r; ++y)
			for (int x = int(off.width) / 2 - r; x < int(off.width) / 2 + r; ++x)
			{
				const auto i = (size_t(y) * off.width + x) * 4;
				const int d = int(on.pixels[i]) - int(off.pixels[i]);
				maxDelta = std::max(maxDelta, std::abs(d));
				sumDelta += d;
			}
		return std::pair{maxDelta, float(sumDelta) / (4 * r * r)};
	};
	for (const auto extent : {original, VkExtent2D{641, 359}})
	{
		h.resizeOutput(extent);
		h.post().underwater = false;
		h.camera().setPosition({20.0f, 108.f, 0.19f});
		h.camera().setYawPitch(180.f, -46.f);
		h.shader().waterWaveStrength = 0.33f;
		h.shader().waterRefraction = 0.13f;
		const auto wallOff = toggle(false);
		const auto wall = redDelta(wallOff, toggle(true));

		// Near-vertical rays see the same volume of flat floor at the same
		// world XZ on both sides. Compare incremental red, not whole frames.
		h.camera().setYawPitch(180.f, -89.f);
		h.shader().waterWaveStrength = 0.f;
		// The surface must stay beyond the perspective near clip (0.1 m).
		h.camera().setPosition({22.5f, 105.25f, 5.5f});
		const auto aboveOff = toggle(false);
		const auto above = redDelta(aboveOff, toggle(true));
		h.post().underwater = true;
		h.camera().setPosition({22.5f, 104.49f, 5.5f});
		const auto belowOff = toggle(false);
		const auto below = redDelta(belowOff, toggle(true));
		std::cout << "[caustic review] " << extent.width << 'x' << extent.height
				  << " wall max=" << wall.first << " floor mean red above/below=" << above.second
				  << '/' << below.second << '\n';
		if (wall.first > 1 || above.second < 1.f || below.second < 1.f ||
			below.second > 2.15f * above.second)
			throw std::runtime_error("caustic floor/wall/transition contract failed");
	}
	h.resizeOutput(original);
	// A covered emissive patch must not start receiving floor caustics.
	for (int z = 4; z <= 7; ++z)
		for (int x = 21; x <= 24; ++x)
		{
			h.chunks().placeVoxel({x, 98, z}, AIR);
			if (!h.chunks().placeVoxel({x, 98, z}, LAVA))
				throw std::runtime_error("could not build submerged lava witness");
		}
	h.remeshEditedChunks();
	const auto lavaOff = toggle(false);
	if (redDelta(lavaOff, toggle(true)).first > 1)
		throw std::runtime_error("caustics reached emissive lava");
	h.post().underwater = false;
	h.beginScene(-54321);
	h.camera().setPosition({331.f, 129.f, 588.f});
	h.camera().setYawPitch(135.f, -37.f);
	h.buildArea(h.camera().getPosition(), 4);
	checkGeneratedWaterCurrent(h);
	if (h.validationErrors() != validation)
		throw std::runtime_error("Vulkan validation failed during water review");
}

// Direct SDR data used only by the semantic checks, never by goldens.
float postProofLuma(const uint8_t *pix)
{
	const auto toLinear = [](int v) {
		const float x = float(v) / 255.f;
		return x <= 0.04045f ? x / 12.92f : std::pow((x + 0.055f) / 1.055f, 2.4f);
	};
	return 0.2126f * toLinear(pix[0]) + 0.7152f * toLinear(pix[1]) + 0.0722f * toLinear(pix[2]);
}

void checkPostReview(VisualHarness &h)
{
	const long validation = h.validationErrors();
	h.beginScene(4217);
	h.shader() = ShaderParameters{};
	h.renderSettings() = RenderSettings{};
	h.post() = PostProcessSettings{};
	h.post().applyPreset(GraphicsQualityPreset::High);
	h.post().autoExposureEnabled = h.post().fxaaEnabled = h.post().godRaysEnabled = false;
	h.post().ssaoEnabled = h.post().underwaterCaustics = false;
	h.post().filmGrain = h.post().vignette = 0.f;
	h.shader().dayTime = 0.5f;
	deriveSceneAtmosphere(h.shader(), h.renderSettings().maxRenderDistance);
	h.shader().waterWaveStrength = h.shader().waterRefraction = h.shader().waterSpecular = 0.f;
	h.shader().waterFoamStrength = 0.f;
	h.shader().automaticAtmosphere = false;
	h.shader().fogStart = h.shader().fogDensity = 0.f;
	h.shader().fogColor = glm::vec3(0.03f);
	h.camera().setMode(CameraMode::PERSPECTIVE);
	h.camera().setPosition({-0.18f, 231.5f, 0.f});
	h.camera().setYawPitch(0.f, -89.f);
	h.buildArea(h.camera().getPosition(), 2);

	// Horizontal opaque and water tops share the exact same plane and face
	// the same open sky. The lava strip crosses the join, feeding both sides.
	for (int z = -8; z <= 7; ++z)
		for (int x = -8; x <= 7; ++x)
		{
			if (!h.chunks().placeVoxel({x, 219, z}, STONE) ||
				!h.chunks().placeVoxel({x, 220, z}, x == 0 ? LAVA : z < 0 ? STONE : WATER))
				throw std::runtime_error("could not build coplanar bloom proof");
		}
	h.remeshEditedChunks();
	const auto render = [&] {
		const auto image = h.renderFrame(11.f, {});
		if (!image.valid() || h.lastNonFiniteSamples())
			throw std::runtime_error("non-finite output in post review");
		return image;
	};
	const auto extent = h.extent();
	const auto indexOf = [&](int x, int y) { return size_t(y) * extent.width + x; };

	// The production composite, including its actual creative gamma,
	// saturation, contrast, output gamut and transfer, must not reverse the
	// brightness of a fixed emissive sample as the exact manual gain rises.
	h.shader().fogEnd = 5000.f;
	h.post().bloomEnabled = false;
	h.post().gamma = 1.65f;
	h.post().postContrast = 1.2f;
	h.post().postSaturation = 1.4f;
	std::vector<size_t> lavaPixels;
	std::vector<float> prev;
	for (float exposure : {0.02f, 0.08f, 0.18f, 0.3f, 0.45f, 0.65f, 0.9f, 1.3f, 1.8f, 2.5f, 4.f, 8.f})
	{
		h.post().exposure = exposure;
		const auto output = render();
		if (lavaPixels.empty())
		{
			const auto tags = h.surfaceTags();
			for (int y = int(extent.height) / 2 - 7; y < int(extent.height) / 2 + 7; ++y)
				for (int x = int(extent.width) / 2 - 8; x < int(extent.width) / 2 + 8; ++x)
				{
					const auto i = indexOf(x, y);
					if (tags[i] == 2) lavaPixels.push_back(i);
				}
			if (lavaPixels.size() < 60) throw std::runtime_error("post look proof missed emissive strip");
			prev.assign(lavaPixels.size(), 0.f);
		}
		for (size_t j = 0; j < lavaPixels.size(); ++j)
		{
			const float y = postProofLuma(&output.pixels[4 * lavaPixels[j]]);
			if (y + 0.006f < prev[j])
				throw std::runtime_error("emissive output luminance reversed along the manual gain ramp");
			prev[j] = y;
		}
	}
	std::cout << "[post review] monotone emissive gain ramp on " << lavaPixels.size() << " pixels\n";

	// Inspect the exact receiver multiplier without confounding the base
	// radiance of different materials. A following ON/OFF pair ensures the
	// same visible coplanar fixtures also get a real bloom contribution.
	h.post().gamma = h.post().postContrast = h.post().postSaturation = 1.f;
	h.post().toneMapper = 1;
	h.post().exposure = 0.8f;
	h.shader().fogEnd = 22.f;
	h.post().atmosphereDebug = 1;
	const auto fog = render();
	const auto tags = h.surfaceTags();
	h.post().atmosphereDebug = 0;
	h.post().bloomThreshold = 1.f;
	h.post().bloomIntensity = 2.f;
	const auto off = render();
	h.post().bloomEnabled = true;
	const auto on = render();
	std::array<size_t, 2> count{}, halo{};
	std::array<double, 2> haze{};
	for (int y = int(extent.height) / 2 - 28; y < int(extent.height) / 2 + 28; ++y)
		for (int x = int(extent.width) / 2 - 22; x < int(extent.width) / 2 + 22; ++x)
		{
			const auto i = indexOf(x, y);
			if (tags[i] != 1 && tags[i] != 3) continue;
			const size_t m = tags[i] == 3 ? 1 : 0;
			const float factor = postProofLuma(&fog.pixels[4 * i]);
			haze[m] += factor;
			++count[m];
			if (postProofLuma(&on.pixels[4 * i]) > postProofLuma(&off.pixels[4 * i]) + 0.004f)
				++halo[m];
		}
	for (size_t m = 0; m < count.size(); ++m)
	{
		if (count[m] < 100 || halo[m] < 5) throw std::runtime_error("coplanar bloom proof missed a receiver");
		haze[m] /= double(count[m]);
	}
	std::cout << "[post review] equal-depth receiver haze terrain/water=" << haze[0] << '/' << haze[1]
			  << " with visible bloom on " << halo[0] << '/' << halo[1] << " pixels\n";
	if (haze[0] < 0.25 || haze[0] > 0.8 || std::abs(haze[0] - haze[1]) > 0.025 ||
		h.validationErrors() != validation)
		throw std::runtime_error("water bloom receiver did not share the coplanar air contract");
}

// Slow subpixel yaw with animation, followed by a hard cut back to the
// identical first sample. Motion measurements exclude artistic grain.
inline bool isPostMotionScene(std::string_view name)
{
	return name == "aa_silhouette" || name == "water_shore" || name == "sunset" ||
		   name == "cascade_transition" || name == "cave_emissive";
}

void capturePostMotion(VisualHarness &h, const fs::path &out, bool legacyKernel,
					   const std::string &selection, int frames)
{
	fs::create_directories(out);
	std::ofstream manifest;
	manifest.exceptions(std::ios::failbit | std::ios::badbit);
	manifest.open(out / "capture.json");
	const auto size = h.extent();
	manifest << "{\n  \"schema\":1,\"kernel\":\"" << (legacyKernel ? "legacy" : "revised")
			 << "\",\"width\":" << size.width << ",\"height\":" << size.height
			 << ",\"target_format\":" << int(h.targetFormat())
			 << ",\"device\":\"" << jsonEscapeVisual(h.deviceProperties().deviceName)
			 << "\",\"driver\":" << h.deviceProperties().driverVersion
			 << ",\"revision\":\"" << FT_VOX_GIT_HASH << "\",\"build_utc\":\"" << FT_VOX_BUILD_UTC
			 << "\",\"dirty\":" << (FT_VOX_GIT_DIRTY ? "true" : "false")
			 << ",\"pack_crc32\":" << capture::checksum(resourceRootPath() + "default-resource-pack.zip")
			 << ",\"samples\":" << frames << ",\"yaw_step\":0.035,\"time_step\":\"1/60\",\"preset\":\"High\","
				"\"auto_exposure\":false,\"grain\":0,\"scenes\":[\n";
	bool first = true;
	for (const auto &scene : buildSceneTable())
	{
		const std::string name(scene.name);
		if (!isPostMotionScene(name) || (!selection.empty() && name != selection)) continue;
		h.beginScene(scene.seed);
		h.camera().setMode(CameraMode::PERSPECTIVE);
		h.shader() = ShaderParameters{};
		h.renderSettings() = RenderSettings{};
		h.post() = PostProcessSettings{};
		h.post().applyPreset(GraphicsQualityPreset::High);
		h.post().autoExposureEnabled = false;
		h.post().filmGrain = 0.f;
		h.post().fxaaLegacyKernel = legacyKernel;
		h.renderer().applyShadowMapSize(h.post().shadowMapSize);
		h.shader().dayTime = scene.dayTime;
		deriveSceneAtmosphere(h.shader(), h.renderSettings().maxRenderDistance);
		SceneRun run{h, {}, false};
		scene.spot(run);
		h.buildArea(h.camera().getPosition(), scene.areaRadiusChunks);
		if (scene.fixture) scene.fixture(run);
		if (run.worldEdited) h.remeshEditedChunks();
		const auto dir = out / name;
		fs::create_directories(dir);
		const float yaw = h.camera().getYaw(), pitch = h.camera().getPitch();
		const auto p = h.camera().getPosition();
		const glm::vec3 strafe = name == "water_shore" ? 0.024f * glm::normalize(
			glm::cross(h.camera().renderFront(), glm::vec3(0, 1, 0))) : glm::vec3(0.f);
		auto frame = [&](int step) {
			h.camera().setPosition(p + float(step) * strafe);
			h.camera().setYawPitch(yaw + float(step) * 0.035f, pitch);
			auto image = h.renderFrame(scene.time + float(step) / 60.f, run.mobs, run.items);
			if (!image.valid() || h.lastNonFiniteSamples())
				throw std::runtime_error("invalid post frame in " + name);
			return image;
		};
		if (!first) manifest << ",\n";
		first = false;
		manifest << "{\"name\":\"" << name << "\",\"seed\":" << scene.seed << ",\"time\":" << scene.time
				 << ",\"eye\":[" << p.x << ',' << p.y << ',' << p.z << "],\"yaw\":" << yaw << ",\"pitch\":" << pitch
				 << ",\"strafe_per_frame\":[" << strafe.x << ',' << strafe.y << ',' << strafe.z << ']'
				 << ",\"fixture_crc32\":" << h.fixtureChecksum()
				 << ",\"bloom\":" << (h.post().bloomEnabled ? "true" : "false")
				 << ",\"bloom_intensity\":" << h.post().bloomIntensity << ",\"tone\":" << h.post().toneMapper
				 << ",\"contrast\":" << h.post().postContrast << ",\"saturation\":" << h.post().postSaturation
				 << ",\"gamma\":" << h.post().gamma << ",\"exposure\":" << h.post().exposure << '}';
		const auto firstFrame = frame(0);
		for (int step = 0; step < frames; ++step)
			if (!visual::writePng((dir / (std::to_string(step) + ".png")).string(), frame(step)))
				throw std::runtime_error("cannot save post frame in " + name);
		if (frame(0).pixels != firstFrame.pixels)
			throw std::runtime_error("stale post frame after cut in " + name);
		if (legacyKernel) continue;
		h.post().toneMapper = 1;
		if (!visual::writePng((dir / "reinhard.png").string(), frame(0)))
			throw std::runtime_error("cannot save tone comparison");
		h.post().toneMapper = 0;
		if (!h.renderer().autoExposureSupported()) continue;
		h.post().autoExposureEnabled = true;
		h.renderer().setFrameDt(1.f / 60.f);
		std::ofstream meter;
		meter.exceptions(std::ios::failbit | std::ios::badbit);
		meter.open(dir / "exposure.csv");
		meter << "step,log_luminance,target,adapted\n";
		for (int step = 0; step < frames; ++step)
		{
			frame(step);
			h.refreshExposureReadout();
			const auto &state = h.renderer().exposureReadout();
			meter << step << ',' << state.meteredLogLum << ',' << state.targetExposure
				  << ',' << state.adaptedExposure << '\n';
		}
	}
	manifest << "\n]}\n";
}

void captureWaterMotion(VisualHarness &h, const fs::path &out)
{
	auto capture = [&](const std::string &name, glm::vec3 travel) {
		const auto dir = out / name;
		fs::create_directories(dir);
		const auto start = h.camera().getPosition();
		for (int step = 0; step < 48; ++step)
		{
			h.camera().setPosition(start + travel * (float(step) / 47.f));
			const auto image = h.renderFrame(11.f + float(step) / 24.f, {});
			if (!image.valid() || h.lastNonFiniteSamples() ||
				!visual::writePng((dir / (std::to_string(step) + ".png")).string(), image))
				throw std::runtime_error("invalid water frame in " + name);
		}
		h.camera().setPosition(start);
	};
	for (const auto &scene : buildSceneTable())
	{
		const std::string name(scene.name);
		if (name != "water_reflect_edge" && name != "water_cave_pool" &&
			name != "river_steps" && name != "water_flight" &&
			name != "water_shore" && name != "underwater_deep") continue;
		h.beginScene(scene.seed);
		h.camera().setMode(CameraMode::PERSPECTIVE);
		h.shader() = ShaderParameters{};
		h.renderSettings() = RenderSettings{};
		h.post() = PostProcessSettings{};
		h.post().applyPreset(GraphicsQualityPreset::High);
		h.post().autoExposureEnabled = false;
		h.post().underwater = scene.underwater;
		h.renderer().applyShadowMapSize(h.post().shadowMapSize);
		h.shader().dayTime = scene.dayTime;
		deriveSceneAtmosphere(h.shader(), h.renderSettings().maxRenderDistance);
		SceneRun run{h, {}, false};
		scene.spot(run);
		h.buildArea(h.camera().getPosition(), name == "water_shore" ? 14 : scene.areaRadiusChunks);
		if (scene.fixture) scene.fixture(run);
		if (run.worldEdited) h.remeshEditedChunks();
		capture(name, name == "water_cave_pool" ? glm::vec3(-1, 0, 0) : glm::vec3(0, 0, 3));
		if (name == "water_shore")
		{
			h.camera().setMode(CameraMode::ISOMETRIC);
			h.camera().setPosition(h.camera().getPosition() + glm::vec3(4, -9, 16));
			// The far bank faces the isometric view. Disable animated
			// grain to isolate foam from unrelated post-process noise.
			h.post().filmGrain = 0.f;
			for (int zoom : {8, 64, 512})
			{
				h.camera().setIsometricZoom(float(zoom));
				capture("fixed" + std::to_string(zoom), glm::vec3(0));
				capture("pan" + std::to_string(zoom), {6, 0, 0});
				h.shader().waterDebugView = 10.f;
				capture("foam" + std::to_string(zoom), glm::vec3(0));
				h.shader().waterDebugView = 0.f;
			}
		}
		if (name == "river_steps")
			checkGeneratedWaterCurrent(h);
		if (name != "water_reflect_edge") continue;

		struct Profile { const char *name; BiomeType biome; DrainageSample sample; };
		for (const auto &profile : std::array<Profile, 5>{{
			{"lake", BIOME_PLAINS, {0, 0, true}}, {"ocean", BIOME_OCEAN, {}},
			{"marsh", BIOME_SWAMP, {}}, {"mineral", BIOME_GLACIER, {}},
			{"torrent", BIOME_RIVER, {-110, 63, false}}}})
		{
			for (auto *chunk : h.chunks().activeChunksSnapshot())
			{
				ColumnStorage *cols = chunk->worldChunk()->ensureColumnStorage();
				cols->drainageSamples.fill(profile.sample);
				cols->biomeTypes.fill(profile.biome);
			}
			h.camera().setPosition({5.f, 108.f, 6.f});
			h.camera().setYawPitch(196.f, -19.f);
			capture(profile.name, glm::vec3(0));
		}
	}
}

void checkShadowStability(VisualHarness &h, const fs::path &out)
{
	// Stationary forest scene with solid casters (logs, stone boulders) and
	// foliage casters (spruce/birch trees) casting shadows onto flat white snow.
	h.beginScene(-54321);
	h.shader() = ShaderParameters{};
	h.renderSettings() = RenderSettings{};
	h.post() = PostProcessSettings{};
	h.post().applyPreset(GraphicsQualityPreset::High);
	h.post().autoExposureEnabled = false;
	h.post().exposure = 1.25f;
	h.post().filmGrain = 0.f;
	h.renderer().applyShadowMapSize(h.post().shadowMapSize);
	const glm::vec3 eye{496.f, 116.f, -116.f};
	h.camera().setPosition(eye);
	h.camera().setYawPitch(90.f, -30.f);
	h.buildArea(eye, 9);

	struct Metrics
	{
		double meanDelta{0.0};
		double p99Delta{0.0};
		double maxDelta{0.0};
		double hotFrac{0.0};      // |d| > 8/255
		double oscFrac{0.0};      // sign-reversing flicker: d1*d2 < -16 (i.e. >4/255 back-and-forth)
		double oscStrongFrac{0.0}; // sign-reversing flicker: d1*d2 < -100 (i.e. >10/255 back-and-forth)
	};

	auto measure = [&](const char *label, bool advanceDay, bool advanceWind, float baseTime) -> Metrics {
		constexpr int kFrames = 12;
		constexpr float kDt = 1.f / 60.f;
		std::vector<visual::RgbaImage> frames;
		frames.reserve(kFrames);
		for (int i = 0; i < kFrames; ++i)
		{
			h.setFrameSlot(uint32_t(i & 1));
			h.shader().dayTime = 0.37f + (advanceDay ? float(i) * kDt * 0.002f : 0.f);
			deriveSceneAtmosphere(h.shader(), h.renderSettings().maxRenderDistance);
			h.camera().setPosition(eye);
			h.camera().setYawPitch(90.f, -30.f);
			const float t = baseTime + (advanceWind ? float(i) * kDt : 0.f);
			frames.push_back(h.renderFrame(t, {}));
		}

		// Measure across resolution-proportional ROIs:
		// 1) Snowy ground clearing with tree + log shadows (no foreground leaves)
		// 2) Full lower scene excluding sky
		const int W = int(frames[0].width);
		const int H = int(frames[0].height);
		const int snowX0 = int(std::lround(W * (370.0 / 640.0)));
		const int snowX1 = int(std::lround(W * (455.0 / 640.0)));
		const int snowY0 = int(std::lround(H * (245.0 / 360.0)));
		const int snowY1 = int(std::lround(H * (345.0 / 360.0)));
		const int lowerY0 = H / 3;
		auto evalRoi = [&](const char *roiName, int x0, int x1, int y0, int y1) -> Metrics {
			std::vector<double> deltas;
			size_t totalPairs = 0, hot = 0, osc = 0, oscStrong = 0, totalTriples = 0;
			double sumDelta = 0.0, maxDelta = 0.0;
			for (int f = 0; f + 1 < kFrames; ++f)
			{
				const auto &a = frames[size_t(f)].pixels;
				const auto &b = frames[size_t(f + 1)].pixels;
				for (int y = y0; y < y1; ++y)
				{
					for (int x = x0; x < x1; ++x)
					{
						const size_t idx = (size_t(y) * size_t(W) + size_t(x)) * 4;
						const double lA = 0.2126 * a[idx] + 0.7152 * a[idx + 1] + 0.0722 * a[idx + 2];
						const double lB = 0.2126 * b[idx] + 0.7152 * b[idx + 1] + 0.0722 * b[idx + 2];
						const double d = std::abs(lB - lA);
						deltas.push_back(d);
						sumDelta += d;
						maxDelta = std::max(maxDelta, d);
						if (d > 8.0) ++hot;
						++totalPairs;
						if (f + 2 < kFrames)
						{
							const auto &c = frames[size_t(f + 2)].pixels;
							const double lC = 0.2126 * c[idx] + 0.7152 * c[idx + 1] + 0.0722 * c[idx + 2];
							const double d1 = lB - lA;
							const double d2 = lC - lB;
							if (d1 * d2 < -16.0) ++osc;
							if (d1 * d2 < -100.0) ++oscStrong;
							++totalTriples;
						}
					}
				}
			}
			std::sort(deltas.begin(), deltas.end());
			Metrics m{};
			m.meanDelta = sumDelta / double(std::max<size_t>(1, totalPairs));
			m.p99Delta = deltas.empty() ? 0.0 : deltas[size_t(0.99 * double(deltas.size() - 1))];
			m.maxDelta = maxDelta;
			m.hotFrac = 100.0 * double(hot) / double(std::max<size_t>(1, totalPairs));
			m.oscFrac = 100.0 * double(osc) / double(std::max<size_t>(1, totalTriples));
			m.oscStrongFrac = 100.0 * double(oscStrong) / double(std::max<size_t>(1, totalTriples));
			std::cout << std::fixed << std::setprecision(3)
					  << "[shadow_stability] " << label << " [" << roiName << "]"
					  << ": mean=" << m.meanDelta << "/255 p99=" << m.p99Delta
					  << " max=" << m.maxDelta
					  << " hot(>8)=" << m.hotFrac << "%"
					  << " osc(>4)=" << m.oscFrac << "%"
					  << " oscStrong(>10)=" << m.oscStrongFrac << "%\n";
			return m;
		};
		// Also write an oscillation heatmap for visual inspection
		if (!out.empty())
		{
			fs::create_directories(out);
			visual::RgbaImage heat{};
			heat.width = uint32_t(W);
			heat.height = uint32_t(H);
			heat.pixels.assign(size_t(W) * size_t(H) * 4, 0);
			for (int y = 0; y < H; ++y)
			{
				for (int x = 0; x < W; ++x)
				{
					const size_t idx = (size_t(y) * size_t(W) + size_t(x)) * 4;
					double peakOsc = 0.0;
					for (int f = 0; f + 2 < kFrames; ++f)
					{
						const auto &a = frames[size_t(f)].pixels;
						const auto &b = frames[size_t(f + 1)].pixels;
						const auto &c = frames[size_t(f + 2)].pixels;
						const double lA = 0.2126 * a[idx] + 0.7152 * a[idx + 1] + 0.0722 * a[idx + 2];
						const double lB = 0.2126 * b[idx] + 0.7152 * b[idx + 1] + 0.0722 * b[idx + 2];
						const double lC = 0.2126 * c[idx] + 0.7152 * c[idx + 1] + 0.0722 * c[idx + 2];
						const double d1 = lB - lA;
						const double d2 = lC - lB;
						if (d1 * d2 < 0.0)
							peakOsc = std::max(peakOsc, std::min(std::abs(d1), std::abs(d2)));
					}
					const uint8_t v = uint8_t(std::clamp(peakOsc * 8.0, 0.0, 255.0));
					heat.pixels[idx + 0] = v;
					heat.pixels[idx + 1] = uint8_t(v / 3);
					heat.pixels[idx + 2] = 0;
					heat.pixels[idx + 3] = 255;
				}
			}
			std::string fname = label;
			while (!fname.empty() && fname.back() == ' ') fname.pop_back();
			visual::writePng((out / (fname + "_osc.png")).string(), heat);
		}
		evalRoi("snow_shadows", snowX0, snowX1, snowY0, snowY1);
		return evalRoi("scene_lower ", 0, W, lowerY0, H);
	};

	const Metrics ctrl = measure("control_static      ", false, false, 11.f);
	const Metrics dayHigh = measure("dayCycle_only       ", true,  false, 11.f);
	const Metrics windHigh = measure("wind_only           ", false, true,  11.f);
	const Metrics bothHigh = measure("dayCycle_and_wind   ", true,  true,  11.f);
	const Metrics uptimeHigh = measure("uptime_float_dayWind", true,  true,  171540.f);

	// Also verify Medium (default 1024px, 8-tap) and Low (1024px, 4-tap) tiers.
	h.post().applyPreset(GraphicsQualityPreset::Medium);
	h.post().autoExposureEnabled = false;
	h.post().exposure = 1.25f;
	h.post().filmGrain = 0.f;
	h.renderer().applyShadowMapSize(h.post().shadowMapSize);
	const Metrics dayMed = measure("med_dayCycle_only   ", true,  false, 11.f);
	const Metrics bothMed = measure("med_dayCycle_wind   ", true,  true,  11.f);

	h.post().applyPreset(GraphicsQualityPreset::Low);
	h.post().autoExposureEnabled = false;
	h.post().exposure = 1.25f;
	h.post().filmGrain = 0.f;
	h.renderer().applyShadowMapSize(h.post().shadowMapSize);
	const Metrics bothLow = measure("low_dayCycle_wind   ", true,  true,  11.f);

	if (ctrl.maxDelta > 0.0)
		throw std::runtime_error("static shadow control was non-deterministic");
	if (dayHigh.oscFrac > 1.0 || dayHigh.oscStrongFrac > 0.25 ||
		dayMed.oscFrac > 1.0 || dayMed.oscStrongFrac > 0.25)
		throw std::runtime_error("day-cycle shadow oscillation exceeded stability budget");
	if (bothHigh.oscFrac > 1.5 || uptimeHigh.oscFrac > 1.5 ||
		bothMed.oscFrac > 1.5 || bothLow.oscFrac > 1.5 || windHigh.oscFrac > 1.0)
		throw std::runtime_error("combined day-cycle and foliage wind shadow oscillation exceeded budget");
}

void captureWeatherMotion(VisualHarness &h, const fs::path &out)
{
	struct Path
	{
		const char *name;
		int seed;
		glm::vec3 eye, travel;
		float yaw, pitch, day, seconds;
	};
	const Path paths[] = {
		{"forest", -54321, {496, 116, -116}, {3, -9, 19}, 90, -30, 0.37f, 4},
		{"plains", 1337, {-1664, 111, -4128}, {-5, -6, 21}, 110, -31, 0.37f, 90},
		{"mountains", 1337, {6960, 221, -5240}, {-18, 12, -18}, -135, -31, 0.37f, 30},
		{"flight", 42, {0, 175, -24}, {45, 114, 30}, 35, 18, 0.37f, 10},
		{"sunset", 1337, {-1664, 150, -4128}, {-16, 5, 0}, 180, 7, 0.74f, 18},
		{"night", 42, {0, 150, -24}, {0, 8, 12}, -90, 62, 0.f, 18},
	};
	for (const auto &path : paths)
	{
		h.beginScene(path.seed);
		h.shader() = ShaderParameters{};
		h.renderSettings() = RenderSettings{};
		h.post() = PostProcessSettings{};
		h.post().applyPreset(GraphicsQualityPreset::High);
		h.post().autoExposureEnabled = false;
		h.post().exposure = 1.25f;
		h.renderer().applyShadowMapSize(h.post().shadowMapSize);
		h.shader().dayTime = path.day;
		deriveSceneAtmosphere(h.shader(), h.renderSettings().maxRenderDistance);
		h.camera().setPosition(path.eye);
		h.camera().setYawPitch(path.yaw, path.pitch);
		h.buildArea(path.eye, 9);
		const auto dir = out / path.name;
		fs::create_directories(dir);
		for (int step = 0; step < 96; ++step)
		{
			const float u = float(step) / 95.f;
			h.camera().setPosition(path.eye + u * path.travel);
			const auto image = h.renderFrame(11.f + u * path.seconds, {});
			if (!image.valid() || h.lastNonFiniteSamples() ||
				!visual::writePng((dir / (std::to_string(step) + ".png")).string(), image))
				throw std::runtime_error(std::string("invalid weather capture in ") + path.name);
		}
	}
}

// Opt-in native weather test. Aim all three samples through the same patch
// of cloud: directly at the sun, then at a stone receiver and the sun's
// mirror direction on still water, all near the same world-space point.
void checkWeatherCoherence(VisualHarness &h, const fs::path &out)
{
	constexpr float times[] = {50.f, 150.f, 225.f}; // clear, obscured, clear
	const glm::vec3 receiver{0.5f, 201.9f, 0.5f};
	auto &cam = h.camera();
	cam.setMode(CameraMode::PERSPECTIVE);
	fs::create_directories(out);

	const auto aim = [&](const glm::vec3 &eye, const glm::vec3 &direction) {
		cam.setPosition(eye);
		cam.setYawPitch(glm::degrees(std::atan2(direction.z, direction.x)),
						glm::degrees(std::asin(direction.y)));
	};
	for (const auto preset : {GraphicsQualityPreset::Low, GraphicsQualityPreset::High})
	{
		const std::string tier = preset == GraphicsQualityPreset::Low ? "low" : "high";
		h.beginScene(4217);
		h.shader() = ShaderParameters{};
		h.renderSettings() = RenderSettings{};
		h.post() = PostProcessSettings{};
		auto &post = h.post();
		post.applyPreset(preset);
		post.autoExposureEnabled = post.ssaoEnabled = post.fxaaEnabled = post.godRaysEnabled = false;
		post.bloomEnabled = false;
		post.filmGrain = 0.f;
		post.exposure = 0.75f;
		h.renderer().applyShadowMapSize(post.shadowMapSize);
		auto &shader = h.shader();
		shader.dayTime = 0.37f;
		deriveSceneAtmosphere(shader, h.renderSettings().maxRenderDistance);
		shader.automaticAtmosphere = false; // neutral humidity, no streaming input
		shader.waterWaveStrength = shader.waterRefraction = shader.waterFoamStrength = 0.f;
		shader.waterSpecular = 0.02f; // do not clip the center of the test reflection
		const glm::vec3 sun = shader.sunDirection;
		const glm::vec3 mirrorEye{-sun.x, sun.y, -sun.z};
		h.buildArea(receiver, 2);

		const auto measure = [&](const char *name) {
			double samples[3]{};
			for (size_t i = 0; i < 3; ++i)
			{
				const auto image = h.renderFrame(times[i], {});
				if (!image.valid() || h.lastNonFiniteSamples() != 0 ||
					!visual::writePng((out / (tier + "_" + name + "_" + std::to_string(int(times[i])) + ".png")).string(), image))
					throw std::runtime_error(std::string("invalid weather coherence capture: ") + name);
				for (uint32_t y = image.height / 2 - 2; y <= image.height / 2 + 2; ++y)
					for (uint32_t x = image.width / 2 - 2; x <= image.width / 2 + 2; ++x)
						samples[i] += image.pixels[4 * (size_t(y) * image.width + x)];
				samples[i] /= 25.0;
			}
			std::cout << "[weather-coherence] " << tier << ' ' << name << " red: "
					  << samples[0] << " / " << samples[1] << " / " << samples[2] << '\n';
			// A broad bank at t=150 dims the disc and the two receivers. The
			// fade/penumbra need not match pixel-for-pixel between materials.
			if (samples[1] + 1 <= std::min(samples[0], samples[2]))
				return;
			throw std::runtime_error(tier + " " + name + " did not follow the common cloud bank");
		};

		aim(receiver, sun);
		measure("sun");
		for (int z = -5; z <= 5; ++z)
			for (int x = -5; x <= 5; ++x)
			{
				h.chunks().placeVoxel({x, 200, z}, STONE);
				h.chunks().placeVoxel({x, 201, z}, STONE);
			}
		h.remeshEditedChunks();
		aim(receiver + mirrorEye * 6.f, -mirrorEye);
		measure("stone");
		// Remove the stone shelf entirely. Leaving it just below the water
		// would let cloud shade from opaque history masquerade as a water
		// response. The underlying generated terrain is far below the pool.
		for (int z = -5; z <= 5; ++z)
			for (int x = -5; x <= 5; ++x)
				if (!h.chunks().deleteVoxel({x, 201, z}) ||
					!h.chunks().deleteVoxel({x, 200, z}) ||
					!h.chunks().placeVoxel({x, 201, z}, WATER))
					throw std::runtime_error("could not fill weather coherence fixture with water");
		h.remeshEditedChunks();
		// Prove the central region is actually water, not just nearby opaque
		// geometry or a water draw somewhere outside the sample.
		shader.waterDebugView = 1.f;
		const auto normal = h.renderFrame(times[0], {});
		shader.waterDebugView = 0.f;
		if (!normal.valid() || h.lastNonFiniteSamples() != 0 || !h.eligibleWaterDraws())
			throw std::runtime_error("weather coherence fixture did not render water");
		for (uint32_t y = normal.height / 2 - 2; y <= normal.height / 2 + 2; ++y)
			for (uint32_t x = normal.width / 2 - 2; x <= normal.width / 2 + 2; ++x)
			{
				const auto *rgb = &normal.pixels[4 * (size_t(y) * normal.width + x)];
				if (rgb[1] < std::max(rgb[0], rgb[2]) + 15)
					throw std::runtime_error("weather coherence sample missed the flat water surface");
			}
		measure("water");
	}
}

// Opt-in: prove the nearest rendered depth limits cloud integration. The
// cloud slab is above the voxel height limit, so use a fixed opaque entity
// in the normal scene path for the foreground-occluder case.
void checkWeatherDepthOrder(VisualHarness &h, const fs::path &out)
{
	h.beginScene(4217);
	h.shader() = ShaderParameters{};
	h.renderSettings() = RenderSettings{};
	h.post() = PostProcessSettings{};
	auto &post = h.post();
	post.applyPreset(GraphicsQualityPreset::High);
	post.autoExposureEnabled = post.ssaoEnabled = post.fxaaEnabled = post.godRaysEnabled = false;
	post.bloomEnabled = false;
	post.filmGrain = 0.f;
	post.exposure = 0.75f;
	h.renderer().applyShadowMapSize(post.shadowMapSize);

	auto &shader = h.shader();
	shader.dayTime = 0.37f;
	deriveSceneAtmosphere(shader, h.renderSettings().maxRenderDistance);
	shader.automaticAtmosphere = false; // neutral humidity
	shader.diffuseIntensity = 0.f; // isolate viewing transport from cloud shadows
	shader.fogDensity = 0.f;

	const glm::vec3 eye{-340.f, 346.f, 380.f};
	auto &cam = h.camera();
	cam.setMode(CameraMode::PERSPECTIVE);
	cam.setPosition(eye);
	cam.setYawPitch(0.f, -89.f);
	fs::create_directories(out);

	const auto capture = [&](const std::string &name, float time, uint8_t expectedTag,
							 const std::vector<entities::MobRenderState> &mobs = {}) {
		const auto image = h.renderFrame(time, mobs);
		if (!image.valid() || h.lastNonFiniteSamples() != 0 ||
			!visual::writePng((out / (name + ".png")).string(), image))
			throw std::runtime_error("invalid weather depth capture: " + name);
		const auto tags = h.surfaceTags();
		glm::dvec3 color(0);
		for (uint32_t y = image.height / 2 - 2; y <= image.height / 2 + 2; ++y)
			for (uint32_t x = image.width / 2 - 2; x <= image.width / 2 + 2; ++x)
			{
				const size_t index = size_t(y) * image.width + x;
				if (tags[index] != expectedTag)
					throw std::runtime_error("weather depth fixture missed the expected surface: " + name);
				const uint8_t *rgb = &image.pixels[4 * index];
				color += glm::dvec3(rgb[0], rgb[1], rgb[2]);
			}
		return color / 25.0;
	};
	const auto delta = [](glm::dvec3 a, glm::dvec3 b) {
		const auto d = glm::abs(a - b);
		return (d.r + d.g + d.b) / 3.0;
	};
	constexpr float cloudy = 0.f, clear = 125.f;
	// Look back up through the same bank before adding any geometry.
	// At an oblique angle the old internal cell faces formed a visible grid.
	cam.setPosition({-375.f, 129.f, 343.f});
	cam.setYawPitch(43.f, 60.f);
	capture("underside", cloudy, 0);
	// The central patch excludes the silhouette and solar disc. Count
	// abrupt changes in adjacent pixels across the diagonal grid lines.
	const auto underside = h.renderFrame(cloudy, {});
	if (!underside.valid() || underside.width < 391 || underside.height < 185 || h.lastNonFiniteSamples())
		throw std::runtime_error("invalid cloud underside");
	int seams = 0;
	for (uint32_t y = 85; y < 185; ++y)
		for (uint32_t x = 210; x < 390; ++x)
		{
			const auto i = 4 * (y * underside.width + x) + 1;
			if (std::abs(int(underside.pixels[i]) - int(underside.pixels[i + 4])) >= 3)
				++seams;
		}
	std::cout << "[weather-depth] underside sharp steps: " << seams << std::endl;
	if (seams > 18)
		throw std::runtime_error("visible grid inside cloud bank");
	cam.setPosition(eye);
	cam.setYawPitch(0.f, -89.f);
	const auto skyCloudy = capture("sky_cloudy", cloudy, 0);
	const auto skyClear = capture("sky_clear", clear, 0);

	const glm::vec3 below{-340.f, 235.f, 380.f};
	h.buildArea(below, 2);
	for (int z = -6; z <= 6; ++z)
		for (int x = -6; x <= 6; ++x)
			if (!h.chunks().placeVoxel(below + glm::vec3(x, 0.f, z), STONE))
				throw std::runtime_error("could not place the lower weather depth deck");
	h.remeshEditedChunks();
	const auto deckCloudy = capture("deck_cloudy", cloudy, 1);
	const auto deckClear = capture("deck_clear", clear, 1);

	entities::MobRenderState occluder{};
	// Inside the global layer (top 340), but above this bank's roof
	// (328). A slab-only test would pass the altitude check and still paint
	// the cloud over the entity; only clipping at its depth preserves it.
	occluder.position = {-339.8f, 332.f, 380.f};
	occluder.localSkylight = 1.f;
	const auto frontCloudy = capture("front_cloudy", cloudy, 1, {occluder});
	const auto frontClear = capture("front_clear", clear, 1, {occluder});

	const double skyMotion = delta(skyCloudy, skyClear);
	const double deckMotion = delta(deckCloudy, deckClear);
	const double frontMotion = delta(frontCloudy, frontClear);
	const double occluderSignal = delta(frontClear, deckClear);
	std::cout << "[weather-depth] mean RGB8 delta (sky/deck/front): "
			  << skyMotion << " / " << deckMotion << " / " << frontMotion
			  << "; clear occluder contrast: " << occluderSignal << '\n';
	if (skyMotion < 8.0)
		throw std::runtime_error("weather depth fixture did not see the cloud bank from above");
	if (deckMotion < 8.0 || delta(deckCloudy, skyCloudy) + 6.0 > delta(deckClear, skyCloudy))
		throw std::runtime_error("cloud bank failed to obscure the lower opaque deck");
	if (occluderSignal < 8.0 || frontMotion > 2.0)
		throw std::runtime_error("foreground depth failed to occlude the cloud bank");
}

// Opt-in only. Reuse the production fixtures without adding golden comparisons.
int runRenderingBaseline(VisualHarness &h, const fs::path &out, uint32_t width, uint32_t height,
						 const std::vector<std::string> &selection, bool reverse, bool saveImages, bool disableBloom)
{
	const long validation = h.validationErrors();
	auto scenes = buildSceneTable();
	auto addView = [&](const char *name, int seed, glm::vec3 eye, float yaw, float pitch) {
		SceneSpec &scene = scenes.emplace_back();
		scene.name = name;
		scene.seed = seed;
		scene.time = 11.f;
		scene.dayTime = 0.37f;
		scene.areaRadiusChunks = 9;
		scene.spot = [=](SceneRun &run) {
			run.harness.camera().setPosition(eye);
			run.harness.camera().setYawPitch(yaw, pitch);
		};
	};
	addView("meadow", -54321, {400, 130, -468}, 90, -28);
	addView("mountains", 1337, {6960, 221, -5240}, -135, -31);
	addView("forest", -54321, {496, 116, -116}, 90, -30);
	addView("dry", 202607, {864, 102, 92}, 90, -30);
	addView("sky", 42, {0, 270, -24}, 35, 38);

	addView("sunset_open", 1337, {-1664, 150, -4128}, 180, 5);
	scenes.back().dayTime = 0.77f;
	scenes.back().time = 21.f;
	addView("plains", 1337, {-1664, 111, -4128}, 110, -31);
	// Keep the camera fixed and fail if v4's broad, low-relief plain drifts.
	scenes.back().fixture = [](SceneRun &run) {
		for (int z = -4144; z <= -4048; z += 16)
			for (int x = -1712; x <= -1616; x += 16)
			{
				const auto sample = run.harness.terrain().getTerrainSample(x, z);
				if (sample.biome != BIOME_PLAINS || std::abs(int(sample.postErosionHeight) - 79) > 6)
					throw std::runtime_error("open plains fixture drifted");
			}
	};

	fs::create_directories(out);
	std::ofstream manifest;
	manifest.exceptions(std::ios::failbit | std::ios::badbit);
	manifest.open(out / "baseline_manifest.json", std::ios::binary);
	capture::start(manifest, h, width, height, reverse, saveImages, !selection.empty());
	bool firstView = true;
	std::ofstream csv;
	csv.exceptions(std::ios::failbit | std::ios::badbit);
	csv.open(out / "baseline.csv", std::ios::binary);
	csv << "width,height,scene,tier,local_bytes,metric,n,p50,p95,p99\n";
	for (const auto &name : renderingMatrix)
	{
		if (!selection.empty() && std::find(selection.begin(), selection.end(), name) == selection.end())
			continue;
		auto it = std::find_if(scenes.begin(), scenes.end(), [&](const auto &s) { return name == s.name; });
		if (it == scenes.end())
			throw std::runtime_error("missing scene " + name);
		auto &scene = *it;
		std::cout << "[baseline] " << name << std::endl;
		h.beginScene(scene.seed);
		SceneRun run{h, {}, false};
		h.shader() = ShaderParameters{};
		h.renderSettings() = RenderSettings{};
		h.post() = PostProcessSettings{};
		h.post().autoExposureEnabled = false;
		h.post().underwater = scene.underwater;
		h.shader().dayTime = scene.dayTime;
		deriveSceneAtmosphere(h.shader(), h.renderSettings().maxRenderDistance);
		try
		{
			scene.spot(run);
			h.buildArea(h.camera().getPosition(), scene.areaRadiusChunks);
			if (scene.fixture)
				scene.fixture(run);
			if (run.worldEdited)
				h.remeshEditedChunks();
		}
		catch (const std::exception &e)
		{
			throw std::runtime_error(name + ": " + e.what());
		}
		checkWorkload(name, run);
		const auto source = h.fixtureChecksum();
		const auto eye = h.camera().getPosition();
		for (int index = 0; index < 4; ++index)
		{
			const int tier = reverse ? 3 - index : index;
			const auto label = name + " tier " + std::to_string(tier);
			h.post().applyPreset(static_cast<GraphicsQualityPreset>(tier));
			h.post().autoExposureEnabled = false;
			h.post().exposure = 1.25f;
			if (disableBloom) h.post().bloomEnabled = false;
			h.post().underwater = scene.underwater;
			h.renderer().applyShadowMapSize(h.post().shadowMapSize);
			const auto dir = out / name / std::to_string(tier);
			if (saveImages)
				fs::create_directories(dir);
			for (int step = 0; step <= 8; ++step)
			{
				h.camera().setPosition(eye + glm::vec3(step / 16.f, 0, 0));
				const float time = scene.time + step / 60.f;
				const auto image = h.renderFrame(time, run.mobs, run.items);
				if (!image.valid() || h.lastNonFiniteSamples() || image.width != width || image.height != height)
					throw std::runtime_error("invalid capture " + label);
				if ((name == "water_shore" || name == "river_lake" || name == "water_shallow_top" ||
					 name == "water_cave_lava") && !h.eligibleWaterDraws())
					throw std::runtime_error("missing eligible water commands in " + label);
				const auto waterCommands = h.renderer().lastEmittedWaterCommands();
				if (name == "sky" && waterCommands != 0)
					throw std::runtime_error("expected zero emitted water commands in " + label);
				if (name == "water_shore" && waterCommands == 0)
					throw std::runtime_error("expected emitted water commands in " + label);
				const uint32_t expectedCopies = waterCommands ? 2 : 0;
				if (h.renderer().lastWaterHistoryCopies() != expectedCopies)
					throw std::runtime_error("unexpected water history copies in " + label);
				if (step == 0)
				{
					std::cout << label << ": water history copies="
							  << h.renderer().lastWaterHistoryCopies() << '\n';
					const auto repeated = h.renderFrame(time, run.mobs, run.items);
					if (!repeated.valid() || h.lastNonFiniteSamples() ||
						repeated.width != width || repeated.height != height)
						throw std::runtime_error("invalid repeated capture " + label);
					if (image.pixels != repeated.pixels)
						throw std::runtime_error("unstable still " + label);
					if (index == 0)
					{
						const MeshArenas &arenas = h.renderer().arenas();
						std::cout << name << ": mesh opaque triangles="
								  << arenas.opaqueIndex.liveBytes() / (3 * sizeof(uint32_t))
								  << " vertex bytes=" << arenas.opaqueVertex.liveBytes()
								  << " index bytes=" << arenas.opaqueIndex.liveBytes()
								  << " water bytes="
								  << arenas.waterVertex.liveBytes() + arenas.waterIndex.liveBytes() << '\n';
					}
				}
				if (saveImages && !visual::writePng((dir / (std::to_string(step) + ".png")).string(), image))
					throw std::runtime_error("cannot save " + label);
			}
			h.camera().setPosition(eye);
			std::array<std::vector<double>, kGpuPassCount + 1> samples;
			for (int i = -capture::warmup; i < capture::samples; ++i)
			{
				const auto serial = h.gpuSample().serial;
				double recordMs = 0;
				h.renderFrame(scene.time, run.mobs, run.items, &recordMs);
				const auto &gpu = h.gpuSample();
				if (serial == gpu.serial || !gpu.present[size_t(GpuPass::Frame)])
					throw std::runtime_error("missing GPU timestamps " + label);
				if (i < 0)
					continue;
				samples.back().push_back(recordMs);
				for (size_t j = 0; j < kGpuPassCount; ++j)
					if (gpu.present[j])
						samples[j].push_back(gpu.ms[j]);
			}
			if (!firstView)
				manifest << ",\n";
			firstView = false;
			capture::view(manifest, h, name, scene.seed, scene.areaRadiusChunks, scene.time, tier, source);
			const auto bytes = h.localBytes();
			for (size_t j = 0; j < samples.size(); ++j)
			{
				auto &v = samples[j];
				if (v.empty())
					continue;
				if (v.size() != capture::samples)
					throw std::runtime_error("incomplete interval " + label);
				std::sort(v.begin(), v.end());
				csv << width << ',' << height << ',' << name << ',' << tier << ',' << bytes << ','
					<< (j == kGpuPassCount ? "CPU Record" : kGpuPassNames[j]) << ',' << v.size();
				for (size_t pct : {50u, 95u, 99u})
					csv << ',' << v[(pct * v.size() + 99) / 100 - 1];
				csv << '\n';
			}
			csv.flush();
			if (h.validationErrors() != validation)
				throw std::runtime_error("validation error in " + name);
		}
	}
	csv.close();
	manifest << "\n],\"csv_crc32\":" << capture::checksum(out / "baseline.csv") << "}\n";
	manifest.close();
	return 0;
}

// Half-size clouds (#611) must look like one ray per pixel: outlines are traced
// again at full size, so only a thin feature between two rays may differ.
void checkHalfSizeClouds(VisualHarness &h, const fs::path &out)
{
	h.beginScene(1337);
	h.shader() = ShaderParameters{};
	h.renderSettings() = RenderSettings{};
	h.post() = PostProcessSettings{};
	h.post().applyPreset(GraphicsQualityPreset::High);
	h.post().autoExposureEnabled = false;
	h.camera().setMode(CameraMode::PERSPECTIVE);
	const auto dir = out / "half_size_clouds";
	fs::create_directories(dir);
	struct Pose { const char *name; glm::vec3 eye; float yaw, pitch, day, moisture; };
	const Pose poses[] = {
		{"clear", {-1664, 150, -4128}, 180, 12, .45f, 0.f},
		{"sunset", {-1664, 150, -4128}, 180, 5, .77f, .5f},
		{"storm", {-1664, 150, -4128}, 200, 55, .45f, 1.f},
		{"night", {-1664, 150, -4128}, 180, 25, 0.f, .5f},
		{"silhouette", {6960, 190, -5240}, -135, 8, .45f, .8f},
		{"inside", {6960, 285, -5240}, -135, -8, .45f, 1.f},
		{"above", {6960, 346, -5240}, -135, -25, .45f, 1.f},
	};
	float builtX = 0.f;
	for (const Pose &pose : poses)
	{
		if (pose.eye.x != builtX)
			h.buildArea(pose.eye, 5);
		builtX = pose.eye.x;
		h.shader().dayTime = pose.day;
		deriveSceneAtmosphere(h.shader(), h.renderSettings().maxRenderDistance);
		h.setCloudMoisture(pose.moisture);
		h.camera().setPosition(pose.eye);
		h.camera().setYawPitch(pose.yaw, pose.pitch);
		h.post().halfSizeClouds = false;
		const auto full = h.renderFrame(11.f, {});
		h.post().halfSizeClouds = true;
		const auto half = h.renderFrame(11.f, {});
		if (!full.valid() || !half.valid() || h.lastNonFiniteSamples())
			throw std::runtime_error(std::string("invalid cloud frame: ") + pose.name);
		const auto metrics = visual::compareImages(full, half, 8);
		std::cout << "[half-clouds] " << pose.name << ": " << metrics.hotPixels << " px differ by more than 8, mean "
				  << metrics.meanAbsError << std::endl;
		if (metrics.hotPixels > static_cast<long long>(full.pixelCount() / 5000) || metrics.meanAbsError > 0.0005)
		{
			visual::writePng((dir / (std::string(pose.name) + "_full.png")).string(), full);
			visual::writePng((dir / (std::string(pose.name) + "_half.png")).string(), half);
			throw std::runtime_error(std::string("half-size clouds changed the sky: ") + pose.name);
		}
	}
	h.setCloudMoisture(std::nullopt);
}

// Hidden-section culling (#577) must never change a pixel. Each pose renders
// first with the results of the previous pose, the worst case for a section
// that appears, then without culling.
void checkHiddenSections(VisualHarness &h)
{
	h.beginScene(863251);
	h.shader() = ShaderParameters{};
	h.renderSettings() = RenderSettings{};
	h.post() = PostProcessSettings{};
	h.post().applyPreset(GraphicsQualityPreset::High);
	h.post().autoExposureEnabled = false;
	h.post().exposure = 3.f;
	h.shader().dayTime = 0.37f;
	deriveSceneAtmosphere(h.shader(), h.renderSettings().maxRenderDistance);
	h.camera().setMode(CameraMode::PERSPECTIVE);
	const glm::vec3 cave(-1633.5f, 36.1f, -1080.5f);
	h.buildArea(cave, 6);

	OpaquePass &opaque = h.renderer().opaquePass();
	opaque.setHiddenSectionCulling(true);
	uint32_t slot = 0, hidden = 0;
	const auto compare = [&](const std::string &label) {
		// Two frame slots, so the results are as old as in the live renderer.
		h.setFrameSlot(slot ^= 1u);
		const auto culled = h.renderFrame(11.f, {});
		hidden = std::max(hidden, opaque.hiddenSections());
		opaque.setHiddenSectionCulling(false);
		const auto complete = h.renderFrame(11.f, {});
		opaque.setHiddenSectionCulling(true);
		if (!culled.valid() || culled.pixels != complete.pixels)
			throw std::runtime_error("culling hidden sections changed the image: " + label);
	};
	const auto pose = [&](const glm::vec3 &eye, float yaw, float pitch, const std::string &label) {
		h.camera().setPosition(eye);
		h.camera().setYawPitch(yaw, pitch);
		compare(label);
	};
	const glm::vec3 surface(cave.x, 140.f, cave.z);
	for (int i = 0; i < 12; ++i)
	{
		const float yaw = 137.f * static_cast<float>(i);
		const auto turn = std::to_string(i);
		pose(cave, yaw, i % 2 ? -30.f : 20.f, "cave turn " + turn);
		pose(surface, yaw, i % 2 ? -50.f : -5.f, "surface teleport " + turn);
	}
	// Settle in the cave, then dig a shaft to the sky in one edit.
	h.camera().setPosition(cave);
	h.camera().setYawPitch(0.f, 70.f);
	for (int i = 0; i < 4; ++i)
		compare("cave settled");
	const glm::ivec3 above(glm::floor(cave));
	for (int y = above.y + 1; y < 200; ++y)
		for (int x = 0; x < 8; ++x)
			for (int z = -2; z <= 2; ++z)
				h.chunks().placeVoxel(glm::vec3(float(above.x + x), float(y), float(above.z + z)), AIR);
	h.remeshEditedChunks();
	compare("shaft opened");
	h.setFrameSlot(0);
	std::cout << "[hidden-sections] up to " << hidden << " sections hidden" << std::endl;
	if (hidden == 0)
		throw std::runtime_error("no hidden section was culled");
}

// Skipping cascades and casters no receiver needs (#610) must never change a
// pixel. The poses alternate so every cascade goes from cleared to drawn and
// back between two frames.
void checkShadowReceivers(VisualHarness &h)
{
	h.beginScene(-54321);
	h.shader() = ShaderParameters{};
	h.renderSettings() = RenderSettings{};
	h.post() = PostProcessSettings{};
	h.post().applyPreset(GraphicsQualityPreset::High);
	h.post().autoExposureEnabled = false;
	h.post().exposure = 1.25f;
	h.camera().setMode(CameraMode::PERSPECTIVE);
	const glm::vec3 eye(496.f, 116.f, -116.f);
	h.buildArea(eye, 9);
	const auto ground = [&](float x, float z) {
		int y = 255;
		while (y > 0 && !h.chunks().isVoxelActive(glm::vec3(x, float(y), z)))
			--y;
		return float(y + 1);
	};
	const glm::vec3 feet(eye.x, ground(eye.x, eye.z) + 1.6f, eye.z);
	// Receivers floating in an otherwise empty sky.
	entities::MobRenderState mob{};
	mob.position = eye + glm::vec3(0.f, 90.f, 60.f);
	ItemRenderState item{};
	item.position = eye + glm::vec3(1.f, 5.f, 4.f);

	ShadowPass &shadows = h.renderer().shadowPass();
	uint32_t skipped = 0, commands = 0, complete = 0;
	const auto compare = [&](const std::string &label, bool entities) {
		const std::vector<entities::MobRenderState> mobs(entities ? 1 : 0, mob);
		const std::vector<ItemRenderState> items(entities ? 1 : 0, item);
		shadows.setReceiverCulling(true);
		const auto culled = h.renderFrame(11.f, mobs, items);
		skipped += shadow::kCascadeCount - shadows.lastRenderedCascades();
		commands += shadows.lastCommands();
		shadows.setReceiverCulling(false);
		const auto full = h.renderFrame(11.f, mobs, items);
		complete += shadows.lastCommands();
		shadows.setReceiverCulling(true);
		if (shadows.lastRenderedCascades() != shadow::kCascadeCount)
			throw std::runtime_error("diagnostic mode skipped a cascade: " + label);
		if (!culled.valid() || culled.pixels != full.pixels)
			throw std::runtime_error("shadow receiver culling changed the image: " + label);
	};
	const struct { const char *name; glm::vec3 eye; float yaw, pitch; } poses[] = {
		{"forest", eye, 90.f, -30.f}, {"up", eye, 90.f, 60.f}, {"horizon", eye, 200.f, -2.f},
		{"feet", feet, 45.f, -89.f}, {"canopy", feet, 45.f, 50.f}, {"down", eye, 0.f, -80.f},
		{"level ground", feet, 300.f, 0.f}};
	for (const float dayTime : {0.27f, 0.37f, 0.5f, 0.77f, 0.98f})
		for (const bool shafts : {true, false})
		{
			h.shader().dayTime = dayTime;
			deriveSceneAtmosphere(h.shader(), h.renderSettings().maxRenderDistance);
			h.post().godRaysEnabled = shafts;
			for (const auto &pose : poses)
			{
				h.camera().setPosition(pose.eye);
				h.camera().setYawPitch(pose.yaw, pose.pitch);
				compare(std::string(pose.name) + " at " + std::to_string(dayTime), false);
			}
			h.camera().setPosition(eye);
			h.camera().setYawPitch(90.f, 55.f);
			compare("entities in the sky at " + std::to_string(dayTime), true);
		}
	std::cout << "[shadow-receivers] " << skipped << " cascades skipped, " << commands << " of " << complete
			  << " caster draws" << std::endl;
	if (skipped == 0 || commands >= complete)
		throw std::runtime_error("no shadow work was skipped");
}

// Production passes, deterministic voxel geometry and fixed exposure. Run last
// so resizing the offscreen output cannot affect golden-image comparisons.
void checkScreenSpace(VisualHarness &h, const fs::path &out)
{
	h.beginScene(4217);
	h.shader() = ShaderParameters{};
	h.renderSettings() = RenderSettings{};
	h.post() = PostProcessSettings{};
	auto &post = h.post();
	post.autoExposureEnabled = post.fxaaEnabled = post.godRaysEnabled = false;
	post.bloomEnabled = false;
	post.ssaoEnabled = true;
	post.ssaoRadius = 1.f;
	post.filmGrain = 0.f;
	auto &cam = h.camera();
	cam.setMode(CameraMode::PERSPECTIVE);
	cam.setPosition({0.f, 206.f, 0.f});
	cam.setYawPitch(0.f, -30.f);
	h.buildArea(cam.getPosition(), 3);
	for (int z = -32; z <= 32; ++z)
	{
		for (int x = -8; x < 10; ++x)
			h.chunks().placeVoxel({x, 200, z}, STONE);
		for (int y = 201; y <= 220; ++y)
			h.chunks().placeVoxel({10, y, z}, STONE);
	}
	h.remeshEditedChunks();
	auto frame = [&]() {
		auto image = h.renderFrame(11.f, {});
		if (!image.valid() || h.lastNonFiniteSamples())
			throw std::runtime_error("invalid screen-space probe");
		return image;
	};
	for (VkExtent2D extent : {VkExtent2D{640,360}, {360,360}, {840,360}, {641,359}})
	{
		if (extent.width != h.extent().width || extent.height != h.extent().height)
			h.resizeOutput(extent);
		const auto w = extent.width;
		const auto height = extent.height;
		const auto sample = [=](const RgbaImage &img, unsigned y, unsigned channel) {
			return int(img.pixels[4 * (y * w + w / 2) + channel]);
		};
		post.ssaoDebugView = 3;
		const auto normals = frame();
		// Floor +Y tilts toward +view Y, wall -X toward -view Y.
		const int floorY = sample(normals, 3 * height / 4, 1);
		const int wallY = sample(normals, height / 4, 1);
		post.ssaoDebugView = 1;
		const auto ao = frame();
		int crease = 255;
		for (unsigned y = height / 3; y < 2 * height / 3; ++y)
			crease = std::min(crease, sample(ao, y, 0));
		int plane = sample(ao, 3 * height / 4, 0);
		std::cout << "[screen-space] " << w << "x" << height << " floor/wall G " << floorY << "/"
				  << wallY << " plane/crease AO " << plane << "/" << crease << std::endl;
		if (floorY < 220 || wallY > 160 || plane < 250 || crease >= plane - 3)
			throw std::runtime_error("mirrored normal or invalid plane/crease occlusion");
	}
	post.ssaoDebugView = 0;
	post.ssaoEnabled = false;
	h.shader().fogStart = 400.f;
	h.shader().fogEnd = 600.f;
	h.shader().automaticAtmosphere = false;
	// Isolate a stationary stone receiver from wind, water, grain and
	// exposure. At noon only the moving bank can change its direct light.
	cam.setYawPitch(0.f, -80.f);
	const auto weatherFrame = [&](float time) {
		auto image = h.renderFrame(time, {});
		if (!image.valid() || h.lastNonFiniteSamples())
			throw std::runtime_error("invalid weather probe");
		return image;
	};
	int dim = 255, bright = 0;
	for (int i = 0; i <= 12; ++i)
	{
		const auto image = weatherFrame(25.f * i);
		const int red = image.pixels[4 * ((image.height / 2) * image.width + image.width / 2)];
		dim = std::min(dim, red);
		bright = std::max(bright, red);
	}
	std::cout << "[weather] stationary stone red " << dim << ".." << bright << std::endl;
	if (bright - dim < 4)
		throw std::runtime_error("missing moving cloud shade on stone");

	// Translate through the world origin at the prevailing velocity. The
	// sky should track the camera, then drift once the camera stops.
	cam.setYawPitch(35.f, 48.f);
	cam.setPosition({-34.f, 232.f, -25.5f});
	const auto startSky = weatherFrame(0.f);
	cam.setPosition({34.f, 232.f, 25.5f});
	const auto tracked = weatherFrame(25.f);
	const auto drifted = weatherFrame(50.f);
	const auto trackingError = visual::compareImages(startSky, tracked, 12).meanAbsError;
	const auto drift = visual::compareImages(tracked, drifted, 12).meanAbsError;
	std::cout << "[weather] tracking MAE " << trackingError << " drift " << drift << std::endl;
	if (trackingError > 0.001 || drift < 0.005)
		throw std::runtime_error("cloud advection lost world lock or motion");

	h.shader().lightDirection = glm::normalize(glm::vec3(-1.f, 0.3f, 0.f));
	cam.setPosition({-190.f, 210.f, 0.f});
	cam.setYawPitch(0.f, 0.f);
	// A floating slab 40 blocks toward the light casts onto the wall.
	// Keep it above the eye ray and outside the measured receiver pixels.
	for (int y = 213; y <= 231; ++y)
		for (int z = -15; z <= 15; ++z)
			h.chunks().placeVoxel({-30, y, z}, STONE);
	h.remeshEditedChunks();
	h.renderSettings().shadowCascadeFar = 280.f;
	const auto shadowed = frame();
	h.renderSettings().shadowCascadeFar = 160.f;
	const auto clear = frame();
	int delta = 0;
	for (unsigned y = clear.height/2 - 4; y <= clear.height/2 + 4; ++y)
		for (unsigned x = clear.width/2 - 4; x <= clear.width/2 + 4; ++x)
		{
			const auto i = 4 * (y * clear.width + x);
			delta += int(clear.pixels[i]) - int(shadowed.pixels[i]);
		}
	std::cout << "[screen-space] far shadow red delta " << delta << std::endl;
	if (delta < 81) throw std::runtime_error("missing 200-block shadow or far cutoff");

	// At fixed cascade distance, this resident caster sits outside the
	// receiver disk and its broad-phase padding. Sunward reach alone admits it.
	h.buildArea({-330.f, 237.f, 0.f}, 1);
	for (int y = 235; y <= 247; ++y)
		for (int z = -15; z <= 15; ++z)
			h.chunks().placeVoxel({-330, y, z}, STONE);
	h.remeshEditedChunks();
	cam.setPosition({0.f, 210.f, 0.f});
	h.shader().lightDirection = glm::normalize(glm::vec3(-1.f, 0.08f, 0.f));
	h.renderSettings().shadowCascadeFar = 280.f;
	h.renderSettings().shadowDistance = 0.f;
	const auto outside = frame();
	const auto outsideCount = h.renderer().terrainShadowCommands();
	h.renderSettings().shadowDistance = 16.f;
	const auto beyond = frame();
	h.renderSettings().shadowDistance = 160.f;
	const auto inside = frame();
	const auto center = 4 * (size_t(inside.height / 2) * inside.width + inside.width / 2);
	std::cout << "[sunward] center red " << int(outside.pixels[center]) << "/"
			  << int(beyond.pixels[center]) << "/" << int(inside.pixels[center]) << std::endl;
	if (outside.pixels[center] != beyond.pixels[center] || outside.pixels[center] <= inside.pixels[center] ||
		h.renderer().terrainShadowCommands() <= outsideCount)
		throw std::runtime_error("sunward caster selection at fixed cascade distance");

	for (int z = -4; z <= 4; ++z)
		for (int x = 4; x <= 8; ++x)
			h.chunks().placeVoxel({x, 201, z}, WATER);
	h.remeshEditedChunks();
	entities::MobRenderState mob{};
	mob.position = {3.f, 201.f, 0.5f};
	for (int cycle = 0; cycle < 2; ++cycle)
	{
		cam.setMode(CameraMode::PERSPECTIVE);
		cam.setPosition({0.f, 206.f, 0.f});
		cam.setYawPitch(0.f, -30.f);
		h.renderFrame(11.f, {mob});
		if (!h.renderer().mobShadowCommands(0) || !h.renderer().visibleMobs())
			throw std::runtime_error("perspective mob shadows missing after mode switch");
		cam.setMode(CameraMode::ISOMETRIC);
		cam.setPosition({0.f, 201.f, 0.f});
		h.renderFrame(11.f, {mob});
		if (h.renderer().mobShadowCommands(0) || h.renderer().terrainShadowCommands() ||
			!h.renderer().visibleMobs() || !h.eligibleWaterDraws())
			throw std::runtime_error("overview drew shadow commands or lost visible mob");
	}

	// Traverse the first cascade boundary with unchanged world geometry.
	// Keep the low-sun caster active and sample the same point on the wall.
	const float split = shadow::computeCascadeSplits(0.1f, 280.f)[0];
	cam.setMode(CameraMode::PERSPECTIVE);
	cam.setYawPitch(0.f, 0.f);
	h.renderSettings().shadowDistance = 320.f;
	cam.setPosition({10.f - split + 0.1f, 210.f, 0.f});
	const auto preSplit = frame();
	cam.setPosition({10.f - split - 0.1f, 210.f, 0.f});
	const auto postSplit = frame();
	if (std::abs(int(preSplit.pixels[center]) - int(postSplit.pixels[center])) > 5)
		throw std::runtime_error("visible discontinuity at the first cascade split");

	cam.setMode(CameraMode::ISOMETRIC);
	cam.setPosition({0.f, 201.f, 0.f});
	fs::create_directories(out);
	for (float zoom : {8.f, 64.f, 512.f})
	{
		cam.setIsometricZoom(zoom);
		const auto view = cam.getViewMatrix();
		const auto eye = view * glm::vec4(cam.renderEye(), 1);
		const auto focus = cam.getProjectionMatrix(641, 359, 512) * view * glm::vec4(cam.getPosition(), 1);
		if (glm::length(glm::vec3(eye)) > 0.001f || std::abs(focus.z - 0.5f) > 0.001f)
			throw std::runtime_error("overview eye or focus clipped");
		post.ssaoEnabled = post.underwater = post.godRaysEnabled = true;
		post.ssaoDebugView = 3;
		const auto overview = frame();
		if (!visual::writePng((out / ("overview-" + std::to_string(int(zoom)) + ".png")).string(), overview))
			throw std::runtime_error("could not write overview capture");
		post.ssaoEnabled = post.underwater = post.godRaysEnabled = false;
		post.ssaoDebugView = 0;
		if (overview.pixels != frame().pixels || h.drawWork().shadowChunks || !h.drawWork().opaqueChunks)
			throw std::runtime_error("overview fallback differs from explicit settings");
	}

	// An empty parallel view gives a constant HDR sky, so blur cannot
	// smooth away a discontinuity in the production extract shader.
	cam.setPosition({1500.f, 100.f, 1500.f});
	cam.setIsometricZoom(8.f);
	const auto sky = frame();
	cam.setPosition({1500.f, 300.f, 1500.f});
	cam.setIsometricZoom(512.f);
	if (sky.pixels != frame().pixels)
		throw std::runtime_error("parallel sky changed with cloud-layer crossing");
	cam.setIsometricZoom(8.f);
	h.shader().fogColor = glm::vec3(2.f);
	h.shader().dayFactor = 1.f;
	h.shader().nightFactor = h.shader().sunsetFactor = 0.f;
	post.exposure = 0.6f;
	post.bloomEnabled = true;
	post.bloomIntensity = 2.f;
	frame();
	const auto rgb = h.centerHdr();
	const float peak = std::max({rgb.r, rgb.g, rgb.b});
	auto bloom = [&](float scale) {
		post.bloomThreshold = peak * scale;
		const auto img = frame();
		return int(img.pixels[4 * ((img.height / 2) * img.width + img.width / 2)]);
	};
	const int below = bloom(0.998f), above = bloom(1.002f), off = bloom(2.f);
	std::cout << "[screen-space] bloom at " << peak << ": " << below << "/" << above << "/" << off << std::endl;
	if (peak < 0.51f || below < above || below - above > 2 || above <= off)
		throw std::runtime_error("bloom threshold step or missing contribution");
	post.bloomEnabled = false;
	const auto disabled = frame();
	post.bloomEnabled = true;
	post.bloomIntensity = 0.f;
	if (disabled.pixels != frame().pixels)
		throw std::runtime_error("zero bloom sampled stale extraction");
}

/// GPU coverage for internal render scaling (CAS upscale.frag + combined
/// FXAA+upscale), the Performance quality preset (512² 2-cascade 1-tap PCF
/// shadows + >64 m small-detail culling), and stale indirect-diffuse gating
/// when Pass 1 is skipped during diagnostic debug views.
void checkRenderScaleAndPerformance(VisualHarness &h)
{
	struct ResetGuard
	{
		VisualHarness &harness;
		~ResetGuard()
		{
			harness.post().applyPreset(GraphicsQualityPreset::Medium);
			harness.renderer().applyRenderScale(1.0f);
			harness.renderer().applyShadowMapSize(1024);
		}
	} reset{h};

	h.beginScene(4217);
	h.renderSettings() = RenderSettings{};
	h.renderSettings().maxRenderDistance = 256;
	h.renderSettings().minRenderDistance = 128;
	h.shader() = ShaderParameters{};
	h.shader().dayTime = 0.35f;
	h.shader().automaticAtmosphere = false;
	updateAtmosphereFromDayTime(h.shader());
	h.shader().fogStart = 400.f;
	h.shader().fogEnd = 900.f;
	h.shader().fogDensity = 0.02f;
	h.shader().lightDirection = glm::normalize(glm::vec3(0.6f, 0.7f, 0.35f));

	// Build a clean flat test platform spanning X in [-8, 100] at Y = 200
	// so shadow contrast and >64 m detail culling are isolated from terrain.
	h.buildArea({40.f, 200.f, 0.f}, 5);
	for (int x = -8; x <= 96; ++x)
		for (int z = -16; z <= 16; ++z)
		{
			h.chunks().placeVoxel({x, 200, z}, STONE);
			for (int y = 201; y <= 216; ++y)
				h.chunks().deleteVoxel({x, y, z});
		}
	// Shadow-casting pillar on the sunward side (+X, +Z) of the near floor.
	for (int y = 201; y <= 210; ++y)
		for (int x = 16; x <= 18; ++x)
			for (int z = 2; z <= 4; ++z)
				h.chunks().placeVoxel({x, y, z}, STONE);
	// Distant small-detail vegetation staircase (>64 m from camera at X = 0):
	// rises cleanly in the unobstructed -Z half so it covers a wide, clearly
	// visible band of the 640x360 frame in Low while remaining >64 m from the
	// camera (so Performance trims every chunk's detailIndexCount).
	for (int step = 0; step < 6; ++step)
	{
		const int x0 = 72 + step * 3;
		const int yFloor = 201 + step;
		for (int x = x0; x < x0 + 3; ++x)
			for (int z = -14; z <= 0; ++z)
			{
				h.chunks().placeVoxel({x, yFloor, z}, STONE);
				h.chunks().placeVoxel({x, yFloor + 1, z}, ((x + z) & 1) ? FERN : SHORT_GRASS);
			}
	}
	h.remeshEditedChunks();

	auto &cam = h.camera();
	cam.setMode(CameraMode::PERSPECTIVE);
	cam.setPosition({0.f, 205.f, 0.f});
	cam.setYawPitch(0.f, -14.f); // look down +X across near shadow + distant flowers

	const auto meanRgb = [](const visual::RgbaImage &img) {
		double sum = 0.0;
		const size_t n = size_t(img.width) * img.height;
		for (size_t i = 0; i < n; ++i)
			sum += (img.pixels[i * 4 + 0] + img.pixels[i * 4 + 1] + img.pixels[i * 4 + 2]) / (3.0 * 255.0);
		return sum / double(n);
	};
	const auto renderChecked = [&](const char *label) {
		const auto a = h.renderFrame(11.f, {});
		if (!a.valid() || h.lastNonFiniteSamples() ||
			a.width != h.extent().width || a.height != h.extent().height)
			throw std::runtime_error(std::string(label) + ": invalid frame or non-finite HDR");
		const auto b = h.renderFrame(11.f, {});
		if (a.pixels != b.pixels)
			throw std::runtime_error(std::string(label) + ": non-deterministic repeat");
		return a;
	};

	// 1. Native vs renderScale=0.67 with FXAA off (exercises upscale.frag.glsl CAS path)
	//    and FXAA on (exercises single-pass FXAA+upscale path).
	h.post().applyPreset(GraphicsQualityPreset::Low);
	h.post().autoExposureEnabled = false;
	h.post().exposure = 1.25f;
	h.post().filmGrain = 0.f;
	h.post().fxaaEnabled = false;
	h.renderer().applyShadowMapSize(1024);
	h.renderer().applyRenderScale(1.0f);
	const auto nativeNoAa = renderChecked("native-noaa");
	const double nativeNoAaMean = meanRgb(nativeNoAa);
	const uint32_t lowShadowCmds = h.renderer().terrainShadowCommands();

	h.post().renderScale = 0.67f;
	h.renderer().applyRenderScale(0.67f);
	const VkExtent2D expectedScaled = WorldRenderer::scaledSceneExtent(h.extent(), 0.67f);
	if (h.renderer().sceneExtent().width != expectedScaled.width ||
		h.renderer().sceneExtent().height != expectedScaled.height)
		throw std::runtime_error("renderScale=0.67 did not resize sceneExtent");
	const auto casScaled = renderChecked("cas-upscale-0.67");
	const double casMean = meanRgb(casScaled);
	if (std::abs(casMean - nativeNoAaMean) > 0.025)
		throw std::runtime_error("CAS upscale brightness drifted from native (" +
								 std::to_string(casMean) + " vs " + std::to_string(nativeNoAaMean) + ")");

	h.post().fxaaEnabled = true;
	h.renderer().applyRenderScale(1.0f);
	const auto nativeFxaa = renderChecked("native-fxaa");
	const double nativeFxaaMean = meanRgb(nativeFxaa);
	h.renderer().applyRenderScale(0.67f);
	const auto fxaaScaled = renderChecked("fxaa-upscale-0.67");
	const double fxaaScaledMean = meanRgb(fxaaScaled);
	if (std::abs(fxaaScaledMean - nativeFxaaMean) > 0.025)
		throw std::runtime_error("FXAA+upscale brightness drifted from native (" +
								 std::to_string(fxaaScaledMean) + " vs " + std::to_string(nativeFxaaMean) + ")");

	// 2. Performance preset: 512² 2-cascade shadows, 1-tap PCF, 67% CAS upscale,
	//    and distant small-detail culling (>64 m).
	h.post().applyPreset(GraphicsQualityPreset::Performance);
	h.post().autoExposureEnabled = false;
	h.post().exposure = 1.25f;
	h.renderer().applyShadowMapSize(h.post().shadowMapSize);
	h.renderer().applyRenderScale(h.post().renderScale);
	if (h.renderer().activeShadowMapSize() != 512u)
		throw std::runtime_error("Performance preset must apply 512 shadow map");
	const auto perfImg = renderChecked("performance-preset");
	const uint32_t perfShadowCmds = h.renderer().terrainShadowCommands();
	if (h.gpuSample().present[size_t(GpuPass::MobShadow2)])
		throw std::runtime_error("Performance preset must skip inactive cascade 2");
	if (perfShadowCmds >= lowShadowCmds)
		throw std::runtime_error("Performance preset did not reduce shadow commands vs Low (" +
								 std::to_string(perfShadowCmds) + " vs " + std::to_string(lowShadowCmds) + ")");

	// Verify 1-tap hardware PCF shadows actually darken the pillar's shadow on the stone floor.
	uint8_t floorMin = 255, floorMax = 0;
	for (uint32_t y = perfImg.height * 60 / 100; y < perfImg.height * 90 / 100; ++y)
		for (uint32_t x = perfImg.width * 20 / 100; x < perfImg.width * 80 / 100; ++x)
		{
			const uint8_t r = perfImg.pixels[4 * (y * perfImg.width + x)];
			floorMin = std::min(floorMin, r);
			floorMax = std::max(floorMax, r);
		}
	if (int(floorMax) - int(floorMin) < 25)
		throw std::runtime_error("Performance preset 1-tap shadow contrast missing on floor (" +
								 std::to_string(floorMin) + ".." + std::to_string(floorMax) + ")");

	// Verify >64 m detail culling: delete the distant fern/grass staircase and
	// re-render in Performance (must be identical, since detail indices were
	// already culled past 64 m) vs Low (must differ, since Low draws them).
	cam.setPosition({0.f, 206.f, -7.f});
	cam.setYawPitch(0.f, -2.f); // aim straight at the unobstructed X=72..89 terrace
	h.post().applyPreset(GraphicsQualityPreset::Low);
	h.post().autoExposureEnabled = false;
	h.post().exposure = 1.25f;
	h.post().filmGrain = 0.f;
	h.renderer().applyShadowMapSize(1024);
	h.renderer().applyRenderScale(1.0f);
	const auto lowWithFlowers = renderChecked("low-distant-detail-on");

	h.post().applyPreset(GraphicsQualityPreset::Performance);
	h.post().autoExposureEnabled = false;
	h.post().exposure = 1.25f;
	h.renderer().applyShadowMapSize(512);
	h.renderer().applyRenderScale(0.67f);
	const auto perfWithFlowers = renderChecked("perf-distant-detail-on");

	for (int step = 0; step < 6; ++step)
	{
		const int x0 = 72 + step * 3;
		const int yPlant = 202 + step;
		for (int x = x0; x < x0 + 3; ++x)
			for (int z = -14; z <= 0; ++z)
				h.chunks().deleteVoxel({x, yPlant, z});
	}
	h.remeshEditedChunks();

	const auto perfNoFlowers = renderChecked("perf-distant-detail-off");
	h.post().applyPreset(GraphicsQualityPreset::Low);
	h.post().autoExposureEnabled = false;
	h.post().exposure = 1.25f;
	h.post().filmGrain = 0.f;
	h.renderer().applyShadowMapSize(1024);
	h.renderer().applyRenderScale(1.0f);
	const auto lowNoFlowers = renderChecked("low-distant-detail-off");

	const double lowDetailDiff = visual::compareImages(lowWithFlowers, lowNoFlowers, 8).meanAbsError;
	const double perfDetailDiff = visual::compareImages(perfWithFlowers, perfNoFlowers, 8).meanAbsError;
	if (lowDetailDiff <= 1e-4)
		throw std::runtime_error("distant detail fixture was not visible in Low");
	if (perfDetailDiff != 0.0)
		throw std::runtime_error("Performance preset failed to cull >64 m small detail plants (diff=" +
								 std::to_string(perfDetailDiff) + ")");

	// 3. Diagnostic views show surfaces without AO: with materialDebug or
	//    shadowDebug, SSAO on and off must give identical pixels.
	cam.setPosition({0.f, 205.f, 0.f});
	cam.setYawPitch(0.f, -14.f);
	h.post().applyPreset(GraphicsQualityPreset::Medium);
	h.post().autoExposureEnabled = false;
	h.post().exposure = 1.25f;
	h.post().filmGrain = 0.f;
	h.post().fxaaEnabled = false;
	h.renderer().applyRenderScale(1.0f);
	h.renderer().applyShadowMapSize(1024);

	for (int dbgMode : {1, 2})
	{
		h.shader().materialDebug = dbgMode == 1 ? 1.f : 0.f;
		h.shader().shadowDebug = dbgMode == 2 ? 1.f : 0.f;
		h.post().ssaoEnabled = true;
		const auto withSsaoFlag = renderChecked("debug-with-ssao-flag");
		h.post().ssaoEnabled = false;
		const auto withoutSsaoFlag = renderChecked("debug-without-ssao-flag");
		if (withSsaoFlag.pixels != withoutSsaoFlag.pixels)
			throw std::runtime_error("debug view was darkened by SSAO");
	}
	h.shader().materialDebug = 0.f;
	h.shader().shadowDebug = 0.f;

	std::cout << "[render-scale-perf] PASS (CAS=" << casMean << " FXAA+up=" << fxaaScaledMean
			  << " native=" << nativeNoAaMean << " shadowCmds=" << perfShadowCmds << "/" << lowShadowCmds
			  << " detailDiff low/perf=" << lowDetailDiff << "/" << perfDetailDiff << ")\n";
}

} // namespace

int main(int argc, char **argv)
{
	bool updateReferences = false;
	bool disableBloom = false, renderingBaseline = false, ultrawide = false;
	bool legacyPostKernel = false;
	std::string postSelection;
	int postFrames = 48;
	bool reverse = false, saveImages = true, comparison = false, cameraOption = false;
	bool waterAudit = false;
	bool panCapture = false;
	bool worldgenBaseline = false;
	bool ecology = false, hydrology = false, geology = false, vegetation = false, landmarks = false, underground = false, exploration = false;
	WorldgenCameraMode worldgenCameraMode = WorldgenCameraMode::Fixed;
	uint32_t auditHeight = 1080;
	bool strict = false;
	bool smoke = std::getenv("FT_VOX_VISUAL_SMOKE") != nullptr &&
				 std::string(std::getenv("FT_VOX_VISUAL_SMOKE")) == "1";
	std::vector<std::string> onlyScenes;
	fs::path refsDir = "tests/visual-references";
	fs::path outDir = "build/visual-qa";
	std::vector<std::string> positional;
	for (int i = 1; i < argc; ++i)
	{
		const std::string arg = argv[i];
		if ((arg == "--out" || arg == "--scene" || arg == "--refs" || arg == "--camera-mode") &&
			(i + 1 == argc || std::string(argv[i + 1]).starts_with("--")))
		{
			std::cerr << "missing value for " << arg << "\n";
			return 1;
		}
		comparison |= arg == "--strict" || arg == "--smoke" || arg == "--refs" || arg == "--update-references";
		cameraOption |= arg == "--camera-mode" || arg.starts_with("--worldgen-");
		if (arg == "--help")
		{
			std::cout << "--rendering-baseline [--audit-1440 | --ultrawide] [--scene NAME ...] "
						 "[--no-bloom] [--reverse-presets] [--no-png] [--out DIR] (exclusive of comparisons and other captures)\n"
						 "--scene integration_motion [--out DIR]\n"
						 "--scene post_motion [--legacy-fxaa-kernel] [--post-scene NAME] [--post-frames 3..48] | --scene post_review\n"
						 "--water-audit | --capture-pan | --worldgen-baseline | --worldgen-exploration [--camera-mode fixed|adaptive]\n"
						 "Regression: [--strict|--smoke] [--scene NAME] [--refs DIR] [--out DIR] [--update-references]\n";
			return 0;
		}
		if (arg == "--reverse-presets")
			reverse = true;
		else if (arg == "--no-bloom")
			disableBloom = true;
		else if (arg == "--legacy-fxaa-kernel")
			legacyPostKernel = true;
		else if (arg == "--post-scene" && i + 1 < argc)
			postSelection = argv[++i];
		else if (arg == "--post-frames" && i + 1 < argc)
		{
			const std::string value = argv[++i];
			if (value.empty() || value.size() > 2 || value.find_first_not_of("0123456789") != std::string::npos ||
				(postFrames = std::stoi(value)) < 3 || postFrames > 48)
			{
				std::cerr << "--post-frames requires 3 through 48\n";
				return 1;
			}
		}
		else if (arg == "--no-png")
			saveImages = false;
		else if (arg == "--rendering-baseline")
			renderingBaseline = true;
		else if (arg == "--ultrawide")
			ultrawide = true;
		else if (arg == "--water-audit")
			waterAudit = true;
		else if (arg == "--capture-pan")
			panCapture = true;
		else if (arg == "--worldgen-underground")
			underground = true;
		else if (arg == "--worldgen-landmarks")
			landmarks = true;
		else if (arg == "--worldgen-vegetation")
			vegetation = true;
		else if (arg == "--worldgen-geology")
			geology = true;
		else if (arg == "--worldgen-hydrology")
			hydrology = true;
		else if (arg == "--worldgen-ecology")
			ecology = true;
		else if (arg == "--worldgen-exploration")
			exploration = true;
		else if (arg == "--worldgen-baseline")
			worldgenBaseline = true;
		else if (arg == "--camera-mode" && i + 1 < argc)
		{
			const std::string mode = argv[++i];
			if (mode == "fixed")
				worldgenCameraMode = WorldgenCameraMode::Fixed;
			else if (mode == "adaptive")
				worldgenCameraMode = WorldgenCameraMode::Adaptive;
			else
			{
				std::cerr << "unknown --camera-mode: " << mode << " (use fixed|adaptive)\n";
				return 1;
			}
		}
		else if (arg == "--audit-1440")
			auditHeight = 1440;
		else if (arg == "--update-references")
			updateReferences = true;
		else if (arg == "--smoke")
			smoke = true;
		else if (arg == "--strict")
			strict = true;
		else if (arg == "--scene" && i + 1 < argc)
			onlyScenes.push_back(argv[++i]);
		else if (arg == "--refs" && i + 1 < argc)
			refsDir = argv[++i];
		else if (arg == "--out" && i + 1 < argc)
			outDir = argv[++i];
		else if (!arg.empty() && arg[0] == '-')
		{
			std::cerr << "unknown argument: " << arg << "\n";
			return 1;
		}
		else
			positional.push_back(arg);
	}
	const bool postMotion = !renderingBaseline && onlyScenes.size() == 1 && onlyScenes.front() == "post_motion";
	const bool postReview = !renderingBaseline && onlyScenes.size() == 1 && onlyScenes.front() == "post_review";
	if ((!postSelection.empty() && !isPostMotionScene(postSelection)) ||
		((legacyPostKernel || !postSelection.empty() || postFrames != 48) &&
		 (!postMotion || updateReferences || waterAudit || panCapture)))
	{
		std::cerr << "invalid --scene post_motion comparison options\n";
		return 1;
	}
	const bool worldgen = worldgenBaseline || ecology || hydrology || geology || vegetation || landmarks || underground || exploration;
	const bool integration = std::find(onlyScenes.begin(), onlyScenes.end(), "integration_motion") != onlyScenes.end();
	if (integration && (onlyScenes.size() != 1 || renderingBaseline || waterAudit || panCapture || worldgen ||
						cameraOption || comparison || !positional.empty() || auditHeight != 1080))
	{
		std::cerr << "incompatible --scene integration_motion options\n";
		return 1;
	}
	if ((!renderingBaseline && (disableBloom || reverse || !saveImages || ultrawide)) ||
		(renderingBaseline && (waterAudit || panCapture || worldgen || cameraOption || comparison ||
							   !positional.empty() || (ultrawide && auditHeight == 1440))))
	{
		std::cerr << "incompatible --rendering-baseline options (see --help)\n";
		return 1;
	}
	if (renderingBaseline)
		for (const auto &name : onlyScenes)
			if (std::find(renderingMatrix.begin(), renderingMatrix.end(), name) == renderingMatrix.end())
			{
				std::cerr << "unknown baseline scene " << name << "\n";
				return 1;
			}
	// ctest passes <references-dir> <artifacts-dir> positionally.
	if (positional.size() > 0)
		refsDir = positional[0];
	if (positional.size() > 1)
		outDir = positional[1];
	// --strict overrides the FT_VOX_VISUAL_SMOKE environment default: strict
	// mode is the canonical-GPU gate (reference updates, dev verification);
	// ctest defaults to smoke so heterogeneous machines don't go false-red.
	if (strict)
		smoke = false;

	// Issue #482: validate mutually exclusive modes and every requested scene
	// name BEFORE any GPU/Vulkan initialization so invalid CLI input fails fast
	// with exit 1 instead of silently ignoring bogus names or returning 77.
	{
		const int exclusiveModes = (renderingBaseline ? 1 : 0) + (waterAudit ? 1 : 0) +
								   (panCapture ? 1 : 0) + (worldgen ? 1 : 0);
		if (exclusiveModes > 1)
		{
			std::cerr << "FAIL: conflicting mode flags (choose at most one of --rendering-baseline,"
						 " --water-audit, --pan-capture, --worldgen)\n";
			return 1;
		}
		if (!renderingBaseline && !onlyScenes.empty())
		{
			const std::vector<SceneSpec> knownSpecs = buildSceneTable();
			const auto isKnownScene = [&](const std::string &name) {
				for (const SceneSpec &s : knownSpecs)
					if (s.name == name)
						return true;
				static constexpr const char *kSpecialScenes[] = {
					"water_review", "water_motion", "weather_motion", "weather_coherence",
					"weather_depth_order", "shadow_stability", "resize_check",
					"auto_exposure_adaptation", "auto_exposure_meter", "underwater_optics",
					"underwater_exposure", "water_surface_terms", "godray_alignment",
					"screen_space", "hidden_sections", "shadow_receivers", "half_size_clouds", "render_scale_perf", "material_surface", "item_rendering_checks",
					"integration_motion", "post_review", "post_motion"};
				for (const char *special : kSpecialScenes)
					if (name == special)
						return true;
				return false;
			};
			std::vector<std::string> unknown;
			for (const std::string &name : onlyScenes)
				if (!isKnownScene(name))
					unknown.push_back(name);
			if (!unknown.empty())
			{
				std::cerr << "FAIL: unknown --scene name(s):";
				for (const std::string &u : unknown)
					std::cerr << " " << u;
				std::cerr << "\n";
				return 1;
			}
		}
	}

	VisualHarness harness;
	const bool hiResMode = waterAudit || panCapture || renderingBaseline;
	if (renderingBaseline && ultrawide)
		auditHeight = 1440;
	const uint32_t auditWidth = renderingBaseline && ultrawide ? 3440 : auditHeight * 16 / 9;
	const bool waterReview = !renderingBaseline && onlyScenes.size() == 1 && onlyScenes.front() == "water_review";
	if (!harness.initDevice(std::cout, hiResMode ? auditWidth : VisualHarness::kWidth,
							hiResMode ? auditHeight : VisualHarness::kHeight,
							!waterReview && !postReview && !postMotion))
		return 77; // no Vulkan device/surface or golden contract: explicit skip

	// Validation baseline (review P1): ONLY the device/swapchain phase may
	// carry creation-time errors from injected overlays (RTSS — see
	// docs/vulkan-validation.md). Everything from WorldRenderer::init onward
	// — descriptors, pipelines, internal images, the offscreen target — must
	// be validation-clean, plus every scene render below.
	const long baselineValidation = harness.validationErrors();
	if (baselineValidation > 0)
		std::cout << "warning: " << baselineValidation
				  << " validation error(s) during device/swapchain init (see docs/vulkan-validation.md "
					 "if RTSS is loaded) — tolerated as baseline\n";

	try
	{
		harness.initRenderer(std::cout);
	}
	catch (const std::exception &e)
	{
		std::cerr << "FAIL: renderer init failed: " << e.what() << "\n";
		harness.shutdown();
		return 1;
	}
	if (harness.validationErrors() > baselineValidation)
	{
		std::cerr << "FAIL: " << harness.validationErrors() - baselineValidation
				  << " Vulkan validation error(s) during renderer init\n";
		harness.shutdown();
		return 1;
	}

	if (!renderingBaseline && onlyScenes.size() == 1 &&
		(integration || waterReview || postReview || postMotion || onlyScenes.front() == "water_motion" ||
		 onlyScenes.front() == "weather_motion" || onlyScenes.front() == "weather_coherence" ||
		 onlyScenes.front() == "weather_depth_order" || onlyScenes.front() == "shadow_stability"))
	{
		int result = 0;
		try
		{
			if (integration)
				captureIntegrationMotion(harness, outDir);
			else if (waterReview)
				checkWaterReview(harness);
			else if (postReview)
				checkPostReview(harness);
			else if (postMotion)
				capturePostMotion(harness, outDir, legacyPostKernel, postSelection, postFrames);
			else if (onlyScenes.front() == "water_motion")
				captureWaterMotion(harness, outDir);
			else if (onlyScenes.front() == "weather_depth_order")
				checkWeatherDepthOrder(harness, outDir);
			else if (onlyScenes.front() == "weather_coherence")
				checkWeatherCoherence(harness, outDir);
			else if (onlyScenes.front() == "shadow_stability")
				checkShadowStability(harness, outDir);
			else
				captureWeatherMotion(harness, outDir);
		}
		catch (const std::exception &e)
		{
			std::cerr << "motion or weather test failed: " << e.what() << "\n";
			result = 1;
		}
		harness.shutdown();
		return harness.validationErrors() > baselineValidation ? 1 : result;
	}

	if (renderingBaseline)
	{
		int result = 1;
		try { result = runRenderingBaseline(harness, outDir, auditWidth, auditHeight, onlyScenes, reverse, saveImages, disableBloom); }
		catch (const std::exception &e) { std::cerr << "rendering baseline failed: " << e.what() << "\n"; }
		harness.shutdown();
		if (harness.validationErrors() > baselineValidation)
			return 1;
		return result;
	}

	if (waterAudit) {
		int result = 1;
		try { result = runWaterAudit(harness, outDir); }
		catch (const std::exception &e) { std::cerr << "water audit failed: " << e.what() << "\n"; }
		harness.shutdown();
		return result;
	}

	if (panCapture) {
		int result = 1;
		try { result = runPanCapture(harness, auditHeight, outDir, strict); }
		catch (const std::exception &e) { std::cerr << "pan capture failed: " << e.what() << "\n"; }
		harness.shutdown();
		return result;
	}

	if (worldgen) {
		int result = 1;
		try { result = runWorldgenBaselineCapture(harness, outDir, worldgenCameraMode, ecology, hydrology, geology, vegetation, landmarks, underground, exploration); }
		catch (const std::exception &e) { std::cerr << "worldgen baseline capture failed: " << e.what() << "\n"; }
		harness.shutdown();
		return result;
	}

	if (smoke)
		std::cout << "smoke mode: tolerances widened for heterogeneous GPUs\n";

	int failures = 0;
	int updated = 0;
	int ranScenes = 0;
	std::vector<SceneSpec> scenes = buildSceneTable();
	for (SceneSpec &scene : scenes)
	{
		if (!onlyScenes.empty() &&
			std::find(onlyScenes.begin(), onlyScenes.end(), scene.name) == onlyScenes.end())
			continue;
		++ranScenes;

		const fs::path sceneOut = outDir / scene.name;
		std::cout << "[scene] " << scene.name << " (seed " << scene.seed << ", dayTime " << scene.dayTime
				  << ", time " << scene.time << ")\n";

		try
		{
			harness.beginScene(scene.seed);
			SceneRun run{harness, {}, false};
			harness.shader() = ShaderParameters{};
			harness.renderSettings() = RenderSettings{};
			harness.post() = PostProcessSettings{};
			// Existing golden references were captured with a FIXED manual
			// exposure — auto mode gets the dedicated auto_exposure_* scenes
			// (issue #140), which opt back in below via SceneSpec::autoExposure.
			harness.post().autoExposureEnabled = false;
			harness.post().underwater = scene.underwater;
			harness.post().fxaaEnabled = scene.fxaa; // dedicated spatial-AA pass (issue #143)
			// Scene-level surface diagnostics (FT_VOX_WATER_DEBUG=1..11): render
			// the water pass diagnostic views instead of the shaded surface.
			if (const char *sceneWaterDbg = std::getenv("FT_VOX_WATER_DEBUG"))
				harness.shader().waterDebugView = float(std::atoi(sceneWaterDbg));
			harness.shader().dayTime = scene.dayTime;
			deriveSceneAtmosphere(harness.shader(), harness.renderSettings().maxRenderDistance);
			if (scene.spot)
				scene.spot(run);
			harness.buildArea(harness.camera().getPosition(), scene.areaRadiusChunks);
			if (scene.fixture)
				scene.fixture(run);
			if (run.worldEdited)
				harness.remeshEditedChunks();

			// Two identical renders must be bit-identical: pins every
			// animation/feed-forward input and catches nondeterminism before
			// it can pollute the reference comparison.
			//
			// Auto-exposure scenes (issue #140): every recorded frame advances
			// the adaptation SSBO (exposure_adapt.frag) and the composite
			// consumes it in the same frame, so back-to-back auto frames can
			// never be bit-identical while adapting. recordExposure re-seeds
			// the adaptation from the manual exposure on the auto-mode RISING
			// edge, and a seeded frame ignores the stale state entirely (its
			// output depends only on the push constants and the static
			// scene meter). So each compared frame is rendered immediately
			// after an off->on toggle: both carry the identical seed exposure
			// and the bit-identical contract stays intact. The off frames in
			// between run the manual composite and are discarded.
			const bool autoScene = scene.autoExposure;
			const auto renderComparedFrame = [&]() {
				if (autoScene)
				{
					harness.post().autoExposureEnabled = false;
					harness.renderFrame(scene.time, run.mobs, run.items); // discarded: re-arm the rising edge
					harness.post().autoExposureEnabled = true;
				}
				return harness.renderFrame(scene.time, run.mobs, run.items);
			};
			const RgbaImage first = renderComparedFrame();
			const RgbaImage actual = renderComparedFrame();
			std::vector<std::string> errors;
			need(actual.valid(), errors, "render produced an invalid image");
			if (first.valid() && actual.valid() &&
				!std::equal(first.pixels.begin(), first.pixels.end(), actual.pixels.begin()))
				errors.push_back("two identical frames differ (nondeterministic render)");
			// NaN/Inf must be caught pre-tonemap: the LDR composite already
			// quantizes non-finite HDR values into undefined bytes. The
			// harness scans the R16G16B16A16_SFLOAT scene target (fp16
			// exponent-all-ones bit pattern) after every render.
			if (harness.lastNonFiniteSamples() > 0)
				errors.push_back("HDR target contains " +
								 std::to_string(harness.lastNonFiniteSamples()) +
								 " non-finite (NaN/Inf) sample(s)");

			RgbaImage mobFree;
			if (scene.mobDeltaBase && errors.empty())
				mobFree = harness.renderFrame(scene.time, {});

			if (errors.empty() && scene.invariants)
				for (std::string &error : scene.invariants(actual, mobFree))
					errors.push_back(std::move(error));

			// Reference handling: normal runs never write references.
			const fs::path refPath = refsDir / (std::string(scene.name) + ".png");
			if (errors.empty())
			{
				const RgbaImage expected = visual::readPng(refPath.string());
				if (updateReferences)
				{
					// Update mode still produces review artifacts: the new
					// render, the OLD reference and the diff between them,
					// so the PR shows exactly what changed.
					const bool wroteActual = visual::writePng((sceneOut / "actual.png").string(), actual);
					if (!visual::writePng(refPath.string(), actual))
					{
						errors.push_back("failed to write reference " + refPath.string() +
										 (wroteActual ? "" : " (and actual.png artifact)"));
					}
					else
					{
						++updated;
						std::cout << "  [update] wrote " << refPath.string() << "\n";
						if (expected.valid())
						{
							const CompareThresholds contextThresholds = scene.thresholds;
							const ImageMetrics shift = visual::compareImages(actual, expected,
																			 contextThresholds.hotPixelThreshold);
							if (!wroteActual)
								errors.push_back("failed to write actual.png artifact");
							visual::writePng((sceneOut / "expected.png").string(), expected);
							visual::writePng((sceneOut / "diff.png").string(),
											 visual::makeDiffImage(actual, expected));
							writeText(sceneOut / "metrics.txt",
									  "reference UPDATE for " + std::string(scene.name) +
										  ": actual.png is the new golden, expected.png the previous "
										  "one; shift vs previous reference:\n" +
										  formatMetrics(shift, contextThresholds, true));
						}
					}
				}
				else if (!expected.valid())
				{
					errors.push_back("missing or corrupt reference " + refPath.string() +
									 " — regenerate explicitly with --update-references");
				}
				else
				{
					CompareThresholds thresholds = scene.thresholds;
					if (smoke)
					{
						thresholds.maxMeanAbsError *= 5.0;
						thresholds.maxRmsError *= 5.0;
						thresholds.maxHotPixelRatio = 0.10;
					}
					const ImageMetrics metrics =
						visual::compareImages(actual, expected, thresholds.hotPixelThreshold);
					const bool pass = metrics.comparable() && visual::withinTolerance(metrics, thresholds);
					if (!pass)
					{
						errors.push_back("reference mismatch: mean_abs=" + std::to_string(metrics.meanAbsError) +
										 " rms=" + std::to_string(metrics.rmsError) +
										 " hot=" + std::to_string(metrics.hotPixelRatio));
						visual::writePng((sceneOut / "actual.png").string(), actual);
						visual::writePng((sceneOut / "expected.png").string(), expected);
						visual::writePng((sceneOut / "diff.png").string(),
										 visual::makeDiffImage(actual, expected));
						writeText(sceneOut / "metrics.txt", formatMetrics(metrics, thresholds, false));
					}
				}
			}

			if (errors.empty())
			{
				std::cout << "  PASS " << scene.name << "\n";
			}
			else
			{
				++failures;
				if (actual.valid())
					visual::writePng((sceneOut / "actual.png").string(), actual);
				std::string report;
				for (const std::string &error : errors)
				{
					report += error + "\n";
					std::cerr << "  FAIL " << scene.name << ": " << error << "\n";
				}
				writeText(sceneOut / "errors.txt", report);
			}
		}
		catch (const std::exception &e)
		{
			++failures;
			std::cerr << "  FAIL " << scene.name << ": exception: " << e.what() << "\n";
		}
	}

	// "resize_check" and "auto_exposure_adaptation" are valid selections too —
	// only fail when some real scene name matched nothing.
	const bool resizeRequested =
		std::find(onlyScenes.begin(), onlyScenes.end(), "resize_check") != onlyScenes.end();
	const bool adaptationRequested =
		std::find(onlyScenes.begin(), onlyScenes.end(), "auto_exposure_adaptation") != onlyScenes.end();
	const bool meterRequested =
		std::find(onlyScenes.begin(), onlyScenes.end(), "auto_exposure_meter") != onlyScenes.end();
	const bool underwaterOpticsRequested =
		std::find(onlyScenes.begin(), onlyScenes.end(), "underwater_optics") != onlyScenes.end();
	const bool underwaterExposureRequested =
		std::find(onlyScenes.begin(), onlyScenes.end(), "underwater_exposure") != onlyScenes.end();
	const bool waterSurfaceTermsRequested =
		std::find(onlyScenes.begin(), onlyScenes.end(), "water_surface_terms") != onlyScenes.end();
	const bool godrayAlignmentRequested =
		std::find(onlyScenes.begin(), onlyScenes.end(), "godray_alignment") != onlyScenes.end();
	const bool hiddenSectionsRequested =
		std::find(onlyScenes.begin(), onlyScenes.end(), "hidden_sections") != onlyScenes.end();
	const bool shadowReceiversRequested =
		std::find(onlyScenes.begin(), onlyScenes.end(), "shadow_receivers") != onlyScenes.end();
	const bool halfCloudsRequested =
		std::find(onlyScenes.begin(), onlyScenes.end(), "half_size_clouds") != onlyScenes.end();
	const bool screenRequested =
		std::find(onlyScenes.begin(), onlyScenes.end(), "screen_space") != onlyScenes.end();
	const bool renderScalePerfRequested =
		std::find(onlyScenes.begin(), onlyScenes.end(), "render_scale_perf") != onlyScenes.end();
    const bool materialChecksRequested =
        std::find(onlyScenes.begin(), onlyScenes.end(), "material_surface") != onlyScenes.end();
    if (onlyScenes.empty() || materialChecksRequested)
    {
        try { failures += runMaterialSurfaceChecks(harness, outDir); }
        catch (const std::exception &e)
        {
            std::cerr << "  FAIL material_surface: " << e.what() << '\n';
            ++failures;
        }
    }
	const bool itemChecksRequested =
		std::find(onlyScenes.begin(), onlyScenes.end(), "item_rendering_checks") != onlyScenes.end();
	if (ranScenes == 0 && !onlyScenes.empty() && !resizeRequested && !adaptationRequested &&
		!meterRequested && !underwaterOpticsRequested && !underwaterExposureRequested &&
		!waterSurfaceTermsRequested && !godrayAlignmentRequested && !itemChecksRequested && !screenRequested && !hiddenSectionsRequested && !shadowReceiversRequested && !halfCloudsRequested &&
		!renderScalePerfRequested && !materialChecksRequested)
	{
		std::cerr << "FAIL: --scene";
		for (const std::string &name : onlyScenes)
			std::cerr << " " << name;
		std::cerr << " matched no scene (valid names: lod_relief, noon_terrain, cascade_transition, cave_emissive,"
					 " water_shore, sunset, midnight, mob_lighting, underwater, underwater_deep,"
					 " auto_exposure_noon, auto_exposure_cave, auto_exposure_adaptation,"
					 " auto_exposure_meter, underwater_optics, underwater_exposure,"
					 " water_surface_terms, godray_alignment, water_shallow_top, water_shallow_grazing,"
					 " water_deep_horizon, water_flight, water_reflect_edge, water_sky_gap, water_cave_pool, water_cave_lava,"
					 " deep_cave_lake, cave_basin, cave_submerged_lava, fog_frost_dawn, fog_dry_sunset, fog_cave_entrance, skylight_overhang,"
					 " river_steps, river_lake, river_confluence, river_mouth, water_review,"
					 " aa_silhouette, aa_silhouette_off, aa_closeup, aa_closeup_off,"
					 " item_entities, item_population, item_max_population,"
					 " item_rendering_checks, material_surface, resize_check, screen_space, render_scale_perf)\n";
		++failures;
	}

	// Live shadow-map resize smoke (issue #137 review): render terrain+mobs
	// at 1024, resize to 2048 through the production deferred path, render
	// again — must stay deterministic and validation-clean. This is the
	// regression gate for the stale-sampler descriptor bug found during
	// development (the recreated sampler must reach the mob sets).
	if (onlyScenes.empty() || resizeRequested)
	{
		std::cout << "[resize-check] 1024 -> 2048 with terrain + mobs\n";
		try
		{
			const long before = harness.validationErrors();
			harness.beginScene(4217);
			harness.post() = PostProcessSettings{};
			// Manual exposure here too (issue #140): the adaptation would
			// advance between the two post-resize frames and trip the
			// bit-identical check — resize-check pins the shadow-map change,
			// not exposure.
			harness.post().autoExposureEnabled = false;
			harness.shader() = ShaderParameters{};
			harness.shader().dayTime = 0.30f;
			deriveSceneAtmosphere(harness.shader(), harness.renderSettings().maxRenderDistance);
			harness.camera().setPosition(glm::vec3(8.f, 96.f, 8.f));
			harness.camera().setYawPitch(225.f, -25.f);
			harness.buildArea(harness.camera().getPosition(), 3);
			std::vector<entities::MobRenderState> mobs;
			mobs.push_back({entities::MobSpecies::Cow, glm::vec3(6.f, 90.f, 10.f), 0.f, 0.f, 0.f, 0.f, 0.f});
			const visual::RgbaImage beforeResize = harness.renderFrame(5.f, mobs);
			harness.post().shadowMapSize = 2048; // engine applies this deferred in the real loop
			harness.renderer().applyShadowMapSize(2048);
			const visual::RgbaImage after = harness.renderFrame(5.f, mobs);
			const visual::RgbaImage after2 = harness.renderFrame(5.f, mobs);
			if (!beforeResize.valid() || !after.valid())
			{
				std::cerr << "  FAIL resize-check: invalid render\n";
				++failures;
			}
			else if (!std::equal(after.pixels.begin(), after.pixels.end(), after2.pixels.begin()))
			{
				std::cerr << "  FAIL resize-check: nondeterministic after resize\n";
				++failures;
			}
			else if (beforeResize.pixels == after.pixels)
			{
				std::cerr << "  FAIL resize-check: 2048 render identical to 1024 (filter radius did not change)\n";
				++failures;
			}
			else if (harness.lastNonFiniteSamples() > 0)
			{
				std::cerr << "  FAIL resize-check: non-finite HDR samples after resize\n";
				++failures;
			}
			else if (harness.validationErrors() - before != 0)
			{
				std::cerr << "  FAIL resize-check: " << harness.validationErrors() - before
						  << " validation error(s) during resize rendering\n";
				++failures;
			}
			else
				std::cout << "  PASS resize-check\n";
			harness.post().shadowMapSize = 1024;
			harness.renderer().applyShadowMapSize(1024);
		}
		catch (const std::exception &e)
		{
			std::cerr << "  FAIL resize-check: exception: " << e.what() << "\n";
			++failures;
		}
	}
	// Gameplay item rendering checks (stabilization Phase 6): semantic
	// assertions on interpolation, culling, atlas reload, the population cap
	// and the world-reload epoch barrier. Runs with the full suite or via
	// --scene item_rendering_checks; no goldens involved.
	if (onlyScenes.empty() || itemChecksRequested)
	{
		std::cout << "[item-rendering-checks] interpolation / culling / atlas reload / cap / epoch reset\n";
		try
		{
			failures += runItemRenderingChecks(harness, outDir);
		}
		catch (const std::exception &e)
		{
			std::cerr << "  FAIL item-rendering-checks: exception: " << e.what() << "\n";
			++failures;
		}
	}

	// AO camera-motion stability (issue #138): cheap deterministic numeric
	// check on the noon_terrain setup — runs in both smoke and strict modes,
	// and honors a --scene filter only when it excludes noon_terrain.
	if (onlyScenes.empty() ||
		std::find(onlyScenes.begin(), onlyScenes.end(), "noon_terrain") != onlyScenes.end())
		failures += runAoMotionCheck(harness, scenes, outDir);

	// God-ray sun alignment (issue #158): the projected sun feeding the god
	// ray pass must follow the negative-height scene viewport convention.
	// Runs with the full suite or via --scene godray_alignment.
	if (onlyScenes.empty() || godrayAlignmentRequested)
	{
		std::cout << "[godray-alignment] sunset ray energy vs projected/mirrored sun" << std::endl;
		try
		{
			failures += runGodRayAlignmentCheck(harness, scenes, outDir);
		}
		catch (const std::exception &e)
		{
			std::cerr << "  FAIL godray-alignment: exception: " << e.what() << std::endl;
			++failures;
		}
	}

	// Auto-exposure checks (issue #140): GPU-exercised, verified through the
	// on-demand debug readout. Each runs with the full suite or when requested
	// by name (--scene auto_exposure_meter / --scene auto_exposure_adaptation).
	if (onlyScenes.empty() || meterRequested)
	{
		std::cout << "[auto-exposure-meter] synthetic HDR meter values" << std::endl;
		try
		{
			if (runExposureMeterCheck(harness) != 0)
				++failures;
		}
		catch (const std::exception &e)
		{
			std::cerr << "  FAIL auto-exposure-meter: exception: " << e.what() << std::endl;
			++failures;
		}
	}
	if (onlyScenes.empty() || adaptationRequested)
	{
		std::cout << "[auto-exposure-adaptation] dark-room temporal adaptation" << std::endl;
		try
		{
			if (runAdaptationCheck(harness) != 0)
				++failures;
		}
		catch (const std::exception &e)
		{
			std::cerr << "  FAIL auto-exposure-adaptation: exception: " << e.what() << std::endl;
			++failures;
		}
	}
	// Underwater medium checks (issue #144): optical path vs depth, and the
	// no-feedback contract with the #140 auto exposure.
	if (onlyScenes.empty() || underwaterOpticsRequested)
	{
		std::cout << "[underwater-optics] near-surface vs deep upward view" << std::endl;
		try
		{
			if (runUnderwaterOpticsCheck(harness) != 0)
				++failures;
		}
		catch (const std::exception &e)
		{
			std::cerr << "  FAIL underwater-optics: exception: " << e.what() << std::endl;
			++failures;
		}
	}
	if (onlyScenes.empty() || underwaterExposureRequested)
	{
		std::cout << "[underwater-exposure] medium + auto-exposure no-feedback" << std::endl;
		try
		{
			if (runUnderwaterAutoExposureCheck(harness) != 0)
				++failures;
		}
		catch (const std::exception &e)
		{
			std::cerr << "  FAIL underwater-exposure: exception: " << e.what() << std::endl;
			++failures;
		}
	}
	// Water surface-term diagnostics (water surface rework): numeric checks of
	// the reconstructed surface terms through the dedicated debug views.
	if (onlyScenes.empty() || waterSurfaceTermsRequested)
	{
		std::cout << "[water-surface-terms] wave normal / optical path / Fresnel views" << std::endl;
		try
		{
			if (runWaterSurfaceTermsCheck(harness) != 0)
				++failures;
		}
		catch (const std::exception &e)
		{
			std::cerr << "  FAIL water-surface-terms: exception: " << e.what() << std::endl;
			++failures;
		}
	}

	if (onlyScenes.empty() || hiddenSectionsRequested)
	{
		try { checkHiddenSections(harness); }
		catch (const std::exception &e)
		{
			std::cerr << "FAIL hidden-sections: " << e.what() << std::endl;
			++failures;
		}
	}

	if (onlyScenes.empty() || shadowReceiversRequested)
	{
		try { checkShadowReceivers(harness); }
		catch (const std::exception &e)
		{
			std::cerr << "FAIL shadow-receivers: " << e.what() << std::endl;
			++failures;
		}
	}

	if (onlyScenes.empty() || halfCloudsRequested)
	{
		try { checkHalfSizeClouds(harness, outDir); }
		catch (const std::exception &e)
		{
			std::cerr << "FAIL half-size-clouds: " << e.what() << std::endl;
			++failures;
		}
	}

	if (onlyScenes.empty() || screenRequested)
	{
		try { checkScreenSpace(harness, outDir); }
		catch (const std::exception &e)
		{
			std::cerr << "FAIL screen-space: " << e.what() << std::endl;
			++failures;
		}
	}

	if (onlyScenes.empty() || renderScalePerfRequested)
	{
		try { checkRenderScaleAndPerformance(harness); }
		catch (const std::exception &e)
		{
			std::cerr << "FAIL render-scale-perf: " << e.what() << std::endl;
			++failures;
		}
	}

	const long renderValidationErrors = harness.validationErrors() - baselineValidation;
	if (renderValidationErrors > 0)
	{
		std::cerr << "FAIL: " << renderValidationErrors << " Vulkan validation error(s) during rendering\n";
		++failures;
	}
	harness.shutdown();

	if (failures == 0)
	{
		std::cout << "ft_vox_visual_tests: OK (" << ranScenes << " scene(s) "
				  << (updateReferences ? std::to_string(updated) + " reference(s) updated"
									   : "within tolerance")
				  << ")\n";
		return 0;
	}
	std::cout << "ft_vox_visual_tests: FAILED (" << failures << " failure(s)); artifacts in "
			  << fs::absolute(outDir).string() << "\n";
	return 1;
}
