#include <Chunk/TerrainGenerator.hpp>
#include <Chunk/TerrainEcology.hpp>
#include <Chunk/ChunkBorders.hpp>
#include <Chunk/StreamHelpers.hpp>
#include <Block/BlockTraits.hpp>
#include <algorithm>
#include <bit>
#include <cassert>
#include <chrono>
#include <cmath>
#include <limits>
#include <mutex>
#include <stdexcept>

// =============================================
// STATIC MEMBER INITIALIZATION
// =============================================

std::array<BiomeConfig, BIOME_COUNT> TerrainGenerator::s_biomeConfigs;
static std::once_flag s_biomeConfigsOnceFlag;

void TerrainGenerator::initBiomeConfigs()
{
  std::call_once(s_biomeConfigsOnceFlag, []()
                 {
    // Distinct biomes without neon chroma (moderate grass/foliage tints).
    // Fields: surface, subsurface, underwater, subsurfaceDepth,
    //         treeDensity, bushDensity, rockDensity, fallenLogDensity,
    //         grassColor, foliageColor, hasSnow, hasCacti
    s_biomeConfigs[BIOME_FROZEN_OCEAN] = {
        TextureType::SNOW, TextureType::GRAVEL, TextureType::GRAVEL, 3,
        0.0f, 0.0f, 0.0f, 0.0f,
        glm::vec3(0.50f, 0.68f, 0.62f), glm::vec3(0.38f, 0.55f, 0.52f),
        true, false, 0.0f};

    s_biomeConfigs[BIOME_SNOWY_TUNDRA] = {
        TextureType::SNOW, TextureType::DIRT, TextureType::GRAVEL, 3,
        0.02f, 0.005f, 0.02f, 0.0f,
        glm::vec3(0.48f, 0.66f, 0.50f), glm::vec3(0.36f, 0.52f, 0.42f),
        true, false, 0.0f};

    s_biomeConfigs[BIOME_SNOWY_TAIGA] = {
        TextureType::SNOW, TextureType::DIRT, TextureType::GRAVEL, 3,
        0.15f, 0.03f, 0.015f, 0.01f,
        glm::vec3(0.35f, 0.55f, 0.45f), glm::vec3(0.28f, 0.48f, 0.40f),
        true, false, 0.5f};

    s_biomeConfigs[BIOME_ICE_SPIKES] = {
        TextureType::SNOW, TextureType::PACKED_ICE, TextureType::GRAVEL, 5,
        0.0f, 0.0f, 0.005f, 0.0f,
        glm::vec3(0.55f, 0.70f, 0.72f), glm::vec3(0.42f, 0.58f, 0.62f),
        true, false, 2.0f};

    s_biomeConfigs[BIOME_OCEAN] = {
        TextureType::GRAVEL, TextureType::GRAVEL, TextureType::SAND, 4,
        0.0f, 0.0f, 0.0f, 0.0f,
        glm::vec3(0.35f, 0.58f, 0.48f), glm::vec3(0.28f, 0.50f, 0.42f),
        false, false, 0.0f};

    s_biomeConfigs[BIOME_BEACH] = {
        TextureType::SAND, TextureType::SAND, TextureType::SAND, 5,
        0.0f, 0.0f, 0.0f, 0.0f,
        glm::vec3(0.62f, 0.72f, 0.42f), glm::vec3(0.50f, 0.62f, 0.32f),
        false, false, 0.0f};

    s_biomeConfigs[BIOME_PLAINS] = {
        TextureType::GRASS_TOP, TextureType::DIRT, TextureType::SAND, 3,
        0.01f, 0.02f, 0.004f, 0.0f,
        glm::vec3(0.48f, 0.78f, 0.32f), glm::vec3(0.38f, 0.68f, 0.26f),
        false, false, 0.0f};

    s_biomeConfigs[BIOME_FOREST] = {
        TextureType::GRASS_TOP, TextureType::DIRT, TextureType::GRAVEL, 3,
        0.25f, 0.05f, 0.008f, 0.01f,
        glm::vec3(0.30f, 0.65f, 0.24f), glm::vec3(0.24f, 0.55f, 0.20f),
        false, false, 0.0f};

    s_biomeConfigs[BIOME_BIRCH_FOREST] = {
        TextureType::GRASS_TOP, TextureType::DIRT, TextureType::GRAVEL, 3,
        0.22f, 0.05f, 0.008f, 0.01f,
        glm::vec3(0.48f, 0.76f, 0.36f), glm::vec3(0.42f, 0.68f, 0.32f),
        false, false, 0.0f};

    s_biomeConfigs[BIOME_DARK_FOREST] = {
        TextureType::GRASS_TOP, TextureType::DIRT, TextureType::DIRT, 4,
        0.4f, 0.06f, 0.01f, 0.02f,
        glm::vec3(0.22f, 0.48f, 0.22f), glm::vec3(0.18f, 0.40f, 0.18f),
        false, false, 0.0f};

    s_biomeConfigs[BIOME_SWAMP] = {
        TextureType::MUD, TextureType::DIRT, TextureType::CLAY, 4,
        0.12f, 0.06f, 0.01f, 0.015f,
        glm::vec3(0.38f, 0.50f, 0.28f), glm::vec3(0.32f, 0.44f, 0.24f),
        false, false, 1.0f};

    s_biomeConfigs[BIOME_RIVER] = {
        TextureType::SAND, TextureType::CLAY, TextureType::GRAVEL, 2,
        0.0f, 0.0f, 0.0f, 0.0f,
        glm::vec3(0.38f, 0.62f, 0.36f), glm::vec3(0.32f, 0.54f, 0.30f),
        false, false, 0.0f};

    s_biomeConfigs[BIOME_DESERT] = {
        TextureType::SAND, TextureType::SANDSTONE, TextureType::SAND, 8,
        0.0f, 0.0f, 0.006f, 0.0f,
        glm::vec3(0.78f, 0.70f, 0.38f), glm::vec3(0.65f, 0.58f, 0.28f),
        false, true, 0.0f};

    s_biomeConfigs[BIOME_SAVANNA] = {
        TextureType::GRASS_TOP, TextureType::COARSE_DIRT, TextureType::SAND, 3,
        0.08f, 0.015f, 0.008f, 0.004f,
        glm::vec3(0.72f, 0.70f, 0.32f), glm::vec3(0.60f, 0.58f, 0.26f),
        false, false, 1.5f};

    s_biomeConfigs[BIOME_JUNGLE] = {
        TextureType::GRASS_TOP, TextureType::DIRT, TextureType::DIRT, 3,
        0.45f, 0.08f, 0.005f, 0.01f,
        glm::vec3(0.22f, 0.72f, 0.22f), glm::vec3(0.16f, 0.62f, 0.18f),
        false, false, 3.0f};

    s_biomeConfigs[BIOME_BADLANDS] = {
        TextureType::RED_SAND, TextureType::TERRACOTTA, TextureType::RED_SAND, 8,
        0.0f, 0.0f, 0.01f, 0.0f,
        glm::vec3(0.78f, 0.48f, 0.28f), glm::vec3(0.68f, 0.40f, 0.22f),
        false, true, 5.0f};

    s_biomeConfigs[BIOME_MOUNTAINS] = {
        TextureType::STONE, TextureType::STONE, TextureType::GRAVEL, 2,
        0.08f, 0.01f, 0.03f, 0.004f,
        glm::vec3(0.40f, 0.62f, 0.34f), glm::vec3(0.34f, 0.52f, 0.28f),
        false, false, 8.0f};

    s_biomeConfigs[BIOME_SNOWY_MOUNTAINS] = {
        TextureType::SNOW, TextureType::STONE, TextureType::GRAVEL, 2,
        0.02f, 0.005f, 0.03f, 0.0f,
        glm::vec3(0.50f, 0.66f, 0.55f), glm::vec3(0.40f, 0.55f, 0.48f),
        true, false, 8.0f};

    // Phase 3 configs initially reuse existing blocks. Dedicated blocks and
    // placers are added incrementally in 3B/3C without changing biome ordinals.
    s_biomeConfigs[BIOME_FLOWER_MEADOW] = {
        TextureType::GRASS_TOP, TextureType::DIRT, TextureType::SAND, 3,
        0.005f, 0.10f, 0.002f, 0.0f,
        glm::vec3(0.56f, 0.82f, 0.34f), glm::vec3(0.46f, 0.72f, 0.30f),
        false, false, 0.0f};

    s_biomeConfigs[BIOME_CHERRY_GROVE] = {
        TextureType::GRASS_TOP, TextureType::DIRT, TextureType::GRAVEL, 3,
        0.18f, 0.06f, 0.004f, 0.008f,
        glm::vec3(0.50f, 0.74f, 0.38f), glm::vec3(0.86f, 0.48f, 0.62f),
        false, false, 0.5f};

    s_biomeConfigs[BIOME_AUTUMN_FOREST] = {
        TextureType::GRASS_TOP, TextureType::DIRT, TextureType::GRAVEL, 4,
        0.30f, 0.06f, 0.01f, 0.02f,
        glm::vec3(0.48f, 0.62f, 0.26f), glm::vec3(0.78f, 0.36f, 0.18f),
        false, false, 0.5f};

    s_biomeConfigs[BIOME_REDWOOD_FOREST] = {
        TextureType::PODZOL, TextureType::DIRT, TextureType::GRAVEL, 4,
        0.16f, 0.04f, 0.02f, 0.015f,
        glm::vec3(0.30f, 0.48f, 0.24f), glm::vec3(0.20f, 0.42f, 0.22f),
        false, false, 1.0f};

    s_biomeConfigs[BIOME_MANGROVE_SWAMP] = {
        TextureType::MUD, TextureType::CLAY, TextureType::CLAY, 5,
        0.18f, 0.08f, 0.004f, 0.01f,
        glm::vec3(0.32f, 0.46f, 0.24f), glm::vec3(0.24f, 0.40f, 0.20f),
        false, false, 1.0f};

    s_biomeConfigs[BIOME_BAMBOO_JUNGLE] = {
        TextureType::GRASS_TOP, TextureType::DIRT, TextureType::DIRT, 3,
        0.30f, 0.08f, 0.004f, 0.006f,
        glm::vec3(0.30f, 0.78f, 0.24f), glm::vec3(0.20f, 0.66f, 0.18f),
        false, false, 2.5f};

    s_biomeConfigs[BIOME_MOOR] = {
        TextureType::COARSE_DIRT, TextureType::DIRT, TextureType::GRAVEL, 3,
        0.015f, 0.015f, 0.04f, 0.004f,
        glm::vec3(0.46f, 0.48f, 0.26f), glm::vec3(0.34f, 0.40f, 0.24f),
        false, false, 1.5f};

    s_biomeConfigs[BIOME_GLACIER] = {
        TextureType::PACKED_ICE, TextureType::BLUE_ICE, TextureType::PACKED_ICE, 6,
        0.0f, 0.0f, 0.002f, 0.0f,
        glm::vec3(0.58f, 0.74f, 0.78f), glm::vec3(0.48f, 0.66f, 0.72f),
        true, false, 1.0f};

    s_biomeConfigs[BIOME_FROZEN_RIVER] = {
        TextureType::GRAVEL, TextureType::CLAY, TextureType::GRAVEL, 2,
        0.0f, 0.0f, 0.0f, 0.0f,
        glm::vec3(0.56f, 0.70f, 0.64f), glm::vec3(0.44f, 0.60f, 0.56f),
        true, false, 0.0f};

    s_biomeConfigs[BIOME_VOLCANIC] = {
        TextureType::BASALT, TextureType::BLACKSTONE, TextureType::GRAVEL, 5,
        0.0f, 0.0f, 0.05f, 0.0f,
        glm::vec3(0.32f, 0.28f, 0.25f), glm::vec3(0.38f, 0.24f, 0.18f),
        false, false, 6.0f};

    s_biomeConfigs[BIOME_OASIS] = {
        TextureType::GRASS_TOP, TextureType::DIRT, TextureType::SAND, 4,
        0.12f, 0.08f, 0.002f, 0.002f,
        glm::vec3(0.40f, 0.76f, 0.30f), glm::vec3(0.28f, 0.66f, 0.24f),
        false, false, 0.0f};

    s_biomeConfigs[BIOME_MUSHROOM_FIELDS] = {
        TextureType::MOSS_BLOCK, TextureType::DIRT, TextureType::CLAY, 4,
        0.04f, 0.10f, 0.006f, 0.01f,
        glm::vec3(0.52f, 0.42f, 0.58f), glm::vec3(0.64f, 0.36f, 0.58f),
        false, false, 1.0f};

    s_biomeConfigs[BIOME_CORAL_REEF] = {
        TextureType::SAND, TextureType::SAND, TextureType::GRAVEL, 5,
        0.0f, 0.0f, 0.0f, 0.0f,
        glm::vec3(0.30f, 0.68f, 0.54f), glm::vec3(0.24f, 0.60f, 0.48f),
        false, false, 0.0f};
    for (int i = 0; i < BIOME_COUNT; ++i)
    {
      auto &c = s_biomeConfigs[i];
      if (c.treeDensity > 0.05f) c.decoration = worldgen::Decoration::Woodland;
      if (c.hasSnow) { c.palette = worldgen::Palette::Cold; c.decoration = worldgen::Decoration::Conifer; }
      switch (static_cast<BiomeType>(i))
      {
      case BIOME_DESERT: case BIOME_BADLANDS: case BIOME_SAVANNA:
        c.palette = worldgen::Palette::Arid; c.decoration = worldgen::Decoration::Desert;
        c.relief = i == BIOME_BADLANDS ? worldgen::Relief::Canyon : worldgen::Relief::Plateau; break;
      case BIOME_SWAMP: case BIOME_MANGROVE_SWAMP: case BIOME_OASIS:
        c.palette = worldgen::Palette::Wet; c.decoration = worldgen::Decoration::Wetland; c.relief = worldgen::Relief::Basin; break;
      case BIOME_JUNGLE: case BIOME_BAMBOO_JUNGLE:
        c.palette = worldgen::Palette::Wet; c.decoration = worldgen::Decoration::Tropical; break;
      case BIOME_MOUNTAINS: case BIOME_SNOWY_MOUNTAINS: case BIOME_GLACIER:
        c.palette = worldgen::Palette::Alpine; c.decoration = worldgen::Decoration::Alpine; c.relief = worldgen::Relief::Massif; break;
      case BIOME_VOLCANIC:
        c.palette = worldgen::Palette::Volcanic; c.decoration = worldgen::Decoration::Alpine; c.relief = worldgen::Relief::Cliffs; break;
      case BIOME_MUSHROOM_FIELDS:
        c.palette = worldgen::Palette::Fungal; c.decoration = worldgen::Decoration::Fungal; break;
      case BIOME_OCEAN: case BIOME_FROZEN_OCEAN: case BIOME_CORAL_REEF:
      case BIOME_RIVER: case BIOME_FROZEN_RIVER: case BIOME_BEACH:
        c.palette = worldgen::Palette::Marine; c.decoration = worldgen::Decoration::Marine; c.relief = worldgen::Relief::Basin; break;
      default: break;
      }
    }
  });
}

const BiomeConfig &TerrainGenerator::getBiomeConfig(BiomeType biome)
{
  // std::call_once is the sole synchronization for initialization: repeated
  // calls are cheap and everything written inside the once-block is visible
  // to every caller once it returns. A separate initialized flag here would
  // be read and written outside that mechanism and would race.
  initBiomeConfigs();
  assert(static_cast<std::size_t>(biome) < BIOME_COUNT);
  return s_biomeConfigs[static_cast<std::size_t>(biome)];
}

// =============================================
// CONSTRUCTOR
// =============================================

TerrainGenerator::TerrainGenerator(int seed) : m_seed(seed)
{
  initBiomeConfigs();
  setupNoiseGenerators();
}

// =============================================
// NOISE SETUP
// =============================================

void TerrainGenerator::setupNoiseGenerators()
{
  setupTerrainNoise();
  setupBiomeNoise();
  setupCaveNoise();
  setupVegetationNoise();
  setupOres();
}

void TerrainGenerator::setupTerrainNoise()
{
  // Continental noise - Large scale continent shapes, domain-warped for
  // organic, jagged coastlines (gradient warp in the source domain).
  auto continentalBase = FastNoise::New<FastNoise::OpenSimplex2>();
  auto continentalFractal = FastNoise::New<FastNoise::FractalFBm>();
  continentalFractal->SetSource(continentalBase);
  continentalFractal->SetOctaveCount(5);
  continentalFractal->SetLacunarity(2.0f);
  continentalFractal->SetGain(0.38f);
  continentalFractal->SetWeightedStrength(0.0f);

  auto continentalWarp = FastNoise::New<FastNoise::DomainWarpGradient>();
  continentalWarp->SetSource(continentalFractal);
  continentalWarp->SetWarpAmplitude(0.15f);
  continentalWarp->SetWarpFrequency(0.5f);

  // Set frequency directly on the warp node
  auto continentalScale = FastNoise::New<FastNoise::DomainScale>();
  continentalScale->SetSource(continentalWarp);
  continentalScale->SetScale(0.00045f);
  m_continentalNoise = continentalScale;

  auto macro = FastNoise::New<FastNoise::DomainScale>();
  macro->SetSource(continentalBase);
  macro->SetScale(1.f / 7200.f);
  m_macroNoise = macro;

  // Erosion noise - Controls terrain smoothness
  auto erosionBase = FastNoise::New<FastNoise::Perlin>();
  auto erosionFractal = FastNoise::New<FastNoise::FractalFBm>();
  erosionFractal->SetSource(erosionBase);
  erosionFractal->SetOctaveCount(4);
  erosionFractal->SetLacunarity(2.0f);
  erosionFractal->SetGain(0.5f);

  auto erosionScale = FastNoise::New<FastNoise::DomainScale>();
  erosionScale->SetSource(erosionFractal);
  erosionScale->SetScale(0.0008f);
  m_erosionNoise = erosionScale;

  // Peaks and Valleys noise - Local height variation, warped so hills and
  // mountain ranges fold instead of blobbing.
  auto pvBase = FastNoise::New<FastNoise::OpenSimplex2>();
  auto pvFractal = FastNoise::New<FastNoise::FractalFBm>();
  pvFractal->SetSource(pvBase);
  pvFractal->SetOctaveCount(6);
  pvFractal->SetLacunarity(2.0f);
  pvFractal->SetGain(0.5f);

  auto pvWarp = FastNoise::New<FastNoise::DomainWarpGradient>();
  pvWarp->SetSource(pvFractal);
  pvWarp->SetWarpAmplitude(0.4f);
  pvWarp->SetWarpFrequency(0.5f);

  auto pvScale = FastNoise::New<FastNoise::DomainScale>();
  pvScale->SetSource(pvWarp);
  pvScale->SetScale(0.0045f);
  m_peaksValleysNoise = pvScale;

  // Zero contours of a signed regional field form long, branching crests.
  // Leave the short wavelengths to peaksValleys to avoid fracturing the spine.
  auto ridgeScale = FastNoise::New<FastNoise::DomainScale>();
  ridgeScale->SetSource(FastNoise::New<FastNoise::OpenSimplex2>());
  ridgeScale->SetScale(1.f / 1550.f);
  m_ridgeNoise = ridgeScale;

  auto surface3DBase = FastNoise::New<FastNoise::OpenSimplex2>();
  auto surface3DFractal = FastNoise::New<FastNoise::FractalFBm>();
  surface3DFractal->SetSource(surface3DBase);
  surface3DFractal->SetOctaveCount(2);
  surface3DFractal->SetLacunarity(2.0f);
  surface3DFractal->SetGain(0.5f);
  auto surface3DScale = FastNoise::New<FastNoise::DomainScale>();
  surface3DScale->SetSource(surface3DFractal);
  surface3DScale->SetScale(0.015f);
  m_surface3DNoise = surface3DScale;
}

void TerrainGenerator::setupBiomeNoise()
{
  auto regional = FastNoise::New<FastNoise::DomainScale>();
  regional->SetSource(FastNoise::New<FastNoise::OpenSimplex2>());
  regional->SetScale(1.f / 3100.f);
  m_regionalClimate = regional;

  // Local thermal variation and relief accents
  auto tempBase = FastNoise::New<FastNoise::OpenSimplex2>();
  auto tempFractal = FastNoise::New<FastNoise::FractalFBm>();
  tempFractal->SetSource(tempBase);
  tempFractal->SetOctaveCount(4);
  tempFractal->SetLacunarity(2.0f);
  tempFractal->SetGain(0.5f);

  auto tempScale = FastNoise::New<FastNoise::DomainScale>();
  tempScale->SetSource(tempFractal);
  tempScale->SetScale(0.0007f); // Reduced from 0.0015 → ~2× larger temperature zones
  m_temperatureNoise = tempScale;

  // Humidity noise - Controls wet/dry biomes
  auto humidBase = FastNoise::New<FastNoise::OpenSimplex2>();
  auto humidFractal = FastNoise::New<FastNoise::FractalFBm>();
  humidFractal->SetSource(humidBase);
  humidFractal->SetOctaveCount(4);
  humidFractal->SetLacunarity(2.0f);
  humidFractal->SetGain(0.5f);

  auto humidScale = FastNoise::New<FastNoise::DomainScale>();
  humidScale->SetSource(humidFractal);
  humidScale->SetScale(0.0009f); // Reduced from 0.002 → ~2× larger humidity zones
  m_humidityNoise = humidScale;

  // Weirdness shapes relief, channels and associated geological variants.
  auto weirdBase = FastNoise::New<FastNoise::OpenSimplex2>();
  auto weirdFractal = FastNoise::New<FastNoise::FractalFBm>();
  weirdFractal->SetSource(weirdBase);
  weirdFractal->SetOctaveCount(3);
  weirdFractal->SetLacunarity(2.0f);
  weirdFractal->SetGain(0.5f);

  auto weirdScale = FastNoise::New<FastNoise::DomainScale>();
  weirdScale->SetSource(weirdFractal);
  weirdScale->SetScale(0.0015f); // Reduced from 0.003 → larger weirdness patches
  m_weirdnessNoise = weirdScale;
}

void TerrainGenerator::setupCaveNoise()
{
  // Cave noise - 3D Simplex "cheese" caves
  auto caveBase = FastNoise::New<FastNoise::OpenSimplex2>();
  auto caveFractal = FastNoise::New<FastNoise::FractalFBm>();
  caveFractal->SetSource(caveBase);
  caveFractal->SetOctaveCount(2);
  caveFractal->SetLacunarity(2.0f);
  caveFractal->SetGain(0.5f);

  auto caveScale = FastNoise::New<FastNoise::DomainScale>();
  caveScale->SetSource(caveFractal);
  caveScale->SetScale(0.02f);
  m_caveNoise = caveScale;

  // Ravine noise - Vertical faults
  auto ravineBase = FastNoise::New<FastNoise::OpenSimplex2>();
  auto ravineFractal = FastNoise::New<FastNoise::FractalRidged>();
  ravineFractal->SetSource(ravineBase);
  ravineFractal->SetOctaveCount(2);
  ravineFractal->SetLacunarity(2.0f);
  ravineFractal->SetGain(0.5f);

  auto ravineScale = FastNoise::New<FastNoise::DomainScale>();
  ravineScale->SetSource(ravineFractal);
  ravineScale->SetScale(0.005f);
  m_ravineNoise = ravineScale;

  // Spaghetti caves: the same ridged graph is sampled with two independent
  // seeds and the narrow fields are ANDed during voxel generation.
  auto spaghettiBase = FastNoise::New<FastNoise::OpenSimplex2>();
  auto spaghettiFractal = FastNoise::New<FastNoise::FractalRidged>();
  spaghettiFractal->SetSource(spaghettiBase);
  spaghettiFractal->SetOctaveCount(1);
  spaghettiFractal->SetLacunarity(2.0f);
  spaghettiFractal->SetGain(0.5f);

  auto spaghettiScale = FastNoise::New<FastNoise::DomainScale>();
  spaghettiScale->SetSource(spaghettiFractal);
  spaghettiScale->SetScale(0.028f);
  m_spaghettiNoise = spaghettiScale;

  // Low-frequency field for broad rooms in the deep underground.
  auto cavernBase = FastNoise::New<FastNoise::OpenSimplex2>();
  auto cavernFractal = FastNoise::New<FastNoise::FractalFBm>();
  cavernFractal->SetSource(cavernBase);
  cavernFractal->SetOctaveCount(1);
  cavernFractal->SetLacunarity(2.0f);
  cavernFractal->SetGain(0.5f);

  auto cavernScale = FastNoise::New<FastNoise::DomainScale>();
  cavernScale->SetSource(cavernFractal);
  cavernScale->SetScale(0.008f);
  m_cavernNoise = cavernScale;

  // Low-frequency 2D regions control underground moisture and volcanic
  // pockets. Independent basin cells set the water levels.
  auto aquiferBase = FastNoise::New<FastNoise::OpenSimplex2>();
  auto aquiferFractal = FastNoise::New<FastNoise::FractalFBm>();
  aquiferFractal->SetSource(aquiferBase);
  aquiferFractal->SetOctaveCount(2);
  aquiferFractal->SetLacunarity(2.0f);
  aquiferFractal->SetGain(0.5f);
  auto aquiferScale = FastNoise::New<FastNoise::DomainScale>();
  aquiferScale->SetSource(aquiferFractal);
  aquiferScale->SetScale(0.006f);
  m_aquiferNoise = aquiferScale;
}

void TerrainGenerator::setupVegetationNoise()
{
  // Local tree placement noise — high frequency, determines per-column tree candidacy
  auto treeBase = FastNoise::New<FastNoise::OpenSimplex2>();
  auto treeFractal = FastNoise::New<FastNoise::FractalFBm>();
  treeFractal->SetSource(treeBase);
  treeFractal->SetOctaveCount(2);
  treeFractal->SetLacunarity(2.0f);
  treeFractal->SetGain(0.5f);

  auto treeScale = FastNoise::New<FastNoise::DomainScale>();
  treeScale->SetSource(treeFractal);
  treeScale->SetScale(0.05f);
  m_treeNoise = treeScale;

  // Forest density noise — low frequency, creates large-scale forest patches and clearings.
  // Positive values => forested area; negative or near-zero => open/clearing.
  // Scale ~0.004 gives forest clusters roughly 100-300 blocks wide.
  auto forestBase = FastNoise::New<FastNoise::OpenSimplex2>();
  auto forestFractal = FastNoise::New<FastNoise::FractalFBm>();
  forestFractal->SetSource(forestBase);
  forestFractal->SetOctaveCount(3);
  forestFractal->SetLacunarity(2.0f);
  forestFractal->SetGain(0.5f);

  auto forestScale = FastNoise::New<FastNoise::DomainScale>();
  forestScale->SetSource(forestFractal);
  forestScale->SetScale(0.004f);
  m_forestDensityNoise = forestScale;
}

// =============================================
// HALO, UNDERGROUND & ORE INVARIANT CONSTANTS
// =============================================

// Height clamping
static constexpr int HEIGHT_CEILING_MARGIN = 16; // Reserved space above max terrain

// Extended sampling window (review §4.5 — the old comment described a
// 28x28 grid with core [6,21] that no longer exists): the core chunk sits
// at [EXT_CORE_OFFSET, EXT_CORE_OFFSET + CHUNK_SIZE - 1] inside an
// EXT_SIZE x EXT_SIZE grid. With maxFeatureRadius = 8 that is offset 20,
// a 56x56 window and core [20,35]. The halo serves two purposes:
//  - thermal erosion is deterministic for cells [2, EXT_SIZE-3] (their four
//    neighbors [1, EXT_SIZE-2] are all processed by the erosion loop, and
//    give-decisions only read sampled values [0, EXT_SIZE-1]) — covers
//    core, border strips, and the vegetation candidate ring;
//  - vegetation canopies reaching up to maxFeatureRadius into this chunk
//    from neighbor chunks can be evaluated from identical data.
// The bounds are DERIVED from the constants so the comment cannot drift
// again when the feature radius changes.
static constexpr int EXT_CORE_OFFSET = 2 * worldgen::maxFeatureRadius + 4;
static constexpr int EXT_SIZE = CHUNK_SIZE + 2 * EXT_CORE_OFFSET;
static_assert(EXT_CORE_OFFSET == 20 && EXT_SIZE == 56,
              "extended window geometry changed — re-verify the erosion/feature determinism bands");

// Thermal erosion reads [0, EXT_SIZE - 1] and updates [1, EXT_SIZE - 2], so
// the outer 2-block ring is non-canonical. Any world-space ore vein candidate
// whose start column is read from extBiomes must stay inside [2, EXT_SIZE - 3],
// which requires: reach = clusterSize - 1 <= EXT_CORE_OFFSET - 2.
static constexpr int HALO_NON_CANONICAL_MARGIN = 2;
static constexpr int ORE_CANONICAL_MAX_REACH = EXT_CORE_OFFSET - HALO_NON_CANONICAL_MARGIN;
static constexpr int CHUNK_MAX_COORD = CHUNK_SIZE - 1;
static constexpr int ORE_SOURCE_CELL_SIZE = 16;
static constexpr int ORE_SOURCE_CELL_MASK = ORE_SOURCE_CELL_SIZE - 1;
static constexpr int ORE_SOURCE_CELL_SHIFT = 7;
static_assert(HALO_NON_CANONICAL_MARGIN == 2 && ORE_CANONICAL_MAX_REACH == 18,
              "ore canonical reach bound changed — re-verify the 2-cell non-canonical erosion ring");
static_assert((ORE_SOURCE_CELL_SIZE & ORE_SOURCE_CELL_MASK) == 0 && ORE_SOURCE_CELL_SIZE <= 256,
              "ore source cell size must be a power of two <= 256 for h1 bit unpacking");
static_assert(ORE_SOURCE_CELL_SHIFT >= 0 && ORE_SOURCE_CELL_SHIFT < ORE_SOURCE_CELL_SIZE,
              "ore source cell shift must stay inside one source cell");

static constexpr int UNDERGROUND_NOISE_MAX_Y = 96;
static constexpr int LARGE_CAVERN_MAX_Y = 48;
static constexpr int UNDERGROUND_COARSE_STEP = 2;
static constexpr int UNDERGROUND_COARSE_BORDER = 2;
static constexpr int UNDERGROUND_COARSE_XZ =
    (CHUNK_SIZE + 2 * UNDERGROUND_COARSE_BORDER) /
        UNDERGROUND_COARSE_STEP +
    1;
static constexpr int UNDERGROUND_COARSE_Y =
    UNDERGROUND_NOISE_MAX_Y / UNDERGROUND_COARSE_STEP + 1;
static constexpr int UNDERGROUND_COARSE_VOLUME =
    UNDERGROUND_COARSE_XZ * UNDERGROUND_COARSE_Y *
    UNDERGROUND_COARSE_XZ;

void TerrainGenerator::validateOreDefs(std::span<const OreDef> ores)
{
  for (const auto &ore : ores)
  {
    if (!isValidOreDef(ore, ORE_CANONICAL_MAX_REACH))
    {
      throw std::logic_error(
          "Invalid OreDef: clusterSize must be > 0 and reach (clusterSize - 1) <= EXT_CORE_OFFSET - 2");
    }
  }
}

int TerrainGenerator::computeOreStartY(const OreDef &ore, uint32_t h1, uint32_t h2, int minY, int maxY) noexcept
{
  const float u1 = static_cast<float>((h1 >> 16) & 0xffffu) / 65535.0f;
  const float u2 = static_cast<float>(h2 & 0xffffu) / 65535.0f;
  float normalized = u1;
  switch (ore.distribution)
  {
  case OreDistribution::High:
    normalized = 1.0f - u1 * u2;
    break;
  case OreDistribution::Mid:
    normalized = (u1 + u2) * 0.5f;
    break;
  case OreDistribution::Deep:
    normalized = u1 * u2;
    break;
  case OreDistribution::Uniform:
    break;
  }
  return minY + std::min(maxY - minY - 1, static_cast<int>(normalized * (maxY - minY)));
}

void TerrainGenerator::stepOreWalk(int &worldX, int &worldY, int &worldZ, int salt, int step, int minY, int maxY) noexcept
{
  const uint32_t stepHash = treeHash(worldX, worldZ, int(uint32_t(salt) + step * 7919 + worldY * 1337));
  const int dir = stepHash % 6;
  if (dir == 0) worldX++;
  else if (dir == 1) worldX--;
  else if (dir == 2 && worldY + 1 < maxY) worldY++;
  else if (dir == 3 && worldY - 1 >= minY) worldY--;
  else if (dir == 4) worldZ++;
  else if (dir == 5) worldZ--;
}

void TerrainGenerator::setupOres()
{
  using D = OreDistribution;
  // type, deep variant, Y range, vein size/count, seed, distribution,
  // mountain-only, badlands bonus.
  static constexpr std::array<OreDef, 8> kOreCatalog = {{
      {COAL_ORE, DEEPSLATE_COAL_ORE, 32, 192, 17, 18, 10000,
       D::High, false, 0},
      {IRON_ORE, DEEPSLATE_IRON_ORE, 4, 144, 10, 20, 11000,
       D::Mid, false, 0},
      {COPPER_ORE, DEEPSLATE_COPPER_ORE, 20, 112, 11, 15, 12000,
       D::Mid, false, 0},
      {GOLD_ORE, DEEPSLATE_GOLD_ORE, 4, 48, 9, 4, 13000,
       D::Deep, false, 8},
      {LAPIS_ORE, DEEPSLATE_LAPIS_ORE, 4, 56, 7, 3, 14000,
       D::Mid, false, 0},
      {REDSTONE_ORE, DEEPSLATE_REDSTONE_ORE, 4, 32, 8, 8, 15000,
       D::Deep, false, 0},
      {DIAMOND_ORE, DEEPSLATE_DIAMOND_ORE, 4, 24, 8, 3, 16000,
       D::Deep, false, 0},
      {EMERALD_ORE, DEEPSLATE_EMERALD_ORE, 4, 112, 4, 5, 17000,
       D::Uniform, true, 0},
  }};
  static_assert([]() constexpr {
    for (const auto &ore : kOreCatalog)
    {
      if (!isValidOreDef(ore, ORE_CANONICAL_MAX_REACH))
        return false;
    }
    return true;
  }(), "ore cluster reach must satisfy clusterSize > 0 and clusterSize - 1 <= EXT_CORE_OFFSET - 2");

  m_ores.assign(kOreCatalog.begin(), kOreCatalog.end());
  validateOreDefs(m_ores);
}

// =============================================
// THREAD-LOCAL STORAGE FOR OPTIMIZATION
// =============================================

struct GenBuffers
{
  // Base noise buffers (EXT_SIZE x EXT_SIZE to support deterministic erosion over chunk boundaries)
  std::array<float, EXT_SIZE * EXT_SIZE> continental;
  std::array<float, EXT_SIZE * EXT_SIZE> erosion;
  std::array<float, EXT_SIZE * EXT_SIZE> peaksValleys;
  std::array<float, EXT_SIZE * EXT_SIZE> ridge;
  std::array<float, EXT_SIZE * EXT_SIZE> temperature;
  std::array<float, EXT_SIZE * EXT_SIZE> humidity;
  std::array<float, EXT_SIZE * EXT_SIZE> weirdness;
  std::array<float, EXT_SIZE * EXT_SIZE> river;
  std::array<float, EXT_SIZE * EXT_SIZE> aquifer;
  // Bits are world Y. The two underground lake bands fit below Y=36.
  std::array<uint64_t, EXT_SIZE * EXT_SIZE> lake;

  // Extended heightmap for erosion (28x28)
  std::array<float, EXT_SIZE * EXT_SIZE> extendedHeightMap;

  // Per-column derived data over the extended window (heights are post-erosion,
  // pre-cave). Biome colors feed the 5x5 smoothing blur for the core chunk.
  std::array<BiomeType, EXT_SIZE * EXT_SIZE> extBiomes;
  std::array<BiomeType, EXT_SIZE * EXT_SIZE> extSurfaceBiomes;
  std::array<int, EXT_SIZE * EXT_SIZE> extHeights;
  std::array<uint32_t, EXT_SIZE * EXT_SIZE> extGrassColors;
  std::array<uint32_t, EXT_SIZE * EXT_SIZE> extFoliageColors;

  // 3D noise is generated separately for the 16x16 core and one-column border strips.
  std::array<float, CHUNK_VOLUME> cave;
  std::array<float, CHUNK_VOLUME> ravine;
  // The additional underground fields use an aligned half-resolution grid.
  // A two-block halo makes the same samples usable by core and border voxels.
  std::array<float, UNDERGROUND_COARSE_VOLUME> spaghettiA;
  std::array<float, UNDERGROUND_COARSE_VOLUME> spaghettiB;
  std::array<float, UNDERGROUND_COARSE_VOLUME> cavern;
  std::array<float, CHUNK_VOLUME> surface3D;

  // Border generation buffers (per-strip: CHUNK_SIZE columns)
  // 3D noise buffers for cave/ravine per strip (CHUNK_SIZE x CHUNK_HEIGHT x 1)
  std::array<float, CHUNK_SIZE * CHUNK_HEIGHT> borderCave;
  std::array<float, CHUNK_SIZE * CHUNK_HEIGHT> borderRavine;
  std::array<float, CHUNK_SIZE * CHUNK_HEIGHT> borderSurface3D;

  // Reusable buffers for vegetation generation (extended window, covers the
  // cross-chunk candidate ring)
  std::array<float, EXT_SIZE * EXT_SIZE> treeNoiseResults;
  std::array<float, EXT_SIZE * EXT_SIZE> forestDensityResults;

  // Reusable buffer for erosion calculation
  std::array<float, EXT_SIZE * EXT_SIZE> erosionTempMap;

  // Persistent generator to avoid expensive setup every chunk
  std::unique_ptr<TerrainGenerator> generator;
};

static thread_local GenBuffers s_genBuffers;

// Dedicated scratch for biome region queries that runs on threads which do
// not provide their own scratch. Kept separate from GenBuffers so chunk
// generation workers never retain region-query capacity.
static thread_local TerrainGenerator::BiomeRegionScratch s_biomeRegionScratch;

void TerrainGenerator::BiomeRegionScratch::trimOversizedCapacity()
{
  // Releases per-field capacity above the scratch's retention bound (the
  // owner-set retainedPointsCap, clamped to the dense-path absolute). The
  // default bound keeps only tiled-path capacity; owners of a single
  // dedicated scratch may retain dense capacity for churn-free reuse.
  // getBiomeRegion() calls this on every exit through an unconditional
  // guard - after successful AND cancelled/failed attempts. Call it
  // manually only when mutating a scratch outside getBiomeRegion().
  const size_t keep = std::min(retainedPointsCap, kMaxDenseDomainPoints);
  for (std::vector<float> *field : {&temperature, &humidity, &weirdness, &river,
                                    &continental, &erosion, &peaksValleys,
                                    &ridge, &height, &erosionTemp})
  {
    if (field->capacity() > keep)
      std::vector<float>().swap(*field);
  }
}

namespace
{

/// Max absolute height delta to the 4 von Neumann neighbors on the extended
/// height grid. Used for rock exposure on steep slopes.
inline float columnSlopeAt(const int *heights, int size, int idx)
{
  const float h = static_cast<float>(heights[idx]);
  float s = std::abs(h - static_cast<float>(heights[idx - 1]));
  s = std::max(s, std::abs(h - static_cast<float>(heights[idx + 1])));
  s = std::max(s, std::abs(h - static_cast<float>(heights[idx - size])));
  s = std::max(s, std::abs(h - static_cast<float>(heights[idx + size])));
  return s;
}

// One jittered junction per 96 blocks. Each site owns its east and south
// edges. Compute in column-relative coordinates to preserve distant detail.
struct Underground
{
  uint64_t openings = 0;
  float tunnelBias = 0;
  float chamberBias = 0;

  void span(float center, float radius)
  {
    const int low = std::max(12, int(std::ceil(center - radius)));
    const int high = std::min(62, int(center + radius));
    if (high >= low)
      openings |= ((uint64_t{1} << (high - low + 1)) - 1) << low;
  }
};

inline Underground undergroundAt(int x, int z, int seed,
                                 const worldgen::GeologySample &g, float moisture)
{
  Underground result;
  const float solution = g.karstPotential * (1.f + 0.6f * moisture);
  result.tunnelBias = 0.07f * solution + 0.035f * g.volcanicPotential;
  result.chamberBias = 0.11f * solution - 0.08f * (g.hardness - 0.5f);
  constexpr int spacing = 96;
  const int rx = (x % spacing + spacing) % spacing;
  const int rz = (z % spacing + spacing) % spacing;
  struct Site { float x, z, y; uint32_t hash; };
  const auto site = [&](int i, int j) {
    const auto h = worldgen::featureHash(x / spacing - int(x % spacing < 0) + i,
                                         z / spacing - int(z % spacing < 0) + j,
                                         seed ^ 0x37ad62);
    return Site{float(i * spacing - rx + 24 + int(h % 49)),
                float(j * spacing - rz + 24 + int((h >> 8) % 49)),
                float(19 + (h >> 16) % 24), h};
  };
  // Endpoints are inset >=24, larger than every radius. Only the
  // containing cell and incoming west/north edges can touch this column.
  const Site a = site(0, 0);
  const float width = 2.45f + solution + 0.35f * g.mesoPatch;
  for (const Site b : {site(-1, 0), site(1, 0), site(0, -1), site(0, 1)})
  {
    const float dx = b.x - a.x, dz = b.z - a.z;
    const float t = std::clamp(-(a.x * dx + a.z * dz) / (dx * dx + dz * dz), 0.f, 1.f);
    const float u = a.x + t * dx, v = a.z + t * dz;
    const float r2 = width * width - u * u - v * v;
    if (r2 > 0)
      result.span(a.y + t * (b.y - a.y), std::sqrt(r2) * (1.f + g.volcanicPotential));
  }
  const float radius = ((a.hash >> 24) % 5 == 0 ? 14.f : 4.f) + 4.f * solution + g.mesoPatch;
  const float d2 = a.x * a.x + a.z * a.z;
  if (d2 < radius * radius)
    result.span(a.y, 0.68f * std::sqrt(radius * radius - d2));
  // Chimneys meet the existing near-surface fissures below their roof.
  if ((a.hash & 0x80000000u) && d2 < width * width)
    result.span((a.y + 60.f) * 0.5f, (60.f - a.y) * 0.5f);
  return result;
}

struct CoarseUndergroundColumn
{
  int colOffset;
  bool oddX;
  bool oddZ;

  CoarseUndergroundColumn(int localX, int localZ) noexcept
      : colOffset(std::clamp((localZ + UNDERGROUND_COARSE_BORDER) / UNDERGROUND_COARSE_STEP, 0,
                             UNDERGROUND_COARSE_XZ - 1) *
                      (UNDERGROUND_COARSE_XZ * UNDERGROUND_COARSE_Y) +
                  std::clamp((localX + UNDERGROUND_COARSE_BORDER) / UNDERGROUND_COARSE_STEP, 0,
                             UNDERGROUND_COARSE_XZ - 1)),
        oddX((localX & 1) != 0),
        oddZ((localZ & 1) != 0)
  {
  }

  inline float sample(const float *values, int worldY) const noexcept
  {
    // Odd coordinates lie halfway between nodes. Even outer halo
    // samples must never read a successor outside the allocated grid.
    constexpr int row = UNDERGROUND_COARSE_XZ;
    constexpr int plane = row * UNDERGROUND_COARSE_Y;
    const int y = std::clamp(worldY / UNDERGROUND_COARSE_STEP, 0,
                             UNDERGROUND_COARSE_Y - 1);
    const float *p = values + colOffset + y * row;
    const auto alongX = [&](const float *q) noexcept {
      return oddX ? (q[0] + q[1]) * 0.5f : q[0];
    };
    const auto xy = [&](const float *q) noexcept {
      return (worldY & 1) ? (alongX(q) + alongX(q + row)) * 0.5f : alongX(q);
    };
    return oddZ ? (xy(p) + xy(p + plane)) * 0.5f : xy(p);
  }
};

inline float sampleCoarseUnderground(const float *values, int localX,
                                     int worldY, int localZ)
{
  return CoarseUndergroundColumn(localX, localZ).sample(values, worldY);
}

// Single shared carving rule for core, shell, and cave-lake floor search.
// Preserves exact condition order while lazily evaluating 3D/coarse fields and region.
template <typename CaveFn, typename RavineFn, typename RegionFn, typename CoarseFn>
inline bool shouldCarveUnderground(int worldY, int terrainHeight,
                                   CaveFn &&caveVal, RavineFn &&ravineVal,
                                   bool hasUndergroundNoise,
                                   RegionFn &&getRegion,
                                   CoarseFn &&sampleCoarse)
{
  const float heightRatio =
      std::clamp(static_cast<float>(worldY - TerrainGenerator::SEA_LEVEL) /
                     64.0f,
                 0.0f, 1.0f);
  const float cheeseThreshold = 0.62f + heightRatio * 0.35f;
  if (caveVal() > cheeseThreshold)
    return true;
  const float ravineThreshold = 0.81f + heightRatio * 0.15f;
  if (ravineVal() > ravineThreshold)
    return true;

  const int cover = terrainHeight - worldY;
  if (!hasUndergroundNoise || cover < 7)
    return false;

  const Underground &region = getRegion();
  if (worldY < 63 && (region.openings & (uint64_t{1} << worldY)))
    return true;

  const float depthFactor =
      1.0f - std::clamp(static_cast<float>(worldY) /
                            static_cast<float>(UNDERGROUND_NOISE_MAX_Y),
                        0.0f, 1.0f);
  const float spaghettiThreshold = 0.735f - depthFactor * 0.06f - region.tunnelBias;
  if (sampleCoarse(s_genBuffers.spaghettiA.data()) > spaghettiThreshold &&
      sampleCoarse(s_genBuffers.spaghettiB.data()) > spaghettiThreshold)
    return true;

  if (worldY < LARGE_CAVERN_MAX_Y && cover >= 10)
  {
    const float ceilingFade =
        std::clamp(static_cast<float>(LARGE_CAVERN_MAX_Y - worldY) / 16.0f,
                   0.0f, 1.0f);
    const float cavernThreshold = std::lerp(0.74f, 0.60f, ceilingFade);
    if (sampleCoarse(s_genBuffers.cavern.data()) > cavernThreshold - region.chamberBias)
      return true;
  }

  return false;
}

inline bool shouldCarveCave(int worldY, int terrainHeight, float cave,
                           float ravine, float spaghettiA, float spaghettiB,
                           float cavern, bool hasUndergroundNoise,
                           const Underground &region = {})
{
  const float heightRatio =
      std::clamp(static_cast<float>(worldY - TerrainGenerator::SEA_LEVEL) /
                     64.0f,
                 0.0f, 1.0f);
  const float cheeseThreshold = 0.62f + heightRatio * 0.35f;
  const float ravineThreshold = 0.81f + heightRatio * 0.15f;
  if (cave > cheeseThreshold || ravine > ravineThreshold)
    return true;

  const int cover = terrainHeight - worldY;
  if (!hasUndergroundNoise || cover < 7)
    return false;

  if (worldY < 63 && (region.openings & (uint64_t{1} << worldY)))
    return true;

  const float depthFactor =
      1.0f - std::clamp(static_cast<float>(worldY) /
                            static_cast<float>(UNDERGROUND_NOISE_MAX_Y),
                        0.0f, 1.0f);
  const float spaghettiThreshold = 0.735f - depthFactor * 0.06f - region.tunnelBias;
  if (spaghettiA > spaghettiThreshold && spaghettiB > spaghettiThreshold)
    return true;

  if (worldY < LARGE_CAVERN_MAX_Y && cover >= 10)
  {
    const float ceilingFade =
        std::clamp(static_cast<float>(LARGE_CAVERN_MAX_Y - worldY) / 16.0f,
                   0.0f, 1.0f);
    const float cavernThreshold = std::lerp(0.74f, 0.60f, ceilingFade);
    if (cavern > cavernThreshold - region.chamberBias)
      return true;
  }

  return false;
}

inline bool isMountainBiome(BiomeType biome)
{
  return biome == BIOME_MOUNTAINS || biome == BIOME_SNOWY_MOUNTAINS ||
         biome == BIOME_GLACIER;
}

// Protect beds and the sides of abrupt underwater steps. Read the same
// eroded halo for core voxels, border replicas and vegetation support.
inline int surfaceWaterLevel(int i)
{
  return std::max(TerrainGenerator::SEA_LEVEL, int(s_genBuffers.river[i]));
}

inline float perturbation(int i)
{
  if (s_genBuffers.river[i] != 0.f) return 0.f;
  return TerrainGenerator::getBiomeConfig(s_genBuffers.extBiomes[i]).surfacePerturbAmp;
}

struct BedSeal
{
  int base = CHUNK_HEIGHT;
  int top = 0;
  bool contains(int y) const { return y >= base && y <= top; }
};

inline BedSeal bedSeal(int i)
{
  BedSeal seal;
  for (int offset : {0, -1, 1, -EXT_SIZE, EXT_SIZE})
  {
    const int j = i + offset;
    const int level = surfaceWaterLevel(j);
    int h = s_genBuffers.extHeights[j];
    if (h <= level + 12) h -= int(std::ceil(perturbation(j)));
    if (h >= level) continue;
    seal.base = std::min(seal.base, h - std::min(12, 5 + (level - h) / 4) + 1);
    seal.top = std::max(seal.top, level);
  }
  return seal;
}

struct CaveColumn
{
  BedSeal seal;
  uint64_t water;
  uint64_t lining;

  bool inLake(int y) const { return y <= 36 && (water & (uint64_t{1} << y)); }
};

inline CaveColumn caveColumn(int i)
{
  const auto &lake = s_genBuffers.lake;
  const uint64_t water = lake[i];
  // Preserve native rock on every side and underneath, including where
  // an adjacent column is owned by a different chunk. The top stays open.
  const uint64_t shell = (water >> 1) | lake[i-1] | lake[i+1] |
                         lake[i-EXT_SIZE] | lake[i+EXT_SIZE];
  return {bedSeal(i), water, shell & ~water};
}

inline bool caveFillUsesRock(int worldY, const CaveColumn &column)
{
  return column.seal.contains(worldY) ||
         (worldY <= 36 && (column.lining & (uint64_t{1} << worldY)));
}

inline TextureType caveVoidAt(int worldY, BiomeType biome, float aquifer,
                              const CaveColumn &column)
{
  if (worldY <= 36 && (column.water & (uint64_t{1} << worldY)))
    return TextureType::WATER;
  // A global deep lava table creates lakes without ever overlapping water.
  if (worldY <= 11)
    return TextureType::LAVA;

  // Volcanic columns may contain isolated, deeper-than-surface lava pockets.
  if (biome == BIOME_VOLCANIC && worldY <= 24 && aquifer < -0.58f)
    return TextureType::LAVA;

  return TextureType::AIR;
}

inline TextureType caveFillAt(int worldY, BiomeType biome, float aquifer,
                              const CaveColumn &column, TextureType rock)
{
  return caveFillUsesRock(worldY, column)
             ? rock
             : caveVoidAt(worldY, biome, aquifer, column);
}

template <typename SurfaceFn, typename SolidFn, typename RegionFn, typename CoarseFn>
inline TextureType resolveColumnVoxel(
    int y, int terrainHeight, BiomeType biome, int waterLevel,
    float aquifer, float perturbAmp, bool inNoiseBand,
    bool hasUndergroundNoise, int noiseIndex,
    SurfaceFn &&surfaceNoise, const float *cave, const float *ravine,
    const CaveColumn &column,
    SolidFn &&solidVoxel, RegionFn &&getRegion, CoarseFn &&sampleCoarse)
{
  if (y <= TerrainGenerator::BEDROCK_LEVEL)
    return TextureType::BEDROCK;

  float density = static_cast<float>(terrainHeight - y);
  if (inNoiseBand && perturbAmp > 0.0f && density >= -SurfaceNoiseBand::kAbove &&
      density <= SurfaceNoiseBand::kBelow)
  {
    const float distToSurface = std::abs(density);
    const float blend = std::max(0.0f, 1.0f - distToSurface / 12.0f);
    density += surfaceNoise() * perturbAmp * blend;
  }

  if (density < 0.0f && density != -1.0f)
  {
    if (y <= waterLevel)
    {
      if ((biome == BIOME_FROZEN_OCEAN || biome == BIOME_FROZEN_RIVER) &&
          y == waterLevel)
        return TextureType::ICE;
      return TextureType::WATER;
    }
    return TextureType::AIR;
  }

  if (density >= 0.0f && inNoiseBand &&
      (column.inLake(y) || shouldCarveUnderground(
           y, terrainHeight,
           [&]() { return cave[noiseIndex]; },
           [&]() { return ravine[noiseIndex]; },
           hasUndergroundNoise, getRegion, sampleCoarse)))
  {
    return caveFillUsesRock(y, column)
               ? solidVoxel(y, density)
               : caveVoidAt(y, biome, aquifer, column);
  }

  return solidVoxel(y, density);
}

} // namespace

BiomeType TerrainGenerator::resolveSurfaceBiome(
    BiomeType biome, int height, float altitude,
    float temperature, float humidity, float erosion,
    float flora, float weirdness, uint32_t hash)
{
  const auto &cfg = getBiomeConfig(biome);
  const auto low = biome == BIOME_MOUNTAINS
      ? worldgen::lowland(temperature, humidity, erosion, flora, weirdness, altitude, SEA_LEVEL)
      : biome;
  const float mountain = cfg.hasSnow || cfg.palette == worldgen::Palette::Marine || biome == BIOME_VOLCANIC
      ? 0.f : worldgen::mountainWeight(temperature, altitude);
  const auto edge = worldgen::ecotone(low, humidity, erosion, flora);
  const auto &other = getBiomeConfig(edge.neighbor);
  if (height <= SEA_LEVEL + 2 ||
      !worldgen::canExchangeSurface(cfg.palette, cfg.hasSnow, other.palette, other.hasSnow))
    return biome;
  return float(hash >> 16) < mountain * 65536.f ? BIOME_MOUNTAINS
      : float(hash & 0xffffu) < edge.weight * 65536.f ? edge.neighbor : low;
}

TerrainGenerator::SurfaceMaterial TerrainGenerator::resolveSurfaceMaterial(
    BiomeType biome, BiomeType surfaceBiome, int height,
    float humidity, float river, uint32_t hash)
{
  if (river < -0.90f && humidity < 0.25f && height < 150)
  {
    const auto &cfg = getBiomeConfig(biome);
    if (!cfg.hasSnow && cfg.palette != worldgen::Palette::Marine &&
        hash % 5u != 0u)
      return {surfaceBiome, true};
  }
  return {surfaceBiome, false};
}

// A sediment veneer changes only the top block. Community stays intact.
TerrainGenerator::SurfaceMaterial TerrainGenerator::surfaceMaterial(int i, int x, int z, int seed)
{
  const auto &b = s_genBuffers;
  const uint32_t hash = treeHash(x, z, seed + 35000);
  return resolveSurfaceMaterial(b.extBiomes[i], b.extSurfaceBiomes[i],
                                b.extHeights[i], b.humidity[i], b.river[i], hash);
}

TerrainGenerator &TerrainGenerator::getThreadLocal(int seed)
{
  if (!s_genBuffers.generator || s_genBuffers.generator->getSeed() != seed)
  {
    s_genBuffers.generator = std::make_unique<TerrainGenerator>(seed);
  }
  return *s_genBuffers.generator;
}

// =============================================
// CHUNK GENERATION
// =============================================

ChunkData TerrainGenerator::generateChunk(int chunkX, int chunkZ)
{
  // Owning convenience wrapper (tests/tools): allocate fresh storage and
  // generate into it. The streaming hot path uses generateChunkInto() with
  // caller-owned reusable storage instead.
  ChunkData chunkData;
  chunkData.voxels.resize(CHUNK_VOLUME);
  chunkData.borderVoxels.assign(kBorderVoxelCount, static_cast<uint8_t>(AIR));

  ChunkNeighborBorders compactBorders{};
  ChunkGenerationTarget target{
      .voxels = std::span<Voxel, CHUNK_VOLUME>(chunkData.voxels),
      .borders = &compactBorders,
      .biomes = chunkData.biomes,
      .heightMap = chunkData.heightMap,
      .grassColors = chunkData.grassColors,
      .foliageColors = chunkData.foliageColors};
  generateChunkInto(chunkX, chunkZ, target);

  // Expand the compact border output into the owning dense layout expected
  // by the test/tool API. Faces plus corner columns are the only cells the
  // generator ever writes; everything else stays AIR.
  auto expandFace = [&chunkData](const std::array<uint8_t, CHUNK_HEIGHT * CHUNK_SIZE> &face,
                                 int borderX, bool faceIsX)
  {
    for (int y = 0; y < static_cast<int>(CHUNK_HEIGHT); ++y)
      for (int t = 0; t < static_cast<int>(CHUNK_SIZE); ++t)
      {
        const uint8_t type = face[static_cast<size_t>(y) * CHUNK_SIZE + t];
        if (type == static_cast<uint8_t>(AIR))
          continue;
        const int lx = faceIsX ? borderX : t;
        const int lz = faceIsX ? t : borderX;
        chunkData.borderVoxels[(y + 1) * 18 * 18 + (lz + 1) * 18 + (lx + 1)] = type;
      }
  };
  expandFace(compactBorders.west, -1, true);
  expandFace(compactBorders.east, CHUNK_SIZE, true);
  expandFace(compactBorders.south, -1, false);
  expandFace(compactBorders.north, CHUNK_SIZE, false);
  const std::pair<int, int> corners[4] = {{-1, -1}, {CHUNK_SIZE, -1}, {-1, CHUNK_SIZE}, {CHUNK_SIZE, CHUNK_SIZE}};
  const std::array<uint8_t, CHUNK_HEIGHT> *cornerCols[4] = {
      &compactBorders.cornerSW, &compactBorders.cornerSE,
      &compactBorders.cornerNW, &compactBorders.cornerNE};
  for (size_t c = 0; c < 4; ++c)
    for (int y = 0; y < static_cast<int>(CHUNK_HEIGHT); ++y)
    {
      const uint8_t type = (*cornerCols[c])[static_cast<size_t>(y)];
      if (type == static_cast<uint8_t>(AIR))
        continue;
      chunkData.borderVoxels[(y + 1) * 18 * 18 + (corners[c].second + 1) * 18 + (corners[c].first + 1)] = type;
    }
  return chunkData;
}

void TerrainGenerator::generateChunkInto(int chunkX, int chunkZ,
                                         const ChunkGenerationTarget &target)
{
  using Clock = std::chrono::steady_clock;
  const auto totalStart =
      m_activeProfile ? Clock::now() : Clock::time_point{};

  // Issue #483: clamp extreme public chunk origins to the supported coordinate
  // domain so downstream + NOISE_OFFSET, +/- evalRadius, and cx * cell math
  // never overflows signed 32-bit integers.
  constexpr int kWorldGenCoordLimit = 1000000000;
  chunkX = std::clamp(chunkX, -kWorldGenCoordLimit, kWorldGenCoordLimit);
  chunkZ = std::clamp(chunkZ, -kWorldGenCoordLimit, kWorldGenCoordLimit);

  // Reset semantics: the destination storage is reused across pooled
  // chunks, so fully re-initialize every field before generating. Nothing
  // from a previously generated chunk may leak into this one.
  std::fill(target.voxels.begin(), target.voxels.end(),
            Voxel{TextureType::AIR});
  target.borders->resetToAir(); // zero would be BEDROCK, not AIR
  std::fill(target.biomes.begin(), target.biomes.end(),
            static_cast<BiomeType>(0));
  std::fill(target.heightMap.begin(), target.heightMap.end(), 0);
  std::fill(target.grassColors.begin(), target.grassColors.end(), 0u);
  std::fill(target.foliageColors.begin(), target.foliageColors.end(), 0u);

  // Generate the main chunk data
  generateChunkBatch(target, chunkX, chunkZ);

  const auto borderStart = m_activeProfile ? Clock::now() : Clock::time_point{};
  generateChunkBorders(target, chunkX, chunkZ);
  const auto vegetationStart = m_activeProfile ? Clock::now() : Clock::time_point{};
  if (m_activeProfile)
    m_activeProfile->borderMs += std::chrono::duration<double, std::milli>(vegetationStart - borderStart).count();
  if (target.substrateHeights)
    std::copy(target.heightMap.begin(), target.heightMap.end(), target.substrateHeights->begin());
  if (target.beforeLandmark)
    std::copy(target.voxels.begin(), target.voxels.end(), target.beforeLandmark->begin());
  const auto plan = nearbyLandmark(chunkX, chunkZ);
  generateVegetation(target, chunkX, chunkZ, plan ? &*plan : nullptr);
  if (m_activeProfile)
  {
    m_activeProfile->vegetationMs +=
        std::chrono::duration<double, std::milli>(Clock::now() - vegetationStart)
            .count();
    m_activeProfile->totalMs +=
        std::chrono::duration<double, std::milli>(Clock::now() - totalStart)
            .count();
    ++m_activeProfile->chunks;
  }
}

ChunkData TerrainGenerator::generateChunkProfiled(
    int chunkX, int chunkZ, TerrainGenerationProfile &profile)
{
  TerrainGenerationProfile *previous = m_activeProfile;
  m_activeProfile = &profile;
  try
  {
    ChunkData result = generateChunk(chunkX, chunkZ);
    m_activeProfile = previous;
    return result;
  }
  catch (...)
  {
    m_activeProfile = previous;
    throw;
  }
}

void TerrainGenerator::generateChunkIntoWithAnchors(
    int chunkX, int chunkZ, const ChunkGenerationTarget &target,
    std::vector<worldgen::AcceptedTreeAnchor> &outAnchors)
{
  auto *previous = m_activeAnchorSink;
  m_activeAnchorSink = &outAnchors;
  try
  {
    generateChunkInto(chunkX, chunkZ, target);
  }
  catch (...)
  {
    m_activeAnchorSink = previous;
    throw;
  }
  m_activeAnchorSink = previous;
}

namespace
{
  struct ProvinceSite
  {
    float x, z, jitterX, jitterZ, uplift, fragmentation;
    uint32_t id;
  };
  // One stencil per worker, keyed by the full seed and rotated cell.
  struct ProvinceStencil
  {
    int seed, x, z;
    std::array<ProvinceSite, 9> sites;
  };
  thread_local ProvinceStencil provinceStencil{0, std::numeric_limits<int>::max(), 0, {}};
}

TerrainGenerator::Province TerrainGenerator::provinceAt(int x, int z) const
{
  // Rotate before flooring so negative coordinates have the same site layout.
  const double u = (0.8 * x + 0.6 * z) / 1536.0;
  const double v = (0.8 * z - 0.6 * x) / 1536.0;
  const int ix = int(std::floor(u)), iz = int(std::floor(v));
  const float fx = float(u - ix), fz = float(v - iz);
  Province result{};
  float total = 0.f, nearest = 2.f;
  // Site offsets in [0.28,0.72]. The home site is within 1.02 cells,
  // and every omitted site is >=1.28 away, beyond the smooth cutoff.
  auto &last = provinceStencil;
  if (last.seed != m_seed || last.x != ix || last.z != iz)
  {
    last.seed = m_seed;
    last.x = ix;
    last.z = iz;
    int index = 0;
    for (int j = -1; j <= 1; ++j)
      for (int i = -1; i <= 1; ++i)
      {
        uint32_t h = uint32_t(m_seed) ^ (uint32_t(ix + i) * 0x9e3779b9u)
                                      ^ (uint32_t(iz + j) * 0x85ebca6bu);
        h ^= h >> 16;
        h *= 0x7feb352du;
        h ^= h >> 15;
        h *= 0x846ca68bu;
        h ^= h >> 16;
        auto trait = [h](int shift) { return float((h >> shift) & 255u) * (2.f / 255.f) - 1.f; };
        last.sites[index++] = {float(i), float(j), 0.22f * trait(0), 0.22f * trait(8),
                               trait(16), trait(24), h ? h : 1u};
      }
  }
  for (const ProvinceSite &site : last.sites)
  {
    const float dx = fx - site.x - 0.5f - site.jitterX;
    const float dz = fz - site.z - 0.5f - site.jitterZ;
    const float d2 = dx * dx + dz * dz;
    if (d2 < nearest)
    {
      nearest = d2;
      result.id = site.id;
    }
    const float t = std::max(0.f, 1.5625f - d2);
    const float weight = t * t * t;
    total += weight;
    result.uplift += weight * site.uplift;
    result.fragmentation += weight * site.fragmentation;
  }
  result.uplift /= total;
  result.fragmentation /= total;
  return result;
}

static float composeContinent(float macro, float detail, TerrainGenerator::Province p)
{
  // Broken shelves retain more of the warped five-octave coastline.
  return 0.57f * macro + (0.54f + 0.32f * p.fragmentation) * detail
         + 0.15f * p.uplift - 0.065f;
}

static TerrainGenerator::GeographySample geographyFrom(
    float composedContinentality, TerrainGenerator::Province p)
{
  const float land = worldgen::landFactor(composedContinentality);
  const float shelf = worldgen::shelfFactor(composedContinentality);
  return {composedContinentality, p.id, p.uplift, p.fragmentation, land, shelf};
}

TerrainGenerator::GeographySample TerrainGenerator::sampleGeography(int worldX, int worldZ) const
{
  const float px = float(worldX) + NOISE_OFFSET;
  const float pz = float(worldZ) + NOISE_OFFSET;
  const Province p = provinceAt(worldX, worldZ);
  const float composed = composeContinent(
      m_macroNoise->GenSingle2D(px, pz, m_seed ^ 0x3175),
      m_continentalNoise->GenSingle2D(px, pz, m_seed),
      p);
  return geographyFrom(composed, p);
}

worldgen::GeologySample TerrainGenerator::sampleGeology(int worldX, int worldZ) const
{
  return worldgen::sampleGeology(worldX, worldZ, m_seed);
}

TextureType TerrainGenerator::sampleSurfaceBlock(int worldX, int worldZ,
                                                 const SurfaceContext &ctx) const
{
  return getVoxelTypeAt(worldX, ctx.postErosionHeight, worldZ,
                        ctx.postErosionHeight, ctx.biome,
                        ctx.temperature, ctx.humidity, ctx.slope,
                        0.0f, SurfaceMaterial{ctx.surfaceBiome, ctx.sediment},
                        ctx.effectiveWaterLevel, ctx.geology);
}

TextureType TerrainGenerator::sampleSurfaceBlock(int worldX, int worldZ) const
{
  return sampleSurfaceBlock(worldX, worldZ, sampleSurfaceContext(worldX, worldZ));
}

size_t TerrainGenerator::provinceCacheBytes()
{
  return sizeof(ProvinceStencil);
}

void TerrainGenerator::sampleTerrainColumnFields(
    const TerrainColumnBuffers &buffers,
    int extStartX, int extStartZ,
    int extWidth, int extHeight) const
{
  constexpr float step = 1.f;
  assert(extWidth > 0);
  assert(extHeight > 0);
  assert(buffers.continental != nullptr);
  assert(buffers.erosion != nullptr);
  assert(buffers.peaksValleys != nullptr);
  assert(buffers.ridge != nullptr);
  assert(buffers.temperature != nullptr);
  assert(buffers.humidity != nullptr);
  assert(buffers.weirdness != nullptr);
  assert(buffers.river != nullptr);

  using Clock = std::chrono::steady_clock;
  const auto noise2DStart =
      m_activeProfile ? Clock::now() : Clock::time_point{};

  m_continentalNoise->GenUniformGrid2D(buffers.continental, extStartX, extStartZ,
                                       extWidth, extHeight, step, m_seed);
  // Reuse the height destination until calculateTerrainHeights overwrites it.
  m_macroNoise->GenUniformGrid2D(buffers.heightMap, extStartX, extStartZ,
                                extWidth, extHeight, step, m_seed ^ 0x3175);
  for (int z = 0; z < extHeight; ++z)
    for (int x = 0; x < extWidth; ++x)
    {
      const int i = z * extWidth + x;
      const auto p = provinceAt(extStartX - int(NOISE_OFFSET) + x,
                                extStartZ - int(NOISE_OFFSET) + z);
      // River levels and erosion scratch are unused until after composition.
      buffers.river[i] = p.uplift;
      buffers.erosionTemp[i] = p.fragmentation;
      buffers.continental[i] = composeContinent(buffers.heightMap[i], buffers.continental[i], p);
    }
  m_erosionNoise->GenUniformGrid2D(buffers.erosion, extStartX, extStartZ,
                                   extWidth, extHeight, step, m_seed + 1000);
  m_peaksValleysNoise->GenUniformGrid2D(buffers.peaksValleys, extStartX, extStartZ,
                                        extWidth, extHeight, step, m_seed + 2000);
  m_ridgeNoise->GenUniformGrid2D(buffers.ridge, extStartX, extStartZ,
                                 extWidth, extHeight, step, m_seed + 3000);
  m_temperatureNoise->GenUniformGrid2D(buffers.temperature, extStartX, extStartZ,
                                       extWidth, extHeight, step, m_seed + 6000);
  m_humidityNoise->GenUniformGrid2D(buffers.humidity, extStartX, extStartZ,
                                    extWidth, extHeight, step, m_seed + 7000);
  m_weirdnessNoise->GenUniformGrid2D(buffers.weirdness, extStartX, extStartZ,
                                     extWidth, extHeight, step, m_seed + 8000);
  if (m_activeProfile)
    m_activeProfile->noise2DMs +=
        std::chrono::duration<double, std::milli>(Clock::now() - noise2DStart)
            .count();
}

TerrainGenerator::ReliefSample TerrainGenerator::reliefAt(int x, int z, float *humidity) const
{
  const auto geo = sampleGeography(x, z);
  const float px = float(x) + NOISE_OFFSET, pz = float(z) + NOISE_OFFSET;
  const float air = m_temperatureNoise->GenSingle2D(px, pz, m_seed + 6000);
  const float wet = m_humidityNoise->GenSingle2D(px, pz, m_seed + 7000);
  const auto relief = composeRelief(geo.continentality, geo.uplift, geo.fragmentation,
      m_erosionNoise->GenSingle2D(px, pz, m_seed + 1000),
      m_peaksValleysNoise->GenSingle2D(px, pz, m_seed + 2000),
      m_ridgeNoise->GenSingle2D(px, pz, m_seed + 3000),
      m_weirdnessNoise->GenSingle2D(px, pz, m_seed + 8000),
      air, wet);
  if (humidity)
    *humidity = worldgen::baseClimate(
        m_regionalClimate->GenSingle2D(px, pz, m_seed ^ 0x4791),
        m_regionalClimate->GenSingle2D(px, pz, m_seed ^ 0x53ad),
        air, wet, geo.continentality, relief.height - SEA_LEVEL).humidity;
  return relief;
}

TerrainGenerator::ReliefSample TerrainGenerator::sampleRelief(int x, int z) const
{
  x = std::clamp(x, -kReliefColumnLimit, kReliefColumnLimit);
  z = std::clamp(z, -kReliefColumnLimit, kReliefColumnLimit);
  auto sample = reliefAt(x, z);
  for (int d : {-1, 1})
    sample.slope = std::max({sample.slope, std::abs(sample.height - reliefAt(x + d, z).height),
                             std::abs(sample.height - reliefAt(x, z + d).height)});
  return sample;
}

auto TerrainGenerator::drainage() const
{
  auto terrain = [this](int x, int z) {
    worldgen::DrainageSample sample;
    sample.height = reliefAt(x, z, &sample.humidity).height;
    return sample;
  };
  auto height = [this](int x, int z) { return reliefAt(x, z).height; };
  return worldgen::Drainage(m_seed, SEA_LEVEL, terrain, height);
}

worldgen::DrainageNode TerrainGenerator::drainageNode(int cellX, int cellZ) const
{
  return drainage().node(cellX, cellZ);
}

void TerrainGenerator::resetDiagnosticCaches()
{
  provinceStencil.x = std::numeric_limits<int>::max();
  worldgen::resetDrainageCache();
  worldgen::resetGeologyCache();
}

// Rasterize after thermal erosion so a steep bank cannot dump material
// back into a channel. Positive river values are integer water levels,
// negative values are dry bank influence. Reuse erosion scratch for relief.
void TerrainGenerator::shapeRivers(const TerrainColumnBuffers &b, int x0, int z0,
                                   int w, int h, DrainageSamples *samples) const
{
  if (samples) *samples = {};
  // Relief has consumed its raw accents and ridge axis. Reuse the three
  // dead grids for regional air, moisture and an independent floristic field.
  const int nx = x0 + int(NOISE_OFFSET), nz = z0 + int(NOISE_OFFSET);
  auto *regionalAir = b.river;
  auto *regionalMoisture = b.erosionTemp;
  auto *flora = b.ridge;
  m_regionalClimate->GenUniformGrid2D(regionalAir, nx, nz, w, h, 1.f, m_seed ^ 0x4791);
  m_regionalClimate->GenUniformGrid2D(regionalMoisture, nx, nz, w, h, 1.f, m_seed ^ 0x53ad);
  m_regionalClimate->GenUniformGrid2D(flora, nx, nz, w, h, 1.f, m_seed ^ 0x645b);
  for (int i = 0; i < w * h; ++i)
  {
    const auto climate = worldgen::baseClimate(regionalAir[i], regionalMoisture[i],
        b.temperature[i], b.humidity[i], b.continental[i], b.heightMap[i] - SEA_LEVEL);
    b.temperature[i] = climate.temperature;
    b.humidity[i] = climate.humidity;
  }
  std::copy_n(b.heightMap, w * h, b.erosionTemp);
  std::fill_n(b.river, w * h, 0.f);
  const int x1 = x0 + w - 1, z1 = z0 + h - 1;
  // Channel support <= 20 bend + 12 meander + 18 fan + 15 radius
  // + 24 shoulder + 12 mouth drift + 10 lowland sway. Basin support
  // <= 59 radius + 18 shoreline variation + 24 shoulder.
  constexpr int pad = 118;
  constexpr int margin = pad - worldgen::junctionInset; // minimum inset of a junction
  const auto graph = drainage();
  const int minX = worldgen::drainageCell(x0 - margin) - 1;
  const int minZ = worldgen::drainageCell(z0 - margin) - 1;
  const int maxX = worldgen::drainageCell(x1 + margin) + 1;
  const int maxZ = worldgen::drainageCell(z1 + margin) + 1;
  for (int cz = minZ; cz <= maxZ; ++cz)
    for (int cx = minX; cx <= maxX; ++cx)
    {
      const auto link = graph.link(cx, cz);
      if (link.elevation <= SEA_LEVEL) continue;
      const auto d = graph.link(cx + link.dx, cz + link.dz);
      if (std::min(link.x, d.x) > x1 + pad || std::max(link.x, d.x) < x0 - pad ||
          std::min(link.z, d.z) > z1 + pad || std::max(link.z, d.z) < z0 - pad) continue;
      // Project the query rectangle onto the transverse axis before
      // accumulating a distant diagonal catchment. One block of slack
      // covers float projection rounding.
      const float dx = float(d.x - link.x), dz = float(d.z - link.z);
      const float cross2 = dx * float((z0 - link.z) + (z1 - link.z))
                         - dz * float((x0 - link.x) + (x1 - link.x));
      if (std::abs(cross2) > std::abs(dx) * h + std::abs(dz) * w
          + 2.f * (pad + 1) * std::sqrt(dx * dx + dz * dz)) continue;
      const auto a = graph.node(cx, cz);
      const bool lake = a.terminal();
      const bool dry = !a.active(SEA_LEVEL);
      if (dry && (lake || a.discharge < 2 || a.runoff > 1)) continue;
      const bool mouth = d.elevation <= SEA_LEVEL;
      const int drop = a.level - d.level;
      const bool falls = drop >= 18 && (a.hash & 3u) == 0;
      const int steps = std::clamp(drop, 1, falls ? 3 : 16);
      const auto corridor = worldgen::ReachCorridor::from(a, d, SEA_LEVEL);
      const float span = corridor.span;
      const float ux = corridor.ux, uz = corridor.uz;
      const float width = corridor.width;
      const float tarn = a.tarn() ? 12.f + float(a.hash % 8) : 0.f;
      const float shoulder = dry ? 4.f : 8.f + a.order() * 4.f;
      const bool split = corridor.split;
      const float spread = lake ? 18.f : std::abs(a.bend) + std::abs(corridor.meander)
          + corridor.sway + (split ? 30.f : 0.f) + 1.f;
      const int reach = int(std::ceil(width + std::max(spread, tarn + 1.f) + shoulder));
      const int left = std::max(x0, std::min(a.x, d.x) - reach);
      const int right = std::min(x1, std::max(a.x, d.x) + reach);
      const int front = std::max(z0, std::min(a.z, d.z) - reach);
      const int back = std::min(z1, std::max(a.z, d.z) + reach);
      for (int z = front; z <= back; ++z)
        for (int x = left; x <= right; ++x)
        {
          const int i = (z - z0) * w + x - x0;
          const float cross = float(z - a.z) * ux - float(x - a.x) * uz;
          if (std::abs(cross) > reach) continue;
          const float along = float(x - a.x) * ux + float(z - a.z) * uz;
          const float t = lake ? 0.f : std::clamp(along / span, 0.f, 1.f);
          // Straighten the approaches to a junction. Converging reaches
          // should share a pool before their banks overlap at unequal levels.
          // Secondary lowland bends vanish at the sampled quarter
          // points. Their length varies with the reach and its seed.
          const float center = corridor.centerOffset(t);
          const float fan = corridor.estuaryFan(t);
          // Skew the bar and favor one arm. The two distributaries
          // share stage and rejoin before the outlet.
          const float drift = corridor.estuaryDrift(fan, t, b.erosion[i]);
          const float side = cross - center - drift;
          const float lateral = std::abs(side) - fan * (width + 3.f);
          const float end = along - t * span;
          float distance = std::sqrt(lateral * lateral + end * end);
          const float noise = std::clamp(b.weirdness[i], -1.f, 1.f);
          float shore = 0.f;
          if (lake)
          {
            // Rotate the long axis and pinch coves into the shoreline.
            const float axis = (a.hash & 1u) ? cross : along;
            const float minor = (a.hash & 1u) ? along : cross;
            const float skew = minor + ((a.hash & 2u) ? 0.35f : -0.35f) * axis;
            distance = std::sqrt(distance * distance + skew * skew);
            // Long embayments on one axis, shorter coves on the other.
            shore = width * (0.18f * std::sin(axis * 4.5f / width + noise)
                + 0.12f * std::sin(minor * 6.f / width - noise));
          }
          // A perched source basin spills into the first reach before
          // its first drop. The upstream cap and taper share one stage.
          const float pool = tarn * (1.f - worldgen::blend(0.f, 0.09f, t));
          const float radius = pool + corridor.armRadius(fan, side > 0.f)
              + (lake ? shore : noise * 0.45f);
          const float bank = distance - radius;
          if (bank > shoulder) continue;
          if (dry)
          {
            // An intermittent wash only cuts dry ground. It never writes
            // stage or supplies the positive riparian moisture feedback.
            if (b.river[i] == 0.f && b.heightMap[i] > SEA_LEVEL + 2)
              b.heightMap[i] -= 1.5f * (1.f - worldgen::blend(0.f, shoulder, bank));
            continue;
          }
          const float grade = t < 0.25f ? a.firstGrade * worldgen::blend(0.09f, 0.25f, t)
              : t < 0.5f ? std::lerp(a.firstGrade, a.midGrade, worldgen::blend(0.25f, 0.5f, t))
              : t < 0.75f ? std::lerp(a.midGrade, a.lastGrade, worldgen::blend(0.5f, 0.75f, t))
              : std::lerp(a.lastGrade, 1.f, worldgen::blend(0.75f, mouth ? 0.82f : 0.91f, t));
          const int step = int(std::round(grade * steps));
          const int level = a.level - (step * drop + steps / 2) / steps;
          const float raw = b.erosionTemp[i];
          // Mark the submerged continuation as wet as well. Otherwise the
          // bank stencil raises a dam between the last step and open sea.
          if (raw < SEA_LEVEL - 2 && level == SEA_LEVEL)
          {
            if (bank <= 0.f)
            {
              b.river[i] = float(SEA_LEVEL);
              b.heightMap[i] = raw;
              // The submerged mouth belongs to generic marine optics.
              // Clear any earlier overlapping inland-flow sample.
              publishDrainageLatticeSample(samples, x - x0 - EXT_CORE_OFFSET, z - z0 - EXT_CORE_OFFSET, {});
            }
            continue;
          }
          if (bank <= 0.f)
          {
            const int depth = 2 + int((1.f - distance / radius) * (lake ? width * 0.26f : a.order() * 1.5f + pool * 0.28f));
            // Merge at the lower stage so the deeper tributary cannot
            // dam the other stream as their rasterized footprints meet.
            if (b.river[i] <= 0.f || level < b.river[i])
            {
              b.heightMap[i] = float(level - depth);
              b.river[i] = float(level);
              // Equal-stage ties preserve the first published flow,
              // just as an equal-stage overlap keeps its water level.
              if (samples)
              {
                const int lx = x - x0 - EXT_CORE_OFFSET, lz = z - z0 - EXT_CORE_OFFSET;
                if ((lx == 0 || lx == 8) && (lz == 0 || lz == 8))
                {
                  const float speed = lake ? 0.f : std::clamp(50.f + 4.f * drop, 50.f, 127.f);
                  publishDrainageLatticeSample(samples, lx, lz,
                      {int8_t(std::round(ux * speed)), int8_t(std::round(uz * speed)), lake});
                }
              }
            }
            else if (level == b.river[i])
              b.heightMap[i] = std::min(b.heightMap[i], float(level - depth));
          }
          else
          {
            const float influence = 1.f - worldgen::blend(0.f, shoulder, bank);
            if (b.river[i] > 0.f || influence <= -b.river[i]) continue;
            b.river[i] = -influence;
            const float slope = drop > 10 ? 0.8f : 0.24f - 0.18f * b.humidity[i];
            b.heightMap[i] = std::lerp(raw, level + 0.5f + bank * slope, influence);
          }
        }
    }

  // Close the sides and extend the high column down into the plunge pool
  // at a fall. Only the immutable level field participates in this stencil.
  for (int z = 1; z < h - 1; ++z)
    for (int x = 1; x < w - 1; ++x)
    {
      const int i = z * w + x;
      // One-way feedback. No channel decision reads enriched moisture.
      const float proximity = b.river[i] > 0.f ? 1.f : -b.river[i];
      b.humidity[i] = worldgen::riparianMoisture(b.humidity[i], proximity);
      for (int j : {i - 1, i + 1, i - w, i + w})
      {
        if (b.river[j] <= 0.f) continue;
        if (b.river[i] > 0.f)
          b.heightMap[i] = std::min(b.heightMap[i], b.river[j] - 1.f);
        else if (b.river[j] > SEA_LEVEL)
          b.heightMap[i] = std::max(b.heightMap[i], b.river[j]);
      }
    }
}

void TerrainGenerator::calculateTerrainHeights(
    const TerrainColumnBuffers &buffers,
    int extWidth, int extHeight) const
{
  assert(extWidth > 0);
  assert(extHeight > 0);
  assert(buffers.heightMap != nullptr);
  assert(buffers.continental != nullptr);
  assert(buffers.erosion != nullptr);
  assert(buffers.peaksValleys != nullptr);
  assert(buffers.ridge != nullptr);
  assert(buffers.river != nullptr);
  assert(buffers.weirdness != nullptr);

  const size_t totalPoints = static_cast<size_t>(extWidth) * static_cast<size_t>(extHeight);
  for (size_t i = 0; i < totalPoints; ++i)
  {
    buffers.heightMap[i] = composeRelief(
        buffers.continental[i], buffers.river[i], buffers.erosionTemp[i], buffers.erosion[i],
        buffers.peaksValleys[i], buffers.ridge[i],
        buffers.weirdness[i], buffers.temperature[i], buffers.humidity[i]).height;
  }
}

BiomeType TerrainGenerator::evaluateBiomeAt(const TerrainColumnBuffers &b, int i) const
{
  const float t = b.temperature[i], wet = b.humidity[i], flora = b.ridge[i];
  const float preCut = b.erosionTemp[i];
  const float h = b.heightMap[i];
  const float erosion = b.erosion[i];
  const bool shelf = b.continental[i] < worldgen::kContinentCoastHi;
  const bool cold = t < -0.40f;
  if (b.river[i] > 0.f && !(b.river[i] == SEA_LEVEL && preCut < SEA_LEVEL - 2))
    return t < -0.26f ? BIOME_FROZEN_RIVER : BIOME_RIVER;
  if (shelf && h < SEA_LEVEL - 2.5f)
  {
    if (cold) return BIOME_FROZEN_OCEAN;
    if (h >= SEA_LEVEL - 16 && h <= SEA_LEVEL - 4 && t > 0.37f && wet > 0.10f
        && b.continental[i] > worldgen::kContinentOceanLo && flora > 0.15f)
      return BIOME_CORAL_REEF;
    return BIOME_OCEAN;
  }
  if (shelf && h < SEA_LEVEL + 2.5f)
    return cold ? BIOME_SNOWY_TUNDRA : BIOME_BEACH;

  // Keep geologic accents tied to the same signal as their cone/pond.
  if (h > 120.f)
  {
    if (t > 0.18f && b.weirdness[i] > 0.40f && erosion < 0.10f) return BIOME_VOLCANIC;
    if (t < -0.53f && erosion < -0.16f) return BIOME_GLACIER;
    return t < -0.17f ? BIOME_SNOWY_MOUNTAINS : BIOME_MOUNTAINS;
  }
  if (!shelf && preCut < SEA_LEVEL && b.weirdness[i] > 0.44f && !cold) return BIOME_OASIS;
  return worldgen::lowland(t, wet, erosion, flora, b.weirdness[i], h, SEA_LEVEL);
}

template<bool Audit>
void TerrainGenerator::prepareCaveLakes(int chunkX, int chunkZ, int yMin, int ySize)
{
  if constexpr (Audit)
  {
    m_activeProfile->lakeCaveSimd = int(m_caveNoise->GetSIMDLevel());
    m_activeProfile->lakeRavineSimd = int(m_ravineNoise->GetSIMDLevel());
  }
  // Two independently offset layers of closed basins. One block for the
  // border replicas plus one for their rock lining. Each basin has a
  // single level and tapers toward its shore. Only carve into supported cave floors.
  for (int z = -2; z < CHUNK_SIZE + 2; ++z)
    for (int x = -2; x < CHUNK_SIZE + 2; ++x)
    {
      const int i = (z + EXT_CORE_OFFSET) * EXT_SIZE + x + EXT_CORE_OFFSET;
      uint64_t &lake = s_genBuffers.lake[i];
      lake = 0;
      const float moisture = s_genBuffers.aquifer[i];
      if (moisture < -0.25f) continue;

      const int colHeight = s_genBuffers.extHeights[i];
      const int worldX = chunkX + x;
      const int worldZ = chunkZ + z;
      bool hasSealBase = false;
      int sealBase = 0;
      bool hasRegion = false;
      Underground region{};
      const CoarseUndergroundColumn coarseCol(x, z);

      for (int layer = 0; layer < 2; ++layer)
      {
        // Unsigned low bits give Euclidean remainders at negative coords.
        const uint32_t wx = uint32_t(worldX) + 17u * layer;
        const uint32_t wz = uint32_t(worldZ) + 13u * layer;
        const uint32_t hash = treeHash(int(wx >> 5), int(wz >> 5), m_seed ^ (layer ? 0x37591 : 0x51729));
        const int level = (layer ? 29 : 18) + int(hash % 5u);
        if (colHeight - level < 10) continue;
        const int dx = int(wx & 31u) - 13 - int((hash >> 3) % 6u);
        const int dz = int(wz & 31u) - 13 - int((hash >> 8) % 6u);
        const float radius = std::clamp(9.f + moisture * 7.f + float((hash >> 15) & 3u), 5.f, 13.f);
        const float stretch = float((hash >> 20) & 3u) * 0.18f;
        const int minor = (hash & 0x400000u) ? dx : dz;
        const float r2 = (float(dx * dx + dz * dz) + stretch * float(minor * minor)) / (radius * radius);
        if (r2 >= 1.f) continue;

        if (!hasSealBase)
        {
          sealBase = bedSeal(i).base;
          hasSealBase = true;
        }
        if (level + 1 >= sealBase) continue;

        const int floorLimit = layer ? 25 : 12;
        int depth = 1 + int((1.f - r2) * (moisture > 0.42f ? 5.f : 3.f));
        const float px = float(worldX) + NOISE_OFFSET;
        const float pz = float(worldZ) + NOISE_OFFSET;
        auto getRegion = [&]() -> const Underground & {
          if (!hasRegion)
          {
            region = undergroundAt(worldX, worldZ, m_seed,
                                   worldgen::sampleGeologyUnderground(worldX, worldZ, m_seed),
                                   moisture);
            hasRegion = true;
          }
          return region;
        };
        // The entire candidate halo shares the same world-space probes.
        // Test the natural floor before adding any artificial lining so a
        // large open chamber cannot acquire a suspended disk of water.
        const auto openAt = [&](int y) {
          // Count only probes actually requested by the lazy carve predicate.
          // GenUniformGrid3D adds local indices *before* converting to float.
          // Exclude coordinates beyond exact integer float range, including
          // those which cross that boundary after adding the noise offset.
          const auto probe = [&](float scalar, const float *grid, bool cave) {
            if constexpr (Audit)
            {
              constexpr int exact = 1 << 24;
              const auto safe = [&](int origin, int pos) {
                return origin >= -exact && pos <= exact - int(NOISE_OFFSET);
              };
              if (x < 0 || x >= CHUNK_SIZE || z < 0 || z >= CHUNK_SIZE ||
                  y < yMin || y >= yMin + ySize ||
                  !safe(chunkX, worldX) || !safe(chunkZ, worldZ))
                ++m_activeProfile->lakeScalarOnly;
              else
              {
                const int index = (z * ySize + y - yMin) * CHUNK_SIZE + x;
                ++(cave ? m_activeProfile->lakeCaveChecks : m_activeProfile->lakeRavineChecks);
                if (std::bit_cast<uint32_t>(scalar) != std::bit_cast<uint32_t>(grid[index]))
                  ++m_activeProfile->lakeBitMismatches;
              }
            }
            return scalar;
          };
          return shouldCarveUnderground(
              y, colHeight,
              [&]() { return probe(m_caveNoise->GenSingle3D(px, float(y), pz, m_seed + 4000),
                                   s_genBuffers.cave.data(), true); },
              [&]() { return probe(m_ravineNoise->GenSingle3D(px, float(y), pz, m_seed + 5000),
                                   s_genBuffers.ravine.data(), false); },
              true, getRegion,
              [&](const float *field) { return coarseCol.sample(field, y); });
        };
        if (!openAt(level + 1)) continue;
        // Follow a descending floor within this stratum, leaving headroom
        // above the lower lake and a rock buffer above the lava table.
        while (level - depth >= floorLimit && openAt(level - depth)) ++depth;
        if (level - depth < floorLimit) continue;
        lake |= ((uint64_t{1} << depth) - 1) << (level + 1 - depth);
      }
    }
}

void TerrainGenerator::generateChunkBatch(const ChunkGenerationTarget &chunkData, int chunkX,
                                          int chunkZ)
{
  using Clock = std::chrono::steady_clock;
  // (review M21: the unused totalPoints/totalVoxels locals were removed —
  // the warning flags now surface dead code like this.)

  // Use thread-local scratch buffers to avoid heap allocations
  float *continentalResults = s_genBuffers.continental.data();
  float *erosionResults = s_genBuffers.erosion.data();
  float *peaksValleysResults = s_genBuffers.peaksValleys.data();
  float *ridgeResults = s_genBuffers.ridge.data();

  // Biome noise buffers
  float *temperatureResults = s_genBuffers.temperature.data();
  float *humidityResults = s_genBuffers.humidity.data();
  float *weirdnessResults = s_genBuffers.weirdness.data();
  float *riverResults = s_genBuffers.river.data();
  float *aquiferResults = s_genBuffers.aquifer.data();

  // 3D Noise buffers
  float *caveResults = s_genBuffers.cave.data();
  float *ravineResults = s_genBuffers.ravine.data();
  float *spaghettiAResults = s_genBuffers.spaghettiA.data();
  float *spaghettiBResults = s_genBuffers.spaghettiB.data();
  float *cavernResults = s_genBuffers.cavern.data();
  float *surface3DResults = s_genBuffers.surface3D.data();

  float worldXf = static_cast<float>(chunkX) + NOISE_OFFSET;
  float worldZf = static_cast<float>(chunkZ) + NOISE_OFFSET;

  // Generate terrain noise for the 28x28 extended area.
  float extendedWorldXf = worldXf - static_cast<float>(EXT_CORE_OFFSET);
  float extendedWorldZf = worldZf - static_cast<float>(EXT_CORE_OFFSET);
  const int EXTENDED_SIZE = EXT_SIZE;

  TerrainColumnBuffers buffers{
      .continental = continentalResults,
      .erosion = erosionResults,
      .peaksValleys = peaksValleysResults,
      .ridge = ridgeResults,
      .temperature = temperatureResults,
      .humidity = humidityResults,
      .weirdness = weirdnessResults,
      .river = riverResults,
      .heightMap = s_genBuffers.extendedHeightMap.data(),
      .erosionTemp = s_genBuffers.erosionTempMap.data()};

  sampleTerrainColumnFields(
      buffers,
      static_cast<int>(extendedWorldXf),
      static_cast<int>(extendedWorldZf),
      EXTENDED_SIZE, EXTENDED_SIZE);
  calculateTerrainHeights(buffers, EXTENDED_SIZE, EXTENDED_SIZE);
  applyCanonicalErosion(buffers.heightMap, EXTENDED_SIZE, EXTENDED_SIZE, buffers.erosionTemp);
  shapeRivers(buffers, chunkX - EXT_CORE_OFFSET, chunkZ - EXT_CORE_OFFSET, EXT_SIZE, EXT_SIZE,
              chunkData.drainageSamples);

  const auto aquiferStart =
      m_activeProfile ? Clock::now() : Clock::time_point{};
  m_aquiferNoise->GenUniformGrid2D(aquiferResults, static_cast<int>(extendedWorldXf),
                                   static_cast<int>(extendedWorldZf), EXTENDED_SIZE,
                                   EXTENDED_SIZE, 1.0f, m_seed + 10000);
  if (m_activeProfile)
    m_activeProfile->aquiferNoiseMs +=
        std::chrono::duration<double, std::milli>(Clock::now() - aquiferStart)
            .count();

  float *extHeightMap = s_genBuffers.extendedHeightMap.data();

  // Pass 1a: biomes, heights and raw biome colors over the whole extended
  // window (must precede 3D noise so we can bound cave sampling to
  // surface+margin). Border strips and the vegetation ring reuse this data.
  BiomeType *extBiomes = s_genBuffers.extBiomes.data();
  int *extHeights = s_genBuffers.extHeights.data();
  uint32_t *extGrass = s_genBuffers.extGrassColors.data();
  uint32_t *extFoliage = s_genBuffers.extFoliageColors.data();
  for (int extZ = 0; extZ < EXTENDED_SIZE; ++extZ)
  {
    for (int extX = 0; extX < EXTENDED_SIZE; ++extX)
    {
      int extIndex = extZ * EXTENDED_SIZE + extX;
      const auto biome = evaluateBiomeAt(buffers, extIndex);
      const int height = std::clamp(static_cast<int>(std::round(extHeightMap[extIndex])),
                                    1, CHUNK_HEIGHT - HEIGHT_CEILING_MARGIN);
      extBiomes[extIndex] = biome;
      extHeights[extIndex] = height;

      const auto &cfg = getBiomeConfig(biome);
      const float t = temperatureResults[extIndex], wet = humidityResults[extIndex];
      const float flora = buffers.ridge[extIndex], erosion = buffers.erosion[extIndex];
      const float altitude = extHeightMap[extIndex];
      const auto low = biome == BIOME_MOUNTAINS
          ? worldgen::lowland(t, wet, erosion, flora, weirdnessResults[extIndex], altitude, SEA_LEVEL)
          : biome;
      const float mountain = cfg.hasSnow || cfg.palette == worldgen::Palette::Marine || biome == BIOME_VOLCANIC
          ? 0.f : worldgen::mountainWeight(t, altitude);
      const auto edge = worldgen::ecotone(low, wet, erosion, flora);
      const auto &base = getBiomeConfig(low);
      const auto &other = getBiomeConfig(edge.neighbor);
      const auto &rock = getBiomeConfig(BIOME_MOUNTAINS);
      extGrass[extIndex] = packColor(glm::mix(glm::mix(base.grassColor, other.grassColor, edge.weight),
                                             rock.grassColor, mountain));
      extFoliage[extIndex] = packColor(glm::mix(glm::mix(base.foliageColor, other.foliageColor, edge.weight),
                                               rock.foliageColor, mountain));

      const uint32_t hash = treeHash(chunkX + extX - EXT_CORE_OFFSET,
                                     chunkZ + extZ - EXT_CORE_OFFSET, m_seed + 35000);
      s_genBuffers.extSurfaceBiomes[extIndex] = resolveSurfaceBiome(
          biome, height, altitude, t, wet, erosion, flora,
          weirdnessResults[extIndex], hash);
    }
  }

  // Pass 1b: extract the 16x16 core. Biome grass/foliage colors are smoothed
  // with a 5x5 box blur over the extended window (deterministic across chunk
  // borders — the halo comes from the same shared noise).
  SurfaceNoiseBand surfaceBand;
  int maxSurfaceHeight = 1;
  for (int localZ = 0; localZ < CHUNK_SIZE; ++localZ)
  {
    for (int localX = 0; localX < CHUNK_SIZE; ++localX)
    {
      int extZ = localZ + EXT_CORE_OFFSET;
      int extX = localX + EXT_CORE_OFFSET;
      int extIndex = extZ * EXTENDED_SIZE + extX;
      int localIndex = localZ * CHUNK_SIZE + localX;

      chunkData.biomes[localIndex] = extBiomes[extIndex];
      chunkData.heightMap[localIndex] = extHeights[extIndex];
      surfaceBand.include(extHeights[extIndex], perturbation(extIndex));
      maxSurfaceHeight = std::max({maxSurfaceHeight, extHeights[extIndex], int(riverResults[extIndex])});

      uint32_t rSumG = 0, gSumG = 0, bSumG = 0;
      uint32_t rSumF = 0, gSumF = 0, bSumF = 0;
      for (int dz = -2; dz <= 2; ++dz)
      {
        for (int dx = -2; dx <= 2; ++dx)
        {
          int nIdx = (extZ + dz) * EXTENDED_SIZE + (extX + dx);
          uint32_t g = extGrass[nIdx];
          uint32_t f = extFoliage[nIdx];
          rSumG += g & 0xFFu;
          gSumG += (g >> 8) & 0xFFu;
          bSumG += (g >> 16) & 0xFFu;
          rSumF += f & 0xFFu;
          gSumF += (f >> 8) & 0xFFu;
          bSumF += (f >> 16) & 0xFFu;
        }
      }
      constexpr uint32_t N = 25;
      chunkData.grassColors[localIndex] =
          (rSumG / N) | ((gSumG / N) << 8) | ((bSumG / N) << 16) | (255u << 24);
      chunkData.foliageColors[localIndex] =
          (rSumF / N) | ((gSumF / N) << 8) | ((bSumF / N) << 16) | (255u << 24);
    }
  }

  // 3D cave/surface noise only up to surface+margin (not full 256).
  // Chunk-wide maxSurfaceHeight drives both noise and fill ends (see computeChunkYFillBounds).
  const ChunkYFillBounds yBounds =
	  computeChunkYFillBounds(maxSurfaceHeight, SEA_LEVEL, 16, CHUNK_HEIGHT);
  const int caveYMin = yBounds.yMin;
  const int caveYSize = yBounds.ySize;
  const int yNoiseEnd = yBounds.yNoiseEnd;
  const int yFillEnd = yBounds.yFillEnd;
  const auto base3DStart =
      m_activeProfile ? Clock::now() : Clock::time_point{};
  // FastNoise2 grid offsets are int (review M21): explicit casts make the
  // historical float->int truncation visible instead of implicit (C4244).
  m_caveNoise->GenUniformGrid3D(caveResults, static_cast<int>(worldXf), caveYMin, static_cast<int>(worldZf),
                                CHUNK_SIZE, caveYSize, CHUNK_SIZE, 1.0f,
                                m_seed + 4000);
  m_ravineNoise->GenUniformGrid3D(ravineResults, static_cast<int>(worldXf), caveYMin, static_cast<int>(worldZf),
                                  CHUNK_SIZE, caveYSize, CHUNK_SIZE, 1.0f,
                                  m_seed + 5000);
  if (surfaceBand.size() > 0)
    m_surface3DNoise->GenUniformGrid3D(surface3DResults, static_cast<int>(worldXf), surfaceBand.yMin,
                                      static_cast<int>(worldZf), CHUNK_SIZE, surfaceBand.size(),
                                      CHUNK_SIZE, 1.0f, m_seed + 6000);
  if (m_activeProfile)
    m_activeProfile->base3DNoiseMs +=
        std::chrono::duration<double, std::milli>(Clock::now() - base3DStart)
            .count();
  const int undergroundNoiseEnd = std::min(yNoiseEnd, UNDERGROUND_NOISE_MAX_Y);
  if (undergroundNoiseEnd > 0)
  {
    // FastNoise multiplies grid indices by frequency. Dividing the aligned
    // start coordinate by the step therefore samples exact world positions
    // -2, 0, 2, ... and guarantees overlap between neighboring chunks.
    const int coarseStartX =
        (chunkX - UNDERGROUND_COARSE_BORDER) / UNDERGROUND_COARSE_STEP;
    const int coarseStartZ =
        (chunkZ - UNDERGROUND_COARSE_BORDER) / UNDERGROUND_COARSE_STEP;
    const auto spaghettiStart =
        m_activeProfile ? Clock::now() : Clock::time_point{};
    m_spaghettiNoise->GenUniformGrid3D(
        spaghettiAResults, coarseStartX, 0, coarseStartZ,
        UNDERGROUND_COARSE_XZ, UNDERGROUND_COARSE_Y, UNDERGROUND_COARSE_XZ,
        static_cast<float>(UNDERGROUND_COARSE_STEP), m_seed + 7000);
    m_spaghettiNoise->GenUniformGrid3D(
        spaghettiBResults, coarseStartX, 0, coarseStartZ,
        UNDERGROUND_COARSE_XZ, UNDERGROUND_COARSE_Y, UNDERGROUND_COARSE_XZ,
        static_cast<float>(UNDERGROUND_COARSE_STEP), m_seed + 8000);
    if (m_activeProfile)
      m_activeProfile->spaghettiNoiseMs +=
          std::chrono::duration<double, std::milli>(Clock::now() -
                                                    spaghettiStart)
              .count();
    const auto cavernStart =
        m_activeProfile ? Clock::now() : Clock::time_point{};
    m_cavernNoise->GenUniformGrid3D(
        cavernResults, coarseStartX, 0, coarseStartZ,
        UNDERGROUND_COARSE_XZ, UNDERGROUND_COARSE_Y, UNDERGROUND_COARSE_XZ,
        static_cast<float>(UNDERGROUND_COARSE_STEP), m_seed + 9000);
    if (m_activeProfile)
      m_activeProfile->cavernNoiseMs +=
          std::chrono::duration<double, std::milli>(Clock::now() - cavernStart)
              .count();
  }

  const auto lakesStart = m_activeProfile ? Clock::now() : Clock::time_point{};
  if (m_activeProfile && m_activeProfile->auditLakeDensity)
    prepareCaveLakes<true>(chunkX, chunkZ, caveYMin, caveYSize);
  else
    prepareCaveLakes<false>(chunkX, chunkZ, caveYMin, caveYSize);
  if (m_activeProfile)
  {
    const double ms = std::chrono::duration<double, std::milli>(Clock::now() - lakesStart).count();
    m_activeProfile->aquiferNoiseMs += ms;
    m_activeProfile->caveLakeMs += ms;
  }

  // Pass 2: Generate voxel columns
  const auto voxelFillStart =
      m_activeProfile ? Clock::now() : Clock::time_point{};
  for (int localZ = 0; localZ < CHUNK_SIZE; ++localZ)
  {
    for (int localX = 0; localX < CHUNK_SIZE; ++localX)
    {
      int colIndex = getColumnIndex(localX, localZ);
      int terrainHeight = chunkData.heightMap[colIndex];
      BiomeType biome = chunkData.biomes[colIndex];
      int extIndex = (localZ + EXT_CORE_OFFSET) * EXTENDED_SIZE + (localX + EXT_CORE_OFFSET);
      float temperature = std::clamp(temperatureResults[extIndex], -1.0f, 1.0f);
      float humidity = std::clamp(humidityResults[extIndex], -1.0f, 1.0f);
      const int worldX = chunkX + localX;
      const int worldZ = chunkZ + localZ;
      const auto geology = sampleGeology(worldX, worldZ);
      const float aquifer = s_genBuffers.aquifer[extIndex];
      bool hasRegion = false;
      Underground region{};
      auto getRegion = [&]() -> const Underground & {
        if (!hasRegion)
        {
          region = undergroundAt(worldX, worldZ, m_seed, geology, aquifer);
          hasRegion = true;
        }
        return region;
      };
      const CoarseUndergroundColumn coarseCol(localX, localZ);

      // Max absolute height delta to the 4 neighbors (rock exposure on cliffs)
      const auto material = surfaceMaterial(extIndex, worldX, worldZ, m_seed);
      float columnSlope = columnSlopeAt(extHeights, EXTENDED_SIZE, extIndex);

      // 3D surface perturbation amplitude (overhangs/cliffs) for this biome
      const float perturbAmp = perturbation(extIndex);
      const int waterLevel = surfaceWaterLevel(extIndex);

      int actualMaxHeight = 0;
      const auto column = caveColumn(extIndex);
      const auto colCtx = makeColumnVoxelContext(
          terrainHeight, biome, temperature, humidity, columnSlope, material, waterLevel, geology);
      const int colNoiseBase = (localZ * caveYSize * CHUNK_SIZE) + localX;
      for (int y = caveYMin; y < yFillEnd; ++y)
      {
        const int voxelIndex = getVoxelIndex(localX, y, localZ);
        const bool inNoiseBand = (y >= caveYMin && y < yNoiseEnd);
        const int noiseIndex = colNoiseBase + (y - caveYMin) * CHUNK_SIZE;
        const TextureType type = resolveColumnVoxel(
            y, terrainHeight, biome, waterLevel, aquifer, perturbAmp,
            inNoiseBand, y < undergroundNoiseEnd, noiseIndex,
            [&] {
              assert(y >= surfaceBand.yMin && y < surfaceBand.yEnd);
              return surface3DResults[(localZ * surfaceBand.size() + y - surfaceBand.yMin) * CHUNK_SIZE + localX];
            },
            caveResults, ravineResults, column,
            [&](int wy, float d) { return voxelTypeInColumn(colCtx, wy, d); },
            getRegion,
            [&](const float *field) { return coarseCol.sample(field, y); });

        if (type != TextureType::AIR && type != TextureType::WATER &&
            type != TextureType::LAVA) {
            actualMaxHeight = std::max(actualMaxHeight, y);
        }
        chunkData.voxels[voxelIndex].type = static_cast<uint8_t>(type);
      }
      chunkData.heightMap[colIndex] = actualMaxHeight;
    }
  }
  if (m_activeProfile)
    m_activeProfile->voxelFillMs +=
        std::chrono::duration<double, std::milli>(Clock::now() -
                                                  voxelFillStart)
            .count();

  // Ore generation pass (depth- and biome-aware random-walk blobs).
  const auto oreStart =
      m_activeProfile ? Clock::now() : Clock::time_point{};
  constexpr int shift = ORE_SOURCE_CELL_SHIFT;
  constexpr int cellSize = ORE_SOURCE_CELL_SIZE;
  constexpr int cellMask = ORE_SOURCE_CELL_MASK;
  const auto floorCell = [](int v) { return v / cellSize - int(v % cellSize < 0); };
  for (const auto &ore : m_ores)
  {
    const int minY = std::max(0, ore.minHeight);
    const int maxY = std::min(CHUNK_HEIGHT, ore.maxHeight);
    if (minY >= maxY)
      continue;

    // Shift the source lattice off chunk boundaries. At most (clusterSize - 1) moves
    // from a start, bounded inside ORE_CANONICAL_MAX_REACH (EXT_CORE_OFFSET - 2)
    // so every start column reads canonical post-erosion extBiomes.
    const int reach = ore.clusterSize - 1;
    const int bonus = (ore.clustersPerChunk + 3) / 4;
    const int totalCandidates = ore.clustersPerChunk + ore.badlandsBonusClusters;
    const int czMin = floorCell(chunkZ - reach - shift);
    const int czMax = floorCell(chunkZ + CHUNK_MAX_COORD + reach - shift);
    const int cxMin = floorCell(chunkX - reach - shift);
    const int cxMax = floorCell(chunkX + CHUNK_MAX_COORD + reach - shift);
    const uint32_t baseSalt = static_cast<uint32_t>(m_seed) + static_cast<uint32_t>(ore.seedOffset);

    for (int cz = czMin; cz <= czMax; ++cz)
    {
      const int cellOriginZ = cz * cellSize + shift - chunkZ;
      const int minCellDistZ = std::max({-(cellOriginZ + cellMask), cellOriginZ - CHUNK_MAX_COORD, 0});
      if (minCellDistZ > reach)
        continue;
      for (int cx = cxMin; cx <= cxMax; ++cx)
      {
        const int cellOriginX = cx * cellSize + shift - chunkX;
        const int minCellDistX = std::max({-(cellOriginX + cellMask), cellOriginX - CHUNK_MAX_COORD, 0});
        if (minCellDistX + minCellDistZ > reach)
          continue;

        for (int i = -bonus; i < totalCandidates; ++i)
        {
          const int salt = static_cast<int>(baseSalt + static_cast<uint32_t>(i));
          const uint32_t h1 = treeHash(cx, cz, salt);
          const int startX = cellOriginX + int(h1 & cellMask);
          const int startZ = cellOriginZ + int((h1 >> 8) & cellMask);
          if (std::max({-startX, startX - CHUNK_MAX_COORD, 0}) +
                  std::max({-startZ, startZ - CHUNK_MAX_COORD, 0}) > reach)
            continue;
          const auto startBiome = extBiomes[(startZ + EXT_CORE_OFFSET) * EXT_SIZE + startX + EXT_CORE_OFFSET];
          if (ore.mountainOnly && !isMountainBiome(startBiome))
            continue;
          if (i >= ore.clustersPerChunk && startBiome != BIOME_BADLANDS)
            continue;
          const uint32_t h2 = treeHash(cx, cz, salt ^ 0x37ae8);
          if (i < bonus)
          {
            const auto g = worldgen::sampleGeologyTraits(chunkX + startX, chunkZ + startZ, m_seed);
            const float affinity = ore.type == COPPER_ORE || ore.type == GOLD_ORE
                ? g.volcanicPotential : ore.type == COAL_ORE ? 1.f - g.hardness : g.hardness;
            const float richness = std::clamp(g.mineralRichness + affinity - 0.85f, -1.f, 1.f);
            if (float(h2 >> 16) / 65536.f >= richness + float(i >= 0)) continue;
          }

          const int startY = computeOreStartY(ore, h1, h2, minY, maxY);

          int x = startX, y = startY, z = startZ;
          for (int step = 0; step < ore.clusterSize; ++step)
          {
            if (static_cast<unsigned>(x) < CHUNK_SIZE &&
                static_cast<unsigned>(z) < CHUNK_SIZE)
            {
              const int voxelIndex = getVoxelIndex(x, y, z);
              const auto host = static_cast<TextureType>(chunkData.voxels[voxelIndex].type);
              if (blockIsOreHost(host) &&
                  (!ore.mountainOnly || isMountainBiome(chunkData.biomes[getColumnIndex(x, z)])))
              {
                chunkData.voxels[voxelIndex].type = static_cast<uint8_t>(
                    (host == DEEPSLATE || host == TUFF)
                        ? ore.deepType
                        : ore.type);
              }
            }
            if (step + 1 >= ore.clusterSize)
              break;
            // Early out when the walk cannot reach the chunk core in the remaining moves.
            const int distToCore = std::max({-x, x - CHUNK_MAX_COORD, 0}) +
                                   std::max({-z, z - CHUNK_MAX_COORD, 0});
            if (distToCore > reach - step)
              break;

            int wx = chunkX + x;
            int wz = chunkZ + z;
            stepOreWalk(wx, y, wz, salt, step, minY, maxY);
            x = wx - chunkX;
            z = wz - chunkZ;
          }
        }
      }
    }
  }
  if (m_activeProfile)
    m_activeProfile->oreMs +=
        std::chrono::duration<double, std::milli>(Clock::now() - oreStart)
            .count();

  // Deterministic cube-based cave decoration. Candidates depend only on
  // world coordinates and seed, so generation order cannot affect results.
  const auto decorationStart =
      m_activeProfile ? Clock::now() : Clock::time_point{};
  for (int z = 0; z < CHUNK_SIZE; ++z)
  {
    for (int x = 0; x < CHUNK_SIZE; ++x)
    {
      const int column = getColumnIndex(x, z);
      const BiomeType biome = chunkData.biomes[column];
      const int maxY = std::min(80, chunkData.heightMap[column] - 7);
      const int worldX = chunkX + x;
      const int worldZ = chunkZ + z;
      for (int y = BEDROCK_LEVEL + 2; y < maxY; ++y)
      {
        const int index = getVoxelIndex(x, y, z);
        const TextureType current =
            static_cast<TextureType>(chunkData.voxels[index].type);

        // Humid galleries grow moss in patches. Drier karst galleries
        // concentrate dripstone along the same 3D field as the tunnels.
        if (current == AIR)
        {
          const TextureType above = static_cast<TextureType>(
              chunkData.voxels[getVoxelIndex(x, y + 1, z)].type);
          const TextureType below = static_cast<TextureType>(
              chunkData.voxels[getVoxelIndex(x, y - 1, z)].type);
          const uint32_t h =
              treeHash(worldX, worldZ, m_seed + 24000 + y * 977);

          const float moisture = aquiferResults[(z + EXT_CORE_OFFSET) * EXT_SIZE + x + EXT_CORE_OFFSET];
          const float formation = sampleCoarseUnderground(spaghettiAResults, x, y, z);
          const bool karst = moisture < 0.1f && formation > 0.35f;
          const uint32_t mask = karst ? 15u : 127u;
          if (moisture > 0.22f && formation < -0.15f && biome != BIOME_VOLCANIC &&
              blockIsOreHost(below) && (h & 3u) != 0u)
          {
            chunkData.voxels[getVoxelIndex(x, y - 1, z)].type = MOSS_BLOCK;
          }
          else if (blockIsOreHost(above) && (h & mask) == 0u)
          {
            const int length = 1 + static_cast<int>((h >> 8) % 3u);
            for (int d = 0; d < length && y - d > BEDROCK_LEVEL; ++d)
            {
              const int dripIndex = getVoxelIndex(x, y - d, z);
              if (chunkData.voxels[dripIndex].type != AIR)
                break;
              chunkData.voxels[dripIndex].type = DRIPSTONE_BLOCK;
            }
          }
          else if (blockIsOreHost(below) && ((h >> 7) & mask) == 0u)
          {
            const int length = 1 + static_cast<int>((h >> 14) % 3u);
            for (int d = 0; d < length && y + d < maxY; ++d)
            {
              const int dripIndex = getVoxelIndex(x, y + d, z);
              if (chunkData.voxels[dripIndex].type != AIR)
                break;
              chunkData.voxels[dripIndex].type = DRIPSTONE_BLOCK;
            }
          }
          else if (biome == BIOME_VOLCANIC && blockIsOreHost(below) &&
                   ((h >> 12) & 15u) == 0u)
          {
            chunkData.voxels[getVoxelIndex(x, y - 1, z)].type = MAGMA;
          }
        }
        else if (current == WATER)
        {
          const TextureType below = static_cast<TextureType>(
              chunkData.voxels[getVoxelIndex(x, y - 1, z)].type);
          const uint32_t h =
              treeHash(worldX, worldZ, m_seed + 25000 + y * 991);
          if (blockIsOreHost(below) && (h & 3u) == 0u)
            chunkData.voxels[getVoxelIndex(x, y - 1, z)].type = MOSS_BLOCK;
        }
      }
    }
  }
  if (m_activeProfile)
    m_activeProfile->decorationMs +=
        std::chrono::duration<double, std::milli>(Clock::now() -
                                                  decorationStart)
            .count();
}

TerrainGenerator::TerrainSample TerrainGenerator::evaluateSampleAt(
    const TerrainColumnBuffers &buffers,
    int extIndex, int x, int z) const
{
  const auto geo = geographyFrom(buffers.continental[extIndex], provinceAt(x, z));
  const auto biome = evaluateBiomeAt(buffers, extIndex);
  const int height = std::clamp(
      static_cast<int>(std::round(buffers.heightMap[extIndex])),
      1, CHUNK_HEIGHT - HEIGHT_CEILING_MARGIN);
  const int waterLevel = buffers.river[extIndex] > 0.f
                             ? int(buffers.river[extIndex])
                             : (height < SEA_LEVEL ? SEA_LEVEL : 0);
  return {height,
          biome,
          geo.continentality,
          buffers.erosion[extIndex],
          buffers.weirdness[extIndex],
          buffers.temperature[extIndex],
          buffers.humidity[extIndex],
          waterLevel,
          worldgen::reliefWeights(geo.uplift, geo.fragmentation, buffers.erosion[extIndex],
                                  buffers.weirdness[extIndex]),
          geo.regionId, worldgen::geologyProvinceId(x, z, m_seed), 0u, geo.uplift, geo.fragmentation,
          geo.landFactor, geo.shelfFactor};
}

TerrainGenerator::SurfaceContext TerrainGenerator::evaluateSurfaceContextAt(
    const TerrainColumnBuffers &buffers,
    int extIndex, int stride, int x, int z) const
{
  auto roundHeight = [](float v) {
    return std::clamp(static_cast<int>(std::round(v)),
                      1, CHUNK_HEIGHT - HEIGHT_CEILING_MARGIN);
  };
  const BiomeType biome = evaluateBiomeAt(buffers, extIndex);
  const float altitude = buffers.heightMap[extIndex];
  const int height = roundHeight(altitude);
  const float t = std::clamp(buffers.temperature[extIndex], -1.0f, 1.0f);
  const float wet = std::clamp(buffers.humidity[extIndex], -1.0f, 1.0f);
  const float riverVal = buffers.river[extIndex];
  const int diagWaterLevel = riverVal > 0.f ? static_cast<int>(riverVal)
      : (height < SEA_LEVEL ? SEA_LEVEL : 0);
  const int effWaterLevel = std::max(SEA_LEVEL, static_cast<int>(riverVal));

  const uint32_t hash = treeHash(x, z, m_seed + 35000);
  const BiomeType surfaceBiome = resolveSurfaceBiome(
      biome, height, altitude,
      buffers.temperature[extIndex], buffers.humidity[extIndex],
      buffers.erosion[extIndex], buffers.ridge[extIndex],
      buffers.weirdness[extIndex], hash);
  const SurfaceMaterial mat = resolveSurfaceMaterial(
      biome, surfaceBiome, height, buffers.humidity[extIndex], riverVal, hash);

  const int hL = roundHeight(buffers.heightMap[extIndex - 1]);
  const int hR = roundHeight(buffers.heightMap[extIndex + 1]);
  const int hD = roundHeight(buffers.heightMap[extIndex - stride]);
  const int hU = roundHeight(buffers.heightMap[extIndex + stride]);
  const float slope = static_cast<float>(std::max({
      std::abs(hL - height), std::abs(hR - height),
      std::abs(hD - height), std::abs(hU - height)
  }));

  const bool hasPerturb = (riverVal == 0.f) &&
      (getBiomeConfig(biome).surfacePerturbAmp > 0.f);

  return SurfaceContext{
      biome,
      mat.community,
      mat.sediment,
      hasPerturb,
      height,
      diagWaterLevel,
      effWaterLevel,
      t,
      wet,
      slope,
      sampleGeology(x, z)};
}

TerrainGenerator::SurfaceContext TerrainGenerator::sampleSurfaceContext(int worldX, int worldZ) const
{
  // Halo = 3 (7x7 window) ensures the center column AND all 4 cardinal
  // neighbors have at least 2 cells of erosion halo, matching generateChunk.
  constexpr int HALO = 3;
  constexpr int EXT_W = 1 + 2 * HALO;
  constexpr int EXT_H = 1 + 2 * HALO;
  constexpr int EXT_COUNT = EXT_W * EXT_H;

  std::array<float, EXT_COUNT> cont;
  std::array<float, EXT_COUNT> erosion;
  std::array<float, EXT_COUNT> pv;
  std::array<float, EXT_COUNT> ridge;
  std::array<float, EXT_COUNT> temp;
  std::array<float, EXT_COUNT> humid;
  std::array<float, EXT_COUNT> weird;
  std::array<float, EXT_COUNT> river;
  std::array<float, EXT_COUNT> heightMap;
  std::array<float, EXT_COUNT> erosionTemp;

  TerrainColumnBuffers buffers{
      .continental = cont.data(),
      .erosion = erosion.data(),
      .peaksValleys = pv.data(),
      .ridge = ridge.data(),
      .temperature = temp.data(),
      .humidity = humid.data(),
      .weirdness = weird.data(),
      .river = river.data(),
      .heightMap = heightMap.data(),
      .erosionTemp = erosionTemp.data()};

  constexpr int kWorldGenCoordLimit = 1000000000;
  worldX = std::clamp(worldX, -kWorldGenCoordLimit, kWorldGenCoordLimit);
  worldZ = std::clamp(worldZ, -kWorldGenCoordLimit, kWorldGenCoordLimit);

  const int extStartX = worldX + static_cast<int>(NOISE_OFFSET) - HALO;
  const int extStartZ = worldZ + static_cast<int>(NOISE_OFFSET) - HALO;

  sampleTerrainColumnFields(buffers, extStartX, extStartZ, EXT_W, EXT_H);
  calculateTerrainHeights(buffers, EXT_W, EXT_H);
  applyCanonicalErosion(buffers.heightMap, EXT_W, EXT_H, buffers.erosionTemp);
  shapeRivers(buffers, worldX - HALO, worldZ - HALO, EXT_W, EXT_H);

  constexpr int centerIndex = HALO * EXT_W + HALO;
  return evaluateSurfaceContextAt(buffers, centerIndex, EXT_W, worldX, worldZ);
}

TerrainGenerator::TerrainSample TerrainGenerator::getTerrainSample(int worldX, int worldZ) const
{
  constexpr int HALO = 2;
  constexpr int EXT_W = 1 + 2 * HALO;
  constexpr int EXT_H = 1 + 2 * HALO;
  constexpr int EXT_COUNT = EXT_W * EXT_H;

  std::array<float, EXT_COUNT> cont;
  std::array<float, EXT_COUNT> erosion;
  std::array<float, EXT_COUNT> pv;
  std::array<float, EXT_COUNT> ridge;
  std::array<float, EXT_COUNT> temp;
  std::array<float, EXT_COUNT> humid;
  std::array<float, EXT_COUNT> weird;
  std::array<float, EXT_COUNT> river;
  std::array<float, EXT_COUNT> heightMap;
  std::array<float, EXT_COUNT> erosionTemp;

  TerrainColumnBuffers buffers{
      .continental = cont.data(),
      .erosion = erosion.data(),
      .peaksValleys = pv.data(),
      .ridge = ridge.data(),
      .temperature = temp.data(),
      .humidity = humid.data(),
      .weirdness = weird.data(),
      .river = river.data(),
      .heightMap = heightMap.data(),
      .erosionTemp = erosionTemp.data()};

  constexpr int kWorldGenCoordLimit = 1000000000;
  worldX = std::clamp(worldX, -kWorldGenCoordLimit, kWorldGenCoordLimit);
  worldZ = std::clamp(worldZ, -kWorldGenCoordLimit, kWorldGenCoordLimit);

  const int extStartX = worldX + static_cast<int>(NOISE_OFFSET) - HALO;
  const int extStartZ = worldZ + static_cast<int>(NOISE_OFFSET) - HALO;

  sampleTerrainColumnFields(buffers, extStartX, extStartZ, EXT_W, EXT_H);
  calculateTerrainHeights(buffers, EXT_W, EXT_H);
  applyCanonicalErosion(buffers.heightMap, EXT_W, EXT_H, buffers.erosionTemp);
  shapeRivers(buffers, worldX - HALO, worldZ - HALO, EXT_W, EXT_H);

  constexpr int centerIndex = HALO * EXT_W + HALO;
  return evaluateSampleAt(buffers, centerIndex, worldX, worldZ);
}

BiomeType TerrainGenerator::evaluateBiomeColumn(int worldX, int worldZ) const
{
  return getTerrainSample(worldX, worldZ).biome;
}

BiomeType TerrainGenerator::getBiomeAt(int worldX, int worldZ) const
{
  return evaluateBiomeColumn(worldX, worldZ);
}

bool TerrainGenerator::getBiomeRegion(float centerX, float centerZ, float step,
                                      int width, int height,
                                      std::vector<BiomeType> &outBiomes,
                                      const BiomeCancelCheck &shouldCancel,
                                      BiomeRegionStats *outStats) const
{
  return getBiomeRegion(makeBiomeRegionGrid(centerX, centerZ, step, width, height),
                        outBiomes, nullptr, shouldCancel, outStats);
}

bool TerrainGenerator::getBiomeRegion(const BiomeRegionGrid &grid,
                                      std::vector<BiomeType> &outBiomes,
                                      BiomeRegionScratch *scratch,
                                      const BiomeCancelCheck &shouldCancel,
                                      BiomeRegionStats *outStats) const
{
  return getBiomeRegionTile(grid, {0, 0, grid.width, grid.height},
                            outBiomes, scratch, shouldCancel, outStats);
}

namespace
{
// Exact Halo=2 dependency stencil around a canonical output column (0, 0):
// applyCanonicalErosion reads the 13-cell Manhattan diamond |dx|+|dz| <= 2,
// and shapeRivers' 4-neighbor height-clamping stencil reads the 4 cardinal
// neighbors (slots 5, 7, 2, 10), which already lie inside that diamond.
constexpr int kSparseDiamondPoints = 13;
constexpr int kSparseSimdPad = 16; // >= max FastSIMD lane width (AVX-512)
constexpr int kSparseTileDim = 16; // 16*16*13 + 16 = 3,344 <= kMaxTileDensePoints
constexpr int kMaxSparseTilePixels = kSparseTileDim * kSparseTileDim;
static_assert(static_cast<size_t>(kMaxSparseTilePixels * kSparseDiamondPoints + kSparseSimdPad) <=
              TerrainGenerator::kMaxTileDensePoints);

constexpr std::array<int, kSparseDiamondPoints> kDiamondDX = {
    0, -1, 0, 1, -2, -1, 0, 1, 2, -1, 0, 1, 0};
constexpr std::array<int, kSparseDiamondPoints> kDiamondDZ = {
    -2, -1, -1, -1, 0, 0, 0, 0, 0, 1, 1, 1, 2};
constexpr int kDiamondCenter = 6;
// Cardinal neighbor order matching shapeRivers: {-1, +1, -w, +w}.
constexpr std::array<int, 4> kCardinalDX = {-1, 1, 0, 0};
constexpr std::array<int, 4> kCardinalDZ = {0, 0, -1, 1};
constexpr std::array<int, 4> kCardinalSlot = {5, 7, 2, 10};

inline float erosionMoveAmount(const float *h13, int self, int n0, int n1, int n2, int n3,
                               int targetNeighbor)
{
  const float h = h13[self];
  const float diffs[4] = {
      h - h13[n0], h - h13[n1], h - h13[n2], h - h13[n3]};
  float maxDiff = 0.0f;
  int maxSlot = -1;
  for (int i = 0; i < 4; ++i)
  {
    if (diffs[i] > maxDiff)
    {
      maxDiff = diffs[i];
      maxSlot = i;
    }
  }
  constexpr float talusAngle = 0.6f;
  constexpr float thermalRate = 0.5f;
  if (maxDiff > talusAngle && (targetNeighbor < 0 || maxSlot == targetNeighbor))
    return (maxDiff - talusAngle) * thermalRate;
  return 0.0f;
}

inline bool shouldUseSparseDiamond(int tw, int th, int64_t densePoints)
{
  const int64_t pixelCount = static_cast<int64_t>(tw) * static_cast<int64_t>(th);
  const int64_t sparsePoints = pixelCount * kSparseDiamondPoints + kSparseSimdPad;
  // Sparse diamond evaluates 8*13 + 3 = 107 noise samples/pixel vs dense's
  // 11 * densePoints/pixel, plus proportional savings in relief, erosion,
  // climate and river rasterization. Break-even is densePoints > 10 * pixels.
  return tw <= kSparseTileDim && th <= kSparseTileDim &&
         sparsePoints <= static_cast<int64_t>(TerrainGenerator::kMaxTileDensePoints) &&
         densePoints > pixelCount * 10;
}
} // namespace

size_t TerrainGenerator::sampleSparseDiamondTile(const int *colX, int tw,
                                                 const int *colZ, int th,
                                                 BiomeRegionScratch &bufs) const
{
  const int pixelCount = tw * th;
  const int diamondCount = pixelCount * kSparseDiamondPoints;
  const size_t paddedPoints = static_cast<size_t>(diamondCount + kSparseSimdPad);
  assert(pixelCount > 0 && pixelCount <= kMaxSparseTilePixels);
  assert(paddedPoints <= kMaxTileDensePoints);

  // Grow every scratch vector independently (issue #483): if a mid-resize
  // bad_alloc throws after resizing temperature, the next call must still
  // bring all remaining fields up to paddedPoints.
  for (std::vector<float> *field : {&bufs.temperature, &bufs.humidity, &bufs.weirdness,
                                    &bufs.river, &bufs.continental, &bufs.erosion,
                                    &bufs.peaksValleys, &bufs.ridge, &bufs.height,
                                    &bufs.erosionTemp})
  {
    if (field->size() < paddedPoints)
      field->resize(paddedPoints);
  }

  // Stage 1: build coordinate arrays for the 13-cell Manhattan diamonds in the
  // temporarily unused river (X) and erosionTemp (Z) scratch buffers.
  const int noiseOffset = static_cast<int>(NOISE_OFFSET);
  float *px = bufs.river.data();
  float *pz = bufs.erosionTemp.data();
  for (int lz = 0; lz < th; ++lz)
  {
    const int cz = colZ[lz];
    for (int lx = 0; lx < tw; ++lx)
    {
      const int cx = colX[lx];
      const int base = (lz * tw + lx) * kSparseDiamondPoints;
      for (int d = 0; d < kSparseDiamondPoints; ++d)
      {
        px[base + d] = static_cast<float>(cx + kDiamondDX[d] + noiseOffset);
        pz[base + d] = static_cast<float>(cz + kDiamondDZ[d] + noiseOffset);
      }
    }
  }
  for (int i = diamondCount; i < diamondCount + kSparseSimdPad; ++i)
  {
    px[i] = 0.0f;
    pz[i] = 0.0f;
  }

  // Stage 2: vectorized SIMD evaluation of the 8 base noise fields across the
  // packed diamonds. Coordinates match GenUniformGrid2D's float(int) bit-for-bit.
  m_continentalNoise->GenPositionArray2D(bufs.continental.data(), diamondCount, px, pz, 0.f, 0.f, m_seed);
  m_macroNoise->GenPositionArray2D(bufs.height.data(), diamondCount, px, pz, 0.f, 0.f, m_seed ^ 0x3175);
  m_erosionNoise->GenPositionArray2D(bufs.erosion.data(), diamondCount, px, pz, 0.f, 0.f, m_seed + 1000);
  m_peaksValleysNoise->GenPositionArray2D(bufs.peaksValleys.data(), diamondCount, px, pz, 0.f, 0.f, m_seed + 2000);
  m_ridgeNoise->GenPositionArray2D(bufs.ridge.data(), diamondCount, px, pz, 0.f, 0.f, m_seed + 3000);
  m_temperatureNoise->GenPositionArray2D(bufs.temperature.data(), diamondCount, px, pz, 0.f, 0.f, m_seed + 6000);
  m_humidityNoise->GenPositionArray2D(bufs.humidity.data(), diamondCount, px, pz, 0.f, 0.f, m_seed + 7000);
  m_weirdnessNoise->GenPositionArray2D(bufs.weirdness.data(), diamondCount, px, pz, 0.f, 0.f, m_seed + 8000);

  // Stage 3: compose continentality, relief height, and exact scan-order
  // thermal erosion for each pixel's center column.
  for (int lz = 0; lz < th; ++lz)
  {
    const int cz = colZ[lz];
    for (int lx = 0; lx < tw; ++lx)
    {
      const int cx = colX[lx];
      const int k = lz * tw + lx;
      const int base = k * kSparseDiamondPoints;
      float h13[kSparseDiamondPoints];
      for (int d = 0; d < kSparseDiamondPoints; ++d)
      {
        const auto p = provinceAt(cx + kDiamondDX[d], cz + kDiamondDZ[d]);
        const float cont = composeContinent(bufs.height[base + d], bufs.continental[base + d], p);
        if (d == kDiamondCenter)
          bufs.continental[base + kDiamondCenter] = cont;
        h13[d] = composeRelief(
                     cont, p.uplift, p.fragmentation, bufs.erosion[base + d],
                     bufs.peaksValleys[base + d], bufs.ridge[base + d],
                     bufs.weirdness[base + d], bufs.temperature[base + d],
                     bufs.humidity[base + d])
                     .height;
      }

      // Exact scan-order accumulation matching applyCanonicalErosion:
      // top (0,-1) -> left (-1,0) -> self (0,0) -> right (+1,0) -> bottom (0,+1).
      float hPost = h13[kDiamondCenter];
      hPost += erosionMoveAmount(h13, 2, 1, 3, 0, 6, 3);
      hPost += erosionMoveAmount(h13, 5, 4, 6, 1, 9, 1);
      hPost -= erosionMoveAmount(h13, 6, 5, 7, 2, 10, -1);
      hPost += erosionMoveAmount(h13, 7, 6, 8, 3, 11, 0);
      hPost += erosionMoveAmount(h13, 10, 9, 11, 6, 12, 2);

      // peaksValleys is dead for pixel <= k; safe because k <= k * 13.
      bufs.peaksValleys[k] = hPost;
    }
  }

  // Stage 4: compact center base inputs and sample the 3 regional climate/flora
  // fields ONLY for the pixelCount center columns (1x instead of 13x).
  std::array<float, kMaxSparseTilePixels + kSparseSimdPad> centerX{};
  std::array<float, kMaxSparseTilePixels + kSparseSimdPad> centerZ{};
  for (int lz = 0; lz < th; ++lz)
  {
    const float fz = static_cast<float>(colZ[lz] + noiseOffset);
    for (int lx = 0; lx < tw; ++lx)
    {
      const int k = lz * tw + lx;
      const int c = k * kSparseDiamondPoints + kDiamondCenter;
      bufs.continental[k] = bufs.continental[c];
      bufs.temperature[k] = bufs.temperature[c];
      bufs.humidity[k] = bufs.humidity[c];
      centerX[k] = static_cast<float>(colX[lx] + noiseOffset);
      centerZ[k] = fz;
    }
  }

  m_regionalClimate->GenPositionArray2D(bufs.river.data(), pixelCount, centerX.data(), centerZ.data(), 0.f, 0.f, m_seed ^ 0x4791);
  m_regionalClimate->GenPositionArray2D(bufs.erosionTemp.data(), pixelCount, centerX.data(), centerZ.data(), 0.f, 0.f, m_seed ^ 0x53ad);
  m_regionalClimate->GenPositionArray2D(bufs.ridge.data(), pixelCount, centerX.data(), centerZ.data(), 0.f, 0.f, m_seed ^ 0x645b);

  for (int k = 0; k < pixelCount; ++k)
  {
    const float hPost = bufs.peaksValleys[k];
    const auto climate = worldgen::baseClimate(
        bufs.river[k], bufs.erosionTemp[k],
        bufs.temperature[k], bufs.humidity[k],
        bufs.continental[k], hPost - SEA_LEVEL);
    bufs.temperature[k] = climate.temperature;
    bufs.humidity[k] = climate.humidity;
    bufs.height[k] = hPost;
    bufs.erosionTemp[k] = hPost;
    bufs.river[k] = 0.0f;
  }

  // Stage 5: sparse river shaping over the center pixels and their 4 cardinal
  // neighbors (whose positive water stage drives the closing height stencil).
  // bufs.erosion and bufs.weirdness retain all 13*pixelCount slots until Stage 6.
  std::array<std::array<float, 4>, kMaxSparseTilePixels> riverN{};
  const auto graph = drainage();
  constexpr int pad = 118;
  constexpr int margin = pad - worldgen::junctionInset;

  auto applyReachToRange = [&](int x0, int z0, int x1, int z1,
                               int lxBeginBox, int lxEndBox,
                               int lzBeginBox, int lzEndBox) {
    const int w = x1 - x0 + 1;
    const int h = z1 - z0 + 1;
    const int minX = worldgen::drainageCell(x0 - margin) - 1;
    const int minZ = worldgen::drainageCell(z0 - margin) - 1;
    const int maxX = worldgen::drainageCell(x1 + margin) + 1;
    const int maxZ = worldgen::drainageCell(z1 + margin) + 1;

    for (int cz = minZ; cz <= maxZ; ++cz)
      for (int cx = minX; cx <= maxX; ++cx)
      {
        const auto link = graph.link(cx, cz);
        if (link.elevation <= SEA_LEVEL) continue;
        const auto d = graph.link(cx + link.dx, cz + link.dz);
        if (std::min(link.x, d.x) > x1 + pad || std::max(link.x, d.x) < x0 - pad ||
            std::min(link.z, d.z) > z1 + pad || std::max(link.z, d.z) < z0 - pad) continue;
        const float dx = float(d.x - link.x), dz = float(d.z - link.z);
        const float cross2 = dx * float((z0 - link.z) + (z1 - link.z))
                           - dz * float((x0 - link.x) + (x1 - link.x));
        if (std::abs(cross2) > std::abs(dx) * h + std::abs(dz) * w
            + 2.f * (pad + 1) * std::sqrt(dx * dx + dz * dz)) continue;
        const auto a = graph.node(cx, cz);
        const bool lake = a.terminal();
        const bool dry = !a.active(SEA_LEVEL);
        if (dry && (lake || a.discharge < 2 || a.runoff > 1)) continue;
        const bool mouth = d.elevation <= SEA_LEVEL;
        const int drop = a.level - d.level;
        const bool falls = drop >= 18 && (a.hash & 3u) == 0;
        const int steps = std::clamp(drop, 1, falls ? 3 : 16);
        const auto corridor = worldgen::ReachCorridor::from(a, d, SEA_LEVEL);
        const float span = corridor.span;
        const float ux = corridor.ux, uz = corridor.uz;
        const float width = corridor.width;
        const float tarn = a.tarn() ? 12.f + float(a.hash % 8) : 0.f;
        const float shoulder = dry ? 4.f : 8.f + a.order() * 4.f;
        const bool split = corridor.split;
        const float spread = lake ? 18.f : std::abs(a.bend) + std::abs(corridor.meander)
            + corridor.sway + (split ? 30.f : 0.f) + 1.f;
        const int reach = int(std::ceil(width + std::max(spread, tarn + 1.f) + shoulder));
        const int left = std::max(x0, std::min(a.x, d.x) - reach);
        const int right = std::min(x1, std::max(a.x, d.x) + reach);
        const int front = std::max(z0, std::min(a.z, d.z) - reach);
        const int back = std::min(z1, std::max(a.z, d.z) + reach);
        if (left > right || front > back) continue;

        const int lxBegin = static_cast<int>(
            std::lower_bound(colX + lxBeginBox, colX + lxEndBox, left - 1) - colX);
        const int lxEnd = static_cast<int>(
            std::upper_bound(colX + lxBeginBox, colX + lxEndBox, right + 1) - colX);
        const int lzBegin = static_cast<int>(
            std::lower_bound(colZ + lzBeginBox, colZ + lzEndBox, front - 1) - colZ);
        const int lzEnd = static_cast<int>(
            std::upper_bound(colZ + lzBeginBox, colZ + lzEndBox, back + 1) - colZ);

        auto evalPoint = [&](int x, int z, float erosionVal, float weirdVal,
                             float &outBank, float &outDistance, float &outRadius,
                             float &outPool, int &outLevel) -> bool {
          const float cross = float(z - a.z) * ux - float(x - a.x) * uz;
          if (std::abs(cross) > reach) return false;
          const float along = float(x - a.x) * ux + float(z - a.z) * uz;
          const float t = lake ? 0.f : std::clamp(along / span, 0.f, 1.f);
          const float center = corridor.centerOffset(t);
          const float fan = corridor.estuaryFan(t);
          const float drift = corridor.estuaryDrift(fan, t, erosionVal);
          const float side = cross - center - drift;
          const float lateral = std::abs(side) - fan * (width + 3.f);
          const float end = along - t * span;
          float distance = std::sqrt(lateral * lateral + end * end);
          const float noise = std::clamp(weirdVal, -1.f, 1.f);
          float shore = 0.f;
          if (lake)
          {
            const float axis = (a.hash & 1u) ? cross : along;
            const float minor = (a.hash & 1u) ? along : cross;
            const float skew = minor + ((a.hash & 2u) ? 0.35f : -0.35f) * axis;
            distance = std::sqrt(distance * distance + skew * skew);
            shore = width * (0.18f * std::sin(axis * 4.5f / width + noise)
                + 0.12f * std::sin(minor * 6.f / width - noise));
          }
          const float pool = tarn * (1.f - worldgen::blend(0.f, 0.09f, t));
          const float radius = pool + corridor.armRadius(fan, side > 0.f)
              + (lake ? shore : noise * 0.45f);
          const float bank = distance - radius;
          if (bank > shoulder) return false;
          outBank = bank;
          outDistance = distance;
          outRadius = radius;
          outPool = pool;
          if (!dry)
          {
            const float grade = t < 0.25f ? a.firstGrade * worldgen::blend(0.09f, 0.25f, t)
                : t < 0.5f ? std::lerp(a.firstGrade, a.midGrade, worldgen::blend(0.25f, 0.5f, t))
                : t < 0.75f ? std::lerp(a.midGrade, a.lastGrade, worldgen::blend(0.5f, 0.75f, t))
                : std::lerp(a.lastGrade, 1.f, worldgen::blend(0.75f, mouth ? 0.82f : 0.91f, t));
            const int stepIdx = int(std::round(grade * steps));
            outLevel = a.level - (stepIdx * drop + steps / 2) / steps;
          }
          return true;
        };

        for (int lz = lzBegin; lz < lzEnd; ++lz)
        {
          const int czp = colZ[lz];
          for (int lx = lxBegin; lx < lxEnd; ++lx)
          {
            const int cxp = colX[lx];
            const int k = lz * tw + lx;
            const int base = k * kSparseDiamondPoints;

            if (cxp >= left && cxp <= right && czp >= front && czp <= back)
            {
              float bank = 0.f, distance = 0.f, radius = 0.f, pool = 0.f;
              int level = 0;
              if (evalPoint(cxp, czp,
                            bufs.erosion[base + kDiamondCenter],
                            bufs.weirdness[base + kDiamondCenter],
                            bank, distance, radius, pool, level))
              {
                if (dry)
                {
                  if (bufs.river[k] == 0.f && bufs.height[k] > SEA_LEVEL + 2)
                    bufs.height[k] -= 1.5f * (1.f - worldgen::blend(0.f, shoulder, bank));
                }
                else
                {
                  const float raw = bufs.erosionTemp[k];
                  if (raw < SEA_LEVEL - 2 && level == SEA_LEVEL)
                  {
                    if (bank <= 0.f)
                    {
                      bufs.river[k] = float(SEA_LEVEL);
                      bufs.height[k] = raw;
                    }
                  }
                  else if (bank <= 0.f)
                  {
                    const int depth = 2 + int((1.f - distance / radius) *
                        (lake ? width * 0.26f : a.order() * 1.5f + pool * 0.28f));
                    if (bufs.river[k] <= 0.f || level < bufs.river[k])
                    {
                      bufs.height[k] = float(level - depth);
                      bufs.river[k] = float(level);
                    }
                    else if (level == bufs.river[k])
                      bufs.height[k] = std::min(bufs.height[k], float(level - depth));
                  }
                  else
                  {
                    const float influence = 1.f - worldgen::blend(0.f, shoulder, bank);
                    if (!(bufs.river[k] > 0.f || influence <= -bufs.river[k]))
                    {
                      bufs.river[k] = -influence;
                      const float slope = drop > 10 ? 0.8f : 0.24f - 0.18f * bufs.humidity[k];
                      bufs.height[k] = std::lerp(raw, level + 0.5f + bank * slope, influence);
                    }
                  }
                }
              }
            }

            if (!dry)
            {
              for (int dir = 0; dir < 4; ++dir)
              {
                const int nx = cxp + kCardinalDX[dir];
                const int nz = czp + kCardinalDZ[dir];
                if (nx < left || nx > right || nz < front || nz > back) continue;
                float bank = 0.f, distance = 0.f, radius = 0.f, pool = 0.f;
                int level = 0;
                const int slot = base + kCardinalSlot[dir];
                if (evalPoint(nx, nz, bufs.erosion[slot], bufs.weirdness[slot],
                              bank, distance, radius, pool, level) && bank <= 0.f)
                {
                  float &rn = riverN[k][dir];
                  if (rn <= 0.f || level < rn)
                    rn = float(level);
                }
              }
            }
          }
        }
      }
  };

  const int64_t spanX = static_cast<int64_t>(colX[tw - 1]) - static_cast<int64_t>(colX[0]);
  const int64_t spanZ = static_cast<int64_t>(colZ[th - 1]) - static_cast<int64_t>(colZ[0]);
  if (spanX <= 2048 && spanZ <= 2048)
  {
    applyReachToRange(colX[0] - 1, colZ[0] - 1, colX[tw - 1] + 1, colZ[th - 1] + 1,
                      0, tw, 0, th);
  }
  else
  {
    // Extreme step (e.g. step = 1e20) where a tile spans millions of blocks:
    // query drainage cells per pixel so we never iterate empty intervening cells.
    for (int lz = 0; lz < th; ++lz)
      for (int lx = 0; lx < tw; ++lx)
        applyReachToRange(colX[lx] - 1, colZ[lz] - 1, colX[lx] + 1, colZ[lz] + 1,
                          lx, lx + 1, lz, lz + 1);
  }

  // Final riparian moisture and 4-neighbor height-clamping stencil, plus Stage 6
  // compaction of center erosion/weirdness so bufs[0..pixelCount-1] matches
  // TerrainColumnBuffers directly.
  for (int k = 0; k < pixelCount; ++k)
  {
    const float proximity = bufs.river[k] > 0.f ? 1.f : -bufs.river[k];
    bufs.humidity[k] = worldgen::riparianMoisture(bufs.humidity[k], proximity);
    for (int dir = 0; dir < 4; ++dir)
    {
      const float rj = riverN[k][dir];
      if (rj <= 0.f) continue;
      if (bufs.river[k] > 0.f)
        bufs.height[k] = std::min(bufs.height[k], rj - 1.f);
      else if (rj > SEA_LEVEL)
        bufs.height[k] = std::max(bufs.height[k], rj);
    }
    const int c = k * kSparseDiamondPoints + kDiamondCenter;
    bufs.erosion[k] = bufs.erosion[c];
    bufs.weirdness[k] = bufs.weirdness[c];
  }

  return paddedPoints;
}

std::vector<TerrainGenerator::BiomeRegionTile>
TerrainGenerator::buildBiomeRegionPlan(const BiomeRegionGrid &grid)
{
  if (!grid.valid())
    return {};
  // Bounded canonical domains with a two-column erosion halo. Clamping in
  // float before conversion also handles extremely small positive steps.
  // For sparse steps (step > 3.2), the 13-cell diamond path bounds scratch to
  // kSparseTileDim^2 * 13 + 16 <= kMaxTileDensePoints regardless of step.
  int tileDim = kSparseTileDim;
  if (grid.step <= 3.2f)
  {
    const float maxSpan = std::sqrt(static_cast<float>(kMaxTileDensePoints));
    const float dim = std::floor((maxSpan - 5.0f) / grid.step) + 1.0f;
    tileDim = static_cast<int>(std::clamp(dim, 1.0f, 32.0f));
  }
  std::vector<BiomeRegionTile> plan;
  for (int z = 0; z < grid.height;)
  {
    const int height = std::min(tileDim, grid.height - z);
    for (int x = 0; x < grid.width;)
    {
      const int width = std::min(tileDim, grid.width - x);
      plan.push_back({x, z, width, height});
      x += width;
    }
    z += height;
  }
  return plan;
}

template <int Halo, typename OutElem, typename EvalDenseFn, typename EvalFallbackFn>
bool TerrainGenerator::sampleRegionTileImpl(const BiomeRegionGrid &grid,
                                            const BiomeRegionTile &tile,
                                            std::vector<OutElem> &out,
                                            BiomeRegionScratch *scratch,
                                            const BiomeCancelCheck &shouldCancel,
                                            BiomeRegionStats *outStats,
                                            EvalDenseFn &&evalDense,
                                            EvalFallbackFn &&evalFallback) const
{
  out.clear();

  // Scratch owned by the caller when provided; otherwise a dedicated
  // thread-local so region capacity never lands in the shared chunk
  // generation buffers. Resolved before any early return so the retention
  // policy below holds on absolutely every exit.
  BiomeRegionScratch &bufs = scratch ? *scratch : s_biomeRegionScratch;

  // Enforce the scratch owner's retention policy on every exit - success,
  // cancellation, invalid request, or an exception propagating out.
  // Generic scratches retain at most the tiled bound; dedicated owners may
  // retain dense capacity up to kMaxDenseDomainPoints.
  struct ScratchTrimGuard
  {
    BiomeRegionScratch &target;
    ~ScratchTrimGuard() { target.trimOversizedCapacity(); }
  } trimGuard{bufs};

  if (!grid.valid() || tile.x < 0 || tile.z < 0 ||
      tile.width <= 0 || tile.height <= 0 ||
      tile.x > grid.width - tile.width || tile.z > grid.height - tile.height)
    return false;

  BiomeRegionStats localStats;
  BiomeRegionStats &stats = outStats ? *outStats : localStats;
  stats = {};

  const auto checkCancelled = [&shouldCancel]() {
    return static_cast<bool>(shouldCancel) && shouldCancel();
  };

  // Canonical voxel columns are clamped to a sane domain: extreme grid
  // parameters (e.g. enormous step or center) would otherwise overflow the
  // int math downstream (span differences, the + NOISE_OFFSET noise-domain
  // translation). One billion blocks is far beyond any reachable world.
  constexpr int64_t kColumnLimit = 1000000000;
  const auto canonicalColumn = [&grid, &tile, kColumnLimit](int xi, int zi) {
    const glm::ivec2 col = grid.columnAt(tile.x + xi, tile.z + zi);
    return glm::ivec2(
        static_cast<int>(std::clamp<int64_t>(col.x, -kColumnLimit, kColumnLimit)),
        static_cast<int>(std::clamp<int64_t>(col.y, -kColumnLimit, kColumnLimit)));
  };

  // Track the largest dense domain sampled in one shot for the stats.
  const auto updatePeak = [&stats](int64_t points) {
    if (static_cast<int64_t>(stats.peakDensePoints) < points)
    {
      stats.peakDensePoints = static_cast<size_t>(points);
      stats.peakScratchBytes =
          stats.peakDensePoints * kBiomeRegionScratchFields * sizeof(float);
    }
  };

  // Grow every scratch field independently (issue #483): an exception during a
  // partial resize can never leave shorter fields unresized on a subsequent call.
  const auto ensureScratch = [&](int64_t points) {
    const size_t n = static_cast<size_t>(points);
    for (std::vector<float> *field : {&bufs.temperature, &bufs.humidity, &bufs.weirdness,
                                      &bufs.river, &bufs.continental, &bufs.erosion,
                                      &bufs.peaksValleys, &bufs.ridge, &bufs.height,
                                      &bufs.erosionTemp})
    {
      if (field->size() < n)
        field->resize(n);
    }
  };

  // Compute true min/max canonical column bounds across all pixels in
  // [x0..x1] x [z0..z1] (issue #483): float overflow at extreme step can make
  // endpoints collapse while intermediate columns span the full domain.
  const auto computeColumnBounds = [&](int x0, int x1, int z0, int z1,
                                       int64_t &minX, int64_t &maxX,
                                       int64_t &minZ, int64_t &maxZ) {
    const glm::ivec2 first = canonicalColumn(x0, z0);
    minX = maxX = first.x;
    minZ = maxZ = first.y;
    for (int xi = x0 + 1; xi <= x1; ++xi)
    {
      const int cx = canonicalColumn(xi, z0).x;
      minX = std::min<int64_t>(minX, cx);
      maxX = std::max<int64_t>(maxX, cx);
    }
    for (int zi = z0 + 1; zi <= z1; ++zi)
    {
      const int cz = canonicalColumn(x0, zi).y;
      minZ = std::min<int64_t>(minZ, cz);
      maxZ = std::max<int64_t>(maxZ, cz);
    }
  };

  // Fill output pixels [x0..x1]x[z0..z1] from an already-sampled dense
  // block window at canonical step = 1.0f, with bounds-checked indexing.
  const auto fillOutputFromDense = [&](const TerrainColumnBuffers &buffers,
                                       int denseStartX, int denseStartZ,
                                       int denseW, int denseH,
                                       int x0, int x1, int z0, int z1) {
    for (int zi = z0; zi <= z1; ++zi)
    {
      for (int xi = x0; xi <= x1; ++xi)
      {
        const glm::ivec2 col = canonicalColumn(xi, zi);
        const int64_t denseX = static_cast<int64_t>(col.x) - static_cast<int64_t>(denseStartX);
        const int64_t denseZ = static_cast<int64_t>(col.y) - static_cast<int64_t>(denseStartZ);
        auto &slot = out[static_cast<size_t>(zi) * static_cast<size_t>(tile.width) +
                         static_cast<size_t>(xi)];
        if (denseX >= 0 && denseX < denseW && denseZ >= 0 && denseZ < denseH)
        {
          const size_t idx = static_cast<size_t>(denseZ) * static_cast<size_t>(denseW) +
                             static_cast<size_t>(denseX);
          slot = evalDense(buffers, static_cast<int>(idx), denseW, col.x, col.y);
        }
        else
        {
          slot = evalFallback(col.x, col.y);
        }
      }
    }
  };

  const auto runSparseTile = [&](int x0, int x1, int z0, int z1) {
    const int tw = x1 - x0 + 1;
    const int th = z1 - z0 + 1;
    int colX[kSparseTileDim];
    int colZ[kSparseTileDim];
    for (int lx = 0; lx < tw; ++lx)
      colX[lx] = canonicalColumn(x0 + lx, z0).x;
    for (int lz = 0; lz < th; ++lz)
      colZ[lz] = canonicalColumn(x0, z0 + lz).y;
    const size_t paddedPoints = sampleSparseDiamondTile(colX, tw, colZ, th, bufs);
    TerrainColumnBuffers buffers{
        .continental = bufs.continental.data(),
        .erosion = bufs.erosion.data(),
        .peaksValleys = bufs.peaksValleys.data(),
        .ridge = bufs.ridge.data(),
        .temperature = bufs.temperature.data(),
        .humidity = bufs.humidity.data(),
        .weirdness = bufs.weirdness.data(),
        .river = bufs.river.data(),
        .heightMap = bufs.height.data(),
        .erosionTemp = bufs.erosionTemp.data()};
    for (int lz = 0; lz < th; ++lz)
    {
      const size_t rowOffset =
          static_cast<size_t>(z0 + lz) * static_cast<size_t>(tile.width) +
          static_cast<size_t>(x0);
      for (int lx = 0; lx < tw; ++lx)
        out[rowOffset + static_cast<size_t>(lx)] =
            evalDense(buffers, lz * tw + lx, tw, colX[lx], colZ[lz]);
    }
    ++stats.denseTiles;
    updatePeak(static_cast<int64_t>(paddedPoints));
  };

  int64_t minWorldX = 0, maxWorldX = 0, minWorldZ = 0, maxWorldZ = 0;
  computeColumnBounds(0, tile.width - 1, 0, tile.height - 1,
                      minWorldX, maxWorldX, minWorldZ, maxWorldZ);

  // Spans in int64_t: extreme grid parameters must not overflow.
  const int64_t spanX = maxWorldX - minWorldX + 1;
  const int64_t spanZ = maxWorldZ - minWorldZ + 1;

  constexpr int HALO = Halo;
  const int64_t denseWidth = spanX + 2 * HALO;
  const int64_t denseHeight = spanZ + 2 * HALO;
  const int64_t totalDensePoints = denseWidth * denseHeight;

  const size_t outputCount = static_cast<size_t>(tile.width) * static_cast<size_t>(tile.height);

  if constexpr (HALO == 2)
  {
    if (shouldUseSparseDiamond(tile.width, tile.height, totalDensePoints))
    {
      if (checkCancelled())
        return false;

      out.resize(outputCount);
      runSparseTile(0, tile.width - 1, 0, tile.height - 1);

      // Late cancellation: never return a fully-sampled but rejected result.
      if (checkCancelled())
      {
        out.clear();
        return false;
      }
      return true;
    }
  }

  const bool preferSparseTiled =
      (HALO == 2) && (totalDensePoints > static_cast<int64_t>(outputCount) * 10);

  if (!preferSparseTiled && totalDensePoints <= static_cast<int64_t>(kMaxDenseDomainPoints))
  {
    if (checkCancelled())
      return false;

    out.resize(outputCount);
    ensureScratch(totalDensePoints);

    TerrainColumnBuffers buffers{
        .continental = bufs.continental.data(),
        .erosion = bufs.erosion.data(),
        .peaksValleys = bufs.peaksValleys.data(),
        .ridge = bufs.ridge.data(),
        .temperature = bufs.temperature.data(),
        .humidity = bufs.humidity.data(),
        .weirdness = bufs.weirdness.data(),
        .river = bufs.river.data(),
        .heightMap = bufs.height.data(),
        .erosionTemp = bufs.erosionTemp.data()};

    const int denseStartX = static_cast<int>(minWorldX) - HALO;
    const int denseStartZ = static_cast<int>(minWorldZ) - HALO;

    sampleTerrainColumnFields(buffers,
                              denseStartX + static_cast<int>(NOISE_OFFSET),
                              denseStartZ + static_cast<int>(NOISE_OFFSET),
                              static_cast<int>(denseWidth),
                              static_cast<int>(denseHeight));
    calculateTerrainHeights(buffers, static_cast<int>(denseWidth),
                            static_cast<int>(denseHeight));
    applyCanonicalErosion(buffers.heightMap, static_cast<int>(denseWidth),
                          static_cast<int>(denseHeight), buffers.erosionTemp);

    shapeRivers(buffers, denseStartX, denseStartZ, int(denseWidth), int(denseHeight));
    fillOutputFromDense(buffers, denseStartX, denseStartZ,
                        static_cast<int>(denseWidth), static_cast<int>(denseHeight),
                        0, tile.width - 1, 0, tile.height - 1);
    ++stats.denseTiles;
    updatePeak(totalDensePoints);

    // Late cancellation: never return a fully-sampled but rejected result.
    if (checkCancelled())
    {
      out.clear();
      return false;
    }
    return true;
  }

  // Bounded tiled path for large regions / zoom-outs. Sparse Halo=2 grids
  // tile into kSparseTileDim^2 blocks using the exact 13-cell Manhattan
  // diamond; denser grids derive tileDim from grid.step so each tile's
  // haloed dense domain always fits in kMaxTileDensePoints. The point-query
  // fallback below is a safety net, not the normal path for any zoom.
  constexpr int kMaxTileDim = 32;
  int tileDim = kSparseTileDim;
  if (!preferSparseTiled)
  {
    const float maxTileSpan = std::sqrt(static_cast<float>(kMaxTileDensePoints));
    const float tileDimF =
        std::floor((maxTileSpan - 1.0f - static_cast<float>(2 * HALO)) / grid.step) + 1.0f;
    tileDim = static_cast<int>(std::clamp(tileDimF, 1.0f, static_cast<float>(kMaxTileDim)));
  }

  const int tilesX = (tile.width + tileDim - 1) / tileDim;
  const int tilesZ = (tile.height + tileDim - 1) / tileDim;

  out.resize(outputCount);

  // Tiles are processed sequentially in fixed order: the result depends only
  // on the grid and the seed, never on scheduling. TerrainGenerator does not
  // spawn threads and does not decide CPU policy; the caller chooses when and
  // on which worker the call runs. The Engine can schedule independent
  // rectangles from buildBiomeRegionPlan() as TaskPriority::Low jobs.
  for (int tz = 0; tz < tilesZ; ++tz)
  {
    for (int tx = 0; tx < tilesX; ++tx)
    {
      // Cancellation checkpoint: polled before every tile so a long
      // zoomed-out map build can be abandoned promptly.
      if (checkCancelled())
      {
        out.clear();
        return false;
      }

      const int x0 = tx * tileDim;
      const int z0 = tz * tileDim;
      const int x1 = std::min(x0 + tileDim - 1, tile.width - 1);
      const int z1 = std::min(z0 + tileDim - 1, tile.height - 1);

      int64_t tMinX = 0, tMaxX = 0, tMinZ = 0, tMaxZ = 0;
      computeColumnBounds(x0, x1, z0, z1, tMinX, tMaxX, tMinZ, tMaxZ);

      const int64_t tDenseW = (tMaxX - tMinX + 1) + 2 * HALO;
      const int64_t tDenseH = (tMaxZ - tMinZ + 1) + 2 * HALO;
      const int64_t tDensePoints = tDenseW * tDenseH;

      if constexpr (HALO == 2)
      {
        if (shouldUseSparseDiamond(x1 - x0 + 1, z1 - z0 + 1, tDensePoints))
        {
          runSparseTile(x0, x1, z0, z1);
          continue;
        }
      }

      if (tDensePoints <= static_cast<int64_t>(kMaxTileDensePoints)) // guaranteed by tileDim; kept as a guard
      {
        ensureScratch(tDensePoints);

        TerrainColumnBuffers buffers{
            .continental = bufs.continental.data(),
            .erosion = bufs.erosion.data(),
            .peaksValleys = bufs.peaksValleys.data(),
            .ridge = bufs.ridge.data(),
            .temperature = bufs.temperature.data(),
            .humidity = bufs.humidity.data(),
            .weirdness = bufs.weirdness.data(),
            .river = bufs.river.data(),
            .heightMap = bufs.height.data(),
            .erosionTemp = bufs.erosionTemp.data()};

        const int tDenseStartX = static_cast<int>(tMinX) - HALO;
        const int tDenseStartZ = static_cast<int>(tMinZ) - HALO;

        sampleTerrainColumnFields(buffers,
                                  tDenseStartX + static_cast<int>(NOISE_OFFSET),
                                  tDenseStartZ + static_cast<int>(NOISE_OFFSET),
                                  static_cast<int>(tDenseW),
                                  static_cast<int>(tDenseH));
        calculateTerrainHeights(buffers, static_cast<int>(tDenseW),
                                static_cast<int>(tDenseH));
        applyCanonicalErosion(buffers.heightMap, static_cast<int>(tDenseW),
                              static_cast<int>(tDenseH), buffers.erosionTemp);

        shapeRivers(buffers, tDenseStartX, tDenseStartZ, int(tDenseW), int(tDenseH));
        fillOutputFromDense(buffers, tDenseStartX, tDenseStartZ,
                            static_cast<int>(tDenseW), static_cast<int>(tDenseH),
                            x0, x1, z0, z1);
        ++stats.denseTiles;
        updatePeak(tDensePoints);
      }
      else
      {
        // Safety net only: evaluate point canonical columns directly.
        for (int zi = z0; zi <= z1; ++zi)
        {
          for (int xi = x0; xi <= x1; ++xi)
          {
            const glm::ivec2 col = canonicalColumn(xi, zi);
            out[static_cast<size_t>(zi) * static_cast<size_t>(tile.width) +
                static_cast<size_t>(xi)] = evalFallback(col.x, col.y);
          }
        }
        stats.fallbackPixels += static_cast<uint64_t>(x1 - x0 + 1) *
                                static_cast<uint64_t>(z1 - z0 + 1);
      }
    }
  }

  return true;
}

bool TerrainGenerator::getBiomeRegionTile(const BiomeRegionGrid &grid,
                                          const BiomeRegionTile &tile,
                                          std::vector<BiomeType> &outBiomes,
                                          BiomeRegionScratch *scratch,
                                          const BiomeCancelCheck &shouldCancel,
                                          BiomeRegionStats *outStats) const
{
  return sampleRegionTileImpl<2>(
      grid, tile, outBiomes, scratch, shouldCancel, outStats,
      [this](const TerrainColumnBuffers &buffers, int idx, int, int, int) {
        return evaluateBiomeAt(buffers, idx);
      },
      [this](int wx, int wz) {
        return evaluateBiomeColumn(wx, wz);
      });
}

bool TerrainGenerator::getTerrainSampleRegionTile(const BiomeRegionGrid &grid,
                                                  const BiomeRegionTile &tile,
                                                  std::vector<TerrainSample> &outSamples,
                                                  BiomeRegionScratch *scratch,
                                                  const BiomeCancelCheck &shouldCancel,
                                                  BiomeRegionStats *outStats) const
{
  return sampleRegionTileImpl<2>(
      grid, tile, outSamples, scratch, shouldCancel, outStats,
      [this](const TerrainColumnBuffers &buffers, int idx, int, int x, int z) {
        return evaluateSampleAt(buffers, idx, x, z);
      },
      [this](int wx, int wz) {
        return getTerrainSample(wx, wz);
      });
}

bool TerrainGenerator::getTerrainSampleRegion(const BiomeRegionGrid &grid,
                                              std::vector<TerrainSample> &outSamples,
                                              BiomeRegionScratch *scratch,
                                              const BiomeCancelCheck &shouldCancel,
                                              BiomeRegionStats *outStats) const
{
  return getTerrainSampleRegionTile(grid, {0, 0, grid.width, grid.height},
                                    outSamples, scratch, shouldCancel, outStats);
}

bool TerrainGenerator::getSurfaceContextRegionTile(const BiomeRegionGrid &grid,
                                                   const BiomeRegionTile &tile,
                                                   std::vector<SurfaceContext> &outContexts,
                                                   BiomeRegionScratch *scratch,
                                                   const BiomeCancelCheck &shouldCancel,
                                                   BiomeRegionStats *outStats) const
{
  return sampleRegionTileImpl<kSurfaceContextHalo>(
      grid, tile, outContexts, scratch, shouldCancel, outStats,
      [this](const TerrainColumnBuffers &buffers, int idx, int stride, int x, int z) {
        return evaluateSurfaceContextAt(buffers, idx, stride, x, z);
      },
      [this](int wx, int wz) {
        return sampleSurfaceContext(wx, wz);
      });
}

bool TerrainGenerator::getSurfaceContextRegion(const BiomeRegionGrid &grid,
                                               std::vector<SurfaceContext> &outContexts,
                                               BiomeRegionScratch *scratch,
                                               const BiomeCancelCheck &shouldCancel,
                                               BiomeRegionStats *outStats) const
{
  return getSurfaceContextRegionTile(grid, {0, 0, grid.width, grid.height},
                                     outContexts, scratch, shouldCancel, outStats);
}

// =============================================
// HEIGHT CALCULATION
// =============================================

// Rock exposure: post-erosion neighbor height delta above which vegetated
// surfaces turn to bare stone/gravel (cliff faces).
static constexpr float ROCKY_SLOPE_THRESHOLD = 2.0f;

// Height clamping
// static constexpr int   HEIGHT_CEILING_MARGIN =  32; // Moved up

TerrainGenerator::ReliefSample TerrainGenerator::composeRelief(
    float continental, float uplift, float fragmentation, float erosion,
    float peaksValleys, float axis, float weirdness, float temperature, float humidity)
{
  using worldgen::blend;
  const float land = worldgen::landFactor(continental);
  const float inland = worldgen::inlandFactor(continental);
  const float pv = std::clamp(peaksValleys, -1.f, 1.f);
  const auto weights = worldgen::reliefWeights(uplift, fragmentation, erosion, weirdness);

  // Broad shoulders under a narrower crest. Transverse weathering corridors
  // lower saddles across the divide and expand as erosion increases.
  const float distance = std::abs(axis + 0.10f * pv);
  const float shoulder = 1.f - blend(0.f, 0.76f, distance);
  const float crest = 1.f - blend(0.f, 0.26f, distance);
  const float wear = blend(-0.32f, 0.32f, erosion);
  const float valley = 1.f - blend(0.035f, 0.20f + 0.18f * wear, std::abs(weirdness));
  const float incision = valley * (0.42f + 0.48f * wear);
  const float massif = 16.f + 12.f * pv + (1.f - incision) *
      (48.f * shoulder + crest * (60.f + 36.f * pv));
  // The same corridor cuts a narrow gorge in resistant tableland. These
  // forms have no water level or flow direction. Drainage owns both.
  const float gorge = 1.f - blend(0.02f, 0.115f, std::abs(axis + 0.16f * pv));
  const std::array<float, 6> profiles = {
      10.f + pv * 10.f - 5.f * incision,
      20.f + 34.f * blend(-0.13f, 0.09f, axis) + pv * 5.f,
      massif,
      53.f + pv * 8.f - gorge * (31.f + 14.f * wear),
      12.f + 61.f * blend(-0.05f, 0.05f, axis + 0.15f * pv) + 6.f * pv,
      3.f + 25.f * blend(0.23f, 0.68f, distance) + 4.f * pv};
  float relief = 0.f;
  for (size_t i = 0; i < weights.size(); ++i) relief += profiles[i] * weights[i];
  // Climate signatures are continuous; the discrete biome never feeds back
  // into its own height and cannot introduce a seam in canonical queries.
  const float arid = blend(0.15f, 0.55f, temperature) * (1.f - blend(-0.5f, -0.05f, humidity));
  const float wet = blend(0.25f, 0.65f, humidity) * (1.f - blend(0.35f, 0.75f, std::abs(erosion)));
  const float dune = 4.f + 7.f * std::pow(0.5f + 0.5f * std::sin(pv * 16.f + weirdness * 5.f), 2.f);
  relief = std::lerp(relief, relief * 0.75f + dune, arid);
  relief = std::lerp(relief, 2.f + pv * 2.f, wet * (1.f - weights[2]));
  const float terrace = std::floor(relief / 7.f) * 7.f +
      blend(0.45f, 0.95f, relief / 7.f - std::floor(relief / 7.f)) * 7.f;
  relief = std::lerp(relief, terrace, arid * 0.85f);
  const float oasis = arid * blend(0.44f, 0.70f, weirdness) * (1.f - blend(-0.1f, 0.1f, erosion));
  // The weight saturates before peaking, so the lerp target must sit well
  // below sea level: the core keeps a real water floor, not a shallow dish.
  relief = std::lerp(relief, -8.f, std::min(1.f, oasis * 1.35f));
  const float volcanic = blend(0.40f, 0.65f, temperature) * blend(0.36f, 0.65f, weirdness)
      * (1.f - blend(0.08f, 0.35f, erosion));
  const float cone = 48.f + 80.f * blend(0.30f, 0.72f, weirdness)
      - 42.f * blend(0.72f, 0.86f, weirdness);
  relief = std::lerp(relief, cone, volcanic);
  const float shelf = blend(worldgen::kContinentShelfLo, worldgen::kContinentShelfHi, continental);
  const float rocky = blend(0.35f, 0.78f, fragmentation) * blend(-0.2f, 0.35f, axis);
  const float ocean = std::lerp(-42.f + pv * 10.f, -9.f + pv * 5.f - rocky * 10.f, shelf);
  relief += rocky * 52.f * (1.f - inland);
  float height = std::lerp(ocean, relief * (0.25f + 0.75f * inland), land);
  // Smooth shoulder above 184, asymptotic to 216 (40 blocks of headroom).
  const float excess = std::max(0.f, height - 120.f);
  height -= excess * excess / (32.f + excess);
  return {SEA_LEVEL + height, inland * weights[2] * crest * (1.f - incision),
          inland * (weights[2] * valley + weights[3] * gorge), 0.f};
}

void TerrainGenerator::applyCanonicalErosion(float *heightMap, int width, int height,
                                            float *tempBuffer) const
{
  if (width < 2 || height < 2)
    return;

  assert(heightMap != nullptr);

  using Clock = std::chrono::steady_clock;
  const auto erosionStart =
      m_activeProfile ? Clock::now() : Clock::time_point{};

  // 1. Single Thermal Erosion pass (smooths overly steep slopes deterministically)
  // Cells with at least 2 cells of halo from the border are fully deterministic
  // across sampling windows because all four neighbors are processed and their
  // give-decisions only read sampled values within the window.
  const float talusAngle = 0.6f;  // Max allowed height diff between adjacent cells
  const float thermalRate = 0.5f; // Fraction of material to move
  const int totalCount = width * height;

  float *tempMap = tempBuffer;
  if (!tempMap)
  {
    if (totalCount <= EXT_SIZE * EXT_SIZE)
    {
      tempMap = s_genBuffers.erosionTempMap.data();
    }
    else
    {
      // Rare fallback for large-domain erosion without a caller-provided
      // temp buffer; kept thread-local and separate from GenBuffers.
      static thread_local std::vector<float> fallbackTemp;
      if (fallbackTemp.size() < static_cast<size_t>(totalCount))
        fallbackTemp.resize(static_cast<size_t>(totalCount));
      tempMap = fallbackTemp.data();
    }
  }
  std::copy(heightMap, heightMap + totalCount, tempMap);

  for (int z = 1; z < height - 1; ++z)
  {
    for (int x = 1; x < width - 1; ++x)
    {
      int idx = z * width + x;
      float h = tempMap[idx];

      float maxDiff = 0.0f;
      int maxDiffIdx = -1;

      // Check 4 neighbors
      const int neighbors[4] = {idx - 1, idx + 1, idx - width, idx + width};
      for (int i = 0; i < 4; ++i)
      {
        float diff = h - tempMap[neighbors[i]];
        if (diff > maxDiff)
        {
          maxDiff = diff;
          maxDiffIdx = neighbors[i];
        }
      }

      if (maxDiff > talusAngle && maxDiffIdx != -1)
      {
        float moveAmount = (maxDiff - talusAngle) * thermalRate;
        heightMap[idx] -= moveAmount;
        heightMap[maxDiffIdx] += moveAmount;
      }
    }
  }
  if (m_activeProfile)
    m_activeProfile->erosionMs +=
        std::chrono::duration<double, std::milli>(Clock::now() - erosionStart)
            .count();
}
  // Hydraulic Erosion pass removed because particle simulation causes
  // boundary mismatches across asynchronously generated chunks.


// =============================================
// VEGETATION GENERATION
// =============================================

namespace
{

/// Species helpers mirroring the placeTree switch — used for bushes / fallen logs.
inline TextureType leafTypeForBiome(BiomeType biome, uint32_t h)
{
  switch (biome)
  {
  case BIOME_SNOWY_TAIGA:
  case BIOME_REDWOOD_FOREST:
    return TextureType::SPRUCE_LEAVES;
  case BIOME_MOUNTAINS:
    return ((h % 10) < 7) ? TextureType::SPRUCE_LEAVES : TextureType::OAK_LEAVES;
  case BIOME_BIRCH_FOREST:
    return ((h % 5) < 4) ? TextureType::BIRCH_LEAVES : TextureType::OAK_LEAVES;
  case BIOME_CHERRY_GROVE:
    return TextureType::CHERRY_LEAVES;
  case BIOME_DARK_FOREST:
  case BIOME_AUTUMN_FOREST:
  {
    const uint32_t r = h % 20;
    if (r < 12)
      return TextureType::DARK_OAK_LEAVES;
    if (r < 17)
      return TextureType::SPRUCE_LEAVES;
    return TextureType::BIRCH_LEAVES;
  }
  case BIOME_JUNGLE:
  case BIOME_BAMBOO_JUNGLE:
    return TextureType::JUNGLE_LEAVES;
  case BIOME_MANGROVE_SWAMP:
    return TextureType::MANGROVE_LEAVES;
  case BIOME_SAVANNA:
  case BIOME_OASIS:
    return TextureType::ACACIA_LEAVES;
  case BIOME_MOOR:
    return (h & 1u) == 0u ? TextureType::SPRUCE_LEAVES
                          : TextureType::OAK_LEAVES;
  case BIOME_MUSHROOM_FIELDS:
    return (h & 1u) == 0u ? TextureType::RED_MUSHROOM_BLOCK
                          : TextureType::BROWN_MUSHROOM_BLOCK;
  default:
    return TextureType::OAK_LEAVES;
  }
}

inline TextureType logTypeForBiome(BiomeType biome, uint32_t h)
{
  switch (biome)
  {
  case BIOME_SNOWY_TAIGA:
  case BIOME_REDWOOD_FOREST:
    return TextureType::SPRUCE_LOG;
  case BIOME_MOUNTAINS:
    return ((h % 10) < 7) ? TextureType::SPRUCE_LOG : TextureType::OAK_LOG;
  case BIOME_BIRCH_FOREST:
    return ((h % 5) < 4) ? TextureType::BIRCH_LOG : TextureType::OAK_LOG;
  case BIOME_CHERRY_GROVE:
    return TextureType::CHERRY_LOG;
  case BIOME_DARK_FOREST:
  case BIOME_AUTUMN_FOREST:
  {
    const uint32_t r = h % 20;
    if (r < 12)
      return TextureType::DARK_OAK_LOG;
    if (r < 17)
      return TextureType::SPRUCE_LOG;
    return TextureType::BIRCH_LOG;
  }
  case BIOME_JUNGLE:
    return TextureType::JUNGLE_LOG;
  case BIOME_MANGROVE_SWAMP:
    return TextureType::MANGROVE_LOG;
  case BIOME_BAMBOO_JUNGLE:
    return TextureType::BAMBOO_BLOCK;
  case BIOME_SAVANNA:
  case BIOME_OASIS:
    return TextureType::ACACIA_LOG;
  case BIOME_MOOR:
    return (h & 1u) == 0u ? TextureType::SPRUCE_LOG : TextureType::OAK_LOG;
  case BIOME_MUSHROOM_FIELDS:
    return TextureType::MUSHROOM_STEM;
  default:
    return TextureType::OAK_LOG;
  }
}

} // namespace

size_t TerrainGenerator::generationScratchBytes() { return sizeof(GenBuffers); }

size_t TerrainGenerator::regionScratchBytes(const BiomeRegionScratch &scratch)
{
  // Capacity, not size: the retained side is what stays mapped between calls.
  size_t points = 0;
  for (const std::vector<float> *field :
       {&scratch.temperature, &scratch.humidity, &scratch.weirdness,
        &scratch.river, &scratch.continental, &scratch.erosion,
        &scratch.peaksValleys, &scratch.ridge, &scratch.height,
        &scratch.erosionTemp})
    points += field->capacity();
  return points * sizeof(float);
}

size_t TerrainGenerator::threadRegionScratchBytes()
{
  return regionScratchBytes(s_biomeRegionScratch);
}

// No readback of decorated voxels for cross-column decisions.
struct TerrainGenerator::VegHaloCtx
{
  const TerrainGenerator &gen;
  const GenBuffers &buf;
  std::array<int16_t, EXT_SIZE * EXT_SIZE> &supports;
  int chunkX, chunkZ;
  const worldgen::MaternCandidate *pool{};
  size_t count{};
  const worldgen::MaternCandidate *self{};

  float densityAt(int x, int y, int z, int i) const
  {
    float density = static_cast<float>(buf.extHeights[i] - y);
    const float amp = perturbation(i);
    if (amp > 0.f && density > -8.f && density < 12.f)
      density += gen.m_surface3DNoise->GenSingle3D(
          static_cast<float>(chunkX + x) + NOISE_OFFSET, static_cast<float>(y),
          static_cast<float>(chunkZ + z) + NOISE_OFFSET, gen.m_seed + 6000)
          * amp * std::max(0.f, 1.f - std::abs(density) / 12.f);
    return density;
  }

  int support(int x, int z) const
  {
    const int i = (z + EXT_CORE_OFFSET) * EXT_SIZE + x + EXT_CORE_OFFSET;
    if (supports[i] != -2) return supports[i];
    const int h = buf.extHeights[i];
    const float wx = static_cast<float>(chunkX + x) + NOISE_OFFSET;
    const float wz = static_cast<float>(chunkZ + z) + NOISE_OFFSET;
    const int top = h + static_cast<int>(std::ceil(perturbation(i)));
    for (int y = std::min(CHUNK_HEIGHT - 1, top); y >= h - 5; --y)
    {
      if (densityAt(x, y, z, i) < 0.f) continue;
      const float cave = gen.m_caveNoise->GenSingle3D(wx, static_cast<float>(y), wz, gen.m_seed + 4000);
      const float ravine = gen.m_ravineNoise->GenSingle3D(wx, static_cast<float>(y), wz, gen.m_seed + 5000);
      if (shouldCarveCave(y, h, cave, ravine, 0.f, 0.f, 0.f, false) && !bedSeal(i).contains(y))
        continue;
      return supports[i] = static_cast<int16_t>(y);
    }
    return supports[i] = -1;
  }

  TextureType lookupBackgroundAt(int px, int py, int pz) const
  {
    if (px < -EXT_CORE_OFFSET || px >= EXT_SIZE - EXT_CORE_OFFSET ||
        pz < -EXT_CORE_OFFSET || pz >= EXT_SIZE - EXT_CORE_OFFSET ||
        py < 0 || py >= CHUNK_HEIGHT)
      return BEDROCK;
    const int idx = (pz + EXT_CORE_OFFSET) * EXT_SIZE + (px + EXT_CORE_OFFSET);
    const int wl = surfaceWaterLevel(idx);
    const BiomeType biome = buf.extBiomes[idx];
    const int sy = support(px, pz);
    // No structural entry below the exposed surface or into unresolved voids.
    if (sy < 0 || py < sy) return BEDROCK;
    if (py == sy)
    {
      const int wx = chunkX + px, wz = chunkZ + pz;
      return gen.getVoxelTypeAt(wx, py, wz, buf.extHeights[idx], biome,
          buf.temperature[idx], std::clamp(buf.humidity[idx], -1.f, 1.f),
          columnSlopeAt(buf.extHeights.data(), EXT_SIZE, idx), densityAt(px, py, pz, idx),
          TerrainGenerator::surfaceMaterial(idx, wx, wz, gen.m_seed), wl, gen.sampleGeology(wx, wz));
    }
    if (py > wl) return AIR;
    // A positive-density cell skipped above support was carved. Surface
    // cavities can be dry even below the water line (unsealed banks).
    if (densityAt(px, py, pz, idx) >= 0.f) return AIR;
    if (py == wl && (biome == BIOME_FROZEN_OCEAN || biome == BIOME_FROZEN_RIVER))
      return ICE;
    return WATER;
  }

  bool canOccupyAt(int px, int py, int pz, worldgen::VoxelReplacePolicy policy) const
  {
    return !worldgen::reservedByTree(pool, count, self, chunkX + px, chunkZ + pz) &&
           worldgen::canReplaceVoxel(lookupBackgroundAt(px, py, pz), policy);
  }
};

namespace
{
using Formation = TerrainGenerator::Landmark;

// Reject by hash and distance before entering the canonical terrain sampler.
std::optional<Formation> proposal(int cx, int cz, int seed)
{
  const auto key = worldgen::featureHash(cx, cz, seed ^ 0x461ab93);
  if ((key >> 30) == 0) return {};
  constexpr int span = Formation::cell - 2 * Formation::inset;
  const auto coordinate = [](int cell, uint32_t bits) {
    return int64_t(cell) * Formation::cell + Formation::inset + int(bits % span);
  };
  const auto x = coordinate(cx, (key >> 2) & 4095u);
  const auto z = coordinate(cz, (key >> 14) & 4095u);
  constexpr int limit = TerrainGenerator::kReliefColumnLimit - Formation::radius;
  if (std::abs(x) > limit || std::abs(z) > limit) return {};
  return Formation{Formation::Family::Arch, int(x), 0, int(z), key};
}
struct ArchColumn
{
  int bottom, top;
  bool overlaps(ArchColumn other) const
  {
    return std::max(bottom, other.bottom) <= std::min(top, other.top);
  }
};

constexpr int pier = 16;
static_assert(2 * pier + 1 == TerrainGenerator::kArchScreenWidth,
              "arch screen width must match the pier span");
static_assert(TerrainGenerator::kArchScreenDepth == 21,
              "arch screen depth must match the +-10 column window");
// The arch screen always takes the dense path: no tiling, no point fallback.
static_assert(TerrainGenerator::kArchScreenDensePoints <=
                  TerrainGenerator::kMaxDenseDomainPoints,
              "arch screen dense domain must stay inside the single-pass bound");
// 1,053 points x 10 float fields: the retained growth one arch screen asks
// the thread-local region scratch for (quoted in docs/worldgen-v4-landmarks.md).
static_assert(TerrainGenerator::landmarkRegionDenseBytes() == 42120,
              "arch screen retained growth must stay pinned");

// Only the span between the piers may overhang. Outlying talus and the
// two end sections always grow directly from a dry, solid base.
ArchColumn archColumn(const Formation &p, int u, int v, int floor, int chip)
{
  const int lift = int((p.key >> 26) & 7u);
  const int depth = std::abs(v - (u * u / 96 - 2));
  const int edge = std::max(0, std::abs(u - 1) - 13);
  const int crown = p.y + 23 + lift - edge * edge / 3 - depth * depth / 2;
  const int shoulder = std::max(0, std::abs(u) - 7);
  const int top = crown + chip + u / 6 + shoulder / 3 - std::abs(u + 6) / 8;
  const int window = p.y + 16 + lift - (u + 1) * (u + 1) / 7 + depth;
  return {std::abs(u) >= pier ? floor + 1 : std::max(floor + 1, window), top};
}
}

bool TerrainGenerator::validateArch(const Landmark &p) const
{
  // Resolve the structural rectangle once in world space. Odd grid sizes
  // need a half-block offset. The query owns scratch separate from the
  // in-flight chunk and never recurses into voxel generation.
  constexpr int width = kArchScreenWidth, depth = kArchScreenDepth;
  const int sx = p.swapped() ? depth : width, sz = p.swapped() ? width : depth;
  const BiomeRegionGrid grid{{float(p.x) + 0.5f, float(p.z) + 0.5f}, 1.f, sx, sz};
  std::vector<SurfaceContext> surface;
  if (!getSurfaceContextRegion(grid, surface)) return false;

  // A column is one contiguous interval. Face connectivity is equivalent
  // to overlap of adjacent intervals, so no 3D voxel buffer is needed.
  std::array<ArchColumn, width * depth> columns{};
  int previous = 0;
  for (int u = -pier; u <= pier; ++u)
    for (int v = -10; v <= 10; ++v)
    {
      const int along = (p.key & 2) ? -u : u;
      const int dx = p.swapped() ? v : along, dz = p.swapped() ? along : v;
      const auto &s = surface[(dz + sz / 2) * sx + dx + sx / 2];
      const int h = s.postErosionHeight;
      const int chip = int(treeHash(p.x + dx, p.z + dz, m_seed) % 3) - 1;
      const auto span = archColumn(p, u, v, h, chip);
      columns[(u + pier) * depth + v + 10] = span;

      // A one-block wide through route with jump clearance over steps.
      if (u == 0)
      {
        if (span.bottom - h < 4 || (v != -10 && std::abs(h - previous) > 1)) return false;
        previous = h;
      }
      if (v == 0 && span.top < span.bottom) return false;
      if (s.hasSurfacePerturbation) return false;
      if (span.top < span.bottom && u != 0) continue;
      if (h <= s.effectiveWaterLevel || std::abs(h - p.y) > 12)
        return false;
      if (blockIsIce(sampleSurfaceBlock(p.x + dx, p.z + dz, s))) return false;
      // With zero cover only the cheese/ravine branch can remove support.
      const float wx = float(p.x + dx) + NOISE_OFFSET, wz = float(p.z + dz) + NOISE_OFFSET;
      if (shouldCarveCave(h, h, m_caveNoise->GenSingle3D(wx, float(h), wz, m_seed + 4000),
                          m_ravineNoise->GenSingle3D(wx, float(h), wz, m_seed + 5000),
                          0.f, 0.f, 0.f, false)) return false;
    }

  std::array<bool, width * depth> seen{};
  std::array<int, width * depth> queue{};
  queue[0] = 10;
  seen[10] = true;
  int tail = 1;
  for (int head = 0; head < tail; ++head)
  {
    const int i = queue[head];
    for (int j : {i - depth, i + depth, i - 1, i + 1})
    {
      if (j < 0 || j >= width * depth || seen[j]) continue;
      if (std::abs(i - j) == 1 && i / depth != j / depth) continue;
      if (!columns[i].overlaps(columns[j])) continue;
      seen[j] = true;
      queue[tail++] = j;
    }
  }
  for (int i = 0; i < width * depth; ++i)
    if (!seen[i] && columns[i].bottom <= columns[i].top) return false;
  return true;
}

size_t TerrainGenerator::landmarkTransientBytes()
{
  // One arch screen, all released on return: the SurfaceContext vector of the
  // canonical grid, its interval array, and the flood-fill visited/queue
  // arrays. The dense float fields the query asks the region scratch for are
  // the retained side - landmarkRegionDenseBytes() and
  // threadRegionScratchBytes() report those. Vector capacity may exceed the
  // element count on a recycled vector; validateArch() builds a fresh one.
  return kArchScreenPoints *
         (sizeof(SurfaceContext) + sizeof(ArchColumn) + sizeof(bool) +
          sizeof(int));
}

bool TerrainGenerator::Landmark::reserves(int wx, int wz, int reach) const
{
  int u = std::abs(wx - x), v = std::abs(wz - z);
  if (swapped()) std::swap(u, v);
  return u <= radius + reach && v <= halfDepth() + reach;
}

std::optional<TerrainGenerator::Landmark> TerrainGenerator::landmarkAtCell(int cx, int cz) const
{
  bool rejected = false;
  return resolveLandmark(cx, cz, rejected);
}

std::optional<TerrainGenerator::Landmark> TerrainGenerator::resolveLandmark(
    int cx, int cz, bool &structuralReject, Landmark *candidate) const
{
  structuralReject = false;
  auto p = proposal(cx, cz, m_seed);
  if (!p) return {};
  const auto center = sampleSurfaceContext(p->x, p->z);
  p->y = center.postErosionHeight;
  if (p->y < center.effectiveWaterLevel + 4 || p->y + 40 >= CHUNK_HEIGHT ||
      center.sediment || center.slope > 3) return {};

  using Province = worldgen::GeologyProvince;
  switch (center.geology.dominant)
  {
    case Province::Sedimentary:
      if (center.humidity > 0.1f || center.hasSurfacePerturbation) return {};
      break;
    case Province::Volcanic: p->family = Landmark::Family::Basalt; break;
    case Province::Granitic:
      if (p->y < SEA_LEVEL + 16) return {};
      p->family = Landmark::Family::Tor;
      break;
    default: return {};
  }

  // Verify both piers and flanks. Never route a span across a wet valley.
  for (int u : {-15, 0, 15})
    for (int v : {-7, 0, 7})
    {
      if (!u && !v) continue;
      const auto s = sampleSurfaceContext(p->x + (p->swapped() ? v : u),
                                          p->z + (p->swapped() ? u : v));
      if (s.postErosionHeight <= s.effectiveWaterLevel + 1 || s.sediment ||
          std::abs(s.postErosionHeight - p->y) > 7) return {};
    }
  if (candidate) *candidate = *p;
  if (p->family == Landmark::Family::Arch && !validateArch(*p))
  {
    structuralReject = true;
    return {};
  }
  return p;
}

std::optional<TerrainGenerator::Landmark> TerrainGenerator::nearbyLandmark(int x, int z) const
{
  // Even the outermost competitor of a canopy touching the shell cannot
  // reach a plan across the inset. Only the origin cell can contribute.
  constexpr int halo = 1 + 2 * worldgen::maxFeatureRadius + worldgen::kMaxCompetitionRadius - 1;
  static_assert(Landmark::inset > Landmark::radius + halo + CHUNK_SIZE - 1);
  const int cx = Landmark::cellAt(x), cz = Landmark::cellAt(z);
  auto p = proposal(cx, cz, m_seed);
  constexpr int reach = Landmark::radius + halo;
  if (!p || p->x < x - reach || p->z < z - reach ||
      p->x >= x + CHUNK_SIZE + reach || p->z >= z + CHUNK_SIZE + reach) return {};
  return landmarkAtCell(cx, cz);
}

void TerrainGenerator::generateLandmark(const ChunkGenerationTarget &data, int chunkX, int chunkZ,
                                         const Landmark &p, const VegHaloCtx &background)
{
  using Family = Landmark::Family;
  const int lift = int((p.key >> 26) & 7u);
  for (int z = -1; z <= CHUNK_SIZE; ++z)
    for (int x = -1; x <= CHUNK_SIZE; ++x)
    {
      const int wx = chunkX + x, wz = chunkZ + z;
      if (!p.reserves(wx, wz, 0)) continue;
      int u = wx - p.x, v = wz - p.z;
      if (p.swapped()) std::swap(u, v);
      if (p.key & 2) u = -u;
      const int i = (z + EXT_CORE_OFFSET) * EXT_SIZE + x + EXT_CORE_OFFSET;
      const int ground = s_genBuffers.extHeights[i];
      if (ground <= surfaceWaterLevel(i) || std::abs(ground - p.y) > 12) continue;

      // Start above the highest existing solid. Never tunnel, drain water
      // or backfill cave air, including on the one-column shell.
      int floor = ground + 12;
      while (floor >= ground - 8 && featureVoxel(data, x, floor, z) == AIR) --floor;
      if (floor < ground - 8 || floor <= surfaceWaterLevel(i)) continue;
      const auto base = featureVoxel(data, x, floor, z);
      if (base == WATER || base == LAVA || blockIsIce(base)) continue;
      // Density before carving distinguishes an eroded surface from a
      // cave mouth even in a perturbed column. Don't cap the latter.
      bool carved = false;
      for (int y = floor + 1; y <= ground + 7 && (y <= ground || perturbation(i) > 0.f); ++y)
        if (background.densityAt(x, y, z, i) >= 0.f)
        {
          carved = true;
          break;
        }
      if (carved) continue;
      int bottom = floor + 1, top = floor;
      const bool snowy = base == SNOW;
      const int chip = int(treeHash(wx, wz, m_seed) % 3) - 1;
      if (p.family == Family::Arch)
      {
        const auto span = archColumn(p, u, v, floor, chip);
        bottom = span.bottom;
        top = span.top;
      }
      else if (p.family == Family::Basalt)
      {
        // Stagger joint rows and fracture the crest into organ pipes.
        const int row = (v + 18) / 3;
        const int col = (u + 26 + row % 2) / 3;
        const int du = col * 3 - 25 - row % 2, dv = row * 3 - 17;
        const int joint = int(treeHash(col, row, int(p.key & 0x7fffffffu)) % 10);
        const int crest = p.y + 23 + lift - du * du / 18 - std::abs(dv - du / 4) * 2;
        const int margin = std::min(24 - std::abs(u), 16 - std::abs(v));
        top = std::min(crest + joint - 6, floor + margin * 2 + chip);
      }
      else
      {
        // Differential weathering leaves three interlocking granite domes.
        for (int n : {-1, 0, 1})
        {
          const int a = u - n * 12, b = v - n * n * 5 + 2;
          const int r2 = 105 - a * a - b * b;
          if (r2 > 0)
          {
            const float scale = 2.5f - n * n + n * 0.4f;
            const int dome = int(std::sqrt(float(r2)) * scale) + lift * r2 / 105;
            top = std::max(top, p.y + dome + chip);
          }
        }
      }
      for (int y = bottom; y <= top && y < CHUNK_HEIGHT; ++y)
      {
        TextureType rock = GRANITE;
        if (p.family == Family::Arch)
          rock = ((y + u / 9) % 11 < 3) ? RED_SANDSTONE : SANDSTONE;
        if (p.family == Family::Basalt) rock = BASALT;
        if (snowy && y == top) rock = SNOW;
        if (featureVoxel(data, x, y, z) != AIR || !setVoxelSafe(data, x, y, z, rock)) break;
        if (x >= 0 && x < CHUNK_SIZE && z >= 0 && z < CHUNK_SIZE)
          data.heightMap[getColumnIndex(x, z)] = y;
      }
    }
}

void TerrainGenerator::generateVegetation(const ChunkGenerationTarget &data, int chunkX, int chunkZ,
                                           const Landmark *plan)
{
  const auto extIndex = [](int x, int z) { return (z + EXT_CORE_OFFSET) * EXT_SIZE + x + EXT_CORE_OFFSET; };
  auto &b = s_genBuffers;
  const float startX = static_cast<float>(chunkX - EXT_CORE_OFFSET) + NOISE_OFFSET;
  const float startZ = static_cast<float>(chunkZ - EXT_CORE_OFFSET) + NOISE_OFFSET;
  m_treeNoise->GenUniformGrid2D(b.treeNoiseResults.data(), static_cast<int>(startX), static_cast<int>(startZ), EXT_SIZE, EXT_SIZE, 1.f, m_seed + 10000);
  m_forestDensityNoise->GenUniformGrid2D(b.forestDensityResults.data(), static_cast<int>(startX), static_cast<int>(startZ), EXT_SIZE, EXT_SIZE, 1.f, m_seed + 11000);

  // Pure, cached support query. Never consult partially decorated neighbor
  // voxels to decide whether a candidate exists. Surface cave cover is <7,
  // so the deep, half-resolution cave fields do not participate here.
  std::array<int16_t, EXT_SIZE * EXT_SIZE> supports;
  supports.fill(-2);
  VegHaloCtx haloCtx{*this, b, supports, chunkX, chunkZ};
  const auto support = [&](int x, int z) { return haloCtx.support(x, z); };
  const auto unit = [](uint32_t h) { return static_cast<float>(h & 65535u) / 65536.f; };

  // Helper to evaluate a single column's true physical SupportCell relative to anchorY.
  auto evalSupportCell = [&](int px, int pz, int anchorY) -> worldgen::SupportCell {
    worldgen::SupportCell cell{};
    const int j = extIndex(px, pz);
    if (b.river[j] > 0.f)
      cell.flags |= worldgen::SupportCell::kTouchesRiver;
    const int sy = support(px, pz);
    if (sy < 0)
      return cell; // explicit missing support (cavity / void)
    const int wl = surfaceWaterLevel(j);
    const int wx = chunkX + px;
    const int wz = chunkZ + pz;
    const float sl = columnSlopeAt(b.extHeights.data(), EXT_SIZE, j);
    const auto mat = getVoxelTypeAt(wx, sy, wz, sy, b.extBiomes[j],
                                    b.temperature[j], std::clamp(b.humidity[j], -1.0f, 1.0f),
                                    sl, 0.f, surfaceMaterial(j, wx, wz, m_seed),
                                    wl, sampleGeology(wx, wz));
    cell.deltaY = static_cast<int16_t>(sy - anchorY);
    cell.flags |= worldgen::SupportCell::kValid;
    if (sy < wl)
    {
      cell.flags |= worldgen::SupportCell::kSubmerged;
      if (worldgen::isShallowWaterBedCompatible(mat))
        cell.flags |= worldgen::SupportCell::kShallowBed;
    }
    else
    {
      if (worldgen::isMaterialCompatibleWithPolicy(mat, worldgen::SupportPolicy::DrySoil))
        cell.flags |= worldgen::SupportCell::kDrySoil;
      if (worldgen::isMaterialCompatibleWithPolicy(mat, worldgen::SupportPolicy::OasisSand))
        cell.flags |= worldgen::SupportCell::kOasisSand;
      if (worldgen::isMaterialCompatibleWithPolicy(mat, worldgen::SupportPolicy::ShallowWater))
        cell.flags |= worldgen::SupportCell::kShallowBed;
      if (worldgen::isMaterialCompatibleWithPolicy(mat, worldgen::SupportPolicy::GlacialIce))
        cell.flags |= worldgen::SupportCell::kGlacialIce;
      if (worldgen::isMaterialCompatibleWithPolicy(mat, worldgen::SupportPolicy::RockyGround))
        cell.flags |= worldgen::SupportCell::kRockyGround;
    }
    return cell;
  };

  const worldgen::HaloQueryFn haloQuery{
      &haloCtx,
      [](const void *c, int px, int py, int pz, worldgen::VoxelReplacePolicy pol) -> bool {
        return static_cast<const VegHaloCtx *>(c)->canOccupyAt(px, py, pz, pol);
      },
      nullptr,
  };

  // Test-only differential check before the first vegetation write.
  if (auto *stats = m_activeOccupancyStats)
    for (int z = -1; z <= CHUNK_SIZE; ++z)
      for (int x = -1; x <= CHUNK_SIZE; ++x)
      {
        const int i = extIndex(x, z);
        const int sy = support(x, z);
        if (sy < 0) continue;
        ++stats->surfaces;
        const auto ground = featureVoxel(data, x, sy, z);
        const auto predicted = haloCtx.lookupBackgroundAt(x, sy, z);
        const bool ore = (ground >= COAL_ORE && ground <= REDSTONE_ORE) ||
                         (ground >= DEEPSLATE_COAL_ORE && ground <= DEEPSLATE_REDSTONE_ORE);
        if (ground != predicted && !(ore && blockIsOreHost(predicted))) ++stats->mismatches;
        const int end = std::min(CHUNK_HEIGHT - 1, std::max(sy + 38, surfaceWaterLevel(i)));
        for (int y = sy + 1; y <= end; ++y)
        {
          const auto actual = featureVoxel(data, x, y, z);
          if (actual == WATER) ++stats->water;
          if (actual == ICE) ++stats->ice;
          if (actual == AIR && y <= b.extHeights[i] && perturbation(i) == 0.f) ++stats->cavityAir;
          if (actual != haloCtx.lookupBackgroundAt(x, y, z)) ++stats->mismatches;
        }
      }

  // Halo parity is a substrate diagnostic. Composition starts only after
  // every checked column, including reserved ones, has been compared.
  if (plan)
    generateLandmark(data, chunkX, chunkZ, *plan, haloCtx);
  if (data.afterLandmark)
    std::copy(data.voxels.begin(), data.voxels.end(), data.afterLandmark->begin());

  struct Candidate
  {
    int x, z, y;
    int worldX, worldZ;
    worldgen::FeatureFamily family;
    worldgen::TreeAgeClass age;
    BiomeType biome;
    uint32_t hash;
    bool submerged;
  };
  // Strict spacing < 7 needs at most 6 integer steps per axis. The
  // outermost anchor then has two support steps and one slope/seal step
  // inside the erosion-safe [-18,33]. See the branch proof in the spec.
  std::array<Candidate, 144> rawCandidates;
  std::array<worldgen::MaternCandidate, 144> rawMatern{};
  size_t rawCount = 0;
  constexpr int reachRadius = worldgen::maxFeatureRadius;
  constexpr int evalRadius = reachRadius + worldgen::kMaxCompetitionRadius - 1;
  constexpr int cell = worldgen::candidateCellSize;

  for (int cz = worldgen::cellAt(chunkZ - 1 - evalRadius); cz <= worldgen::cellAt(chunkZ + CHUNK_SIZE + evalRadius); ++cz)
    for (int cx = worldgen::cellAt(chunkX - 1 - evalRadius); cx <= worldgen::cellAt(chunkX + CHUNK_SIZE + evalRadius); ++cx)
    {
      const uint32_t hash = treeHash(cx, cz, m_seed + 31000);
      const int worldX = cx * cell + static_cast<int>((hash >> 16) % cell);
      const int worldZ = cz * cell + static_cast<int>((hash >> 20) % cell);
      if (plan && plan->reserves(worldX, worldZ, worldgen::maxFeatureRadius)) continue;
      const int x = worldX - chunkX;
      const int z = worldZ - chunkZ;
      if (x < -1 - evalRadius || x > CHUNK_SIZE + evalRadius ||
          z < -1 - evalRadius || z > CHUNK_SIZE + evalRadius)
        continue;
      const int i = extIndex(x, z);

      const auto owner = b.extBiomes[i];
      const auto surface = b.extSurfaceBiomes[i];
      const auto &config = getBiomeConfig(surface);
      const auto stand = sampleForestStand(worldX, worldZ);

      const auto eco = worldgen::ecotone(owner, b.humidity[i], b.erosion[i], b.ridge[i]);
      const auto &neighborConfig = getBiomeConfig(eco.neighbor);
      BiomeType effectiveBiome = surface;
      float baseDensity = config.treeDensity;
      float edgeTaper = 0.f;
      if (eco.weight > 0.01f && eco.neighbor != owner)
      {
        const float nDensity = neighborConfig.treeDensity;
        baseDensity = baseDensity * (1.f - 0.55f * eco.weight) + nDensity * (0.55f * eco.weight);
        if (nDensity > config.treeDensity && unit(hash ^ 0x4f1bu) < eco.weight * 0.70f)
          effectiveBiome = eco.neighbor;
        else if (nDensity < config.treeDensity)
          edgeTaper = eco.weight;
      }

      const float bank = std::max(0.f, -b.river[i]);
      if (baseDensity < 0.04f && bank > 0.45f &&
          (surface == BIOME_PLAINS || surface == BIOME_FLOWER_MEADOW || surface == BIOME_SAVANNA))
      {
        baseDensity += 0.03f * bank;
      }
      if (baseDensity <= 0.0001f && b.river[i] <= 0.f &&
          (owner == BIOME_BEACH || owner == BIOME_OCEAN) &&
          worldgen::lowland(b.temperature[i], b.humidity[i], b.erosion[i], b.ridge[i],
                            b.weirdness[i], static_cast<float>(b.extHeights[i]),
                            static_cast<float>(SEA_LEVEL)) == BIOME_MANGROVE_SWAMP)
      {
        effectiveBiome = BIOME_MANGROVE_SWAMP;
        baseDensity = getBiomeConfig(BIOME_MANGROVE_SWAMP).treeDensity * 0.75f;
      }
      if (baseDensity <= 0.0001f)
        continue;

      const float grove = worldgen::blend(-0.5f, 0.5f, b.forestDensityResults[i]);
      const float humidity = std::clamp((b.humidity[i] + 1.f) * 0.5f, 0.f, 1.f);

      const bool keepDenseSpecialty = (effectiveBiome == BIOME_OASIS ||
                                       effectiveBiome == BIOME_MUSHROOM_FIELDS ||
                                       effectiveBiome == BIOME_BAMBOO_JUNGLE);
      float standFactor = 0.22f + 0.92f * (0.68f * stand.standDensity + 0.32f * grove);
      if (!keepDenseSpecialty)
        standFactor *= (1.f - 0.85f * stand.clearingFactor);

      const float probability = std::min(0.95f, baseDensity * 3.6f * standFactor * (0.72f + humidity * 0.56f));
      if (unit(hash) >= probability)
        continue;

      const uint32_t traitHash = treeHash(worldX, worldZ, m_seed + 35000);
      const float matureBaseProb = 0.025f + 0.14f * stand.oldGrowthFactor;
      const float matureProb = matureBaseProb * (1.f - 0.78f * stand.clearingFactor) * (1.f - 0.60f * edgeTaper);
      const bool matureEligible = effectiveBiome != BIOME_BAMBOO_JUNGLE &&
                                  effectiveBiome != BIOME_OASIS &&
                                  effectiveBiome != BIOME_MUSHROOM_FIELDS &&
                                  effectiveBiome != BIOME_MOOR;
      const bool mature = matureEligible && (unit(traitHash) < matureProb);

      const auto &effConfig = getBiomeConfig(effectiveBiome);
      const float spruceBias = (effConfig.decoration == worldgen::Decoration::Woodland)
                                   ? worldgen::spruceAffinity(b.temperature[i])
                                   : 0.f;
      const auto family = worldgen::selectTreeSpecies(effectiveBiome, stand, spruceBias, traitHash >> 8, mature);
      const auto age = worldgen::selectTreeAgeClass(stand, mature, traitHash ^ 0x9e3779b9u, edgeTaper);
      const auto &spec = worldgen::featureSpec(family);

      const int y = support(x, z);
      if (y < 0 || y > 195)
        continue;
      const float slope = columnSlopeAt(b.extHeights.data(), EXT_SIZE, i);
      if (slope > spec.maxSlope)
        continue;

      const int waterLevel = surfaceWaterLevel(i);
      int anchorY = y + 1;
      bool submerged = false;

      if (spec.support == worldgen::SupportPolicy::ShallowWater)
      {
        bool touchesRiver = false;
        for (int dz = -2; dz <= 2 && !touchesRiver; ++dz)
          for (int dx = -2; dx <= 2; ++dx)
            if (b.river[extIndex(x + dx, z + dz)] > 0.f) { touchesRiver = true; break; }
        if (touchesRiver)
          continue;

        if (y > waterLevel)
        {
          anchorY = y + 1;
        }
        else if (waterLevel > 0 && waterLevel - y >= 1 && waterLevel - y <= 3 && y >= BEDROCK_LEVEL + 4)
        {
          anchorY = waterLevel + 1;
          submerged = true;
        }
        else
        {
          continue;
        }

        // Synchronize pre-competition validation with exact MangroveRootPlan geometry (P2-01).
        worldgen::SupportGrid5x5 sg{};
        for (int dz = -2; dz <= 2; ++dz)
          for (int dx = -2; dx <= 2; ++dx)
            sg.at(dx, dz) = evalSupportCell(x + dx, z + dz, anchorY);

        const auto &centerCell = sg.at(0, 0);
        if (!centerCell.compatibleWith(worldgen::SupportPolicy::ShallowWater) ||
            !centerCell.canSeatWithin(spec.minY, 0))
          continue;
        const auto rootPlan = worldgen::planMangroveRoots(
            worldgen::isMatureFamily(family), worldX, worldZ, m_seed, hash, sg, x, z, anchorY, &haloQuery);
        if (rootPlan.validCardinalCount < 2)
          continue;
      }
      else
      {
        if (y <= waterLevel)
          continue;
        anchorY = y + 1;
        const auto centerCell = evalSupportCell(x, z, anchorY);
        if (!centerCell.compatibleWith(spec.support) || !centerCell.canSeatWithin(spec.minY, 0))
          continue;

        // Validate exact trunk footprint (P3-02: 1x1 vs 2x2 DarkOak matches placer).
        bool footprintOk = true;
        if (worldgen::treeUsesTwoByTwoTrunk(family, age, worldX, worldZ, m_seed))
        {
          for (int dz = 0; dz <= 1 && footprintOk; ++dz)
            for (int dx = 0; dx <= 1; ++dx)
            {
              if (dx == 0 && dz == 0) continue;
              const auto c = evalSupportCell(x + dx, z + dz, anchorY);
              if (!c.compatibleWith(spec.support) || !c.canSeatWithin(spec.minY, 1))
              {
                footprintOk = false;
                break;
              }
            }
        }
        if (!footprintOk)
          continue;

        bool seated = true;
        for (int dz = -1; dz <= 1 && seated; ++dz)
          for (int dx = -1; dx <= 1; ++dx)
          {
            const int nb = support(x + dx, z + dz);
            if (nb < 0 || std::abs(nb - y) > 1) { seated = false; break; }
          }
        if (!seated)
          continue;
      }

      if (anchorY + spec.maxY >= CHUNK_HEIGHT || anchorY + spec.minY < BEDROCK_LEVEL)
        continue;

      assert(rawCount < rawCandidates.size());
      rawCandidates[rawCount] = {x, z, anchorY, worldX, worldZ, family, age, effectiveBiome, hash, submerged};
      rawMatern[rawCount] = {worldX, worldZ, family, hash};
      ++rawCount;
    }

  // One reservation per raw cell, no per-voxel insertion or fallback.
  static_assert(EXT_SIZE == 56 && reachRadius == 8 && cell == 4 && CHUNK_SIZE == 16);
  static_assert(1 + evalRadius + 2 + 1 <= EXT_CORE_OFFSET - 2);
  constexpr int cellsAcross = CHUNK_SIZE / cell + 2 * ((1 + evalRadius + cell - 1) / cell);
  static_assert(cellsAcross * cellsAcross == 144);

  haloCtx.pool = rawMatern.data();
  haloCtx.count = rawCount;
  if (m_activeOccupancyStats)
  {
    const auto used = static_cast<uint32_t>(rawCount);
    m_activeOccupancyStats->entries = std::max(m_activeOccupancyStats->entries, used);
    m_activeOccupancyStats->maxFill = std::max(m_activeOccupancyStats->maxFill, used);
  }

  std::array<uint8_t, 144> order;
  size_t count = 0;
  for (size_t n = 0; n < rawCount; ++n)
  {
    const auto &c = rawCandidates[n];
    const int reach = worldgen::horizontalReach(worldgen::featureSpec(c.family));
    if (c.x < -1 - reach || c.x > CHUNK_SIZE + reach ||
        c.z < -1 - reach || c.z > CHUNK_SIZE + reach)
      continue;
    if (worldgen::survivesMaternThinning(rawMatern[n], rawMatern.data(), rawCount))
      order[count++] = static_cast<uint8_t>(n);
  }
  std::sort(order.begin(), order.begin() + count, [&](uint8_t lhs, uint8_t rhs) {
    return worldgen::higherMaternPriority(rawMatern[rhs], rawMatern[lhs]);
  });

  for (size_t n = 0; n < count; ++n)
  {
    const auto &c = rawCandidates[order[n]];
    haloCtx.self = &rawMatern[order[n]];
    worldgen::SupportGrid5x5 sg{};
    const int radius = std::min(2, worldgen::structuralRadius(c.family));
    for (int dz = -radius; dz <= radius; ++dz)
      for (int dx = -radius; dx <= radius; ++dx)
        sg.at(dx, dz) = evalSupportCell(c.x + dx, c.z + dz, c.y);
    const int nominalHeight = placeFeatureFamily(
        data, c.x, c.z, c.y, c.family, c.age, c.worldX, c.worldZ, c.hash, &sg, &haloQuery);

    if (m_activeAnchorSink != nullptr && nominalHeight > 0 &&
        c.x >= 0 && c.x < CHUNK_SIZE && c.z >= 0 && c.z < CHUNK_SIZE)
    {
      m_activeAnchorSink->push_back(
          {c.worldX, c.worldZ, c.y, nominalHeight, c.family, c.age, c.biome, c.submerged});
    }
  }

  haloCtx.self = nullptr;
  // Logs preflight the complete segment before any rocks or spikes.
  for (int z = -4; z <= CHUNK_SIZE + 3; ++z)
    for (int x = -4; x <= CHUNK_SIZE + 3; ++x)
    {
      const int i = extIndex(x, z);
      if (plan && plan->reserves(chunkX + x, chunkZ + z, 3)) continue;
      const int worldX = chunkX + x;
      const int worldZ = chunkZ + z;
      const uint32_t hash = treeHash(worldX, worldZ, m_seed + 32000);
      const int y = support(x, z);
      if (y < 0 || y <= surfaceWaterLevel(i) || y > 210) continue;
      const float slope = columnSlopeAt(b.extHeights.data(), EXT_SIZE, i);
      if (slope > worldgen::groundProp.maxSlope) continue;
      const auto community = b.extSurfaceBiomes[i];
      const auto &plants = getBiomeConfig(community);
      if (unit(hash ^ 0x343fu) >= plants.fallenLogDensity * 1.8f &&
          unit(hash ^ 0xaba5u) >= plants.bushDensity * 0.48f * 1.75f) continue;
      const auto stand = sampleForestStand(worldX, worldZ);
      const auto &logSpec = worldgen::featureSpec(worldgen::FeatureFamily::FallenLog);
      const auto &bushSpec = worldgen::featureSpec(worldgen::FeatureFamily::Bush);
      const auto rooted = [&](int px, int pz, worldgen::SupportPolicy pol) {
        const int j = extIndex(px, pz);
        if (support(px, pz) != y || y <= surfaceWaterLevel(j) || y + 1 >= CHUNK_HEIGHT) return false;
        const auto soil = getVoxelTypeAt(chunkX + px, y, chunkZ + pz, y, b.extBiomes[j], b.temperature[j],
            std::clamp(b.humidity[j], -1.0f, 1.0f),
            columnSlopeAt(b.extHeights.data(), EXT_SIZE, j), 0.f,
            surfaceMaterial(j, chunkX + px, chunkZ + pz, m_seed), surfaceWaterLevel(j),
            sampleGeology(chunkX + px, chunkZ + pz));
        return worldgen::isMaterialCompatibleWithPolicy(soil, pol);
      };
      const float logMult = 0.65f + 1.15f * stand.oldGrowthFactor * (1.f - 0.6f * stand.clearingFactor);
      if (slope <= logSpec.maxSlope && unit(hash ^ 0x343fu) < plants.fallenLogDensity * logMult)
      {
        const int dx = (hash & 0x10000u) ? 1 : 0;
        const int dz = 1 - dx;
        const int length = 2 + static_cast<int>((hash >> 18) % 3u);
        // Earlier possible logs reserve their segment even if they fail.
        // Look back at most three cells along each positive axis.
        bool flat = true;
        for (int k = 0; k < length; ++k)
        {
          const int px = x + dx * k, pz = z + dz * k;
          for (int axis = 0; axis < 2 && flat; ++axis)
            for (int back = 1; back <= 3; ++back)
            {
              const int ax = px - axis * back, az = pz - (1 - axis) * back;
              if (az > z || (az == z && ax >= x)) continue;
              const auto other = treeHash(chunkX + ax, chunkZ + az, m_seed + 32000);
              if (int((other >> 16) & 1u) != axis || back >= 2 + int((other >> 18) % 3u)) continue;
              const auto &cfg = getBiomeConfig(b.extSurfaceBiomes[extIndex(ax, az)]);
              if (unit(other ^ 0x343fu) < cfg.fallenLogDensity * 1.8f) flat = false;
            }
          if (!flat || !rooted(px, pz, logSpec.support) ||
              !haloQuery.available(px, y + 1, pz, worldgen::VoxelReplacePolicy::DryWood))
          {
            flat = false;
            break;
          }
        }
        if (flat && data.attemptRecorder) data.attemptRecorder->begin(worldgen::FeatureFamily::FallenLog, x, y + 1, z);
        if (flat)
          for (int k = 0; k < length; ++k)
            setVoxelWithPolicy(data, x + dx * k, y + 1, z + dz * k,
                               logTypeForBiome(community, hash), worldgen::VoxelReplacePolicy::DryWood);
      }
      const float clearingEdge = 4.f * stand.clearingFactor * (1.f - stand.clearingFactor);
      const float bushMult = 0.35f + 0.85f * stand.understoryPatch + 0.55f * clearingEdge;
      if (slope <= bushSpec.maxSlope && unit(hash ^ 0xaba5u) < plants.bushDensity * 0.48f * bushMult &&
          rooted(x, z, bushSpec.support))
      {
        if (data.attemptRecorder) data.attemptRecorder->begin(worldgen::FeatureFamily::Bush, x, y + 1, z);
        const auto leaf = leafTypeForBiome(community, hash);
        for (int dz = -1; dz <= 1; ++dz)
          for (int dx = -1; dx <= 1; ++dx)
            if (std::abs(dx) + std::abs(dz) <= 1 && rooted(x + dx, z + dz, bushSpec.support))
              setVoxelWithPolicy(data, x + dx, y + 1, z + dz, leaf, worldgen::VoxelReplacePolicy::AirOnly);
      }
    }

  // Each column resolves conflicts in world (z,x) order. No outcome
  // from one column changes any other column's geometry.
  for (int z = -3; z <= CHUNK_SIZE + 2; ++z)
    for (int x = -3; x <= CHUNK_SIZE + 2; ++x)
    {
      const int i = extIndex(x, z);
      const auto biome = b.extBiomes[i];
      const auto &config = getBiomeConfig(biome);
      if (plan && plan->reserves(chunkX + x, chunkZ + z, 3)) continue;
      const int worldX = chunkX + x;
      const int worldZ = chunkZ + z;
      const uint32_t hash = treeHash(worldX, worldZ, m_seed + 32000);
      const int y = support(x, z);
      if (y < 0) continue;
      const float slope = columnSlopeAt(b.extHeights.data(), EXT_SIZE, i);

      // CoralCluster (SupportPolicy::SubmergedBed, VoxelReplacePolicy::Coral)
      {
        const auto &coralSpec = worldgen::featureSpec(worldgen::FeatureFamily::CoralCluster);
        if (biome == BIOME_CORAL_REEF && y < SEA_LEVEL - 2 && slope <= coralSpec.maxSlope && unit(hash) < 0.035f)
        {
          if (data.attemptRecorder) data.attemptRecorder->begin(worldgen::FeatureFamily::CoralCluster, x, y, z);
          const auto coral = static_cast<TextureType>(TUBE_CORAL_BLOCK + (hash >> 16) % 5u);
          for (int dz = -1; dz <= 1; ++dz)
            for (int dx = -1; dx <= 1; ++dx)
            {
              if (std::abs(dx) + std::abs(dz) > 1) continue;
              const int j = extIndex(x + dx, z + dz);
              const int base = support(x + dx, z + dz);
              const int colWl = surfaceWaterLevel(j);
              const float colSlope = columnSlopeAt(b.extHeights.data(), EXT_SIZE, j);
              if (base < BEDROCK_LEVEL + 1 || std::abs(base - y) > 1 ||
                  b.extBiomes[j] != BIOME_CORAL_REEF || colSlope > coralSpec.maxSlope ||
                  colWl <= base + 2)
                continue;
              const auto bedMat = getVoxelTypeAt(chunkX + x + dx, base, chunkZ + z + dz, base, b.extBiomes[j],
                                                 b.temperature[j], std::clamp(b.humidity[j], -1.0f, 1.0f),
                                                 colSlope, 0.f, surfaceMaterial(j, chunkX + x + dx, chunkZ + z + dz, m_seed),
                                                 colWl, sampleGeology(chunkX + x + dx, chunkZ + z + dz));
              if (!worldgen::isMaterialCompatibleWithPolicy(bedMat, coralSpec.support))
                continue;
              const int maxK = std::min({coralSpec.maxY, colWl - base - 1, 1 + static_cast<int>((hash >> 20) % 3u)});
              for (int k = 1; k <= maxK; ++k)
              {
                if (!haloQuery.available(x + dx, base + k, z + dz, worldgen::VoxelReplacePolicy::Coral))
                  break;
                if (!setVoxelWithPolicy(data, x + dx, base + k, z + dz, coral, worldgen::VoxelReplacePolicy::Coral)) break;
              }
            }
        }
      }

      if (y <= surfaceWaterLevel(i) || y > 210) continue;

      // IceSpike (SupportPolicy::GlacialIce, VoxelReplacePolicy::IceSpike)
      const auto &iceSpec = worldgen::featureSpec(worldgen::FeatureFamily::IceSpike);
      if (biome == BIOME_ICE_SPIKES && slope <= iceSpec.maxSlope &&
          y + 1 + iceSpec.maxY < CHUNK_HEIGHT && y + 1 + iceSpec.minY >= BEDROCK_LEVEL &&
          unit(hash) < 0.035f)
      {
        worldgen::SupportGrid5x5 iceSg{};
        for (int dz = -1; dz <= 1; ++dz)
          for (int dx = -1; dx <= 1; ++dx)
            iceSg.at(dx, dz) = evalSupportCell(x + dx, z + dz, y + 1);
        if (iceSg.at(0, 0).compatibleWith(iceSpec.support))
        {
          if (data.attemptRecorder) data.attemptRecorder->begin(worldgen::FeatureFamily::IceSpike, x, y + 1, z);
          placeIceSpike(data, x, z, y + 1, worldX, worldZ, &iceSg, &haloQuery);
        }
      }

      // Boulder (SupportPolicy::RockyGround, VoxelReplacePolicy::BoulderBase / BoulderTop)
      const auto &boulderSpec = worldgen::featureSpec(worldgen::FeatureFamily::Boulder);
      if (unit(hash ^ 0x8793u) < config.rockDensity &&
          slope <= boulderSpec.maxSlope &&
          y + boulderSpec.maxY < CHUNK_HEIGHT && y + boulderSpec.minY >= BEDROCK_LEVEL)
      {
        const int radius = 1 + static_cast<int>((hash >> 16) & 1u);
        worldgen::SupportGrid5x5 grid{};
        for (int dz = -radius; dz <= radius; ++dz)
          for (int dx = -radius; dx <= radius; ++dx)
          {
            if (dx * dx + dz * dz > radius * radius + 1) continue;
            const int j = extIndex(x + dx, z + dz);
            const int base = support(x + dx, z + dz);
            if (base > surfaceWaterLevel(j) && std::abs(base - y) <= 1)
              grid.at(dx, dz) = evalSupportCell(x + dx, z + dz, y);
          }
        placeBoulder(data, x, y, z, worldgen::boulderRockForGeology(
                         sampleGeology(worldX, worldZ), config.palette), radius, grid);
      }
    }

  for (int z = -1; z <= CHUNK_SIZE; ++z)
    for (int x = -1; x <= CHUNK_SIZE; ++x)
    {
      if (data.attemptRecorder) data.attemptRecorder->begin(worldgen::FeatureFamily::Count, 0, 0, 0);
      const int i = extIndex(x, z);
      const auto owner = b.extBiomes[i];
      const auto &aquatic = getBiomeConfig(owner);
      const int y = support(x, z);
      if (y < 0) continue;
      if (plan && plan->reserves(chunkX + x, chunkZ + z, 0)) continue;
      const int worldX = chunkX + x;
      const int worldZ = chunkZ + z;
      const uint32_t hash = treeHash(worldX, worldZ, m_seed + 33000);
      const float roll = unit(hash);
      const int waterLevel = surfaceWaterLevel(i);
      if (y < waterLevel && featureVoxel(data, x, y + 1, z) == WATER)
      {
        if (owner == BIOME_OCEAN && roll < 0.018f && y < waterLevel - 4 && y >= waterLevel - 24)
        {
          const int h = std::min(waterLevel - y - 1, 2 + static_cast<int>((hash >> 16) % 5u));
          for (int k = 1; k <= h; ++k)
            setVoxelWithPolicy(data, x, y + k, z, k == h ? KELP_TOP : KELP, worldgen::VoxelReplacePolicy::Coral);
        }
        else if (roll < 0.15f && waterLevel - y <= 12 && owner != BIOME_FROZEN_OCEAN && owner != BIOME_FROZEN_RIVER)
          setVoxelWithPolicy(data, x, y + 1, z, SEAGRASS, worldgen::VoxelReplacePolicy::Coral);
        if (y >= waterLevel - 4 && aquatic.decoration == worldgen::Decoration::Wetland && roll < 0.2f &&
            featureVoxel(data, x, waterLevel, z) == WATER)
          setVoxelWithPolicy(data, x, waterLevel + 1, z, LILY_PAD, worldgen::VoxelReplacePolicy::AirOnly);
        continue;
      }
      const auto biome = b.extSurfaceBiomes[i];
      const auto &config = getBiomeConfig(biome);
      const auto ground = featureVoxel(data, x, y, z);
      const auto &cactusSpec = worldgen::featureSpec(worldgen::FeatureFamily::Cactus);
      if (config.hasCacti && worldgen::isMaterialCompatibleWithPolicy(ground, cactusSpec.support) &&
          (ground == SAND || ground == RED_SAND) && y > waterLevel &&
          y <= 210 && y + 1 + cactusSpec.maxY < CHUNK_HEIGHT &&
          columnSlopeAt(b.extHeights.data(), EXT_SIZE, i) <= cactusSpec.maxSlope)
      {
        const auto cactus = treeHash(worldX, worldZ, m_seed + 32000);
        if (data.attemptRecorder) data.attemptRecorder->begin(worldgen::FeatureFamily::Cactus, x, y + 1, z);
        if (unit(cactus ^ 0x735au) < 0.014f)
          for (int k = 1; k <= 2 + static_cast<int>((cactus >> 18) % 4u); ++k)
          {
            if (!setVoxelWithPolicy(data, x, y + k, z, CACTUS, worldgen::VoxelReplacePolicy::AirOnly)) break;
          }
      }
      if (data.attemptRecorder) data.attemptRecorder->begin(worldgen::FeatureFamily::Count, 0, 0, 0);
      if (y <= waterLevel || y > 180 || !blockIsPlantableSurface(ground) || ground == SNOW ||
          ground == PACKED_ICE || ground == BLUE_ICE || columnSlopeAt(b.extHeights.data(), EXT_SIZE, i) > 2.f)
        continue;
      const float patch = worldgen::blend(-0.65f, 0.55f, b.treeNoiseResults[i]);
      const bool arid = config.decoration == worldgen::Decoration::Desert;
      if (!arid && (ground == SAND || ground == RED_SAND)) continue;
      const float bank = std::max(0.f, -b.river[i]);
      const auto stand = sampleForestStand(worldX, worldZ);
      const float understory = 0.55f * stand.understoryPatch + 0.45f * patch;
      const float clearingBoost = (config.decoration == worldgen::Decoration::Woodland ||
                                   config.decoration == worldgen::Decoration::Conifer)
                                      ? (0.14f * stand.clearingFactor)
                                      : 0.f;
      const float density = arid ? (0.022f + 0.020f * understory)
                                 : (0.06f + 0.28f * understory + 0.20f * bank + clearingBoost);
      if (roll < density)
      {
        TextureType plant = arid ? DRY_SHRUB : SHORT_GRASS;
        const bool inWoodlandShade = (config.decoration == worldgen::Decoration::Woodland ||
                                      config.decoration == worldgen::Decoration::Conifer ||
                                      config.palette == worldgen::Palette::Wet) &&
                                     stand.clearingFactor < 0.45f;
        if (!arid && (bank > 0.45f || inWoodlandShade))
          plant = (stand.oldGrowthFactor > 0.35f || bank > 0.45f || ((hash >> 20) & 1u) == 0u) ? FERN : SHORT_GRASS;
        const uint32_t flowerMod = (biome == BIOME_FLOWER_MEADOW) ? 2u
                                   : (stand.clearingFactor > 0.50f && !arid) ? 4u
                                   : 10u;
        if (!arid && ((hash >> 16) % flowerMod) == 0u && stand.understoryPatch > 0.42f)
          plant = WILDFLOWER;
        setVoxelWithPolicy(data, x, y + 1, z, plant, worldgen::VoxelReplacePolicy::AirOnly);
      }
    }
}

// vegetation placers extracted to TerrainVegetation.cpp

// =============================================
// VOXEL TYPE DETERMINATION
// =============================================

namespace
{

/// Biome surface composition: multi-scale continuous fields (macro/meso/fine),
/// local moisture, slope, and regional geology replace 4x4 grids & salt-and-pepper.
TextureType surfaceBlockForBiome(BiomeType biome, const BiomeConfig &config,
                                 int worldY, float slope, float humidity,
                                 float density, const worldgen::GeologySample &geology)
{
  const float patch = geology.mesoPatch + 0.35f * geology.finePatch;

  if (config.palette == worldgen::Palette::Alpine && config.surfaceBlock == STONE)
    return worldgen::rockStrataAt(worldY, geology, biome, density, true);
  if (biome == BIOME_VOLCANIC)
  {
    if (slope <= 2.0f && geology.mesoPatch < -0.45f && geology.finePatch < -0.35f)
      return TextureType::MAGMA;
    return worldgen::rockStrataAt(worldY, geology, biome, density, true);
  }

  switch (biome)
  {
  case BIOME_SNOWY_TAIGA:
  case BIOME_REDWOOD_FOREST:
    if (patch + 0.25f * humidity > 0.38f)
      return TextureType::PODZOL;
    break;
  case BIOME_SAVANNA:
    if (patch - 0.35f * humidity > 0.38f)
      return TextureType::COARSE_DIRT;
    break;
  case BIOME_SWAMP:
  case BIOME_MANGROVE_SWAMP:
    if (patch > 0.32f)
      return TextureType::MOSS_BLOCK;
    if (patch < -0.34f)
      return TextureType::CLAY;
    break; // config.surfaceBlock is MUD
  case BIOME_JUNGLE:
  case BIOME_BAMBOO_JUNGLE:
    if (patch + 0.30f * humidity > 0.56f)
      return TextureType::MOSS_BLOCK;
    break;
  case BIOME_AUTUMN_FOREST:
    if (patch > 0.36f)
      return TextureType::PODZOL;
    if (patch < -0.44f && geology.finePatch < 0.15f)
      return TextureType::COARSE_DIRT;
    break;
  case BIOME_MOOR:
    if (geology.mesoPatch + 0.25f * slope > 0.45f)
      return TextureType::GRAVEL;
    if (patch < -0.48f)
      return TextureType::COARSE_DIRT;
    break;
  case BIOME_GLACIER:
    if (geology.mesoPatch > 0.42f && geology.finePatch > 0.0f)
      return TextureType::BLUE_ICE;
    break;
  case BIOME_OASIS:
    if (patch > 0.36f)
      return TextureType::MOSS_BLOCK;
    break;
  case BIOME_BADLANDS:
    // Flatter benches hold red sand; slopes and terraces expose unbroken strata.
    if (slope > 1.5f || geology.mesoPatch <= -0.22f)
      return worldgen::badlandsStrataAt(worldY, geology);
    break; // config.surfaceBlock is RED_SAND
  case BIOME_RIVER:
  case BIOME_FROZEN_RIVER:
    if (patch < -0.28f)
      return TextureType::CLAY;
    if (patch > 0.26f)
      return TextureType::GRAVEL;
    break;
  default:
    break;
  }

  // Moderate-slope talus / soil-thinning shoulder on vegetated terrain.
  if (slope > 2.2f && config.surfaceBlock == TextureType::GRASS_TOP && patch > 0.52f)
    return (geology.hardness > 0.65f) ? TextureType::GRAVEL : TextureType::COARSE_DIRT;

  return config.surfaceBlock;
}

TextureType underwaterSurfaceBlockForBiome(BiomeType biome,
                                           const worldgen::GeologySample &geology,
                                           const BiomeConfig &config)
{
  // Continuous multi-scale sediment bars (no 4x4 square-grid artifacts).
  const float bar = 0.60f * geology.macroPatch + 0.40f * geology.mesoPatch;
  const float lens = geology.mesoPatch + 0.30f * geology.finePatch;
  switch (biome)
  {
  case BIOME_OCEAN:
    if (lens < -0.52f)
      return TextureType::CLAY;
    if (bar > 0.32f)
      return TextureType::GRAVEL;
    return TextureType::SAND;
  case BIOME_FROZEN_OCEAN:
    if (lens < -0.46f)
      return TextureType::CLAY;
    if (bar < -0.18f)
      return TextureType::SAND;
    return TextureType::GRAVEL;
  case BIOME_CORAL_REEF:
    // Preserve v7's gravel-dominant reef bed (~67% gravel, ~22% sand, ~11% clay)
    // using continuous meso/fine sediment lenses on opposing tails so every reef
    // exhibits gravel dominance with natural sand and clay pockets.
    if (lens < -0.46f)
      return TextureType::CLAY;
    if (lens > 0.32f)
      return TextureType::SAND;
    return TextureType::GRAVEL;
  case BIOME_SWAMP:
  case BIOME_MANGROVE_SWAMP:
    return (lens < -0.25f) ? TextureType::CLAY : TextureType::MUD;
  default:
    return config.underwaterBlock;
  }
}

} // namespace

TerrainGenerator::ColumnVoxelContext TerrainGenerator::makeColumnVoxelContext(
    int terrainHeight, BiomeType biome, float temperature, float humidity,
    float slope, SurfaceMaterial surface, int waterLevel,
    const worldgen::GeologySample &geology) const
{
  const BiomeConfig &config = getBiomeConfig(biome);
  const BiomeType materialBiome = surface.community;
  const BiomeConfig &materialConfig = getBiomeConfig(materialBiome);
  const auto erodible = [](TextureType block) {
    return block == GRASS_TOP || block == DIRT || block == MUD || block == SNOW || block == PODZOL ||
           block == COARSE_DIRT || block == MOSS_BLOCK;
  };
  const bool cliff = slope > ROCKY_SLOPE_THRESHOLD &&
      (erodible(config.surfaceBlock) || erodible(materialConfig.surfaceBlock) ||
       biome == BIOME_MOUNTAINS || materialBiome == BIOME_MOUNTAINS ||
       biome == BIOME_SNOWY_MOUNTAINS || materialBiome == BIOME_SNOWY_MOUNTAINS);
  const float snowLine = 160.0f + temperature * 10.0f +
                         5.5f * geology.mesoPatch + 2.0f * geology.finePatch;
  const int effectiveSubsurfaceDepth = std::max(1, config.subsurfaceDepth - (slope > 2.0f ? 1 : 0));
  const float exposedCliffThreshold = std::clamp(slope + 3.0f, 5.0f, 10.0f);
  return {terrainHeight, biome, config, materialBiome, materialConfig,
          humidity, slope, waterLevel, surface.sediment, geology,
          cliff, snowLine, effectiveSubsurfaceDepth, exposedCliffThreshold};
}

TextureType TerrainGenerator::voxelTypeInColumn(const ColumnVoxelContext &ctx, int worldY, float density)
{
  if (worldY <= BEDROCK_LEVEL)
    return TextureType::BEDROCK;

  if (density == -1.0f)
    density = static_cast<float>(ctx.terrainHeight - worldY);

  if (density >= 0.0f)
  {
    const BiomeConfig &config = ctx.config;
    const BiomeType biome = ctx.biome;
    const worldgen::GeologySample &geology = ctx.geology;

    if (density < 1.0f)
    {
      if (worldY <= ctx.waterLevel + 2)
      {
        if (config.surfaceBlock == STONE ||
            (biome == BIOME_BEACH && ctx.slope > ROCKY_SLOPE_THRESHOLD) ||
            ctx.slope > ROCKY_SLOPE_THRESHOLD + 1.0f)
          return worldgen::rockStrataAt(worldY, geology, biome, density, true);
        return underwaterSurfaceBlockForBiome(biome, geology, config);
      }

      if (static_cast<float>(worldY) > ctx.snowLine)
      {
        if (ctx.slope > 4.2f && geology.finePatch < 0.25f)
          return worldgen::rockStrataAt(worldY, geology, biome, density, true);
        return TextureType::SNOW;
      }

      if (ctx.cliff)
      {
        if (biome == BIOME_BADLANDS)
          return worldgen::badlandsStrataAt(worldY, geology);
        if (ctx.slope <= ROCKY_SLOPE_THRESHOLD + 1.8f &&
            geology.mesoPatch + 0.40f * geology.finePatch > 0.35f)
        {
          return (geology.dominant == worldgen::GeologyProvince::Volcanic || biome == BIOME_VOLCANIC)
                     ? TextureType::BLACKSTONE
                     : TextureType::GRAVEL;
        }
        return worldgen::rockStrataAt(worldY, geology, biome, density, true);
      }

      if (ctx.sediment)
        return (geology.mesoPatch > 0.35f) ? TextureType::GRAVEL : TextureType::SAND;
      return surfaceBlockForBiome(ctx.materialBiome, ctx.materialConfig, worldY, ctx.slope, ctx.humidity, density, geology);
    }

    if (density < static_cast<float>(ctx.effectiveSubsurfaceDepth + 1))
    {
      if (worldY <= ctx.waterLevel + 2 && config.subsurfaceBlock != TextureType::STONE)
        return config.underwaterBlock;
      if (ctx.cliff)
        return (biome == BIOME_BADLANDS)
                   ? worldgen::badlandsStrataAt(worldY, geology)
                   : worldgen::rockStrataAt(worldY, geology, biome, density, true);
      if (biome == BIOME_BADLANDS)
        return worldgen::badlandsStrataAt(worldY, geology);
      if (biome == BIOME_VOLCANIC)
        return worldgen::rockStrataAt(worldY, geology, biome, density, true);
      return config.subsurfaceBlock;
    }

    if (biome == BIOME_BADLANDS && density < static_cast<float>(config.subsurfaceDepth + 12))
      return worldgen::badlandsStrataAt(worldY, geology);
    const bool exposedCliffFace = ctx.cliff && density < ctx.exposedCliffThreshold;
    return worldgen::rockStrataAt(worldY, geology, biome, density, exposedCliffFace);
  }

  if (worldY <= ctx.waterLevel)
  {
    if ((ctx.biome == BIOME_FROZEN_OCEAN || ctx.biome == BIOME_FROZEN_RIVER) &&
        worldY == ctx.waterLevel)
      return TextureType::ICE;
    return TextureType::WATER;
  }
  return TextureType::AIR;
}

TextureType TerrainGenerator::getVoxelTypeAt(int worldX, int worldY, int worldZ, int terrainHeight,
                                             BiomeType biome, float temperature, float humidity,
                                             float slope, float density, SurfaceMaterial surface,
                                             int waterLevel, const worldgen::GeologySample &geology) const
{
  (void)worldX;
  (void)worldZ;
  if (worldY <= BEDROCK_LEVEL)
    return TextureType::BEDROCK;
  const ColumnVoxelContext ctx = makeColumnVoxelContext(
      terrainHeight, biome, temperature, humidity, slope, surface, waterLevel, geology);
  return voxelTypeInColumn(ctx, worldY, density);
}

// =============================================
// BORDER GENERATION
// =============================================

void TerrainGenerator::generateChunkBorders(const ChunkGenerationTarget &chunkData, int chunkX,
                                            int chunkZ)
{
  // Compact border output (issue #103): faces plus corner columns replace
  // the dense padded shell. Vertical padding (y = -1 / CHUNK_HEIGHT) is not
  // representable and never was written: border fill bounds start at
  // kBedrock = 0 and stop at CHUNK_HEIGHT.
  ChunkNeighborBorders &borders = *chunkData.borders;
  auto setBorderVoxel = [&borders](int lx, int ly, int lz, TextureType type)
  {
    if (ly < 0 || ly >= static_cast<int>(CHUNK_HEIGHT))
      return;
    const bool westSide = lx < 0;
    const bool eastSide = lx > static_cast<int>(CHUNK_SIZE) - 1;
    const bool southSide = lz < 0;
    const bool northSide = lz > static_cast<int>(CHUNK_SIZE) - 1;
    if (!westSide && !eastSide && !southSide && !northSide)
      return;
    const size_t yi = static_cast<size_t>(ly);
    const auto type8 = static_cast<uint8_t>(type);
    if (westSide || eastSide)
    {
      const size_t t = static_cast<size_t>(lz);
      if (southSide)
      {
        (westSide ? borders.cornerSW : borders.cornerSE)[yi] = type8;
        return;
      }
      if (northSide)
      {
        (westSide ? borders.cornerNW : borders.cornerNE)[yi] = type8;
        return;
      }
      (westSide ? borders.west : borders.east)[yi * CHUNK_SIZE + t] = type8;
      return;
    }
    const size_t t = static_cast<size_t>(lx);
    (southSide ? borders.south : borders.north)[yi * CHUNK_SIZE + t] = type8;
  };

  // Border strips: [localX offset, localZ offset, xSize, zSize]
  // South (lz=-1), North (lz=16), West (lx=-1), East (lx=16), plus 4 corners
  struct BorderStrip
  {
    int lxStart;
    int lzStart;
    int xSize;
    int zSize;
  };
  const BorderStrip strips[8] = {
      {0, -1, CHUNK_SIZE, 1},         // South border
      {0, CHUNK_SIZE, CHUNK_SIZE, 1}, // North border
      {-1, 0, 1, CHUNK_SIZE},         // West border
      {CHUNK_SIZE, 0, 1, CHUNK_SIZE}, // East border
      {-1, -1, 1, 1},                 // SW corner
      {CHUNK_SIZE, -1, 1, 1},         // SE corner
      {-1, CHUNK_SIZE, 1, 1},         // NW corner
      {CHUNK_SIZE, CHUNK_SIZE, 1, 1}  // NE corner
  };

  float *bCave = s_genBuffers.borderCave.data();
  float *bRavine = s_genBuffers.borderRavine.data();
  float *bSurface3D = s_genBuffers.borderSurface3D.data();

  for (int s = 0; s < 8; ++s)
  {
    const auto &strip = strips[s];
    float startX = static_cast<float>(chunkX + strip.lxStart) + NOISE_OFFSET;
    float startZ = static_cast<float>(chunkZ + strip.lzStart) + NOISE_OFFSET;

    int numColumns = strip.xSize * strip.zSize; // CHUNK_SIZE (16) or 1 array Size

    // Reuse the extended-window biomes/heights computed during `generateChunkBatch`.
    // The core chunk is at (x=6..21, z=6..21); border strips read the halo.
    int *extHeights = s_genBuffers.extHeights.data();
    BiomeType *extBiomes = s_genBuffers.extBiomes.data();
    float *temperatureResults = s_genBuffers.temperature.data();
    const int EXTENDED_SIZE = EXT_SIZE;

    // Bound strip 3D noise to max surface height on this strip (reuse ext heights).
    SurfaceNoiseBand surfaceBand;
    int stripMaxH = 1;
    for (int j = 0; j < numColumns; ++j)
    {
      int lx = strip.lxStart + (strip.xSize > 1 ? j : 0);
      int lz = strip.lzStart + (strip.zSize > 1 ? j : 0);
      int extIndex = (lz + EXT_CORE_OFFSET) * EXTENDED_SIZE + (lx + EXT_CORE_OFFSET);
      surfaceBand.include(extHeights[extIndex], perturbation(extIndex));
      stripMaxH = std::max({stripMaxH, extHeights[extIndex], int(s_genBuffers.river[extIndex])});
    }
    const ChunkYFillBounds borderBounds =
		computeChunkYFillBounds(stripMaxH, SEA_LEVEL, 16, CHUNK_HEIGHT);
    const int borderYMin = borderBounds.yMin;
    const int borderYSize = borderBounds.ySize;
    const int borderNoiseEnd = borderBounds.yNoiseEnd;
    const int borderFillEnd = borderBounds.yFillEnd;

    m_caveNoise->GenUniformGrid3D(bCave, static_cast<int>(startX), borderYMin, static_cast<int>(startZ),
                                  strip.xSize, borderYSize, strip.zSize, 1.0f, m_seed + 4000);
    m_ravineNoise->GenUniformGrid3D(bRavine, static_cast<int>(startX), borderYMin, static_cast<int>(startZ),
                                    strip.xSize, borderYSize, strip.zSize, 1.0f, m_seed + 5000);
    if (surfaceBand.size() > 0)
      m_surface3DNoise->GenUniformGrid3D(bSurface3D, static_cast<int>(startX), surfaceBand.yMin,
                                        static_cast<int>(startZ), strip.xSize, surfaceBand.size(),
                                        strip.zSize, 1.0f, m_seed + 6000);
    const int borderUndergroundEnd =
        std::min(borderNoiseEnd, UNDERGROUND_NOISE_MAX_Y);

    for (int j = 0; j < numColumns; ++j)
    {
      int lx = strip.lxStart + (strip.xSize > 1 ? j : 0);
      int lz = strip.lzStart + (strip.zSize > 1 ? j : 0);

      int extX = lx + EXT_CORE_OFFSET;
      int extZ = lz + EXT_CORE_OFFSET;
      int extIndex = extZ * EXTENDED_SIZE + extX;

      int height = extHeights[extIndex];
      BiomeType biome = extBiomes[extIndex];
      float temperature = std::clamp(temperatureResults[extIndex], -1.0f, 1.0f);
      float humidity = std::clamp(s_genBuffers.humidity[extIndex], -1.0f, 1.0f);
      const int worldX = chunkX + lx;
      const int worldZ = chunkZ + lz;
      const auto geology = sampleGeology(worldX, worldZ);
      const float aquifer = s_genBuffers.aquifer[extIndex];
      bool hasRegion = false;
      Underground region{};
      auto getRegion = [&]() -> const Underground & {
        if (!hasRegion)
        {
          region = undergroundAt(worldX, worldZ, m_seed, geology, aquifer);
          hasRegion = true;
        }
        return region;
      };
      const CoarseUndergroundColumn coarseCol(lx, lz);
      const auto material = surfaceMaterial(extIndex, worldX, worldZ, m_seed);
      float columnSlope = columnSlopeAt(extHeights, EXTENDED_SIZE, extIndex);
      const float perturbAmp = perturbation(extIndex);
      const int waterLevel = surfaceWaterLevel(extIndex);

      const auto column = caveColumn(extIndex);
      const auto colCtx = makeColumnVoxelContext(
          height, biome, temperature, humidity, columnSlope, material, waterLevel, geology);
      const int noiseX = (strip.xSize > 1) ? j : 0;
      const int noiseZ = (strip.zSize > 1) ? j : 0;
      const int colNoiseBase = noiseZ * (borderYSize * strip.xSize) + noiseX;
      for (int y = borderYMin; y < borderFillEnd; ++y)
      {
        const bool inNoiseBand = (y >= borderYMin && y < borderNoiseEnd);
        const int noiseIdx = colNoiseBase + (y - borderYMin) * strip.xSize;
        const TextureType type = resolveColumnVoxel(
            y, height, biome, waterLevel, aquifer, perturbAmp,
            inNoiseBand, y < borderUndergroundEnd, noiseIdx,
            [&] {
              assert(y >= surfaceBand.yMin && y < surfaceBand.yEnd);
              return bSurface3D[(noiseZ * surfaceBand.size() + y - surfaceBand.yMin) * strip.xSize + noiseX];
            },
            bCave, bRavine, column,
            [&](int wy, float d) { return voxelTypeInColumn(colCtx, wy, d); },
            getRegion,
            [&](const float *field) { return coarseCol.sample(field, y); });

        if (type != TextureType::AIR)
          setBorderVoxel(lx, y, lz, type);
      }
    }
  }
}

float TerrainGenerator::sampleCoarseUndergroundForTest(const float *values, int localX, int worldY, int localZ)
{
  return sampleCoarseUnderground(values, localX, worldY, localZ);
}

void TerrainGenerator::fillCoarseSpaghettiAForTest(int chunkX, int chunkZ, std::vector<float> &out) const
{
  out.resize(UNDERGROUND_COARSE_VOLUME);
  const int coarseStartX =
      (chunkX - UNDERGROUND_COARSE_BORDER) / UNDERGROUND_COARSE_STEP;
  const int coarseStartZ =
      (chunkZ - UNDERGROUND_COARSE_BORDER) / UNDERGROUND_COARSE_STEP;
  m_spaghettiNoise->GenUniformGrid3D(
      out.data(), coarseStartX, 0, coarseStartZ,
      UNDERGROUND_COARSE_XZ, UNDERGROUND_COARSE_Y, UNDERGROUND_COARSE_XZ,
      static_cast<float>(UNDERGROUND_COARSE_STEP), m_seed + 7000);
}

TerrainGenerator::OreWalkTrace TerrainGenerator::traceOreCandidateForTest(
    size_t oreIndex, int cellX, int cellZ, int candidateIndex) const
{
  OreWalkTrace trace{};
  if (oreIndex >= m_ores.size())
    return trace;
  const auto &ore = m_ores[oreIndex];
  const int minY = std::max(0, ore.minHeight);
  const int maxY = std::min(CHUNK_HEIGHT, ore.maxHeight);
  trace.type = ore.type;
  trace.deepType = ore.deepType;
  trace.minY = minY;
  trace.maxY = maxY;
  trace.clusterSize = ore.clusterSize;
  trace.mountainOnly = ore.mountainOnly;
  if (minY >= maxY)
    return trace;

  const int bonus = (ore.clustersPerChunk + 3) / 4;
  if (candidateIndex < -bonus || candidateIndex >= ore.clustersPerChunk + ore.badlandsBonusClusters)
    return trace;

  const int salt = int(uint32_t(m_seed) + ore.seedOffset + candidateIndex);
  const uint32_t h1 = treeHash(cellX, cellZ, salt);
  const int startX = cellX * ORE_SOURCE_CELL_SIZE + ORE_SOURCE_CELL_SHIFT + int(h1 & ORE_SOURCE_CELL_MASK);
  const int startZ = cellZ * ORE_SOURCE_CELL_SIZE + ORE_SOURCE_CELL_SHIFT + int((h1 >> 8) & ORE_SOURCE_CELL_MASK);
  trace.startX = startX;
  trace.startZ = startZ;

  const BiomeType startBiome = getBiomeAt(startX, startZ);
  if (ore.mountainOnly && !isMountainBiome(startBiome))
    return trace;
  if (candidateIndex >= ore.clustersPerChunk && startBiome != BIOME_BADLANDS)
    return trace;

  const uint32_t h2 = treeHash(cellX, cellZ, salt ^ 0x37ae8);
  if (candidateIndex < bonus)
  {
    const auto g = sampleGeology(startX, startZ);
    const float affinity = ore.type == COPPER_ORE || ore.type == GOLD_ORE
        ? g.volcanicPotential : ore.type == COAL_ORE ? 1.f - g.hardness : g.hardness;
    const float richness = std::clamp(g.mineralRichness + affinity - 0.85f, -1.f, 1.f);
    if (float(h2 >> 16) / 65536.f >= richness + float(candidateIndex >= 0))
      return trace;
  }

  trace.accepted = true;
  trace.startY = computeOreStartY(ore, h1, h2, minY, maxY);
  trace.steps.reserve(static_cast<size_t>(ore.clusterSize));
  int wx = startX, wy = trace.startY, wz = startZ;
  for (int step = 0; step < ore.clusterSize; ++step)
  {
    trace.steps.emplace_back(wx, wy, wz);
    stepOreWalk(wx, wy, wz, salt, step, minY, maxY);
  }
  return trace;
}

TerrainGenerator::UndergroundDebugInfo TerrainGenerator::undergroundInfoForTest(int worldX, int worldZ) const
{
  const auto g = sampleGeology(worldX, worldZ);
  const float moisture = m_aquiferNoise->GenSingle2D(
      static_cast<float>(worldX) + NOISE_OFFSET,
      static_cast<float>(worldZ) + NOISE_OFFSET,
      m_seed + 10000);
  const Underground u = undergroundAt(worldX, worldZ, m_seed, g, moisture);
  constexpr int spacing = 96;
  const int cx = worldX / spacing - int(worldX % spacing < 0);
  const int cz = worldZ / spacing - int(worldZ % spacing < 0);
  const uint32_t h = worldgen::featureHash(cx, cz, m_seed ^ 0x37ad62);
  UndergroundDebugInfo info{};
  info.openings = u.openings;
  info.siteX = float(cx * spacing + 24 + int(h % 49));
  info.siteZ = float(cz * spacing + 24 + int((h >> 8) % 49));
  info.siteY = float(19 + (h >> 16) % 24);
  info.siteHash = h;
  info.tunnelBias = u.tunnelBias;
  info.chamberBias = u.chamberBias;
  info.dominant = g.dominant;
  return info;
}

void TerrainGenerator::validateOreConfigForTest(int clusterSize, int minHeight, int maxHeight)
{
  const OreDef def{COAL_ORE, DEEPSLATE_COAL_ORE, minHeight, maxHeight, clusterSize, 1, 10000,
                   OreDistribution::High, false, 0};
  validateOreDefs(std::span<const OreDef>(&def, 1));
}

// (review §4.5: the dead TerrainGenerator::smoothstep member was removed —
// every smoothstep call site uses glm::smoothstep.)
