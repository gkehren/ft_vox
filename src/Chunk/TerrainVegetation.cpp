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

inline const worldgen::SupportGrid5x5 &resolveSupport(const worldgen::SupportGrid5x5 *support)
{
  static constexpr worldgen::SupportGrid5x5 kDefaultDry = worldgen::SupportGrid5x5::flatDry(-1);
  return support ? *support : kDefaultDry;
}

inline int seatedStartY(const worldgen::SupportCell &cell, int minAllowedY)
{
  if (!cell.valid())
    return 0;
  return std::max(minAllowedY, static_cast<int>(cell.deltaY) + 1);
}

} // namespace

int TerrainGenerator::placeFeatureFamily(const ChunkGenerationTarget &data, int localX, int localZ,
                                         int baseY, worldgen::FeatureFamily family,
                                         worldgen::TreeAgeClass age, int worldX, int worldZ,
                                         uint32_t hash, const worldgen::SupportGrid5x5 *support,
                                         const worldgen::HaloQueryFn *halo)
{
  using F = worldgen::FeatureFamily;
  if (data.attemptRecorder) data.attemptRecorder->begin(family, localX, baseY, localZ);
  switch (family)
  {
  case F::Oak:            return placeOakTree(data, localX, localZ, baseY, worldX, worldZ, age, support, halo);
  case F::MatureOak:      return placeMatureOakTree(data, localX, localZ, baseY, worldX, worldZ, hash, support, halo);
  case F::Birch:          return placeBirchTree(data, localX, localZ, baseY, worldX, worldZ, age, support, halo);
  case F::MatureBirch:    return placeMatureBirchTree(data, localX, localZ, baseY, worldX, worldZ, hash, support, halo);
  case F::Spruce:         return placeSpruceTree(data, localX, localZ, baseY, worldX, worldZ, age, support, halo);
  case F::MatureSpruce:   return placeMatureSpruceTree(data, localX, localZ, baseY, worldX, worldZ, hash, support, halo);
  case F::Redwood:        return placeRedwoodTree(data, localX, localZ, baseY, worldX, worldZ, age, support, halo);
  case F::MatureRedwood:  return placeMatureRedwoodTree(data, localX, localZ, baseY, worldX, worldZ, hash, support, halo);
  case F::DarkOak:        return placeDarkOakTree(data, localX, localZ, baseY, worldX, worldZ, age, support, halo);
  case F::MatureDarkOak:  return placeMatureDarkOakTree(data, localX, localZ, baseY, worldX, worldZ, hash, support, halo);
  case F::Cherry:         return placeCherryTree(data, localX, localZ, baseY, worldX, worldZ, age, support, halo);
  case F::MatureCherry:   return placeMatureCherryTree(data, localX, localZ, baseY, worldX, worldZ, hash, support, halo);
  case F::Acacia:         return placeAcaciaTree(data, localX, localZ, baseY, worldX, worldZ, age, support, halo);
  case F::MatureAcacia:   return placeMatureAcaciaTree(data, localX, localZ, baseY, worldX, worldZ, hash, support, halo);
  case F::Jungle:         return placeJungleTree(data, localX, localZ, baseY, worldX, worldZ, age, support, halo);
  case F::MatureJungle:   return placeMatureJungleTree(data, localX, localZ, baseY, worldX, worldZ, hash, support, halo);
  case F::Mangrove:       return placeMangroveTree(data, localX, localZ, baseY, worldX, worldZ, age, support, halo);
  case F::MatureMangrove: return placeMatureMangroveTree(data, localX, localZ, baseY, worldX, worldZ, hash, support, halo);
  case F::Palm:           return placePalmTree(data, localX, localZ, baseY, worldX, worldZ, support, halo);
  case F::Bamboo:         return placeBamboo(data, localX, localZ, baseY, worldX, worldZ, support, halo);
  case F::GiantMushroom:  return placeGiantMushroom(data, localX, localZ, baseY, worldX, worldZ, support, halo);
  case F::IceSpike:       return placeIceSpike(data, localX, localZ, baseY, worldX, worldZ, support, halo);
  default:                return 0;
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
int TerrainGenerator::placeOakTree(const ChunkGenerationTarget &chunkData, int localX, int localZ,
                                   int baseY, int worldX, int worldZ,
                                   worldgen::TreeAgeClass age, const worldgen::SupportGrid5x5 *support,
                                   const worldgen::HaloQueryFn *halo)
{
  (void)halo;
  const auto &sg = resolveSupport(support);
  const auto &spec = worldgen::featureSpec(worldgen::FeatureFamily::Oak);
  if (!sg.at(0, 0).compatibleWith(spec.support) || !sg.at(0, 0).canSeatWithin(spec.minY, 0))
    return 0;

  const uint32_t h = treeHash(worldX, worldZ, m_seed + 100);
  int trunkHeight = 5 + static_cast<int>(h % 3u); // 5-7
  if (age == worldgen::TreeAgeClass::Young)
    trunkHeight = 4 + static_cast<int>(h & 1u); // 4-5
  else if (age == worldgen::TreeAgeClass::Tall)
    trunkHeight = 7 + static_cast<int>(h & 1u); // 7-8

  const int startY = seatedStartY(sg.at(0, 0), spec.minY);
  if (!validateVerticalTrunk(chunkData, halo, localX, baseY, localZ, startY, trunkHeight,
                             TextureType::OAK_LOG, worldgen::VoxelReplacePolicy::DryWood))
    return 0;

  for (int y = startY; y < trunkHeight; ++y)
    setVoxelWithPolicy(chunkData, localX, baseY + y, localZ, TextureType::OAK_LOG, worldgen::VoxelReplacePolicy::DryWood);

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
        setVoxelWithPolicy(chunkData, localX + dx, ly, localZ + dz, TextureType::OAK_LEAVES, worldgen::VoxelReplacePolicy::Leaves);
      }
    }
  }
  return leafTop - baseY + 1;
}

int TerrainGenerator::placeMatureOakTree(const ChunkGenerationTarget &data, int x, int z,
                                         int base, int worldX, int worldZ,
                                         uint32_t hash, const worldgen::SupportGrid5x5 *support,
                                         const worldgen::HaloQueryFn *halo)
{
  (void)halo;
  const auto &sg = resolveSupport(support);
  const auto &spec = worldgen::featureSpec(worldgen::FeatureFamily::MatureOak);
  if (!sg.at(0, 0).compatibleWith(spec.support) || !sg.at(0, 0).canSeatWithin(spec.minY, 0))
    return 0;

  const uint32_t h = treeHash(worldX, worldZ, m_seed + 640) ^ hash;
  const int height = 10 + static_cast<int>(h % 5u); // 10-14

  if (!validateTwoByTwoTrunk(data, halo, x, base, z, sg, spec.minY, height, height, OAK_LOG))
    return 0;

  auto tryWood = [&](int px, int py, int pz) -> bool {
    if (!canOccupyStructural(data, halo, px, py, pz, OAK_LOG, worldgen::VoxelReplacePolicy::DryWood))
      return false;
    setVoxelWithPolicy(data, px, py, pz, OAK_LOG, worldgen::VoxelReplacePolicy::DryWood);
    return true;
  };

  for (int dz = 0; dz <= 1; ++dz)
    for (int dx = 0; dx <= 1; ++dx)
    {
      const int startY = seatedStartY(sg.at(dx, dz), spec.minY);
      for (int y = startY; y < height; ++y)
        tryWood(x + dx, base + y, z + dz);
    }

  // Optional flared root buttresses: enforce material compatibility, seatability, and unobstructed ground-up connectivity.
  constexpr int kButtress[4][2] = {{-1, 0}, {2, 0}, {0, -1}, {1, 2}};
  for (int i = 0; i < 4; ++i)
  {
    const int bx = kButtress[i][0];
    const int bz = kButtress[i][1];
    const auto &cell = sg.at(bx, bz);
    if (!cell.compatibleWith(spec.support) || !cell.canSeatWithin(spec.minY, 0))
      continue;
    const int startY = seatedStartY(cell, spec.minY);
    const int topButtress = 1 + static_cast<int>((h >> (i * 2)) & 1u);
    for (int y = startY; y <= topButtress; ++y)
      if (!tryWood(x + bx, base + y, z + bz))
        break;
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
          setVoxelWithPolicy(data, x + cx + dx, base + cy + dy, z + cz + dz, OAK_LEAVES, worldgen::VoxelReplacePolicy::Leaves);
        }
  };

  placeLobe(0, height + 1, 0, 4, 3);

  constexpr int kDirs[8][2] = {
      {1, 0}, {0, 1}, {-1, 0}, {0, -1},
      {1, 1}, {-1, 1}, {-1, -1}, {1, -1},
  };
  const int startIdx = static_cast<int>((h >> 8) & 7u);
  int nominalMaxTop = height + 4;
  for (int n = 0; n < 4; ++n)
  {
    const auto &dir = kDirs[(startIdx + n * 2) & 7];
    const bool diag = (dir[0] != 0 && dir[1] != 0);
    const int reach = diag ? 3 : (3 + static_cast<int>((h >> (12 + n)) & 1u));
    const int branchY = height - 4 + (n % 3);
    const int nominalTipY = branchY + (reach + 1) / 2;
    nominalMaxTop = std::max(nominalMaxTop, nominalTipY + 3);

    int cx = (dir[0] > 0) ? 1 : 0;
    int cz = (dir[1] > 0) ? 1 : 0;
    int cy = branchY;
    int lastX = cx, lastY = cy, lastZ = cz;
    bool placedAny = false;
    bool ok = true;
    for (int k = 1; k <= reach && ok; ++k)
    {
      const int targetY = branchY + (k + 1) / 2;
      while (cy < targetY)
      {
        ++cy;
        if (!tryWood(x + cx, base + cy, z + cz)) { ok = false; break; }
        lastX = cx; lastY = cy; lastZ = cz;
        placedAny = true;
      }
      if (ok && dir[0] != 0)
      {
        cx += dir[0];
        if (!tryWood(x + cx, base + cy, z + cz))
          ok = false;
        else
        {
          lastX = cx; lastY = cy; lastZ = cz;
          placedAny = true;
        }
      }
      if (ok && dir[1] != 0)
      {
        cz += dir[1];
        if (!tryWood(x + cx, base + cy, z + cz))
          ok = false;
        else
        {
          lastX = cx; lastY = cy; lastZ = cz;
          placedAny = true;
        }
      }
    }
    if (placedAny)
    {
      const int lobeX = std::clamp(lastX, -4, 4);
      const int lobeZ = std::clamp(lastZ, -4, 4);
      placeLobe(lobeX, lastY + 1, lobeZ, 3, 2);
    }
  }
  return nominalMaxTop + 1;
}

// ============================================================================
// BIRCH (Slender pale trunk + airy high oval crown; MatureBirch stays 1x1!)
// ============================================================================
int TerrainGenerator::placeBirchTree(const ChunkGenerationTarget &chunkData, int localX, int localZ,
                                     int baseY, int worldX, int worldZ,
                                     worldgen::TreeAgeClass age, const worldgen::SupportGrid5x5 *support,
                                     const worldgen::HaloQueryFn *halo)
{
  (void)halo;
  const auto &sg = resolveSupport(support);
  const auto &spec = worldgen::featureSpec(worldgen::FeatureFamily::Birch);
  if (!sg.at(0, 0).compatibleWith(spec.support) || !sg.at(0, 0).canSeatWithin(spec.minY, 0))
    return 0;

  const uint32_t h = treeHash(worldX, worldZ, m_seed + 150);
  int trunkHeight = 6 + static_cast<int>(h % 3u); // 6-8
  if (age == worldgen::TreeAgeClass::Young)
    trunkHeight = 5 + static_cast<int>(h & 1u); // 5-6
  else if (age == worldgen::TreeAgeClass::Tall)
    trunkHeight = 8 + static_cast<int>(h % 3u); // 8-10

  const int startY = seatedStartY(sg.at(0, 0), spec.minY);
  if (!validateVerticalTrunk(chunkData, halo, localX, baseY, localZ, startY, trunkHeight,
                             TextureType::BIRCH_LOG, worldgen::VoxelReplacePolicy::DryWood))
    return 0;

  for (int y = startY; y < trunkHeight; ++y)
    setVoxelWithPolicy(chunkData, localX, baseY + y, localZ, TextureType::BIRCH_LOG, worldgen::VoxelReplacePolicy::DryWood);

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
        setVoxelWithPolicy(chunkData, localX + dx, ly, localZ + dz, TextureType::BIRCH_LEAVES, worldgen::VoxelReplacePolicy::Leaves);
      }
    }
  }
  return leafTop - baseY + 1;
}

int TerrainGenerator::placeMatureBirchTree(const ChunkGenerationTarget &data, int x, int z,
                                           int base, int worldX, int worldZ,
                                           uint32_t hash, const worldgen::SupportGrid5x5 *support,
                                           const worldgen::HaloQueryFn *halo)
{
  (void)halo;
  const auto &sg = resolveSupport(support);
  const auto &spec = worldgen::featureSpec(worldgen::FeatureFamily::MatureBirch);
  if (!sg.at(0, 0).compatibleWith(spec.support) || !sg.at(0, 0).canSeatWithin(spec.minY, 0))
    return 0;

  const uint32_t h = treeHash(worldX, worldZ, m_seed + 650) ^ hash;
  const int height = 11 + static_cast<int>(h % 5u); // 11-15

  const int startY = seatedStartY(sg.at(0, 0), spec.minY);
  if (!validateVerticalTrunk(data, halo, x, base, z, startY, height,
                             BIRCH_LOG, worldgen::VoxelReplacePolicy::DryWood))
    return 0;

  auto tryWood = [&](int px, int py, int pz) -> bool {
    if (!canOccupyStructural(data, halo, px, py, pz, BIRCH_LOG, worldgen::VoxelReplacePolicy::DryWood))
      return false;
    setVoxelWithPolicy(data, px, py, pz, BIRCH_LOG, worldgen::VoxelReplacePolicy::DryWood);
    return true;
  };

  for (int y = startY; y < height; ++y)
    tryWood(x, base + y, z);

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
          setVoxelWithPolicy(data, x + cx + dx, base + cy + dy, z + cz + dz, BIRCH_LEAVES, worldgen::VoxelReplacePolicy::Leaves);
        }
    }
  };

  airyTier(0, height - 4, 0, 2);
  airyTier(0, height - 1, 0, 3);
  airyTier(0, height + 1, 0, 2);
  setVoxelWithPolicy(data, x, base + height + 3, z, BIRCH_LEAVES, worldgen::VoxelReplacePolicy::Leaves);

  constexpr int kDirs[4][2] = {{1, 0}, {-1, 0}, {0, 1}, {0, -1}};
  const int d0 = static_cast<int>((h >> 6) & 3u);
  for (int n = 0; n < 2; ++n)
  {
    const auto &dir = kDirs[(d0 + n * 2 + static_cast<int>((h >> 10) & 1u)) & 3];
    const int forkY = height - 5 + n * 2;
    if (tryWood(x + dir[0], base + forkY, z + dir[1]) &&
        tryWood(x + dir[0], base + forkY + 1, z + dir[1]) &&
        tryWood(x + dir[0] * 2, base + forkY + 1, z + dir[1] * 2))
    {
      airyTier(dir[0] * 2, forkY + 2, dir[1] * 2, 2);
    }
  }
  return height + 4;
}

// ============================================================================
// SPRUCE (Stepped boreal spire + MatureSpruce tall cathedral spire)
// ============================================================================
int TerrainGenerator::placeSpruceTree(const ChunkGenerationTarget &chunkData, int localX, int localZ,
                                      int baseY, int worldX, int worldZ,
                                      worldgen::TreeAgeClass age, const worldgen::SupportGrid5x5 *support,
                                      const worldgen::HaloQueryFn *halo)
{
  (void)halo;
  const auto &sg = resolveSupport(support);
  const auto &spec = worldgen::featureSpec(worldgen::FeatureFamily::Spruce);
  if (!sg.at(0, 0).compatibleWith(spec.support) || !sg.at(0, 0).canSeatWithin(spec.minY, 0))
    return 0;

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
  if (!validateVerticalTrunk(chunkData, halo, localX, baseY, localZ, startY, trunkHeight,
                             TextureType::SPRUCE_LOG, worldgen::VoxelReplacePolicy::DryWood))
    return 0;

  for (int y = startY; y < trunkHeight; ++y)
    setVoxelWithPolicy(chunkData, localX, baseY + y, localZ, TextureType::SPRUCE_LOG, worldgen::VoxelReplacePolicy::DryWood);

  setVoxelWithPolicy(chunkData, localX, baseY + trunkHeight, localZ, TextureType::SPRUCE_LEAVES, worldgen::VoxelReplacePolicy::Leaves);
  if (age == worldgen::TreeAgeClass::Tall)
    setVoxelWithPolicy(chunkData, localX, baseY + trunkHeight + 1, localZ, TextureType::SPRUCE_LEAVES, worldgen::VoxelReplacePolicy::Leaves);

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
        setVoxelWithPolicy(chunkData, localX + dx, ly, localZ + dz, TextureType::SPRUCE_LEAVES, worldgen::VoxelReplacePolicy::Leaves);
      }
    }
  }
  return trunkHeight + (age == worldgen::TreeAgeClass::Tall ? 2 : 1);
}

int TerrainGenerator::placeMatureSpruceTree(const ChunkGenerationTarget &data, int x, int z,
                                            int base, int worldX, int worldZ,
                                            uint32_t hash, const worldgen::SupportGrid5x5 *support,
                                            const worldgen::HaloQueryFn *halo)
{
  (void)halo;
  const auto &sg = resolveSupport(support);
  const auto &spec = worldgen::featureSpec(worldgen::FeatureFamily::MatureSpruce);
  if (!sg.at(0, 0).compatibleWith(spec.support) || !sg.at(0, 0).canSeatWithin(spec.minY, 0))
    return 0;

  const uint32_t h = treeHash(worldX, worldZ, m_seed + 660) ^ hash;
  const int height = 18 + static_cast<int>(h % 8u); // 18-25
  const int taperY = (height * 3) / 4;

  if (!validateTwoByTwoTrunk(data, halo, x, base, z, sg, spec.minY, height, taperY, SPRUCE_LOG))
    return 0;

  for (int dz = 0; dz <= 1; ++dz)
    for (int dx = 0; dx <= 1; ++dx)
    {
      const int startY = seatedStartY(sg.at(dx, dz), spec.minY);
      const int colTop = (dx == 0 && dz == 0) ? height : taperY;
      for (int y = startY; y < colTop; ++y)
        setVoxelWithPolicy(data, x + dx, base + y, z + dz, SPRUCE_LOG, worldgen::VoxelReplacePolicy::DryWood);
    }

  for (int ty = 0; ty <= 2; ++ty)
    setVoxelWithPolicy(data, x, base + height + ty, z, SPRUCE_LEAVES, worldgen::VoxelReplacePolicy::Leaves);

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
        setVoxelWithPolicy(data, x + dx, base + y, z + dz, SPRUCE_LEAVES, worldgen::VoxelReplacePolicy::Leaves);
      }
  }
  return height + 3;
}

// ============================================================================
// REDWOOD (Towering clear-bole giant + MatureRedwood cathedral specimen)
// ============================================================================
int TerrainGenerator::placeRedwoodTree(const ChunkGenerationTarget &chunkData, int localX, int localZ,
                                       int baseY, int worldX, int worldZ,
                                       worldgen::TreeAgeClass age, const worldgen::SupportGrid5x5 *support,
                                       const worldgen::HaloQueryFn *halo)
{
  (void)halo;
  const auto &sg = resolveSupport(support);
  const auto &spec = worldgen::featureSpec(worldgen::FeatureFamily::Redwood);
  if (!sg.at(0, 0).compatibleWith(spec.support) || !sg.at(0, 0).canSeatWithin(spec.minY, 0))
    return 0;

  const uint32_t h = treeHash(worldX, worldZ, m_seed + 540);
  int trunkHeight = 18 + static_cast<int>(h % 5u); // 18-22
  if (age == worldgen::TreeAgeClass::Young)
    trunkHeight = 15 + static_cast<int>(h % 3u); // 15-17
  else if (age == worldgen::TreeAgeClass::Tall)
    trunkHeight = 22 + static_cast<int>(h % 3u); // 22-24

  if (!validateTwoByTwoTrunk(chunkData, halo, localX, baseY, localZ, sg, spec.minY, trunkHeight, trunkHeight, TextureType::SPRUCE_LOG))
    return 0;

  for (int dz = 0; dz <= 1; ++dz)
    for (int dx = 0; dx <= 1; ++dx)
    {
      const int startY = seatedStartY(sg.at(dx, dz), spec.minY);
      for (int y = startY; y < trunkHeight; ++y)
        setVoxelWithPolicy(chunkData, localX + dx, baseY + y, localZ + dz, TextureType::SPRUCE_LOG, worldgen::VoxelReplacePolicy::DryWood);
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
        setVoxelWithPolicy(chunkData, localX + dx, ly, localZ + dz, TextureType::SPRUCE_LEAVES, worldgen::VoxelReplacePolicy::Leaves);
      }
    }
  }
  setVoxelWithPolicy(chunkData, localX, topY + 1, localZ, TextureType::SPRUCE_LEAVES, worldgen::VoxelReplacePolicy::Leaves);
  setVoxelWithPolicy(chunkData, localX + 1, topY + 1, localZ + 1, TextureType::SPRUCE_LEAVES, worldgen::VoxelReplacePolicy::Leaves);
  setVoxelWithPolicy(chunkData, localX, topY + 2, localZ, TextureType::SPRUCE_LEAVES, worldgen::VoxelReplacePolicy::Leaves);
  return trunkHeight + 3;
}

int TerrainGenerator::placeMatureRedwoodTree(const ChunkGenerationTarget &data, int x, int z,
                                             int base, int worldX, int worldZ,
                                             uint32_t hash, const worldgen::SupportGrid5x5 *support,
                                             const worldgen::HaloQueryFn *halo)
{
  (void)halo;
  const auto &sg = resolveSupport(support);
  const auto &spec = worldgen::featureSpec(worldgen::FeatureFamily::MatureRedwood);
  if (!sg.at(0, 0).compatibleWith(spec.support) || !sg.at(0, 0).canSeatWithin(spec.minY, 0))
    return 0;

  const uint32_t h = treeHash(worldX, worldZ, m_seed + 670) ^ hash;
  const int height = 26 + static_cast<int>(h % 10u); // 26-35
  const int taperY = height - 4;

  if (!validateTwoByTwoTrunk(data, halo, x, base, z, sg, spec.minY, height, taperY, SPRUCE_LOG))
    return 0;

  for (int dz = 0; dz <= 1; ++dz)
    for (int dx = 0; dx <= 1; ++dx)
    {
      const int startY = seatedStartY(sg.at(dx, dz), spec.minY);
      const int colTop = (dx == 0 && dz == 0) ? height : taperY;
      for (int y = startY; y < colTop; ++y)
        setVoxelWithPolicy(data, x + dx, base + y, z + dz, SPRUCE_LOG, worldgen::VoxelReplacePolicy::DryWood);
    }

  // Optional tall flared cathedral buttresses: enforce compatible support, seatability & unobstructed ground-up connectivity.
  constexpr int kButtress[8][2] = {
      {-1, 0}, {-1, 1}, {2, 0}, {2, 1},
      {0, -1}, {1, -1}, {0, 2}, {1, 2},
  };
  for (int i = 0; i < 8; ++i)
  {
    const int bx = kButtress[i][0];
    const int bz = kButtress[i][1];
    const auto &cell = sg.at(bx, bz);
    if (!cell.compatibleWith(spec.support) || !cell.canSeatWithin(spec.minY, 0))
      continue;
    const int bHeight = 2 + static_cast<int>((h >> (i * 2)) % 3u);
    const int startY = seatedStartY(cell, spec.minY);
    for (int y = startY; y < bHeight; ++y)
    {
      if (!canOccupyStructural(data, halo, x + bx, base + y, z + bz, SPRUCE_LOG, worldgen::VoxelReplacePolicy::DryWood))
        break;
      setVoxelWithPolicy(data, x + bx, base + y, z + bz, SPRUCE_LOG, worldgen::VoxelReplacePolicy::DryWood);
    }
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
        setVoxelWithPolicy(data, x + dx, ly, z + dz, SPRUCE_LEAVES, worldgen::VoxelReplacePolicy::Leaves);
      }
  }
  setVoxelWithPolicy(data, x, base + height + 1, z, SPRUCE_LEAVES, worldgen::VoxelReplacePolicy::Leaves);
  setVoxelWithPolicy(data, x + 1, base + height + 1, z + 1, SPRUCE_LEAVES, worldgen::VoxelReplacePolicy::Leaves);
  setVoxelWithPolicy(data, x, base + height + 2, z, SPRUCE_LEAVES, worldgen::VoxelReplacePolicy::Leaves);
  setVoxelWithPolicy(data, x, base + height + 3, z, SPRUCE_LEAVES, worldgen::VoxelReplacePolicy::Leaves);
  return height + 4;
}

// ============================================================================
// DARK OAK (Shared 1x1 vs 2x2 footprint + MatureDarkOak gnarled canopy)
// ============================================================================
int TerrainGenerator::placeDarkOakTree(const ChunkGenerationTarget &chunkData, int localX, int localZ,
                                       int baseY, int worldX, int worldZ,
                                       worldgen::TreeAgeClass age, const worldgen::SupportGrid5x5 *support,
                                       const worldgen::HaloQueryFn *halo)
{
  (void)halo;
  const auto &sg = resolveSupport(support);
  const auto &spec = worldgen::featureSpec(worldgen::FeatureFamily::DarkOak);
  if (!sg.at(0, 0).compatibleWith(spec.support) || !sg.at(0, 0).canSeatWithin(spec.minY, 0))
    return 0;

  const uint32_t h = treeHash(worldX, worldZ, m_seed + 480);
  const bool thick = worldgen::treeUsesTwoByTwoTrunk(worldgen::FeatureFamily::DarkOak, age, worldX, worldZ, m_seed);
  int trunkHeight = 5 + static_cast<int>((h >> 2) % 4u); // 5-8
  if (age == worldgen::TreeAgeClass::Young)
    trunkHeight = 4 + static_cast<int>((h >> 2) & 1u); // 4-5
  else if (age == worldgen::TreeAgeClass::Tall)
    trunkHeight = 7 + static_cast<int>((h >> 2) & 1u); // 7-8

  const int canopyRadius = thick ? 4 : 3;

  if (thick)
  {
    if (!validateTwoByTwoTrunk(chunkData, halo, localX, baseY, localZ, sg, spec.minY, trunkHeight, trunkHeight, TextureType::DARK_OAK_LOG))
      return 0;
  }
  else
  {
    const int startY = seatedStartY(sg.at(0, 0), spec.minY);
    if (!validateVerticalTrunk(chunkData, halo, localX, baseY, localZ, startY, trunkHeight, TextureType::DARK_OAK_LOG, worldgen::VoxelReplacePolicy::DryWood))
      return 0;
  }

  for (int dz = 0; dz <= (thick ? 1 : 0); ++dz)
    for (int dx = 0; dx <= (thick ? 1 : 0); ++dx)
    {
      const int startY = seatedStartY(sg.at(dx, dz), spec.minY);
      for (int y = startY; y < trunkHeight; ++y)
        setVoxelWithPolicy(chunkData, localX + dx, baseY + y, localZ + dz, TextureType::DARK_OAK_LOG, worldgen::VoxelReplacePolicy::DryWood);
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
        setVoxelWithPolicy(chunkData, localX + dx, ly, localZ + dz, TextureType::DARK_OAK_LEAVES, worldgen::VoxelReplacePolicy::Leaves);
      }
    }
  }
  return trunkHeight + 3;
}

int TerrainGenerator::placeMatureDarkOakTree(const ChunkGenerationTarget &data, int x, int z,
                                             int base, int worldX, int worldZ,
                                             uint32_t hash, const worldgen::SupportGrid5x5 *support,
                                             const worldgen::HaloQueryFn *halo)
{
  (void)halo;
  const auto &sg = resolveSupport(support);
  const auto &spec = worldgen::featureSpec(worldgen::FeatureFamily::MatureDarkOak);
  if (!sg.at(0, 0).compatibleWith(spec.support) || !sg.at(0, 0).canSeatWithin(spec.minY, 0))
    return 0;

  const uint32_t h = treeHash(worldX, worldZ, m_seed + 680) ^ hash;
  const int height = 9 + static_cast<int>(h % 5u); // 9-13

  if (!validateTwoByTwoTrunk(data, halo, x, base, z, sg, spec.minY, height, height, DARK_OAK_LOG))
    return 0;

  auto tryWood = [&](int px, int py, int pz) -> bool {
    if (!canOccupyStructural(data, halo, px, py, pz, DARK_OAK_LOG, worldgen::VoxelReplacePolicy::DryWood))
      return false;
    setVoxelWithPolicy(data, px, py, pz, DARK_OAK_LOG, worldgen::VoxelReplacePolicy::DryWood);
    return true;
  };

  for (int dz = 0; dz <= 1; ++dz)
    for (int dx = 0; dx <= 1; ++dx)
    {
      const int startY = seatedStartY(sg.at(dx, dz), spec.minY);
      for (int y = startY; y < height; ++y)
        tryWood(x + dx, base + y, z + dz);
    }

  constexpr int kKnees[4][2] = {{-1, 0}, {2, 1}, {0, -1}, {1, 2}};
  for (int i = 0; i < 4; ++i)
  {
    const auto &cell = sg.at(kKnees[i][0], kKnees[i][1]);
    if (!cell.compatibleWith(spec.support) || !cell.canSeatWithin(spec.minY, 0))
      continue;
    const int startY = seatedStartY(cell, spec.minY);
    for (int y = startY; y <= 1; ++y)
      if (!tryWood(x + kKnees[i][0], base + y, z + kKnees[i][1]))
        break;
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
          setVoxelWithPolicy(data, x + cx + dx, base + cy + dy, z + cz + dz, DARK_OAK_LEAVES, worldgen::VoxelReplacePolicy::Leaves);
          if (dy == -1 && dx * dx + dz * dz >= (r - 1) * (r - 1) &&
              ((treeHash(worldX + cx + dx, worldZ + cz + dz, m_seed + 681) >> 2) & 3u) == 0u)
            setVoxelWithPolicy(data, x + cx + dx, base + cy - 2, z + cz + dz, DARK_OAK_LEAVES, worldgen::VoxelReplacePolicy::Leaves);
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
    int lastX = cx, lastY = cy, lastZ = cz;
    bool placedAny = false;
    bool ok = true;
    for (int k = 1; k <= 3 && ok; ++k)
    {
      const int targetY = height - 3 + (n & 1) + k / 2;
      while (cy < targetY)
      {
        ++cy;
        if (!tryWood(x + cx, base + cy, z + cz)) { ok = false; break; }
        lastX = cx; lastY = cy; lastZ = cz;
        placedAny = true;
      }
      if (ok)
      {
        cx += dir[0];
        cz += dir[1];
        if (!tryWood(x + cx, base + cy, z + cz))
          ok = false;
        else
        {
          lastX = cx; lastY = cy; lastZ = cz;
          placedAny = true;
        }
      }
    }
    if (placedAny)
      broodingPad(lastX, lastY + 1, lastZ, 3);
  }
  return height + 4;
}

// ============================================================================
// CHERRY (Leaning sculptural trunk + layered flat blossom clouds with petals)
// ============================================================================
int TerrainGenerator::placeCherryTree(const ChunkGenerationTarget &chunkData, int localX, int localZ,
                                      int baseY, int worldX, int worldZ,
                                      worldgen::TreeAgeClass age, const worldgen::SupportGrid5x5 *support,
                                      const worldgen::HaloQueryFn *halo)
{
  (void)halo;
  const auto &sg = resolveSupport(support);
  const auto &spec = worldgen::featureSpec(worldgen::FeatureFamily::Cherry);
  if (!sg.at(0, 0).compatibleWith(spec.support) || !sg.at(0, 0).canSeatWithin(spec.minY, 0))
    return 0;

  const uint32_t h = treeHash(worldX, worldZ, m_seed + 520);
  int trunkHeight = 5 + static_cast<int>(h % 4u); // 5-8
  if (age == worldgen::TreeAgeClass::Young)
    trunkHeight = 4 + static_cast<int>(h & 1u); // 4-5
  else if (age == worldgen::TreeAgeClass::Tall)
    trunkHeight = 7 + static_cast<int>(h & 1u); // 7-8

  constexpr int kDirs[4][2] = {{1, 0}, {-1, 0}, {0, 1}, {0, -1}};
  const auto &lean = kDirs[(h >> 8) & 3u];

  auto tryWood = [&](int px, int py, int pz) -> bool {
    if (!canOccupyStructural(chunkData, halo, px, py, pz, CHERRY_LOG, worldgen::VoxelReplacePolicy::DryWood))
      return false;
    setVoxelWithPolicy(chunkData, px, py, pz, TextureType::CHERRY_LOG, worldgen::VoxelReplacePolicy::DryWood);
    return true;
  };

  const int startY = seatedStartY(sg.at(0, 0), spec.minY);
  {
    int chkX = localX, chkZ = localZ;
    for (int y = startY; y < trunkHeight; ++y)
    {
      if (y == trunkHeight / 2)
      {
        if (!canOccupyStructural(chunkData, halo, localX, baseY + y, localZ, CHERRY_LOG, worldgen::VoxelReplacePolicy::DryWood))
          return 0;
        chkX = localX + lean[0];
        chkZ = localZ + lean[1];
      }
      if (!canOccupyStructural(chunkData, halo, chkX, baseY + y, chkZ, CHERRY_LOG, worldgen::VoxelReplacePolicy::DryWood))
        return 0;
    }
  }
  int tipX = localX;
  int tipZ = localZ;
  for (int y = startY; y < trunkHeight; ++y)
  {
    if (y == trunkHeight / 2)
    {
      tryWood(localX, baseY + y, localZ);
      tipX = localX + lean[0];
      tipZ = localZ + lean[1];
    }
    tryWood(tipX, baseY + y, tipZ);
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
        setVoxelWithPolicy(chunkData, tipX + dx, topY + layer, tipZ + dz, TextureType::CHERRY_LEAVES, worldgen::VoxelReplacePolicy::Leaves);
        if (layer == -1 && dx * dx + dz * dz >= (radius - 1) * (radius - 1) &&
            ((treeHash(worldX + ox, worldZ + oz, m_seed + 525) >> 4) & 3u) == 0u)
          setVoxelWithPolicy(chunkData, tipX + dx, topY - 2, tipZ + dz, TextureType::CHERRY_LEAVES, worldgen::VoxelReplacePolicy::Leaves);
      }
    }
  }
  return trunkHeight + 3;
}

int TerrainGenerator::placeMatureCherryTree(const ChunkGenerationTarget &data, int x, int z,
                                            int base, int worldX, int worldZ,
                                            uint32_t hash, const worldgen::SupportGrid5x5 *support,
                                            const worldgen::HaloQueryFn *halo)
{
  (void)halo;
  const auto &sg = resolveSupport(support);
  const auto &spec = worldgen::featureSpec(worldgen::FeatureFamily::MatureCherry);
  if (!sg.at(0, 0).compatibleWith(spec.support) || !sg.at(0, 0).canSeatWithin(spec.minY, 0))
    return 0;

  const uint32_t h = treeHash(worldX, worldZ, m_seed + 690) ^ hash;
  const int height = 8 + static_cast<int>(h % 5u); // 8-12

  const int startY = seatedStartY(sg.at(0, 0), spec.minY);
  if (!validateVerticalTrunk(data, halo, x, base, z, startY, height, CHERRY_LOG, worldgen::VoxelReplacePolicy::DryWood))
    return 0;

  auto tryWood = [&](int px, int py, int pz) -> bool {
    if (!canOccupyStructural(data, halo, px, py, pz, CHERRY_LOG, worldgen::VoxelReplacePolicy::DryWood))
      return false;
    setVoxelWithPolicy(data, px, py, pz, CHERRY_LOG, worldgen::VoxelReplacePolicy::DryWood);
    return true;
  };

  for (int y = startY; y < height; ++y)
    tryWood(x, base + y, z);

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
          setVoxelWithPolicy(data, x + ox, base + cy + dy, z + oz, CHERRY_LEAVES, worldgen::VoxelReplacePolicy::Leaves);
          if (dy == -1 && dx * dx + dz * dz >= (r - 1) * (r - 1) &&
              ((treeHash(worldX + ox, worldZ + oz, m_seed + 691) >> 2) & 3u) == 0u)
            setVoxelWithPolicy(data, x + ox, base + cy - 2, z + oz, CHERRY_LEAVES, worldgen::VoxelReplacePolicy::Leaves);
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
    int lastX = cx, lastY = cy, lastZ = cz;
    bool placedAny = false;
    bool ok = true;
    for (int k = 1; k <= 3 && ok; ++k)
    {
      const int targetY = height - 4 + n + k / 2;
      while (cy < targetY)
      {
        ++cy;
        if (!tryWood(x + cx, base + cy, z + cz)) { ok = false; break; }
        lastX = cx; lastY = cy; lastZ = cz;
        placedAny = true;
      }
      if (ok)
      {
        cx += dir[0];
        cz += dir[1];
        if (!tryWood(x + cx, base + cy, z + cz))
          ok = false;
        else
        {
          lastX = cx; lastY = cy; lastZ = cz;
          placedAny = true;
        }
      }
    }
    if (placedAny)
      blossomCloud(lastX, lastY + 1, lastZ, 3);
  }
  return height + 3;
}

// ============================================================================
// ACACIA (6-connected leaning trunk + flat umbrella; MatureAcacia Y-forked)
// ============================================================================
int TerrainGenerator::placeAcaciaTree(const ChunkGenerationTarget &chunkData, int localX, int localZ,
                                      int baseY, int worldX, int worldZ,
                                      worldgen::TreeAgeClass age, const worldgen::SupportGrid5x5 *support,
                                      const worldgen::HaloQueryFn *halo)
{
  (void)halo;
  const auto &sg = resolveSupport(support);
  const auto &spec = worldgen::featureSpec(worldgen::FeatureFamily::Acacia);
  if (!sg.at(0, 0).compatibleWith(spec.support) || !sg.at(0, 0).canSeatWithin(spec.minY, 0))
    return 0;

  const uint32_t h = treeHash(worldX, worldZ, m_seed + 450);
  int trunkHeight = 5 + static_cast<int>(h % 3u); // 5-7
  if (age == worldgen::TreeAgeClass::Young)
    trunkHeight = 4 + static_cast<int>(h & 1u); // 4-5
  else if (age == worldgen::TreeAgeClass::Tall)
    trunkHeight = 7 + static_cast<int>(h & 1u); // 7-8

  const int leanX = static_cast<int>((h >> 2) & 1u) * (((h >> 3) & 1u) ? 1 : -1);
  const int leanZ = static_cast<int>((h >> 4) & 1u) * (((h >> 5) & 1u) ? 1 : -1);
  const int canopyRadius = (age == worldgen::TreeAgeClass::Young) ? 3 : (3 + static_cast<int>((h >> 6) & 1u));

  auto tryWood = [&](int px, int py, int pz) -> bool {
    if (!canOccupyStructural(chunkData, halo, px, py, pz, ACACIA_LOG, worldgen::VoxelReplacePolicy::DryWood))
      return false;
    setVoxelWithPolicy(chunkData, px, py, pz, TextureType::ACACIA_LOG, worldgen::VoxelReplacePolicy::DryWood);
    return true;
  };

  const int startY = seatedStartY(sg.at(0, 0), spec.minY);
  const int bendY = trunkHeight / 2;
  {
    int chkX = localX, chkZ = localZ;
    for (int y = startY; y < trunkHeight; ++y)
    {
      if (y == bendY && (leanX != 0 || leanZ != 0))
      {
        if (!canOccupyStructural(chunkData, halo, chkX, baseY + y, chkZ, ACACIA_LOG, worldgen::VoxelReplacePolicy::DryWood))
          return 0;
        if (leanX != 0)
        {
          chkX += leanX;
          if (!canOccupyStructural(chunkData, halo, chkX, baseY + y, chkZ, ACACIA_LOG, worldgen::VoxelReplacePolicy::DryWood))
            return 0;
        }
        if (leanZ != 0)
        {
          chkZ += leanZ;
          if (!canOccupyStructural(chunkData, halo, chkX, baseY + y, chkZ, ACACIA_LOG, worldgen::VoxelReplacePolicy::DryWood))
            return 0;
        }
        continue;
      }
      if (!canOccupyStructural(chunkData, halo, chkX, baseY + y, chkZ, ACACIA_LOG, worldgen::VoxelReplacePolicy::DryWood))
        return 0;
    }
  }
  int tipX = localX;
  int tipZ = localZ;
  for (int y = startY; y < trunkHeight; ++y)
  {
    if (y == bendY && (leanX != 0 || leanZ != 0))
    {
      tryWood(tipX, baseY + y, tipZ);
      if (leanX != 0)
      {
        tipX += leanX;
        tryWood(tipX, baseY + y, tipZ);
      }
      if (leanZ != 0)
      {
        tipZ += leanZ;
        tryWood(tipX, baseY + y, tipZ);
      }
      continue;
    }
    tryWood(tipX, baseY + y, tipZ);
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
        setVoxelWithPolicy(chunkData, tipX + dx, ly, tipZ + dz, TextureType::ACACIA_LEAVES, worldgen::VoxelReplacePolicy::Leaves);
      }
    }
  }
  return trunkHeight + 2;
}

int TerrainGenerator::placeMatureAcaciaTree(const ChunkGenerationTarget &data, int x, int z,
                                            int base, int worldX, int worldZ,
                                            uint32_t hash, const worldgen::SupportGrid5x5 *support,
                                            const worldgen::HaloQueryFn *halo)
{
  (void)halo;
  const auto &sg = resolveSupport(support);
  const auto &spec = worldgen::featureSpec(worldgen::FeatureFamily::MatureAcacia);
  if (!sg.at(0, 0).compatibleWith(spec.support) || !sg.at(0, 0).canSeatWithin(spec.minY, 0))
    return 0;

  const uint32_t h = treeHash(worldX, worldZ, m_seed + 700) ^ hash;
  const int forkY = 4 + static_cast<int>(h % 3u); // 4-6

  const int startY = seatedStartY(sg.at(0, 0), spec.minY);
  if (!validateVerticalTrunk(data, halo, x, base, z, startY, forkY + 1, ACACIA_LOG, worldgen::VoxelReplacePolicy::DryWood))
    return 0;

  auto tryWood = [&](int px, int py, int pz) -> bool {
    if (!canOccupyStructural(data, halo, px, py, pz, ACACIA_LOG, worldgen::VoxelReplacePolicy::DryWood))
      return false;
    setVoxelWithPolicy(data, px, py, pz, ACACIA_LOG, worldgen::VoxelReplacePolicy::DryWood);
    return true;
  };

  for (int y = startY; y <= forkY; ++y)
    tryWood(x, base + y, z);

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
          setVoxelWithPolicy(data, x + ox, base + cy + dy, z + oz, ACACIA_LEAVES, worldgen::VoxelReplacePolicy::Leaves);
        }
    }
  };

  constexpr int kDirs[4][2] = {{1, 0}, {-1, 0}, {0, 1}, {0, -1}};
  const int d0 = static_cast<int>((h >> 4) & 3u);
  const int limbs = 2 + static_cast<int>((h >> 8) & 1u);
  int nominalMaxTop = forkY + 1;
  bool anyLimb = false;
  for (int n = 0; n < limbs; ++n)
  {
    const auto &dir = kDirs[(d0 + n * (limbs == 2 ? 2 : 1)) & 3];
    const int limbRise = 4 + n + static_cast<int>((h >> (10 + n * 2)) % 3u);
    nominalMaxTop = std::max(nominalMaxTop, forkY + limbRise + 2);
    int lx = 0, lz = 0;
    int ly = forkY;
    int lastX = lx, lastY = ly, lastZ = lz;
    bool placedAny = false;
    bool ok = true;
    for (int step = 1; step <= limbRise && ok; ++step)
    {
      ++ly;
      if (!tryWood(x + lx, base + ly, z + lz)) { ok = false; break; }
      lastX = lx; lastY = ly; lastZ = lz;
      placedAny = true;
      if (step <= 3)
      {
        lx += dir[0];
        lz += dir[1];
        if (!tryWood(x + lx, base + ly, z + lz))
          ok = false;
        else
        {
          lastX = lx; lastY = ly; lastZ = lz;
        }
      }
    }
    if (placedAny)
    {
      umbrella(lastX, lastY + 1, lastZ, (n == 0) ? 4 : 3);
      anyLimb = true;
    }
  }
  if (!anyLimb)
    umbrella(0, forkY + 1, 0, 3);
  return nominalMaxTop + 1;
}

// ============================================================================
// JUNGLE (Tall prop-rooted rainforest tree + MatureJungle emergent giant)
// ============================================================================
int TerrainGenerator::placeJungleTree(const ChunkGenerationTarget &chunkData, int localX, int localZ,
                                      int baseY, int worldX, int worldZ,
                                      worldgen::TreeAgeClass age, const worldgen::SupportGrid5x5 *support,
                                      const worldgen::HaloQueryFn *halo)
{
  (void)halo;
  const auto &sg = resolveSupport(support);
  const auto &spec = worldgen::featureSpec(worldgen::FeatureFamily::Jungle);
  if (!sg.at(0, 0).compatibleWith(spec.support) || !sg.at(0, 0).canSeatWithin(spec.minY, 0))
    return 0;

  const uint32_t h = treeHash(worldX, worldZ, m_seed + 400);
  int trunkHeight = 10 + static_cast<int>(h % 5u); // 10-14
  if (age == worldgen::TreeAgeClass::Young)
    trunkHeight = 8 + static_cast<int>(h % 3u); // 8-10
  else if (age == worldgen::TreeAgeClass::Tall)
    trunkHeight = 13 + static_cast<int>(h % 4u); // 13-16

  const int canopyRadius = (age == worldgen::TreeAgeClass::Young) ? 3 : (3 + static_cast<int>((h >> 4) & 1u));
  const bool hasPropRoots = (age != worldgen::TreeAgeClass::Young) && (((h >> 5) & 3u) != 0u);

  const int startY = seatedStartY(sg.at(0, 0), spec.minY);
  if (!validateVerticalTrunk(chunkData, halo, localX, baseY, localZ, startY, trunkHeight,
                             TextureType::JUNGLE_LOG, worldgen::VoxelReplacePolicy::DryWood))
    return 0;

  for (int y = startY; y < trunkHeight; ++y)
    setVoxelWithPolicy(chunkData, localX, baseY + y, localZ, TextureType::JUNGLE_LOG, worldgen::VoxelReplacePolicy::DryWood);

  if (hasPropRoots)
  {
    constexpr int offsets[4][2] = {{1, 0}, {-1, 0}, {0, 1}, {0, -1}};
    const int rootHeight = 2 + static_cast<int>((h >> 7) & 1u);
    for (const auto &off : offsets)
    {
      const auto &cell = sg.at(off[0], off[1]);
      if (!cell.compatibleWith(spec.support) || !cell.canSeatWithin(spec.minY, 0))
        continue;
      const int rStart = seatedStartY(cell, spec.minY);
      for (int ry = rStart; ry < rootHeight; ++ry)
      {
        if (!canOccupyStructural(chunkData, halo, localX + off[0], baseY + ry, localZ + off[1],
                                 TextureType::JUNGLE_LOG, worldgen::VoxelReplacePolicy::DryWood))
          break;
        setVoxelWithPolicy(chunkData, localX + off[0], baseY + ry, localZ + off[1], TextureType::JUNGLE_LOG, worldgen::VoxelReplacePolicy::DryWood);
      }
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
        setVoxelWithPolicy(chunkData, localX + dx, ly, localZ + dz, TextureType::JUNGLE_LEAVES, worldgen::VoxelReplacePolicy::Leaves);
      }
    }
  }
  return trunkHeight + 2;
}

int TerrainGenerator::placeMatureJungleTree(const ChunkGenerationTarget &data, int x, int z,
                                            int base, int worldX, int worldZ,
                                            uint32_t hash, const worldgen::SupportGrid5x5 *support,
                                            const worldgen::HaloQueryFn *halo)
{
  (void)halo;
  const auto &sg = resolveSupport(support);
  const auto &spec = worldgen::featureSpec(worldgen::FeatureFamily::MatureJungle);
  if (!sg.at(0, 0).compatibleWith(spec.support) || !sg.at(0, 0).canSeatWithin(spec.minY, 0))
    return 0;

  const uint32_t h = treeHash(worldX, worldZ, m_seed + 710) ^ hash;
  const int height = 19 + static_cast<int>(h % 8u); // 19-26

  if (!validateTwoByTwoTrunk(data, halo, x, base, z, sg, spec.minY, height, height, JUNGLE_LOG))
    return 0;

  auto tryWood = [&](int px, int py, int pz) -> bool {
    if (!canOccupyStructural(data, halo, px, py, pz, JUNGLE_LOG, worldgen::VoxelReplacePolicy::DryWood))
      return false;
    setVoxelWithPolicy(data, px, py, pz, JUNGLE_LOG, worldgen::VoxelReplacePolicy::DryWood);
    return true;
  };

  for (int dz = 0; dz <= 1; ++dz)
    for (int dx = 0; dx <= 1; ++dx)
    {
      const int startY = seatedStartY(sg.at(dx, dz), spec.minY);
      for (int y = startY; y < height; ++y)
        tryWood(x + dx, base + y, z + dz);
    }

  constexpr int kButtress[4][2] = {{-1, 0}, {2, 1}, {0, -1}, {1, 2}};
  for (int i = 0; i < 4; ++i)
  {
    const int bx = kButtress[i][0];
    const int bz = kButtress[i][1];
    const auto &cell = sg.at(bx, bz);
    if (!cell.compatibleWith(spec.support) || !cell.canSeatWithin(spec.minY, 0))
      continue;
    const int startY = seatedStartY(cell, spec.minY);
    const int bHeight = 3 + static_cast<int>((h >> (i * 2)) & 1u);
    for (int y = startY; y < bHeight; ++y)
      if (!tryWood(x + bx, base + y, z + bz))
        break;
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
          setVoxelWithPolicy(data, x + ox, base + cy + dy, z + oz, JUNGLE_LEAVES, worldgen::VoxelReplacePolicy::Leaves);
        }
    }
  };

  emergentDisc(0, height + 1, 0, 4);
  constexpr int kDirs[4][2] = {{1, 0}, {-1, 0}, {0, 1}, {0, -1}};
  int nominalMaxTop = height + 2;
  for (int n = 0; n < 4; ++n)
  {
    const auto &dir = kDirs[(n + static_cast<int>(h >> 8)) & 3];
    int cx = (dir[0] > 0) ? 1 : 0;
    int cz = (dir[1] > 0) ? 1 : 0;
    const int reach = 3 + static_cast<int>((h >> (12 + n)) & 1u);
    const int baseBy = height - 4 + (n % 3);
    nominalMaxTop = std::max(nominalMaxTop, baseBy + reach / 2 + 2);
    int cy = baseBy;
    int lastX = cx, lastY = cy, lastZ = cz;
    bool placedAny = false;
    bool ok = true;
    for (int k = 1; k <= reach && ok; ++k)
    {
      const int targetY = baseBy + k / 2;
      while (cy < targetY)
      {
        ++cy;
        if (!tryWood(x + cx, base + cy, z + cz)) { ok = false; break; }
        lastX = cx; lastY = cy; lastZ = cz;
        placedAny = true;
      }
      if (ok)
      {
        cx += dir[0];
        cz += dir[1];
        if (!tryWood(x + cx, base + cy, z + cz))
          ok = false;
        else
        {
          lastX = cx; lastY = cy; lastZ = cz;
          placedAny = true;
        }
      }
    }
    if (placedAny)
      emergentDisc(lastX, lastY + 1, lastZ, 3);
  }
  return nominalMaxTop + 1;
}

// ============================================================================
// MANGROVE (Shared MangroveRootPlan + verified bed grounding)
// ============================================================================
int TerrainGenerator::placeMangroveTree(const ChunkGenerationTarget &chunkData, int localX, int localZ,
                                        int baseY, int worldX, int worldZ,
                                        worldgen::TreeAgeClass age, const worldgen::SupportGrid5x5 *support,
                                        const worldgen::HaloQueryFn *halo)
{
  (void)halo;
  const auto &sg = resolveSupport(support);
  const auto &spec = worldgen::featureSpec(worldgen::FeatureFamily::Mangrove);
  const auto &centerCell = sg.at(0, 0);
  if (!centerCell.compatibleWith(spec.support) || !centerCell.canSeatWithin(spec.minY, 0))
    return 0;

  const auto plan = worldgen::planMangroveRoots(false, worldX, worldZ, m_seed, 0u, sg, localX, localZ, baseY, halo);
  if (plan.validCardinalCount < 2)
    return 0;

  const uint32_t h = treeHash(worldX, worldZ, m_seed + 580);
  int trunkHeight = 6 + static_cast<int>(h % 4u); // 6-9
  if (age == worldgen::TreeAgeClass::Young)
    trunkHeight = 5 + static_cast<int>(h & 1u); // 5-6
  else if (age == worldgen::TreeAgeClass::Tall)
    trunkHeight = 8 + static_cast<int>(h % 3u); // 8-10

  const int centerStart = seatedStartY(centerCell, spec.minY);
  if (!validateVerticalTrunk(chunkData, halo, localX, baseY, localZ, centerStart, 0,
                             TextureType::MANGROVE_ROOTS, worldgen::VoxelReplacePolicy::MangroveWood) ||
      !validateVerticalTrunk(chunkData, halo, localX, baseY, localZ, std::max(0, centerStart), trunkHeight,
                             TextureType::MANGROVE_LOG, worldgen::VoxelReplacePolicy::MangroveWood))
    return 0;

  auto putRoot = [&](int px, int py, int pz) {
    setVoxelWithPolicy(chunkData, px, py, pz, TextureType::MANGROVE_ROOTS, worldgen::VoxelReplacePolicy::MangroveWood);
  };
  auto putLog = [&](int px, int py, int pz) {
    setVoxelWithPolicy(chunkData, px, py, pz, TextureType::MANGROVE_LOG, worldgen::VoxelReplacePolicy::MangroveWood);
  };

  for (int y = centerStart; y < 0; ++y)
    putRoot(localX, baseY + y, localZ);

  for (int y = std::max(0, centerStart); y < trunkHeight; ++y)
    putLog(localX, baseY + y, localZ);

  for (size_t i = 0; i < plan.count; ++i)
  {
    const auto &r = plan.roots[i];
    putRoot(localX + r.dx, baseY + r.archY, localZ + r.dz);
    if (r.rx != r.dx || r.rz != r.dz)
      putRoot(localX + r.rx, baseY + r.archY, localZ + r.rz);
    for (int y = r.archY - 1; y >= r.groundStartY; --y)
      putRoot(localX + r.rx, baseY + y, localZ + r.rz);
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
        setVoxelWithPolicy(chunkData, localX + dx, ly, localZ + dz, TextureType::MANGROVE_LEAVES, worldgen::VoxelReplacePolicy::Leaves);
      }
    }
  }
  return trunkHeight + 3;
}

int TerrainGenerator::placeMatureMangroveTree(const ChunkGenerationTarget &data, int x, int z,
                                              int base, int worldX, int worldZ,
                                              uint32_t hash, const worldgen::SupportGrid5x5 *support,
                                              const worldgen::HaloQueryFn *halo)
{
  (void)halo;
  const auto &sg = resolveSupport(support);
  const auto &spec = worldgen::featureSpec(worldgen::FeatureFamily::MatureMangrove);
  const auto &centerCell = sg.at(0, 0);
  if (!centerCell.compatibleWith(spec.support) || !centerCell.canSeatWithin(spec.minY, 0))
    return 0;

  const auto plan = worldgen::planMangroveRoots(true, worldX, worldZ, m_seed, hash, sg, x, z, base, halo);
  if (plan.validCardinalCount < 2)
    return 0;

  const uint32_t h = treeHash(worldX, worldZ, m_seed + 720) ^ hash;
  const int height = 9 + static_cast<int>(h % 5u); // 9-13

  const int centerStart = seatedStartY(centerCell, spec.minY);
  if (!validateVerticalTrunk(data, halo, x, base, z, centerStart, 0,
                             MANGROVE_ROOTS, worldgen::VoxelReplacePolicy::MangroveWood) ||
      !validateVerticalTrunk(data, halo, x, base, z, std::max(0, centerStart), height,
                             MANGROVE_LOG, worldgen::VoxelReplacePolicy::MangroveWood))
    return 0;

  auto putRoot = [&](int px, int py, int pz) {
    setVoxelWithPolicy(data, px, py, pz, MANGROVE_ROOTS, worldgen::VoxelReplacePolicy::MangroveWood);
  };
  auto tryLog = [&](int px, int py, int pz) -> bool {
    if (!canOccupyStructural(data, halo, px, py, pz, MANGROVE_LOG, worldgen::VoxelReplacePolicy::MangroveWood))
      return false;
    setVoxelWithPolicy(data, px, py, pz, MANGROVE_LOG, worldgen::VoxelReplacePolicy::MangroveWood);
    return true;
  };

  for (int y = centerStart; y < 0; ++y)
    putRoot(x, base + y, z);

  for (int y = std::max(0, centerStart); y < height; ++y)
    tryLog(x, base + y, z);

  for (size_t i = 0; i < plan.count; ++i)
  {
    const auto &r = plan.roots[i];
    if (r.isDiag)
    {
      putRoot(x + r.dx, base + r.archY, z);
      putRoot(x + r.dx, base + r.archY, z + r.dz);
    }
    else
    {
      putRoot(x + r.dx, base + r.archY, z + r.dz);
      if (r.rx != r.dx || r.rz != r.dz)
        putRoot(x + r.rx, base + r.archY, z + r.rz);
    }
    for (int y = r.archY - 1; y >= r.groundStartY; --y)
      putRoot(x + r.rx, base + y, z + r.rz);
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
          setVoxelWithPolicy(data, x + ox, base + cy + dy, z + oz, MANGROVE_LEAVES, worldgen::VoxelReplacePolicy::Leaves);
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
    int lastX = cx, lastY = cy, lastZ = cz;
    bool placedAny = false;
    bool ok = true;
    for (int k = 1; k <= 3 && ok; ++k)
    {
      const int targetY = height - 4 + n + k / 2;
      while (cy < targetY)
      {
        ++cy;
        if (!tryLog(x + cx, base + cy, z + cz)) { ok = false; break; }
        lastX = cx; lastY = cy; lastZ = cz;
        placedAny = true;
      }
      if (ok)
      {
        cx += dir[0];
        cz += dir[1];
        if (!tryLog(x + cx, base + cy, z + cz))
          ok = false;
        else
        {
          lastX = cx; lastY = cy; lastZ = cz;
          placedAny = true;
        }
      }
    }
    if (placedAny)
      canopyPad(lastX, lastY + 1, lastZ, 3);
  }
  return height + 3;
}

// ============================================================================
// PALM / BAMBOO / GIANT MUSHROOM / ICE SPIKE
// ============================================================================
int TerrainGenerator::placePalmTree(const ChunkGenerationTarget &chunkData, int localX, int localZ,
                                    int baseY, int worldX, int worldZ,
                                    const worldgen::SupportGrid5x5 *support,
                                    const worldgen::HaloQueryFn *halo)
{
  (void)halo;
  const auto &sg = resolveSupport(support);
  const auto &spec = worldgen::featureSpec(worldgen::FeatureFamily::Palm);
  if (!sg.at(0, 0).compatibleWith(spec.support) || !sg.at(0, 0).canSeatWithin(spec.minY, 0))
    return 0;

  const uint32_t h = treeHash(worldX, worldZ, m_seed + 560);
  const int trunkHeight = 7 + static_cast<int>(h % 5u); // 7-11
  static constexpr int kDirections[4][2] = {{1, 0}, {-1, 0}, {0, 1}, {0, -1}};
  const int *direction = kDirections[(h >> 8) & 3u];

  auto tryWood = [&](int px, int py, int pz) -> bool {
    if (!canOccupyStructural(chunkData, halo, px, py, pz, JUNGLE_LOG, worldgen::VoxelReplacePolicy::DryWood))
      return false;
    setVoxelWithPolicy(chunkData, px, py, pz, TextureType::JUNGLE_LOG, worldgen::VoxelReplacePolicy::DryWood);
    return true;
  };

  const int startY = seatedStartY(sg.at(0, 0), spec.minY);
  const int bend1 = trunkHeight / 3;
  const int bend2 = (trunkHeight * 2) / 3;
  {
    int chkX = localX, chkZ = localZ;
    for (int y = startY; y < trunkHeight; ++y)
    {
      if (y == bend1 || y == bend2)
      {
        if (!canOccupyStructural(chunkData, halo, chkX, baseY + y, chkZ, JUNGLE_LOG, worldgen::VoxelReplacePolicy::DryWood))
          return 0;
        chkX += direction[0];
        chkZ += direction[1];
      }
      if (!canOccupyStructural(chunkData, halo, chkX, baseY + y, chkZ, JUNGLE_LOG, worldgen::VoxelReplacePolicy::DryWood))
        return 0;
    }
  }
  int tipX = localX;
  int tipZ = localZ;
  for (int y = startY; y < trunkHeight; ++y)
  {
    if (y == bend1 || y == bend2)
    {
      tryWood(tipX, baseY + y, tipZ);
      tipX += direction[0];
      tipZ += direction[1];
    }
    tryWood(tipX, baseY + y, tipZ);
  }

  const int topY = baseY + trunkHeight;
  setVoxelWithPolicy(chunkData, tipX, topY, tipZ, TextureType::JUNGLE_LEAVES, worldgen::VoxelReplacePolicy::Leaves);
  for (const auto &arm : kDirections)
  {
    for (int step = 1; step <= 3; ++step)
    {
      const int drop = (step == 3) ? 1 : 0;
      const int ox = (tipX - localX) + arm[0] * step;
      const int oz = (tipZ - localZ) + arm[1] * step;
      if (std::abs(ox) <= 5 && std::abs(oz) <= 5)
        setVoxelWithPolicy(chunkData, tipX + arm[0] * step, topY - drop,
                           tipZ + arm[1] * step, TextureType::JUNGLE_LEAVES, worldgen::VoxelReplacePolicy::Leaves);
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
        setVoxelWithPolicy(chunkData, tipX + arm[0] * step, topY - drop,
                           tipZ + arm[1] * step, TextureType::JUNGLE_LEAVES, worldgen::VoxelReplacePolicy::Leaves);
    }
  }
  return trunkHeight + 1;
}

int TerrainGenerator::placeBamboo(const ChunkGenerationTarget &chunkData, int localX, int localZ,
                                  int baseY, int worldX, int worldZ,
                                  const worldgen::SupportGrid5x5 *support,
                                  const worldgen::HaloQueryFn *halo)
{
  (void)halo;
  const auto &sg = resolveSupport(support);
  const auto &spec = worldgen::featureSpec(worldgen::FeatureFamily::Bamboo);
  if (!sg.at(0, 0).compatibleWith(spec.support) || !sg.at(0, 0).canSeatWithin(spec.minY, 0))
    return 0;

  const uint32_t h = treeHash(worldX, worldZ, m_seed + 600);
  const int height = 7 + static_cast<int>(h % 9u); // 7-15 (max offset +14 <= 15)
  if (!validateVerticalTrunk(chunkData, halo, localX, baseY, localZ, 0, height,
                             AIR, worldgen::VoxelReplacePolicy::DryWood))
    return 0;

  for (int y = 0; y < height; ++y)
  {
    const TextureType type = (y + 1 == height) ? TextureType::BAMBOO_BLOCK
                                               : TextureType::BAMBOO_STALK;
    setVoxelWithPolicy(chunkData, localX, baseY + y, localZ, type, worldgen::VoxelReplacePolicy::DryWood);
  }
  if (((h >> 12) & 1u) != 0u)
  {
    static constexpr int kOff[4][2] = {{1, 0}, {-1, 0}, {0, 1}, {0, -1}};
    const auto &off = kOff[(h >> 14) & 3u];
    const auto &nbCell = sg.at(off[0], off[1]);
    if (nbCell.valid() &&
        nbCell.compatibleWith(worldgen::SupportPolicy::DrySoil) &&
        nbCell.deltaY == -1)
    {
      const int subH = 5 + static_cast<int>((h >> 16) % 7u); // 5-11
      for (int y = 0; y < subH; ++y)
      {
        if (!canOccupyStructural(chunkData, halo, localX + off[0], baseY + y, localZ + off[1],
                                 AIR, worldgen::VoxelReplacePolicy::DryWood))
          break;
        const TextureType type = (y + 1 == subH) ? TextureType::BAMBOO_BLOCK
                                                 : TextureType::BAMBOO_STALK;
        setVoxelWithPolicy(chunkData, localX + off[0], baseY + y, localZ + off[1], type, worldgen::VoxelReplacePolicy::DryWood);
      }
    }
  }
  return height;
}

int TerrainGenerator::placeGiantMushroom(const ChunkGenerationTarget &chunkData, int localX,
                                         int localZ, int baseY, int worldX, int worldZ,
                                         const worldgen::SupportGrid5x5 *support,
                                         const worldgen::HaloQueryFn *halo)
{
  (void)halo;
  const auto &sg = resolveSupport(support);
  const auto &spec = worldgen::featureSpec(worldgen::FeatureFamily::GiantMushroom);
  if (!sg.at(0, 0).compatibleWith(spec.support) || !sg.at(0, 0).canSeatWithin(spec.minY, 0))
    return 0;

  const uint32_t h = treeHash(worldX, worldZ, m_seed + 620);
  const int stemHeight = 5 + static_cast<int>(h % 5u); // 5-9
  const int nominalHeight = stemHeight + 2;
  const bool red = ((h >> 8) & 1u) == 0u;
  const TextureType cap = red ? TextureType::RED_MUSHROOM_BLOCK
                              : TextureType::BROWN_MUSHROOM_BLOCK;

  const int startY = seatedStartY(sg.at(0, 0), spec.minY);
  const int topY = baseY + stemHeight;
  // Pre-validate full stem + cap center/apex BEFORE mutating any voxel (P2-01, P2-02, P2-03).
  if (!validateVerticalTrunk(chunkData, halo, localX, baseY, localZ, startY, stemHeight,
                             AIR, worldgen::VoxelReplacePolicy::DryWood) ||
      !canOccupyStructural(chunkData, halo, localX, topY, localZ, AIR, worldgen::VoxelReplacePolicy::MushroomCap) ||
      !canOccupyStructural(chunkData, halo, localX, topY + 1, localZ, AIR, worldgen::VoxelReplacePolicy::MushroomCap))
    return 0;

  for (int y = startY; y < stemHeight; ++y)
    setVoxelWithPolicy(chunkData, localX, baseY + y, localZ, TextureType::MUSHROOM_STEM, worldgen::VoxelReplacePolicy::DryWood);
  setVoxelWithPolicy(chunkData, localX, topY, localZ, cap, worldgen::VoxelReplacePolicy::MushroomCap);

  const int radius = red ? 3 : 4;
  for (int dx = -radius; dx <= radius; ++dx)
  {
    for (int dz = -radius; dz <= radius; ++dz)
    {
      if (dx == 0 && dz == 0)
        continue;
      if (dx * dx + dz * dz > radius * radius + 1)
        continue;
      const int edge = std::max(std::abs(dx), std::abs(dz));
      const int ly = topY - (red && edge >= radius - 1 ? 1 : (edge == radius ? 1 : 0));
      if (!halo || halo->available(localX + dx, ly, localZ + dz, worldgen::VoxelReplacePolicy::MushroomCap))
        setVoxelWithPolicy(chunkData, localX + dx, ly, localZ + dz, cap, worldgen::VoxelReplacePolicy::MushroomCap);
    }
  }
  setVoxelWithPolicy(chunkData, localX, topY + 1, localZ, cap, worldgen::VoxelReplacePolicy::MushroomCap);
  return nominalHeight;
}

int TerrainGenerator::placeIceSpike(const ChunkGenerationTarget &chunkData, int localX, int localZ,
                                    int baseY, int worldX, int worldZ,
                                    const worldgen::SupportGrid5x5 *support,
                                    const worldgen::HaloQueryFn *halo)
{
  (void)halo;
  const auto &sg = support ? *support : worldgen::SupportGrid5x5::flatGlacial(-1);
  const auto &spec = worldgen::featureSpec(worldgen::FeatureFamily::IceSpike);
  if (!sg.at(0, 0).compatibleWith(spec.support) || !sg.at(0, 0).canSeatWithin(spec.minY, 0))
    return 0;

  const uint32_t h = treeHash(worldX, worldZ, m_seed + 600);
  const int height = 8 + static_cast<int>(h % 18u); // 8-25 tall (max offset +24 <= 25)
  bool thick = ((h >> 4) & 7u) == 0u;
  const bool blueCore = ((h >> 8) & 15u) == 0u;

  // Pre-compute continuous unobstructed center spine height across the full halo (P2-01, P2-02, P2-03).
  int effectiveHeight = 0;
  for (int y = 0; y < height; ++y)
  {
    if (!canOccupyStructural(chunkData, halo, localX, baseY + y, localZ, AIR, worldgen::VoxelReplacePolicy::IceSpike))
      break;
    ++effectiveHeight;
  }
  if (effectiveHeight == 0)
    return 0;

  // Validate peripheral columns for thick variants: require >= 2 compatible seated cardinals.
  if (thick)
  {
    int validCards = 0;
    constexpr int kCard[4][2] = {{1, 0}, {-1, 0}, {0, 1}, {0, -1}};
    for (const auto &d : kCard)
    {
      const auto &c = sg.at(d[0], d[1]);
      if (c.compatibleWith(spec.support) && c.canSeatWithin(spec.minY, 0))
        ++validCards;
    }
    if (validCards < 2)
      thick = false;
  }

  // Track ground-up continuity per peripheral 3x3 column (indices (dz+1)*3 + (dx+1)).
  bool centerBlocked = false;
  bool skirtBlocked[9]{};
  for (int y = 0; y < effectiveHeight; ++y)
  {
    const float t = static_cast<float>(y) / static_cast<float>(std::max(1, height - 1));
    const int radius = (thick && t < 0.35f) ? 1 : 0;

    TextureType iceType = TextureType::PACKED_ICE;
    if (blueCore && y < height / 3)
      iceType = TextureType::BLUE_ICE;

    if (!centerBlocked)
      centerBlocked = !setVoxelWithPolicy(chunkData, localX, baseY + y, localZ, iceType, worldgen::VoxelReplacePolicy::IceSpike);

    if (radius > 0)
    {
      for (int dx = -radius; dx <= radius; ++dx)
      {
        for (int dz = -radius; dz <= radius; ++dz)
        {
          if (dx == 0 && dz == 0)
            continue;
          if (std::abs(dx) + std::abs(dz) > radius + 1)
            continue;
          const int colSlot = (dz + 1) * 3 + (dx + 1);
          if (skirtBlocked[colSlot])
            continue;
          const auto &c = sg.at(dx, dz);
          if (!c.compatibleWith(spec.support) || !c.canSeatWithin(spec.minY, 0))
          {
            skirtBlocked[colSlot] = true;
            continue;
          }
          const int cStart = seatedStartY(c, spec.minY);
          if (y == 0 && cStart < 0)
          {
            for (int sy = cStart; sy < 0; ++sy)
            {
              if (!canOccupyStructural(chunkData, halo, localX + dx, baseY + sy, localZ + dz, AIR, worldgen::VoxelReplacePolicy::IceSpike))
              {
                skirtBlocked[colSlot] = true;
                break;
              }
              if (!setVoxelWithPolicy(chunkData, localX + dx, baseY + sy, localZ + dz, iceType, worldgen::VoxelReplacePolicy::IceSpike))
              {
                skirtBlocked[colSlot] = true;
                break;
              }
            }
          }
          if (!skirtBlocked[colSlot] && y >= cStart)
          {
            if (!canOccupyStructural(chunkData, halo, localX + dx, baseY + y, localZ + dz, AIR, worldgen::VoxelReplacePolicy::IceSpike))
              skirtBlocked[colSlot] = true;
            else
              skirtBlocked[colSlot] = !setVoxelWithPolicy(chunkData, localX + dx, baseY + y, localZ + dz, iceType, worldgen::VoxelReplacePolicy::IceSpike);
          }
        }
      }
    }
  }
  return height;
}


// The foundation and every dependent write share one XZ column, hence
// clipping never splits a decision. A refused top terminates just this column.
void TerrainGenerator::placeBoulder(const ChunkGenerationTarget &data, int x, int y, int z,
                                    TextureType rock, int radius, const worldgen::SupportGrid5x5 &grid)
{
  using P = worldgen::VoxelReplacePolicy;
  const auto policy = worldgen::featureSpec(worldgen::FeatureFamily::Boulder).support;
  if (!grid.at(0, 0).compatibleWith(policy)) return;
  if (data.attemptRecorder) data.attemptRecorder->begin(worldgen::FeatureFamily::Boulder, x, y, z);
  for (int dz = -radius; dz <= radius; ++dz)
    for (int dx = -radius; dx <= radius; ++dx)
    {
      const auto &cell = grid.at(dx, dz);
      if (dx * dx + dz * dz > radius * radius + 1 || !cell.compatibleWith(policy)) continue;
      const int px = x + dx, pz = z + dz, base = y + cell.deltaY;
      // Out-of-shell proposals still reach the bounds recorder. Their
      // result is never used by another column.
      const bool visible = px >= -1 && px <= CHUNK_SIZE && pz >= -1 && pz <= CHUNK_SIZE;
      if (visible)
      {
        const auto ground = featureVoxel(data, px, base, pz);
        if (!worldgen::isSolidBoulderFoundation(ground)) continue;
        if (worldgen::canReplaceVoxel(ground, P::BoulderBase))
          setVoxelWithPolicy(data, px, base, pz, rock, P::BoulderBase);
      }
      if (setVoxelWithPolicy(data, px, base + 1, pz, rock, P::BoulderTop) && dx == 0 && dz == 0)
        setVoxelWithPolicy(data, px, base + 2, pz, rock, P::BoulderTop);
    }
}
