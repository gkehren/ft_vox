#pragma once

#include "BuildInfo.inc"
#include "CaptureBuild.inc"
#include "VisualHarness.hpp"
#include <miniz.h>
#include <chrono>
#include <cstring>
#if defined(_MSC_VER) && (defined(_M_X64) || defined(_M_IX86))
#include <intrin.h>
#elif defined(__APPLE__)
#include <sys/sysctl.h>
#endif
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <random>
#include <sstream>
#include <stdexcept>

namespace capture
{
inline constexpr int warmup = 30;
inline constexpr int samples = 200;

inline std::string cpuModel()
{
	std::string name;
#if defined(_MSC_VER) && (defined(_M_X64) || defined(_M_IX86))
	int regs[4]{};
	__cpuid(regs, int(0x80000000u));
	if (uint32_t(regs[0]) >= 0x80000004u)
	{
		char brand[49]{};
		for (unsigned i = 0; i < 3; ++i)
		{
			__cpuid(regs, int(0x80000002u + i));
			std::memcpy(brand + i * 16, regs, 16);
		}
		name = brand;
	}
#elif defined(__APPLE__)
	char brand[256]{};
	size_t bytes = sizeof(brand);
	if (sysctlbyname("machdep.cpu.brand_string", brand, &bytes, nullptr, 0) == 0)
		name = brand;
#elif defined(__linux__)
	std::ifstream cpu("/proc/cpuinfo");
	for (std::string line; std::getline(cpu, line);)
		if (line.starts_with("model name") && line.find(':') != std::string::npos)
		{
			name = line.substr(line.find(':') + 1);
			break;
		}
#endif
	const auto start = name.find_first_not_of(" \t");
	return start == std::string::npos ? "unknown" : name.substr(start, name.find_last_not_of(" \t") - start + 1);
}

inline const char *architecture()
{
#if defined(_M_ARM64) || defined(__aarch64__)
	return "arm64";
#elif defined(_M_X64) || defined(__x86_64__)
	return "x86_64";
#elif defined(_M_IX86) || defined(__i386__)
	return "x86";
#else
	return "unknown";
#endif
}

// CRC detects accidental file swaps, not malicious edits. Hash exact bytes.
inline uint32_t checksum(const std::filesystem::path &path)
{
	std::ifstream input(path, std::ios::binary);
	std::array<unsigned char, 65536> buffer;
	mz_ulong crc = 0;
	while (input)
	{
		input.read(reinterpret_cast<char *>(buffer.data()), buffer.size());
		crc = mz_crc32(crc, buffer.data(), size_t(input.gcount()));
	}
	if (!input.eof() || input.bad())
		throw std::runtime_error("cannot fingerprint " + path.string());
	return uint32_t(crc);
}

inline void start(std::ostream &o, VisualHarness &h, uint32_t width, uint32_t height,
				  bool reverse, bool saveImages, bool partial)
{
	const auto &device = h.deviceProperties();
	const auto stamp = std::chrono::system_clock::now().time_since_epoch().count();
	o << std::setprecision(9) << std::boolalpha
	  << R"({"schema":2,"intervals":2,"matrix":2,"campaign":")" << stamp << '-' << std::random_device{}()
	  << R"(","engine":")" << FT_VOX_GIT_HASH << R"(","harness":")" << FT_VOX_GIT_HASH
	  << R"(","dirty":)" << bool(FT_VOX_GIT_DIRTY) << R"(,"built":")" << FT_VOX_BUILD_UTC
	  << R"(","build":")" << FT_CAPTURE_CONFIG << R"(","os":)" << std::quoted(SDL_GetPlatform())
	  << R"(,"cpu":)" << std::quoted(cpuModel()) << R"(,"arch":)" << std::quoted(architecture())
	  << R"(,"compiler":)" << std::quoted(FT_CAPTURE_COMPILER)
	  << R"(,"compiler_version":)" << std::quoted(FT_CAPTURE_COMPILER_VERSION)
	  << R"(,"flags":)" << std::quoted(FT_CAPTURE_FLAGS)
	  << R"(,"gpu":)" << std::quoted(device.deviceName) << R"(,"driver":)" << device.driverVersion
	  << R"(,"vendor":)" << device.vendorID << R"(,"device":)" << device.deviceID
	  << R"(,"format":)" << h.targetFormat() << R"(,"extent":[)" << width << ',' << height
	  << R"(],"validation":)" << h.isValidationEnabled() << R"(,"generator":)" << TerrainGenerator::kGeneratorVersion
	  << R"(,"pack":"default-resource-pack.zip","pack_crc32":)" << checksum(resourceRootPath() + "default-resource-pack.zip")
	  << R"(,"profiling":"gpu-timestamps-cpu-record","submission":"submitAndWait","present":"offscreen")"
	  << R"(,"frames_in_flight":1,"warmup":)" << warmup << R"(,"samples":)" << samples
	  << R"(,"percentile":"nearest-rank")"
	  << R"(,"readback":"9+repeat HDR+LDR, none timed","save_images":)" << saveImages
	  << R"(,"partial":)" << partial << R"(,"tiers":)" << (reverse ? "[3,2,1,0]" : "[0,1,2,3]")
	  << ",\"views\":[\n";
}

inline void view(std::ostream &o, VisualHarness &h, const std::string &name, int seed,
				 int radius, float time, int tier, uint32_t source)
{
	auto &camera = h.camera();
	const auto eye = camera.getPosition();
	const auto fov = glm::degrees(2.f * std::atan(1.f / camera.getProjectionMatrix(1.f, 1.f, 512.f)[1][1]));
	const auto &r = h.renderSettings();
	const auto s = h.effectiveShader();
	const auto &p = h.post();
	const auto work = h.drawWork();
	o << R"({"scene":)" << std::quoted(name) << R"(,"tier":)" << tier
	  << R"(,"fixture":")" << name << "-vox1-" << source << R"(","seed":)" << seed << R"(,"radius":)" << radius
	  << R"(,"eye":[)" << eye.x << ',' << eye.y << ',' << eye.z << R"(],"yaw":)" << camera.getYaw()
	  << R"(,"pitch":)" << camera.getPitch() << R"(,"fov":)" << fov << R"(,"time":)" << time
	  << R"(,"day":)" << s.dayTime << R"(,"water_draws":)" << h.eligibleWaterDraws()
	  << R"(,"resident_chunks":)" << h.world().chunkCount() << R"(,"opaque_chunks":)" << work.opaqueChunks
	  << R"(,"opaque_draws":)" << work.opaqueDraws << R"(,"opaque_indices":)" << work.opaqueIndices
	  << R"(,"water_indices":)" << work.waterIndices << R"(,"shadow_chunks":)" << work.shadowChunks
	  << R"(,"distance":[)" << r.minRenderDistance << ',' << r.maxRenderDistance << ','
	  << r.shadowDistance << ',' << r.shadowCascadeFar << R"(],"fog":[)" << s.fogStart << ',' << s.fogEnd
	  << ',' << s.fogDensity << ',' << (s.fogBaseY + s.regionalLayer.x) << ',' << (s.fogHeightFalloff * s.regionalLayer.y) << ','
	  << s.fogColor.x << ',' << s.fogColor.y << ',' << s.fogColor.z << R"(],"exposure":)" << p.exposure
	  << R"(,"underwater":)" << p.underwater << R"(,"graphics":{"autoExposureEnabled":)" << p.autoExposureEnabled;
#define CAPTURE_FIELD(obj, field) o << ",\"" #field "\":" << obj.field
	CAPTURE_FIELD(p, shadowMapSize);
	CAPTURE_FIELD(p, fxaaEnabled);
	CAPTURE_FIELD(p, bloomEnabled);
	CAPTURE_FIELD(p, bloomThreshold);
	CAPTURE_FIELD(p, bloomIntensity);
	CAPTURE_FIELD(p, bloomBlurIterations);
	CAPTURE_FIELD(p, ssaoEnabled);
	CAPTURE_FIELD(p, ssaoDirections);
	CAPTURE_FIELD(p, ssaoSteps);
	CAPTURE_FIELD(p, ssaoRadius);
	CAPTURE_FIELD(p, ssaoIntensity);
	CAPTURE_FIELD(p, godRaysEnabled);
	CAPTURE_FIELD(p, godRaysDensity);
	CAPTURE_FIELD(p, godRaysWeight);
	CAPTURE_FIELD(p, godRaysDecay);
	CAPTURE_FIELD(p, godRaysExposure);
	CAPTURE_FIELD(p, godRaysDynamicBoostEnabled);
	CAPTURE_FIELD(p, godRaysDramaticBoost);
	CAPTURE_FIELD(p, godRaysDepthOcclusion);
	CAPTURE_FIELD(p, toneMapper);
	CAPTURE_FIELD(p, gamma);
	CAPTURE_FIELD(p, postSaturation);
	CAPTURE_FIELD(p, postContrast);
	CAPTURE_FIELD(p, filmGrain);
	CAPTURE_FIELD(p, vignette);
	CAPTURE_FIELD(p, underwaterStrength);
	CAPTURE_FIELD(s, waterWaveStrength);
	CAPTURE_FIELD(s, waterRefraction);
	CAPTURE_FIELD(s, waterSpecular);
	CAPTURE_FIELD(s, waterFoamStrength);
	CAPTURE_FIELD(s, waterRoughness);
	CAPTURE_FIELD(s, ambientStrength);
	CAPTURE_FIELD(s, diffuseIntensity);
	CAPTURE_FIELD(s, moonAmbientStrength);
	CAPTURE_FIELD(s, blockLightScale);
	CAPTURE_FIELD(s, emissiveScale);
	CAPTURE_FIELD(s, materialSaturation);
	CAPTURE_FIELD(s, materialColorBoost);
	CAPTURE_FIELD(s, materialContrast);
#undef CAPTURE_FIELD
	o << "}}";
}
} // namespace capture
