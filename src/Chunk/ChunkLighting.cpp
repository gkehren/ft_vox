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

// Snapshot the 15-voxel light halo around `center` from four sides and
// four diagonals. Missing or unreadable neighbors contribute AIR: open
// columns for skylight and no block-light emitters. Arrival and edit
// events dirty meshes whose snapshots can change. A neighbor in transit
// for a MESH job is read normally - its voxels
// are stable (edits are deferred) and skipping it would blank the halo
// whenever two neighbors are dispatched in the same batch. Center cells
// stay AIR in the snapshot - the light field reads them from the chunk.
//
// Performance note (issue #141 review round 2, P2): this runs on the main
// thread inside the mesh-dispatch critical section, so both the source
// reads and the halo writes walk contiguous rows (y outermost - the voxel
// layout is y-major) and the emissive test is a table lookup. There is no
// bulk reset: every ring cell is written exactly once below (neighbor
// bytes or AIR), making a resetToAir() memset redundant.
void fillLightHaloFromNeighbors(ChunkLightHalo &halo, const Chunk *center,
                                const Chunk *west, const Chunk *east,
                                const Chunk *south, const Chunk *north,
                                const Chunk *southWest, const Chunk *southEast,
                                const Chunk *northWest, const Chunk *northEast)
{
  (void)center;
  halo.emissives.clear();
  // Copy one rectangle of the ring from `src`: halo columns
  // [hxFrom, hxFrom+cols) x halo rows [hzFrom, hzFrom+rows) map to source
  // coordinates starting at (sxFrom, szFrom), row-major. Loop order is
  // y -> row -> column so both the source reads and the halo writes walk
  // contiguous bytes (both layouts are x-contiguous).
  //
  // Readability is the voxel-backing contract ONLY (state != UNLOADED):
  // in-transit covers mesh jobs too, and a chunk being meshed has stable,
  // fully readable voxels (edits targeting it are deferred). Skipping it
  // would blank the halo whenever two neighbors are dispatched in the same
  // batch - the second snapshot would treat the first as AIR and publish a
  // permanent seam no invalidation would ever catch (issue #141 review
  // round 3).
  auto copyRegion = [&](const Chunk *src, int hxFrom, int hzFrom, int cols, int rows,
                        uint32_t sxFrom, uint32_t szFrom)
  {
    // Resolve the neighbor's voxel backing ONCE per region (issue #219). The
    // pre-split fill read Chunk::getVoxel() per ring cell; after the CPU/render
    // split that forwards Chunk -> WorldChunk with a null check and a fresh
    // y*256 + z*16 + x index on every call (~476K cells per dispatch). Hoisting
    // the row base pointer removes that per-cell handle indirection and index
    // recompute from the main-thread dispatch critical section while producing
    // a byte-identical snapshot: a readable neighbor contributes its stored
    // voxels, a missing/unreadable one (or one whose backing is not allocated)
    // contributes AIR, exactly as the per-cell accessor did.
    const WorldChunk *record = src ? src->worldChunk() : nullptr;
    const VoxelStorage *storage =
        (record && src->isVoxelBackingReadable()) ? record->voxelStorage() : nullptr;
    const Voxel *data = storage ? storage->data() : nullptr;
    for (uint32_t y = 0; y < CHUNK_HEIGHT; ++y)
    {
      const size_t hy = static_cast<size_t>(y) * ChunkLightHalo::kExtent;
      // Generation/replication recount these sections before publication;
      // edits maintain them incrementally. Skip reads and source tests for
      // empty slices, but always overwrite pooled ring bytes (AIR != 0).
      if (!data || record->sectionNonAir()[y / WorldChunk::kOccupancySectionSize] == 0)
      {
        for (int rr = 0; rr < rows; ++rr)
        {
          const size_t h = static_cast<size_t>(hxFrom) + hy +
                           static_cast<size_t>(CHUNK_HEIGHT * ChunkLightHalo::kExtent) *
                               static_cast<size_t>(hzFrom + rr);
          std::fill_n(halo.voxels.begin() + h, cols, static_cast<uint8_t>(AIR));
        }
        continue;
      }
      const size_t srcYBase = static_cast<size_t>(y) * CHUNK_SIZE * CHUNK_SIZE;
      for (int rr = 0; rr < rows; ++rr)
      {
        size_t h = static_cast<size_t>(hxFrom) + hy +
                   static_cast<size_t>(CHUNK_HEIGHT * ChunkLightHalo::kExtent) *
                       static_cast<size_t>(hzFrom + rr);
        // One row base per (y, neighbor row): the inner loop walks contiguous
        // source bytes and contiguous halo bytes (both x-contiguous).
        const Voxel *row =
            data + srcYBase + static_cast<size_t>(szFrom + rr) * CHUNK_SIZE + sxFrom;
        for (int c = 0; c < cols; ++c, ++h)
        {
          const uint8_t t = row[c].type;
          halo.voxels[h] = t;
          if (lighting::kIsBlockLightSourceTable[t])
            halo.emissives.push_back(
                {static_cast<uint32_t>(h), lighting::blockLightEmissionRGB4(t)});
        }
      }
    }
  };
  constexpr int kR = ChunkLightHalo::kRadius;
  // Region table: raw halo column/row starts (hx = x+kR, hz = z+kR), sizes,
  // and the source chunk coordinates the rectangle maps from.
  //   sides: 15-deep slab x a full 16-wide chunk row/column
  //   corners: 15x15 squares (the diagonal chunks' near corner)
  copyRegion(west, 0, kR, kR, CHUNK_SIZE, 1, 0);
  copyRegion(east, kR + CHUNK_SIZE, kR, kR, CHUNK_SIZE, 0, 0);
  copyRegion(south, kR, 0, CHUNK_SIZE, kR, 0, 1);
  copyRegion(north, kR, kR + CHUNK_SIZE, CHUNK_SIZE, kR, 0, 0);
  copyRegion(southWest, 0, 0, kR, kR, 1, 1);
  copyRegion(southEast, kR + CHUNK_SIZE, 0, kR, kR, 0, 1);
  copyRegion(northWest, 0, kR + CHUNK_SIZE, kR, kR, 1, 0);
  copyRegion(northEast, kR + CHUNK_SIZE, kR + CHUNK_SIZE, kR, kR, 0, 0);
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
