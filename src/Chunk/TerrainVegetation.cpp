#include <Chunk/TerrainGenerator.hpp>
#include <Block/BlockTraits.hpp>
#include <algorithm>
#include <cmath>

// Vegetation placers (trees, mangroves, bamboo, giant mushrooms, ice spikes)
// — split out of TerrainGenerator.cpp so core noise/batch generation stays scannable.
//
// Feature seed-offset registry (review §4.5): every placer derives its RNG
// from treeHash(worldX, worldZ, m_seed + OFFSET). Offsets are WORLDGEN
// IDENTITY — append-only like the block catalog:
//   +100 oak-type tree candidate   +150 birch-type    +200 mature / species mix
//   +300 spruce/conifer            +400 jungle        +450 acacia/savanna
//   +480 dark-oak                  +520/521 cherry    +540 redwood
//   +560 palm                      +580 mangrove      +600 ice spike AND bamboo
//   +620 giant mushroom
//   +640 mature oak                +650 mature birch  +660 mature spruce
//   +670 mature redwood            +680 mature dark oak +690 mature cherry
//   +700 mature acacia             +710 mature jungle +720 mature mangrove
// (Noise-domain offsets live in TerrainGenerator.cpp: +1000..+11000 surface,
// +24000/+25000 ore, +26000..+36000 feature candidates.)

namespace
{

inline bool isReplaceableByWood(TextureType old, bool allowWater)
{
  if (old == AIR || blockIsLeaves(old))
    return true;
  if (allowWater && (old == WATER || old == SEAGRASS || old == KELP || old == KELP_TOP))
    return true;
  return old == SHORT_GRASS || old == FERN || old == WILDFLOWER ||
         old == DRY_SHRUB || old == LILY_PAD;
}

inline const worldgen::SupportGrid5x5 &resolveSupport(const worldgen::SupportGrid5x5 *support)
{
  static constexpr worldgen::SupportGrid5x5 kDefaultDry = worldgen::SupportGrid5x5::flatDry(-1);
  return support ? *support : kDefaultDry;
}

inline int seatedStartY(const worldgen::SupportCell &cell, int minAllowedY)
{
  if (!cell.valid())
    return 0;
  // Lowest voxel resting on top of supportY is at anchorY + deltaY + 1.
  // Never descend below minAllowedY; if support is above anchorY (deltaY >= 0),
  // start at deltaY + 1 so solid terrain is never overwritten.
  return std::max(minAllowedY, static_cast<int>(cell.deltaY) + 1);
}

} // namespace

void TerrainGenerator::placeFeatureFamily(const ChunkGenerationTarget &data, int localX, int localZ,
                                          int baseY, worldgen::FeatureFamily family,
                                          worldgen::TreeAgeClass age, int worldX, int worldZ,
                                          uint32_t hash, const worldgen::SupportGrid5x5 *support)
{
  using F = worldgen::FeatureFamily;
  switch (family)
  {
  case F::Oak:            placeOakTree(data, localX, localZ, baseY, worldX, worldZ, age, support); break;
  case F::MatureOak:      placeMatureOakTree(data, localX, localZ, baseY, worldX, worldZ, hash, support); break;
  case F::Birch:          placeBirchTree(data, localX, localZ, baseY, worldX, worldZ, age, support); break;
  case F::MatureBirch:    placeMatureBirchTree(data, localX, localZ, baseY, worldX, worldZ, hash, support); break;
  case F::Spruce:         placeSpruceTree(data, localX, localZ, baseY, worldX, worldZ, age, support); break;
  case F::MatureSpruce:   placeMatureSpruceTree(data, localX, localZ, baseY, worldX, worldZ, hash, support); break;
  case F::Redwood:        placeRedwoodTree(data, localX, localZ, baseY, worldX, worldZ, age, support); break;
  case F::MatureRedwood:  placeMatureRedwoodTree(data, localX, localZ, baseY, worldX, worldZ, hash, support); break;
  case F::DarkOak:        placeDarkOakTree(data, localX, localZ, baseY, worldX, worldZ, age, support); break;
  case F::MatureDarkOak:  placeMatureDarkOakTree(data, localX, localZ, baseY, worldX, worldZ, hash, support); break;
  case F::Cherry:         placeCherryTree(data, localX, localZ, baseY, worldX, worldZ, age, support); break;
  case F::MatureCherry:   placeMatureCherryTree(data, localX, localZ, baseY, worldX, worldZ, hash, support); break;
  case F::Acacia:         placeAcaciaTree(data, localX, localZ, baseY, worldX, worldZ, age, support); break;
  case F::MatureAcacia:   placeMatureAcaciaTree(data, localX, localZ, baseY, worldX, worldZ, hash, support); break;
  case F::Jungle:         placeJungleTree(data, localX, localZ, baseY, worldX, worldZ, age, support); break;
  case F::MatureJungle:   placeMatureJungleTree(data, localX, localZ, baseY, worldX, worldZ, hash, support); break;
  case F::Mangrove:       placeMangroveTree(data, localX, localZ, baseY, worldX, worldZ, age, support); break;
  case F::MatureMangrove: placeMatureMangroveTree(data, localX, localZ, baseY, worldX, worldZ, hash, support); break;
  case F::Palm:           placePalmTree(data, localX, localZ, baseY, worldX, worldZ, support); break;
  case F::Bamboo:         placeBamboo(data, localX, localZ, baseY, worldX, worldZ, support); break;
  case F::GiantMushroom:  placeGiantMushroom(data, localX, localZ, baseY, worldX, worldZ, support); break;
  case F::IceSpike:       placeIceSpike(data, localX, localZ, baseY, worldX, worldZ); break;
  default:                break;
  }
}

void TerrainGenerator::placeMatureTree(const ChunkGenerationTarget &data, int x, int z,
                                       int base, BiomeType biome, uint32_t hash)
{
  const auto stand = sampleForestStand(x, z);
  const auto family = worldgen::selectTreeSpecies(biome, stand, 0.f, hash, true);
  placeFeatureFamily(data, x, z, base, family, worldgen::TreeAgeClass::OldGrowth, x, z, hash, nullptr);
}

void TerrainGenerator::placeTree(const ChunkGenerationTarget &chunkData, int localX, int localZ,
                                 int baseY, BiomeType biome, int worldX, int worldZ)
{
  const uint32_t h = treeHash(worldX, worldZ, m_seed + 200);
  const auto stand = sampleForestStand(worldX, worldZ);
  const auto family = worldgen::selectTreeSpecies(biome, stand, 0.f, h, false);
  const auto age = worldgen::selectTreeAgeClass(stand, false, h >> 8);
  placeFeatureFamily(chunkData, localX, localZ, baseY, family, age, worldX, worldZ, h, nullptr);
}

// ============================================================================
// OAK (Young / Standard / Tall + MatureOak)
// ============================================================================
void TerrainGenerator::placeOakTree(const ChunkGenerationTarget &chunkData, int localX, int localZ,
                                    int baseY, int worldX, int worldZ,
                                    worldgen::TreeAgeClass age, const worldgen::SupportGrid5x5 *support)
{
  const auto &sg = resolveSupport(support);
  const auto &spec = worldgen::featureSpec(worldgen::FeatureFamily::Oak);
  const uint32_t h = treeHash(worldX, worldZ, m_seed + 100);
  int trunkHeight = 5 + static_cast<int>(h % 3u); // 5-7
  if (age == worldgen::TreeAgeClass::Young)
    trunkHeight = 4 + static_cast<int>(h & 1u); // 4-5
  else if (age == worldgen::TreeAgeClass::Tall)
    trunkHeight = 7 + static_cast<int>(h & 1u); // 7-8

  const int startY = seatedStartY(sg.at(0, 0), spec.minY);
  for (int y = startY; y < trunkHeight; ++y)
  {
    if (isReplaceableByWood(featureVoxel(chunkData, localX, baseY + y, localZ), false))
      setVoxelSafe(chunkData, localX, baseY + y, localZ, TextureType::OAK_LOG);
  }

  const int topY = baseY + trunkHeight;
  const bool wideCanopy = (age == worldgen::TreeAgeClass::Tall) ||
                          (age == worldgen::TreeAgeClass::Standard && ((h >> 2) & 3u) == 0u);
  const int crownRadius = wideCanopy ? 3 : 2;
  const int leafBottom = topY - (age == worldgen::TreeAgeClass::Young ? 2 : 3);
  const int leafTop = topY + (age == worldgen::TreeAgeClass::Tall ? 2 : 1);

  for (int ly = leafBottom; ly <= leafTop; ++ly)
  {
    int radius = crownRadius;
    if (ly >= topY + 1)
      radius = (ly == leafTop && age == worldgen::TreeAgeClass::Tall) ? 1 : std::min(2, crownRadius - 1);
    else if (ly == leafBottom && crownRadius >= 3)
      radius = 2;

    for (int dx = -radius; dx <= radius; ++dx)
    {
      for (int dz = -radius; dz <= radius; ++dz)
      {
        if (dx == 0 && dz == 0 && ly < topY)
          continue;
        if (radius >= 2 && dx * dx + dz * dz > radius * radius + 1)
          continue;
        if (radius >= 2 && std::abs(dx) == radius && std::abs(dz) >= radius - 1)
        {
          if (((treeHash(worldX + dx, worldZ + dz, m_seed + 101 + ly) >> 4) & 3u) != 0u)
            continue;
        }
        setVoxelSafe(chunkData, localX + dx, ly, localZ + dz, TextureType::OAK_LEAVES);
      }
    }
  }
}

void TerrainGenerator::placeMatureOakTree(const ChunkGenerationTarget &data, int x, int z,
                                          int base, int worldX, int worldZ,
                                          uint32_t hash, const worldgen::SupportGrid5x5 *support)
{
  const auto &sg = resolveSupport(support);
  const auto &spec = worldgen::featureSpec(worldgen::FeatureFamily::MatureOak);
  const uint32_t h = treeHash(worldX, worldZ, m_seed + 640) ^ hash;
  const int height = 10 + static_cast<int>(h % 5u); // 10-14

  auto putWood = [&](int px, int py, int pz) {
    if (isReplaceableByWood(featureVoxel(data, px, py, pz), false))
      setVoxelSafe(data, px, py, pz, OAK_LOG);
  };

  // 2x2 sturdy trunk, seated flush to actual support on 1-block slopes.
  for (int dz = 0; dz <= 1; ++dz)
    for (int dx = 0; dx <= 1; ++dx)
    {
      const int startY = seatedStartY(sg.at(dx, dz), spec.minY);
      for (int y = startY; y < height; ++y)
        putWood(x + dx, base + y, z + dz);
    }

  // Optional flared root buttresses: only place where support is valid & seatable.
  constexpr int kButtress[4][2] = {{-1, 0}, {2, 0}, {0, -1}, {1, 2}};
  for (int i = 0; i < 4; ++i)
  {
    const int bx = kButtress[i][0];
    const int bz = kButtress[i][1];
    const auto &cell = sg.at(bx, bz);
    if (!cell.valid() || cell.submerged() || !cell.canSeatWithin(spec.minY, 0))
      continue;
    const int startY = seatedStartY(cell, spec.minY);
    const int topButtress = 1 + static_cast<int>((h >> (i * 2)) & 1u);
    for (int y = startY; y <= topButtress; ++y)
      putWood(x + bx, base + y, z + bz);
  }

  auto placeLobe = [&](int cx, int cy, int cz, int radius, int vert) {
    for (int dy = -vert; dy <= vert; ++dy)
      for (int dz = -radius; dz <= radius; ++dz)
        for (int dx = -radius; dx <= radius; ++dx)
        {
          const float nx = static_cast<float>(dx) / static_cast<float>(radius);
          const float nz = static_cast<float>(dz) / static_cast<float>(radius);
          const float ny = static_cast<float>(dy) / static_cast<float>(vert);
          if (nx * nx + nz * nz + ny * ny > 1.15f)
            continue;
          const uint32_t edge = treeHash(worldX + cx + dx, worldZ + cz + dz, m_seed + 641 + dy);
          if (nx * nx + nz * nz > 0.78f && (edge & 7u) == 0u)
            continue;
          setVoxelSafe(data, x + cx + dx, base + cy + dy, z + cz + dz, OAK_LEAVES);
        }
  };

  placeLobe(0, height + 1, 0, 4, 3);

  // 4 spreading primary boughs with strict 6-connected face adjacency (including diagonals).
  constexpr int kDirs[8][2] = {
      {1, 0}, {0, 1}, {-1, 0}, {0, -1},
      {1, 1}, {-1, 1}, {-1, -1}, {1, -1},
  };
  const int startIdx = static_cast<int>((h >> 8) & 7u);
  for (int n = 0; n < 4; ++n)
  {
    const auto &dir = kDirs[(startIdx + n * 2) & 7];
    const bool diag = (dir[0] != 0 && dir[1] != 0);
    const int reach = diag ? 3 : (3 + static_cast<int>((h >> (12 + n)) & 1u));
    const int branchY = height - 4 + (n % 3);
    int cx = (dir[0] > 0) ? 1 : 0;
    int cz = (dir[1] > 0) ? 1 : 0;
    int cy = branchY;
    for (int k = 1; k <= reach; ++k)
    {
      const int targetY = branchY + (k + 1) / 2;
      while (cy < targetY)
      {
        ++cy;
        putWood(x + cx, base + cy, z + cz);
      }
      if (dir[0] != 0)
      {
        cx += dir[0];
        putWood(x + cx, base + cy, z + cz);
      }
      if (dir[1] != 0)
      {
        cz += dir[1];
        putWood(x + cx, base + cy, z + cz);
      }
    }
    const int lobeX = std::clamp(cx, -4, 4);
    const int lobeZ = std::clamp(cz, -4, 4);
    placeLobe(lobeX, cy + 1, lobeZ, 3, 2);
  }
}

// ============================================================================
// BIRCH (Slender pale trunk + airy high oval crown; MatureBirch stays 1x1!)
// ============================================================================
void TerrainGenerator::placeBirchTree(const ChunkGenerationTarget &chunkData, int localX, int localZ,
                                      int baseY, int worldX, int worldZ,
                                      worldgen::TreeAgeClass age, const worldgen::SupportGrid5x5 *support)
{
  const auto &sg = resolveSupport(support);
  const auto &spec = worldgen::featureSpec(worldgen::FeatureFamily::Birch);
  const uint32_t h = treeHash(worldX, worldZ, m_seed + 150);
  int trunkHeight = 6 + static_cast<int>(h % 3u); // 6-8
  if (age == worldgen::TreeAgeClass::Young)
    trunkHeight = 5 + static_cast<int>(h & 1u); // 5-6
  else if (age == worldgen::TreeAgeClass::Tall)
    trunkHeight = 8 + static_cast<int>(h % 3u); // 8-10

  const int startY = seatedStartY(sg.at(0, 0), spec.minY);
  for (int y = startY; y < trunkHeight; ++y)
    if (isReplaceableByWood(featureVoxel(chunkData, localX, baseY + y, localZ), false))
      setVoxelSafe(chunkData, localX, baseY + y, localZ, TextureType::BIRCH_LOG);

  const int topY = baseY + trunkHeight;
  const int leafBottom = topY - (age == worldgen::TreeAgeClass::Young ? 2 : 3);
  const int leafTop = topY + 2;

  for (int ly = leafBottom; ly <= leafTop; ++ly)
  {
    int radius = (ly >= topY + 1) ? 1 : 2;
    if (age == worldgen::TreeAgeClass::Young && ly == leafTop)
      radius = 0;
    for (int dx = -radius; dx <= radius; ++dx)
    {
      for (int dz = -radius; dz <= radius; ++dz)
      {
        if (dx == 0 && dz == 0 && ly < topY)
          continue;
        if (radius == 2 && std::abs(dx) == 2 && std::abs(dz) == 2)
          continue;
        if (ly == leafTop && std::abs(dx) + std::abs(dz) > 1)
          continue;
        setVoxelSafe(chunkData, localX + dx, ly, localZ + dz, TextureType::BIRCH_LEAVES);
      }
    }
  }
}

void TerrainGenerator::placeMatureBirchTree(const ChunkGenerationTarget &data, int x, int z,
                                            int base, int worldX, int worldZ,
                                            uint32_t hash, const worldgen::SupportGrid5x5 *support)
{
  const auto &sg = resolveSupport(support);
  const auto &spec = worldgen::featureSpec(worldgen::FeatureFamily::MatureBirch);
  const uint32_t h = treeHash(worldX, worldZ, m_seed + 650) ^ hash;
  const int height = 11 + static_cast<int>(h % 5u); // 11-15

  auto putWood = [&](int px, int py, int pz) {
    if (isReplaceableByWood(featureVoxel(data, px, py, pz), false))
      setVoxelSafe(data, px, py, pz, BIRCH_LOG);
  };

  const int startY = seatedStartY(sg.at(0, 0), spec.minY);
  for (int y = startY; y < height; ++y)
    putWood(x, base + y, z);

  auto airyTier = [&](int cx, int cy, int cz, int radius) {
    for (int dy = -1; dy <= 1; ++dy)
    {
      const int r = (dy == 0) ? radius : std::max(1, radius - 1);
      for (int dz = -r; dz <= r; ++dz)
        for (int dx = -r; dx <= r; ++dx)
        {
          if (dx * dx + dz * dz > r * r + 1)
            continue;
          if (r >= 2 && std::abs(dx) == r && std::abs(dz) == r)
            continue;
          setVoxelSafe(data, x + cx + dx, base + cy + dy, z + cz + dz, BIRCH_LEAVES);
        }
    }
  };

  airyTier(0, height - 4, 0, 2);
  airyTier(0, height - 1, 0, 3);
  airyTier(0, height + 1, 0, 2);
  setVoxelSafe(data, x, base + height + 3, z, BIRCH_LEAVES);

  // Two delicate 6-connected ascending side forks
  constexpr int kDirs[4][2] = {{1, 0}, {-1, 0}, {0, 1}, {0, -1}};
  const int d0 = static_cast<int>((h >> 6) & 3u);
  for (int n = 0; n < 2; ++n)
  {
    const auto &dir = kDirs[(d0 + n * 2 + static_cast<int>((h >> 10) & 1u)) & 3];
    const int forkY = height - 5 + n * 2;
    putWood(x + dir[0], base + forkY, z + dir[1]);
    putWood(x + dir[0], base + forkY + 1, z + dir[1]);
    putWood(x + dir[0] * 2, base + forkY + 1, z + dir[1] * 2);
    airyTier(dir[0] * 2, forkY + 2, dir[1] * 2, 2);
  }
}

// ============================================================================
// SPRUCE (Stepped boreal spire + MatureSpruce tall cathedral spire)
// ============================================================================
void TerrainGenerator::placeSpruceTree(const ChunkGenerationTarget &chunkData, int localX, int localZ,
                                       int baseY, int worldX, int worldZ,
                                       worldgen::TreeAgeClass age, const worldgen::SupportGrid5x5 *support)
{
  const auto &sg = resolveSupport(support);
  const auto &spec = worldgen::featureSpec(worldgen::FeatureFamily::Spruce);
  const uint32_t h = treeHash(worldX, worldZ, m_seed + 300);
  int trunkHeight = 8 + static_cast<int>(h % 4u); // 8-11
  if (age == worldgen::TreeAgeClass::Young)
    trunkHeight = 6 + static_cast<int>(h % 3u); // 6-8
  else if (age == worldgen::TreeAgeClass::Tall)
    trunkHeight = 11 + static_cast<int>(h % 4u); // 11-14

  const bool narrowAlpine = ((h >> 3) % 3u) == 0u;
  const bool bareBottom = (age != worldgen::TreeAgeClass::Young) && (((h >> 6) & 3u) != 0u);
  const int maxLayer = bareBottom ? trunkHeight - 3 : trunkHeight - 1;

  const int startY = seatedStartY(sg.at(0, 0), spec.minY);
  for (int y = startY; y < trunkHeight; ++y)
    if (isReplaceableByWood(featureVoxel(chunkData, localX, baseY + y, localZ), false))
      setVoxelSafe(chunkData, localX, baseY + y, localZ, TextureType::SPRUCE_LOG);

  setVoxelSafe(chunkData, localX, baseY + trunkHeight, localZ, TextureType::SPRUCE_LEAVES);
  if (age == worldgen::TreeAgeClass::Tall)
    setVoxelSafe(chunkData, localX, baseY + trunkHeight + 1, localZ, TextureType::SPRUCE_LEAVES);

  const int maxAllowedR = (age == worldgen::TreeAgeClass::Young) ? 2 : (narrowAlpine ? 3 : 4);
  for (int layer = 0; layer <= maxLayer; ++layer)
  {
    if (layer % 2 != 0)
      continue;
    const int ly = baseY + trunkHeight - 1 - layer;
    int radius = std::min(maxAllowedR, 1 + layer / (narrowAlpine ? 3 : 2));
    if (layer == 0)
      radius = 1;

    for (int dx = -radius; dx <= radius; ++dx)
    {
      for (int dz = -radius; dz <= radius; ++dz)
      {
        if (dx == 0 && dz == 0)
          continue;
        if (radius >= 2 && std::abs(dx) + std::abs(dz) > radius + 1)
          continue;
        setVoxelSafe(chunkData, localX + dx, ly, localZ + dz, TextureType::SPRUCE_LEAVES);
      }
    }
  }
}

void TerrainGenerator::placeMatureSpruceTree(const ChunkGenerationTarget &data, int x, int z,
                                             int base, int worldX, int worldZ,
                                             uint32_t hash, const worldgen::SupportGrid5x5 *support)
{
  const auto &sg = resolveSupport(support);
  const auto &spec = worldgen::featureSpec(worldgen::FeatureFamily::MatureSpruce);
  const uint32_t h = treeHash(worldX, worldZ, m_seed + 660) ^ hash;
  const int height = 18 + static_cast<int>(h % 8u); // 18-25
  const int taperY = (height * 3) / 4;

  for (int dz = 0; dz <= 1; ++dz)
    for (int dx = 0; dx <= 1; ++dx)
    {
      const int startY = seatedStartY(sg.at(dx, dz), spec.minY);
      const int colTop = (dx == 0 && dz == 0) ? height : taperY;
      for (int y = startY; y < colTop; ++y)
        if (isReplaceableByWood(featureVoxel(data, x + dx, base + y, z + dz), false))
          setVoxelSafe(data, x + dx, base + y, z + dz, SPRUCE_LOG);
    }

  for (int ty = 0; ty <= 2; ++ty)
    setVoxelSafe(data, x, base + height + ty, z, SPRUCE_LEAVES);

  const int skirtBottom = 4 + static_cast<int>((h >> 4) % 3u);
  for (int y = height - 1; y >= skirtBottom; --y)
  {
    const int depth = height - 1 - y;
    const bool upperSpire = (depth <= 4);
    const bool majorWhorl = (depth % 2 == 0);
    if (!upperSpire && !majorWhorl)
      continue;
    int radius = std::min(5, 1 + depth / 3);
    if (upperSpire && depth <= 1)
      radius = 1;

    for (int dz = -radius; dz <= radius + 1; ++dz)
      for (int dx = -radius; dx <= radius + 1; ++dx)
      {
        const bool onTrunk = (y < taperY) ? ((dx == 0 || dx == 1) && (dz == 0 || dz == 1))
                                          : (dx == 0 && dz == 0);
        if (onTrunk)
          continue;
        const float fx = static_cast<float>(dx) - 0.5f;
        const float fz = static_cast<float>(dz) - 0.5f;
        const float dist = std::abs(fx) + std::abs(fz);
        if (dist > static_cast<float>(radius) + 1.6f)
          continue;
        if (depth > 4 && dist > static_cast<float>(radius) + 0.6f &&
            ((treeHash(worldX + dx, worldZ + dz, m_seed + 661 + y) >> 3) & 3u) == 0u)
          continue;
        setVoxelSafe(data, x + dx, base + y, z + dz, SPRUCE_LEAVES);
      }
  }
}

// ============================================================================
// REDWOOD (Towering clear-bole giant + MatureRedwood cathedral specimen)
// ============================================================================
void TerrainGenerator::placeRedwoodTree(const ChunkGenerationTarget &chunkData, int localX, int localZ,
                                        int baseY, int worldX, int worldZ,
                                        worldgen::TreeAgeClass age, const worldgen::SupportGrid5x5 *support)
{
  const auto &sg = resolveSupport(support);
  const auto &spec = worldgen::featureSpec(worldgen::FeatureFamily::Redwood);
  const uint32_t h = treeHash(worldX, worldZ, m_seed + 540);
  int trunkHeight = 18 + static_cast<int>(h % 5u); // 18-22
  if (age == worldgen::TreeAgeClass::Young)
    trunkHeight = 15 + static_cast<int>(h % 3u); // 15-17
  else if (age == worldgen::TreeAgeClass::Tall)
    trunkHeight = 22 + static_cast<int>(h % 3u); // 22-24

  for (int dz = 0; dz <= 1; ++dz)
    for (int dx = 0; dx <= 1; ++dx)
    {
      const int startY = seatedStartY(sg.at(dx, dz), spec.minY);
      for (int y = startY; y < trunkHeight; ++y)
        if (isReplaceableByWood(featureVoxel(chunkData, localX + dx, baseY + y, localZ + dz), false))
          setVoxelSafe(chunkData, localX + dx, baseY + y, localZ + dz, TextureType::SPRUCE_LOG);
    }

  const int topY = baseY + trunkHeight;
  const int crownDepth = std::max(8, (trunkHeight * 45) / 100);
  for (int depth = 0; depth <= crownDepth; depth += 2)
  {
    const int ly = topY - depth;
    const int radius = std::min(4, 1 + depth / 3);
    for (int dx = -radius; dx <= radius + 1; ++dx)
    {
      for (int dz = -radius; dz <= radius + 1; ++dz)
      {
        const float fx = static_cast<float>(dx) - 0.5f;
        const float fz = static_cast<float>(dz) - 0.5f;
        if (std::abs(fx) + std::abs(fz) > static_cast<float>(radius) + 1.5f)
          continue;
        const bool trunkCell = (dx == 0 || dx == 1) && (dz == 0 || dz == 1);
        if (trunkCell && ly < topY)
          continue;
        setVoxelSafe(chunkData, localX + dx, ly, localZ + dz, TextureType::SPRUCE_LEAVES);
      }
    }
  }
  setVoxelSafe(chunkData, localX, topY + 1, localZ, TextureType::SPRUCE_LEAVES);
  setVoxelSafe(chunkData, localX + 1, topY + 1, localZ + 1, TextureType::SPRUCE_LEAVES);
  setVoxelSafe(chunkData, localX, topY + 2, localZ, TextureType::SPRUCE_LEAVES);
}

void TerrainGenerator::placeMatureRedwoodTree(const ChunkGenerationTarget &data, int x, int z,
                                              int base, int worldX, int worldZ,
                                              uint32_t hash, const worldgen::SupportGrid5x5 *support)
{
  const auto &sg = resolveSupport(support);
  const auto &spec = worldgen::featureSpec(worldgen::FeatureFamily::MatureRedwood);
  const uint32_t h = treeHash(worldX, worldZ, m_seed + 670) ^ hash;
  const int height = 26 + static_cast<int>(h % 10u); // 26-35
  const int taperY = height - 4;

  for (int dz = 0; dz <= 1; ++dz)
    for (int dx = 0; dx <= 1; ++dx)
    {
      const int startY = seatedStartY(sg.at(dx, dz), spec.minY);
      const int colTop = (dx == 0 && dz == 0) ? height : taperY;
      for (int y = startY; y < colTop; ++y)
        if (isReplaceableByWood(featureVoxel(data, x + dx, base + y, z + dz), false))
          setVoxelSafe(data, x + dx, base + y, z + dz, SPRUCE_LOG);
    }

  // Optional tall flared cathedral buttresses: skip any column without valid support.
  constexpr int kButtress[8][2] = {
      {-1, 0}, {-1, 1}, {2, 0}, {2, 1},
      {0, -1}, {1, -1}, {0, 2}, {1, 2},
  };
  for (int i = 0; i < 8; ++i)
  {
    const int bx = kButtress[i][0];
    const int bz = kButtress[i][1];
    const auto &cell = sg.at(bx, bz);
    if (!cell.valid() || cell.submerged() || !cell.canSeatWithin(spec.minY, 0))
      continue;
    const int bHeight = 2 + static_cast<int>((h >> (i * 2)) % 3u);
    const int startY = seatedStartY(cell, spec.minY);
    for (int y = startY; y < bHeight; ++y)
      if (isReplaceableByWood(featureVoxel(data, x + bx, base + y, z + bz), false))
        setVoxelSafe(data, x + bx, base + y, z + bz, SPRUCE_LOG);
  }

  const int crownDepth = (height * 42) / 100;
  for (int depth = 0; depth <= crownDepth; ++depth)
  {
    if (depth % 2 != 0 && depth > 2)
      continue;
    const int ly = base + height - depth;
    const int radius = std::min(5, 1 + depth / 3);
    for (int dz = -radius; dz <= radius + 1; ++dz)
      for (int dx = -radius; dx <= radius + 1; ++dx)
      {
        const bool onTrunk = (ly < base + taperY) ? ((dx == 0 || dx == 1) && (dz == 0 || dz == 1))
                                                  : (dx == 0 && dz == 0);
        if (onTrunk && ly < base + height)
          continue;
        const float fx = static_cast<float>(dx) - 0.5f;
        const float fz = static_cast<float>(dz) - 0.5f;
        const float dist = std::sqrt(fx * fx + fz * fz);
        if (dist > static_cast<float>(radius) + 0.6f)
          continue;
        if (dist > static_cast<float>(radius) - 0.4f &&
            ((treeHash(worldX + dx, worldZ + dz, m_seed + 671 + ly) >> 2) & 3u) == 0u)
          continue;
        setVoxelSafe(data, x + dx, ly, z + dz, SPRUCE_LEAVES);
      }
  }
  setVoxelSafe(data, x, base + height + 1, z, SPRUCE_LEAVES);
  setVoxelSafe(data, x + 1, base + height + 1, z + 1, SPRUCE_LEAVES);
  setVoxelSafe(data, x, base + height + 2, z, SPRUCE_LEAVES);
  setVoxelSafe(data, x, base + height + 3, z, SPRUCE_LEAVES);
}

// ============================================================================
// DARK OAK (Low brooding wide umbrella + MatureDarkOak gnarled canopy)
// ============================================================================
void TerrainGenerator::placeDarkOakTree(const ChunkGenerationTarget &chunkData, int localX, int localZ,
                                        int baseY, int worldX, int worldZ,
                                        worldgen::TreeAgeClass age, const worldgen::SupportGrid5x5 *support)
{
  const auto &sg = resolveSupport(support);
  const auto &spec = worldgen::featureSpec(worldgen::FeatureFamily::DarkOak);
  const uint32_t h = treeHash(worldX, worldZ, m_seed + 480);
  const bool thick = (age != worldgen::TreeAgeClass::Young) && ((h & 3u) != 0u);
  int trunkHeight = 5 + static_cast<int>((h >> 2) % 4u); // 5-8
  if (age == worldgen::TreeAgeClass::Young)
    trunkHeight = 4 + static_cast<int>((h >> 2) & 1u); // 4-5
  else if (age == worldgen::TreeAgeClass::Tall)
    trunkHeight = 7 + static_cast<int>((h >> 2) & 1u); // 7-8

  const int canopyRadius = thick ? 4 : 3;

  for (int dz = 0; dz <= (thick ? 1 : 0); ++dz)
    for (int dx = 0; dx <= (thick ? 1 : 0); ++dx)
    {
      const int startY = seatedStartY(sg.at(dx, dz), spec.minY);
      for (int y = startY; y < trunkHeight; ++y)
        if (isReplaceableByWood(featureVoxel(chunkData, localX + dx, baseY + y, localZ + dz), false))
          setVoxelSafe(chunkData, localX + dx, baseY + y, localZ + dz, TextureType::DARK_OAK_LOG);
    }

  const int topY = baseY + trunkHeight;
  const float centerX = thick ? static_cast<float>(localX) + 0.5f : static_cast<float>(localX);
  const float centerZ = thick ? static_cast<float>(localZ) + 0.5f : static_cast<float>(localZ);

  for (int ly = topY - 1; ly <= topY + 2; ++ly)
  {
    const int radius = (ly >= topY + 1) ? canopyRadius - 1 : canopyRadius;
    const int minD = -radius;
    const int maxD = thick ? radius + 1 : radius;
    for (int dx = minD; dx <= maxD; ++dx)
    {
      for (int dz = minD; dz <= maxD; ++dz)
      {
        const float fx = static_cast<float>(localX + dx) - centerX;
        const float fz = static_cast<float>(localZ + dz) - centerZ;
        if (fx * fx + fz * fz > static_cast<float>(radius * radius) + 0.6f)
          continue;
        if (ly < topY)
        {
          const bool onTrunk = (dx == 0 && dz == 0) ||
                               (thick && (dx == 0 || dx == 1) && (dz == 0 || dz == 1));
          if (onTrunk)
            continue;
        }
        setVoxelSafe(chunkData, localX + dx, ly, localZ + dz, TextureType::DARK_OAK_LEAVES);
      }
    }
  }
}

void TerrainGenerator::placeMatureDarkOakTree(const ChunkGenerationTarget &data, int x, int z,
                                              int base, int worldX, int worldZ,
                                              uint32_t hash, const worldgen::SupportGrid5x5 *support)
{
  const auto &sg = resolveSupport(support);
  const auto &spec = worldgen::featureSpec(worldgen::FeatureFamily::MatureDarkOak);
  const uint32_t h = treeHash(worldX, worldZ, m_seed + 680) ^ hash;
  const int height = 9 + static_cast<int>(h % 5u); // 9-13

  auto putWood = [&](int px, int py, int pz) {
    if (isReplaceableByWood(featureVoxel(data, px, py, pz), false))
      setVoxelSafe(data, px, py, pz, DARK_OAK_LOG);
  };

  for (int dz = 0; dz <= 1; ++dz)
    for (int dx = 0; dx <= 1; ++dx)
    {
      const int startY = seatedStartY(sg.at(dx, dz), spec.minY);
      for (int y = startY; y < height; ++y)
        putWood(x + dx, base + y, z + dz);
    }

  // Optional gnarled root knees: skip if support is missing or unseatable.
  constexpr int kKnees[4][2] = {{-1, 0}, {2, 1}, {0, -1}, {1, 2}};
  for (int i = 0; i < 4; ++i)
  {
    const auto &cell = sg.at(kKnees[i][0], kKnees[i][1]);
    if (!cell.valid() || cell.submerged() || !cell.canSeatWithin(spec.minY, 0))
      continue;
    const int startY = seatedStartY(cell, spec.minY);
    for (int y = startY; y <= 1; ++y)
      putWood(x + kKnees[i][0], base + y, z + kKnees[i][1]);
  }

  auto broodingPad = [&](int cx, int cy, int cz, int radius) {
    for (int dy = -1; dy <= 1; ++dy)
    {
      const int r = (dy == 1) ? radius - 1 : radius;
      for (int dz = -r; dz <= r; ++dz)
        for (int dx = -r; dx <= r; ++dx)
        {
          if (dx * dx + dz * dz > r * r + 1)
            continue;
          setVoxelSafe(data, x + cx + dx, base + cy + dy, z + cz + dz, DARK_OAK_LEAVES);
          if (dy == -1 && dx * dx + dz * dz >= (r - 1) * (r - 1) &&
              ((treeHash(worldX + cx + dx, worldZ + cz + dz, m_seed + 681) >> 2) & 3u) == 0u)
            setVoxelSafe(data, x + cx + dx, base + cy - 2, z + cz + dz, DARK_OAK_LEAVES);
        }
    }
  };

  broodingPad(0, height + 2, 0, 4);
  constexpr int kDirs[4][2] = {{1, 0}, {-1, 0}, {0, 1}, {0, -1}};
  for (int n = 0; n < 4; ++n)
  {
    const auto &dir = kDirs[(n + static_cast<int>(h >> 8)) & 3];
    int cx = (dir[0] > 0) ? 1 : 0;
    int cz = (dir[1] > 0) ? 1 : 0;
    int cy = height - 3 + (n & 1);
    for (int k = 1; k <= 3; ++k)
    {
      const int targetY = height - 3 + (n & 1) + k / 2;
      while (cy < targetY)
      {
        ++cy;
        putWood(x + cx, base + cy, z + cz);
      }
      cx += dir[0];
      cz += dir[1];
      putWood(x + cx, base + cy, z + cz);
    }
    broodingPad(cx, cy + 1, cz, 3);
  }
}

// ============================================================================
// CHERRY (Leaning sculptural trunk + layered flat blossom clouds with petals)
// ============================================================================
void TerrainGenerator::placeCherryTree(const ChunkGenerationTarget &chunkData, int localX, int localZ,
                                       int baseY, int worldX, int worldZ,
                                       worldgen::TreeAgeClass age, const worldgen::SupportGrid5x5 *support)
{
  const auto &sg = resolveSupport(support);
  const auto &spec = worldgen::featureSpec(worldgen::FeatureFamily::Cherry);
  const uint32_t h = treeHash(worldX, worldZ, m_seed + 520);
  int trunkHeight = 5 + static_cast<int>(h % 4u); // 5-8
  if (age == worldgen::TreeAgeClass::Young)
    trunkHeight = 4 + static_cast<int>(h & 1u); // 4-5
  else if (age == worldgen::TreeAgeClass::Tall)
    trunkHeight = 7 + static_cast<int>(h & 1u); // 7-8

  constexpr int kDirs[4][2] = {{1, 0}, {-1, 0}, {0, 1}, {0, -1}};
  const auto &lean = kDirs[(h >> 8) & 3u];

  auto putWood = [&](int px, int py, int pz) {
    if (isReplaceableByWood(featureVoxel(chunkData, px, py, pz), false))
      setVoxelSafe(chunkData, px, py, pz, TextureType::CHERRY_LOG);
  };

  const int startY = seatedStartY(sg.at(0, 0), spec.minY);
  int tipX = localX;
  int tipZ = localZ;
  for (int y = startY; y < trunkHeight; ++y)
  {
    if (y == trunkHeight / 2)
    {
      putWood(localX, baseY + y, localZ); // 6-connected shoulder
      tipX = localX + lean[0];
      tipZ = localZ + lean[1];
    }
    putWood(tipX, baseY + y, tipZ);
  }

  const int topY = baseY + trunkHeight;
  for (int layer = -1; layer <= 2; ++layer)
  {
    const int radius = (layer <= 0) ? 4 : (3 - layer);
    for (int dx = -radius; dx <= radius; ++dx)
    {
      for (int dz = -radius; dz <= radius; ++dz)
      {
        if (dx * dx + dz * dz > radius * radius + 1)
          continue;
        const int ox = (tipX - localX) + dx;
        const int oz = (tipZ - localZ) + dz;
        if (std::abs(ox) > 5 || std::abs(oz) > 5)
          continue;
        if (((treeHash(worldX + ox, worldZ + oz, m_seed + 521 + layer) >> 3) & 15u) == 0u)
          continue;
        if (dx == 0 && dz == 0 && layer < 0)
          continue;
        setVoxelSafe(chunkData, tipX + dx, topY + layer, tipZ + dz, TextureType::CHERRY_LEAVES);
        if (layer == -1 && dx * dx + dz * dz >= (radius - 1) * (radius - 1) &&
            ((treeHash(worldX + ox, worldZ + oz, m_seed + 525) >> 4) & 3u) == 0u)
          setVoxelSafe(chunkData, tipX + dx, topY - 2, tipZ + dz, TextureType::CHERRY_LEAVES);
      }
    }
  }
}

void TerrainGenerator::placeMatureCherryTree(const ChunkGenerationTarget &data, int x, int z,
                                             int base, int worldX, int worldZ,
                                             uint32_t hash, const worldgen::SupportGrid5x5 *support)
{
  const auto &sg = resolveSupport(support);
  const auto &spec = worldgen::featureSpec(worldgen::FeatureFamily::MatureCherry);
  const uint32_t h = treeHash(worldX, worldZ, m_seed + 690) ^ hash;
  const int height = 8 + static_cast<int>(h % 5u); // 8-12

  auto putWood = [&](int px, int py, int pz) {
    if (isReplaceableByWood(featureVoxel(data, px, py, pz), false))
      setVoxelSafe(data, px, py, pz, CHERRY_LOG);
  };

  const int startY = seatedStartY(sg.at(0, 0), spec.minY);
  for (int y = startY; y < height; ++y)
    putWood(x, base + y, z);

  auto blossomCloud = [&](int cx, int cy, int cz, int radius) {
    for (int dy = -1; dy <= 1; ++dy)
    {
      const int r = (dy == 1) ? std::max(1, radius - 1) : radius;
      for (int dz = -r; dz <= r; ++dz)
        for (int dx = -r; dx <= r; ++dx)
        {
          if (dx * dx + dz * dz > r * r + 1)
            continue;
          const int ox = cx + dx;
          const int oz = cz + dz;
          if (std::abs(ox) > 6 || std::abs(oz) > 6)
            continue;
          setVoxelSafe(data, x + ox, base + cy + dy, z + oz, CHERRY_LEAVES);
          if (dy == -1 && dx * dx + dz * dz >= (r - 1) * (r - 1) &&
              ((treeHash(worldX + ox, worldZ + oz, m_seed + 691) >> 2) & 3u) == 0u)
            setVoxelSafe(data, x + ox, base + cy - 2, z + oz, CHERRY_LEAVES);
        }
    }
  };

  blossomCloud(0, height + 1, 0, 3);

  constexpr int kDirs[4][2] = {{1, 0}, {-1, 0}, {0, 1}, {0, -1}};
  const int d0 = static_cast<int>((h >> 6) & 3u);
  for (int n = 0; n < 3; ++n)
  {
    const auto &dir = kDirs[(d0 + n) & 3];
    int cx = 0, cz = 0;
    int cy = height - 4 + n;
    for (int k = 1; k <= 3; ++k)
    {
      const int targetY = height - 4 + n + k / 2;
      while (cy < targetY)
      {
        ++cy;
        putWood(x + cx, base + cy, z + cz);
      }
      cx += dir[0];
      cz += dir[1];
      putWood(x + cx, base + cy, z + cz);
    }
    blossomCloud(cx, cy + 1, cz, 3);
  }
}

// ============================================================================
// ACACIA (6-connected leaning trunk + flat umbrella; MatureAcacia Y-forked)
// ============================================================================
void TerrainGenerator::placeAcaciaTree(const ChunkGenerationTarget &chunkData, int localX, int localZ,
                                       int baseY, int worldX, int worldZ,
                                       worldgen::TreeAgeClass age, const worldgen::SupportGrid5x5 *support)
{
  const auto &sg = resolveSupport(support);
  const auto &spec = worldgen::featureSpec(worldgen::FeatureFamily::Acacia);
  const uint32_t h = treeHash(worldX, worldZ, m_seed + 450);
  int trunkHeight = 5 + static_cast<int>(h % 3u); // 5-7
  if (age == worldgen::TreeAgeClass::Young)
    trunkHeight = 4 + static_cast<int>(h & 1u); // 4-5
  else if (age == worldgen::TreeAgeClass::Tall)
    trunkHeight = 7 + static_cast<int>(h & 1u); // 7-8

  const int leanX = static_cast<int>((h >> 2) & 1u) * (((h >> 3) & 1u) ? 1 : -1);
  const int leanZ = static_cast<int>((h >> 4) & 1u) * (((h >> 5) & 1u) ? 1 : -1);
  const int canopyRadius = (age == worldgen::TreeAgeClass::Young) ? 3 : (3 + static_cast<int>((h >> 6) & 1u));

  auto putWood = [&](int px, int py, int pz) {
    if (isReplaceableByWood(featureVoxel(chunkData, px, py, pz), false))
      setVoxelSafe(chunkData, px, py, pz, TextureType::ACACIA_LOG);
  };

  const int startY = seatedStartY(sg.at(0, 0), spec.minY);
  const int bendY = trunkHeight / 2;
  int tipX = localX;
  int tipZ = localZ;
  for (int y = startY; y < trunkHeight; ++y)
  {
    if (y == bendY && (leanX != 0 || leanZ != 0))
    {
      // Strict 6-connected bend: vertical -> X step -> Z step
      putWood(tipX, baseY + y, tipZ);
      if (leanX != 0)
      {
        tipX += leanX;
        putWood(tipX, baseY + y, tipZ);
      }
      if (leanZ != 0)
      {
        tipZ += leanZ;
        putWood(tipX, baseY + y, tipZ);
      }
      continue;
    }
    putWood(tipX, baseY + y, tipZ);
  }

  const int topY = baseY + trunkHeight;
  for (int ly = topY; ly <= topY + 1; ++ly)
  {
    const int radius = (ly == topY) ? canopyRadius : canopyRadius - 1;
    for (int dx = -radius; dx <= radius; ++dx)
    {
      for (int dz = -radius; dz <= radius; ++dz)
      {
        if (dx * dx + dz * dz > radius * radius + 1)
          continue;
        if (std::abs((tipX - localX) + dx) > 5 || std::abs((tipZ - localZ) + dz) > 5)
          continue;
        if (dx == 0 && dz == 0 && ly == topY)
          continue;
        setVoxelSafe(chunkData, tipX + dx, ly, tipZ + dz, TextureType::ACACIA_LEAVES);
      }
    }
  }
}

void TerrainGenerator::placeMatureAcaciaTree(const ChunkGenerationTarget &data, int x, int z,
                                             int base, int worldX, int worldZ,
                                             uint32_t hash, const worldgen::SupportGrid5x5 *support)
{
  const auto &sg = resolveSupport(support);
  const auto &spec = worldgen::featureSpec(worldgen::FeatureFamily::MatureAcacia);
  const uint32_t h = treeHash(worldX, worldZ, m_seed + 700) ^ hash;
  const int forkY = 4 + static_cast<int>(h % 3u); // 4-6

  auto putWood = [&](int px, int py, int pz) {
    if (isReplaceableByWood(featureVoxel(data, px, py, pz), false))
      setVoxelSafe(data, px, py, pz, ACACIA_LOG);
  };

  const int startY = seatedStartY(sg.at(0, 0), spec.minY);
  for (int y = startY; y <= forkY; ++y)
    putWood(x, base + y, z);

  auto umbrella = [&](int cx, int cy, int cz, int radius) {
    for (int dy = 0; dy <= 1; ++dy)
    {
      const int r = (dy == 0) ? radius : std::max(1, radius - 1);
      for (int dz = -r; dz <= r; ++dz)
        for (int dx = -r; dx <= r; ++dx)
        {
          if (dx * dx + dz * dz > r * r + 1)
            continue;
          const int ox = cx + dx;
          const int oz = cz + dz;
          if (std::abs(ox) > 7 || std::abs(oz) > 7)
            continue;
          setVoxelSafe(data, x + ox, base + cy + dy, z + oz, ACACIA_LEAVES);
        }
    }
  };

  // Sculptural 6-connected Y-forked savanna acacia with 2-3 staggered flat umbrellas
  constexpr int kDirs[4][2] = {{1, 0}, {-1, 0}, {0, 1}, {0, -1}};
  const int d0 = static_cast<int>((h >> 4) & 3u);
  const int limbs = 2 + static_cast<int>((h >> 8) & 1u);
  for (int n = 0; n < limbs; ++n)
  {
    const auto &dir = kDirs[(d0 + n * (limbs == 2 ? 2 : 1)) & 3];
    const int limbRise = 4 + n + static_cast<int>((h >> (10 + n * 2)) % 3u);
    int lx = 0, lz = 0;
    int ly = forkY;
    for (int step = 1; step <= limbRise; ++step)
    {
      // Rise first (6-connected), then step outward up to 3 blocks
      ++ly;
      putWood(x + lx, base + ly, z + lz);
      if (step <= 3)
      {
        lx += dir[0];
        lz += dir[1];
        putWood(x + lx, base + ly, z + lz);
      }
    }
    umbrella(lx, ly + 1, lz, (n == 0) ? 4 : 3);
  }
}

// ============================================================================
// JUNGLE (Tall prop-rooted rainforest tree + MatureJungle emergent giant)
// ============================================================================
void TerrainGenerator::placeJungleTree(const ChunkGenerationTarget &chunkData, int localX, int localZ,
                                       int baseY, int worldX, int worldZ,
                                       worldgen::TreeAgeClass age, const worldgen::SupportGrid5x5 *support)
{
  const auto &sg = resolveSupport(support);
  const auto &spec = worldgen::featureSpec(worldgen::FeatureFamily::Jungle);
  const uint32_t h = treeHash(worldX, worldZ, m_seed + 400);
  int trunkHeight = 10 + static_cast<int>(h % 5u); // 10-14
  if (age == worldgen::TreeAgeClass::Young)
    trunkHeight = 8 + static_cast<int>(h % 3u); // 8-10
  else if (age == worldgen::TreeAgeClass::Tall)
    trunkHeight = 13 + static_cast<int>(h % 4u); // 13-16

  const int canopyRadius = (age == worldgen::TreeAgeClass::Young) ? 3 : (3 + static_cast<int>((h >> 4) & 1u));
  const bool hasPropRoots = (age != worldgen::TreeAgeClass::Young) && (((h >> 5) & 3u) != 0u);

  const int startY = seatedStartY(sg.at(0, 0), spec.minY);
  for (int y = startY; y < trunkHeight; ++y)
    if (isReplaceableByWood(featureVoxel(chunkData, localX, baseY + y, localZ), false))
      setVoxelSafe(chunkData, localX, baseY + y, localZ, TextureType::JUNGLE_LOG);

  if (hasPropRoots)
  {
    constexpr int offsets[4][2] = {{1, 0}, {-1, 0}, {0, 1}, {0, -1}};
    const int rootHeight = 2 + static_cast<int>((h >> 7) & 1u);
    for (const auto &off : offsets)
    {
      const auto &cell = sg.at(off[0], off[1]);
      if (!cell.valid() || cell.submerged() || !cell.canSeatWithin(spec.minY, 0))
        continue;
      const int rStart = seatedStartY(cell, spec.minY);
      for (int ry = rStart; ry < rootHeight; ++ry)
        if (isReplaceableByWood(featureVoxel(chunkData, localX + off[0], baseY + ry, localZ + off[1]), false))
          setVoxelSafe(chunkData, localX + off[0], baseY + ry, localZ + off[1], TextureType::JUNGLE_LOG);
    }
  }

  const int topY = baseY + trunkHeight;
  const int canopyCentreY = topY - 1;
  for (int ly = canopyCentreY - canopyRadius + 1; ly <= canopyCentreY + 2; ++ly)
  {
    const float dy = static_cast<float>(ly - canopyCentreY);
    const float rSq = static_cast<float>(canopyRadius * canopyRadius) - dy * dy * 2.0f;
    if (rSq < 0.0f)
      continue;
    const int layerRadius = static_cast<int>(std::sqrt(rSq));
    for (int dx = -layerRadius; dx <= layerRadius; ++dx)
    {
      for (int dz = -layerRadius; dz <= layerRadius; ++dz)
      {
        if (dx * dx + dz * dz > layerRadius * layerRadius + 1)
          continue;
        if (dx == 0 && dz == 0 && ly < topY)
          continue;
        setVoxelSafe(chunkData, localX + dx, ly, localZ + dz, TextureType::JUNGLE_LEAVES);
      }
    }
  }
}

void TerrainGenerator::placeMatureJungleTree(const ChunkGenerationTarget &data, int x, int z,
                                             int base, int worldX, int worldZ,
                                             uint32_t hash, const worldgen::SupportGrid5x5 *support)
{
  const auto &sg = resolveSupport(support);
  const auto &spec = worldgen::featureSpec(worldgen::FeatureFamily::MatureJungle);
  const uint32_t h = treeHash(worldX, worldZ, m_seed + 710) ^ hash;
  const int height = 19 + static_cast<int>(h % 8u); // 19-26

  auto putWood = [&](int px, int py, int pz) {
    if (isReplaceableByWood(featureVoxel(data, px, py, pz), false))
      setVoxelSafe(data, px, py, pz, JUNGLE_LOG);
  };

  for (int dz = 0; dz <= 1; ++dz)
    for (int dx = 0; dx <= 1; ++dx)
    {
      const int startY = seatedStartY(sg.at(dx, dz), spec.minY);
      for (int y = startY; y < height; ++y)
        putWood(x + dx, base + y, z + dz);
    }

  constexpr int kButtress[4][2] = {{-1, 0}, {2, 1}, {0, -1}, {1, 2}};
  for (int i = 0; i < 4; ++i)
  {
    const int bx = kButtress[i][0];
    const int bz = kButtress[i][1];
    const auto &cell = sg.at(bx, bz);
    if (!cell.valid() || cell.submerged() || !cell.canSeatWithin(spec.minY, 0))
      continue;
    const int startY = seatedStartY(cell, spec.minY);
    const int bHeight = 3 + static_cast<int>((h >> (i * 2)) & 1u);
    for (int y = startY; y < bHeight; ++y)
      putWood(x + bx, base + y, z + bz);
  }

  auto emergentDisc = [&](int cx, int cy, int cz, int radius) {
    for (int dy = -1; dy <= 1; ++dy)
    {
      const int r = (dy == 0) ? radius : std::max(1, radius - 1);
      for (int dz = -r; dz <= r; ++dz)
        for (int dx = -r; dx <= r; ++dx)
        {
          if (dx * dx + dz * dz > r * r + 1)
            continue;
          const int ox = cx + dx;
          const int oz = cz + dz;
          if (ox < -7 || ox > 8 || oz < -7 || oz > 8)
            continue;
          setVoxelSafe(data, x + ox, base + cy + dy, z + oz, JUNGLE_LEAVES);
        }
    }
  };

  emergentDisc(0, height + 1, 0, 4);
  constexpr int kDirs[4][2] = {{1, 0}, {-1, 0}, {0, 1}, {0, -1}};
  for (int n = 0; n < 4; ++n)
  {
    const auto &dir = kDirs[(n + static_cast<int>(h >> 8)) & 3];
    int cx = (dir[0] > 0) ? 1 : 0;
    int cz = (dir[1] > 0) ? 1 : 0;
    const int reach = 3 + static_cast<int>((h >> (12 + n)) & 1u);
    const int baseBy = height - 4 + (n % 3);
    int cy = baseBy;
    for (int k = 1; k <= reach; ++k)
    {
      const int targetY = baseBy + k / 2;
      while (cy < targetY)
      {
        ++cy;
        putWood(x + cx, base + cy, z + cz);
      }
      cx += dir[0];
      cz += dir[1];
      putWood(x + cx, base + cy, z + cz);
    }
    emergentDisc(cx, cy + 1, cz, 3);
  }
}

// ============================================================================
// MANGROVE (6-connected arched stilt roots + verified bed grounding)
// ============================================================================
void TerrainGenerator::placeMangroveTree(const ChunkGenerationTarget &chunkData, int localX, int localZ,
                                         int baseY, int worldX, int worldZ,
                                         worldgen::TreeAgeClass age, const worldgen::SupportGrid5x5 *support)
{
  const auto &sg = resolveSupport(support);
  const auto &spec = worldgen::featureSpec(worldgen::FeatureFamily::Mangrove);
  const uint32_t h = treeHash(worldX, worldZ, m_seed + 580);
  int trunkHeight = 6 + static_cast<int>(h % 4u); // 6-9
  if (age == worldgen::TreeAgeClass::Young)
    trunkHeight = 5 + static_cast<int>(h & 1u); // 5-6
  else if (age == worldgen::TreeAgeClass::Tall)
    trunkHeight = 8 + static_cast<int>(h % 3u); // 8-10

  auto putRoot = [&](int px, int py, int pz) {
    if (isReplaceableByWood(featureVoxel(chunkData, px, py, pz), true))
      setVoxelSafe(chunkData, px, py, pz, TextureType::MANGROVE_ROOTS);
  };
  auto putLog = [&](int px, int py, int pz) {
    if (isReplaceableByWood(featureVoxel(chunkData, px, py, pz), true))
      setVoxelSafe(chunkData, px, py, pz, TextureType::MANGROVE_LOG);
  };

  // Central root pillar descending from baseY down to the solid bed
  const auto &centerCell = sg.at(0, 0);
  const int centerStart = seatedStartY(centerCell, spec.minY);
  for (int y = centerStart; y < 0; ++y)
    putRoot(localX, baseY + y, localZ);

  for (int y = std::max(0, centerStart); y < trunkHeight; ++y)
    putLog(localX, baseY + y, localZ);

  // 6-connected arched stilt roots: only place roots whose target column has valid
  // non-river support reachable within spec.minY.
  static constexpr int kRoots[4][2] = {{1, 0}, {-1, 0}, {0, 1}, {0, -1}};
  for (int i = 0; i < 4; ++i)
  {
    const int dx = kRoots[i][0];
    const int dz = kRoots[i][1];
    const int archHeight = 1 + static_cast<int>((h >> (i * 2)) & 1u);
    const bool wantWide = ((h >> (8 + i)) & 1u) != 0u;
    int rx = wantWide ? dx * 2 : dx;
    int rz = wantWide ? dz * 2 : dz;
    const auto *cell = &sg.at(rx, rz);
    if (!cell->compatibleWith(worldgen::SupportPolicy::ShallowWater) ||
        !cell->canSeatWithin(spec.minY, archHeight - 1))
    {
      // Fall back to inner distance-1 column if outer column has a cavity or drop-off.
      if (wantWide)
      {
        rx = dx;
        rz = dz;
        cell = &sg.at(rx, rz);
      }
      if (!cell->compatibleWith(worldgen::SupportPolicy::ShallowWater) ||
          !cell->canSeatWithin(spec.minY, archHeight - 1))
        continue;
    }

    // Horizontal 6-connected arch bridge from trunk -> (dx, dz) -> (rx, rz) at archHeight
    putRoot(localX + dx, baseY + archHeight, localZ + dz);
    if (rx != dx || rz != dz)
      putRoot(localX + rx, baseY + archHeight, localZ + rz);

    // Continuous vertical descent down to seated bed
    const int rStart = seatedStartY(*cell, spec.minY);
    for (int y = archHeight - 1; y >= rStart; --y)
      putRoot(localX + rx, baseY + y, localZ + rz);
  }

  const int topY = baseY + trunkHeight;
  for (int ly = topY - 2; ly <= topY + 2; ++ly)
  {
    const int radius = (ly == topY + 2) ? 2 : (ly == topY + 1 ? 3 : 4);
    for (int dx = -radius; dx <= radius; ++dx)
    {
      for (int dz = -radius; dz <= radius; ++dz)
      {
        if (dx * dx + dz * dz > radius * radius + 1)
          continue;
        if (dx == 0 && dz == 0 && ly < topY)
          continue;
        if (dx * dx + dz * dz >= (radius - 1) * (radius - 1) &&
            ((treeHash(worldX + dx, worldZ + dz, m_seed + 581 + ly) >> 3) & 7u) == 0u)
          continue;
        setVoxelSafe(chunkData, localX + dx, ly, localZ + dz, TextureType::MANGROVE_LEAVES);
      }
    }
  }
}

void TerrainGenerator::placeMatureMangroveTree(const ChunkGenerationTarget &data, int x, int z,
                                               int base, int worldX, int worldZ,
                                               uint32_t hash, const worldgen::SupportGrid5x5 *support)
{
  const auto &sg = resolveSupport(support);
  const auto &spec = worldgen::featureSpec(worldgen::FeatureFamily::MatureMangrove);
  const uint32_t h = treeHash(worldX, worldZ, m_seed + 720) ^ hash;
  const int height = 9 + static_cast<int>(h % 5u); // 9-13

  auto putRoot = [&](int px, int py, int pz) {
    if (isReplaceableByWood(featureVoxel(data, px, py, pz), true))
      setVoxelSafe(data, px, py, pz, MANGROVE_ROOTS);
  };
  auto putLog = [&](int px, int py, int pz) {
    if (isReplaceableByWood(featureVoxel(data, px, py, pz), true))
      setVoxelSafe(data, px, py, pz, MANGROVE_LOG);
  };

  const int centerStart = seatedStartY(sg.at(0, 0), spec.minY);
  for (int y = centerStart; y < 0; ++y)
    putRoot(x, base + y, z);

  for (int y = std::max(0, centerStart); y < height; ++y)
    putLog(x, base + y, z);

  // Full 6-connected arched stilt-root cage grounded onto verified bed columns
  static constexpr int kCage[6][2] = {{1, 0}, {-1, 0}, {0, 1}, {0, -1}, {1, 1}, {-1, -1}};
  for (int i = 0; i < 6; ++i)
  {
    const int dx = kCage[i][0];
    const int dz = kCage[i][1];
    const bool isDiag = (i >= 4);
    const int archY = isDiag ? 1 : (2 + static_cast<int>((h >> i) & 1u));
    int rx = isDiag ? dx : dx * 2;
    int rz = isDiag ? dz : dz * 2;
    const auto *cell = &sg.at(rx, rz);
    if (!cell->compatibleWith(worldgen::SupportPolicy::ShallowWater) ||
        !cell->canSeatWithin(spec.minY, archY - 1))
    {
      if (!isDiag)
      {
        rx = dx;
        rz = dz;
        cell = &sg.at(rx, rz);
      }
      if (!cell->compatibleWith(worldgen::SupportPolicy::ShallowWater) ||
          !cell->canSeatWithin(spec.minY, archY - 1))
        continue;
    }

    if (isDiag)
    {
      // Face-connected L-shoulder: (0, archY, 0) -> (dx, archY, 0) -> (dx, archY, dz)
      putRoot(x + dx, base + archY, z);
      putRoot(x + dx, base + archY, z + dz);
    }
    else
    {
      putRoot(x + dx, base + archY, z + dz);
      if (rx != dx || rz != dz)
        putRoot(x + rx, base + archY, z + rz);
    }
    const int rStart = seatedStartY(*cell, spec.minY);
    for (int y = archY - 1; y >= rStart; --y)
      putRoot(x + rx, base + y, z + rz);
  }

  auto canopyPad = [&](int cx, int cy, int cz, int radius) {
    for (int dy = -1; dy <= 1; ++dy)
    {
      const int r = (dy == 1) ? std::max(1, radius - 1) : radius;
      for (int dz = -r; dz <= r; ++dz)
        for (int dx = -r; dx <= r; ++dx)
        {
          if (dx * dx + dz * dz > r * r + 1)
            continue;
          const int ox = cx + dx;
          const int oz = cz + dz;
          if (std::abs(ox) > 6 || std::abs(oz) > 6)
            continue;
          setVoxelSafe(data, x + ox, base + cy + dy, z + oz, MANGROVE_LEAVES);
        }
    }
  };

  canopyPad(0, height + 1, 0, 4);
  constexpr int kDirs[4][2] = {{1, 0}, {-1, 0}, {0, 1}, {0, -1}};
  const int d0 = static_cast<int>((h >> 6) & 3u);
  for (int n = 0; n < 3; ++n)
  {
    const auto &dir = kDirs[(d0 + n) & 3];
    int cx = 0, cz = 0;
    int cy = height - 4 + n;
    for (int k = 1; k <= 3; ++k)
    {
      const int targetY = height - 4 + n + k / 2;
      while (cy < targetY)
      {
        ++cy;
        putLog(x + cx, base + cy, z + cz);
      }
      cx += dir[0];
      cz += dir[1];
      putLog(x + cx, base + cy, z + cz);
    }
    canopyPad(cx, cy + 1, cz, 3);
  }
}

// ============================================================================
// PALM / BAMBOO / GIANT MUSHROOM / ICE SPIKE
// ============================================================================
void TerrainGenerator::placePalmTree(const ChunkGenerationTarget &chunkData, int localX, int localZ,
                                     int baseY, int worldX, int worldZ,
                                     const worldgen::SupportGrid5x5 *support)
{
  const auto &sg = resolveSupport(support);
  const auto &spec = worldgen::featureSpec(worldgen::FeatureFamily::Palm);
  const uint32_t h = treeHash(worldX, worldZ, m_seed + 560);
  const int trunkHeight = 7 + static_cast<int>(h % 5u); // 7-11
  static constexpr int kDirections[4][2] = {{1, 0}, {-1, 0}, {0, 1}, {0, -1}};
  const int *direction = kDirections[(h >> 8) & 3u];

  auto putWood = [&](int px, int py, int pz) {
    if (isReplaceableByWood(featureVoxel(chunkData, px, py, pz), false))
      setVoxelSafe(chunkData, px, py, pz, TextureType::JUNGLE_LOG);
  };

  const int startY = seatedStartY(sg.at(0, 0), spec.minY);
  const int bend1 = trunkHeight / 3;
  const int bend2 = (trunkHeight * 2) / 3;
  int tipX = localX;
  int tipZ = localZ;
  for (int y = startY; y < trunkHeight; ++y)
  {
    if (y == bend1 || y == bend2)
    {
      // Strict 6-connected lean transition
      putWood(tipX, baseY + y, tipZ);
      tipX += direction[0];
      tipZ += direction[1];
    }
    putWood(tipX, baseY + y, tipZ);
  }

  const int topY = baseY + trunkHeight;
  setVoxelSafe(chunkData, tipX, topY, tipZ, TextureType::JUNGLE_LEAVES);
  for (const auto &arm : kDirections)
  {
    for (int step = 1; step <= 3; ++step)
    {
      const int drop = (step == 3) ? 1 : 0;
      const int ox = (tipX - localX) + arm[0] * step;
      const int oz = (tipZ - localZ) + arm[1] * step;
      if (std::abs(ox) <= 5 && std::abs(oz) <= 5)
        setVoxelSafe(chunkData, tipX + arm[0] * step, topY - drop,
                     tipZ + arm[1] * step, TextureType::JUNGLE_LEAVES);
    }
  }
  static constexpr int kDiags[4][2] = {{1, 1}, {-1, 1}, {1, -1}, {-1, -1}};
  for (const auto &arm : kDiags)
  {
    for (int step = 1; step <= 2; ++step)
    {
      const int drop = (step == 2) ? 1 : 0;
      const int ox = (tipX - localX) + arm[0] * step;
      const int oz = (tipZ - localZ) + arm[1] * step;
      if (std::abs(ox) <= 5 && std::abs(oz) <= 5)
        setVoxelSafe(chunkData, tipX + arm[0] * step, topY - drop,
                     tipZ + arm[1] * step, TextureType::JUNGLE_LEAVES);
    }
  }
}

void TerrainGenerator::placeBamboo(const ChunkGenerationTarget &chunkData, int localX, int localZ,
                                   int baseY, int worldX, int worldZ,
                                   const worldgen::SupportGrid5x5 *support)
{
  const auto &sg = resolveSupport(support);
  const uint32_t h = treeHash(worldX, worldZ, m_seed + 600);
  const int height = 7 + static_cast<int>(h % 9u); // 7-15 (max offset +14 <= 15)
  for (int y = 0; y < height; ++y)
  {
    const TextureType type = (y + 1 == height) ? TextureType::BAMBOO_BLOCK
                                               : TextureType::BAMBOO_STALK;
    if (isReplaceableByWood(featureVoxel(chunkData, localX, baseY + y, localZ), false))
      setVoxelSafe(chunkData, localX, baseY + y, localZ, type);
  }
  // Secondary bamboo culm (P2-03): reads true unclamped physical support from SupportGrid5x5,
  // verifies compatible dry soil at exact level deltaY == -1, and avoids colliding with other stalks.
  if (((h >> 12) & 1u) != 0u)
  {
    static constexpr int kOff[4][2] = {{1, 0}, {-1, 0}, {0, 1}, {0, -1}};
    const auto &off = kOff[(h >> 14) & 3u];
    const auto &nbCell = sg.at(off[0], off[1]);
    if (nbCell.valid() &&
        nbCell.compatibleWith(worldgen::SupportPolicy::DrySoil) &&
        nbCell.deltaY == -1 &&
        isReplaceableByWood(featureVoxel(chunkData, localX + off[0], baseY, localZ + off[1]), false))
    {
      const int subH = 5 + static_cast<int>((h >> 16) % 7u); // 5-11
      for (int y = 0; y < subH; ++y)
      {
        const TextureType type = (y + 1 == subH) ? TextureType::BAMBOO_BLOCK
                                                 : TextureType::BAMBOO_STALK;
        if (!isReplaceableByWood(featureVoxel(chunkData, localX + off[0], baseY + y, localZ + off[1]), false))
          break;
        setVoxelSafe(chunkData, localX + off[0], baseY + y, localZ + off[1], type);
      }
    }
  }
}

void TerrainGenerator::placeGiantMushroom(const ChunkGenerationTarget &chunkData, int localX,
                                          int localZ, int baseY, int worldX, int worldZ,
                                          const worldgen::SupportGrid5x5 *support)
{
  const auto &sg = resolveSupport(support);
  const auto &spec = worldgen::featureSpec(worldgen::FeatureFamily::GiantMushroom);
  const uint32_t h = treeHash(worldX, worldZ, m_seed + 620);
  const int stemHeight = 5 + static_cast<int>(h % 5u); // 5-9
  const bool red = ((h >> 8) & 1u) == 0u;
  const TextureType cap = red ? TextureType::RED_MUSHROOM_BLOCK
                              : TextureType::BROWN_MUSHROOM_BLOCK;

  const int startY = seatedStartY(sg.at(0, 0), spec.minY);
  for (int y = startY; y < stemHeight; ++y)
    if (isReplaceableByWood(featureVoxel(chunkData, localX, baseY + y, localZ), false))
      setVoxelSafe(chunkData, localX, baseY + y, localZ, TextureType::MUSHROOM_STEM);

  const int topY = baseY + stemHeight;
  const int radius = red ? 3 : 4;
  for (int dx = -radius; dx <= radius; ++dx)
  {
    for (int dz = -radius; dz <= radius; ++dz)
    {
      if (dx * dx + dz * dz > radius * radius + 1)
        continue;
      const int edge = std::max(std::abs(dx), std::abs(dz));
      const int ly = topY - (red && edge >= radius - 1 ? 1 : (edge == radius ? 1 : 0));
      setVoxelSafe(chunkData, localX + dx, ly, localZ + dz, cap);
    }
  }
  setVoxelSafe(chunkData, localX, topY + 1, localZ, cap);
}

void TerrainGenerator::placeIceSpike(const ChunkGenerationTarget &chunkData, int localX, int localZ,
                                     int baseY, int worldX, int worldZ)
{
  const uint32_t h = treeHash(worldX, worldZ, m_seed + 600);
  const int height = 8 + static_cast<int>(h % 18u); // 8-25 tall (max offset +24 <= 25)
  const bool thick = ((h >> 4) & 7u) == 0u;
  const bool blueCore = ((h >> 8) & 15u) == 0u;

  for (int y = 0; y < height; ++y)
  {
    const float t = static_cast<float>(y) / static_cast<float>(std::max(1, height - 1));
    int radius = 0;
    if (thick && t < 0.35f)
      radius = 1;
    else if (t > 0.85f)
      radius = 0;

    TextureType iceType = TextureType::PACKED_ICE;
    if (blueCore && y < height / 3)
      iceType = TextureType::BLUE_ICE;

    for (int dx = -radius; dx <= radius; ++dx)
    {
      for (int dz = -radius; dz <= radius; ++dz)
      {
        if (radius > 0 && std::abs(dx) + std::abs(dz) > radius + 1)
          continue;
        setVoxelSafe(chunkData, localX + dx, baseY + y, localZ + dz, iceType);
      }
    }
  }
}
