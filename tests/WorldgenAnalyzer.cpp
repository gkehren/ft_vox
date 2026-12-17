#include "WorldgenAnalyzer.hpp"

#include <Block/BlockTraits.hpp>
#include <Chunk/BiomeRegionGrid.hpp>
#include <Chunk/ChunkBorders.hpp>
#include <Chunk/Drainage.hpp>
#include <Engine/DeveloperUiBiomeMap.hpp>

#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <limits>
#include <numeric>
#include <map>
#include <queue>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#define PSAPI_VERSION 2
#include <windows.h>
#include <psapi.h>
#else
#include <sys/resource.h>
#endif

namespace worldgen_analyzer
{
namespace
{

constexpr const char *kReliefProfileNames[static_cast<size_t>(worldgen::Relief::Count)] = {
	"rolling", "plateau", "massif", "canyon", "cliffs", "basin"};

constexpr const char *kOreNames[8] = {
	"coal", "iron", "copper", "gold",
	"lapis", "redstone", "diamond", "emerald"};

constexpr int kOreDepthBounds[6] = {0, 16, 32, 64, 128, CHUNK_HEIGHT};

bool isOceanBiome(BiomeType b)
{
	return b == BIOME_OCEAN || b == BIOME_FROZEN_OCEAN || b == BIOME_CORAL_REEF;
}

bool isRiverBiome(BiomeType b)
{
	return b == BIOME_RIVER || b == BIOME_FROZEN_RIVER;
}

bool isRareBiome(BiomeType b)
{
	return b == BIOME_ICE_SPIKES || b == BIOME_GLACIER || b == BIOME_VOLCANIC ||
		   b == BIOME_OASIS || b == BIOME_MUSHROOM_FIELDS || b == BIOME_CORAL_REEF;
}

bool isLogBlock(TextureType t)
{
	switch (t)
	{
	case OAK_LOG:
	case BIRCH_LOG:
	case SPRUCE_LOG:
	case JUNGLE_LOG:
	case ACACIA_LOG:
	case DARK_OAK_LOG:
	case CHERRY_LOG:
	case MANGROVE_LOG:
		return true;
	default:
		return false;
	}
}

bool isSmallVegBlock(TextureType t)
{
	switch (t)
	{
	case SHORT_GRASS:
	case FERN:
	case WILDFLOWER:
	case DRY_SHRUB:
	case LILY_PAD:
		return true;
	default:
		return false;
	}
}

bool isGroundPropBlock(TextureType t)
{
	switch (t)
	{
	case COBBLESTONE:
	case MOSSY_COBBLESTONE:
	case CACTUS:
	case BAMBOO_STALK:
	case RED_MUSHROOM_BLOCK:
	case BROWN_MUSHROOM_BLOCK:
	case MUSHROOM_STEM:
		return true;
	default:
		return false;
	}
}

bool isAquaticVegBlock(TextureType t)
{
	return t == KELP || t == KELP_TOP || t == SEAGRASS;
}

int oreGroupOf(TextureType type)
{
	switch (type)
	{
	case COAL_ORE:
	case DEEPSLATE_COAL_ORE:
		return 0;
	case IRON_ORE:
	case DEEPSLATE_IRON_ORE:
		return 1;
	case COPPER_ORE:
	case DEEPSLATE_COPPER_ORE:
		return 2;
	case GOLD_ORE:
	case DEEPSLATE_GOLD_ORE:
		return 3;
	case LAPIS_ORE:
	case DEEPSLATE_LAPIS_ORE:
		return 4;
	case REDSTONE_ORE:
	case DEEPSLATE_REDSTONE_ORE:
		return 5;
	case DIAMOND_ORE:
	case DEEPSLATE_DIAMOND_ORE:
		return 6;
	case EMERALD_ORE:
	case DEEPSLATE_EMERALD_ORE:
		return 7;
	default:
		return -1;
	}
}

int chunkVoxelIndex(int x, int y, int z)
{
	return y * CHUNK_SIZE * CHUNK_SIZE + z * CHUNK_SIZE + x;
}

bool isActiveDrainageNode(const worldgen::DrainageNode &n)
{
	return n.active(TerrainGenerator::SEA_LEVEL);
}

const char *connectivityStatusName(ConnectivityStatus s)
{
	switch (s)
	{
	case ConnectivityStatus::NoEligibleLinks: return "no_eligible_links";
	case ConnectivityStatus::Measured: return "measured";
	case ConnectivityStatus::Failed: return "failed";
	}
	return "unknown";
}

size_t nearestRankIndex(size_t n, double p)
{
	if (n <= 1)
		return 0;
	if (p <= 0.0)
		return 0;
	if (p >= 1.0)
		return n - 1;
	const double rank = std::ceil(p * static_cast<double>(n));
	const size_t idx = (rank >= 1.0) ? static_cast<size_t>(rank) - 1u : 0u;
	return std::min(idx, n - 1u);
}

uint32_t crc32Update(uint32_t crc, const uint8_t *data, size_t len)
{
	static const std::array<uint32_t, 256> table = [] {
		std::array<uint32_t, 256> t{};
		for (uint32_t i = 0; i < 256; ++i)
		{
			uint32_t c = i;
			for (int k = 0; k < 8; ++k)
				c = (c & 1u) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
			t[i] = c;
		}
		return t;
	}();
	uint32_t c = crc ^ 0xFFFFFFFFu;
	for (size_t i = 0; i < len; ++i)
		c = table[(c ^ data[i]) & 0xFFu] ^ (c >> 8);
	return c ^ 0xFFFFFFFFu;
}

void appendBe32(std::vector<uint8_t> &out, uint32_t v)
{
	out.push_back(static_cast<uint8_t>((v >> 24) & 0xFFu));
	out.push_back(static_cast<uint8_t>((v >> 16) & 0xFFu));
	out.push_back(static_cast<uint8_t>((v >> 8) & 0xFFu));
	out.push_back(static_cast<uint8_t>(v & 0xFFu));
}

void appendPngChunk(std::vector<uint8_t> &out, const char type[4],
					const std::vector<uint8_t> &payload)
{
	appendBe32(out, static_cast<uint32_t>(payload.size()));
	const size_t crcStart = out.size();
	out.insert(out.end(), type, type + 4);
	out.insert(out.end(), payload.begin(), payload.end());
	const uint32_t crc = crc32Update(0u, out.data() + crcStart, out.size() - crcStart);
	appendBe32(out, crc);
}

uint8_t clampByte(double v)
{
	return static_cast<uint8_t>(std::clamp(std::lround(v), 0l, 255l));
}

std::array<uint8_t, 3> lerpRgb(const std::array<uint8_t, 3> &a,
							   const std::array<uint8_t, 3> &b, double t)
{
	const double u = std::clamp(t, 0.0, 1.0);
	return {
		clampByte(a[0] + (b[0] - a[0]) * u),
		clampByte(a[1] + (b[1] - a[1]) * u),
		clampByte(a[2] + (b[2] - a[2]) * u)};
}

std::array<uint8_t, 3> hypsometricColor(int height, int waterLevel)
{
	constexpr int sea = TerrainGenerator::SEA_LEVEL;
	if (waterLevel > 0 && height < waterLevel)
	{
		if (waterLevel > sea)
		{
			const double t = std::clamp(double(waterLevel - sea) / 60.0, 0.0, 1.0);
			return lerpRgb({45, 165, 225}, {125, 220, 250}, t);
		}
		const double depth = std::clamp(double(sea - height) / 48.0, 0.0, 1.0);
		return lerpRgb({52, 130, 198}, {12, 36, 84}, depth);
	}
	if (height <= sea + 2)
		return lerpRgb({206, 195, 145}, {132, 178, 92}, double(height - sea) / 2.0);
	if (height <= 92)
		return lerpRgb({110, 168, 82}, {62, 130, 62}, double(height - (sea + 2)) / 26.0);
	if (height <= 128)
		return lerpRgb({138, 152, 82}, {178, 142, 92}, double(height - 92) / 36.0);
	if (height <= 170)
		return lerpRgb({165, 126, 86}, {128, 122, 118}, double(height - 128) / 42.0);
	return lerpRgb({136, 134, 138}, {244, 246, 252}, double(height - 170) / 55.0);
}

std::array<uint8_t, 3> continentalityColor(float c)
{
	if (c < -0.50f)
		return lerpRgb({14, 34, 82}, {38, 92, 168}, (c + 1.0f) / 0.50f);
	if (c < -0.18f)
		return lerpRgb({44, 120, 190}, {140, 200, 224}, (c + 0.50f) / 0.32f);
	if (c < 0.12f)
		return lerpRgb({224, 212, 158}, {152, 194, 114}, (c + 0.18f) / 0.30f);
	return lerpRgb({152, 194, 114}, {136, 78, 42}, (c - 0.12f) / 0.78f);
}

std::array<uint8_t, 3> climateColor(float temp, float humid, bool ocean)
{
	const double t = std::clamp((double(temp) + 1.0) * 0.5, 0.0, 1.0);
	const double h = std::clamp((double(humid) + 1.0) * 0.5, 0.0, 1.0);
	const auto cold = lerpRgb({205, 224, 238}, {72, 132, 156}, h);
	const auto hot = lerpRgb({234, 182, 92}, {38, 154, 72}, h);
	auto c = lerpRgb(cold, hot, t);
	if (ocean)
	{
		c[0] = clampByte(c[0] * 0.45 + 16.0);
		c[1] = clampByte(c[1] * 0.45 + 32.0);
		c[2] = clampByte(c[2] * 0.45 + 58.0);
	}
	return c;
}

std::array<uint8_t, 3> reliefProfileColor(
	const std::array<float, static_cast<size_t>(worldgen::Relief::Count)> &w)
{
	constexpr std::array<std::array<uint8_t, 3>, 6> kPalette = {{
		{118, 184, 112}, // Rolling
		{226, 178, 76},  // Plateau
		{196, 68, 92},   // Massif
		{222, 114, 48},  // Canyon
		{96, 132, 198},  // Cliffs
		{64, 176, 168},  // Basin
	}};
	double r = 0.0, g = 0.0, b = 0.0, sum = 0.0;
	for (size_t i = 0; i < w.size(); ++i)
	{
		r += w[i] * kPalette[i][0];
		g += w[i] * kPalette[i][1];
		b += w[i] * kPalette[i][2];
		sum += w[i];
	}
	if (sum <= 1e-6)
		return kPalette[0];
	return {clampByte(r / sum), clampByte(g / sum), clampByte(b / sum)};
}

void setPixel(std::vector<uint8_t> &rgb, int w, int h, int x, int z,
			  const std::array<uint8_t, 3> &col)
{
	if (x < 0 || x >= w || z < 0 || z >= h)
		return;
	const size_t idx = (static_cast<size_t>(z) * static_cast<size_t>(w) + static_cast<size_t>(x)) * 3;
	rgb[idx + 0] = col[0];
	rgb[idx + 1] = col[1];
	rgb[idx + 2] = col[2];
}

void drawLine(std::vector<uint8_t> &rgb, int w, int h,
			  int x0, int y0, int x1, int y1,
			  const std::array<uint8_t, 3> &col, int thickness)
{
	int dx = std::abs(x1 - x0);
	int sx = x0 < x1 ? 1 : -1;
	int dy = -std::abs(y1 - y0);
	int sy = y0 < y1 ? 1 : -1;
	int err = dx + dy;
	for (;;)
	{
		for (int oy = -thickness; oy <= thickness; ++oy)
			for (int ox = -thickness; ox <= thickness; ++ox)
				if (ox * ox + oy * oy <= thickness * thickness)
					setPixel(rgb, w, h, x0 + ox, y0 + oy, col);
		if (x0 == x1 && y0 == y1)
			break;
		const int e2 = 2 * err;
		if (e2 >= dy)
		{
			err += dy;
			x0 += sx;
		}
		if (e2 <= dx)
		{
			err += dx;
			y0 += sy;
		}
	}
}

void drawDot(std::vector<uint8_t> &rgb, int w, int h, int cx, int cz, int radius,
			 const std::array<uint8_t, 3> &col)
{
	for (int dz = -radius; dz <= radius; ++dz)
		for (int dx = -radius; dx <= radius; ++dx)
			if (dx * dx + dz * dz <= radius * radius)
				setPixel(rgb, w, h, cx + dx, cz + dz, col);
}

std::string jsonEscape(std::string_view s)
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

std::string fmtNum(double v, int prec = 4)
{
	if (!std::isfinite(v))
		return "0";
	std::ostringstream os;
	os << std::fixed << std::setprecision(prec) << v;
	return os.str();
}

void writeQuantilesJson(std::ostringstream &os, const QuantileStats &q, int prec = 4)
{
	os << "{\"count\":" << q.count
	   << ",\"min\":" << fmtNum(q.min, prec)
	   << ",\"p05\":" << fmtNum(q.p05, prec)
	   << ",\"p25\":" << fmtNum(q.p25, prec)
	   << ",\"p50\":" << fmtNum(q.p50, prec)
	   << ",\"p75\":" << fmtNum(q.p75, prec)
	   << ",\"p90\":" << fmtNum(q.p90, prec)
	   << ",\"p95\":" << fmtNum(q.p95, prec)
	   << ",\"p99\":" << fmtNum(q.p99, prec)
	   << ",\"max\":" << fmtNum(q.max, prec)
	   << ",\"mean\":" << fmtNum(q.mean, prec)
	   << ",\"stddev\":" << fmtNum(q.stddev, prec) << "}";
}

void writeComponentsJson(std::ostringstream &os, const ConnectedComponentSummary &c)
{
	os << "{\"total\":" << c.totalComponents
	   << ",\"interior\":" << c.interiorComponents
	   << ",\"boundary_censored\":" << c.boundaryComponents
	   << ",\"single_sample_interior\":" << c.singleSampleInteriorComponents
	   << ",\"interior_area_blocks2\":{\"min\":" << c.interiorAreaMin
	   << ",\"p50\":" << c.interiorAreaP50
	   << ",\"p90\":" << c.interiorAreaP90
	   << ",\"max\":" << c.interiorAreaMax
	   << ",\"mean\":" << fmtNum(c.interiorAreaMean, 2) << "}"
	   << ",\"all_max_area_blocks2\":" << c.allMaxArea << "}";
}

bool parseIntArg(const char *s, int &out)
{
	if (!s || !*s)
		return false;
	const std::string_view sv(s);
	const auto r = std::from_chars(sv.data(), sv.data() + sv.size(), out);
	return r.ec == std::errc{} && r.ptr == sv.data() + sv.size();
}

struct ReusableChunkBuffers
{
	std::vector<Voxel> voxels;
	ChunkNeighborBorders borders;
	std::array<BiomeType, CHUNK_SIZE * CHUNK_SIZE> biomes{};
	std::array<int, CHUNK_SIZE * CHUNK_SIZE> heightMap{};
	std::array<uint32_t, CHUNK_SIZE * CHUNK_SIZE> grass{};
	std::array<uint32_t, CHUNK_SIZE * CHUNK_SIZE> foliage{};

	ReusableChunkBuffers() : voxels(CHUNK_VOLUME) {}

	ChunkGenerationTarget target()
	{
		return ChunkGenerationTarget{
			.voxels = std::span<Voxel, CHUNK_VOLUME>(voxels),
			.borders = &borders,
			.biomes = biomes,
			.heightMap = heightMap,
			.grassColors = grass,
			.foliageColors = foliage};
	}

	static size_t approxBytes()
	{
		return CHUNK_VOLUME * sizeof(Voxel) + sizeof(ChunkNeighborBorders) +
			   CHUNK_SIZE * CHUNK_SIZE * (sizeof(BiomeType) + sizeof(int) + 2 * sizeof(uint32_t));
	}
};

} // namespace

QuantileStats computeQuantiles(std::vector<double> values)
{
	QuantileStats q{};
	if (values.empty())
		return q;
	std::sort(values.begin(), values.end());
	const size_t n = values.size();
	q.count = n;
	q.min = values.front();
	q.p05 = values[nearestRankIndex(n, 0.05)];
	q.p25 = values[nearestRankIndex(n, 0.25)];
	q.p50 = values[nearestRankIndex(n, 0.50)];
	q.p75 = values[nearestRankIndex(n, 0.75)];
	q.p90 = values[nearestRankIndex(n, 0.90)];
	q.p95 = values[nearestRankIndex(n, 0.95)];
	q.p99 = values[nearestRankIndex(n, 0.99)];
	q.max = values.back();

	double sum = 0.0;
	for (double v : values)
		sum += v;
	q.mean = sum / static_cast<double>(n);
	double var = 0.0;
	for (double v : values)
	{
		const double d = v - q.mean;
		var += d * d;
	}
	q.stddev = std::sqrt(var / static_cast<double>(n));
	return q;
}

ConnectedComponentSummary computeLabelComponents(
	const std::vector<uint8_t> &labels, int width, int height, int step, uint8_t targetLabel)
{
	ConnectedComponentSummary out{};
	if (width <= 0 || height <= 0 || step <= 0 ||
		labels.size() != static_cast<size_t>(width) * static_cast<size_t>(height))
		return out;

	const size_t cellArea = static_cast<size_t>(step) * static_cast<size_t>(step);
	std::vector<uint8_t> visited(labels.size(), 0);
	std::vector<int> queue;
	std::vector<size_t> interiorAreas;

	for (int z = 0; z < height; ++z)
	{
		for (int x = 0; x < width; ++x)
		{
			const int startIdx = z * width + x;
			if (visited[static_cast<size_t>(startIdx)] ||
				labels[static_cast<size_t>(startIdx)] != targetLabel)
				continue;

			queue.clear();
			queue.push_back(startIdx);
			visited[static_cast<size_t>(startIdx)] = 1;
			bool boundary = false;
			for (size_t head = 0; head < queue.size(); ++head)
			{
				const int cur = queue[head];
				const int cx = cur % width;
				const int cz = cur / width;
				if (cx == 0 || cz == 0 || cx == width - 1 || cz == height - 1)
					boundary = true;
				constexpr int kDir[4][2] = {{-1, 0}, {1, 0}, {0, -1}, {0, 1}};
				for (const auto &d : kDir)
				{
					const int nx = cx + d[0];
					const int nz = cz + d[1];
					if (nx < 0 || nx >= width || nz < 0 || nz >= height)
						continue;
					const int nIdx = nz * width + nx;
					if (!visited[static_cast<size_t>(nIdx)] &&
						labels[static_cast<size_t>(nIdx)] == targetLabel)
					{
						visited[static_cast<size_t>(nIdx)] = 1;
						queue.push_back(nIdx);
					}
				}
			}

			const size_t area = queue.size() * cellArea;
			++out.totalComponents;
			out.allMaxArea = std::max(out.allMaxArea, area);
			if (boundary)
			{
				++out.boundaryComponents;
			}
			else
			{
				++out.interiorComponents;
				if (queue.size() == 1)
					++out.singleSampleInteriorComponents;
				interiorAreas.push_back(area);
			}
		}
	}

	if (!interiorAreas.empty())
	{
		std::sort(interiorAreas.begin(), interiorAreas.end());
		out.interiorAreaMin = interiorAreas.front();
		out.interiorAreaP50 = interiorAreas[nearestRankIndex(interiorAreas.size(), 0.50)];
		out.interiorAreaP90 = interiorAreas[nearestRankIndex(interiorAreas.size(), 0.90)];
		out.interiorAreaMax = interiorAreas.back();
		double sum = 0.0;
		for (size_t a : interiorAreas)
			sum += static_cast<double>(a);
		out.interiorAreaMean = sum / static_cast<double>(interiorAreas.size());
	}
	return out;
}

FlowSaturationSummary computeActiveFlowSaturation(
	const std::array<size_t, worldgen::catchmentCap + 1> &activeHistogram, int flowCapValue)
{
	FlowSaturationSummary out{};
	out.flowCapValue = flowCapValue;
	size_t totalActive = 0;
	for (size_t c : activeHistogram)
		totalActive += c;
	out.activeNodes = totalActive;
	if (flowCapValue >= 0 && flowCapValue < static_cast<int>(activeHistogram.size()))
		out.activeSaturatedNodes = activeHistogram[static_cast<size_t>(flowCapValue)];
	if (totalActive > 0)
	{
		out.defined = true;
		out.activeSaturationPct =
			100.0 * static_cast<double>(out.activeSaturatedNodes) / static_cast<double>(totalActive);
	}
	return out;
}

bool checkRasterLinkConnectivity(
	const std::vector<int> &waterLevels, int width, int height,
	int axPx, int azPx, int bxPx, int bzPx, int targetLevel)
{
	if (width <= 0 || height <= 0 ||
		waterLevels.size() != static_cast<size_t>(width) * static_cast<size_t>(height))
		return false;
	if (axPx < 0 || axPx >= width || azPx < 0 || azPx >= height ||
		bxPx < 0 || bxPx >= width || bzPx < 0 || bzPx >= height)
		return false;

	const int startLevel = waterLevels[static_cast<size_t>(azPx) * static_cast<size_t>(width) +
									   static_cast<size_t>(axPx)];
	if (startLevel < targetLevel || startLevel <= 0)
		return false;

	const int xLo = std::max(0, std::min(axPx, bxPx) - 52);
	const int xHi = std::min(width - 1, std::max(axPx, bxPx) + 52);
	const int zLo = std::max(0, std::min(azPx, bzPx) - 52);
	const int zHi = std::min(height - 1, std::max(azPx, bzPx) + 52);
	const int bw = xHi - xLo + 1;
	const int bh = zHi - zLo + 1;
	std::vector<int> bestSeen(static_cast<size_t>(bw) * static_cast<size_t>(bh), -1);
	std::queue<std::pair<int, int>> q;
	q.emplace(axPx, azPx);
	bestSeen[static_cast<size_t>(azPx - zLo) * static_cast<size_t>(bw) +
			 static_cast<size_t>(axPx - xLo)] = startLevel;
	while (!q.empty())
	{
		const auto [ux, uz] = q.front();
		q.pop();
		if (ux == bxPx && uz == bzPx)
			return true;
		const int curLvl = bestSeen[static_cast<size_t>(uz - zLo) * static_cast<size_t>(bw) +
									static_cast<size_t>(ux - xLo)];
		constexpr int kDir4[4][2] = {{1, 0}, {-1, 0}, {0, 1}, {0, -1}};
		for (const auto &dir : kDir4)
		{
			const int vx = ux + dir[0];
			const int vz = uz + dir[1];
			if (vx < xLo || vx > xHi || vz < zLo || vz > zHi)
				continue;
			const int lvl = waterLevels[static_cast<size_t>(vz) * static_cast<size_t>(width) +
										static_cast<size_t>(vx)];
			if (lvl < targetLevel || lvl > curLvl)
				continue;
			int &seen = bestSeen[static_cast<size_t>(vz - zLo) * static_cast<size_t>(bw) +
								 static_cast<size_t>(vx - xLo)];
			if (lvl <= seen)
				continue;
			seen = lvl;
			q.emplace(vx, vz);
		}
	}
	return false;
}

bool validateAnalyzerConfig(const AnalyzerConfig &config, std::string &outError)
{
	outError.clear();
	if (config.width < kMinGridDim || config.width > kMaxGridDim ||
		config.height < kMinGridDim || config.height > kMaxGridDim)
	{
		outError = "width/height must be in 4..1024";
		return false;
	}
	if (config.step < kMinStep || config.step > kMaxStep)
	{
		outError = "step must be in 1..1024";
		return false;
	}
	if (config.chunkGrid < 0 || config.chunkGrid > kMaxChunkGrid)
	{
		outError = "chunkGrid must be in 0..64";
		return false;
	}
	if (config.chunkStride < 1 || config.chunkStride > kMaxChunkStride)
	{
		outError = "chunkStride must be in 1..256";
		return false;
	}

	const int64_t halfSpanX = (static_cast<int64_t>(config.width) * static_cast<int64_t>(config.step)) / 2 +
							  static_cast<int64_t>(config.step);
	const int64_t halfSpanZ = (static_cast<int64_t>(config.height) * static_cast<int64_t>(config.step)) / 2 +
							  static_cast<int64_t>(config.step);
	const int64_t absCenterX = std::llabs(static_cast<int64_t>(config.centerX));
	const int64_t absCenterZ = std::llabs(static_cast<int64_t>(config.centerZ));
	if (absCenterX + halfSpanX > kSafeWorldCoordLimit ||
		absCenterZ + halfSpanZ > kSafeWorldCoordLimit)
	{
		outError = "window world coordinates exceed safe supported domain (+/-8,000,000 blocks)";
		return false;
	}

	if (config.chunkGrid > 0)
	{
		const int64_t chunkReach = static_cast<int64_t>(config.chunkGrid) *
								   static_cast<int64_t>(config.chunkStride) *
								   static_cast<int64_t>(CHUNK_SIZE);
		if (absCenterX + chunkReach > kSafeWorldCoordLimit ||
			absCenterZ + chunkReach > kSafeWorldCoordLimit)
		{
			outError = "chunk voxel audit coordinates exceed safe supported domain (+/-8,000,000 blocks)";
			return false;
		}
	}
	return true;
}

bool validatePerfConfig(const PerfBenchmarkConfig &config, std::string &outError)
{
	outError.clear();
	if (config.chunkGrid < 2 || config.chunkGrid > kMaxChunkGrid)
	{
		outError = "chunkGrid must be in 2..64";
		return false;
	}
	if (config.dispersedStride < 1 || config.dispersedStride > kMaxChunkStride)
	{
		outError = "dispersedStride must be in 1..256";
		return false;
	}
	if (config.microChunkSamples < 1 || config.microChunkSamples > 512)
	{
		outError = "microChunkSamples must be in 1..512";
		return false;
	}
	if (config.pointSamples < 1 || config.pointSamples > 10000)
	{
		outError = "pointSamples must be in 1..10000";
		return false;
	}
	if (config.mapIterations < 1 || config.mapIterations > 200)
	{
		outError = "mapIterations must be in 1..200";
		return false;
	}
	if (config.mapSize < 16 || config.mapSize > 512)
	{
		outError = "mapSize must be in 16..512";
		return false;
	}
	return true;
}

bool writeRgbPng(const std::string &path, uint32_t width, uint32_t height,
				 const std::vector<uint8_t> &rgb)
{
	if (width == 0 || height == 0 || path.empty() ||
		rgb.size() != static_cast<size_t>(width) * static_cast<size_t>(height) * 3)
		return false;

	const std::filesystem::path filePath(path);
	if (!filePath.parent_path().empty())
	{
		std::error_code ec;
		std::filesystem::create_directories(filePath.parent_path(), ec);
		if (ec)
			return false;
	}

	const size_t rowBytes = static_cast<size_t>(width) * 3;
	const size_t rawSize = static_cast<size_t>(height) * (rowBytes + 1);
	std::vector<uint8_t> raw;
	raw.reserve(rawSize);
	uint32_t adlerA = 1;
	uint32_t adlerB = 0;
	auto updateAdler = [&](uint8_t b) {
		adlerA = (adlerA + b) % 65521u;
		adlerB = (adlerB + adlerA) % 65521u;
	};
	for (uint32_t y = 0; y < height; ++y)
	{
		raw.push_back(0);
		updateAdler(0);
		const uint8_t *src = rgb.data() + static_cast<size_t>(y) * rowBytes;
		for (size_t i = 0; i < rowBytes; ++i)
		{
			raw.push_back(src[i]);
			updateAdler(src[i]);
		}
	}

	std::vector<uint8_t> idat;
	idat.reserve(raw.size() + (raw.size() / 65535 + 1) * 5 + 6);
	idat.push_back(0x78);
	idat.push_back(0x01);

	size_t offset = 0;
	while (offset < raw.size())
	{
		const size_t remaining = raw.size() - offset;
		const uint16_t chunkLen = static_cast<uint16_t>(std::min<size_t>(remaining, 65535u));
		const bool finalBlock = (offset + chunkLen == raw.size());
		idat.push_back(finalBlock ? 0x01u : 0x00u);
		idat.push_back(static_cast<uint8_t>(chunkLen & 0xFFu));
		idat.push_back(static_cast<uint8_t>((chunkLen >> 8) & 0xFFu));
		const uint16_t nlen = static_cast<uint16_t>(~chunkLen);
		idat.push_back(static_cast<uint8_t>(nlen & 0xFFu));
		idat.push_back(static_cast<uint8_t>((nlen >> 8) & 0xFFu));
		idat.insert(idat.end(), raw.begin() + static_cast<std::ptrdiff_t>(offset),
					raw.begin() + static_cast<std::ptrdiff_t>(offset + chunkLen));
		offset += chunkLen;
	}
	appendBe32(idat, (adlerB << 16) | adlerA);

	std::vector<uint8_t> ihdr;
	appendBe32(ihdr, width);
	appendBe32(ihdr, height);
	ihdr.insert(ihdr.end(), {8, 2, 0, 0, 0});

	std::vector<uint8_t> png{137, 80, 78, 71, 13, 10, 26, 10};
	appendPngChunk(png, "IHDR", ihdr);
	appendPngChunk(png, "IDAT", idat);
	appendPngChunk(png, "IEND", {});

	std::ofstream out(filePath, std::ios::binary);
	if (!out)
		return false;
	out.write(reinterpret_cast<const char *>(png.data()), static_cast<std::streamsize>(png.size()));
	out.flush();
	return bool(out);
}

uint64_t queryProcessPeakRssBytes()
{
#ifdef _WIN32
	PROCESS_MEMORY_COUNTERS pmc{};
	if (GetProcessMemoryInfo(GetCurrentProcess(), &pmc, sizeof(pmc)))
		return static_cast<uint64_t>(pmc.PeakWorkingSetSize);
	return 0;
#else
	struct rusage ru{};
	if (getrusage(RUSAGE_SELF, &ru) == 0)
	{
#ifdef __APPLE__
		return static_cast<uint64_t>(ru.ru_maxrss);
#else
		return static_cast<uint64_t>(ru.ru_maxrss) * 1024ull;
#endif
	}
	return 0;
#endif
}

// Only count the stage component touching the sink. Bound incoming
// aprons by the maximum radial support of this basin.
// Returns ok=false if the canonical sample query fails so callers never
// treat an unavailable query as a genuinely empty (0-area) basin.
LakeMeasurement measureLake(
	TerrainGenerator &gen, const worldgen::DrainageNode &n,
	const TerrainGenerator::BiomeCancelCheck &shouldCancel)
{
	const int radius = int(std::ceil(n.radius() * 1.30f));
	const int side = 2 * (radius + 1); // even grids put the center on a column
	const auto grid = makeBiomeRegionGrid(float(n.x), float(n.z), 1.f, side, side);
	if (!grid.valid())
		return {};
	std::vector<TerrainGenerator::TerrainSample> cols;
	if (!gen.getTerrainSampleRegion(grid, cols, nullptr, shouldCancel) ||
		cols.size() != static_cast<size_t>(side) * static_cast<size_t>(side))
		return {};
	const auto first = grid.columnAt(0, 0);
	const int startX = n.x - first.x;
	const int startZ = n.z - first.y;
	if (startX < 0 || startX >= side || startZ < 0 || startZ >= side)
		return {};
	std::queue<int> pending;
	pending.push(startZ * side + startX);
	int area = 0, depth = 0;
	while (!pending.empty())
	{
		const int i = pending.front();
		pending.pop();
		auto &col = cols[static_cast<size_t>(i)];
		const int x = i % side, z = i / side;
		const int dx = first.x + x - n.x, dz = first.y + z - n.z;
		if (col.waterLevel != n.level || !isRiverBiome(col.biome) ||
			dx * dx + dz * dz > radius * radius)
			continue;
		col.waterLevel = 0;
		++area;
		depth = std::max(depth, n.level - col.postErosionHeight);
		if (x) pending.push(i - 1);
		if (z) pending.push(i - side);
		if (x + 1 < side) pending.push(i + 1);
		if (z + 1 < side) pending.push(i + side);
	}
	return {true, area, depth};
}

void recordTerminalLakeMeasurement(
	HydrologyMetrics &hyd, std::vector<double> &areas, std::vector<double> &depths,
	const LakeMeasurement &m)
{
	++hyd.inlandTerminalLakes;
	if (!m.ok)
	{
		++hyd.lakeMeasurementsFailed;
		return;
	}
	++hyd.lakeMeasurementsSucceeded;
	if (m.area == 0)
		++hyd.lakeMeasurementsEmpty;
	areas.push_back(static_cast<double>(m.area));
	depths.push_back(static_cast<double>(m.depth));
}

void recordChainLakeArrival(HydrologyMetrics &hyd, const LakeMeasurement &m)
{
	if (!m.ok)
		++hyd.chainsToUnmeasuredLake;
	else if (m.area >= 2000)
		++hyd.chainsToConnectedLake;
}

std::string classifyLakeMeasurementStatus(const HydrologyMetrics &hyd)
{
	if (hyd.inlandTerminalLakes == 0 && hyd.chainsToUnmeasuredLake == 0)
		return "none";
	if (hyd.lakeMeasurementsFailed == 0 && hyd.chainsToUnmeasuredLake == 0)
		return "complete";
	if (hyd.lakeMeasurementsSucceeded > 0)
		return "partial";
	return "unavailable";
}

bool runAnalysis(const AnalyzerConfig &config, AnalyzerReport &outReport, std::string &outError)
{
	if (!validateAnalyzerConfig(config, outError))
		return false;

	outReport = AnalyzerReport{};
	outReport.config = config;
	outReport.generatorVersion = TerrainGenerator::kGeneratorVersion;

	const BiomeRegionGrid grid = makeBiomeRegionGrid(
		static_cast<float>(config.centerX), static_cast<float>(config.centerZ),
		static_cast<float>(config.step), config.width, config.height);
	if (!grid.valid())
	{
		outError = "constructed BiomeRegionGrid is invalid";
		return false;
	}
	const glm::ivec2 minCol = grid.columnAt(0, 0);
	const glm::ivec2 maxCol = grid.columnAt(config.width - 1, config.height - 1);
	if (config.step == 1)
	{
		// Verify exact 1-block spacing across the entire grid despite float32 intermediates.
		if (static_cast<int64_t>(maxCol.x) - static_cast<int64_t>(minCol.x) != config.width - 1 ||
			static_cast<int64_t>(maxCol.y) - static_cast<int64_t>(minCol.y) != config.height - 1)
		{
			outError = "step=1 grid lost exact 1-block spacing due to coordinate precision";
			return false;
		}
	}

	outReport.worldMinX = minCol.x;
	outReport.worldMaxX = maxCol.x;
	outReport.worldMinZ = minCol.y;
	outReport.worldMaxZ = maxCol.y;
	outReport.spanBlocksX = static_cast<double>(static_cast<int64_t>(config.width) * config.step);
	outReport.spanBlocksZ = static_cast<double>(static_cast<int64_t>(config.height) * config.step);
	outReport.areaKm2 = (outReport.spanBlocksX * outReport.spanBlocksZ) / 1.0e6;

	TerrainGenerator gen(config.seed);
	std::vector<TerrainGenerator::TerrainSample> samples;
	const auto t0 = std::chrono::steady_clock::now();
	const bool sampledOk = gen.getTerrainSampleRegion(
		grid, samples, nullptr, {}, &outReport.samplingStats);
	outReport.sampleElapsedMs =
		std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
	if (!sampledOk || samples.size() != static_cast<size_t>(config.width) * static_cast<size_t>(config.height))
	{
		outError = "canonical getTerrainSampleRegion failed";
		return false;
	}

	// Inset > radius: a footprint never leaves its owner cell. Enumerate
	// cells once, independently of pixel spacing or sampling tile boundaries.
	using Plan = TerrainGenerator::Landmark;
	const int firstX = Plan::cellAt(minCol.x), lastX = Plan::cellAt(maxCol.x);
	const int firstZ = Plan::cellAt(minCol.y), lastZ = Plan::cellAt(maxCol.y);
	// Avoid expanding sparse continental presets into millions of proposals.
	// Explicitly report an unavailable layer instead of a partial catalog.
	outReport.landmarksComplete = int64_t(lastX - firstX + 1) * (lastZ - firstZ + 1) <= 4096;
	if (outReport.landmarksComplete)
		for (int z = firstZ; z <= lastZ; ++z)
			for (int x = firstX; x <= lastX; ++x)
			{
				const auto p = gen.landmarkAtCell(x, z);
				if (!p) continue;
				const int rx = p->swapped() ? p->halfDepth() : Plan::radius;
				const int rz = p->swapped() ? Plan::radius : p->halfDepth();
				if (p->x + rx < minCol.x || p->x - rx > maxCol.x ||
					p->z + rz < minCol.y || p->z - rz > maxCol.y) continue;
				const char *family = p->family == Plan::Family::Arch ? "arch" :
					p->family == Plan::Family::Basalt ? "basalt" : "tor";
				outReport.landmarks.push_back({family, p->x, p->y, p->z,
					p->x - rx, p->x + rx, p->z - rz, p->z + rz});
			}

	const int W = config.width;
	const int H = config.height;
	const size_t N = samples.size();

	// -----------------------------------------------------------------------
	// 1. Biome coverage, connected components (with boundary censoring) and fragmentation
	// -----------------------------------------------------------------------
	std::vector<uint8_t> biomeLabels(N, 0);
	std::vector<uint8_t> riverMask(N, 0);
	std::vector<uint8_t> inlandWaterMask(N, 0);
	std::vector<int> waterLevelGrid(N, 0);

	size_t oceanCount = 0, frozenOceanCount = 0, coralCount = 0, beachCount = 0;
	size_t riverCount = 0, inlandWetCount = 0, elevatedWaterCount = 0, landCount = 0;

	std::array<size_t, BIOME_COUNT> biomeCounts{};
	std::array<size_t, static_cast<size_t>(worldgen::Relief::Count)> domReliefCounts{};
	std::array<double, static_cast<size_t>(worldgen::Relief::Count)> reliefWeightSums{};

	std::vector<double> cuts, fills, areas, depths;
	std::vector<double> heightsAll;
	std::vector<double> heightsLand;
	heightsAll.reserve(N);
	heightsLand.reserve(N);
	size_t landAbove120 = 0, landAbove160 = 0, landAbove200 = 0;

	int bestSummitIdx = -1;
	int bestSummitH = -1;
	std::array<int, BIOME_COUNT> firstRareIdx{};
	firstRareIdx.fill(-1);

	for (size_t i = 0; i < N; ++i)
	{
		const auto &s = samples[i];
		const uint8_t b = static_cast<uint8_t>(s.biome);
		biomeLabels[i] = b;
		waterLevelGrid[i] = s.waterLevel;
		++biomeCounts[b];

		heightsAll.push_back(static_cast<double>(s.postErosionHeight));

		const bool isOcean = isOceanBiome(s.biome);
		const bool isRiver = isRiverBiome(s.biome);
		if (s.biome == BIOME_OCEAN)
			++oceanCount;
		else if (s.biome == BIOME_FROZEN_OCEAN)
			++frozenOceanCount;
		else if (s.biome == BIOME_CORAL_REEF)
			++coralCount;
		else if (s.biome == BIOME_BEACH)
			++beachCount;

		if (isRiver)
		{
			++riverCount;
			const auto pos = grid.columnAt(int(i % W), int(i / W));
			const double delta = gen.sampleRelief(pos.x, pos.y).height - s.postErosionHeight;
			cuts.push_back(std::max(0.0, delta));
			fills.push_back(std::max(0.0, -delta));
			riverMask[i] = 1;
		}
		if (!isOcean && s.waterLevel > 0)
		{
			++inlandWetCount;
			inlandWaterMask[i] = 1;
		}
		if (s.waterLevel > TerrainGenerator::SEA_LEVEL)
			++elevatedWaterCount;

		if (!isOcean)
		{
			++landCount;
			heightsLand.push_back(static_cast<double>(s.postErosionHeight));
			if (s.postErosionHeight >= 120) ++landAbove120;
			if (s.postErosionHeight >= 160) ++landAbove160;
			if (s.postErosionHeight >= 200) ++landAbove200;
			if (s.postErosionHeight > bestSummitH)
			{
				bestSummitH = s.postErosionHeight;
				bestSummitIdx = static_cast<int>(i);
			}
		}

		if (isRareBiome(s.biome) && firstRareIdx[b] < 0)
			firstRareIdx[b] = static_cast<int>(i);

		const size_t dom = static_cast<size_t>(
			std::max_element(s.reliefWeights.begin(), s.reliefWeights.end()) -
			s.reliefWeights.begin());
		++domReliefCounts[dom];
		for (size_t k = 0; k < s.reliefWeights.size(); ++k)
			reliefWeightSums[k] += static_cast<double>(s.reliefWeights[k]);
	}

	std::vector<double> terrestrialInteriorAreas;
	double shannon = 0.0;
	for (int b = 0; b < BIOME_COUNT; ++b)
	{
		auto &bm = outReport.biomes[static_cast<size_t>(b)];
		bm.samples = biomeCounts[static_cast<size_t>(b)];
		bm.coveragePct = 100.0 * static_cast<double>(bm.samples) / static_cast<double>(N);
		if (bm.samples > 0)
		{
			const double p = static_cast<double>(bm.samples) / static_cast<double>(N);
			shannon -= p * std::log(p);
			bm.components = computeLabelComponents(
				biomeLabels, W, H, config.step, static_cast<uint8_t>(b));
		}
	}
	outReport.shannonDiversity = shannon;
	outReport.effectiveBiomeCount = std::exp(shannon);

	{
		const size_t cellArea = static_cast<size_t>(config.step) * static_cast<size_t>(config.step);
		std::vector<uint8_t> visited(N, 0);
		std::vector<int> queue;
		for (int z = 0; z < H; ++z)
		{
			for (int x = 0; x < W; ++x)
			{
				const int idx = z * W + x;
				if (visited[static_cast<size_t>(idx)])
					continue;
				const BiomeType b = static_cast<BiomeType>(biomeLabels[static_cast<size_t>(idx)]);
				if (isOceanBiome(b))
					continue;
				queue.clear();
				queue.push_back(idx);
				visited[static_cast<size_t>(idx)] = 1;
				bool boundary = false;
				for (size_t head = 0; head < queue.size(); ++head)
				{
					const int cur = queue[head];
					const int cx = cur % W;
					const int cz = cur / W;
					if (cx == 0 || cz == 0 || cx == W - 1 || cz == H - 1)
						boundary = true;
					constexpr int kDir[4][2] = {{-1, 0}, {1, 0}, {0, -1}, {0, 1}};
					for (const auto &d : kDir)
					{
						const int nx = cx + d[0];
						const int nz = cz + d[1];
						if (nx < 0 || nx >= W || nz < 0 || nz >= H)
							continue;
						const int nIdx = nz * W + nx;
						if (!visited[static_cast<size_t>(nIdx)] &&
							biomeLabels[static_cast<size_t>(nIdx)] == static_cast<uint8_t>(b))
						{
							visited[static_cast<size_t>(nIdx)] = 1;
							queue.push_back(nIdx);
						}
					}
				}
				++outReport.terrestrialComponentsTotal;
				if (boundary)
				{
					++outReport.terrestrialComponentsBoundary;
				}
				else
				{
					++outReport.terrestrialComponentsInterior;
					if (queue.size() == 1)
						++outReport.terrestrialSingleSampleInterior;
					terrestrialInteriorAreas.push_back(static_cast<double>(queue.size() * cellArea));
				}
			}
		}
		const double landAreaKm2 = (static_cast<double>(landCount) *
									static_cast<double>(config.step) * static_cast<double>(config.step)) / 1.0e6;
		if (landAreaKm2 > 0.0)
		{
			outReport.terrestrialComponentsPerKm2 =
				static_cast<double>(outReport.terrestrialComponentsTotal) / landAreaKm2;
			outReport.terrestrialInteriorComponentsPerKm2 =
				static_cast<double>(outReport.terrestrialComponentsInterior) / landAreaKm2;
		}
		if (outReport.terrestrialComponentsInterior > 0)
		{
			outReport.terrestrialSingleSampleFraction =
				static_cast<double>(outReport.terrestrialSingleSampleInterior) /
				static_cast<double>(outReport.terrestrialComponentsInterior);
		}
		outReport.terrestrialInteriorAreaBlocks2 = computeQuantiles(std::move(terrestrialInteriorAreas));
	}

	{
		size_t pairsAll = 0, diffAll = 0, pairsLand = 0, diffLand = 0;
		for (int z = 0; z < H; ++z)
		{
			for (int x = 0; x < W; ++x)
			{
				const BiomeType a = samples[static_cast<size_t>(z * W + x)].biome;
				if (x + 1 < W)
				{
					const BiomeType b = samples[static_cast<size_t>(z * W + x + 1)].biome;
					++pairsAll;
					diffAll += (a != b) ? 1u : 0u;
					if (!isOceanBiome(a) && !isOceanBiome(b))
					{
						++pairsLand;
						diffLand += (a != b) ? 1u : 0u;
					}
				}
				if (z + 1 < H)
				{
					const BiomeType b = samples[static_cast<size_t>((z + 1) * W + x)].biome;
					++pairsAll;
					diffAll += (a != b) ? 1u : 0u;
					if (!isOceanBiome(a) && !isOceanBiome(b))
					{
						++pairsLand;
						diffLand += (a != b) ? 1u : 0u;
					}
				}
			}
		}
		outReport.boundaryTransitionRate =
			pairsAll ? static_cast<double>(diffAll) / static_cast<double>(pairsAll) : 0.0;
		outReport.terrestrialBoundaryTransitionRate =
			pairsLand ? static_cast<double>(diffLand) / static_cast<double>(pairsLand) : 0.0;
	}

	// -----------------------------------------------------------------------
	// 2. Relief amplitude, prominence and slope (safe radius bounds, P2-06)
	// -----------------------------------------------------------------------
	auto &rel = outReport.relief;
	rel.heightAll = computeQuantiles(std::move(heightsAll));
	rel.heightLand = computeQuantiles(std::move(heightsLand));
	if (landCount > 0)
	{
		rel.landAbove120Pct = 100.0 * static_cast<double>(landAbove120) / static_cast<double>(landCount);
		rel.landAbove160Pct = 100.0 * static_cast<double>(landAbove160) / static_cast<double>(landCount);
		rel.landAbove200Pct = 100.0 * static_cast<double>(landAbove200) / static_cast<double>(landCount);
	}
	for (size_t k = 0; k < domReliefCounts.size(); ++k)
	{
		rel.dominantProfilePct[k] = 100.0 * static_cast<double>(domReliefCounts[k]) / static_cast<double>(N);
		rel.meanProfileWeight[k] = reliefWeightSums[k] / static_cast<double>(N);
	}

	rel.slopeIsExactBlockStep = (config.step == 1);
	double maxSlopeFound = -1.0;
	int steepestIdx = -1;
	if (W >= 3 && H >= 3)
	{
		std::vector<double> slopeMaxDeltas;
		std::vector<double> plainsSlopeMaxDeltas;
		std::vector<double> slopeGradients;
		slopeMaxDeltas.reserve(landCount);
		slopeGradients.reserve(landCount);
		size_t steep1 = 0, steep2 = 0;

		for (int z = 1; z < H - 1; ++z)
		{
			for (int x = 1; x < W - 1; ++x)
			{
				const size_t idx = static_cast<size_t>(z * W + x);
				if (isOceanBiome(samples[idx].biome))
					continue;
				const double hc = static_cast<double>(samples[idx].postErosionHeight);
				const double hl = static_cast<double>(samples[idx - 1].postErosionHeight);
				const double hr = static_cast<double>(samples[idx + 1].postErosionHeight);
				const double hu = static_cast<double>(samples[idx - static_cast<size_t>(W)].postErosionHeight);
				const double hd = static_cast<double>(samples[idx + static_cast<size_t>(W)].postErosionHeight);
				const double maxD = std::max({std::abs(hc - hl), std::abs(hc - hr),
											  std::abs(hc - hu), std::abs(hc - hd)}) /
									static_cast<double>(config.step);
				const double gx = (hr - hl) / (2.0 * static_cast<double>(config.step));
				const double gz = (hd - hu) / (2.0 * static_cast<double>(config.step));
				const double grad = std::hypot(gx, gz);
				slopeMaxDeltas.push_back(maxD);
				// Keep cross-biome neighbors: the player still encounters that step.
				if (config.step == 1 && samples[idx].biome == BIOME_PLAINS)
					plainsSlopeMaxDeltas.push_back(maxD);
				slopeGradients.push_back(grad);
				if (maxD >= 1.0) ++steep1;
				if (maxD >= 2.0) ++steep2;
				if (maxD > maxSlopeFound)
				{
					maxSlopeFound = maxD;
					steepestIdx = static_cast<int>(idx);
				}
			}
		}
		rel.slopeAvailable = !slopeMaxDeltas.empty();
		rel.slopeMaxDelta = computeQuantiles(std::move(slopeMaxDeltas));
		rel.plainsSlopeMaxDelta = computeQuantiles(std::move(plainsSlopeMaxDeltas));
		rel.slopeGradient = computeQuantiles(std::move(slopeGradients));
		if (rel.slopeMaxDelta.count > 0)
		{
			rel.steepGe1Pct = 100.0 * static_cast<double>(steep1) / static_cast<double>(rel.slopeMaxDelta.count);
			rel.steepGe2Pct = 100.0 * static_cast<double>(steep2) / static_cast<double>(rel.slopeMaxDelta.count);
		}
	}

	const int minDim = std::min(W, H);
	// Local relief amplitude requires at least a 5x5 grid (radius >= 2).
	if (minDim >= 5)
	{
		const int maxR = std::max(2, minDim / 4);
		const int targetR = std::max(2, 128 / config.step);
		const int r = std::min(targetR, maxR);
		if (2 * r + 1 <= minDim)
		{
			rel.localReliefAvailable = true;
			rel.reliefWindowBlocks = (2 * r + 1) * config.step;
			const int stridePx = std::max(1, r / 2);
			std::vector<double> amplitudes;
			for (int z = r; z < H - r; z += stridePx)
			{
				for (int x = r; x < W - r; x += stridePx)
				{
					int lo = std::numeric_limits<int>::max();
					int hi = std::numeric_limits<int>::min();
					for (int dz = -r; dz <= r; dz += std::max(1, r / 4))
					{
						for (int dx = -r; dx <= r; dx += std::max(1, r / 4))
						{
							const int h = samples[static_cast<size_t>((z + dz) * W + (x + dx))].postErosionHeight;
							lo = std::min(lo, h);
							hi = std::max(hi, h);
						}
					}
					amplitudes.push_back(static_cast<double>(hi - lo));
				}
			}
			rel.localReliefAmplitude = computeQuantiles(std::move(amplitudes));
		}
	}

	// Peak prominence requires at least a 5x5 grid (radius >= 2).
	if (minDim >= 5)
	{
		const int maxR = std::max(2, minDim / 6);
		const int targetR = std::max(2, 96 / config.step);
		const int r = std::min(targetR, maxR);
		if (2 * r + 1 <= minDim)
		{
			rel.prominenceAvailable = true;
			rel.prominenceWindowBlocks = (2 * r + 1) * config.step;
			for (int z = r; z < H - r; ++z)
			{
				for (int x = r; x < W - r; ++x)
				{
					const size_t idx = static_cast<size_t>(z * W + x);
					if (isOceanBiome(samples[idx].biome))
						continue;
					const int hc = samples[idx].postErosionHeight;
					if (hc < TerrainGenerator::SEA_LEVEL + 20)
						continue;
					bool isMax = true;
					double sumRing = 0.0;
					int ringCount = 0;
					for (int dz = -r; dz <= r && isMax; ++dz)
					{
						for (int dx = -r; dx <= r; ++dx)
						{
							if (dx == 0 && dz == 0)
								continue;
							const int hn = samples[static_cast<size_t>((z + dz) * W + (x + dx))].postErosionHeight;
							if (hn > hc || (hn == hc && (dz < 0 || (dz == 0 && dx < 0))))
							{
								isMax = false;
								break;
							}
							if (std::abs(dx) == r || std::abs(dz) == r)
							{
								sumRing += static_cast<double>(hn);
								++ringCount;
							}
						}
					}
					if (isMax && ringCount > 0)
					{
						const double prom = static_cast<double>(hc) - (sumRing / static_cast<double>(ringCount));
						if (prom >= 20.0) ++rel.peaksAbove20;
						if (prom >= 30.0) ++rel.peaksAbove30;
						rel.maxProminence = std::max(rel.maxProminence, prom);
					}
				}
			}
			if (outReport.areaKm2 > 0.0)
				rel.peaksAbove30PerKm2 = static_cast<double>(rel.peaksAbove30) / outReport.areaKm2;
		}
	}

	// -----------------------------------------------------------------------
	// 3. Hydrology: exact drainage-cell graph + rasterized water/rivers/lakes
	// -----------------------------------------------------------------------
	auto &hyd = outReport.hydrology;
	hyd.rasterIsExactBlockStep = (config.step == 1);
	hyd.oceanPct = 100.0 * static_cast<double>(oceanCount) / static_cast<double>(N);
	hyd.frozenOceanPct = 100.0 * static_cast<double>(frozenOceanCount) / static_cast<double>(N);
	hyd.coralReefPct = 100.0 * static_cast<double>(coralCount) / static_cast<double>(N);
	hyd.beachPct = 100.0 * static_cast<double>(beachCount) / static_cast<double>(N);
	hyd.landPct = 100.0 * static_cast<double>(landCount) / static_cast<double>(N);
	hyd.riverPct = 100.0 * static_cast<double>(riverCount) / static_cast<double>(N);
	hyd.inlandNonOceanWetPct = 100.0 * static_cast<double>(inlandWetCount) / static_cast<double>(N);
	hyd.elevatedWaterPct = 100.0 * static_cast<double>(elevatedWaterCount) / static_cast<double>(N);

	hyd.riverComponents = computeLabelComponents(riverMask, W, H, config.step, 1);
	hyd.inlandWaterComponents = computeLabelComponents(inlandWaterMask, W, H, config.step, 1);
	hyd.largestInlandWaterBlocks2 = hyd.inlandWaterComponents.allMaxArea;

	{
		std::vector<double> widths;
		for (int z = 0; z < H; ++z)
		{
			for (int x = 0; x < W; ++x)
			{
				if (!riverMask[static_cast<size_t>(z * W + x)])
					continue;
				int hSpan = 1;
				for (int lx = x - 1; lx >= 0 && riverMask[static_cast<size_t>(z * W + lx)]; --lx) ++hSpan;
				for (int rx = x + 1; rx < W && riverMask[static_cast<size_t>(z * W + rx)]; ++rx) ++hSpan;
				int vSpan = 1;
				for (int uz = z - 1; uz >= 0 && riverMask[static_cast<size_t>(uz * W + x)]; --uz) ++vSpan;
				for (int dz = z + 1; dz < H && riverMask[static_cast<size_t>(dz * W + x)]; ++dz) ++vSpan;
				widths.push_back(static_cast<double>(std::min(hSpan, vSpan) * config.step));
			}
		}
		hyd.riverWidthBlocks = computeQuantiles(std::move(widths));
	}

	{
		const size_t cellArea = static_cast<size_t>(config.step) * static_cast<size_t>(config.step);
		std::vector<uint8_t> visited(N, 0);
		std::vector<int> queue;
		for (int z = 0; z < H; ++z)
		{
			for (int x = 0; x < W; ++x)
			{
				const int startIdx = z * W + x;
				if (visited[static_cast<size_t>(startIdx)] || !inlandWaterMask[static_cast<size_t>(startIdx)])
					continue;
				queue.clear();
				queue.push_back(startIdx);
				visited[static_cast<size_t>(startIdx)] = 1;
				int xLo = x, xHi = x, zLo = z, zHi = z;
				for (size_t head = 0; head < queue.size(); ++head)
				{
					const int cur = queue[head];
					const int cx = cur % W;
					const int cz = cur / W;
					xLo = std::min(xLo, cx); xHi = std::max(xHi, cx);
					zLo = std::min(zLo, cz); zHi = std::max(zHi, cz);
					constexpr int kDir[4][2] = {{-1, 0}, {1, 0}, {0, -1}, {0, 1}};
					for (const auto &d : kDir)
					{
						const int nx = cx + d[0];
						const int nz = cz + d[1];
						if (nx < 0 || nx >= W || nz < 0 || nz >= H) continue;
						const int nIdx = nz * W + nx;
						if (!visited[static_cast<size_t>(nIdx)] && inlandWaterMask[static_cast<size_t>(nIdx)])
						{
							visited[static_cast<size_t>(nIdx)] = 1;
							queue.push_back(nIdx);
						}
					}
				}
				const size_t area = queue.size() * cellArea;
				const int minorSpan = std::min(xHi - xLo + 1, zHi - zLo + 1) * config.step;
				if (area >= 64 && minorSpan >= 5)
					++hyd.inlandLakeLikeComponents;
			}
		}
	}

	struct DrainageEdgeRecord
	{
		int ax, az, bx, bz;
		int order;
	};
	std::vector<DrainageEdgeRecord> edgesToDraw;
	std::vector<std::pair<int, int>> lakeMarkers;
	std::vector<std::pair<int, int>> outletMarkers;

	int bestDrop = -1;
	worldgen::DrainageNode bestDropNode{};
	int bestConfluenceFlow = 0;
	worldgen::DrainageNode bestConfluenceNode{};
	bool hasTerminalLakePoi = false;
	worldgen::DrainageNode bestLakeNode{};
	bool hasMouthPoi = false;
	worldgen::DrainageNode bestMouthNode{};

	{
		const int minCx = worldgen::drainageCell(outReport.worldMinX);
		const int maxCx = worldgen::drainageCell(outReport.worldMaxX);
		const int minCz = worldgen::drainageCell(outReport.worldMinZ);
		const int maxCz = worldgen::drainageCell(outReport.worldMaxZ);

		std::vector<double> nominalWidths, reachDrops;
		std::map<std::pair<int,int>, LakeMeasurement> lakes;
		auto basin = [&](const worldgen::DrainageNode &n) {
			auto [it, fresh] = lakes.try_emplace(std::pair{n.x,n.z});
			if (fresh) it->second = measureLake(gen,n);
			return it->second;
		};
		std::vector<double> chainHops;
		std::vector<double> chainBlocks;
		size_t chainsToOcean = 0;
		size_t chainsToInland = 0;

		constexpr int kOffsets8[8][2] = {
			{1, 0}, {-1, 0}, {0, 1}, {0, -1}, {1, 1}, {-1, 1}, {1, -1}, {-1, -1}};

		for (int cz = minCz; cz <= maxCz; ++cz)
		{
			for (int cx = minCx; cx <= maxCx; ++cx)
			{
				const auto n = gen.drainageNode(cx, cz);
				++hyd.drainageCellsTotal;
				if (n.elevation > TerrainGenerator::SEA_LEVEL)
					++hyd.drainageCellsLand;
				const int clampedFlow = std::clamp(n.flow, 0, kDrainageFlowCap);
				++hyd.flowHistogramAll[static_cast<size_t>(clampedFlow)];

				if (!isActiveDrainageNode(n))
				{
					if (n.elevation > TerrainGenerator::SEA_LEVEL && n.terminal())
						++hyd.drySinks;
					continue;
				}

				++hyd.activeNodes;
				++hyd.dischargeHistogram[n.discharge];
				hyd.openTarns += n.tarn();
				++hyd.flowHistogramActive[static_cast<size_t>(clampedFlow)];

				int activeInflow = 0;
				for (const auto &d : kOffsets8)
				{
					const auto up = gen.drainageNode(cx + d[0], cz + d[1]);
					if (isActiveDrainageNode(up) && up.dx == -d[0] && up.dz == -d[1])
						++activeInflow;
				}
				if (activeInflow == 0)
				{
					++hyd.headwaterNodes;
					int curX = cx, curZ = cz;
					auto cur = n;
					int hops = 0;
					double lenBlocks = 0.0;
					std::vector<DrainageWaypoint> waypoints;
					waypoints.push_back({cur.x, cur.z, cur.elevation, cur.level, cur.flow});
					while (!cur.terminal() && hops < kMaxChainHopsCap)
					{
						const int nx = curX + cur.dx;
						const int nz = curZ + cur.dz;
						const auto nxt = gen.drainageNode(nx, nz);
						lenBlocks += std::hypot(double(nxt.x - cur.x), double(nxt.z - cur.z));
						++hops;
						curX = nx;
						curZ = nz;
						cur = nxt;
						waypoints.push_back({cur.x, cur.z, cur.elevation, cur.level, cur.flow});
					}
					const bool truncated = !cur.terminal();
					++hyd.activeChains;
					chainHops.push_back(static_cast<double>(hops));
					chainBlocks.push_back(lenBlocks);
					std::string termKind;
					if (truncated)
					{
						++hyd.truncatedChains;
						termKind = "truncated";
					}
					else if (cur.elevation <= TerrainGenerator::SEA_LEVEL)
					{
						++chainsToOcean;
						termKind = "ocean_outlet";
					}
					else
					{
						++chainsToInland;
						recordChainLakeArrival(hyd, basin(cur));
						if (cur.radius() >= 32.f) ++hyd.chainsToMajorLake;
						termKind = (isActiveDrainageNode(cur)) ? "inland_terminal_lake" : "other";
					}

					// Deterministic longest-chain selection (P3-05):
					// longer lengthBlocks, then more hops, then smaller (startX, startZ).
					const auto &best = hyd.longestChain;
					const bool better =
						!best.present ||
						(lenBlocks > best.lengthBlocks + 1e-6) ||
						(std::abs(lenBlocks - best.lengthBlocks) <= 1e-6 &&
						 (hops > best.hops ||
						  (hops == best.hops &&
						   (n.x < best.startX || (n.x == best.startX && n.z < best.startZ)))));
					if (better)
					{
						hyd.longestChain.present = true;
						hyd.longestChain.truncated = truncated;
						hyd.longestChain.maxHopsCap = kMaxChainHopsCap;
						hyd.longestChain.hops = hops;
						hyd.longestChain.lengthBlocks = lenBlocks;
						hyd.longestChain.startX = n.x;
						hyd.longestChain.startZ = n.z;
						hyd.longestChain.endX = cur.x;
						hyd.longestChain.endZ = cur.z;
						hyd.longestChain.termination = std::move(termKind);
						hyd.longestChain.waypoints = std::move(waypoints);
					}
				}
				if (activeInflow >= 2)
				{
					++hyd.confluenceNodes;
					if (n.flow > bestConfluenceFlow)
					{
						bestConfluenceFlow = n.flow;
						bestConfluenceNode = n;
					}
				}

				if (n.terminal())
				{
					recordTerminalLakeMeasurement(hyd, areas, depths, basin(n));
					lakeMarkers.emplace_back(n.x, n.z);
					if (!hasTerminalLakePoi || n.radius() > bestLakeNode.radius())
					{
						hasTerminalLakePoi = true;
						bestLakeNode = n;
					}
					continue;
				}

				++hyd.orders[n.order() - 1];
				nominalWidths.push_back(2.0 * n.radius());
				const auto d = gen.drainageNode(cx + n.dx, cz + n.dz);
				++hyd.activeLinks;
				const int drop = std::max(0, n.level - d.level);
				reachDrops.push_back(static_cast<double>(drop));
				if (n.level > TerrainGenerator::SEA_LEVEL)
					++hyd.elevatedReaches;

				const bool toOcean = (d.elevation <= TerrainGenerator::SEA_LEVEL);
				if (toOcean)
				{
					++hyd.oceanOutlets;
					outletMarkers.emplace_back(d.x, d.z);
					if (!hasMouthPoi || n.flow > bestMouthNode.flow)
					{
						hasMouthPoi = true;
						bestMouthNode = d;
					}
				}
				if (drop > bestDrop && n.level > TerrainGenerator::SEA_LEVEL)
				{
					bestDrop = drop;
					bestDropNode = n;
				}

				edgesToDraw.push_back({n.x, n.z, d.x, d.z, n.order()});

				if (config.step == 1)
				{
					constexpr int kMargin = 52;
					const int axPx = n.x - outReport.worldMinX;
					const int azPx = n.z - outReport.worldMinZ;
					const int bxPx = d.x - outReport.worldMinX;
					const int bzPx = d.z - outReport.worldMinZ;
					if (axPx >= kMargin && axPx < W - kMargin && azPx >= kMargin && azPx < H - kMargin &&
						bxPx >= kMargin && bxPx < W - kMargin && bzPx >= kMargin && bzPx < H - kMargin)
					{
						++hyd.rasterLinksTested;
						if (checkRasterLinkConnectivity(waterLevelGrid, W, H,
														axPx, azPx, bxPx, bzPx, d.level))
							++hyd.rasterLinksConnected;
					}
				}
			}
		}

		hyd.activeFlowSaturation = computeActiveFlowSaturation(hyd.flowHistogramActive, kDrainageFlowCap);
		hyd.lakeArea = computeQuantiles(std::move(areas));
		hyd.lakeDepth = computeQuantiles(std::move(depths));
		hyd.excavation = computeQuantiles(std::move(cuts));
		hyd.fill = computeQuantiles(std::move(fills));
		hyd.nominalWidthBlocks = computeQuantiles(std::move(nominalWidths));
		hyd.reachElevationDrop = computeQuantiles(std::move(reachDrops));
		hyd.chainHops = computeQuantiles(std::move(chainHops));
		hyd.chainLengthBlocks = computeQuantiles(std::move(chainBlocks));
		if (hyd.activeChains > 0)
		{
			hyd.chainReachingOceanPct =
				100.0 * static_cast<double>(chainsToOcean) / static_cast<double>(hyd.activeChains);
			hyd.chainTerminatingInlandPct =
				100.0 * static_cast<double>(chainsToInland) / static_cast<double>(hyd.activeChains);
			if (hyd.chainsToUnmeasuredLake == 0)
			{
				hyd.chainReachingOceanOrConnectedLakeAvailable = true;
				hyd.chainReachingOceanOrConnectedLakePct =
					100.0 * static_cast<double>(chainsToOcean + hyd.chainsToConnectedLake) /
					static_cast<double>(hyd.activeChains);
			}
		}
		hyd.lakeMeasurementStatus = classifyLakeMeasurementStatus(hyd);
		if (hyd.rasterLinksTested == 0)
		{
			hyd.rasterLinkConnectivityStatus = ConnectivityStatus::NoEligibleLinks;
			hyd.rasterLinkConnectivityPct = 0.0;
		}
		else
		{
			hyd.rasterLinkConnectivityPct =
				100.0 * static_cast<double>(hyd.rasterLinksConnected) /
				static_cast<double>(hyd.rasterLinksTested);
			hyd.rasterLinkConnectivityStatus =
				(hyd.rasterLinksConnected == hyd.rasterLinksTested)
					? ConnectivityStatus::Measured
					: ConnectivityStatus::Failed;
		}
	}

	// -----------------------------------------------------------------------
	// 4. Points of Interest (deterministic candidate coordinates for inspection)
	// -----------------------------------------------------------------------
	if (bestSummitIdx >= 0)
	{
		const int px = bestSummitIdx % W;
		const int pz = bestSummitIdx / W;
		const glm::ivec2 col = grid.columnAt(px, pz);
		const auto &s = samples[static_cast<size_t>(bestSummitIdx)];
		outReport.pois.push_back({"highest_summit", col.x, col.y, s.postErosionHeight,
								  s.waterLevel, s.biome, "highest sampled non-ocean elevation"});
	}
	if (steepestIdx >= 0)
	{
		const int px = steepestIdx % W;
		const int pz = steepestIdx / W;
		const glm::ivec2 col = grid.columnAt(px, pz);
		const auto &s = samples[static_cast<size_t>(steepestIdx)];
		outReport.pois.push_back({"steepest_slope", col.x, col.y, s.postErosionHeight,
								  s.waterLevel, s.biome,
								  "max neighbor slope=" + fmtNum(maxSlopeFound, 2) + " blocks/block"});
	}
	if (bestConfluenceFlow >= 2)
	{
		const auto s = gen.getTerrainSample(bestConfluenceNode.x, bestConfluenceNode.z);
		outReport.pois.push_back({"largest_confluence", bestConfluenceNode.x, bestConfluenceNode.z,
								  s.postErosionHeight, s.waterLevel, s.biome,
								  "drainage flow=" + std::to_string(bestConfluenceNode.flow) +
									  " level=" + std::to_string(bestConfluenceNode.level)});
	}
	if (bestDrop > 0)
	{
		const auto s = gen.getTerrainSample(bestDropNode.x, bestDropNode.z);
		outReport.pois.push_back({"largest_waterfall_drop", bestDropNode.x, bestDropNode.z,
								  s.postErosionHeight, s.waterLevel, s.biome,
								  "reach water drop=" + std::to_string(bestDrop) + " blocks"});
	}
	if (hasTerminalLakePoi)
	{
		const auto s = gen.getTerrainSample(bestLakeNode.x, bestLakeNode.z);
		outReport.pois.push_back({"terminal_lake", bestLakeNode.x, bestLakeNode.z,
								  s.postErosionHeight, s.waterLevel, s.biome,
								  "inland terminal drainage basin flow=" + std::to_string(bestLakeNode.flow)});
	}
	if (hasMouthPoi)
	{
		const auto s = gen.getTerrainSample(bestMouthNode.x, bestMouthNode.z);
		outReport.pois.push_back({"river_mouth", bestMouthNode.x, bestMouthNode.z,
								  s.postErosionHeight, s.waterLevel, s.biome,
								  "ocean outlet drainage node"});
	}
	if (hyd.longestChain.present)
	{
		const auto &lc = hyd.longestChain;
		const auto s = gen.getTerrainSample(lc.startX, lc.startZ);
		outReport.pois.push_back({
			"longest_drainage_chain", lc.startX, lc.startZ,
			s.postErosionHeight, s.waterLevel, s.biome,
			"len=" + fmtNum(lc.lengthBlocks, 1) + "b hops=" + std::to_string(lc.hops) +
				" end=(" + std::to_string(lc.endX) + "," + std::to_string(lc.endZ) + ") " +
				lc.termination + (lc.truncated ? " [TRUNCATED]" : "")});
	}
	for (int b = 0; b < BIOME_COUNT; ++b)
	{
		if (firstRareIdx[static_cast<size_t>(b)] >= 0)
		{
			const int idx = firstRareIdx[static_cast<size_t>(b)];
			const glm::ivec2 col = grid.columnAt(idx % W, idx / W);
			const auto &s = samples[static_cast<size_t>(idx)];
			outReport.pois.push_back({"rare_biome", col.x, col.y, s.postErosionHeight,
									  s.waterLevel, s.biome,
									  std::string("rare biome sighting: ") + biomeTypeString[b]});
		}
	}

	// -----------------------------------------------------------------------
	// 5. Optional exact chunk voxel audit (vegetation, caves, ores, height delta)
	// -----------------------------------------------------------------------
	if (config.chunkGrid > 0)
	{
		auto &va = outReport.voxelAudit;
		va.enabled = true;
		va.chunkGrid = config.chunkGrid;
		va.chunkStride = config.chunkStride;
		const int baseChunkX = (config.centerX >= 0 ? config.centerX / CHUNK_SIZE
													: (config.centerX - CHUNK_SIZE + 1) / CHUNK_SIZE);
		const int baseChunkZ = (config.centerZ >= 0 ? config.centerZ / CHUNK_SIZE
													: (config.centerZ - CHUNK_SIZE + 1) / CHUNK_SIZE);
		const int half = config.chunkGrid / 2;

		uint64_t logBlocks = 0, foliageBlocks = 0, canopyCols = 0;
		uint64_t smallVegBlocks = 0, groundPropBlocks = 0, aquaticVegBlocks = 0;
		uint64_t caveCandidates = 0, caveAir = 0;
		size_t heightDeltaCount = 0;
		double heightDeltaSum = 0.0;
		int maxHeightDelta = 0;
		size_t surfaceMatCompared = 0;
		size_t surfaceMatMatches = 0;
		size_t surfaceMatPossiblePerturb3d = 0;
		size_t surfaceMatPossibleCave = 0;
		size_t surfaceMatPossibleDecor = 0;
		size_t surfaceMatUnexplained = 0;

		std::vector<worldgen::AcceptedTreeAnchor> acceptedAnchors;
		std::vector<double> nominalTreeHeights;
		std::vector<double> centerVoxelHeights;
		const bool contiguousGrid = (config.chunkStride == 1 && config.chunkGrid >= 2);
		const int gridCols = contiguousGrid ? config.chunkGrid * CHUNK_SIZE : 0;
		std::vector<uint8_t> canopyGrid(static_cast<size_t>(gridCols) * static_cast<size_t>(gridCols), 0);
		std::vector<uint8_t> forestOpenGrid(static_cast<size_t>(gridCols) * static_cast<size_t>(gridCols), 0);

		ReusableChunkBuffers chunkBuf;
		const auto vt0 = std::chrono::steady_clock::now();
		for (int cz = 0; cz < config.chunkGrid; ++cz)
		{
			for (int cx = 0; cx < config.chunkGrid; ++cx)
			{
				const int worldChunkX = static_cast<int>(
					(static_cast<int64_t>(baseChunkX) +
					 static_cast<int64_t>(cx - half) * config.chunkStride) * CHUNK_SIZE);
				const int worldChunkZ = static_cast<int>(
					(static_cast<int64_t>(baseChunkZ) +
					 static_cast<int64_t>(cz - half) * config.chunkStride) * CHUNK_SIZE);
				const size_t anchorStart = acceptedAnchors.size();
				std::array<int, CHUNK_SIZE * CHUNK_SIZE> substrate{};
				auto target = chunkBuf.target();
				target.substrateHeights = &substrate;
				gen.generateChunkIntoWithAnchors(worldChunkX, worldChunkZ, target, acceptedAnchors);
				++va.chunksSampled;

				// Record nominal geometry height + center-column voxel proxy separately (P3-01).
				for (size_t ai = anchorStart; ai < acceptedAnchors.size(); ++ai)
				{
					const auto &anc = acceptedAnchors[ai];
					const int lx = anc.worldX - worldChunkX;
					const int lz = anc.worldZ - worldChunkZ;
					if (lx < 0 || lx >= CHUNK_SIZE || lz < 0 || lz >= CHUNK_SIZE)
						continue;
					++va.acceptedFamilyCounts[static_cast<size_t>(anc.family)];
					++va.acceptedAgeCounts[static_cast<size_t>(anc.age)];
					nominalTreeHeights.push_back(static_cast<double>(anc.nominalHeight));

					int topY = anc.anchorY;
					const auto &spec = worldgen::featureSpec(anc.family);
					const int maxScanY = std::min(CHUNK_HEIGHT - 1, anc.anchorY + spec.maxY);
					for (int y = anc.anchorY; y <= maxScanY; ++y)
					{
						const auto t = static_cast<TextureType>(
							chunkBuf.voxels[static_cast<size_t>(chunkVoxelIndex(lx, y, lz))].type);
						if (isLogBlock(t) || blockIsLeaves(t) || t == BAMBOO_STALK || t == BAMBOO_BLOCK ||
							t == MUSHROOM_STEM || t == RED_MUSHROOM_BLOCK || t == BROWN_MUSHROOM_BLOCK)
							topY = y;
					}
					centerVoxelHeights.push_back(static_cast<double>(topY - anc.anchorY + 1));
				}

				// Sampled 4 columns per chunk: (0,0), (8,8), (15,0), (0,15).
				for (const auto &pt : std::array<std::pair<int, int>, 4>{{{0, 0}, {8, 8}, {15, 0}, {0, 15}}})
				{
					const int colIdx = pt.second * CHUNK_SIZE + pt.first;
					const auto s = gen.getTerrainSample(worldChunkX + pt.first, worldChunkZ + pt.second);
					const int delta = std::abs(chunkBuf.heightMap[static_cast<size_t>(colIdx)] - s.postErosionHeight);
					heightDeltaSum += static_cast<double>(delta);
					maxHeightDelta = std::max(maxHeightDelta, delta);
					++heightDeltaCount;
				}
				// Verify canonical sampleSurfaceBlock() against actual generated chunk voxels
				// at y = ctx.postErosionHeight (the solid terrain surface / seabed) on 4 interior
				// columns, classifying every divergence explicitly.
				for (const auto &pt : std::array<std::pair<int, int>, 4>{{{4, 4}, {8, 8}, {11, 4}, {4, 11}}})
				{
					const int lx = pt.first, lz = pt.second;
					const int wx = worldChunkX + lx, wz = worldChunkZ + lz;
					const auto ctx = gen.sampleSurfaceContext(wx, wz);
					const int h = ctx.postErosionHeight;
					if (h <= TerrainGenerator::BEDROCK_LEVEL || h >= CHUNK_HEIGHT)
						continue;
					const TextureType expected = gen.sampleSurfaceBlock(wx, wz, ctx);
					const TextureType actual = static_cast<TextureType>(
						chunkBuf.voxels[static_cast<size_t>(chunkVoxelIndex(lx, h, lz))].type);
					++surfaceMatCompared;
					if (actual == expected)
					{
						++surfaceMatMatches;
					}
					else if (ctx.hasSurfacePerturbation)
					{
						++surfaceMatPossiblePerturb3d;
					}
					else if (actual == AIR || actual == WATER || actual == LAVA)
					{
						++surfaceMatPossibleCave;
					}
					else if (isLogBlock(actual) || blockIsLeaves(actual) || isSmallVegBlock(actual) ||
							 isAquaticVegBlock(actual) || oreGroupOf(actual) >= 0 ||
							 actual == CACTUS || actual == BAMBOO_STALK ||
							 actual == RED_MUSHROOM_BLOCK || actual == BROWN_MUSHROOM_BLOCK ||
							 actual == MUSHROOM_STEM ||
							 (actual >= TUBE_CORAL_BLOCK && actual <= HORN_CORAL_BLOCK))
					{
						++surfaceMatPossibleDecor;
					}
					else
					{
						++surfaceMatUnexplained;
					}
				}

				for (int lz = 0; lz < CHUNK_SIZE; ++lz)
				{
					for (int lx = 0; lx < CHUNK_SIZE; ++lx)
					{
						++va.columnsSampled;
						const int colIdx = lz * CHUNK_SIZE + lx;
						const BiomeType colBiome = chunkBuf.biomes[static_cast<size_t>(colIdx)];
						// Keep the v9 cave envelope even below a v10 bridge.
						const int caveTop = std::min(95, substrate[static_cast<size_t>(colIdx)] - 8);
						bool hasCanopy = false;
						int logRun = 0;
						bool countedTrunk = false;
						bool hasSubmergedMangroveRoot = false;

						for (int y = 0; y < CHUNK_HEIGHT; ++y)
						{
							const TextureType type = static_cast<TextureType>(
								chunkBuf.voxels[static_cast<size_t>(chunkVoxelIndex(lx, y, lz))].type);

							if (isLogBlock(type))
							{
								++logBlocks;
								++logRun;
								if (!countedTrunk && logRun >= 3)
								{
									++va.trunkColumnCount;
									countedTrunk = true;
								}
							}
							else
							{
								logRun = 0;
							}

							if (type == MANGROVE_ROOTS && y <= TerrainGenerator::SEA_LEVEL && !hasSubmergedMangroveRoot)
							{
								const bool adjW = (lx > 0 && chunkBuf.voxels[static_cast<size_t>(chunkVoxelIndex(lx - 1, y, lz))].type == WATER) ||
												  (lx + 1 < CHUNK_SIZE && chunkBuf.voxels[static_cast<size_t>(chunkVoxelIndex(lx + 1, y, lz))].type == WATER) ||
												  (lz > 0 && chunkBuf.voxels[static_cast<size_t>(chunkVoxelIndex(lx, y, lz - 1))].type == WATER) ||
												  (lz + 1 < CHUNK_SIZE && chunkBuf.voxels[static_cast<size_t>(chunkVoxelIndex(lx, y, lz + 1))].type == WATER);
								if (adjW)
									hasSubmergedMangroveRoot = true;
							}

							if (blockIsLeaves(type))
							{
								++foliageBlocks;
								hasCanopy = true;
							}
							if (isSmallVegBlock(type)) ++smallVegBlocks;
							if (isGroundPropBlock(type)) ++groundPropBlocks;
							if (isAquaticVegBlock(type)) ++aquaticVegBlocks;

							if (type == DRIPSTONE_BLOCK) ++va.dripstoneVoxels;
							else if (type == MOSS_BLOCK) ++va.mossVoxels;
							else if (type == MAGMA) ++va.magmaVoxels;

							const int og = oreGroupOf(type);
							if (og >= 0)
							{
								for (int band = 0; band < 5; ++band)
								{
									if (y >= kOreDepthBounds[band] && y < kOreDepthBounds[band + 1])
									{
										++va.oreCounts[static_cast<size_t>(og)][static_cast<size_t>(band)];
										break;
									}
								}
							}

							if (y > TerrainGenerator::BEDROCK_LEVEL && y <= caveTop)
							{
								++caveCandidates;
								if (type == AIR) ++caveAir;
								else if (type == WATER)
								{
									if (y <= 22) ++va.caveWaterLowerVoxels;
									else if (y >= 26) ++va.caveWaterUpperVoxels;
								}
								else if (type == LAVA) ++va.caveLavaVoxels;
							}
						}
						if (hasSubmergedMangroveRoot)
							++va.submergedMangroveRootCols;
						if (hasCanopy)
							++canopyCols;
						if (contiguousGrid)
						{
							const size_t gi = static_cast<size_t>(cz * CHUNK_SIZE + lz) * static_cast<size_t>(gridCols) +
											  static_cast<size_t>(cx * CHUNK_SIZE + lx);
							if (hasCanopy)
								canopyGrid[gi] = 1;
							else if (substrate[static_cast<size_t>(colIdx)] > TerrainGenerator::SEA_LEVEL &&
									 TerrainGenerator::getBiomeConfig(colBiome).treeDensity >= 0.08f)
								forestOpenGrid[gi] = 1;
						}
					}
				}
			}
		}
		const double chunksD = static_cast<double>(std::max<size_t>(1, va.chunksSampled));
		va.logBlocksPerChunk = static_cast<double>(logBlocks) / chunksD;
		va.foliageBlocksPerChunk = static_cast<double>(foliageBlocks) / chunksD;
		va.canopyColumnPct = 100.0 * static_cast<double>(canopyCols) /
							 static_cast<double>(std::max<size_t>(1, va.columnsSampled));
		va.trunkColumnsPerChunk = static_cast<double>(va.trunkColumnCount) / chunksD;
		va.smallVegBlocksPerChunk = static_cast<double>(smallVegBlocks) / chunksD;
		va.groundPropBlocksPerChunk = static_cast<double>(groundPropBlocks) / chunksD;
		va.aquaticVegBlocksPerChunk = static_cast<double>(aquaticVegBlocks) / chunksD;
		va.acceptedTreeCount = acceptedAnchors.size();
		va.acceptedTreesPerChunk = static_cast<double>(va.acceptedTreeCount) / chunksD;
		va.treeHeightBlocks = computeQuantiles(nominalTreeHeights);
		va.treeCenterVoxelHeightBlocks = computeQuantiles(centerVoxelHeights);

		// Expanding-ring spatial hash grid nearest-neighbor spacing on contiguous grids only (P3-01, P3-02).
		// Applies Hanisch border-censoring (nnDist <= distToWindowBoundary) so window edges do not bias spacing.
		// Dispersed chunk grids mark treeSpacingAvailable = false rather than reporting cross-stride gaps.
		if (contiguousGrid && acceptedAnchors.size() >= 2)
		{
			constexpr int kCellShift = 4; // 16x16 world cells
			const int winMinX = (baseChunkX - half) * CHUNK_SIZE;
			const int winMaxX = (baseChunkX + config.chunkGrid - half) * CHUNK_SIZE;
			const int winMinZ = (baseChunkZ - half) * CHUNK_SIZE;
			const int winMaxZ = (baseChunkZ + config.chunkGrid - half) * CHUNK_SIZE;
			auto cellKey = [](int cx, int cz) -> uint64_t {
				return (static_cast<uint64_t>(static_cast<uint32_t>(cx)) << 32) |
					   static_cast<uint64_t>(static_cast<uint32_t>(cz));
			};
			std::unordered_map<uint64_t, std::vector<size_t>> spatialGrid;
			spatialGrid.reserve(acceptedAnchors.size());
			int minCellX = INT32_MAX, maxCellX = INT32_MIN;
			int minCellZ = INT32_MAX, maxCellZ = INT32_MIN;
			for (size_t ai = 0; ai < acceptedAnchors.size(); ++ai)
			{
				const int cx = acceptedAnchors[ai].worldX >> kCellShift;
				const int cz = acceptedAnchors[ai].worldZ >> kCellShift;
				minCellX = std::min(minCellX, cx);
				maxCellX = std::max(maxCellX, cx);
				minCellZ = std::min(minCellZ, cz);
				maxCellZ = std::max(maxCellZ, cz);
				spatialGrid[cellKey(cx, cz)].push_back(ai);
			}
			const int maxRing = std::max(maxCellX - minCellX, maxCellZ - minCellZ);
			std::vector<double> nnDists;
			nnDists.reserve(acceptedAnchors.size());
			for (size_t a = 0; a < acceptedAnchors.size(); ++a)
			{
				const int ax = acceptedAnchors[a].worldX;
				const int az = acceptedAnchors[a].worldZ;
				const int acx = ax >> kCellShift;
				const int acz = az >> kCellShift;
				double bestSq = 1e18;
				for (int ring = 0; ring <= maxRing; ++ring)
				{
					if (ring >= 2)
					{
						const double minPossible = static_cast<double>((ring - 1) << kCellShift);
						if (minPossible * minPossible >= bestSq)
							break;
					}
					for (int dz = -ring; dz <= ring; ++dz)
					{
						for (int dx = -ring; dx <= ring; ++dx)
						{
							if (ring > 0 && std::abs(dx) != ring && std::abs(dz) != ring)
								continue;
							auto it = spatialGrid.find(cellKey(acx + dx, acz + dz));
							if (it == spatialGrid.end())
								continue;
							for (size_t bIdx : it->second)
							{
								if (bIdx == a) continue;
								const double ddx = static_cast<double>(ax - acceptedAnchors[bIdx].worldX);
								const double ddz = static_cast<double>(az - acceptedAnchors[bIdx].worldZ);
								const double dSq = ddx * ddx + ddz * ddz;
								if (dSq < bestSq)
									bestSq = dSq;
							}
						}
					}
				}
				if (bestSq < 1e17)
				{
					const int distToEdge = std::min({ax - winMinX, winMaxX - 1 - ax,
													 az - winMinZ, winMaxZ - 1 - az});
					if (distToEdge > 0 && bestSq <= static_cast<double>(distToEdge) * static_cast<double>(distToEdge))
						nnDists.push_back(std::sqrt(bestSq));
					else
						++va.treeSpacingBoundaryExcluded;
				}
			}
			if (!nnDists.empty())
			{
				va.treeSpacingAvailable = true;
				va.treeNearestSpacingBlocks = computeQuantiles(nnDists);
			}
		}
		if (contiguousGrid)
		{
			va.canopyStands = computeLabelComponents(canopyGrid, gridCols, gridCols, 1, 1);
			va.forestClearings = computeLabelComponents(forestOpenGrid, gridCols, gridCols, 1, 1);
		}
		// Include all voxel audit post-processing (anchor heights, spatial NN, components) in auditMs (P3-02).
		va.auditMs =
			std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - vt0).count();
		va.caveCandidateVoxels = caveCandidates;
		va.caveAirPct = caveCandidates
							? 100.0 * static_cast<double>(caveAir) / static_cast<double>(caveCandidates)
							: 0.0;
		for (size_t og = 0; og < 8; ++og)
		{
			uint64_t total = 0;
			for (uint64_t c : va.oreCounts[og])
				total += c;
			va.orePerChunk[og] = static_cast<double>(total) / chunksD;
		}
		va.heightDeltaColumnsCompared = heightDeltaCount;
		va.meanAbsHeightDelta = heightDeltaCount
									? heightDeltaSum / static_cast<double>(heightDeltaCount)
									: 0.0;
		va.maxAbsHeightDelta = maxHeightDelta;
		va.surfaceMaterialColumnsCompared = surfaceMatCompared;
		va.surfaceMaterialExactMatches = surfaceMatMatches;
		va.surfaceMaterialPossiblePerturb3d = surfaceMatPossiblePerturb3d;
		va.surfaceMaterialPossibleCave = surfaceMatPossibleCave;
		va.surfaceMaterialPossibleDecoration = surfaceMatPossibleDecor;
		va.surfaceMaterialUnexplainedMismatches = surfaceMatUnexplained;
		va.surfaceMaterialMatchPct = surfaceMatCompared
										 ? 100.0 * static_cast<double>(surfaceMatMatches) /
											   static_cast<double>(surfaceMatCompared)
										 : 0.0;
	}

	// -----------------------------------------------------------------------
	// 5b. Regional geology metrics (Phase F / #344)
	// -----------------------------------------------------------------------
	std::vector<worldgen::GeologySample> geologySamples(N);
	{
		std::array<size_t, worldgen::kGeologyProvinceCount> provCounts{};
		std::vector<uint32_t> siteIds;
		siteIds.reserve(N);
		std::vector<double> hardnessVals, karstVals, volcVals, mineralVals, strataVals;
		hardnessVals.reserve(N);
		karstVals.reserve(N);
		volcVals.reserve(N);
		mineralVals.reserve(N);
		strataVals.reserve(N);

		for (int z = 0; z < H; ++z)
		{
			for (int x = 0; x < W; ++x)
			{
				const size_t idx = static_cast<size_t>(z * W + x);
				const glm::ivec2 col = grid.columnAt(x, z);
				const auto g = gen.sampleGeology(col.x, col.y);
				geologySamples[idx] = g;
				++provCounts[static_cast<size_t>(g.dominant)];
				siteIds.push_back(g.provinceId);
				hardnessVals.push_back(static_cast<double>(g.hardness));
				karstVals.push_back(static_cast<double>(g.karstPotential));
				volcVals.push_back(static_cast<double>(g.volcanicPotential));
				mineralVals.push_back(static_cast<double>(g.mineralRichness));
				strataVals.push_back(static_cast<double>(g.strataOffset));
			}
		}
		std::sort(siteIds.begin(), siteIds.end());
		siteIds.erase(std::unique(siteIds.begin(), siteIds.end()), siteIds.end());
		outReport.geology.uniqueProvinceSites = siteIds.size();
		const double invN = N > 0 ? 100.0 / static_cast<double>(N) : 0.0;
		for (size_t p = 0; p < worldgen::kGeologyProvinceCount; ++p)
			outReport.geology.provinceCoveragePct[p] = static_cast<double>(provCounts[p]) * invN;
		outReport.geology.hardness = computeQuantiles(hardnessVals);
		outReport.geology.karstPotential = computeQuantiles(karstVals);
		outReport.geology.volcanicPotential = computeQuantiles(volcVals);
		outReport.geology.mineralRichness = computeQuantiles(mineralVals);
		outReport.geology.strataOffset = computeQuantiles(strataVals);
	}

	// -----------------------------------------------------------------------
	// 6. Write outputs if outDir is provided
	// -----------------------------------------------------------------------
	if (!config.outDir.empty())
	{
		std::error_code ec;
		std::filesystem::create_directories(config.outDir, ec);
		if (ec)
		{
			outError = "cannot create output directory: " + config.outDir;
			return false;
		}

		const std::filesystem::path dir(config.outDir);

		if (config.writeReport)
		{
			std::ofstream jf(dir / "report.json");
			if (!jf) { outError = "cannot open report.json"; return false; }
			jf << formatReportJson(outReport);
			if (!jf) { outError = "failed writing report.json"; return false; }

			std::ofstream mf(dir / "summary.md");
			if (!mf) { outError = "cannot open summary.md"; return false; }
			mf << formatReportMarkdown(outReport);
			if (!mf) { outError = "failed writing summary.md"; return false; }
		}

		if (config.writeCsv)
		{
			std::ofstream csv(dir / "samples.csv");
			if (!csv) { outError = "cannot open samples.csv"; return false; }
			csv << "x,z,post_erosion_height,biome,relief,continentality,erosion,weirdness,"
				   "temperature,humidity,water_level,region_id,geology_id,feature_mask,"
				   "node_x,node_z,elevation,stage,rank,downstream_x,downstream_z,flow,terminal,uplift,fragmentation,land_factor,shelf_factor,runoff,discharge,active,"
				   "geology_province,hardness,karst_potential,volcanic_potential,mineral_richness,strata_offset\n";
			for (int z = 0; z < H; ++z)
			{
				for (int x = 0; x < W; ++x)
				{
					const glm::ivec2 col = grid.columnAt(x, z);
					const size_t idx = static_cast<size_t>(z * W + x);
					const auto &s = samples[idx];
					const auto &g = geologySamples[idx];
					const int cx = worldgen::drainageCell(col.x);
					const int cz = worldgen::drainageCell(col.y);
					const auto node = gen.drainageNode(cx, cz);
					const auto next = gen.drainageNode(cx + node.dx, cz + node.dz);
					const auto profile =
						std::max_element(s.reliefWeights.begin(), s.reliefWeights.end()) -
						s.reliefWeights.begin();
					csv << col.x << ',' << col.y << ',' << s.postErosionHeight << ','
						<< int(s.biome) << ',' << profile << ','
						<< s.continentality << ',' << s.erosion << ',' << s.weirdness << ','
						<< s.temperature << ',' << s.humidity << ',' << s.waterLevel << ','
						<< s.regionId << ',' << s.geologyId << ',' << s.featureMask << ','
						<< node.x << ',' << node.z << ',' << node.elevation << ','
						<< node.level << ',' << node.rank << ','
						<< next.x << ',' << next.z << ',' << node.flow << ','
						<< node.terminal() << ',' << s.uplift << ',' << s.fragmentation
						<< ',' << s.landFactor << ',' << s.shelfFactor << ',' << node.runoff
						<< ',' << node.discharge << ',' << isActiveDrainageNode(node) << ','
						<< int(g.dominant) << ',' << g.hardness << ',' << g.karstPotential << ','
						<< g.volcanicPotential << ',' << g.mineralRichness << ',' << g.strataOffset << '\n';
				}
			}
			if (!csv) { outError = "failed writing samples.csv"; return false; }
		}

		if (config.writeMaps)
		{
			// Sample canonical 2D SurfaceContext with Halo=3 so materials.png uses
			// exact ecological community, sediment, effectiveWaterLevel, and 1-block
			// cardinal slope independent of map resolution/step and map/tile borders.
			std::vector<TerrainGenerator::SurfaceContext> surfaceContexts;
			if (!gen.getSurfaceContextRegion(grid, surfaceContexts))
			{
				outError = "getSurfaceContextRegion failed";
				return false;
			}
			std::vector<uint8_t> heightImg(N * 3, 0);
			std::vector<uint8_t> shadedImg(N * 3, 0);
			std::vector<uint8_t> contImg(N * 3, 0), provinces(N * 3), traits(N * 3);
			std::vector<uint8_t> climateImg(N * 3, 0);
			std::vector<uint8_t> biomeImg(N * 3, 0);
			std::vector<uint8_t> reliefImg(N * 3, 0);
			std::vector<uint8_t> drainageImg(N * 3, 0);
			std::vector<uint8_t> geologyImg(N * 3, 0);
			std::vector<uint8_t> potentialLithologyImg(N * 3, 0);
			std::vector<uint8_t> materialImg(N * 3, 0);

			static constexpr std::array<std::array<double, 3>, worldgen::kGeologyProvinceCount> kGeoColors = {{
				{204.0, 138.0,  86.0}, // Sedimentary: warm terracotta/ochre
				{210.0, 152.0, 150.0}, // Granitic: rose/pink granite
				{108.0, 126.0, 150.0}, // Metamorphic: cool alpine slate
				{ 74.0,  52.0,  62.0}, // Volcanic: dark basalt-crimson
				{216.0, 212.0, 192.0}, // Karst: pale limestone
			}};
			auto materialColor = [](TextureType t) -> std::array<uint8_t, 3> {
				switch (t)
				{
				// Terrestrial soils, snow, ice and organic covers
				case GRASS_TOP:         return {114, 166,  76};
				case DIRT:              return {134,  96,  67};
				case COARSE_DIRT:       return {120,  86,  58};
				case PODZOL:            return {110,  84,  48};
				case MUD:               return { 76,  72,  76};
				case MOSS_BLOCK:        return { 96, 132,  52};
				case CLAY:              return {158, 166, 178};
				case SAND:              return {222, 210, 158};
				case RED_SAND:          return {190, 102,  34};
				case GRAVEL:            return {130, 128, 126};
				case SNOW:              return {242, 246, 250};
				case ICE:               return {156, 198, 236};
				case PACKED_ICE:        return {138, 182, 230};
				case BLUE_ICE:          return {106, 162, 244};
				case MAGMA:             return {228,  98,  28};
				// Regional bedrock & strata
				case STONE:             return {136, 136, 136};
				case ANDESITE:          return {114, 118, 124};
				case DIORITE:           return {214, 214, 210};
				case GRANITE:           return {166, 116,  98};
				case TUFF:              return {104, 108,  98};
				case DEEPSLATE:         return { 76,  78,  86};
				case BASALT:            return { 68,  66,  74};
				case BLACKSTONE:        return { 46,  42,  50};
				case SANDSTONE:         return {218, 200, 148};
				case RED_SANDSTONE:     return {184, 100,  46};
				case TERRACOTTA:        return {152,  94,  68};
				case ORANGE_TERRACOTTA: return {164,  84,  38};
				case RED_TERRACOTTA:    return {142,  60,  46};
				case YELLOW_TERRACOTTA: return {186, 134,  36};
				case BROWN_TERRACOTTA:  return { 78,  52,  36};
				case WHITE_TERRACOTTA:  return {210, 178, 162};
				case DRIPSTONE_BLOCK:   return {134, 108,  92};
				default:                return {128, 128, 128};
				}
			};

			const double lx = -0.57735, ly = 0.57735, lz = -0.57735;
			const double zScale = std::max(1.0, 2.0 / std::sqrt(static_cast<double>(config.step)));

			for (int z = 0; z < H; ++z)
			{
				for (int x = 0; x < W; ++x)
				{
					const size_t i = static_cast<size_t>(z * W + x);
					const auto &s = samples[i];
					const auto hc = hypsometricColor(s.postErosionHeight, s.waterLevel);
					setPixel(heightImg, W, H, x, z, hc);

					const int xl = std::max(0, x - 1);
					const int xr = std::min(W - 1, x + 1);
					const int zu = std::max(0, z - 1);
					const int zd = std::min(H - 1, z + 1);
					const double dhx = static_cast<double>(samples[static_cast<size_t>(z * W + xr)].postErosionHeight -
														   samples[static_cast<size_t>(z * W + xl)].postErosionHeight) /
									   static_cast<double>(std::max(1, xr - xl) * config.step);
					const double dhz = static_cast<double>(samples[static_cast<size_t>(zd * W + x)].postErosionHeight -
														   samples[static_cast<size_t>(zu * W + x)].postErosionHeight) /
									   static_cast<double>(std::max(1, zd - zu) * config.step);
					const double nx = -dhx * zScale;
					const double ny = 1.0;
					const double nz = -dhz * zScale;
					const double invLen = 1.0 / std::sqrt(nx * nx + ny * ny + nz * nz);
					const double ndotl = std::clamp((nx * lx + ny * ly + nz * lz) * invLen, 0.0, 1.0);
					const double shade = 0.42 + 0.68 * ndotl;

					if (s.waterLevel > 0 && s.postErosionHeight < s.waterLevel)
					{
						setPixel(shadedImg, W, H, x, z, hc);
					}
					else
					{
						setPixel(shadedImg, W, H, x, z, {
							clampByte(hc[0] * shade),
							clampByte(hc[1] * shade),
							clampByte(hc[2] * shade)});
					}

					setPixel(provinces, W, H, x, z, {uint8_t(s.regionId), uint8_t(s.regionId >> 8),
														uint8_t(s.regionId >> 16)});
					setPixel(traits, W, H, x, z, {uint8_t(127.f * (1.f + s.uplift)),
												  uint8_t(127.f * (1.f + s.fragmentation)),
												  uint8_t(255.f * s.shelfFactor)});
					setPixel(contImg, W, H, x, z, continentalityColor(s.continentality));
					setPixel(climateImg, W, H, x, z,
							 climateColor(s.temperature, s.humidity, isOceanBiome(s.biome)));

					const size_t bi = static_cast<size_t>(s.biome);
					setPixel(biomeImg, W, H, x, z, {
						kBiomeColors[bi][0], kBiomeColors[bi][1], kBiomeColors[bi][2]});
					setPixel(reliefImg, W, H, x, z, reliefProfileColor(s.reliefWeights));

					if (isOceanBiome(s.biome))
					{
						setPixel(drainageImg, W, H, x, z, {16, 36, 68});
					}
					else if (s.waterLevel > 0)
					{
						setPixel(drainageImg, W, H, x, z, {44, 198, 240});
					}
					else
					{
						const uint8_t g = clampByte(48.0 + 130.0 * shade *
												   std::clamp(double(s.postErosionHeight - 50) / 140.0, 0.25, 1.0));
						setPixel(drainageImg, W, H, x, z, {g, g, g});
					}

					const auto &g = geologySamples[i];
					double gr = 0.0, gg = 0.0, gb = 0.0;
					for (size_t p = 0; p < worldgen::kGeologyProvinceCount; ++p)
					{
						gr += g.weights[p] * kGeoColors[p][0];
						gg += g.weights[p] * kGeoColors[p][1];
						gb += g.weights[p] * kGeoColors[p][2];
					}
					const double geoShade = isOceanBiome(s.biome) ? 0.55 : (0.55 + 0.45 * shade);
					setPixel(geologyImg, W, H, x, z, {
						clampByte(gr * geoShade),
						clampByte(gg * geoShade),
						clampByte(gb * geoShade)});

					const bool submerged =
						isOceanBiome(s.biome) || (s.waterLevel > 0 && s.postErosionHeight < s.waterLevel);

					// 1) potential_lithology.png: exposed regional rock/strata independent of soil/snow cover.
					if (submerged)
					{
						setPixel(potentialLithologyImg, W, H, x, z, {24, 52, 88});
					}
					else
					{
						const TextureType rock = (s.biome == BIOME_BADLANDS)
							? worldgen::badlandsStrataAt(s.postErosionHeight, g)
							: worldgen::rockStrataAt(s.postErosionHeight, g, s.biome, 0.0f, true);
						const auto rc = materialColor(rock);
						setPixel(potentialLithologyImg, W, H, x, z, {
							clampByte(rc[0] * shade),
							clampByte(rc[1] * shade),
							clampByte(rc[2] * shade)});
					}

					// 2) materials.png: effective solid terrain surface material via canonical
					// TerrainGenerator::sampleSurfaceBlock(x, z, SurfaceContext) — exact
					// ecological community, sediment, effectiveWaterLevel, and 1-block cardinal
					// slope independent of map step or pixel position. Hillshade uses grid gradient.
					const glm::ivec2 col = grid.columnAt(x, z);
					const auto &sctx = surfaceContexts[i];
					const TextureType surfBlock = gen.sampleSurfaceBlock(col.x, col.y, sctx);
					const auto mc = materialColor(surfBlock);
					if (submerged)
					{
						const int waterTop = (s.waterLevel > 0) ? s.waterLevel : TerrainGenerator::SEA_LEVEL;
						const double depthT = std::clamp(
							static_cast<double>(std::max(0, waterTop - s.postErosionHeight)) / 24.0,
							0.0, 1.0);
						const bool frozen = (s.biome == BIOME_FROZEN_OCEAN || s.biome == BIOME_FROZEN_RIVER);
						const std::array<uint8_t, 3> waterTint = frozen
							? std::array<uint8_t, 3>{170, 206, 236}
							: std::array<uint8_t, 3>{ 24,  68, 118};
						// Preserve visible underwater substrate (sand/gravel/clay/mud) in shallows
						// while transitioning cleanly to deep water tint.
						const auto blended = lerpRgb(mc, waterTint, 0.35 + 0.50 * depthT);
						setPixel(materialImg, W, H, x, z, blended);
					}
					else
					{
						setPixel(materialImg, W, H, x, z, {
							clampByte(mc[0] * shade),
							clampByte(mc[1] * shade),
							clampByte(mc[2] * shade)});
					}
				}
			}

			auto toPx = [&](int wx, int wz) -> std::pair<int, int> {
				const glm::ivec2 p = grid.pixelForWorld(
					glm::vec2(static_cast<float>(wx), static_cast<float>(wz)));
				return {p.x, p.y};
			};
			const int markerRadius = (config.step >= 32) ? 0 : ((config.step <= 16) ? 2 : 1);
			for (const auto &e : edgesToDraw)
			{
				const auto [x0, y0] = toPx(e.ax, e.az);
				const auto [x1, y1] = toPx(e.bx, e.bz);
				const double t = double(e.order - 1) / 3.0;
				const auto col = lerpRgb({70, 175, 255}, {255, 215, 64}, t);
				const int thickness = (e.order >= 3 && config.step <= 16) ? 1 : 0;
				drawLine(drainageImg, W, H, x0, y0, x1, y1, col, thickness);
			}
			for (const auto &[lxPos, lzPos] : lakeMarkers)
			{
				const auto [px, pz] = toPx(lxPos, lzPos);
				drawDot(drainageImg, W, H, px, pz, markerRadius, {235, 76, 210});
			}
			for (const auto &[oxPos, ozPos] : outletMarkers)
			{
				const auto [px, pz] = toPx(oxPos, ozPos);
				drawDot(drainageImg, W, H, px, pz, markerRadius, {255, 255, 255});
			}

			const std::pair<const char *, const std::vector<uint8_t> *> kMaps[] = {
				{"height.png", &heightImg},
				{"shaded_relief.png", &shadedImg},
				{"continentality.png", &contImg},
				{"provinces.png", &provinces},
				{"geography.png", &traits},
				{"climate.png", &climateImg},
				{"biome.png", &biomeImg},
				{"relief_profile.png", &reliefImg},
				{"drainage.png", &drainageImg},
				{"geology.png", &geologyImg},
				{"potential_lithology.png", &potentialLithologyImg},
				{"materials.png", &materialImg},
			};
			for (const auto &[name, buf] : kMaps)
			{
				if (!writeRgbPng((dir / name).string(), static_cast<uint32_t>(W),
								 static_cast<uint32_t>(H), *buf))
				{
					outError = std::string("failed writing map: ") + name;
					return false;
				}
			}
		}
	}

	return true;
}

std::string formatReportJson(const AnalyzerReport &r)
{
	std::ostringstream os;
	os << "{\n"
	   << "  \"schema_version\": " << AnalyzerReport::kSchemaVersion << ",\n"
	   << "  \"quantile_method\": \"nearest_rank\",\n"
	   << "  \"generator_version\": " << r.generatorVersion << ",\n"
	   << "  \"window\": {\n"
	   << "    \"preset\": \"" << jsonEscape(r.config.presetName) << "\",\n"
	   << "    \"seed\": " << r.config.seed << ",\n"
	   << "    \"center_x\": " << r.config.centerX << ",\n"
	   << "    \"center_z\": " << r.config.centerZ << ",\n"
	   << "    \"width\": " << r.config.width << ",\n"
	   << "    \"height\": " << r.config.height << ",\n"
	   << "    \"step_blocks\": " << r.config.step << ",\n"
	   << "    \"world_min_x\": " << r.worldMinX << ",\n"
	   << "    \"world_max_x\": " << r.worldMaxX << ",\n"
	   << "    \"world_min_z\": " << r.worldMinZ << ",\n"
	   << "    \"world_max_z\": " << r.worldMaxZ << ",\n"
	   << "    \"span_blocks_x\": " << fmtNum(r.spanBlocksX, 1) << ",\n"
	   << "    \"span_blocks_z\": " << fmtNum(r.spanBlocksZ, 1) << ",\n"
	   << "    \"area_km2\": " << fmtNum(r.areaKm2, 6) << ",\n"
	   << "    \"sample_elapsed_ms\": " << fmtNum(r.sampleElapsedMs, 3) << ",\n"
	   << "    \"sampling_stats\": {\"dense_tiles\":" << r.samplingStats.denseTiles
	   << ",\"fallback_pixels\":" << r.samplingStats.fallbackPixels
	   << ",\"peak_scratch_bytes\":" << r.samplingStats.peakScratchBytes << "}\n"
	   << "  },\n"
	   << "  \"landmarks_complete\": " << (r.landmarksComplete ? "true" : "false") << ",\n"
	   << "  \"landmarks\": [";
	for (const auto &p : r.landmarks)
	{
		if (&p != &r.landmarks.front()) os << ",";
		os << "{\"family\":\"" << p.family << "\",\"center\":[" << p.x << "," << p.y << "," << p.z
		   << "],\"bounds_xz\":[" << p.minX << "," << p.minZ << "," << p.maxX << "," << p.maxZ << "]}";
	}
	os << "],\n"
	   << "  \"measurement_provenance\": {\n"
	   << "    \"surface_2d_grid\": \""
	   << (r.config.step == 1 ? "exact_canonical_block_grid_post_erosion_2d" : "sampled_canonical_2d_approximation")
	   << "\",\n"
	   << "    \"drainage_graph\": \"exact_320x320_cell_graph_over_window\",\n"
	   << "    \"chunk_voxels\": \""
	   << (r.voxelAudit.enabled ? "exact_generated_chunk_voxels" : "not_run") << "\"\n"
	   << "  },\n"
	   << "  \"layers\": {\n"
	   << "    \"height\": {\"populated\": true, \"kind\": \"canonical_post_erosion_2d\"},\n"
	   << "    \"shaded_relief\": {\"populated\": true, \"kind\": \"derived_hillshade\"},\n"
	   << "    \"continentality\": {\"populated\": true, \"kind\": \"canonical_2d\"},\n"
	   << "    \"climate\": {\"populated\": true, \"kind\": \"canonical_temperature_humidity\"},\n"
	   << "    \"biome\": {\"populated\": true, \"kind\": \"canonical_biome\"},\n"
	   << "    \"relief_profile\": {\"populated\": true, \"kind\": \"canonical_relief_weights\"},\n"
	   << "    \"drainage\": {\"populated\": true, \"kind\": \"exact_drainage_graph_and_channels\"},\n"
	   << "    \"regions\": {\"populated\": true, \"kind\": \"canonical_2d\"},\n"
	   << "    \"geology\": {\"populated\": true, \"kind\": \"regional_provinces_and_strata_fields\"},\n"
	   << "    \"features\": {\"populated\": " << (r.landmarksComplete ? "true" : "false")
	   << ", \"kind\": \"regional_landmarks\", \"point_mask\": \"reserved\"}\n"
	   << "  },\n"
	   << "  \"fragmentation\": {\n"
	   << "    \"measurement_kind\": \"sampled_connected_components_with_boundary_censoring\",\n"
	   << "    \"terrestrial_components_total\": " << r.terrestrialComponentsTotal << ",\n"
	   << "    \"terrestrial_components_interior\": " << r.terrestrialComponentsInterior << ",\n"
	   << "    \"terrestrial_components_boundary_censored\": " << r.terrestrialComponentsBoundary << ",\n"
	   << "    \"terrestrial_single_sample_interior\": " << r.terrestrialSingleSampleInterior << ",\n"
	   << "    \"terrestrial_components_per_km2\": " << fmtNum(r.terrestrialComponentsPerKm2, 4) << ",\n"
	   << "    \"terrestrial_interior_components_per_km2\": " << fmtNum(r.terrestrialInteriorComponentsPerKm2, 4) << ",\n"
	   << "    \"terrestrial_single_sample_fraction\": " << fmtNum(r.terrestrialSingleSampleFraction, 4) << ",\n"
	   << "    \"boundary_transition_rate\": " << fmtNum(r.boundaryTransitionRate, 5) << ",\n"
	   << "    \"terrestrial_boundary_transition_rate\": " << fmtNum(r.terrestrialBoundaryTransitionRate, 5) << ",\n"
	   << "    \"shannon_diversity\": " << fmtNum(r.shannonDiversity, 4) << ",\n"
	   << "    \"effective_biome_count\": " << fmtNum(r.effectiveBiomeCount, 4) << ",\n"
	   << "    \"terrestrial_interior_area_blocks2\": ";
	writeQuantilesJson(os, r.terrestrialInteriorAreaBlocks2, 2);
	os << "\n  },\n";

	os << "  \"biomes\": {\n";
	for (int i = 0; i < BIOME_COUNT; ++i)
	{
		const auto &b = r.biomes[static_cast<size_t>(i)];
		os << "    \"" << biomeTypeString[i] << "\": {\"id\":" << i
		   << ",\"samples\":" << b.samples
		   << ",\"coverage_pct\":" << fmtNum(b.coveragePct, 4)
		   << ",\"components\":";
		writeComponentsJson(os, b.components);
		os << "}" << (i + 1 < BIOME_COUNT ? ",\n" : "\n");
	}
	os << "  },\n";

	os << "  \"relief\": {\n"
	   << "    \"height_all\": "; writeQuantilesJson(os, r.relief.heightAll, 2); os << ",\n"
	   << "    \"height_land\": "; writeQuantilesJson(os, r.relief.heightLand, 2); os << ",\n"
	   << "    \"land_above_120_pct\": " << fmtNum(r.relief.landAbove120Pct, 4) << ",\n"
	   << "    \"land_above_160_pct\": " << fmtNum(r.relief.landAbove160Pct, 4) << ",\n"
	   << "    \"land_above_200_pct\": " << fmtNum(r.relief.landAbove200Pct, 4) << ",\n"
	   << "    \"local_relief_available\": " << (r.relief.localReliefAvailable ? "true" : "false") << ",\n"
	   << "    \"relief_window_blocks\": " << r.relief.reliefWindowBlocks << ",\n"
	   << "    \"local_relief_amplitude\": "; writeQuantilesJson(os, r.relief.localReliefAmplitude, 2); os << ",\n"
	   << "    \"prominence_available\": " << (r.relief.prominenceAvailable ? "true" : "false") << ",\n"
	   << "    \"prominence_window_blocks\": " << r.relief.prominenceWindowBlocks << ",\n"
	   << "    \"peaks_above_20\": " << r.relief.peaksAbove20 << ",\n"
	   << "    \"peaks_above_30\": " << r.relief.peaksAbove30 << ",\n"
	   << "    \"peaks_above_30_per_km2\": " << fmtNum(r.relief.peaksAbove30PerKm2, 4) << ",\n"
	   << "    \"max_prominence\": " << fmtNum(r.relief.maxProminence, 2) << ",\n"
	   << "    \"slope_available\": " << (r.relief.slopeAvailable ? "true" : "false") << ",\n"
	   << "    \"slope_measurement_kind\": \""
	   << (r.relief.slopeIsExactBlockStep ? "exact_block_step" : "sampled_macro_gradient") << "\",\n"
	   << "    \"slope_max_delta\": "; writeQuantilesJson(os, r.relief.slopeMaxDelta, 4); os << ",\n";
	os << "    \"plains_slope_max_delta_step1\": ";
	if (r.relief.plainsSlopeMaxDelta.count)
		writeQuantilesJson(os, r.relief.plainsSlopeMaxDelta, 4);
	else
		os << "null";
	os << ",\n"
	   << "    \"slope_gradient\": "; writeQuantilesJson(os, r.relief.slopeGradient, 4); os << ",\n"
	   << "    \"steep_ge_1_pct\": " << fmtNum(r.relief.steepGe1Pct, 4) << ",\n"
	   << "    \"steep_ge_2_pct\": " << fmtNum(r.relief.steepGe2Pct, 4) << ",\n"
	   << "    \"dominant_profile_pct\": {";
	for (size_t k = 0; k < r.relief.dominantProfilePct.size(); ++k)
	{
		os << "\"" << kReliefProfileNames[k] << "\":" << fmtNum(r.relief.dominantProfilePct[k], 3)
		   << (k + 1 < r.relief.dominantProfilePct.size() ? "," : "");
	}
	os << "},\n    \"mean_profile_weight\": {";
	for (size_t k = 0; k < r.relief.meanProfileWeight.size(); ++k)
	{
		os << "\"" << kReliefProfileNames[k] << "\":" << fmtNum(r.relief.meanProfileWeight[k], 4)
		   << (k + 1 < r.relief.meanProfileWeight.size() ? "," : "");
	}
	os << "}\n  },\n";

	const auto &g = r.geology;
	os << "  \"geology\": {\n"
	   << "    \"unique_province_sites\": " << g.uniqueProvinceSites << ",\n"
	   << "    \"province_coverage_pct\": {";
	for (size_t p = 0; p < worldgen::kGeologyProvinceCount; ++p)
	{
		os << "\"" << worldgen::geologyProvinceName(static_cast<worldgen::GeologyProvince>(p))
		   << "\":" << fmtNum(g.provinceCoveragePct[p], 4)
		   << (p + 1 < worldgen::kGeologyProvinceCount ? "," : "");
	}
	os << "},\n"
	   << "    \"hardness\": "; writeQuantilesJson(os, g.hardness, 4); os << ",\n"
	   << "    \"karst_potential\": "; writeQuantilesJson(os, g.karstPotential, 4); os << ",\n"
	   << "    \"volcanic_potential\": "; writeQuantilesJson(os, g.volcanicPotential, 4); os << ",\n"
	   << "    \"mineral_richness\": "; writeQuantilesJson(os, g.mineralRichness, 4); os << ",\n"
	   << "    \"strata_offset\": "; writeQuantilesJson(os, g.strataOffset, 4); os << "\n"
	   << "  },\n";

	const auto &h = r.hydrology;
	os << "  \"hydrology\": {\n"
	   << "    \"drainage_graph_exact\": {\n"
	   << "      \"cells_total\": " << h.drainageCellsTotal << ",\n"
	   << "      \"cells_land\": " << h.drainageCellsLand << ",\n"
	   << "      \"active_nodes\": " << h.activeNodes << ",\n"
	   << "      \"active_links\": " << h.activeLinks << ",\n"
	   << "      \"open_tarns\": " << h.openTarns << ",\n"
	   << "      \"chains_to_connected_lake_ge_2000\": " << h.chainsToConnectedLake << ",\n"
	   << "      \"chains_to_unmeasured_lake\": " << h.chainsToUnmeasuredLake << ",\n"
	   << "      \"lake_measurement_status\": \"" << (h.lakeMeasurementStatus.empty() ? std::string("none") : jsonEscape(h.lakeMeasurementStatus)) << "\",\n"
	   << "      \"lake_measurements_succeeded\": " << h.lakeMeasurementsSucceeded << ",\n"
	   << "      \"lake_measurements_empty\": " << h.lakeMeasurementsEmpty << ",\n"
	   << "      \"lake_measurements_failed\": " << h.lakeMeasurementsFailed << ",\n"
	   << "      \"discharge_cap\": " << worldgen::dischargeCap << ",\n"
	   << "      \"discharge_saturation_pct\": "
	   << (h.activeNodes ? fmtNum(100.0 * h.dischargeHistogram.back() / h.activeNodes, 4) : "null") << ",\n"
	   << "      \"discharge_histogram\": [";
	for (size_t i = 0; i < h.dischargeHistogram.size(); ++i)
		os << (i ? "," : "") << h.dischargeHistogram[i];
	os << "],\n"
	   << "      \"lake_area\": "; writeQuantilesJson(os,h.lakeArea,1); os << ",\n"
	   << "      \"lake_depth\": "; writeQuantilesJson(os,h.lakeDepth,1); os << ",\n"
	   << "      \"excavation\": "; writeQuantilesJson(os,h.excavation,2); os << ",\n"
	   << "      \"fill\": "; writeQuantilesJson(os,h.fill,2); os << ",\n"
	   << "      \"links_by_order\": [" << h.orders[0] << "," << h.orders[1] << "," << h.orders[2] << "," << h.orders[3] << "],\n"
	   << "      \"chains_to_lake_radius_ge_32\": " << h.chainsToMajorLake << ",\n"
	   << "      \"nominal_width_blocks\": "; writeQuantilesJson(os, h.nominalWidthBlocks, 2); os << ",\n"
	   << "      \"headwaters\": " << h.headwaterNodes << ",\n"
	   << "      \"confluences\": " << h.confluenceNodes << ",\n"
	   << "      \"ocean_outlets\": " << h.oceanOutlets << ",\n"
	   << "      \"inland_terminal_lakes\": " << h.inlandTerminalLakes << ",\n"
	   << "      \"dry_sinks\": " << h.drySinks << ",\n"
	   << "      \"elevated_reaches\": " << h.elevatedReaches << ",\n"
	   << "      \"flow_histogram_all\": [";
	for (size_t k = 0; k < h.flowHistogramAll.size(); ++k)
		os << h.flowHistogramAll[k] << (k + 1 < h.flowHistogramAll.size() ? "," : "");
	os << "],\n"
	   << "      \"flow_histogram_active\": [";
	for (size_t k = 0; k < h.flowHistogramActive.size(); ++k)
		os << h.flowHistogramActive[k] << (k + 1 < h.flowHistogramActive.size() ? "," : "");
	os << "],\n"
	   << "      \"active_flow_saturation\": {\n"
	   << "        \"flow_cap_value\": " << h.activeFlowSaturation.flowCapValue << ",\n"
	   << "        \"saturated_active_nodes\": " << h.activeFlowSaturation.activeSaturatedNodes << ",\n"
	   << "        \"active_nodes\": " << h.activeFlowSaturation.activeNodes << ",\n"
	   << "        \"defined\": " << (h.activeFlowSaturation.defined ? "true" : "false") << ",\n"
	   << "        \"saturation_pct\": ";
	if (h.activeFlowSaturation.defined)
		os << fmtNum(h.activeFlowSaturation.activeSaturationPct, 4);
	else
		os << "null";
	os << "\n      },\n"
	   << "      \"reach_elevation_drop\": "; writeQuantilesJson(os, h.reachElevationDrop, 2); os << ",\n"
	   << "      \"active_chains\": " << h.activeChains << ",\n"
	   << "      \"truncated_chains\": " << h.truncatedChains << ",\n"
	   << "      \"chain_hops\": "; writeQuantilesJson(os, h.chainHops, 2); os << ",\n"
	   << "      \"chain_length_blocks\": "; writeQuantilesJson(os, h.chainLengthBlocks, 1); os << ",\n"
	   << "      \"chain_reaching_ocean_pct\": " << fmtNum(h.chainReachingOceanPct, 3) << ",\n"
	   << "      \"chain_terminating_inland_pct\": " << fmtNum(h.chainTerminatingInlandPct, 3) << ",\n"
	   << "      \"chain_reaching_ocean_or_connected_lake_pct\": "
	   << (h.chainReachingOceanOrConnectedLakeAvailable ? fmtNum(h.chainReachingOceanOrConnectedLakePct, 3) : std::string("null")) << ",\n"
	   << "      \"longest_chain\": {\n"
	   << "        \"present\": " << (h.longestChain.present ? "true" : "false") << ",\n"
	   << "        \"truncated\": " << (h.longestChain.truncated ? "true" : "false") << ",\n"
	   << "        \"max_hops_cap\": " << h.longestChain.maxHopsCap << ",\n"
	   << "        \"hops\": " << h.longestChain.hops << ",\n"
	   << "        \"length_blocks\": " << fmtNum(h.longestChain.lengthBlocks, 2) << ",\n"
	   << "        \"start\": {\"x\":" << h.longestChain.startX << ",\"z\":" << h.longestChain.startZ << "},\n"
	   << "        \"end\": {\"x\":" << h.longestChain.endX << ",\"z\":" << h.longestChain.endZ << "},\n"
	   << "        \"termination\": \"" << jsonEscape(h.longestChain.termination) << "\",\n"
	   << "        \"waypoints\": [";
	for (size_t wi = 0; wi < h.longestChain.waypoints.size(); ++wi)
	{
		const auto &wp = h.longestChain.waypoints[wi];
		os << "{\"x\":" << wp.x << ",\"z\":" << wp.z << ",\"elevation\":" << wp.elevation
		   << ",\"level\":" << wp.level << ",\"flow\":" << wp.flow << "}"
		   << (wi + 1 < h.longestChain.waypoints.size() ? "," : "");
	}
	os << "]\n      }\n"
	   << "    },\n"
	   << "    \"rasterized_water\": {\n"
	   << "      \"measurement_kind\": \""
	   << (h.rasterIsExactBlockStep ? "exact_block_step" : "sampled_grid_approximation") << "\",\n"
	   << "      \"ocean_pct\": " << fmtNum(h.oceanPct, 4) << ",\n"
	   << "      \"frozen_ocean_pct\": " << fmtNum(h.frozenOceanPct, 4) << ",\n"
	   << "      \"coral_reef_pct\": " << fmtNum(h.coralReefPct, 4) << ",\n"
	   << "      \"beach_pct\": " << fmtNum(h.beachPct, 4) << ",\n"
	   << "      \"land_pct\": " << fmtNum(h.landPct, 4) << ",\n"
	   << "      \"river_pct\": " << fmtNum(h.riverPct, 4) << ",\n"
	   << "      \"inland_non_ocean_wet_pct\": " << fmtNum(h.inlandNonOceanWetPct, 4) << ",\n"
	   << "      \"elevated_water_pct\": " << fmtNum(h.elevatedWaterPct, 4) << ",\n"
	   << "      \"river_components\": "; writeComponentsJson(os, h.riverComponents); os << ",\n"
	   << "      \"river_width_blocks\": "; writeQuantilesJson(os, h.riverWidthBlocks, 2); os << ",\n"
	   << "      \"raster_link_connectivity_status\": \"" << connectivityStatusName(h.rasterLinkConnectivityStatus) << "\",\n"
	   << "      \"raster_links_tested\": " << h.rasterLinksTested << ",\n"
	   << "      \"raster_links_connected\": " << h.rasterLinksConnected << ",\n"
	   << "      \"raster_link_connectivity_pct\": ";
	if (h.rasterLinksTested > 0)
		os << fmtNum(h.rasterLinkConnectivityPct, 3);
	else
		os << "null";
	os << ",\n"
	   << "      \"inland_water_components\": "; writeComponentsJson(os, h.inlandWaterComponents); os << ",\n"
	   << "      \"inland_lake_like_components\": " << h.inlandLakeLikeComponents << ",\n"
	   << "      \"largest_inland_water_blocks2\": " << h.largestInlandWaterBlocks2 << "\n"
	   << "    }\n"
	   << "  },\n";

	const auto &va = r.voxelAudit;
	os << "  \"voxel_audit_exact\": {\n"
	   << "    \"enabled\": " << (va.enabled ? "true" : "false");
	if (va.enabled)
	{
		os << ",\n"
		   << "    \"chunk_grid\": " << va.chunkGrid << ",\n"
		   << "    \"chunk_stride\": " << va.chunkStride << ",\n"
		   << "    \"chunks_sampled\": " << va.chunksSampled << ",\n"
		   << "    \"columns_sampled\": " << va.columnsSampled << ",\n"
		   << "    \"audit_ms\": " << fmtNum(va.auditMs, 2) << ",\n"
		   << "    \"vegetation\": {\n"
		   << "      \"logs_per_chunk\": " << fmtNum(va.logBlocksPerChunk, 3) << ",\n"
		   << "      \"foliage_per_chunk\": " << fmtNum(va.foliageBlocksPerChunk, 3) << ",\n"
		   << "      \"canopy_column_pct\": " << fmtNum(va.canopyColumnPct, 3) << ",\n"
		   << "      \"canopy_column_criterion\": \"fraction of sampled columns containing >= 1 leaf block at any Y\",\n"
		   << "      \"trunk_column_proxy_total\": " << va.trunkColumnCount << ",\n"
		   << "      \"trunk_column_proxy_per_chunk\": " << fmtNum(va.trunkColumnsPerChunk, 3) << ",\n"
		   << "      \"trunk_column_proxy_criterion\": \"columns with >= 3 vertically contiguous log blocks (proxy, not exact tree count)\",\n"
		   << "      \"small_veg_per_chunk\": " << fmtNum(va.smallVegBlocksPerChunk, 3) << ",\n"
		   << "      \"ground_props_per_chunk\": " << fmtNum(va.groundPropBlocksPerChunk, 3) << ",\n"
		   << "      \"ground_props_provenance\": \"block-type voxel count (cobble/mossy/cactus/bamboo/mushroom), not distinct placed props\",\n"
		   << "      \"aquatic_veg_per_chunk\": " << fmtNum(va.aquaticVegBlocksPerChunk, 3) << ",\n"
		   << "      \"submerged_mangrove_root_cols\": " << va.submergedMangroveRootCols << ",\n"
		   << "      \"accepted_tree_anchors_total\": " << va.acceptedTreeCount << ",\n"
		   << "      \"accepted_trees_per_chunk\": " << fmtNum(va.acceptedTreesPerChunk, 3) << ",\n"
		   << "      \"accepted_age_counts\": {\"young\": " << va.acceptedAgeCounts[0]
		   << ", \"standard\": " << va.acceptedAgeCounts[1]
		   << ", \"tall\": " << va.acceptedAgeCounts[2]
		   << ", \"old_growth\": " << va.acceptedAgeCounts[3] << "},\n"
		   << "      \"accepted_species_counts\": {";
		{
			bool firstSp = true;
			for (size_t fi = 0; fi < worldgen::kFeatureFamilyCount; ++fi)
			{
				if (va.acceptedFamilyCounts[fi] == 0)
					continue;
				if (!firstSp) os << ", ";
				firstSp = false;
				os << "\"" << worldgen::featureFamilyName(static_cast<worldgen::FeatureFamily>(fi))
				   << "\": " << va.acceptedFamilyCounts[fi];
			}
		}
		os << "},\n"
		   << "      \"tree_spacing_available\": " << (va.treeSpacingAvailable ? "true" : "false") << ",\n"
		   << "      \"tree_spacing_boundary_excluded\": " << va.treeSpacingBoundaryExcluded << ",\n"
		   << "      \"tree_height_nominal_blocks\": ";
		writeQuantilesJson(os, va.treeHeightBlocks);
		os << ",\n      \"tree_height_center_voxel_proxy_blocks\": ";
		writeQuantilesJson(os, va.treeCenterVoxelHeightBlocks);
		os << ",\n      \"tree_nearest_spacing_blocks\": ";
		writeQuantilesJson(os, va.treeNearestSpacingBlocks);
		os << ",\n      \"canopy_stand_components\": ";
		writeComponentsJson(os, va.canopyStands);
		os << ",\n      \"forest_clearing_components\": ";
		writeComponentsJson(os, va.forestClearings);
		os << "\n"
		   << "    },\n"
		   << "    \"underground\": {\n"
		   << "      \"cave_candidate_voxels\": " << va.caveCandidateVoxels << ",\n"
		   << "      \"cave_stratum_criterion\": \"BEDROCK_LEVEL < y <= min(95, substrateHeight - 8)\",\n"
		   << "      \"cave_air_pct\": " << fmtNum(va.caveAirPct, 4) << ",\n"
		   << "      \"cave_water_lower_voxels\": " << va.caveWaterLowerVoxels << ",\n"
		   << "      \"cave_water_upper_voxels\": " << va.caveWaterUpperVoxels << ",\n"
		   << "      \"cave_lava_voxels\": " << va.caveLavaVoxels << ",\n"
		   << "      \"decoration_block_counts_provenance\": \"total chunk block counts of DRIPSTONE_BLOCK/MOSS_BLOCK/MAGMA (not attributed to cave vs surface origin)\",\n"
		   << "      \"dripstone_voxels\": " << va.dripstoneVoxels << ",\n"
		   << "      \"moss_voxels\": " << va.mossVoxels << ",\n"
		   << "      \"magma_voxels\": " << va.magmaVoxels << "\n"
		   << "    },\n"
		   << "    \"ores_by_y_band\": {\n";
		for (size_t og = 0; og < 8; ++og)
		{
			os << "      \"" << kOreNames[og] << "\": {\"per_chunk\":" << fmtNum(va.orePerChunk[og], 3)
			   << ",\"bands\":[";
			for (size_t band = 0; band < 5; ++band)
				os << va.oreCounts[og][band] << (band + 1 < 5 ? "," : "");
			os << "]}" << (og + 1 < 8 ? ",\n" : "\n");
		}
		os << "    },\n"
		   << "    \"surface_vs_post_erosion_height_delta\": {\"columns_compared\":" << va.heightDeltaColumnsCompared
		   << ",\"sampling_kind\":\"sampled_4_columns_per_chunk_0_0_8_8_15_0_0_15\""
		   << ",\"mean_abs\":" << fmtNum(va.meanAbsHeightDelta, 3)
		   << ",\"max_abs\":" << va.maxAbsHeightDelta << "},\n"
		   << "    \"surface_material_vs_chunk_parity\": {\"columns_compared\":" << va.surfaceMaterialColumnsCompared
		   << ",\"sampling_kind\":\"sampled_4_interior_columns_per_chunk_4_4_8_8_11_4_4_11\""
		   << ",\"classification_kind\":\"heuristic_post_pass_attribution\""
		   << ",\"exact_matches\":" << va.surfaceMaterialExactMatches
		   << ",\"possible_3d_perturbation\":" << va.surfaceMaterialPossiblePerturb3d
		   << ",\"possible_cave\":" << va.surfaceMaterialPossibleCave
		   << ",\"possible_decoration\":" << va.surfaceMaterialPossibleDecoration
		   << ",\"unexplained_mismatches\":" << va.surfaceMaterialUnexplainedMismatches
		   << ",\"match_pct\":" << fmtNum(va.surfaceMaterialMatchPct, 2) << "}\n";
	}
	else
	{
		os << "\n";
	}
	os << "  },\n";

	os << "  \"points_of_interest\": [\n";
	for (size_t i = 0; i < r.pois.size(); ++i)
	{
		const auto &p = r.pois[i];
		os << "    {\"kind\":\"" << jsonEscape(p.kind)
		   << "\",\"x\":" << p.worldX << ",\"z\":" << p.worldZ
		   << ",\"height\":" << p.height << ",\"water_level\":" << p.waterLevel
		   << ",\"biome\":\"" << biomeTypeString[static_cast<size_t>(p.biome)]
		   << "\",\"detail\":\"" << jsonEscape(p.detail) << "\"}"
		   << (i + 1 < r.pois.size() ? ",\n" : "\n");
	}
	os << "  ]\n}\n";
	return os.str();
}

std::string formatReportMarkdown(const AnalyzerReport &r)
{
	std::ostringstream os;
	os << "# Worldgen Analyzer Report (v" << r.generatorVersion << ", schema v" << AnalyzerReport::kSchemaVersion << ")\n\n"
	   << "- **Preset:** `" << r.config.presetName << "`\n"
	   << "- **Seed:** `" << r.config.seed << "`\n"
	   << "- **Center:** `(" << r.config.centerX << ", " << r.config.centerZ << ")`\n"
	   << "- **Grid:** `" << r.config.width << " x " << r.config.height
	   << "` at `step = " << r.config.step << "` blocks "
	   << "(world X `[" << r.worldMinX << ", " << r.worldMaxX << "]`, Z `["
	   << r.worldMinZ << ", " << r.worldMaxZ << "]`, area `" << fmtNum(r.areaKm2, 4) << " km²`)\n"
	   << "- **Regional footprints:** " << (r.landmarksComplete ? std::to_string(r.landmarks.size()) :
			"unavailable (over 4096 cells, split the window)") << "\n"
	   << "- **Quantile method:** `nearest_rank`\n"
	   << "- **Sampling time:** `" << fmtNum(r.sampleElapsedMs, 2) << " ms` "
	   << "(denseTiles=" << r.samplingStats.denseTiles
	   << ", fallbackPixels=" << r.samplingStats.fallbackPixels
	   << ", peakScratch=" << (r.samplingStats.peakScratchBytes / 1024) << " KiB)\n"
	   << "- **Provenance:** 2D surface = `"
	   << (r.config.step == 1 ? "exact canonical block grid (post-erosion 2D)"
							  : "sampled 2D approximation at step=" + std::to_string(r.config.step))
	   << "`, drainage graph = `exact 320x320 cell graph`, chunk voxels = `"
	   << (r.voxelAudit.enabled ? "exact generated chunks" : "not run") << "`\n\n";

	os << "## Coverage & Fragmentation (sampled 2D)\n\n"
	   << "| Metric | Value |\n|---|---:|\n"
	   << "| Land / Ocean / Frozen Ocean / Coral / Beach | "
	   << fmtNum(r.hydrology.landPct, 2) << "% / "
	   << fmtNum(r.hydrology.oceanPct, 2) << "% / "
	   << fmtNum(r.hydrology.frozenOceanPct, 2) << "% / "
	   << fmtNum(r.hydrology.coralReefPct, 2) << "% / "
	   << fmtNum(r.hydrology.beachPct, 2) << "% |\n"
	   << "| River / Inland Wet / Elevated Water (>Y=64) | "
	   << fmtNum(r.hydrology.riverPct, 2) << "% / "
	   << fmtNum(r.hydrology.inlandNonOceanWetPct, 2) << "% / "
	   << fmtNum(r.hydrology.elevatedWaterPct, 2) << "% |\n"
	   << "| Terrestrial components (total / interior / boundary-censored) | "
	   << r.terrestrialComponentsTotal << " / " << r.terrestrialComponentsInterior
	   << " / " << r.terrestrialComponentsBoundary << " |\n"
	   << "| Terrestrial components per km² (total / interior) | "
	   << fmtNum(r.terrestrialComponentsPerKm2, 2) << " / "
	   << fmtNum(r.terrestrialInteriorComponentsPerKm2, 2) << " |\n"
	   << "| Single-sample interior component fraction | "
	   << fmtNum(r.terrestrialSingleSampleFraction * 100.0, 2) << "% |\n"
	   << "| Interior component area p50 / p90 / max (blocks²) | "
	   << fmtNum(r.terrestrialInteriorAreaBlocks2.p50, 0) << " / "
	   << fmtNum(r.terrestrialInteriorAreaBlocks2.p90, 0) << " / "
	   << fmtNum(r.terrestrialInteriorAreaBlocks2.max, 0) << " |\n"
	   << "| Biome edge transition rate (all / terrestrial) | "
	   << fmtNum(r.boundaryTransitionRate * 100.0, 2) << "% / "
	   << fmtNum(r.terrestrialBoundaryTransitionRate * 100.0, 2) << "% |\n"
	   << "| Shannon diversity / effective biome count | "
	   << fmtNum(r.shannonDiversity, 3) << " / " << fmtNum(r.effectiveBiomeCount, 2) << " |\n\n";

	os << "## Relief & Slope\n\n"
	   << "| Metric | Value |\n|---|---:|\n"
	   << "| Land height min / p05 / p50 / p95 / p99 / max | "
	   << fmtNum(r.relief.heightLand.min, 0) << " / " << fmtNum(r.relief.heightLand.p05, 0) << " / "
	   << fmtNum(r.relief.heightLand.p50, 0) << " / " << fmtNum(r.relief.heightLand.p95, 0) << " / "
	   << fmtNum(r.relief.heightLand.p99, 0) << " / " << fmtNum(r.relief.heightLand.max, 0) << " |\n"
	   << "| Land >= 120 / >= 160 / >= 200 | "
	   << fmtNum(r.relief.landAbove120Pct, 2) << "% / "
	   << fmtNum(r.relief.landAbove160Pct, 2) << "% / "
	   << fmtNum(r.relief.landAbove200Pct, 2) << "% |\n";
	if (r.relief.localReliefAvailable)
	{
		os << "| Local relief amplitude (" << r.relief.reliefWindowBlocks << "b window) p50 / p95 / max | "
		   << fmtNum(r.relief.localReliefAmplitude.p50, 1) << " / "
		   << fmtNum(r.relief.localReliefAmplitude.p95, 1) << " / "
		   << fmtNum(r.relief.localReliefAmplitude.max, 1) << " |\n";
	}
	else
	{
		os << "| Local relief amplitude | unavailable (grid too small) |\n";
	}
	if (r.relief.prominenceAvailable)
	{
		os << "| Peaks prominence >= 20 / >= 30 / max | "
		   << r.relief.peaksAbove20 << " / " << r.relief.peaksAbove30 << " / "
		   << fmtNum(r.relief.maxProminence, 1) << " |\n";
	}
	else
	{
		os << "| Peak prominence | unavailable (grid too small) |\n";
	}
	if (r.relief.slopeAvailable)
	{
		os << "| Slope (" << (r.relief.slopeIsExactBlockStep ? "exact 1b" : "sampled")
		   << ") p50 / p95 / p99 / max | "
		   << fmtNum(r.relief.slopeMaxDelta.p50, 3) << " / "
		   << fmtNum(r.relief.slopeMaxDelta.p95, 3) << " / "
		   << fmtNum(r.relief.slopeMaxDelta.p99, 3) << " / "
		   << fmtNum(r.relief.slopeMaxDelta.max, 3) << " |\n";
	}
	else
	{
		os << "| Slope | unavailable |\n";
	}
	if (r.relief.plainsSlopeMaxDelta.count)
		os << "| Plains slope (step 1) p50, blocks/block | "
		   << fmtNum(r.relief.plainsSlopeMaxDelta.p50, 3)
		   << " (n=" << r.relief.plainsSlopeMaxDelta.count << ") |\n";
	else
		os << "| Plains slope (step 1) p50 | unavailable |\n";
	os << "| Dominant relief (roll/plat/mass/cany/clif/bas) | ";
	for (size_t k = 0; k < r.relief.dominantProfilePct.size(); ++k)
		os << fmtNum(r.relief.dominantProfilePct[k], 1) << "%" << (k + 1 < 6 ? " / " : " |\n\n");

	os << "## Hydrology\n\n"
	   << "| Metric | Value |\n|---|---:|\n"
	   << "| Exact drainage cells (total / land / active nodes / links) | "
	   << r.hydrology.drainageCellsTotal << " / " << r.hydrology.drainageCellsLand << " / "
	   << r.hydrology.activeNodes << " / " << r.hydrology.activeLinks << " |\n"
	   << "| Headwaters / Confluences / Ocean outlets / Inland lakes / Dry sinks | "
	   << r.hydrology.headwaterNodes << " / " << r.hydrology.confluenceNodes << " / "
	   << r.hydrology.oceanOutlets << " / " << r.hydrology.inlandTerminalLakes << " / "
	   << r.hydrology.drySinks << " |\n"
	   << "| Links by discharge order (1–4) | " << r.hydrology.orders[0] << " / "
	   << r.hydrology.orders[1] << " / " << r.hydrology.orders[2] << " / " << r.hydrology.orders[3] << " |\n"
	   << "| Discharge at cap " << worldgen::dischargeCap << " | " << r.hydrology.dischargeHistogram.back()
	   << "/" << r.hydrology.activeNodes << " |\n"
	   << "| Open tarns / arrivals at connected lakes >= 2000 blocks | " << r.hydrology.openTarns
	   << " / " << r.hydrology.chainsToConnectedLake << " |\n"
	   << "| Lake measurements (ok / empty / failed / status) | "
	   << r.hydrology.lakeMeasurementsSucceeded << " / " << r.hydrology.lakeMeasurementsEmpty
	   << " / " << r.hydrology.lakeMeasurementsFailed << " ("
	   << (r.hydrology.lakeMeasurementStatus.empty() ? std::string("none") : r.hydrology.lakeMeasurementStatus) << ") |\n"
	   << "| Chains reaching ocean or connected lake >= 2000 | "
	   << (r.hydrology.chainReachingOceanOrConnectedLakeAvailable
			   ? (fmtNum(r.hydrology.chainReachingOceanOrConnectedLakePct, 2) + "%")
			   : ("N/A (" + std::to_string(r.hydrology.chainsToUnmeasuredLake) + " unmeasured)"))
	   << " |\n"
	   << "| Active catchment histogram [1.." << kDrainageFlowCap << "] | ";
	for (int k = 1; k <= kDrainageFlowCap; ++k)
		os << r.hydrology.flowHistogramActive[k] << (k == kDrainageFlowCap ? " |\n" : " / ");
	os << "| Active flow cap saturation (flow==" << r.hydrology.activeFlowSaturation.flowCapValue << ") | ";
	if (r.hydrology.activeFlowSaturation.defined)
	{
		os << r.hydrology.activeFlowSaturation.activeSaturatedNodes << "/"
		   << r.hydrology.activeFlowSaturation.activeNodes << " ("
		   << fmtNum(r.hydrology.activeFlowSaturation.activeSaturationPct, 2) << "%) |\n";
	}
	else
	{
		os << "N/A (0 active nodes) |\n";
	}
	const auto distribution = [&](const char *name, const QuantileStats &q) {
		os << "| " << name << " p50 / p90 / p99 / max | ";
		if (q.count)
			os << fmtNum(q.p50, 2) << " / " << fmtNum(q.p90, 2) << " / "
			   << fmtNum(q.p99, 2) << " / " << fmtNum(q.max, 2);
		else
			os << "N/A";
		os << " |\n";
	};
	distribution("Nominal width", r.hydrology.nominalWidthBlocks);
	distribution("Connected lake area", r.hydrology.lakeArea);
	distribution("Lake depth", r.hydrology.lakeDepth);
	distribution("Excavation", r.hydrology.excavation);
	distribution("Fill", r.hydrology.fill);
	os << "| Chain length p50 / p90 / max (blocks) | "
	   << fmtNum(r.hydrology.chainLengthBlocks.p50, 0) << " / "
	   << fmtNum(r.hydrology.chainLengthBlocks.p90, 0) << " / "
	   << fmtNum(r.hydrology.chainLengthBlocks.max, 0) << " |\n"
	   << "| Chains reaching ocean / terminating inland | "
	   << fmtNum(r.hydrology.chainReachingOceanPct, 1) << "% / "
	   << fmtNum(r.hydrology.chainTerminatingInlandPct, 1) << "% |\n"
	   << "| River width proxy p50 / p90 / max (blocks) | "
	   << fmtNum(r.hydrology.riverWidthBlocks.p50, 1) << " / "
	   << fmtNum(r.hydrology.riverWidthBlocks.p90, 1) << " / "
	   << fmtNum(r.hydrology.riverWidthBlocks.max, 1) << " |\n"
	   << "| Rasterized link connectivity (exact 1b) | "
	   << connectivityStatusName(r.hydrology.rasterLinkConnectivityStatus) << " ("
	   << r.hydrology.rasterLinksConnected << "/" << r.hydrology.rasterLinksTested;
	if (r.hydrology.rasterLinksTested > 0)
		os << ", " << fmtNum(r.hydrology.rasterLinkConnectivityPct, 2) << "%";
	os << ") |\n\n";

	if (r.voxelAudit.enabled)
	{
		const auto &va = r.voxelAudit;
		os << "## Exact Chunk Voxel Audit (" << va.chunksSampled << " chunks, stride "
		   << va.chunkStride << ")\n\n"
		   << "| Metric | Value | Provenance / Denominator |\n|---|---:|---|\n"
		   << "| Canopy column coverage | " << fmtNum(va.canopyColumnPct, 2)
		   << "% | columns with >= 1 leaf block / " << va.columnsSampled << " columns |\n"
		   << "| Logs / foliage / trunk-proxy per chunk | "
		   << fmtNum(va.logBlocksPerChunk, 2) << " / "
		   << fmtNum(va.foliageBlocksPerChunk, 2) << " / "
		   << fmtNum(va.trunkColumnsPerChunk, 2) << " | trunk proxy = >= 3 contiguous vertical logs |\n"
		   << "| Small veg / ground-prop blocks / aquatic veg per chunk | "
		   << fmtNum(va.smallVegBlocksPerChunk, 2) << " / "
		   << fmtNum(va.groundPropBlocksPerChunk, 2) << " / "
		   << fmtNum(va.aquaticVegBlocksPerChunk, 2) << " | block-type voxel counts (not distinct props) |\n"
		   << "| Accepted trees total / per chunk | "
		   << va.acceptedTreeCount << " / " << fmtNum(va.acceptedTreesPerChunk, 2)
		   << " | Matern-accepted anchors (young=" << va.acceptedAgeCounts[0]
		   << ", std=" << va.acceptedAgeCounts[1] << ", tall=" << va.acceptedAgeCounts[2]
		   << ", old_growth=" << va.acceptedAgeCounts[3] << ") |\n"
		   << "| Nominal tree height p50 / p90 / max (blocks) | "
		   << fmtNum(va.treeHeightBlocks.p50, 1) << " / "
		   << fmtNum(va.treeHeightBlocks.p90, 1) << " / "
		   << fmtNum(va.treeHeightBlocks.max, 1) << " | " << va.treeHeightBlocks.count
		   << " anchor geometries (center voxel proxy p50=" << fmtNum(va.treeCenterVoxelHeightBlocks.p50, 1) << ") |\n"
		   << "| Tree nearest-neighbor spacing p25 / p50 / p90 (blocks) | ";
		if (va.treeSpacingAvailable)
		{
			os << fmtNum(va.treeNearestSpacingBlocks.p25, 2) << " / "
			   << fmtNum(va.treeNearestSpacingBlocks.p50, 2) << " / "
			   << fmtNum(va.treeNearestSpacingBlocks.p90, 2)
			   << " | spatial-hash NN (Hanisch border-censored: n=" << va.treeNearestSpacingBlocks.count
			   << ", edge-excluded=" << va.treeSpacingBoundaryExcluded << ") |\n";
		}
		else
		{
			os << "N/A | unavailable (requires contiguous chunkStride == 1 grid with interior anchors) |\n";
		}
		os << "| Canopy stand / clearing interior area p50 (cols) | "
		   << va.canopyStands.interiorAreaP50 << " / " << va.forestClearings.interiorAreaP50
		   << " | stands=" << va.canopyStands.totalComponents << ", clearings=" << va.forestClearings.totalComponents << " |\n"
		   << "| Cave air volume | " << fmtNum(va.caveAirPct, 2)
		   << "% | `BEDROCK < y <= min(95, substrate-8)` (" << va.caveCandidateVoxels << " candidate voxels) |\n"
		   << "| Cave water (lower / upper) / lava voxels | "
		   << va.caveWaterLowerVoxels << " / " << va.caveWaterUpperVoxels << " / "
		   << va.caveLavaVoxels << " | underground stratum only |\n"
		   << "| Dripstone / moss / magma block counts | "
		   << va.dripstoneVoxels << " / " << va.mossVoxels << " / " << va.magmaVoxels
		   << " | total chunk block counts (cave + surface) |\n"
		   << "| Surface heightMap vs 2D post-erosion |mean / max delta| | "
		   << fmtNum(va.meanAbsHeightDelta, 2) << " / " << va.maxAbsHeightDelta
		   << " | sampled 4 cols/chunk (" << va.heightDeltaColumnsCompared << " columns compared) |\n\n";
	}

	if (!r.pois.empty())
	{
		os << "## Candidate Points of Interest\n\n"
		   << "| Kind | World (X, Z) | Height | Water | Biome | Detail |\n"
		   << "|---|---:|---:|---:|---|---|\n";
		for (const auto &p : r.pois)
		{
			os << "| `" << p.kind << "` | `(" << p.worldX << ", " << p.worldZ << ")` | "
			   << p.height << " | " << p.waterLevel << " | "
			   << biomeTypeString[static_cast<size_t>(p.biome)] << " | " << p.detail << " |\n";
		}
		os << "\n";
	}

	return os.str();
}

PerfBenchmarkReport runPerfBenchmark(const PerfBenchmarkConfig &config)
{
	using Clock = std::chrono::steady_clock;
	PerfBenchmarkReport out{};
	out.generatorVersion = TerrainGenerator::kGeneratorVersion;
	out.config = config;
	out.seed = config.seed;

	if (!validatePerfConfig(config, out.error))
	{
		out.ok = false;
		return out;
	}

	out.drainageCacheBytesPerWorker = TerrainGenerator::drainageCacheBytes();
	out.provinceCacheBytesPerWorker = TerrainGenerator::provinceCacheBytes();
	out.geologyCacheBytesPerWorker = TerrainGenerator::geologyCacheBytes();
	out.workerCacheBytesPerWorker = TerrainGenerator::workerCacheBytes();
	out.denseScratchCapBytes = TerrainGenerator::kMaxDenseDomainPoints *
							   TerrainGenerator::kBiomeRegionScratchFields * sizeof(float);
	out.tiledScratchCapBytes = TerrainGenerator::kMaxTileDensePoints *
							   TerrainGenerator::kBiomeRegionScratchFields * sizeof(float);
	out.chunkTargetBytes = ReusableChunkBuffers::approxBytes();

	TerrainGenerator gen(config.seed);
	ReusableChunkBuffers chunkBuf;
	const int grid = config.chunkGrid;
	const int half = grid / 2;

	auto addCase = [&](const std::string &name, const std::string &category, const std::string &unit,
					   std::vector<double> samples, bool hasRegion = false,
					   TerrainGenerator::BiomeRegionStats rstats = {}, size_t failed = 0) {
		const QuantileStats q = computeQuantiles(std::move(samples));
		PerfCaseResult c{};
		c.name = name;
		c.category = category;
		c.unit = unit;
		c.stats = q;
		c.p95Representative = (q.count >= 20);
		c.p99Representative = (q.count >= 100);
		c.regionStats = rstats;
		c.hasRegionStats = hasRegion;
		c.failedCalls = failed;
		if (failed > 0)
		{
			out.ok = false;
			if (out.error.empty())
				out.error = "perf case " + name + " had " + std::to_string(failed) + " failed call(s)";
		}
		out.cases.push_back(std::move(c));
	};

	// Warm allocator once before timed cases.
	gen.generateChunkInto(0, 0, chunkBuf.target());

	// -----------------------------------------------------------------------
	// A. Strict Cache Microbenchmarks (identical seed, coords, allocation;
	//    cache reset / warmup strictly OUTSIDE timed sections, P2-02)
	// -----------------------------------------------------------------------
	{
		const int nChunks = config.microChunkSamples;
		std::vector<std::pair<int, int>> coords;
		coords.reserve(static_cast<size_t>(nChunks));
		for (int i = 0; i < nChunks; ++i)
		{
			const int cx = ((i % 10) - 5) * config.dispersedStride * CHUNK_SIZE;
			const int cz = ((i / 10) - 5) * config.dispersedStride * CHUNK_SIZE;
			coords.emplace_back(cx, cz);
		}

		std::vector<double> coldMs, warmMs;
		coldMs.reserve(static_cast<size_t>(nChunks));
		warmMs.reserve(static_cast<size_t>(nChunks));
		for (const auto &[wx, wz] : coords)
		{
			TerrainGenerator::resetDiagnosticCaches();
			const auto t0 = Clock::now();
			gen.generateChunkInto(wx, wz, chunkBuf.target());
			coldMs.push_back(std::chrono::duration<double, std::milli>(Clock::now() - t0).count());

			// Now the drainage cells for (wx, wz) are warm in the cache.
			const auto t1 = Clock::now();
			gen.generateChunkInto(wx, wz, chunkBuf.target());
			warmMs.push_back(std::chrono::duration<double, std::milli>(Clock::now() - t1).count());
		}
		addCase("micro_chunk_cold", "micro_cache", "ms/chunk", std::move(coldMs));
		addCase("micro_chunk_warm", "micro_cache", "ms/chunk", std::move(warmMs));
	}

	{
		const int nPts = config.pointSamples;
		std::vector<std::pair<int, int>> ptCoords;
		ptCoords.reserve(static_cast<size_t>(nPts));
		for (int i = 0; i < nPts; ++i)
		{
			const int wx = ((i * 73) % 401 - 200) * 113;
			const int wz = ((i * 137) % 401 - 200) * 113;
			ptCoords.emplace_back(wx, wz);
		}

		std::vector<double> bioCold, bioWarm, smpCold, smpWarm;
		bioCold.reserve(static_cast<size_t>(nPts));
		bioWarm.reserve(static_cast<size_t>(nPts));
		smpCold.reserve(static_cast<size_t>(nPts));
		smpWarm.reserve(static_cast<size_t>(nPts));

		volatile int sink = 0;
		for (const auto &[wx, wz] : ptCoords)
		{
			// Exact same coordinate measured cold (reset outside timer) then warm (immediately after).
			TerrainGenerator::resetDiagnosticCaches();
			const auto t0 = Clock::now();
			sink += static_cast<int>(gen.getBiomeAt(wx, wz));
			bioCold.push_back(std::chrono::duration<double, std::micro>(Clock::now() - t0).count());

			const auto t1 = Clock::now();
			sink += static_cast<int>(gen.getBiomeAt(wx, wz));
			bioWarm.push_back(std::chrono::duration<double, std::micro>(Clock::now() - t1).count());
		}

		for (const auto &[wx, wz] : ptCoords)
		{
			TerrainGenerator::resetDiagnosticCaches();
			const auto t0 = Clock::now();
			sink += gen.getTerrainSample(wx, wz).postErosionHeight;
			smpCold.push_back(std::chrono::duration<double, std::micro>(Clock::now() - t0).count());

			const auto t1 = Clock::now();
			sink += gen.getTerrainSample(wx, wz).postErosionHeight;
			smpWarm.push_back(std::chrono::duration<double, std::micro>(Clock::now() - t1).count());
		}
		(void)sink;

		addCase("micro_point_getBiomeAt_cold", "micro_cache", "us/query", std::move(bioCold));
		addCase("micro_point_getBiomeAt_warm", "micro_cache", "us/query", std::move(bioWarm));
		addCase("micro_point_getTerrainSample_cold", "micro_cache", "us/query", std::move(smpCold));
		addCase("micro_point_getTerrainSample_warm", "micro_cache", "us/query", std::move(smpWarm));
	}

	// -----------------------------------------------------------------------
	// B. Representative Streaming Benchmarks (adjacent & dispersed traversals)
	// -----------------------------------------------------------------------
	auto benchStream = [&](const std::string &name, int strideChunks, bool clearBeforePass) {
		if (clearBeforePass)
			TerrainGenerator::resetDiagnosticCaches();
		std::vector<double> samples;
		samples.reserve(static_cast<size_t>(grid) * static_cast<size_t>(grid));
		for (int cz = 0; cz < grid; ++cz)
		{
			for (int cx = 0; cx < grid; ++cx)
			{
				const int wx = (cx - half) * strideChunks * CHUNK_SIZE;
				const int wz = (cz - half) * strideChunks * CHUNK_SIZE;
				const auto t0 = Clock::now();
				gen.generateChunkInto(wx, wz, chunkBuf.target());
				samples.push_back(std::chrono::duration<double, std::milli>(Clock::now() - t0).count());
			}
		}
		addCase(name, "streaming", "ms/chunk", std::move(samples));
	};

	benchStream("stream_chunk_adjacent_pass1_empty_cache", 1, true);
	benchStream("stream_chunk_adjacent_pass2_reused_cache", 1, false);
	benchStream("stream_chunk_dispersed_pass1_empty_cache", config.dispersedStride, true);
	benchStream("stream_chunk_dispersed_pass2_reused_cache", config.dispersedStride, false);

	// Per-stage chunk generation profile (adjacent grid).
	{
		TerrainGenerator::resetDiagnosticCaches();
		for (int cz = 0; cz < grid; ++cz)
			for (int cx = 0; cx < grid; ++cx)
				gen.generateChunkProfiled((cx - half) * CHUNK_SIZE,
										  (cz - half) * CHUNK_SIZE, out.stageProfile);
	}

	// -----------------------------------------------------------------------
	// C. Map / Region Benchmarks (pre-warmed scratch/output buffers to isolate
	//    cache vs allocation; return values & stats aggregated across all iters)
	// -----------------------------------------------------------------------
	{
		const int iters = config.mapIterations;
		const int dim = config.mapSize;
		TerrainGenerator::BiomeRegionScratch scratch;
		scratch.retainedPointsCap = TerrainGenerator::kMaxDenseDomainPoints;
		std::vector<BiomeType> biomeOut;
		std::vector<TerrainGenerator::TerrainSample> sampleOut;
		biomeOut.reserve(static_cast<size_t>(dim) * static_cast<size_t>(dim));
		sampleOut.reserve(static_cast<size_t>(dim) * static_cast<size_t>(dim));

		auto benchBiomeMap = [&](const std::string &name, float zoom, bool cold) {
			const BiomeRegionGrid g = makeBiomeRegionGrid(0.0f, 0.0f, 1.0f / zoom, dim, dim);
			// Pre-warm scratch/output allocations outside timed loop.
			TerrainGenerator::BiomeRegionStats warmStats{};
			if (!gen.getBiomeRegion(g, biomeOut, &scratch, {}, &warmStats))
			{
				addCase(name, "map_region", "ms/map", {}, true, warmStats, 1);
				return;
			}
			std::vector<double> times;
			times.reserve(static_cast<size_t>(iters));
			TerrainGenerator::BiomeRegionStats aggStats{};
			size_t failed = 0;
			for (int i = 0; i < iters; ++i)
			{
				if (cold)
					TerrainGenerator::resetDiagnosticCaches();
				TerrainGenerator::BiomeRegionStats st{};
				const auto t0 = Clock::now();
				const bool ok = gen.getBiomeRegion(g, biomeOut, &scratch, {}, &st);
				const double ms = std::chrono::duration<double, std::milli>(Clock::now() - t0).count();
				if (!ok || biomeOut.size() != static_cast<size_t>(dim) * static_cast<size_t>(dim))
					++failed;
				else
					times.push_back(ms);
				aggStats.denseTiles += st.denseTiles;
				aggStats.fallbackPixels += st.fallbackPixels;
				aggStats.peakDensePoints = std::max(aggStats.peakDensePoints, st.peakDensePoints);
				aggStats.peakScratchBytes = std::max(aggStats.peakScratchBytes, st.peakScratchBytes);
			}
			addCase(name, "map_region", "ms/map", std::move(times), true, aggStats, failed);
		};

		auto benchSampleMap = [&](const std::string &name, float zoom, bool cold) {
			const BiomeRegionGrid g = makeBiomeRegionGrid(0.0f, 0.0f, 1.0f / zoom, dim, dim);
			TerrainGenerator::BiomeRegionStats warmStats{};
			if (!gen.getTerrainSampleRegion(g, sampleOut, &scratch, {}, &warmStats))
			{
				addCase(name, "map_region", "ms/map", {}, true, warmStats, 1);
				return;
			}
			std::vector<double> times;
			times.reserve(static_cast<size_t>(iters));
			TerrainGenerator::BiomeRegionStats aggStats{};
			size_t failed = 0;
			for (int i = 0; i < iters; ++i)
			{
				if (cold)
					TerrainGenerator::resetDiagnosticCaches();
				TerrainGenerator::BiomeRegionStats st{};
				const auto t0 = Clock::now();
				const bool ok = gen.getTerrainSampleRegion(g, sampleOut, &scratch, {}, &st);
				const double ms = std::chrono::duration<double, std::milli>(Clock::now() - t0).count();
				if (!ok || sampleOut.size() != static_cast<size_t>(dim) * static_cast<size_t>(dim))
					++failed;
				else
					times.push_back(ms);
				aggStats.denseTiles += st.denseTiles;
				aggStats.fallbackPixels += st.fallbackPixels;
				aggStats.peakDensePoints = std::max(aggStats.peakDensePoints, st.peakDensePoints);
				aggStats.peakScratchBytes = std::max(aggStats.peakScratchBytes, st.peakScratchBytes);
			}
			addCase(name, "map_region", "ms/map", std::move(times), true, aggStats, failed);
		};

		benchBiomeMap("map_biome_256_zoom1.0_dense_cold", 1.0f, true);
		benchBiomeMap("map_biome_256_zoom1.0_dense_warm", 1.0f, false);
		benchBiomeMap("map_biome_256_zoom0.25_tiled_cold", 0.25f, true);
		benchBiomeMap("map_biome_256_zoom0.25_tiled_warm", 0.25f, false);
		benchBiomeMap("map_biome_256_zoom0.10_tiled_cold", 0.1f, true);
		benchBiomeMap("map_biome_256_zoom0.10_tiled_warm", 0.1f, false);

		benchSampleMap("map_sample_256_zoom1.0_dense_cold", 1.0f, true);
		benchSampleMap("map_sample_256_zoom1.0_dense_warm", 1.0f, false);
		benchSampleMap("map_sample_256_zoom0.10_tiled_cold", 0.1f, true);
		benchSampleMap("map_sample_256_zoom0.10_tiled_warm", 0.1f, false);
	}

	out.processPeakRssBytes = queryProcessPeakRssBytes();
	return out;
}

std::string formatPerfJson(const PerfBenchmarkReport &r)
{
	std::ostringstream os;
	os << "{\n"
	   << "  \"schema_version\": " << PerfBenchmarkReport::kSchemaVersion << ",\n"
	   << "  \"quantile_method\": \"nearest_rank\",\n"
	   << "  \"generator_version\": " << r.generatorVersion << ",\n"
	   << "  \"seed\": " << r.seed << ",\n"
	   << "  \"ok\": " << (r.ok ? "true" : "false") << ",\n"
	   << "  \"config\": {\n"
	   << "    \"chunk_grid\": " << r.config.chunkGrid << ",\n"
	   << "    \"dispersed_stride\": " << r.config.dispersedStride << ",\n"
	   << "    \"micro_chunk_samples\": " << r.config.microChunkSamples << ",\n"
	   << "    \"point_samples\": " << r.config.pointSamples << ",\n"
	   << "    \"map_iterations\": " << r.config.mapIterations << ",\n"
	   << "    \"map_size\": " << r.config.mapSize << "\n"
	   << "  },\n"
	   << "  \"memory_bytes\": {\n"
	   << "    \"drainage_cache_per_worker\": " << r.drainageCacheBytesPerWorker << ",\n"
	   << "    \"province_cache_per_worker\": " << r.provinceCacheBytesPerWorker << ",\n"
	   << "    \"geology_cache_per_worker\": " << r.geologyCacheBytesPerWorker << ",\n"
	   << "    \"generation_scratch_tls_bytes\": " << TerrainGenerator::generationScratchBytes() << ",\n"
	   << "    \"worldgen_cache_total_per_worker\": " << r.workerCacheBytesPerWorker << ",\n"
	   << "    \"biome_region_dense_scratch_cap\": " << r.denseScratchCapBytes << ",\n"
	   << "    \"biome_region_tiled_scratch_cap\": " << r.tiledScratchCapBytes << ",\n"
	   << "    \"chunk_target_buffers\": " << r.chunkTargetBytes << ",\n"
	   << "    \"process_peak_rss\": " << r.processPeakRssBytes << "\n"
	   << "  },\n";

	const double chunks = static_cast<double>(std::max<uint64_t>(1, r.stageProfile.chunks));
	os << "  \"chunk_stage_profile_ms_per_chunk\": {\n"
	   << "    \"chunks\": " << r.stageProfile.chunks << ",\n"
	   << "    \"noise2D\": " << fmtNum(r.stageProfile.noise2DMs / chunks, 4) << ",\n"
	   << "    \"aquifer\": " << fmtNum(r.stageProfile.aquiferNoiseMs / chunks, 4) << ",\n"
	   << "    \"erosion\": " << fmtNum(r.stageProfile.erosionMs / chunks, 4) << ",\n"
	   << "    \"base3D\": " << fmtNum(r.stageProfile.base3DNoiseMs / chunks, 4) << ",\n"
	   << "    \"spaghetti\": " << fmtNum(r.stageProfile.spaghettiNoiseMs / chunks, 4) << ",\n"
	   << "    \"cavern\": " << fmtNum(r.stageProfile.cavernNoiseMs / chunks, 4) << ",\n"
	   << "    \"voxelFill\": " << fmtNum(r.stageProfile.voxelFillMs / chunks, 4) << ",\n"
	   << "    \"ore\": " << fmtNum(r.stageProfile.oreMs / chunks, 4) << ",\n"
	   << "    \"decoration\": " << fmtNum(r.stageProfile.decorationMs / chunks, 4) << ",\n"
	   << "    \"vegetation\": " << fmtNum(r.stageProfile.vegetationMs / chunks, 4) << ",\n"
	   << "    \"border\": " << fmtNum(r.stageProfile.borderMs / chunks, 4) << ",\n"
	   << "    \"total\": " << fmtNum(r.stageProfile.totalMs / chunks, 4) << "\n"
	   << "  },\n"
	   << "  \"cases\": {\n";
	for (size_t i = 0; i < r.cases.size(); ++i)
	{
		const auto &c = r.cases[i];
		os << "    \"" << jsonEscape(c.name) << "\": {\"category\":\"" << jsonEscape(c.category)
		   << "\",\"unit\":\"" << jsonEscape(c.unit)
		   << "\",\"p95_representative\":" << (c.p95Representative ? "true" : "false")
		   << ",\"p99_representative\":" << (c.p99Representative ? "true" : "false")
		   << ",\"failed_calls\":" << c.failedCalls
		   << ",\"stats\":";
		writeQuantilesJson(os, c.stats, 4);
		if (c.hasRegionStats)
		{
			os << ",\"region_stats\":{\"dense_tiles_total\":" << c.regionStats.denseTiles
			   << ",\"fallback_pixels_total\":" << c.regionStats.fallbackPixels
			   << ",\"peak_scratch_bytes\":" << c.regionStats.peakScratchBytes << "}";
		}
		os << "}" << (i + 1 < r.cases.size() ? ",\n" : "\n");
	}
	os << "  }\n}\n";
	return os.str();
}

std::string formatPerfMarkdown(const PerfBenchmarkReport &r)
{
	std::ostringstream os;
	os << "# Worldgen CPU Performance Baseline (v" << r.generatorVersion
	   << ", schema v" << PerfBenchmarkReport::kSchemaVersion
	   << ", seed " << r.seed << ", nearest_rank)\n\n"
	   << "| Case | Category | Unit | N | p50 | p95 | p99 | Mean | Max | Repr(p95/p99) |\n"
	   << "|---|---|---|---:|---:|---:|---:|---:|---:|---|\n";
	for (const auto &c : r.cases)
	{
		os << "| `" << c.name << "` | " << c.category << " | " << c.unit << " | " << c.stats.count
		   << " | " << fmtNum(c.stats.p50, 3)
		   << " | " << fmtNum(c.stats.p95, 3)
		   << " | " << fmtNum(c.stats.p99, 3)
		   << " | " << fmtNum(c.stats.mean, 3)
		   << " | " << fmtNum(c.stats.max, 3)
		   << " | " << (c.p95Representative ? "Y" : "low") << "/" << (c.p99Representative ? "Y" : "low") << " |\n";
	}
	os << "\n## Memory Accounting\n\n"
	   << "- Drainage cache per worker: `" << (r.drainageCacheBytesPerWorker / 1024) << " KiB` ("
	   << r.drainageCacheBytesPerWorker << " bytes)\n"
	   << "- Province cache per worker: `" << r.provinceCacheBytesPerWorker << " bytes`\n"
	   << "- Geology cache per worker: `" << r.geologyCacheBytesPerWorker << " bytes`\n"
	   << "- Generation scratch (TLS, separate from caches): " << TerrainGenerator::generationScratchBytes() << " bytes\n"
	   << "- Total worker caches per worker: `" << (r.workerCacheBytesPerWorker / 1024) << " KiB` ("
	   << r.workerCacheBytesPerWorker << " bytes)\n"
	   << "- Biome region dense scratch cap: `" << (r.denseScratchCapBytes / (1024 * 1024))
	   << " MiB` (" << r.denseScratchCapBytes << " bytes)\n"
	   << "- Biome region tiled scratch cap: `" << (r.tiledScratchCapBytes / 1024)
	   << " KiB` (" << r.tiledScratchCapBytes << " bytes)\n"
	   << "- Reusable chunk target buffers: `" << (r.chunkTargetBytes / 1024)
	   << " KiB` (" << r.chunkTargetBytes << " bytes)\n"
	   << "- Process peak RSS / working set: `"
	   << fmtNum(static_cast<double>(r.processPeakRssBytes) / (1024.0 * 1024.0), 2) << " MiB`\n";
	return os.str();
}

int runAnalyzeCli(int argc, char **argv)
{
	AnalyzerConfig cfg{};
	for (int i = 2; i < argc; ++i)
	{
		const std::string_view arg(argv[i]);
		auto needNext = [&](int count) {
			if (i + count >= argc)
			{
				std::cerr << "missing value for " << arg << "\n";
				return false;
			}
			return true;
		};
		if (arg == "--preset")
		{
			if (!needNext(1)) return 2;
			const std::string_view p(argv[++i]);
			cfg.presetName = std::string(p);
			if (p == "macro") { cfg.width = 256; cfg.height = 256; cfg.step = 64; }
			else if (p == "regional") { cfg.width = 256; cfg.height = 256; cfg.step = 8; }
			else if (p == "local") { cfg.width = 256; cfg.height = 256; cfg.step = 1; }
			else { std::cerr << "unknown preset: " << p << " (use macro|regional|local)\n"; return 2; }
		}
		else if (arg == "--seed")
		{
			if (!needNext(1) || !parseIntArg(argv[++i], cfg.seed)) return 2;
		}
		else if (arg == "--center")
		{
			if (!needNext(2) || !parseIntArg(argv[i + 1], cfg.centerX) ||
				!parseIntArg(argv[i + 2], cfg.centerZ))
				return 2;
			i += 2;
		}
		else if (arg == "--size")
		{
			int sz = 0;
			if (!needNext(1) || !parseIntArg(argv[++i], sz)) return 2;
			cfg.width = sz;
			cfg.height = sz;
		}
		else if (arg == "--width")
		{
			if (!needNext(1) || !parseIntArg(argv[++i], cfg.width)) return 2;
		}
		else if (arg == "--height")
		{
			if (!needNext(1) || !parseIntArg(argv[++i], cfg.height)) return 2;
		}
		else if (arg == "--step")
		{
			if (!needNext(1) || !parseIntArg(argv[++i], cfg.step)) return 2;
		}
		else if (arg == "--out-dir")
		{
			if (!needNext(1)) return 2;
			cfg.outDir = argv[++i];
		}
		else if (arg == "--csv")
		{
			cfg.writeCsv = true;
		}
		else if (arg == "--no-maps")
		{
			cfg.writeMaps = false;
		}
		else if (arg == "--chunks")
		{
			if (!needNext(1) || !parseIntArg(argv[++i], cfg.chunkGrid)) return 2;
		}
		else if (arg == "--chunk-stride")
		{
			if (!needNext(1) || !parseIntArg(argv[++i], cfg.chunkStride)) return 2;
		}
		else if (arg == "--help" || arg == "-h")
		{
			std::cout << "usage: test_terrain --analyze [--preset macro|regional|local] "
						 "[--seed N] [--center X Z] [--size N | --width W --height H] "
						 "[--step S] [--out-dir DIR] [--csv] [--no-maps] "
						 "[--chunks N] [--chunk-stride S]\n";
			return 0;
		}
		else
		{
			std::cerr << "unknown --analyze option: " << arg << "\n";
			return 2;
		}
	}

	AnalyzerReport report;
	std::string err;
	if (!runAnalysis(cfg, report, err))
	{
		std::cerr << "worldgen analyzer failed: " << err << "\n";
		return 2;
	}
	std::cout << formatReportMarkdown(report);
	return 0;
}

int runAnalyzePerfCli(int argc, char **argv)
{
	PerfBenchmarkConfig cfg{};
	for (int i = 2; i < argc; ++i)
	{
		const std::string_view arg(argv[i]);
		auto needNext = [&](int count) {
			if (i + count >= argc)
			{
				std::cerr << "missing value for " << arg << "\n";
				return false;
			}
			return true;
		};
		if (arg == "--seed")
		{
			if (!needNext(1) || !parseIntArg(argv[++i], cfg.seed)) return 2;
		}
		else if (arg == "--chunk-grid")
		{
			if (!needNext(1) || !parseIntArg(argv[++i], cfg.chunkGrid)) return 2;
		}
		else if (arg == "--dispersed-stride")
		{
			if (!needNext(1) || !parseIntArg(argv[++i], cfg.dispersedStride)) return 2;
		}
		else if (arg == "--micro-chunks")
		{
			if (!needNext(1) || !parseIntArg(argv[++i], cfg.microChunkSamples)) return 2;
		}
		else if (arg == "--point-samples")
		{
			if (!needNext(1) || !parseIntArg(argv[++i], cfg.pointSamples)) return 2;
		}
		else if (arg == "--map-iters")
		{
			if (!needNext(1) || !parseIntArg(argv[++i], cfg.mapIterations)) return 2;
		}
		else if (arg == "--map-size")
		{
			if (!needNext(1) || !parseIntArg(argv[++i], cfg.mapSize)) return 2;
		}
		else if (arg == "--out-json")
		{
			if (!needNext(1)) return 2;
			cfg.outJson = argv[++i];
		}
		else if (arg == "--help" || arg == "-h")
		{
			std::cout << "usage: test_terrain --analyze-perf [--seed N] [--chunk-grid N] "
						 "[--dispersed-stride N] [--micro-chunks N] [--point-samples N] "
						 "[--map-iters N] [--map-size N] [--out-json FILE]\n";
			return 0;
		}
		else
		{
			std::cerr << "unknown --analyze-perf option: " << arg << "\n";
			return 2;
		}
	}

	std::string err;
	if (!validatePerfConfig(cfg, err))
	{
		std::cerr << "invalid --analyze-perf config: " << err << "\n";
		return 2;
	}

	const PerfBenchmarkReport report = runPerfBenchmark(cfg);
	if (!report.ok)
	{
		std::cerr << "perf benchmark failed: " << report.error << "\n";
		return 2;
	}
	if (!cfg.outJson.empty())
	{
		const std::filesystem::path p(cfg.outJson);
		if (!p.parent_path().empty())
		{
			std::error_code ec;
			std::filesystem::create_directories(p.parent_path(), ec);
		}
		std::ofstream out(p);
		if (!out)
		{
			std::cerr << "cannot open perf json output: " << cfg.outJson << "\n";
			return 2;
		}
		out << formatPerfJson(report);
		if (!out)
		{
			std::cerr << "failed writing perf json output\n";
			return 2;
		}
	}
	std::cout << formatPerfMarkdown(report);
	return 0;
}

} // namespace worldgen_analyzer
