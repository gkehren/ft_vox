// Chunk implementation - meshing: full/LOD greedy mesh builds and the
// mesh-space voxel sampling helpers (issue #181 split).
#include "Chunk.hpp"
#include "ChunkMeshScratch.hpp"
#include <Chunk/ChunkMeshResult.hpp>
#include <Renderer/Lighting.hpp>
#include <Renderer/MinecraftTextures.hpp>
#include <Renderer/TextureManager.hpp>
#include <Core/WorkloadTelemetry.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <cassert>
#include <cmath>
#include <new>

// Packed ABGR water tint colour shared by the full mesh and LOD mesh generators.
static constexpr uint32_t WATER_COLOR = 0xFF'E6804D;

// Issue #106: per-cell materialization of the greedy mesher's face inputs.
// The classification pass (phase 1) samples the two voxels of a slice cell
// exactly once and packs them with their biome owner colors; the greedy
// width/height expansion (phase 2) then evaluates the merge rules on these
// key fields instead of re-sampling voxels and biome arrays per probe. The
// AO part of the merge rule reads per-slice occluder rows (kFaceAoTable).
//
// The merge semantics require the voxel PAIR, not just the cell's own
// classified face:
//  - a +q face fronts AIR in one cell and a transparent block in the next
//    (stone top over air merges with stone top over water);
//  - a -q face may merge with a cell whose own first-match classification
//    is the opposite face of a different transparent block (a water
//    underside merging across a cell fronting kelp/leaves/ice).
// A single "same face" equality key cannot express those boundaries, so
// each cell stores its raw pair and both owner colors:
//
//   lo: bits 0..7    type at the cell (the -q side voxel, may be a border)
//       bits 8..15   type at cell+q (the +q side voxel, may be a border)
//       bits 16..47  owner color of the cell-side type: biome color of its
//                    column for grass/foliage, the constant water tint for
//                    WATER, 0 otherwise
//       bit  48      a visible face exists on this cell (classified once)
//       bit  49      set when the face is owned by the cell+q voxel (-q)
//   hi: bits 0..31   owner color of the cell+q type (same rules, at its
//                    own column)
//       bits 32..47  open-side light at cell+q (positive face)
//       bits 48..63  open-side light at cell (negative face)
// A merged quad can represent only one packed light value.
inline constexpr uint64_t kFaceKeyHasFace = 1ull << 48;
inline constexpr uint64_t kFaceKeyNegSide = 1ull << 49;
inline uint64_t makeFaceKeyLo(uint8_t typeAtCell, uint8_t typeAtCellQ,
                              uint32_t colorAtCell, uint64_t flags = 0)
{
  return static_cast<uint64_t>(typeAtCell) |
         (static_cast<uint64_t>(typeAtCellQ) << 8) |
         (static_cast<uint64_t>(colorAtCell) << 16) | flags;
}

// Owner-color kind per block type, precomputed once: keeps the per-cell
// classification to a table load instead of a type switch in the hot loop.
enum FaceColorKind : uint8_t { kColorNone, kColorGrass, kColorFoliage, kColorWater };
inline const std::array<uint8_t, 256> &faceColorKindTable()
{
  static const std::array<uint8_t, 256> table = [] {
    std::array<uint8_t, 256> kinds{};
    for (int i = 0; i < 256; ++i)
    {
      const TextureType type = static_cast<TextureType>(i);
      if (type == GRASS_TOP || type == GRASS_SIDE)
        kinds[static_cast<size_t>(i)] = kColorGrass;
      else if (blockIsFoliage(type))
        kinds[static_cast<size_t>(i)] = kColorFoliage;
      else if (type == WATER)
        kinds[static_cast<size_t>(i)] = kColorWater;
    }
    return kinds;
  }();
  return table;
}

// Voxels that darken the corners of the faces around them. AIR is a sentinel
// outside the atlas, so the transparency query alone would call it opaque.
// Small details are transparent to cube faces and never occlude.
inline const std::array<uint8_t, 256> &aoOccluderTable()
{
  static const std::array<uint8_t, 256> table = [] {
    std::array<uint8_t, 256> occludes{};
    for (int i = 0; i < 256; ++i)
    {
      const TextureType type = static_cast<TextureType>(i);
      occludes[static_cast<size_t>(i)] = type != AIR && !blockIsSmallDetail(type) &&
                                         !TextureManager::isTransparent(type);
    }
    return occludes;
  }();
  return table;
}

// Issue #566: the AO of one unit face, two bits per corner in quad vertex
// order (-u-v, +u-v, +u+v, -u+v). The index is the 3x3 occluder neighborhood
// on the open side of the face: bit (du + 1) * 3 + (dv + 1).
inline constexpr uint8_t kFaceAoOpen = 0xFF;
inline constexpr std::array<uint8_t, 512> kFaceAoTable = [] {
  constexpr int corners[4][2] = {{-1, -1}, {1, -1}, {1, 1}, {-1, 1}};
  std::array<uint8_t, 512> table{};
  for (int bits = 0; bits < 512; ++bits)
    for (int i = 0; i < 4; ++i)
    {
      const auto solid = [&](int du, int dv) {
        return (bits >> ((du + 1) * 3 + dv + 1)) & 1;
      };
      const int side1 = solid(corners[i][0], 0);
      const int side2 = solid(0, corners[i][1]);
      const int diagonal = solid(corners[i][0], corners[i][1]);
      const int ao = (side1 && side2) ? 0 : 3 - (side1 + side2 + diagonal);
      table[static_cast<size_t>(bits)] |= static_cast<uint8_t>(ao << (2 * i));
    }
  return table;
}();
inline constexpr uint32_t faceAoCorner(uint8_t faceAo, int corner)
{
  return (faceAo >> (2 * corner)) & 3u;
}
// A run of identical faces interpolates exactly like one stretched face only
// along an axis where the face itself has no gradient.
inline constexpr bool faceAoFlatAlongU(uint8_t ao)
{
  return faceAoCorner(ao, 0) == faceAoCorner(ao, 1) && faceAoCorner(ao, 3) == faceAoCorner(ao, 2);
}
inline constexpr bool faceAoFlatAlongV(uint8_t ao)
{
  return faceAoCorner(ao, 0) == faceAoCorner(ao, 3) && faceAoCorner(ao, 1) == faceAoCorner(ao, 2);
}

// Issue #567: sky light at the corners of one unit face, one byte per corner
// in quad vertex order. Spare bits in each byte let the merge test compare
// four corners at once.
inline constexpr uint32_t packCornerSky(uint32_t c0, uint32_t c1, uint32_t c2, uint32_t c3)
{
  return c0 | (c1 << 8) | (c2 << 16) | (c3 << 24);
}
inline constexpr uint32_t cornerSky(uint32_t corners, int corner)
{
  return (corners >> (8 * corner)) & 0xFFu;
}

void Chunk::buildMesh(MeshBuildResult &out, uint64_t generation, uint64_t revision)
{
  buildMesh(out, generation, revision, kAllSectionMask);
}

void Chunk::buildMesh(MeshBuildResult &out, uint64_t generation, uint64_t revision,
                      uint16_t sectionMask)
{
  // Mesh timing must exclude pool/publication overhead: the payload lands
  // in the pooled result block, nothing on the Chunk changes ownership.
  // Stamp the dispatch-time capture into the sim::ChunkIdentity contract
  // (issue #206: the WorldChunk record is the single identity source).
  sim::ChunkIdentity buildId = chunkIdentity();
  buildId.generation = generation;
  buildId.revision = revision;
  out.beginBuild(this, buildId, sectionMask);
  out.isLOD = false;
  out.lightCacheWantedAtBuild = localLightCacheWanted();
  // Occupied Y span from the per-section metadata (issue #105): no 64 KiB
  // type copy + full-buffer scan per remesh. Section-granular, then refined
  // to byte-exact layer bounds inside the two boundary sections so slice
  // iteration stays as tight as the old full-scan helper produced.
  int occMinY = 0;
  int occMaxY = CHUNK_HEIGHT - 1;
  bool hasOccupancy = false;
  {
    // The prepass is real work and is measured as such (issue #115 review),
    // including for empty chunks whose build ends with the early return.
    telemetry::StageSample occupancySample(telemetry::Occupancy);
    hasOccupancy = occupiedSpanY(occMinY, occMaxY);
    if (hasOccupancy)
    {
      refineOccupiedSpanY(occMinY, occMaxY);
    }
  }

  if (!hasOccupancy)
  {
    // Empty occupancy: if light cache is wanted, compute light field so entities in this
    // chunk (e.g. open air or hollow cave) can sample valid skylight/blocklight.
    if (out.lightCacheWantedAtBuild)
    {
      telemetry::MeshSample meshSample(telemetry::Skylight);
      computeLightField(meshSample);
      populateLightStorage(out);
    }
    else
    {
      out.lightCacheAction = LightCacheAction::Clear;
    }
    return;
  }

  if (out.sectionsBuilt == 0)
  {
    if (out.lightCacheWantedAtBuild)
    {
      telemetry::MeshSample meshSample(telemetry::Skylight);
      computeLightField(meshSample);
      populateLightStorage(out);
    }
    else
    {
      out.lightCacheAction = LightCacheAction::Clear;
    }
    return;
  }

  telemetry::MeshSample meshSample(telemetry::Skylight);
  // Lighting stays chunk-wide for every job (issue #107 lighting
  // contract): each rebuilt section samples the same light field a whole
  // build would produce, so section boundaries cannot introduce seams.
  computeLightField(meshSample);

  if (out.lightCacheWantedAtBuild)
  {
    populateLightStorage(out);
  }
  else
  {
    out.lightCacheAction = LightCacheAction::Clear;
  }

  meshSample.next(telemetry::FacesGreedyAO);

  // One greedy pass per dirty section (issue #107). Empty sections are
  // skipped and leave an empty payload behind (which also clears their GPU
  // slot content on upload). Batching all dirty sections in this single
  // worker job keeps initial generation free of tiny-task overhead.
  for (int section = 0; section < kOccupancySections; ++section)
  {
    if (((out.sectionsBuilt >> section) & 1u) == 0)
      continue;
    if (m_active->sectionNonAir()[section] == 0)
      continue; // empty section: no mesh work, empty payload
    const int ownerMinY =
        std::max(section * kOccupancySectionSize, occMinY);
    const int ownerMaxY =
        std::min(section * kOccupancySectionSize + kOccupancySectionSize - 1,
                 occMaxY);
    buildSectionGreedy(out, section, ownerMinY, ownerMaxY, meshSample);
  }
}

void Chunk::buildMeshRanged(MeshBuildResult &out, uint64_t generation, uint64_t revision,
                            int minY, int maxY)
{
  // Probe/test entry (issues #105/#115/#106/#511): explicit owner-range build
  // that deliberately BYPASSES occupiedSpanY() / refineOccupiedSpanY() and
  // sectionNonAir() skipping so equivalence tests can genuinely catch
  // occupancy-clipping regressions in buildMesh().
  minY = std::clamp(minY, 0, CHUNK_HEIGHT - 1);
  maxY = std::clamp(maxY, minY, CHUNK_HEIGHT - 1);
  uint16_t mask = 0;
  for (int s = minY / kOccupancySectionSize; s <= maxY / kOccupancySectionSize; ++s)
    mask |= static_cast<uint16_t>(1u << s);

  sim::ChunkIdentity buildId = chunkIdentity();
  buildId.generation = generation;
  buildId.revision = revision;
  out.beginBuild(this, buildId, mask);
  out.isLOD = false;
  out.lightCacheWantedAtBuild = localLightCacheWanted();

  telemetry::MeshSample meshSample(telemetry::Skylight);
  computeLightField(meshSample);
  if (out.lightCacheWantedAtBuild)
    populateLightStorage(out);
  else
    out.lightCacheAction = LightCacheAction::Clear;

  meshSample.next(telemetry::FacesGreedyAO);
  for (int section = 0; section < kOccupancySections; ++section)
  {
    if (((out.sectionsBuilt >> section) & 1u) == 0)
      continue;
    const int ownerMinY = std::max(section * kOccupancySectionSize, minY);
    const int ownerMaxY = std::min(section * kOccupancySectionSize + kOccupancySectionSize - 1, maxY);
    buildSectionGreedy(out, section, ownerMinY, ownerMaxY, meshSample);
  }
}

// Greedy meshing of ONE vertical section (issue #107): every greedy face
// whose owning voxel lies in [ownerMinY, ownerMaxY]. Faces, AO and light
// sample the full one-voxel chunk/border context exactly like a whole-chunk
// build, so section boundaries are visually identical to the unsplit mesh;
// only quads that would cross a section boundary are split into one quad
// per section (each section owns the faces of its own voxels). Greedy
// rectangles never merge across sections because the mask plane is clipped
// to the section's occupied Y span and the slice walk repeats per section.

void Chunk::buildSectionGreedy(MeshBuildResult &out, int section, int ownerMinY,
                               int ownerMaxY, telemetry::MeshSample &meshSample)
{
  // The mesher body is written against the historical member names; bind
  // them to this section's payload (issue #104/#107). Indices are
  // section-local (base 0); the upload rebase them onto the section's GPU
  // vertex slot.
  auto &vertices = out.sections[section].opaqueVertices;
  auto &indices = out.sections[section].opaqueIndices;
  auto &waterVertices = out.sections[section].waterVertices;
  auto &waterIndices = out.sections[section].waterIndices;
  auto &skyLight = chunk_detail::s_skyLight;
  auto &blockLightR = chunk_detail::s_blockLightR;
  auto &blockLightG = chunk_detail::s_blockLightG;
  auto &blockLightB = chunk_detail::s_blockLightB;

  // Both fields include the open-side cell at horizontal chunk borders.
  auto openLight = [&](glm::ivec3 n) -> uint32_t {
    if (n.y < 0 || n.y >= CHUNK_HEIGHT)
      return lighting::packLightBits(n.y < 0 ? 0 : 15, 0, 0, 0);
    const size_t h = ChunkLightHalo::hidx(n.x, n.y, n.z);
    const uint8_t sky = skyLight[h];
    return lighting::packLightBits(sky, blockLightR[h], blockLightG[h], blockLightB[h]);
  };

  // Distance between neighboring cells of the light field, per axis.
  constexpr ptrdiff_t skyStride[3] = {1, ChunkLightHalo::kExtent,
                                      ptrdiff_t(ChunkLightHalo::kExtent) * CHUNK_HEIGHT};

  auto &workspace = chunk_detail::s_meshWorkspace;
  workspace.cutoutIndices.clear();
  uint32_t indexCounter = 0;
  uint32_t waterIndexCounter = 0;

  // New helper for greedy meshing that checks local voxels and the precomputed
  // neighbor shell
  auto getBlockGeometryForMeshing = [&](int lx, int ly, int lz) -> TextureType
  {
    const auto type = sampleForMeshing(lx, ly, lz);
    // Geometry view (issue #120 review): details are transparent to cube
    // faces. The fluid itself is NOT part of this view — contained water is
    // emitted by the dedicated binary fluid pass from blockContainsWater,
    // fully independent of BlockShape.
    if (blockIsSmallDetail(type))
      return AIR;
    return type;
  };

  // Shared greedy-quad emitter (review M13): the block pass and the fluid
  // pass used to duplicate the whole "corners -> pack vertex -> winding"
  // sequence with micro-variations, so a lighting fix had to be applied
  // twice. The passes differ only in their LIGHT policy and payload, which
  // they supply per quad: packedDataBase (normal/texture/tint bits),
  // packedColor, lightBits, faceAo, quadSky. The water shaders never read
  // vertex AO, so the fluid pass sends kFaceAoOpen and merges without an AO
  // rule. It ignores quadSky and averages the four cells around each corner.
  // countAo keeps the historical telemetry split (only the block pass
  // reported aoVertices).
  struct GreedyQuadTarget
  {
    std::vector<Vertex> &vertices;
    std::vector<uint32_t> &indices;
    uint32_t &indexCounter;
  };
  auto emitGreedyQuad = [&](GreedyQuadTarget target, const glm::vec3 quadVerts[4],
                            const glm::vec2 tc[4], const glm::vec3 &normalDir, int d, int u,
                            int v, uint32_t packedDataBase, uint32_t packedColor,
                            uint32_t lightBits, uint8_t faceAo, uint32_t quadSky,
                            uint16_t emission,
                            bool countAo)
  {
    uint8_t emR, emG, emB;
    lighting::unpackBlockLightRGB4(emission, emR, emG, emB);
    uint32_t vert_indices[4];
    for (int i = 0; i < 4; ++i)
    {
      const glm::vec3 &localPos = quadVerts[i];
      const int pd = static_cast<int>(std::round(localPos[d]));
      const int pu = static_cast<int>(std::round(localPos[u]));
      const int pv = static_cast<int>(std::round(localPos[v]));
      const int layerD = (normalDir[d] > 0) ? pd : pd - 1;
      auto cornerCell = [&](int du, int dv) {
        glm::ivec3 cell;
        cell[d] = layerD;
        cell[u] = pu + du;
        cell[v] = pv + dv;
        return cell;
      };
      const uint32_t ao = faceAoCorner(faceAo, i);
      if (countAo)
        ++meshSample.data.aoVertices;

      Vertex vert;
      vert.packedPos = Vertex::packPosition(localPos);
      uint32_t vertexLight = lightBits;
      if (countAo)
        vertexLight = (lightBits & ~(0xFu << 14)) | (cornerSky(quadSky, i) << 14);
      if (!countAo || (lightBits >> 18) != 0 || emission != 0) {
        // Adjacent faces share these four air-side samples at each corner.
        // Interpolate the coloured halo across stone and its water reflection.
        glm::uvec4 sum(0);
        for (int dv = -1; dv <= 0; ++dv)
          for (int du = -1; du <= 0; ++du) {
            uint8_t sky, r, g, b;
            lighting::unpackLightBits(openLight(cornerCell(du, dv)), sky, r, g, b);
            sum += glm::uvec4(r, g, b, sky);
          }
        sum = (sum + 2u) / 4u;
        const uint8_t sky = countAo ? uint8_t(cornerSky(quadSky, i)) : uint8_t(sum.w);
        vertexLight = lighting::packLightBits(sky,
            std::max(uint8_t(sum.r), emR), std::max(uint8_t(sum.g), emG),
            std::max(uint8_t(sum.b), emB));
      }
      vert.packedData = packedDataBase | (ao << 12) | vertexLight;
      vert.texCoordU = static_cast<uint16_t>(std::lround(tc[i].x));
      vert.texCoordV = static_cast<uint16_t>(std::lround(tc[i].y));
      vert.packedBiomeColor = packedColor;
      // Direct push: greedy quads never share vertices.
      target.vertices.push_back(vert);
      vert_indices[i] = target.indexCounter++;
    }
    // Split along the brighter diagonal (issues #566 and #567), so a dark
    // corner looks the same whichever quad vertex it lands on. The weight
    // follows the terrain shader: AO scales the ambient term between 0.58
    // and 1, and sky light scales it almost linearly. The split does not
    // matter for merged quads, whose AO and sky light are both planar.
    const auto brightness = [&](int corner) {
      return (58u + 14u * faceAoCorner(faceAo, corner)) * (1u + cornerSky(quadSky, corner));
    };
    const int k = brightness(0) + brightness(2) < brightness(1) + brightness(3) ? 1 : 0;
    const uint32_t a = vert_indices[k], b = vert_indices[k + 1], c = vert_indices[k + 2],
                   e = vert_indices[(k + 3) % 4];
    // Winding order based on the normal direction along the main axis 'd'.
    if (normalDir[d] > 0)
      target.indices.insert(target.indices.end(), {a, b, c, a, c, e});
    else
      target.indices.insert(target.indices.end(), {a, c, b, a, e, c});
  };

  const int dims[] = {CHUNK_SIZE, CHUNK_HEIGHT, CHUNK_SIZE};

  // Slice range needs neighbors one cell outside solids for face detection.
  // For a section build the range is [ownerMinY-1, ownerMaxY]: the slice
  // below contributes only -q faces (owned by the section's first voxel
  // layer) and the last slice only +q faces - the owner check inside the
  // classification suppresses the faces owned by the adjacent sections.
  const int ySliceMin = std::max(-1, ownerMinY - 1);
  const int ySliceMax = std::min(CHUNK_HEIGHT - 1, ownerMaxY); // x[d] runs to dims[d]-1 inclusive via < dims

  // Iterate over dimensions (X, Y, Z)
  for (int d = 0; d < 3; ++d)
  {
    int u = (d + 1) % 3; // First axis in the plane of the face
    int v = (d + 2) % 3; // Second axis in the plane of the face

    glm::ivec3 x = {0, 0, 0}; // Current voxel coordinate during slice iteration
    glm::ivec3 q = {0, 0,
                    0}; // Normal direction for the face (points from x to x+q)
    q[d] = 1;

    // Ensure mask is large enough for the current slice
    if (workspace.mask.size() < static_cast<size_t>(dims[u] * dims[v]))
    {
      workspace.mask.resize(dims[u] * dims[v]);
      workspace.faceKeyLo.resize(dims[u] * dims[v]);
      workspace.faceKeyHi.resize(dims[u] * dims[v]);
    }

    // Slice range along d; clamp Y when d==1.
    int dStart = -1;
    int dEnd = dims[d]; // exclusive upper for x[d] < dEnd
    if (d == 1)
    {
      dStart = ySliceMin;
      dEnd = ySliceMax + 1;
    }

    // Iterate over each slice of the chunk along dimension 'd'
    // x[d] ranges from -1 (representing boundary before chunk) to dims[d]-1
    // (last voxel layer) A face exists between slice x[d] and slice x[d]+1
    for (x[d] = dStart; x[d] < dEnd; ++x[d])
    {
      // Empty vertical slabs cannot produce in-chunk faces (issue #105):
      // a Y face between slices s and s+1 needs a voxel in section(s) or
      // section(s+1), and there are no vertical neighbor borders.
      if (d == 1 &&
          m_active->sectionNonAir()[std::max(x[d], 0) / kOccupancySectionSize] == 0 &&
          m_active->sectionNonAir()[std::min(x[d] + 1, CHUNK_HEIGHT - 1) / kOccupancySectionSize] == 0)
        continue;
      meshSample.data.maskCells += dims[u] * dims[v];
      // Bound Y when it is a plane axis: owners must stay inside the
      // section's Y range (issue #107), which the caller already clipped to
      // the occupied span. The clamps are slice-invariant.
      int uStart = 0, uEnd = dims[u];
      int vStart = 0, vEnd = dims[v];
      if (u == 1)
      {
        uStart = std::max(0, ownerMinY);
        uEnd = std::min(dims[u], ownerMaxY + 1);
      }
      if (v == 1)
      {
        vStart = std::max(0, ownerMinY);
        vEnd = std::min(dims[v], ownerMaxY + 1);
      }

      // Phase 1 (issue #106): materialize the face inputs of every cell of
      // the slice exactly once - the two voxel types straddling the face
      // plane plus the biome owner color of each side. The key plane covers
      // the same clamped rect the seed loop walks; greedy expansion stays
      // inside it because cells beyond the refined occupied Y span hold
      // only AIR voxels (and border samples never own faces), so no
      // in-chunk face can exist there and the old rule-based probes always
      // broke on the first such cell.
      bool hasOwnedFace[2] = {false, false}; // +q faces, -q faces
      uint64_t *faceKeyLo = workspace.faceKeyLo.data();
      uint64_t *faceKeyHi = workspace.faceKeyHi.data();
      // Chunk-ownership of the two sampled voxels is slice-invariant: the
      // plane axes always iterate inside the chunk, so only the slice axis
      // decides whether a sample is a local voxel or a border/shell read.
      // Border/shell voxels are used solely for occlusion - the neighboring
      // chunk renders its own faces. Owner colors are only ever read for
      // in-chunk owners, so the guarded side stays 0 at the two outermost
      // slices. Classification is deliberately NOT section-gated (PR #117
      // review): a cell pair at a section seam must classify to the same
      // face - same owner, same side - in every section pass that visits
      // the pair, exactly like the whole-chunk build; the owner check below
      // then decides which section EMITS the face. Gating classification
      // instead made the section above a seam classify a spurious second
      // face whenever the first match belonged to the section below.
      const bool type1ChunkSide = (x[d] >= 0);
      const bool type2ChunkSide = (x[d] + 1 < dims[d]);
      const uint8_t airType = static_cast<uint8_t>(AIR);
      auto faceOwnerColor = [&](TextureType t, const glm::ivec3 &ownerCoord) -> uint32_t
      {
        switch (faceColorKindTable()[static_cast<size_t>(t)])
        {
        case kColorGrass:
          return m_active->biomeGrassColors()[ownerCoord[2] * CHUNK_SIZE + ownerCoord[0]];
        case kColorFoliage:
          return m_active->biomeFoliageColors()[ownerCoord[2] * CHUNK_SIZE + ownerCoord[0]];
        case kColorWater:
          return WATER_COLOR;
        default:
          return 0;
        }
      };
      for (x[u] = uStart; x[u] < uEnd; ++x[u])
      {
        for (x[v] = vStart; x[v] < vEnd; ++x[v])
        {
          const glm::ivec3 xq = x + q;
          const TextureType type1 = getBlockGeometryForMeshing(x[0], x[1], x[2]);
          const TextureType type2 = getBlockGeometryForMeshing(xq[0], xq[1], xq[2]);
          const size_t cell = static_cast<size_t>(x[u]) * dims[v] + x[v];
          const uint8_t t1 = static_cast<uint8_t>(type1);
          const uint8_t t2 = static_cast<uint8_t>(type2);

          // Inert pairs: identical types, or two different non-air opaque
          // types. No face can be classified on them from either side and
          // no merge probe can accept them (the backing check fails), so
          // the owner colors and the classification are skipped.
          if (t1 == t2 ||
              (t1 != airType && t2 != airType &&
               !TextureManager::isTransparent(type1) &&
               !TextureManager::isTransparent(type2)))
          {
            faceKeyLo[cell] = makeFaceKeyLo(t1, t2, 0);
            faceKeyHi[cell] = 0;
            continue;
          }

          // Owner colors of both sides: each one is read by merge probes
          // of the matching origin side, regardless of which face (if any)
          // this cell itself classifies to - a -q face of T may merge
          // across a cell whose own visible face is the opposite face of a
          // different transparent block, and that probe compares the T-side
          // owner color of the candidate.
          const uint32_t color1 =
              type1ChunkSide ? faceOwnerColor(type1, x) : 0;
          const uint32_t color2 =
              type2ChunkSide ? faceOwnerColor(type2, xq) : 0;

          // Classify the visible face once (slice-invariant ownership
          // sides) and store it beside the colors.
          bool hasFace = false;
          bool negSide = false;
          if (type1ChunkSide && type1 != AIR &&
              (type2 == AIR ||
               (TextureManager::isTransparent(type2) && type1 != type2)))
          {
            // Face belongs to the voxel at x, pointing towards x+q
            hasFace = true;
          }
          else if (type2ChunkSide && type2 != AIR &&
                   (type1 == AIR || (TextureManager::isTransparent(type1) &&
                                     type1 != type2)))
          {
            // Face belongs to the voxel at x+q, pointing towards x
            hasFace = true;
            negSide = true;
          }
          if (hasFace && d == 1)
          {
            // Section-local emission of the globally classified face
            // (PR #117 review): the owner voxel decides which section
            // emits, so a face at a seam is emitted by exactly one section
            // and every other pass just sees "no face for me".
            const int ownerY = negSide ? x[d] + 1 : x[d];
            if (ownerY < ownerMinY || ownerY > ownerMaxY)
              hasFace = false;
          }
          hasOwnedFace[negSide] |= hasFace;
          faceKeyLo[cell] = makeFaceKeyLo(t1, t2, color1,
                                          (hasFace ? kFaceKeyHasFace : 0) |
                                              (negSide ? kFaceKeyNegSide : 0));
          faceKeyHi[cell] = color2 |
              (uint64_t(openLight(xq) >> 14) << 32) |
              (uint64_t(openLight(x) >> 14) << 48);
        }
      }

      // Only a section-owned seed can start a merge. Keep the complete
      // key plane above: probes may still need the opposite side's color.
      if (!hasOwnedFace[0] && !hasOwnedFace[1])
        continue;

      // Issue #566: occluder bits of the voxel layer on the open side of
      // each face direction, one row per u and one bit per v, with a
      // one-cell ring around the rect. The rect comes from the keys above;
      // only the ring samples voxels. A section band is at most 16 cells on
      // both plane axes, so a padded row always fits in 32 bits.
      static_assert(CHUNK_SIZE + 2 <= 32 && kOccupancySectionSize + 2 <= 32);
      uint32_t occluderRows[2][std::max<int>(CHUNK_SIZE, kOccupancySectionSize) + 2];
      for (int side = 0; side < 2; ++side)
      {
        if (!hasOwnedFace[side])
          continue;
        const auto &occludes = aoOccluderTable();
        const int typeShift = side == 0 ? 8 : 0;
        glm::ivec3 ring;
        ring[d] = x[d] + (side == 0 ? 1 : 0);
        const auto ringBit = [&](int cu, int cv) -> uint32_t {
          ring[u] = cu;
          ring[v] = cv;
          const auto type = static_cast<uint8_t>(sampleForMeshing(ring.x, ring.y, ring.z));
          return uint32_t(occludes[type]) << (cv - vStart + 1);
        };
        for (int cu = uStart - 1; cu <= uEnd; ++cu)
        {
          uint32_t row = ringBit(cu, vStart - 1) | ringBit(cu, vEnd);
          if (cu < uStart || cu == uEnd)
          {
            for (int cv = vStart; cv < vEnd; ++cv)
              row |= ringBit(cu, cv);
          }
          else
          {
            const uint64_t *keys = faceKeyLo + static_cast<size_t>(cu) * dims[v];
            for (int cv = vStart; cv < vEnd; ++cv)
              row |= uint32_t(occludes[(keys[cv] >> typeShift) & 0xFF]) << (cv - vStart + 1);
          }
          occluderRows[side][cu - uStart + 1] = row;
        }
      }

      // Reset the consumed-mask rect for this slice. Clearing only the
      // built rect is enough: phase 2 seeds and probes stay inside it (the
      // #106 proof - cells outside the rect own no faces), and sectioned
      // builds re-walk the slice axis once per section, so a full-plane
      // clear would multiply the fixed cost by the section count.
      for (int row = uStart; row < uEnd; ++row)
        std::fill(workspace.mask.begin() + row * dims[v] + vStart,
                  workspace.mask.begin() + row * dims[v] + vEnd, 0);

      // Phase 2 (issue #106): greedy rectangle merge over the key planes -
      // the seed walk reads the precomputed classification and the
      // width/height probes evaluate the exact merge rules of the old
      // mesher on the materialized pair, with no voxel/shell sampling and
      // no biome array lookups left in the hot loops.
      // Iterate over the plane (u, v)
      for (x[u] = uStart; x[u] < uEnd; ++x[u])
      {
        for (x[v] = vStart; x[v] < vEnd; ++x[v])
        {

          if (workspace.mask[x[u] * dims[v] + x[v]])
          {
            continue; // Already processed this part of the slice
          }

          const size_t cell = static_cast<size_t>(x[u]) * dims[v] + x[v];
          const uint64_t keyLo = faceKeyLo[cell];
          if ((keyLo & kFaceKeyHasFace) == 0)
          {
            continue; // No visible face here, or types are the same opaque.
          }

          const bool ownerAtX = (keyLo & kFaceKeyNegSide) == 0;
          const uint8_t originType = static_cast<uint8_t>(
              ownerAtX ? (keyLo & 0xFF) : ((keyLo >> 8) & 0xFF));
          const TextureType quad_type = static_cast<TextureType>(originType);
          const glm::ivec3 quad_normal_dir = ownerAtX ? q : -q;
          const uint32_t originColor =
              ownerAtX ? static_cast<uint32_t>(keyLo >> 16)
                       : static_cast<uint32_t>(faceKeyHi[cell]);

          const int lightShift = ownerAtX ? 32 : 48;
          const auto faceLight = [&](size_t index) {
            return static_cast<uint16_t>(faceKeyHi[index] >> lightShift);
          };
          const uint16_t originLight = faceLight(cell);
          const uint32_t originBlockLight = originLight >> 4; // drop the sky nibble

          const uint32_t *aoRows = occluderRows[ownerAtX ? 0 : 1];
          const auto faceOccluders = [&](int cu, int cv) -> uint32_t {
            const uint32_t *row = aoRows + (cu - uStart);
            const int shift = cv - vStart;
            return ((row[0] >> shift) & 7u) | (((row[1] >> shift) & 7u) << 3) |
                   (((row[2] >> shift) & 7u) << 6);
          };
          const uint32_t originOccluders = faceOccluders(x[u], x[v]);
          const uint8_t originAo = kFaceAoTable[originOccluders];

          // Issue #567: each corner averages the open cells that share it on
          // the open side of the face. AO occluders are also the blocks that
          // stop sky light, so the same bits say which cells to skip. The
          // diagonal cell counts only if a side cell connects it to the
          // face: light must not leak through a closed corner.
          const int openLayer = x[d] + (ownerAtX ? 1 : 0);
          const auto faceCornerSky = [&](int cu, int cv, uint32_t occluders) -> uint32_t {
            const int y = d == 1 ? openLayer : (u == 1 ? cu : cv);
            glm::ivec3 center;
            center[d] = openLayer;
            center[u] = cu;
            center[v] = cv;
            // Only the top and bottom layers can sample outside the world:
            // full sky above, and no air below, so those cells must not count.
            const bool inside = y > 0 && y < CHUNK_HEIGHT - 1;
            const uint8_t *cells =
                inside ? skyLight.data() + ChunkLightHalo::hidx(center.x, center.y, center.z) : nullptr;
            const auto skyAt = [&](int du, int dv) -> uint32_t {
              if (inside)
                return cells[du * skyStride[u] + dv * skyStride[v]];
              glm::ivec3 p = center;
              p[u] += du;
              p[v] += dv;
              if (p.y < 0 || p.y >= CHUNK_HEIGHT)
                return p.y < 0 ? 0u : 15u;
              return skyLight[ChunkLightHalo::hidx(p.x, p.y, p.z)];
            };
            const auto open = [&](int du, int dv) {
              return ((occluders >> ((du + 1) * 3 + dv + 1)) & 1u) == 0 &&
                     (inside || y + (u == 1 ? du : v == 1 ? dv : 0) >= 0);
            };
            // Most exterior faces see uniform light.
            if (inside && occluders == 0)
            {
              const uint32_t light = cells[0];
              uint32_t different = 0;
              for (int du = -1; du <= 1; ++du)
              {
                const uint8_t *row = cells + du * skyStride[u];
                different |= (row[-skyStride[v]] ^ light) | (row[0] ^ light) | (row[skyStride[v]] ^ light);
              }
              if (different == 0)
                return light * 0x01010101u;
            }
            const uint32_t own = skyAt(0, 0);
            const auto corner = [&](int du, int dv) -> uint32_t {
              const bool openU = open(du, 0), openV = open(0, dv);
              uint32_t sum = own, count = 1;
              if (openU) { sum += skyAt(du, 0); ++count; }
              if (openV) { sum += skyAt(0, dv); ++count; }
              if ((openU || openV) && open(du, dv)) { sum += skyAt(du, dv); ++count; }
              return (2 * sum + count) / (2 * count);
            };
            return packCornerSky(corner(-1, -1), corner(1, -1), corner(1, 1), corner(-1, 1));
          };
          const uint32_t originSky = faceCornerSky(x[u], x[v], originOccluders);
          // Faces merge while their corners continue the gradient of the
          // origin face, so one quad interpolates the same values. Unsigned
          // wrap-around is fine: a value outside 0..15 matches no corner.
          const uint32_t skyStepU = (cornerSky(originSky, 1) - cornerSky(originSky, 0)) * 0x01010101u;
          const uint32_t skyStepV = (cornerSky(originSky, 3) - cornerSky(originSky, 0)) * 0x01010101u;
          const bool skyPlanar = cornerSky(originSky, 0) + cornerSky(originSky, 2) ==
                                 cornerSky(originSky, 1) + cornerSky(originSky, 3);
          const auto sameShading = [&](int du, int dv) {
            const uint32_t occluders = faceOccluders(x[u] + du, x[v] + dv);
            return kFaceAoTable[occluders] == originAo &&
                   faceCornerSky(x[u] + du, x[v] + dv, occluders) ==
                       originSky + uint32_t(du) * skyStepU + uint32_t(dv) * skyStepV;
          };

          auto isMergeableFace = [&](uint8_t ownerType, uint8_t backingType) -> bool
          {
            if (ownerType != originType)
              return false;
            if (backingType == airType)
              return true;
            return TextureManager::isTransparent(static_cast<TextureType>(backingType)) &&
                   ownerType != backingType;
          };

          // Calculate width (w) of the quad along dimension u
          const int uLimit = skyPlanar && faceAoFlatAlongU(originAo) ? uEnd : x[u] + 1;
          const int vLimit = skyPlanar && faceAoFlatAlongV(originAo) ? vEnd : x[v] + 1;
          int w;
          for (w = 1; x[u] + w < uLimit; ++w)
          {
            const size_t probe = static_cast<size_t>(x[u] + w) * dims[v] + x[v];
            if (workspace.mask[probe] || uint32_t(faceLight(probe) >> 4) != originBlockLight)
              break;
            const uint64_t key = faceKeyLo[probe];
            if (ownerAtX)
            {
              const uint8_t ownerType = static_cast<uint8_t>(key & 0xFF);
              const uint8_t backingType = static_cast<uint8_t>((key >> 8) & 0xFF);
              if (!isMergeableFace(ownerType, backingType) ||
                  static_cast<uint32_t>(key >> 16) != originColor)
                break; // Adjacent cell is not the same mergeable face
            }
            else
            {
              const uint8_t ownerType = static_cast<uint8_t>((key >> 8) & 0xFF);
              const uint8_t backingType = static_cast<uint8_t>(key & 0xFF);
              if (!isMergeableFace(ownerType, backingType) ||
                  static_cast<uint32_t>(faceKeyHi[probe]) != originColor)
                break; // Adjacent cell is not the same mergeable face
            }
            if (!sameShading(w, 0))
              break;
          }

          // Calculate height (h) of the quad along dimension v
          int h;
          bool h_break = false;
          for (h = 1; x[v] + h < vLimit; ++h)
          {
            for (int k = 0; k < w;
                 ++k)
            { // Check all cells in the current row of width w
              const size_t probe =
                  static_cast<size_t>(x[u] + k) * dims[v] + (x[v] + h);
              if (workspace.mask[probe] || uint32_t(faceLight(probe) >> 4) != originBlockLight)
              {
                h_break = true;
                break;
              }
              const uint64_t key = faceKeyLo[probe];
              if (ownerAtX)
              {
                const uint8_t ownerType = static_cast<uint8_t>(key & 0xFF);
                const uint8_t backingType = static_cast<uint8_t>((key >> 8) & 0xFF);
                if (!isMergeableFace(ownerType, backingType) ||
                    static_cast<uint32_t>(key >> 16) != originColor)
                {
                  h_break = true;
                  break;
                }
              }
              else
              {
                const uint8_t ownerType = static_cast<uint8_t>((key >> 8) & 0xFF);
                const uint8_t backingType = static_cast<uint8_t>(key & 0xFF);
                if (!isMergeableFace(ownerType, backingType) ||
                    static_cast<uint32_t>(faceKeyHi[probe]) != originColor)
                {
                  h_break = true;
                  break;
                }
              }
              if (!sameShading(k, h))
              {
                h_break = true;
                break;
              }
            }
            if (h_break)
              break;
          }

          // Add quad to mesh
          glm::vec3
              s_coord_float; // Min corner of the quad in local chunk grid space
          s_coord_float[d] = static_cast<float>(
              x[d] + 1.0f); // Corrected: Face is always at x[d]+1
          s_coord_float[u] = static_cast<float>(x[u]);
          s_coord_float[v] = static_cast<float>(x[v]);

          glm::vec3 quad_width_vec = {0, 0, 0};
          quad_width_vec[u] = static_cast<float>(w);
          glm::vec3 quad_height_vec = {0, 0, 0};
          quad_height_vec[v] = static_cast<float>(h);

          glm::vec3 v0_local = s_coord_float;
          glm::vec3 v1_local = s_coord_float + quad_width_vec;
          glm::vec3 v2_local = s_coord_float + quad_width_vec + quad_height_vec;
          glm::vec3 v3_local = s_coord_float + quad_height_vec;

          // Texture coordinates for tiling
          // The greedy mesher uses u=(d+1)%3, v=(d+2)%3.
          // We need consistent texture orientation regardless of face:
          //   d=0 (±X faces): u=Y, v=Z → swap so tex_u=Z(h), tex_v=Y(w)
          //   d=1 (±Y faces): u=Z, v=X → swap so tex_u=X(h), tex_v=Z(w)
          //   d=2 (±Z faces): u=X, v=Y → already correct
          glm::vec2 tc[4];
          float tex_w = static_cast<float>(w);
          float tex_h = static_cast<float>(h);

          bool swapUV = (d == 0 || d == 1);
          float tc_u = swapUV ? tex_h : tex_w;
          float tc_v = swapUV ? tex_w : tex_h;

          if (swapUV)
          {
            // After swap: vertex 0→(0,0), 1→(0,tc_v), 2→(tc_u,tc_v), 3→(tc_u,0)
            tc[0] = {0.0f, 0.0f};
            tc[1] = {0.0f, tc_v};
            tc[2] = {tc_u, tc_v};
            tc[3] = {tc_u, 0.0f};
          }
          else
          {
            tc[0] = {0.0f, 0.0f};
            tc[1] = {tc_u, 0.0f};
            tc[2] = {tc_u, tc_v};
            tc[3] = {0.0f, tc_v};
          }

          // Biome tint: grass, all leaf types, water
          const bool needsBiomeColoring =
              (quad_type == GRASS_TOP || quad_type == GRASS_SIDE ||
               blockIsFoliage(quad_type) || quad_type == WATER);

          const TextureType faceTex = blockFaceTexture(quad_type, quad_normal_dir.y);
          const float texture_idx_val = static_cast<float>(faceTex);

          const glm::vec3 quad_vertices_local[4] = {
              v0_local, v1_local, v2_local, v3_local};

          int normalIdx = 0;
          if (quad_normal_dir.x > 0)
            normalIdx = 0;
          else if (quad_normal_dir.x < 0)
            normalIdx = 1;
          else if (quad_normal_dir.y > 0)
            normalIdx = 2;
          else if (quad_normal_dir.y < 0)
            normalIdx = 3;
          else if (quad_normal_dir.z > 0)
            normalIdx = 4;
          else if (quad_normal_dir.z < 0)
            normalIdx = 5;

          uint32_t packedData = (normalIdx & 0x7) |
                                ((static_cast<uint32_t>(texture_idx_val) & 0xFF) << 3) |
                                (needsBiomeColoring ? (1 << 11) : 0);

          // Look up precomputed biome color from per-column arrays
          uint32_t packedColor = 0;
          if (needsBiomeColoring)
          {
            // Decided once per cell in the classification pass (issue #106):
            // the same owner color the merge compared.
            packedColor = originColor;
          }

          // Water quads are classified and merged here (so the mask stays
          // exact) but their emission is delegated to the dedicated fluid
          // pass below, which owns the whole water volume from
          // blockContainsWater (issue #120).
          const bool isWater = (quad_type == WATER);
          if (!isWater)
          {
            const uint32_t lightBits = uint32_t(originLight) << 14;
            const uint16_t emission = lighting::blockLightEmissionRGB4(static_cast<uint8_t>(quad_type));
            auto &targetIndices = blockUsesAlphaCutout(quad_type)
                                      ? workspace.cutoutIndices
                                      : indices;
            const uint32_t spanU = uint32_t(w - 1) * skyStepU;
            const uint32_t spanV = uint32_t(h - 1) * skyStepV;
            const uint32_t quadSky = packCornerSky(cornerSky(originSky, 0),
                                                   cornerSky(originSky + spanU, 1),
                                                   cornerSky(originSky + spanU + spanV, 2),
                                                   cornerSky(originSky + spanV, 3));
            emitGreedyQuad({vertices, targetIndices, indexCounter}, quad_vertices_local, tc,
                           quad_normal_dir, d, u, v, packedData, packedColor, lightBits, originAo,
                           quadSky, emission,
                           /*countAo=*/true);
          } // !isWater: water quads are emitted by the dedicated fluid pass

          // Mark processed cells in the mask
          for (int iw = 0; iw < w; ++iw)
          {
            for (int ih = 0; ih < h; ++ih)
            {
              workspace.mask[(x[u] + iw) * dims[v] + (x[v] + ih)] = 1;
            }
          }
        }
      }
    }
  }

  // Partition opaqueIndices: solid block faces first, then alpha-cutout cube
  // faces (leaves, glass), then small detail plants appended below.
  out.sections[section].solidIndexCount = static_cast<uint32_t>(indices.size());
  if (!workspace.cutoutIndices.empty())
    indices.insert(indices.end(), workspace.cutoutIndices.begin(), workspace.cutoutIndices.end());

  // --- Fluid pass (issue #120): the water volume is meshed from
  // blockContainsWater alone — fully independent of BlockShape — so
  // cross-shaped SEAGRASS, cube-shaped KELP and a future waterlogged block
  // hold water exactly like a plain WATER cell. Binary greedy:
  // WATER<->WATER (any water-containing type included) emits nothing;
  // a face exists where a water cell borders a non-water cell whose block
  // geometry is open (AIR or a transparent block). Legacy pair priority is
  // preserved: between two different transparent blocks the -q side sample
  // owns the interface face, so a transparent neighbor at dir < 0 suppresses
  // the fluid face (its own face already covers the interface) while at
  // dir > 0 the fluid face wins. Section seams use the same owner-band
  // gating as the block pass, and chunk borders read the same neighbor
  // shell.
  {
    // Scan 1 (water occupancy): one blockContainsWater sample per cell of
    // the section band, straight from the chunk voxels. Water-free sections
    // - the overwhelming majority inland - stop here and pay nothing else.
    const int yLo = ownerMinY;
    const int yHi = ownerMaxY;
    const int ySize = yHi - yLo + 1;
    const size_t gridSize =
        static_cast<size_t>(CHUNK_SIZE) *
        static_cast<size_t>(ySize) *
        static_cast<size_t>(CHUNK_SIZE);
    if (workspace.waterGrid.size() < gridSize)
      workspace.waterGrid.resize(gridSize);
    size_t waterCount = 0;
    for (int y = yLo; y <= yHi; ++y)
      for (int z = 0; z < CHUNK_SIZE; ++z)
        for (int x = 0; x < CHUNK_SIZE; ++x)
        {
          const size_t gi = (static_cast<size_t>(y - yLo) * CHUNK_SIZE + z) * CHUNK_SIZE + x;
          if (blockContainsWater(getVoxel(x, y, z).getTextureType()))
          {
            workspace.waterGrid[gi] = 1;
            ++waterCount;
          }
          else
          {
            workspace.waterGrid[gi] = 0;
          }
        }

    // Scan 2 (neighbor openness), only for sections that hold water:
    // 0 = closed (opaque block), 1 = open air, 2 = open transparent block.
    if (waterCount != 0)
    {
      if (workspace.openGrid.size() < gridSize)
        workspace.openGrid.resize(gridSize);
      for (int y = yLo; y <= yHi; ++y)
        for (int z = 0; z < CHUNK_SIZE; ++z)
          for (int x = 0; x < CHUNK_SIZE; ++x)
          {
            const size_t gi = (static_cast<size_t>(y - yLo) * CHUNK_SIZE + z) * CHUNK_SIZE + x;
            const TextureType geo = getBlockGeometryForMeshing(x, y, z);
            uint8_t kind = 0;
            if (geo == AIR)
              kind = 1;
            else if (TextureManager::isTransparent(geo))
              kind = 2;
            workspace.openGrid[gi] = kind;
          }

      const auto waterOccupied = [&](int lx, int ly, int lz) -> bool {
        if (ly < yLo || ly > yHi || lx < 0 || lx >= CHUNK_SIZE || lz < 0 || lz >= CHUNK_SIZE)
          return blockContainsWater(sampleForMeshing(lx, ly, lz));
        return workspace.waterGrid[(static_cast<size_t>(ly - yLo) * CHUNK_SIZE + lz) * CHUNK_SIZE + lx] != 0;
      };
    // Three-state neighbor openness (issue #120 review): fluid occupancy
    // first (a water-containing neighbor never exposes a fluid face), then
    // AIR always exposes the fluid face; a transparent block only at
    // dir > 0 (the -q side sample owns the interface face per the legacy
    // pair priority); an opaque block never does.
    const auto fluidSideOpen = [&](int lx, int ly, int lz, int dir) -> bool {
      if (waterOccupied(lx, ly, lz))
        return false;
      if (ly < yLo || ly > yHi || lx < 0 || lx >= CHUNK_SIZE || lz < 0 || lz >= CHUNK_SIZE)
      {
        const TextureType geo = getBlockGeometryForMeshing(lx, ly, lz);
        return geo == AIR || (TextureManager::isTransparent(geo) && dir > 0);
      }
      const uint8_t kind = workspace.openGrid[(static_cast<size_t>(ly - yLo) * CHUNK_SIZE + lz) * CHUNK_SIZE + lx];
      return kind == 1 || (kind == 2 && dir > 0);
    };

      for (int d = 0; d < 3; ++d)
      {
        const int u = (d + 1) % 3;
        const int v = (d + 2) % 3;
        int x[3] = {0, 0, 0};
        // Clamp the plane rect to the section's Y span exactly like the block
        // pass (issue #107): without it, vertical fluid faces spanning several
        // sections would be re-emitted by every section pass.
        int uStart = 0, uEnd = dims[u];
        int vStart = 0, vEnd = dims[v];
        if (u == 1)
        {
          uStart = std::max(0, ownerMinY);
          uEnd = std::min(dims[u], ownerMaxY + 1);
        }
        if (v == 1)
        {
          vStart = std::max(0, ownerMinY);
          vEnd = std::min(dims[v], ownerMaxY + 1);
        }
        for (x[d] = 0; x[d] < dims[d]; ++x[d])
        {
          // Section-local emission: the water cell owning the face decides
          // which section emits, exactly like the block pass owner gating.
          if (d == 1 && (x[d] < ownerMinY || x[d] > ownerMaxY))
            continue;
          for (int side = 0; side < 2; ++side)
          {
            const int dir = (side == 0) ? -1 : 1;
            const int planeD = x[d] + (dir > 0 ? 1 : 0);

            // 1) Each direction overwrites the entire clamped rect, so
            // there is no need to clear the mask before the first side.
            bool hasFluidFace = false;
            for (x[u] = uStart; x[u] < uEnd; ++x[u])
              for (x[v] = vStart; x[v] < vEnd; ++x[v])
              {
                glm::ivec3 n{x[0], x[1], x[2]};
                n[d] += dir;
                const bool face =
                    waterOccupied(x[0], x[1], x[2]) && fluidSideOpen(n[0], n[1], n[2], dir);
                const size_t cell = static_cast<size_t>(x[u]) * dims[v] + x[v];
                workspace.mask[cell] = face ? 1 : 0;
                if (face)
                {
                  hasFluidFace = true;
                  workspace.faceKeyHi[cell] = openLight(n);
                }
              }
            if (!hasFluidFace)
              continue;

            // 2) greedy rectangle merge over the mask (expansion stays inside
            // the clamped rect: stale cells outside it belong to other
            // sections and must never extend a fluid quad)
            for (x[u] = uStart; x[u] < uEnd; ++x[u])
              for (x[v] = vStart; x[v] < vEnd; ++x[v])
              {
                if (workspace.mask[static_cast<size_t>(x[u]) * dims[v] + x[v]] == 0)
                  continue;

                const size_t origin = static_cast<size_t>(x[u]) * dims[v] + x[v];
                const uint32_t lightBits = static_cast<uint32_t>(workspace.faceKeyHi[origin]);
                // Preserve intermediate skylight levels across cave entrances.
                auto sameFluidFace = [&](size_t probe) {
                  return workspace.mask[probe] &&
                         workspace.faceKeyHi[probe] == lightBits;
                };
                int w = 1;
                while (x[u] + w < uEnd &&
                       sameFluidFace(static_cast<size_t>(x[u] + w) * dims[v] + x[v]))
                  ++w;
                int h = 1;
                for (; x[v] + h < vEnd; ++h)
                {
                  bool rowFull = true;
                  for (int iw = 0; iw < w; ++iw)
                  {
                    const size_t probe = static_cast<size_t>(x[u] + iw) * dims[v] + x[v] + h;
                    if (!sameFluidFace(probe))
                    {
                      rowFull = false;
                      break;
                    }
                  }
                  if (!rowFull)
                    break;
                }
                for (int iw = 0; iw < w; ++iw)
                  for (int ih = 0; ih < h; ++ih)
                    workspace.mask[static_cast<size_t>(x[u] + iw) * dims[v] + (x[v] + ih)] = 0;

                // 3) emit the quad (same vertex layout as the block pass)
                glm::vec3 sFloat{};
                sFloat[d] = static_cast<float>(planeD);
                sFloat[u] = static_cast<float>(x[u]);
                sFloat[v] = static_cast<float>(x[v]);
                glm::vec3 widthVec{};
                widthVec[u] = static_cast<float>(w);
                glm::vec3 heightVec{};
                heightVec[v] = static_cast<float>(h);
                const glm::vec3 quad_vertices_local[4] = {
                    sFloat, sFloat + widthVec, sFloat + widthVec + heightVec, sFloat + heightVec};

                glm::vec2 tc[4];
                const bool swapUV = (d == 0 || d == 1);
                const float tc_u = swapUV ? static_cast<float>(h) : static_cast<float>(w);
                const float tc_v = swapUV ? static_cast<float>(w) : static_cast<float>(h);
                if (swapUV)
                {
                  tc[0] = {0.f, 0.f};
                  tc[1] = {0.f, tc_v};
                  tc[2] = {tc_u, tc_v};
                  tc[3] = {tc_u, 0.f};
                }
                else
                {
                  tc[0] = {0.f, 0.f};
                  tc[1] = {tc_u, 0.f};
                  tc[2] = {tc_u, tc_v};
                  tc[3] = {0.f, tc_v};
                }

                glm::vec3 normalDir{};
                normalDir[d] = static_cast<float>(dir);
                int normalIdx = 0;
                if (normalDir.x > 0) normalIdx = 0;
                else if (normalDir.x < 0) normalIdx = 1;
                else if (normalDir.y > 0) normalIdx = 2;
                else if (normalDir.y < 0) normalIdx = 3;
                else if (normalDir.z > 0) normalIdx = 4;
                else normalIdx = 5;

                const uint32_t packedData = (normalIdx & 0x7) |
                                            ((static_cast<uint32_t>(WATER) & 0xFF) << 3) |
                                            (1u << 11); // water takes its WATER_COLOR tint

                emitGreedyQuad({waterVertices, waterIndices, waterIndexCounter},
                               quad_vertices_local, tc, normalDir, d, u, v, packedData,
                               WATER_COLOR, lightBits, kFaceAoOpen, /*quadSky=*/0,
                               /*emission=*/0, /*countAo=*/false);
              }
          }
        }
      }
    }
  }

  // Small plants stay in their owner section and share the opaque alpha-test
  // stream. Reverse triangles render the back side with normal backface culling.
  // Cross/flat vegetation deliberately uses an upward lighting normal
  // (kDetailLightingNormal): it avoids dark alternating planes on
  // double-sided foliage and gives consistent stylized vegetation lighting
  // independent of plane orientation. For lily pads +Y is also the
  // geometrically correct face normal.
  const size_t preDetailIndices = indices.size();
  constexpr uint32_t kDetailLightingNormal = 2u; // +Y stylized foliage lighting
  for (int z = 0; z < CHUNK_SIZE; ++z)
    for (int y = ownerMinY; y <= ownerMaxY; ++y)
      for (int x = 0; x < CHUNK_SIZE; ++x)
      {
        const auto type = static_cast<TextureType>(getVoxel(x, y, z).type);
        const auto shape = blockShape(type);
        if (shape == BlockShape::Cube) continue;
        const bool tint = blockUsesGrassTint(type);
        const size_t hli = ChunkLightHalo::hidx(x, y, z);
        const uint32_t packed = kDetailLightingNormal | (static_cast<uint32_t>(type) << 3)
            | (tint ? 1u << 11 : 0u)
            | (3u << 12) | lighting::packLightBits(skyLight[hli], blockLightR[hli],
                                                   blockLightG[hli], blockLightB[hli]);
        // Detail quads stay a separate emitter (review M13): unlike the two
        // greedy passes they are double-sided (12-index winding), carry a
        // fixed AO=3 and per-voxel light, and use unit UVs — folding them
        // into emitGreedyQuad would add parameters for every difference
        // instead of removing duplication.
        auto quad = [&](std::array<glm::vec3, 4> positions) {
          const uint32_t first = static_cast<uint32_t>(vertices.size());
          constexpr glm::vec2 uv[] = {{0.f, 1.f}, {1.f, 1.f}, {1.f, 0.f}, {0.f, 0.f}};
          for (size_t k = 0; k < 4; ++k)
          {
            Vertex v{};
            const glm::vec3 localPos = glm::vec3(x, y, z) + positions[k];
            v.packedPos = Vertex::packPosition(localPos);
            v.texCoordU = static_cast<uint16_t>(uv[k].x);
            v.texCoordV = static_cast<uint16_t>(uv[k].y);
            v.packedData = packed;
            v.packedBiomeColor = tint ? m_active->biomeGrassColors()[z * CHUNK_SIZE + x] : 0u;
            vertices.push_back(v);
          }
          constexpr uint32_t winding[] = {0, 1, 2, 0, 2, 3, 2, 1, 0, 3, 2, 0};
          for (auto k : winding) indices.push_back(first + k);
        };
        if (shape == BlockShape::Flat)
          quad({glm::vec3(1.f / 16.f, 1.f / 16.f, 1.f / 16.f),
                {15.f / 16.f, 1.f / 16.f, 1.f / 16.f},
                {15.f / 16.f, 1.f / 16.f, 15.f / 16.f},
                {1.f / 16.f, 1.f / 16.f, 15.f / 16.f}});
        else
        {
          quad({glm::vec3(2.f / 16.f, 0.f, 2.f / 16.f),
                {14.f / 16.f, 0.f, 14.f / 16.f},
                {14.f / 16.f, 14.f / 16.f, 14.f / 16.f},
                {2.f / 16.f, 14.f / 16.f, 2.f / 16.f}});
          quad({glm::vec3(14.f / 16.f, 0.f, 2.f / 16.f),
                {2.f / 16.f, 0.f, 14.f / 16.f},
                {2.f / 16.f, 14.f / 16.f, 14.f / 16.f},
                {14.f / 16.f, 14.f / 16.f, 2.f / 16.f}});
        }
      }

  out.sections[section].detailIndexCount = static_cast<uint32_t>(indices.size() - preDetailIndices);

  // Accumulate across the per-section builds of one job (issue #107).
  meshSample.data.opaqueVertices += vertices.size();
  meshSample.data.opaqueIndices += indices.size();
  meshSample.data.waterVertices += waterVertices.size();
  meshSample.data.waterIndices += waterIndices.size();
}

bool Chunk::generateMesh()
{
  MeshBuildResult *result = nullptr;
  try
  {
    result = m_resultPool->acquire();
    const uint64_t generation = m_active->generation();
    const uint64_t revision = m_active->revision();
    buildMesh(*result, generation, revision);
    m_resultPool->finishBuild(result);
  }
  catch (const std::bad_alloc &)
  {
    // Allocation failure: give the block back and retry later. Programming
    // errors must propagate, so only bad_alloc is handled here.
    if (result)
      result->homePool->release(result);
    return false;
  }
  // On rejection (superseded identity) the block is already back in its
  // pool and the chunk state is untouched.
  return publishMeshResult(result);
}

// Simplified LOD mesh (issue #572): a watertight heightfield, plus the real
// voxels of thin floating parts. See LodColumn below.
void Chunk::buildLODMesh(MeshBuildResult &out, uint64_t generation, uint64_t revision)
{
  sim::ChunkIdentity buildId = chunkIdentity();
  buildId.generation = generation;
  buildId.revision = revision;
  out.beginBuild(this, buildId);
  out.isLOD = true;
  out.lightCacheWantedAtBuild = localLightCacheWanted();

  if (out.lightCacheWantedAtBuild && m_lightHalo != nullptr)
  {
    telemetry::MeshSample meshSample(telemetry::Skylight);
    computeLightField(meshSample);
    populateLightStorage(out);
  }
  else
  {
    // Without a cross-chunk light halo, leave the entity light cache absent
    // (clearing any stale cache) so updateEntityLightCaches() commissions a
    // halo-backed light-only rebuild instead of caching seam-broken lighting
    // (issue #485).
    out.lightCacheAction = LightCacheAction::Clear;
  }

  // No column holds a voxel above the highest occupied layer (issue #105, #502):
  // refine the section-granular bound to the exact topmost voxel layer so
  // column scans skip up to 15 empty reads per column.
  int occMinY = 0;
  int occMaxY = CHUNK_HEIGHT - 1;
  if (!occupiedSpanY(occMinY, occMaxY))
    return; // empty chunk: the result stays empty
  refineOccupiedSpanY(occMinY, occMaxY);
  buildLODMeshRanged(out, occMaxY);
}

namespace
{
// Column masks of the LOD mesh (issue #572), one bit per voxel layer.
struct LodMask
{
  std::array<uint64_t, CHUNK_HEIGHT / 64> w{};
  static_assert(CHUNK_HEIGHT % 64 == 0);

  void set(int y) { w[size_t(y) >> 6] |= 1ull << (y & 63); }
  bool test(int y) const { return (w[size_t(y) >> 6] >> (y & 63)) & 1ull; }
  // Bits first..last, empty when last < first.
  void setRange(int first, int last)
  {
    for (int y = std::max(first, 0); y <= last; ++y)
      set(y);
  }
  int highest() const
  {
    for (int i = int(w.size()) - 1; i >= 0; --i)
      if (w[size_t(i)])
        return i * 64 + 63 - std::countl_zero(w[size_t(i)]);
    return -1;
  }
};

// What the LOD keeps of a voxel column. A run of blocks is "floating" when it
// ends above air or water and holds at most kLodFloatingBlocks blocks other
// than foliage: canopies, bridges and thin ledges keep their real shape. The
// first other run is the ground, filled down to the bottom of the world, so
// caves and thick overhangs become solid.
struct LodColumn
{
  LodMask opaque;  // floating blocks and filled ground
  LodMask cutout;  // the part of `opaque` that is alpha tested
  LodMask water;   // only the topmost body of water
  int top{-1};     // highest opaque layer
  int ground{-1};  // top of the filled part, -1 without any
};

constexpr int kLodFloatingBlocks = 8;
// Depth of the border faces that hide the seam with a full mesh, or with a
// neighbor that is not known yet.
constexpr int kLodSkirt = 16;

// sample(y) returns the block of the column at layer y.
template <typename Sample>
LodColumn classifyLodColumn(const Sample &sample, int scanTopY)
{
  LodColumn column;
  bool waterDone = false;
  int y = scanTopY;
  while (y >= 0)
  {
    const TextureType type = sample(y);
    if (blockContainsWater(type))
    {
      if (!waterDone)
        column.water.set(y);
      --y;
      continue;
    }
    waterDone = waterDone || column.water.highest() >= 0;
    if (type == AIR || blockIsSmallDetail(type))
    {
      --y;
      continue;
    }
    // One run of cubes.
    const int runTop = y;
    int blocks = 0;
    for (; y >= 0; --y)
    {
      const TextureType t = sample(y);
      if (t == AIR || blockContainsWater(t) || blockIsSmallDetail(t))
        break;
      column.opaque.set(y);
      if (blockUsesAlphaCutout(t))
        column.cutout.set(y);
      if (!blockIsFoliage(t))
        ++blocks;
    }
    column.top = std::max(column.top, runTop);
    if (y < 0 || blocks > kLodFloatingBlocks)
    {
      column.ground = runTop;
      column.opaque.setRange(0, y);
      break;
    }
  }
  return column;
}
} // namespace

void Chunk::buildLODMeshRanged(MeshBuildResult &out, int scanTopY)
{
  // Production callers pass the top of the last occupied section; the probe
  // test passes CHUNK_HEIGHT - 1 (issue #115 review). Anything else would
  // silently skip occupied columns or read out of range.
  assert(scanTopY >= 0 && scanTopY < CHUNK_HEIGHT);
  telemetry::MeshSample meshSample(telemetry::Lod);
  auto &vertices = out.opaqueVertices;
  auto &indices = out.opaqueIndices;
  auto &waterVertices = out.waterVertices;
  auto &waterIndices = out.waterIndices;
  auto &cutoutIndices = chunk_detail::s_meshWorkspace.cutoutIndices;
  cutoutIndices.clear();

  // Columns with a one-cell ring, so both sides of a chunk border classify a
  // column the same way.
  constexpr int kStride = CHUNK_SIZE + 2;
  static thread_local std::vector<LodColumn> columns;
  static thread_local std::vector<LodMask> openRing; // real openness of the ring
  columns.assign(size_t(kStride) * kStride, LodColumn{});
  openRing.assign(size_t(kStride) * kStride, LodMask{});
  const auto columnIndex = [](int x, int z) { return size_t(z + 1) * kStride + size_t(x + 1); };

  for (int z = 0; z < CHUNK_SIZE; ++z)
    for (int x = 0; x < CHUNK_SIZE; ++x)
      columns[columnIndex(x, z)] = classifyLodColumn(
          [&](int y) { return static_cast<TextureType>(getVoxel(x, y, z).type); }, scanTopY);
  if (m_active && m_active->hasBorderStorage())
  {
    const ChunkNeighborBorders &borders = *m_active->borders();
    const auto ring = [&](int x, int z) {
      const auto sample = [&](int y) { return static_cast<TextureType>(borders.at(x, y, z)); };
      LodColumn &column = columns[columnIndex(x, z)];
      column = classifyLodColumn(sample, CHUNK_HEIGHT - 1);
      LodMask &open = openRing[columnIndex(x, z)];
      for (int y = std::max(0, column.ground - kLodSkirt); y <= column.ground; ++y)
      {
        const TextureType t = sample(y);
        if (t == AIR || blockIsSmallDetail(t) || blockContainsWater(t))
          open.set(y);
      }
    };
    for (int i = 0; i < CHUNK_SIZE; ++i)
    {
      ring(-1, i);
      ring(CHUNK_SIZE, i);
      ring(i, -1);
      ring(i, CHUNK_SIZE);
    }
  }

  // Block that textures a LOD cell. Filled cells take the block above them.
  const auto blockAt = [&](int x, int y, int z) {
    for (; y < CHUNK_HEIGHT; ++y)
    {
      const TextureType t = static_cast<TextureType>(getVoxel(x, y, z).type);
      if (t != AIR && !blockContainsWater(t) && !blockIsSmallDetail(t))
        return t;
    }
    return AIR;
  };

  uint32_t indexCounter = 0;
  uint32_t waterIndexCounter = 0;

  // A face is block + 1, a covered flag, and the biome color. 0 is no face.
  static thread_local std::vector<uint64_t> faces;
  constexpr uint64_t kCovered = 1ull << 9;

  // Greedy merge of one slice. Axes follow the full mesher: u = d+1, v = d+2.
  const auto emitSlice = [&](int d, bool positive, int layer, int u0, int u1, int v0, int v1, auto &&at) {
    const int u = (d + 1) % 3, v = (d + 2) % 3;
    for (int pv = v0; pv <= v1; ++pv)
      for (int pu = u0; pu <= u1;)
      {
        const uint64_t face = at(pu, pv);
        if (face == 0)
        {
          ++pu;
          continue;
        }
        int w = 1, h = 1;
        while (pu + w <= u1 && at(pu + w, pv) == face)
          ++w;
        for (bool fits = true; pv + h <= v1; ++h)
        {
          for (int k = 0; k < w && fits; ++k)
            fits = at(pu + k, pv + h) == face;
          if (!fits)
            break;
        }
        for (int dv = 0; dv < h; ++dv)
          for (int du = 0; du < w; ++du)
            at(pu + du, pv + dv) = 0;

        const TextureType type = static_cast<TextureType>((face & 0x1FFu) - 1u);
        const bool isWater = type == WATER;
        const bool tinted = type == GRASS_TOP || type == GRASS_SIDE || blockIsFoliage(type) || isWater;
        const TextureType texture = blockFaceTexture(type, d == 1 ? (positive ? 1.f : -1.f) : 0.f);
        // No occlusion. Faces below a floating part get less sky light.
        const uint32_t packedData = uint32_t(d * 2 + (positive ? 0 : 1)) |
                                    ((static_cast<uint32_t>(texture) & 0xFFu) << 3) |
                                    (tinted ? (1u << 11) : 0u) | (3u << 12) |
                                    lighting::packLightBitsRGB4((face & kCovered) ? 10 : 15, 0);
        const uint32_t color = static_cast<uint32_t>(face >> 32);

        auto &tVerts = isWater ? waterVertices : vertices;
        auto &tIndices = isWater ? waterIndices : (blockUsesAlphaCutout(type) ? cutoutIndices : indices);
        auto &counter = isWater ? waterIndexCounter : indexCounter;
        const int du[4] = {0, w, w, 0}, dv[4] = {0, 0, h, h};
        for (int corner = 0; corner < 4; ++corner)
        {
          glm::vec3 p;
          p[d] = float(layer + (positive ? 1 : 0));
          p[u] = float(pu + du[corner]);
          p[v] = float(pv + dv[corner]);
          Vertex vertex;
          vertex.packedPos = Vertex::packPosition(p);
          // Same texture orientation as the full mesher.
          vertex.texCoordU = static_cast<uint16_t>(d == 2 ? du[corner] : dv[corner]);
          vertex.texCoordV = static_cast<uint16_t>(d == 2 ? dv[corner] : du[corner]);
          vertex.packedData = packedData;
          vertex.packedBiomeColor = color;
          tVerts.push_back(vertex);
        }
        for (const uint32_t k : positive ? std::array<uint32_t, 6>{0, 1, 2, 0, 2, 3}
                                         : std::array<uint32_t, 6>{0, 2, 1, 0, 3, 2})
          tIndices.push_back(counter + k);
        counter += 4;
        pu += w;
      }
  };

  const auto faceOf = [&](TextureType type, int x, int z, bool covered) {
    const size_t column = size_t(z) * CHUNK_SIZE + size_t(x);
    uint32_t color = 0;
    if (type == WATER)
      color = WATER_COLOR;
    else if (type == GRASS_TOP || type == GRASS_SIDE)
      color = m_active->biomeGrassColors()[column];
    else if (blockIsFoliage(type))
      color = m_active->biomeFoliageColors()[column];
    return (uint64_t(color) << 32) | (covered ? kCovered : 0u) | (uint64_t(type) + 1u);
  };

  // Sides, one slice per plane and direction.
  faces.assign(size_t(CHUNK_SIZE) * CHUNK_HEIGHT, 0);
  for (const int d : {0, 2})
    for (const int step : {1, -1})
      for (int layer = 0; layer < CHUNK_SIZE; ++layer)
      {
        const auto cell = [&](int t, int y) -> uint64_t & { return faces[size_t(y) * CHUNK_SIZE + size_t(t)]; };
        int low = CHUNK_HEIGHT, high = -1;
        for (int t = 0; t < CHUNK_SIZE; ++t)
        {
          const int x = d == 0 ? layer : t, z = d == 0 ? t : layer;
          const size_t neighborIndex = d == 0 ? columnIndex(x + step, z) : columnIndex(x, z + step);
          const LodColumn &own = columns[columnIndex(x, z)];
          const LodColumn &next = columns[neighborIndex];
          const LodMask &open = openRing[neighborIndex];
          const bool known = next.top >= 0;
          for (size_t i = 0; i < own.opaque.w.size(); ++i)
          {
            // A solid face shows through an alpha-tested neighbor.
            const uint64_t solid = own.opaque.w[i] & ~own.cutout.w[i];
            uint64_t side = (own.opaque.w[i] & ~next.opaque.w[i]) | (solid & next.cutout.w[i]) |
                            (own.opaque.w[i] & open.w[i]);
            uint64_t water = known ? own.water.w[i] & ~next.opaque.w[i] & ~next.water.w[i] : 0;
            for (uint64_t bits = side | water; bits != 0; bits &= bits - 1)
            {
              const int bit = std::countr_zero(bits);
              const int y = int(i) * 64 + bit;
              const bool isWater = (water >> bit) & 1ull;
              if (!known && y <= own.ground - kLodSkirt)
                continue;
              cell(t, y) = faceOf(isWater ? WATER : blockAt(x, y, z), x, z, y < next.top);
              low = std::min(low, y);
              high = std::max(high, y);
            }
          }
        }
        if (high < 0)
          continue;
        if (d == 0) // u = y, v = z
          emitSlice(0, step > 0, layer, low, high, 0, CHUNK_SIZE - 1,
                    [&](int y, int z) -> uint64_t & { return cell(z, y); });
        else // u = x, v = y
          emitSlice(2, step > 0, layer, 0, CHUNK_SIZE - 1, low, high,
                    [&](int x, int y) -> uint64_t & { return cell(x, y); });
      }

  // Tops and undersides. Only layers that hold a face are merged.
  for (const bool up : {true, false})
  {
    LodMask layers;
    static thread_local std::array<LodMask, CHUNK_SIZE * CHUNK_SIZE> opaqueFaces, waterFaces;
    for (int z = 0; z < CHUNK_SIZE; ++z)
      for (int x = 0; x < CHUNK_SIZE; ++x)
      {
        const LodColumn &own = columns[columnIndex(x, z)];
        LodMask &opaque = opaqueFaces[size_t(z) * CHUNK_SIZE + size_t(x)];
        LodMask &water = waterFaces[size_t(z) * CHUNK_SIZE + size_t(x)];
        constexpr size_t kWords = CHUNK_HEIGHT / 64;
        // Mask moved one layer, so that bit y holds the cell the face opens to.
        const auto beyond = [&](const LodMask &m, size_t i) {
          return up ? (m.w[i] >> 1) | (i + 1 < kWords ? m.w[i + 1] << 63 : 0ull)
                    : (m.w[i] << 1) | (i > 0 ? m.w[i - 1] >> 63 : 1ull);
        };
        for (size_t i = 0; i < kWords; ++i)
        {
          const uint64_t solid = own.opaque.w[i] & ~own.cutout.w[i];
          // The bottom of the world has no underside: `beyond` reads it as closed.
          const uint64_t closed = beyond(own.opaque, i);
          opaque.w[i] = (own.opaque.w[i] & ~closed) | (solid & beyond(own.cutout, i) & (up || i > 0 ? ~0ull : ~1ull));
          water.w[i] = up ? own.water.w[i] & ~closed & ~beyond(own.water, i) : 0;
          layers.w[i] |= opaque.w[i] | water.w[i];
        }
      }
    for (int y = 0; y < CHUNK_HEIGHT; ++y)
    {
      if (!layers.test(y))
        continue;
      const auto cell = [&](int z, int x) -> uint64_t & { return faces[size_t(x) * CHUNK_SIZE + size_t(z)]; };
      for (int z = 0; z < CHUNK_SIZE; ++z)
        for (int x = 0; x < CHUNK_SIZE; ++x)
        {
          const size_t column = size_t(z) * CHUNK_SIZE + size_t(x);
          const bool covered = !up || y < columns[columnIndex(x, z)].top;
          if (opaqueFaces[column].test(y))
            cell(z, x) = faceOf(blockAt(x, y, z), x, z, covered);
          else if (waterFaces[column].test(y))
            cell(z, x) = faceOf(WATER, x, z, covered);
        }
      emitSlice(1, up, y, 0, CHUNK_SIZE - 1, 0, CHUNK_SIZE - 1, cell);
    }
  }

  out.lodSolidIndexCount = static_cast<uint32_t>(indices.size());
  if (!cutoutIndices.empty())
    indices.insert(indices.end(), cutoutIndices.begin(), cutoutIndices.end());

  meshSample.data.opaqueVertices = vertices.size();
  meshSample.data.opaqueIndices = indices.size();
  meshSample.data.waterVertices = waterVertices.size();
  meshSample.data.waterIndices = waterIndices.size();
}

bool Chunk::generateLODMesh()
{
  MeshBuildResult *result = nullptr;
  try
  {
    result = m_resultPool->acquire();
    const uint64_t generation = m_active->generation();
    const uint64_t revision = m_active->revision();
    buildLODMesh(*result, generation, revision);
    m_resultPool->finishBuild(result);
  }
  catch (const std::bad_alloc &)
  {
    if (result)
      result->homePool->release(result);
    return false;
  }
  return publishMeshResult(result);
}
