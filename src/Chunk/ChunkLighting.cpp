// Chunk implementation - lighting: light sampling, the chunk-wide sky/block
// light field, light-cache packing and the neighbor light halo (issue #181 split).
#include "Chunk.hpp"
#include "ChunkMeshScratch.hpp"
#include <Chunk/ChunkMeshResult.hpp>
#include <Renderer/Lighting.hpp>
#include <Renderer/MinecraftTextures.hpp>
#include <Core/WorkloadTelemetry.hpp>

#include <algorithm>
#include <array>
#include <cassert>
#include <cstring>
#include <type_traits>

void Chunk::releaseLightStorage()
{
  if (m_lightStorage && m_lightPool)
  {
    m_lightPool->release(m_lightStorage);
    m_lightStorage = nullptr;
  }
}

void Chunk::attachLightStorage(ChunkLightStorage *storage)
{
  if (!storage)
    return;
  if (m_lightStorage)
    releaseLightStorage();
  m_lightStorage = storage;
}

uint16_t Chunk::sampleLightRaw(int x, int y, int z) const
{
  if (!m_lightStorage || x < 0 || x >= static_cast<int>(CHUNK_SIZE) ||
      y < 0 || y >= static_cast<int>(CHUNK_HEIGHT) ||
      z < 0 || z >= static_cast<int>(CHUNK_SIZE))
    return 0;
  const size_t vi = static_cast<size_t>(x + CHUNK_SIZE * (y + CHUNK_HEIGHT * z));
  return m_lightStorage->voxels[vi];
}

lighting::LocalVoxelLight Chunk::sampleLight(int x, int y, int z) const
{
  return lighting::unpackLocalVoxelLight(sampleLightRaw(x, y, z));
}

void Chunk::packLightField(ChunkLightStorage &out) const
{
  for (int z = 0; z < CHUNK_SIZE; ++z)
    for (int y = 0; y < CHUNK_HEIGHT; ++y)
      for (int x = 0; x < CHUNK_SIZE; ++x)
      {
        const size_t vi = static_cast<size_t>(x + CHUNK_SIZE * (y + CHUNK_HEIGHT * z));
        const size_t li = ChunkLightHalo::hidx(x, y, z);
        out.voxels[vi] = lighting::packVoxelLight(
            chunk_detail::s_skyLight[li], chunk_detail::s_blockLightR[li],
            chunk_detail::s_blockLightG[li], chunk_detail::s_blockLightB[li]);
      }
}

void Chunk::populateLightStorage(MeshBuildResult &out)
{
  out.lightPool = m_lightPool;
  if (!out.lightStorage && m_lightPool)
    out.lightStorage = m_lightPool->acquire();
  if (out.lightStorage)
  {
    packLightField(*out.lightStorage);
    out.lightCacheAction = LightCacheAction::Replace;
  }
  else
  {
    out.lightCacheAction = LightCacheAction::Clear;
  }
}

void Chunk::buildLightCache(ChunkLightStorage &out)
{
  // LightCache telemetry family (issue #173 review): a cache-only build
  // never reports into mesh.skylight / mesh.blocklight / mesh.build.
  telemetry::MeshSample meshSample(telemetry::Skylight, telemetry::LightCacheFamily);
  computeLightField(meshSample);
  packLightField(out);
}

// Fill the 15-voxel light halo from a capture of four sides and four
// diagonals. Missing or unreadable neighbors contribute AIR: open columns
// for skylight and no block-light emitters. Arrival and edit events dirty
// meshes whose captures can change. Center cells are not written - the light
// field reads them from the chunk.
//
// Runs on the mesh/light worker (issue #599). There is no bulk reset: every
// ring cell is written exactly once below (neighbor bytes or AIR), making a
// resetToAir() memset redundant.
void fillLightHalo(ChunkLightHalo &halo, const LightHaloSnapshot &snapshot)
{
  halo.emissives.clear();
  // Copy one rectangle of the ring from `src`: halo columns
  // [hxFrom, hxFrom+cols) x halo rows [hzFrom, hzFrom+rows) map to source
  // coordinates starting at (sxFrom, szFrom). The copy walks each halo z row
  // upward, so consecutive writes are one kExtent apart instead of a full
  // z plane; `cols` is a compile-time constant so the 15/16-byte row moves
  // inline. The source tests then run in (y, row, column) order, which fixes
  // the emissive list order.
  auto copyRegion = [&](const VoxelSnapshot &src, int hxFrom, int hzFrom, auto cols, int rows,
                        uint32_t sxFrom, uint32_t szFrom)
  {
    constexpr size_t kCols = decltype(cols)::value;
    constexpr int kSection = WorldChunk::kOccupancySectionSize;
    static_assert(sizeof(Voxel) == 1);
    const Voxel *data = src.data();
    // The occupancy captured with the voxels skips reads and source tests for
    // empty slices, but pooled ring bytes are always overwritten (AIR != 0).
    const uint16_t occupied = src.occupiedSections();
    const auto haloRow = [&](int y, int rr) {
      return static_cast<size_t>(hxFrom) +
             static_cast<size_t>(ChunkLightHalo::kExtent) *
                 (static_cast<size_t>(y) + static_cast<size_t>(CHUNK_HEIGHT) * static_cast<size_t>(hzFrom + rr));
    };
    const auto sourceRow = [&](int y, int rr) {
      return data + (static_cast<size_t>(y) * CHUNK_SIZE + szFrom + static_cast<size_t>(rr)) * CHUNK_SIZE + sxFrom;
    };
    for (int rr = 0; rr < rows; ++rr)
      for (int section = 0; section < WorldChunk::kOccupancySections; ++section)
      {
        const int first = section * kSection;
        uint8_t *out = halo.voxels.data() + haloRow(first, rr);
        if ((occupied & (1u << section)) == 0)
        {
          for (int y = 0; y < kSection; ++y, out += ChunkLightHalo::kExtent)
            std::memset(out, static_cast<uint8_t>(AIR), kCols);
          continue;
        }
        const Voxel *in = sourceRow(first, rr);
        for (int y = 0; y < kSection; ++y, out += ChunkLightHalo::kExtent, in += CHUNK_SIZE * CHUNK_SIZE)
          std::memcpy(out, in, kCols);
      }
    for (int section = 0; section < WorldChunk::kOccupancySections; ++section)
    {
      if ((occupied & (1u << section)) == 0)
        continue;
      for (int y = section * kSection; y < (section + 1) * kSection; ++y)
        for (int rr = 0; rr < rows; ++rr)
        {
          const Voxel *row = sourceRow(y, rr);
          for (size_t c = 0; c < kCols; ++c)
            if (lighting::kIsBlockLightSourceTable[row[c].type])
              halo.emissives.push_back({static_cast<uint32_t>(haloRow(y, rr) + c),
                                        lighting::blockLightEmissionRGB4(row[c].type)});
        }
    }
  };
  constexpr int kR = ChunkLightHalo::kRadius;
  constexpr std::integral_constant<int, kR> kRing{};
  constexpr std::integral_constant<int, CHUNK_SIZE> kFull{};
  // Region table: raw halo column/row starts (hx = x+kR, hz = z+kR), sizes,
  // and the source chunk coordinates the rectangle maps from.
  //   sides: 15-deep slab x a full 16-wide chunk row/column
  //   corners: 15x15 squares (the diagonal chunks' near corner)
  copyRegion(snapshot.neighbors[0], 0, kR, kRing, CHUNK_SIZE, 1, 0);
  copyRegion(snapshot.neighbors[1], kR + CHUNK_SIZE, kR, kRing, CHUNK_SIZE, 0, 0);
  copyRegion(snapshot.neighbors[2], kR, 0, kFull, kR, 0, 1);
  copyRegion(snapshot.neighbors[3], kR, kR + CHUNK_SIZE, kFull, kR, 0, 0);
  copyRegion(snapshot.neighbors[4], 0, 0, kRing, kR, 1, 1);
  copyRegion(snapshot.neighbors[5], kR + CHUNK_SIZE, 0, kRing, kR, 0, 1);
  copyRegion(snapshot.neighbors[6], 0, kR + CHUNK_SIZE, kRing, kR, 1, 0);
  copyRegion(snapshot.neighbors[7], kR + CHUNK_SIZE, kR + CHUNK_SIZE, kRing, kR, 0, 0);
}

void fillLightHaloFromNeighbors(ChunkLightHalo &halo, const Chunk *center,
                                const Chunk *west, const Chunk *east,
                                const Chunk *south, const Chunk *north,
                                const Chunk *southWest, const Chunk *southEast,
                                const Chunk *northWest, const Chunk *northEast)
{
  (void)center;
  // Readability is the voxel-backing contract ONLY (state != UNLOADED):
  // in-transit covers mesh jobs too, and a chunk being meshed has stable,
  // fully readable voxels (edits targeting it are deferred). Skipping it
  // would blank the halo whenever two neighbors are dispatched in the same
  // batch - the second snapshot would treat the first as AIR and publish a
  // permanent seam no invalidation would ever catch (issue #141 review
  // round 3).
  const Chunk *neighbors[] = {west, east, south, north, southWest, southEast, northWest, northEast};
  LightHaloSnapshot snapshot;
  for (size_t i = 0; i < snapshot.neighbors.size(); ++i)
    if (const WorldChunk *record = neighbors[i] ? neighbors[i]->worldChunk() : nullptr)
      snapshot.neighbors[i] = record->snapshotVoxels();
  fillLightHalo(halo, snapshot);
}

void Chunk::computeLightField(telemetry::MeshSample &meshSample)
{
  auto &workspace = chunk_detail::s_meshWorkspace;
  auto &skyLight = chunk_detail::s_skyLight;
  auto &blockLightR = chunk_detail::s_blockLightR;
  auto &blockLightG = chunk_detail::s_blockLightG;
  auto &blockLightB = chunk_detail::s_blockLightB;
  if (skyLight.size() != ChunkLightHalo::kVolume)
    skyLight.assign(ChunkLightHalo::kVolume, 0);
  // Block light lives on the halo domain (center + 15-voxel ring) so it
  // crosses chunk borders (issue #141 review fix); with no halo attached
  // the ring stays zero and the historical in-chunk-only behavior holds.
  const ChunkLightHalo *halo = m_lightHalo;
  const int lo = halo ? -ChunkLightHalo::kRadius : 0;
  const int hi = halo ? CHUNK_SIZE + ChunkLightHalo::kRadius
                      : static_cast<int>(CHUNK_SIZE);
  if (blockLightR.size() != ChunkLightHalo::kVolume ||
      blockLightG.size() != ChunkLightHalo::kVolume ||
      blockLightB.size() != ChunkLightHalo::kVolume)
  {
    blockLightR.assign(ChunkLightHalo::kVolume, 0);
    blockLightG.assign(ChunkLightHalo::kVolume, 0);
    blockLightB.assign(ChunkLightHalo::kVolume, 0);
    chunk_detail::s_blockLightDirty = false;
  }
  else if (chunk_detail::s_blockLightDirty)
  {
    // Clear only the exact bounding box dirtied by the previous build (issue #502).
    const int minX = chunk_detail::s_blockLightMinX;
    const int maxX = chunk_detail::s_blockLightMaxX;
    const int minY = chunk_detail::s_blockLightMinY;
    const int maxY = chunk_detail::s_blockLightMaxY;
    const int minZ = chunk_detail::s_blockLightMinZ;
    const int maxZ = chunk_detail::s_blockLightMaxZ;
    if (minX <= maxX && minY <= maxY && minZ <= maxZ)
    {
      const size_t spanX = static_cast<size_t>(maxX - minX + 1);
      for (int z = minZ; z <= maxZ; ++z)
      {
        for (int y = minY; y <= maxY; ++y)
        {
          const size_t base = ChunkLightHalo::hidx(minX, y, z);
          std::fill_n(blockLightR.data() + base, spanX, uint8_t{0});
          std::fill_n(blockLightG.data() + base, spanX, uint8_t{0});
          std::fill_n(blockLightB.data() + base, spanX, uint8_t{0});
        }
      }
    }
    chunk_detail::s_blockLightDirty = false;
  }
  {
    auto lightIdx = [](int x, int y, int z) -> size_t {
      return ChunkLightHalo::hidx(x, y, z);
    };
    auto isAirLike = [&](int x, int y, int z) -> bool {
      if (x >= 0 && x < CHUNK_SIZE && z >= 0 && z < CHUNK_SIZE &&
          y >= 0 && y < CHUNK_HEIGHT)
        return blockTransmitsSkyLight(static_cast<TextureType>(getVoxel(x, y, z).type));
      if (!halo || y < 0 || y >= CHUNK_HEIGHT)
        return true;
      return blockTransmitsSkyLight(static_cast<TextureType>(halo->voxelAt(x, y, z)));
    };

    auto skyOpen = [&](int x, int y, int z) {
      if (halo)
        return isAirLike(x, y, z);
      // Standalone builds may have only a face shell. Missing borders
      // and its unpopulated diagonals must not seed shafts of daylight.
      const bool outsideX = x < 0 || x >= CHUNK_SIZE;
      const bool outsideZ = z < 0 || z >= CHUNK_SIZE;
      if ((outsideX && outsideZ) || !hasBorderStorage())
        return isAirLike(std::clamp(x, 0, CHUNK_SIZE - 1), y, std::clamp(z, 0, CHUNK_SIZE - 1));
      return blockTransmitsSkyLight(sampleForMeshing(x, y, z));
    };
    const int skyLo = halo ? lo : -1;
    const int skyHi = halo ? hi : static_cast<int>(CHUNK_SIZE) + 1;
    constexpr int extent = ChunkLightHalo::kExtent;
    std::array<int, extent * extent> firstLit;
    auto columnIndex = [](int x, int z) {
      return (x + ChunkLightHalo::kRadius) + extent * (z + ChunkLightHalo::kRadius);
    };
    // Direct skylight descends at full strength to the first blocker.
    // Resolve the backing per column so the ray has no per-voxel bounds
    // or center/halo checks along its sunlit stretch. Zero only the blocked
    // lower portion of the column instead of clearing the full 46x46x256
    // scratch plane upfront (issue #502).
    auto castSkyColumn = [&](int x, int z, auto openAt) {
      int y = CHUNK_HEIGHT - 1;
      for (; y >= 0; --y)
      {
        const size_t i = lightIdx(x, y, z);
        if (!openAt(y, i))
          break;
        skyLight[i] = 15;
      }
      firstLit[columnIndex(x, z)] = y + 1;
      for (; y >= 0; --y)
        skyLight[lightIdx(x, y, z)] = 0;
    };
    const VoxelStorage *storage = worldChunk() ? worldChunk()->voxelStorage() : nullptr;
    const Voxel *center = storage ? storage->data() : nullptr;
    for (int z = skyLo; z < skyHi; ++z)
      for (int x = skyLo; x < skyHi; ++x)
      {
        const bool inside = x >= 0 && x < CHUNK_SIZE && z >= 0 && z < CHUNK_SIZE;
        if (inside && center)
        {
          const Voxel *column = center + x + z * CHUNK_SIZE;
          castSkyColumn(x, z, [column](int y, size_t) {
            return blockTransmitsSkyLight(column[y * CHUNK_SIZE * CHUNK_SIZE].getTextureType());
          });
        }
        else if (!inside && halo)
        {
          castSkyColumn(x, z, [halo](int, size_t i) {
            return blockTransmitsSkyLight(static_cast<TextureType>(halo->voxels[i]));
          });
        }
        else
        {
          castSkyColumn(x, z, [&](int y, size_t) { return skyOpen(x, y, z); });
        }
      }

    // Seed only the dark side of the direct-light frontier. Enqueuing the
    // entire sunlit volume would make the flood visit mostly full-sky air.
    auto &skyQ = workspace.skyQ;
    skyQ.clear();
    for (int z = skyLo; z < skyHi; ++z)
      for (int x = skyLo; x < skyHi; ++x)
      {
        const int col = columnIndex(x, z);
        const int top = firstLit[col];
        int bottom = top;
        if (x > skyLo) bottom = std::min(bottom, firstLit[col - 1]);
        if (x + 1 < skyHi) bottom = std::min(bottom, firstLit[col + 1]);
        if (z > skyLo) bottom = std::min(bottom, firstLit[col - extent]);
        if (z + 1 < skyHi) bottom = std::min(bottom, firstLit[col + extent]);
        // The first blocker also receives light from the cell above it.
        if (top > 0 && top < CHUNK_HEIGHT)
          bottom = std::min(bottom, top - 1);
        for (int y = bottom; y < top; ++y)
        {
          skyLight[lightIdx(x, y, z)] = 14;
          if (skyOpen(x, y, z))
            skyQ.emplace_back(x, y, z);
        }
      }

    // Flood indirect skylight with one level of attenuation per step.
    // Solids receive light for face sampling and stop further propagation.
    const int skyDirs[6][3] = {{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}};
    for (size_t head = 0; head < skyQ.size(); ++head)
    {
      const glm::ivec3 p = skyQ[head];
      const uint8_t cur = skyLight[lightIdx(p.x, p.y, p.z)];
      if (cur <= 1)
        continue;
      const uint8_t next = static_cast<uint8_t>(cur - 1);
      for (const auto &d : skyDirs)
      {
        const int nx = p.x + d[0], ny = p.y + d[1], nz = p.z + d[2];
        if (nx < skyLo || nx >= skyHi || ny < 0 || ny >= CHUNK_HEIGHT || nz < skyLo || nz >= skyHi)
          continue;
        const size_t i = lightIdx(nx, ny, nz);
        if (skyLight[i] < next)
        {
          skyLight[i] = next;
          if (skyOpen(nx, ny, nz))
            skyQ.emplace_back(nx, ny, nz);
        }
      }
    }

    meshSample.next(telemetry::Blocklight);
    // Seed block light from emissive solids into neighboring air (issue #141):
    // each source carries its own RGB emission, colored per block type. With
    // a halo attached, ring sources seed too and the domain bounds extend
    // beyond the chunk so light crosses borders (review fix).
    auto &queue = workspace.blockQ;
    queue.clear();
    int dirtyMinX = ChunkLightHalo::kExtent;
    int dirtyMaxX = -ChunkLightHalo::kExtent;
    int dirtyMinY = CHUNK_HEIGHT;
    int dirtyMaxY = -1;
    int dirtyMinZ = ChunkLightHalo::kExtent;
    int dirtyMaxZ = -ChunkLightHalo::kExtent;
    auto markDirty = [&](int x, int y, int z)
    {
      if (x < dirtyMinX) dirtyMinX = x;
      if (x > dirtyMaxX) dirtyMaxX = x;
      if (y < dirtyMinY) dirtyMinY = y;
      if (y > dirtyMaxY) dirtyMaxY = y;
      if (z < dirtyMinZ) dirtyMinZ = z;
      if (z > dirtyMaxZ) dirtyMaxZ = z;
    };
    auto seedCell = [&](int x, int y, int z, uint8_t emR, uint8_t emG, uint8_t emB, bool mayPropagate)
    {
      const size_t i = lightIdx(x, y, z);
      bool improved = false;
      // Overlap policy: per-channel max (see propagation below).
      if (blockLightR[i] < emR) { blockLightR[i] = emR; improved = true; }
      if (blockLightG[i] < emG) { blockLightG[i] = emG; improved = true; }
      if (blockLightB[i] < emB) { blockLightB[i] = emB; improved = true; }
      if (improved)
      {
        markDirty(x, y, z);
        if (mayPropagate && isAirLike(x, y, z))
          queue.emplace_back(x, y, z);
      }
    };
    auto seedSource = [&](int x, int y, int z, uint16_t em)
    {
      if (em == 0)
        return;
      uint8_t emR = 0, emG = 0, emB = 0;
      lighting::unpackBlockLightRGB4(em, emR, emG, emB);
      // Seed emitter cell at full strength for face sampling without enqueueing
      // solid emitters for propagation (issue #485).
      seedCell(x, y, z, emR, emG, emB, false);
      // Attenuate once for the 6 direct neighbors so the first step is not free,
      // and enqueue only air-like neighbors so light never leaks through a
      // 1-block solid wall while solid faces still sample adjacent light.
      const uint8_t nextR = static_cast<uint8_t>(emR > 1u ? emR - 1u : 0u);
      const uint8_t nextG = static_cast<uint8_t>(emG > 1u ? emG - 1u : 0u);
      const uint8_t nextB = static_cast<uint8_t>(emB > 1u ? emB - 1u : 0u);
      if ((nextR | nextG | nextB) == 0u)
        return;
      const int dirs[6][3] = {{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}};
      for (auto &d : dirs)
      {
        const int nx = x + d[0], ny = y + d[1], nz = z + d[2];
        if (nx < lo || nx >= hi || nz < lo || nz >= hi || ny < 0 || ny >= CHUNK_HEIGHT)
          continue;
        seedCell(nx, ny, nz, nextR, nextG, nextB, true);
      }
    };
    // Keep source order z/y/x, including across section boundaries. Only
    // published records have authoritative occupancy. Standalone builds that
    // have storage but no published state retain the exhaustive scan; a
    // missing backing is all AIR. Halo sources are independent of this mask.
    if (center)
    {
      const uint16_t occupied = isVoxelBackingReadable() ? occupiedSectionMask() : kAllSectionMask;
      for (int z = 0; z < CHUNK_SIZE; ++z)
        for (int section = 0; section < kOccupancySections; ++section)
        {
          if ((occupied & (1u << section)) == 0)
            continue;
          const int first = section * kOccupancySectionSize;
          for (int y = first; y < first + kOccupancySectionSize; ++y)
          {
            const Voxel *row = center + (y * CHUNK_SIZE + z) * CHUNK_SIZE;
            for (int x = 0; x < CHUNK_SIZE; ++x)
              if (lighting::isBlockLightSource(row[x].type))
                seedSource(x, y, z, lighting::blockLightEmissionRGB4(row[x].type));
          }
        }
    }
    if (halo)
    {
      for (const ChunkLightHalo::Emissive &e : halo->emissives)
      {
        const uint32_t rest = e.hidx / ChunkLightHalo::kExtent;
        const int x = static_cast<int>(e.hidx % ChunkLightHalo::kExtent) - ChunkLightHalo::kRadius;
        const int z = static_cast<int>(rest / CHUNK_HEIGHT) - ChunkLightHalo::kRadius;
        const int y = static_cast<int>(rest % CHUNK_HEIGHT);
        seedSource(x, y, z, e.emRGB4);
      }
    }

    // Propagate block light (coarse BFS, attenuation 1 per channel per step)
    // over [lo, hi) x [0, CHUNK_HEIGHT) x [lo, hi). Overlapping sources
    // combine by per-channel max (issue #141) — the plane-wise max matches
    // lighting::maxBlockLightRGB4. Max is commutative/associative, so the
    // settled field is independent of traversal order and equals the
    // per-source attenuation fixed point.
    size_t head = 0;
    const int dirs[6][3] = {{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}};
    while (head < queue.size())
    {
      const glm::ivec3 p = queue[head++];
      const size_t pi = lightIdx(p.x, p.y, p.z);
      const uint8_t curR = blockLightR[pi];
      const uint8_t curG = blockLightG[pi];
      const uint8_t curB = blockLightB[pi];
      if ((curR | curG | curB) <= 1u)
        continue;
      const uint8_t nextR = static_cast<uint8_t>(curR > 1u ? curR - 1u : 0u);
      const uint8_t nextG = static_cast<uint8_t>(curG > 1u ? curG - 1u : 0u);
      const uint8_t nextB = static_cast<uint8_t>(curB > 1u ? curB - 1u : 0u);
      for (auto &d : dirs)
      {
        const int nx = p.x + d[0], ny = p.y + d[1], nz = p.z + d[2];
        if (nx < lo || nx >= hi || nz < lo || nz >= hi || ny < 0 || ny >= CHUNK_HEIGHT)
          continue;
        // Propagate through air-like; allow into solids so faces pick up light
        const size_t i = lightIdx(nx, ny, nz);
        bool improved = false;
        if (blockLightR[i] < nextR) { blockLightR[i] = nextR; improved = true; }
        if (blockLightG[i] < nextG) { blockLightG[i] = nextG; improved = true; }
        if (blockLightB[i] < nextB) { blockLightB[i] = nextB; improved = true; }
        if (improved)
        {
          markDirty(nx, ny, nz);
          if (isAirLike(nx, ny, nz))
            queue.emplace_back(nx, ny, nz);
        }
      }
    }
    if (dirtyMinX <= dirtyMaxX && dirtyMinY <= dirtyMaxY && dirtyMinZ <= dirtyMaxZ)
    {
      chunk_detail::s_blockLightDirty = true;
      chunk_detail::s_blockLightMinX = dirtyMinX;
      chunk_detail::s_blockLightMaxX = dirtyMaxX;
      chunk_detail::s_blockLightMinY = dirtyMinY;
      chunk_detail::s_blockLightMaxY = dirtyMaxY;
      chunk_detail::s_blockLightMinZ = dirtyMinZ;
      chunk_detail::s_blockLightMaxZ = dirtyMaxZ;
    }
  }
}
