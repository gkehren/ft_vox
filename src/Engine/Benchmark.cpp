#include "Engine/Benchmark.hpp"
#include "Engine/BuildInfo.hpp"

#include <algorithm>
#include <cassert>
#include <cmath>
#include <cstdio>
#include <ctime>
#include <cerrno>
#include <fstream>
#include <sstream>
#include <cstring>

#if defined(_WIN32)
#include <direct.h>
#else
#include <sys/stat.h>
#include <sys/types.h>
#endif

// Must match kBackgroundWorkCount in Benchmark.hpp (static_asserted below).
static constexpr const char *kBackgroundNames[] = {"TerrainQueue", "MeshQueue", "LightCacheQueue", "BiomeMap"};
static_assert(std::size(kBackgroundNames) == kBackgroundWorkCount,
			  "background work names must match kBackgroundWorkCount");

void Benchmark::requestStart()
{
	if (isActive())
		return;
	telemetry::registry().beginCapture();
	m_phase = BenchmarkPhase::Reloading;
	m_elapsed = 0.f;
	m_showReport = false;
	m_report = {};
	++m_gpuTag;
	m_lastGpuSerial = 0;
	m_gpuFrames.clear();
	m_gpuPasses = {};
	m_backgroundWork = {};
	m_frameMs.clear();
	m_beforeSwitch = m_loading = m_settled = {};
	m_quietSince = -1.f;
	m_settledStarted = false;
	m_recordMs.clear();
	m_waterGridMs.clear();
	m_waterGridLockMs.clear();
	m_poolGrowMs.clear();
	m_sumStreaming = m_sumAcquire = m_sumRecord = m_sumImGui = m_sumPresent = 0;
	m_sumVisibility = m_sumMeshUpload = 0;
	m_sumPoolGrow = 0.0;
	m_viewSwitchFired = false;
	m_appliedViewDistanceSwitch = 0;
	m_terrainJobs = m_meshJobs = m_lodJobs = m_lightCacheJobs = 0;
	m_terrainMs = m_meshMs = m_lodMs = m_lightCacheMs = 0;
	// One peak per line: a chained assignment hid m_peakLight from the reset
	// when it was added (issue #173 review follow-up) - keep each counter
	// visible so a new peak cannot be forgotten here again.
	m_peakChunks = 0;
	m_peakDraw = 0;
	m_peakLoad = 0;
	m_peakGen = 0;
	m_peakMesh = 0;
	m_peakLight = 0;
	m_peakIndirectCommands = 0;
	m_over16 = m_over33 = 0;
	// Streaming-counter window state must reset with everything else: a
	// second benchmark in the same process would otherwise subtract fresh
	// world streaming counters from stale ones (uint64 underflow), and a new run
	// must reopen its own window at the Warmup->Running flip (issue #108).
	m_streamStats = {};
	m_streamStatsStart = {};
	m_streamStatsLatest = {};
	m_streamStatsStarted = false;
	m_streamWindowStartPending = false;
	const float rawDur = std::isfinite(m_config.durationSec) ? m_config.durationSec : 60.f;
	const float dur = std::clamp(rawDur, 5.f, 300.f);
	m_config.durationSec = dur;
	const float rawWarmup = std::isfinite(m_config.warmupSec) ? m_config.warmupSec : 0.f;
	m_config.warmupSec = std::clamp(rawWarmup, 0.f, dur);
	const size_t est = static_cast<size_t>(std::ceil((dur + 5.f) * 120.f));
	m_frameMs.reserve(est);
	m_recordMs.reserve(est);
	m_waterGridMs.reserve(est);
	m_waterGridLockMs.reserve(est);
}

void Benchmark::cancel()
{
	if (m_phase == BenchmarkPhase::Idle)
		return;
	m_phase = BenchmarkPhase::Idle;
	m_elapsed = 0.f;
	// Keep vsync restore flag if we forced it
}

void Benchmark::onWorldReady(const glm::vec3 &surfaceCenter)
{
	m_center = surfaceCenter;
	m_surfaceY = surfaceCenter.y;
	m_elapsed = 0.f;
	m_phase = BenchmarkPhase::Warmup;
	if (m_config.warmupSec <= 0.f)
	{
		telemetry::registry().beginCapture();
		m_phase = BenchmarkPhase::Running;
		// No Warmup->Running flip will happen in tick(): open the streaming
		// counter window here so the engine snapshots before this frame's
		// tickStreaming (issue #108).
		m_streamWindowStartPending = true;
	}
}

void Benchmark::setSettingsSnapshot(int viewDist, int w, int h, bool vsync,
									const char *presentMode,
									const char *device,
									bool multiDrawIndirect,
									uint32_t maxDrawIndirectCount,
									float streamFrontBias)
{
	m_viewDistance = viewDist;
	m_windowW = w;
	m_windowH = h;
	m_vsync = vsync;
	m_presentMode = presentMode ? presentMode : "";
	m_deviceName = device ? device : "";
	m_multiDrawIndirect = multiDrawIndirect;
	m_maxDrawIndirectCount = maxDrawIndirectCount;
	m_streamFrontBias = streamFrontBias;
}

void Benchmark::applyCamera(Camera &camera, float t01) const
{
	const float t = std::clamp(t01, 0.f, 1.f);
	const float orbits = static_cast<float>(std::max(1, m_config.pathOrbits));
	const float angle = t * orbits * 6.28318530718f;
	const float R = m_config.pathRadius;
	const float y = m_surfaceY + m_config.pathHeight;

	const glm::vec3 pos(m_center.x + R * std::cos(angle), y, m_center.z + R * std::sin(angle));
	camera.setPosition(pos);
	camera.setMode(CameraMode::PERSPECTIVE);

	const glm::vec3 lookAt(m_center.x, m_surfaceY + 8.f, m_center.z);
	const glm::vec3 dir = glm::normalize(lookAt - pos);
	const float yaw = glm::degrees(std::atan2(dir.z, dir.x));
	const float pitch = glm::degrees(std::asin(std::clamp(dir.y, -1.f, 1.f)));
	camera.setYawPitch(yaw, pitch);
}

void Benchmark::tick(double dt, Camera &camera)
{
	if (m_phase != BenchmarkPhase::Warmup && m_phase != BenchmarkPhase::Running)
		return;

	m_elapsed += static_cast<float>(dt);

	const float totalPath = m_config.warmupSec + m_config.durationSec;
	const float t01 = totalPath > 1e-4f ? std::clamp(m_elapsed / totalPath, 0.f, 1.f) : 1.f;
	applyCamera(camera, t01);

	if (m_phase == BenchmarkPhase::Warmup && m_elapsed >= m_config.warmupSec)
	{
		telemetry::registry().beginCapture();
		m_phase = BenchmarkPhase::Running;
		// Open the streaming-counter window: the engine snapshots the
		// world's streaming counters before this frame's tickStreaming (issue #108).
		m_streamWindowStartPending = true;
	}

	if (m_phase == BenchmarkPhase::Running &&
		m_elapsed >= m_config.warmupSec + m_config.durationSec)
	{
		finalize();
		m_phase = BenchmarkPhase::Done;
		m_showReport = true;
	}
}

void Benchmark::sampleFrame(const BenchmarkFrameSample &s)
{
	if (m_phase != BenchmarkPhase::Running)
		return;

	// Start a contiguous tail only after one observed second of empty queues.
	// Keep later spikes in that tail: filtering busy frames would bias p95/p99.
	if ((!m_config.viewDistanceSwitch || m_viewSwitchFired) && !m_settledStarted)
	{
		if (s.pendingLoad || s.pendingGen || s.pendingMesh || s.pendingLight || !s.chunks)
			m_quietSince = -1.f;
		else if (m_quietSince < 0.f)
			m_quietSince = m_elapsed;
		else if (m_elapsed - m_quietSince >= 1.f)
			m_settledStarted = true;
	}
	auto &window = activeWindow();
	++window.frames;
	window.peakChunks = std::max(window.peakChunks, s.chunks);
	window.peakDraw = std::max(window.peakDraw, s.drawCount);
	window.peakLoad = std::max(window.peakLoad, s.pendingLoad);
	window.peakGen = std::max(window.peakGen, s.pendingGen);
	window.peakMesh = std::max(window.peakMesh, s.pendingMesh);
	window.peakLight = std::max(window.peakLight, s.pendingLight);
	window.lod.count += s.lodJobs;
	window.lod.totalMs += s.lodMs;
	m_frameMs.push_back(s.frameMs);
	m_recordMs.push_back(s.scopeRecord);
	if (s.scopeWaterGrid > 0.f)
	{
		m_waterGridMs.push_back(s.scopeWaterGrid);
		m_waterGridLockMs.push_back(s.scopeWaterGridLock);
	}
	m_sumStreaming += s.scopeStreaming;
	m_sumAcquire += s.scopeAcquire;
	m_sumRecord += s.scopeRecord;
	m_sumImGui += s.scopeImGui;
	m_sumPresent += s.scopePresent;
	m_sumVisibility += s.scopeVisibility;
	m_sumMeshUpload += s.scopeMeshUpload;
	// PoolGrow: keep the raw sum for the per-frame contribution average, but
	// only push ACTIVE steps (a frame with no growth contributes nothing) so
	// avg/p95/max describe one real growth operation, not a sea of zeros
	// masking an occasional hitch.
	m_sumPoolGrow += s.scopePoolGrow;
	if (s.scopePoolGrow > 0.0f)
		m_poolGrowMs.push_back(s.scopePoolGrow);

	m_terrainJobs += s.terrainJobs;
	m_terrainMs += s.terrainMs;
	m_meshJobs += s.meshJobs;
	m_meshMs += s.meshMs;
	m_lodJobs += s.lodJobs;
	m_lodMs += s.lodMs;
	m_lightCacheJobs += s.lightCacheJobs;
	m_lightCacheMs += s.lightCacheMs;

	m_peakChunks = std::max(m_peakChunks, s.chunks);
	m_peakDraw = std::max(m_peakDraw, s.drawCount);
	m_peakLoad = std::max(m_peakLoad, s.pendingLoad);
	m_peakGen = std::max(m_peakGen, s.pendingGen);
	m_peakMesh = std::max(m_peakMesh, s.pendingMesh);
	m_peakLight = std::max(m_peakLight, s.pendingLight);

	if (s.frameMs > 16.7f)
		++m_over16;
	if (s.frameMs > 33.3f)
		++m_over33;
}

void Benchmark::sampleGpu(const GpuFrameSample &sample)
{
	if (m_phase != BenchmarkPhase::Running || !sample.serial ||
		sample.serial == m_lastGpuSerial || sample.benchmarkTag != m_gpuTag || !sample.present[0])
		return;
	m_lastGpuSerial = sample.serial;
	m_gpuFrames.push_back(sample.ms[0]);
	for (size_t i = 0; i < kGpuPassCount; ++i)
		if (sample.present[i])
		{
			++m_gpuPasses[i].count;
			m_gpuPasses[i].totalMs += sample.ms[i];
		}
}

void Benchmark::sampleBackgroundWork(const char *name, uint64_t count, double totalMs)
{
	if (m_phase != BenchmarkPhase::Running)
		return;
	for (size_t i = 0; i < m_backgroundWork.size(); ++i)
		if (std::strcmp(name, kBackgroundNames[i]) == 0)
		{
			m_backgroundWork[i].count += count;
			m_backgroundWork[i].totalMs += totalMs;
		}
}

float Benchmark::totalProgress() const
{
	const float total = m_config.warmupSec + m_config.durationSec;
	if (total <= 1e-4f)
		return 1.f;
	return std::clamp(m_elapsed / total, 0.f, 1.f);
}

float Benchmark::measureProgress() const
{
	if (m_phase == BenchmarkPhase::Warmup || m_elapsed < m_config.warmupSec)
		return 0.f;
	if (m_config.durationSec <= 1e-4f)
		return 1.f;
	return std::clamp((m_elapsed - m_config.warmupSec) / m_config.durationSec, 0.f, 1.f);
}

float Benchmark::remainingMeasureSec() const
{
	const float end = m_config.warmupSec + m_config.durationSec;
	return std::max(0.f, end - m_elapsed);
}

float Benchmark::percentileSorted(std::vector<float> &sorted, float p01)
{
	return percentileOfSorted(sorted, p01);
}

int Benchmark::computeScore(const BenchmarkReport &r)
{
	if (r.frames <= 0 || r.avgMs <= 1e-6f)
		return 0;

	const float avgFps = r.avgFps;
	const float p1Fps = r.onePercentLowFps;

	const float nAvg = std::clamp(avgFps / 60.f, 0.f, 2.f);
	const float nP1 = std::clamp(p1Fps / 60.f, 0.f, 2.f);
	const float spread = std::max(0.f, r.p99Ms - r.p50Ms);
	const float nStab = std::clamp(1.f - spread / 33.3f, 0.f, 1.f);

	float score = 10000.f * (0.45f * std::min(nAvg, 1.f) + 0.15f * std::max(0.f, nAvg - 1.f) +
							 0.30f * std::min(nP1, 1.f) + 0.10f * nStab);

	const float dropFrac =
		static_cast<float>(r.framesOver33ms) / static_cast<float>(std::max(1, r.frames));
	score *= (1.f - 0.15f * std::clamp(dropFrac, 0.f, 1.f));

	return std::clamp(static_cast<int>(std::lround(score)), 0, 10000);
}

char Benchmark::gradeForScore(int score)
{
	if (score >= 9000)
		return 'S';
	if (score >= 7500)
		return 'A';
	if (score >= 6000)
		return 'B';
	if (score >= 4500)
		return 'C';
	if (score >= 3000)
		return 'D';
	return 'F';
}

void Benchmark::finalize()
{
	BenchmarkReport r{};
	r.workload = telemetry::registry().snapshot();
	r.valid = true;
	r.seed = m_config.seed;
	r.durationSec = m_config.durationSec;
	r.warmupSec = m_config.warmupSec;
	r.measuredSec = std::max(0.f, m_elapsed - m_config.warmupSec);
	r.frames = static_cast<int>(m_frameMs.size());
	r.beforeSwitch = m_beforeSwitch;
	r.loading = m_loading;
	r.settled = m_settled;
	auto first = m_frameMs.cbegin();
	for (auto *window : {&r.beforeSwitch, &r.loading, &r.settled})
	{
		if (!window->frames)
			continue;
		const auto last = first + static_cast<std::ptrdiff_t>(window->frames);
		std::vector<float> sorted(first, last);
		std::sort(sorted.begin(), sorted.end());
		window->p95Ms = percentileSorted(sorted, 0.95f);
		window->p99Ms = percentileSorted(sorted, 0.99f);
		first = last;
	}
	r.gpuSamples = m_gpuFrames.size();
	r.gpuAvailable = r.gpuSamples > 0;
	r.gpuPasses = m_gpuPasses;
	if (r.gpuAvailable)
	{
		r.gpuAvgMs = static_cast<float>(m_gpuPasses[0].totalMs / r.gpuSamples);
		r.gpuPercentilesAvailable = r.gpuSamples >= 100;
		if (r.gpuPercentilesAvailable)
		{
			auto sorted = m_gpuFrames;
			std::sort(sorted.begin(), sorted.end());
			r.gpuP95Ms = percentileSorted(sorted, 0.95f);
			r.gpuP99Ms = percentileSorted(sorted, 0.99f);
		}
	}

	if (!m_frameMs.empty())
	{
		double sum = 0;
		r.minMs = m_frameMs[0];
		r.maxMs = m_frameMs[0];
		for (float v : m_frameMs)
		{
			sum += v;
			r.minMs = std::min(r.minMs, v);
			r.maxMs = std::max(r.maxMs, v);
		}
		r.avgMs = static_cast<float>(sum / static_cast<double>(m_frameMs.size()));
		r.avgFps = r.avgMs > 1e-4f ? 1000.f / r.avgMs : 0.f;

		std::vector<float> sorted = m_frameMs;
		std::sort(sorted.begin(), sorted.end());
		r.p50Ms = percentileSorted(sorted, 0.50f);
		r.p95Ms = percentileSorted(sorted, 0.95f);
		r.p99Ms = percentileSorted(sorted, 0.99f);
		r.p1LowMs = r.p99Ms; // 1% low FPS ≈ high frame-time percentile
		r.onePercentLowFps = r.p1LowMs > 1e-4f ? 1000.f / r.p1LowMs : 0.f;
	}

	const float invN = r.frames > 0 ? 1.f / static_cast<float>(r.frames) : 0.f;
	r.avgStreaming = static_cast<float>(m_sumStreaming) * invN;
	r.avgAcquire = static_cast<float>(m_sumAcquire) * invN;
	r.avgRecord = static_cast<float>(m_sumRecord) * invN;
	r.avgImGui = static_cast<float>(m_sumImGui) * invN;
	r.avgPresent = static_cast<float>(m_sumPresent) * invN;
	r.avgVisibility = static_cast<float>(m_sumVisibility) * invN;
	r.avgMeshUpload = static_cast<float>(m_sumMeshUpload) * invN;
	if (!m_recordMs.empty())
	{
		std::vector<float> sortedRecord = m_recordMs;
		std::sort(sortedRecord.begin(), sortedRecord.end());
		r.p50RecordMs = percentileSorted(sortedRecord, 0.50f);
		r.p95RecordMs = percentileSorted(sortedRecord, 0.95f);
		r.p99RecordMs = percentileSorted(sortedRecord, 0.99f);
	}

	r.waterGridFrames = m_waterGridMs.size();
	if (r.waterGridFrames)
	{
		auto summarize = [](std::vector<float> samples) {
			std::sort(samples.begin(), samples.end());
			return std::array{percentileSorted(samples, 0.50f), percentileSorted(samples, 0.95f),
							  percentileSorted(samples, 0.99f)};
		};
		r.waterGridMs = summarize(m_waterGridMs);
		r.waterGridLockMs = summarize(m_waterGridLockMs);
	}

	// PoolGrow stats describe ACTIVE growth steps only; the frame
	// contribution averages over every measured frame (review round 3).
	// The reported switch is the APPLIED one (consumeViewDistanceSwitch
	// fired), never the merely configured value (review round 5): a switch
	// set up but never reached must not be reported as one.
	r.viewDistanceSwitch = m_appliedViewDistanceSwitch;
	r.poolGrowSteps = static_cast<int>(m_poolGrowMs.size());
	summarizePoolGrowSamples(m_poolGrowMs, r.avgPoolGrow, r.p95PoolGrow, r.maxPoolGrow);
	r.avgPoolGrowFrameMs = r.frames > 0
							   ? static_cast<float>(m_sumPoolGrow / static_cast<double>(r.frames))
							   : 0.f;

	r.backgroundWork = m_backgroundWork;
	r.biomeMapZoom = m_config.biomeMapZoom;
	r.biomeMapSequential = m_config.biomeMapSequential;
	r.terrainGenJobs = m_terrainJobs;
	r.terrainGenTotalMs = static_cast<float>(m_terrainMs);
	r.terrainGenAvgMs = m_terrainJobs > 0 ? static_cast<float>(m_terrainMs / m_terrainJobs) : 0.f;
	r.meshBuildJobs = m_meshJobs;
	r.meshBuildTotalMs = static_cast<float>(m_meshMs);
	r.meshBuildAvgMs = m_meshJobs > 0 ? static_cast<float>(m_meshMs / m_meshJobs) : 0.f;
	r.meshLodJobs = m_lodJobs;
	r.meshLodTotalMs = static_cast<float>(m_lodMs);
	r.meshLodAvgMs = m_lodJobs > 0 ? static_cast<float>(m_lodMs / m_lodJobs) : 0.f;
	r.lightCacheJobs = m_lightCacheJobs;
	r.lightCacheTotalMs = static_cast<float>(m_lightCacheMs);
	r.lightCacheAvgMs = m_lightCacheJobs > 0 ? static_cast<float>(m_lightCacheMs / m_lightCacheJobs) : 0.f;

	r.peakChunks = m_peakChunks;
	r.peakDraw = m_peakDraw;
	r.peakIndirectCommands = m_peakIndirectCommands;
	r.peakPendingLoad = m_peakLoad;
	r.peakPendingGen = m_peakGen;
	r.peakPendingMesh = m_peakMesh;
	r.peakPendingLight = m_peakLight;
	// Report the measurement window only: warmup frames must not pollute the
	// streaming maintenance counters (issue #108 review).
	r.streamStats = subtractStreamingStats(m_streamStatsLatest, m_streamStatsStart);
	{
		// Window sanity: one maintenance dispatch per measured frame (±1 for
		// the boundary frames around the Warmup→Running flip).
		const uint64_t calls = r.streamStats.maintenanceCalls();
		const uint64_t frames = static_cast<uint64_t>(r.frames);
		assert(std::abs(static_cast<long long>(calls) - static_cast<long long>(frames)) <= 1 &&
			   "streaming counter window does not match measured frames");
	}
	r.framesOver16ms = m_over16;
	r.framesOver33ms = m_over33;

	r.viewDistance = m_viewDistance;
	r.windowW = m_windowW;
	r.windowH = m_windowH;
	r.vsync = m_vsync;
	r.multiDrawIndirect = m_multiDrawIndirect;
	r.maxDrawIndirectCount = m_maxDrawIndirectCount;
	r.streamFrontBias = m_streamFrontBias;
	r.presentMode = m_presentMode;
	r.deviceName = m_deviceName;
	r.qualityLabel = m_config.qualityLabel;

	r.gitHash = BuildInfo::gitHash();
	r.gitBranch = BuildInfo::gitBranch();
	r.gitDescribe = BuildInfo::gitDescribe();
	r.revisionLabel = BuildInfo::revisionLabel();
	r.buildUtc = BuildInfo::buildUtc();
	r.gitDirty = BuildInfo::gitDirty();

	r.score = computeScore(r);
	r.grade = gradeForScore(r.score);
	m_report = std::move(r); // per-call workload samples move, not copy
}

std::string Benchmark::formatReportText() const
{
	const BenchmarkReport &r = m_report;
	if (!r.valid)
		return "No benchmark report.";

	std::ostringstream o;
	o << "ft_vox Benchmark Report\n";
	o << "=======================\n";
	o << "Score: " << r.score << " / 10000  Grade: " << r.grade << "\n";
	o << "Revision: " << r.revisionLabel;
	if (r.gitDirty)
		o << " (dirty tree at build)";
	o << "\n";
	o << "  git " << r.gitHash << "  branch " << r.gitBranch << "  describe " << r.gitDescribe
	  << "\n";
	o << "  build UTC " << r.buildUtc << "\n";
	o << "Seed: " << r.seed << "  Duration: " << r.durationSec << "s  Warmup: " << r.warmupSec
	  << "s  Measured: " << r.measuredSec << "s  Frames: " << r.frames << "\n";
	o << "Device: " << r.deviceName << "\n";
	o << "Viewport: " << r.windowW << "x" << r.windowH << "  ViewDist: " << r.viewDistance
	  << "  FrontBias: " << r.streamFrontBias
	  << "  VSync: " << (r.vsync ? "on" : "off")
	  << "  PresentMode: " << r.presentMode << "\n";
	if (r.viewDistanceSwitch > 0)
	{
		o << "  View switch -> " << r.viewDistanceSwitch
		  << " blocks at 25% of measurement\n";
		if (r.poolGrowSteps == 0)
			o << "  No ChunkPool growth observed after the view-distance switch\n";
	}
	o << "CPU windows (warmup excluded; settled candidate after 1s with four empty queues):\n";
	auto printWindow = [&](const char *name, const BenchmarkWindow &w) {
		o << "  " << name << " frames=" << w.frames;
		if (!w.frames)
		{
			o << " unavailable\n";
			return;
		}
		o << " frame_ms_p95=" << w.p95Ms << " frame_ms_p99=" << w.p99Ms
		  << " peaks(chunks/draw/indirect)=" << w.peakChunks << "/" << w.peakDraw << "/" << w.peakIndirect
		  << " peaks(load/gen/mesh/light)=" << w.peakLoad << "/" << w.peakGen << "/" << w.peakMesh << "/" << w.peakLight
		  << " lod_jobs=" << w.lod.count << " lod_worker_ms=" << w.lod.totalMs << "\n";
	};
	if (r.viewDistanceSwitch)
		printWindow("pre-switch", r.beforeSwitch);
	if (!r.viewDistanceSwitch && r.beforeSwitch.frames)
		printWindow("initial", r.beforeSwitch);
	else
	{
		printWindow(r.viewDistanceSwitch ? "transition" : "initial", r.loading);
		printWindow("settled candidate", r.settled);
	}
	if (!r.qualityLabel.empty())
		o << "Quality: " << r.qualityLabel << "\n";
	o << "Indirect: multiDrawIndirect=" << (r.multiDrawIndirect ? "yes" : "no")
	  << "  maxDrawIndirectCount=" << r.maxDrawIndirectCount << "\n";
	{
		// Issue #108: how maintenance frames split across the dispatch paths.
		const uint64_t maintenanceCalls = r.streamStats.zeroWork + r.streamStats.incrementalUpdates +
										  r.streamStats.headingRebuilds + r.streamStats.fullRebuilds;
		const float zeroPct = maintenanceCalls > 0
								  ? 100.f * static_cast<float>(r.streamStats.zeroWork) / static_cast<float>(maintenanceCalls)
								  : 0.f;
		o << "Stream maintenance: zeroWork=" << r.streamStats.zeroWork << " (" << zeroPct << "% of calls)"
		  << "  incremental=" << r.streamStats.incrementalUpdates
		  << "  heading=" << r.streamStats.headingRebuilds
		  << "  full=" << r.streamStats.fullRebuilds
		  << "  queueSorts=" << r.streamStats.queueSorts
		  << "  rowsVisited=" << r.streamStats.footprintRowsVisited
		  << "  enter=" << r.streamStats.enteringCandidates
		  << "  exit=" << r.streamStats.exitingCandidates
		  << "  unloadScans=" << r.streamStats.unloadScans << "\n\n";
	}
	o << "Frame times (ms)\n";
	o << "  avg " << r.avgMs << "  min " << r.minMs << "  max " << r.maxMs << "\n";
	o << "  p50 " << r.p50Ms << "  p95 " << r.p95Ms << "  p99 " << r.p99Ms << "\n";
	o << "  avg FPS " << r.avgFps << "  1% low FPS " << r.onePercentLowFps << "\n";
	o << "  frames >16.7ms: " << r.framesOver16ms << "  >33.3ms: " << r.framesOver33ms << "\n\n";
	o << "CPU scopes (avg ms)\n";
	o << "  Streaming " << r.avgStreaming << "  Visibility " << r.avgVisibility << "\n";
	o << "  Acquire " << r.avgAcquire << "  Record " << r.avgRecord << "  MeshUpload "
	  << r.avgMeshUpload << "\n";
	o << "  Record p50 " << r.p50RecordMs << "  p95 " << r.p95RecordMs << "  p99 "
	  << r.p99RecordMs << "\n";
	if (r.waterGridFrames)
	{
		o << "  Water grid p50 " << r.waterGridMs[0] << "  p95 " << r.waterGridMs[1]
		  << "  p99 " << r.waterGridMs[2] << " ms (n=" << r.waterGridFrames << ")\n";
		o << "  Water grid lock (included) p50 " << r.waterGridLockMs[0]
		  << "  p95 " << r.waterGridLockMs[1] << "  p99 " << r.waterGridLockMs[2] << " ms\n";
	}
	o << "  ImGui " << r.avgImGui << "  Present " << r.avgPresent << "\n";
	if (r.poolGrowSteps > 0)
	{
		// A plain average would dilute the growth cost across every frame;
		// the active-step percentiles are what expose a one-frame hitch.
		o << "  PoolGrow avg " << r.avgPoolGrow << "  p95 " << r.p95PoolGrow << "  max "
		  << r.maxPoolGrow << " ms over " << r.poolGrowSteps
		  << " active steps (frame avg " << r.avgPoolGrowFrameMs << ")\n";
	}
	o << "\n";
	o << "Worker jobs\n";
	o << "  TerrainGen  n=" << r.terrainGenJobs << "  avgMs=" << r.terrainGenAvgMs
	  << "  totalMs=" << r.terrainGenTotalMs << "\n";
	o << "  MeshBuild   n=" << r.meshBuildJobs << "  avgMs=" << r.meshBuildAvgMs
	  << "  totalMs=" << r.meshBuildTotalMs << "\n";
	o << "  MeshLOD     n=" << r.meshLodJobs << "  avgMs=" << r.meshLodAvgMs
	  << "  totalMs=" << r.meshLodTotalMs << "\n";
	o << "  LightCache  n=" << r.lightCacheJobs << "  avgMs=" << r.lightCacheAvgMs
	  << "  totalMs=" << r.lightCacheTotalMs << "\n\n";
	o << "GPU timestamp queries: " << (r.gpuAvailable ? "available" : "unavailable") << "\n";
	if (r.gpuAvailable)
	{
		o << "  samples=" << r.gpuSamples << " avgMs=" << r.gpuAvgMs << "\n";
		if (r.gpuPercentilesAvailable)
			o << "  p95Ms=" << r.gpuP95Ms << " p99Ms=" << r.gpuP99Ms << "\n";
		else
			o << "  p95/p99 unavailable (fewer than 100 GPU samples)\n";
		for (size_t i = 1; i < kGpuPassCount; ++i)
			if (r.gpuPasses[i].count)
				o << "  " << kGpuPassNames[i] << " avgMs="
				  << r.gpuPasses[i].totalMs / r.gpuPasses[i].count << "\n";
		o << "  Delayed graphics-queue intervals; overlapping passes are not additive.\n";
	}
	o << "Biome map: zoom=" << r.biomeMapZoom
	  << " mode=" << (r.biomeMapSequential ? "sequential" : "scheduled")
	  << " (fixed center when enabled)\n";
	for (size_t i = 0; i < r.backgroundWork.size(); ++i)
	{
		const auto &work = r.backgroundWork[i];
		o << "  " << kBackgroundNames[i] << " n=" << work.count
		  << " avgMs=" << (work.count ? work.totalMs / work.count : 0.0)
		  << " totalMs=" << work.totalMs << "\n";
	}
	o << "Peaks: chunks=" << r.peakChunks << " draw=" << r.peakDraw
	  << " indirect.commands.peak=" << r.peakIndirectCommands
	  << " qLoad/Gen/Mesh/Light=" << r.peakPendingLoad << "/" << r.peakPendingGen << "/"
	  << r.peakPendingMesh << "/" << r.peakPendingLight << "\n\n";
    o << "Memory / workload: " << (r.workload.enabled ? "enabled" : "disabled") << "\n";
    if (r.workload.enabled) {
        o << "  Ownership bytes (not process RSS); current / peak at publication boundaries\n";
        for (size_t i=0; i<telemetry::GaugeCount; ++i)
            o << "  " << telemetry::gaugeNames[i] << " current=" << r.workload.current[i] << " peak=" << r.workload.peak[i] << "\n";
        for (size_t i=0; i<telemetry::EventCount; ++i)
            o << "  " << telemetry::eventNames[i] << " total=" << r.workload.events[i]
              << " avgPerFrame=" << (r.frames ? double(r.workload.events[i])/r.frames : 0.) << "\n";
        uint64_t shadow = 0;
        for (size_t i=telemetry::Shadow0; i<=telemetry::Shadow2; ++i) shadow += r.workload.events[i];
        o << "  draws.shadow.total=" << shadow << " avgPerFrame=" << (r.frames ? double(shadow)/r.frames : 0.) << "\n";
        for (size_t f=0; f<telemetry::FamilyCount; ++f) {
            // Mesh stages keep the historical always-printed format; the
            // light-cache family only prints stages it actually emits, so
            // unused mesh-only stages never appear under lightCache.*.
            for (size_t i=0; i<telemetry::StageCount; ++i) {
                if (f != telemetry::MeshFamily && !r.workload.stageCalls[f][i])
                    continue;
                o << "  " << telemetry::familyNames[f] << "." << telemetry::stageNames[i]
                  << " n=" << r.workload.stageCalls[f][i]
                  << " totalMs=" << double(r.workload.stageNs[f][i])/1e6;
                if (r.workload.stageCalls[f][i])
                    o << " avgMs=" << double(r.workload.stageNs[f][i]) / double(r.workload.stageCalls[f][i]) / 1e6;
                if (!r.workload.stageSamplesMs[f][i].empty()) {
                    std::vector<float> sorted = r.workload.stageSamplesMs[f][i];
                    o << " p95Ms=" << percentileSorted(sorted, 0.95f);
                }
                o << "\n";
            }
            // Per-build total: one sample per completed MeshSample of this
            // family (full/LOD mesh build vs light-cache-only build), the
            // sum of its stage-chain segments.
            const std::vector<float> &build = r.workload.totalSamplesMs[f];
            o << "  " << telemetry::familyNames[f] << ".build(sample-sum) n=" << build.size();
            if (!build.empty()) {
                double sum = 0;
                for (float v : build) sum += v;
                std::vector<float> sorted = build;
                o << " avgMs=" << sum / double(build.size())
                  << " p95Ms=" << percentileSorted(sorted, 0.95f);
            }
            o << "\n";
        }
        o << "  mesh.maskCells=" << r.workload.maskCells << " aoVertices=" << r.workload.aoVertices
          << " opaqueVertices=" << r.workload.opaqueVertices << " opaqueIndices=" << r.workload.opaqueIndices
          << " waterVertices=" << r.workload.waterVertices << " waterIndices=" << r.workload.waterIndices << "\n";
    }
	o << "Score: 45% avgFPS@60 + 15% headroom + 30% 1%low@60 + 10% stability;\n";
	o << "       -15% max penalty for fraction of frames >33ms.\n";
	return o.str();
}

namespace
{
bool ensureDir(const std::string &path)
{
	if (path.empty())
		return true;
#if defined(_WIN32)
	return _mkdir(path.c_str()) == 0 || errno == EEXIST;
#else
	return mkdir(path.c_str(), 0755) == 0 || errno == EEXIST;
#endif
}

std::string sanitizeFilenameToken(std::string s)
{
	for (char &c : s)
	{
		if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' ||
			c == '_')
			continue;
		c = '_';
	}
	return s;
}
} // namespace

std::string Benchmark::saveReportToFile(const std::string &directory) const
{
	m_lastSavedPath.clear();
	m_lastSaveError.clear();
	if (!m_report.valid)
	{
		m_lastSaveError = "benchmark report is not valid";
		return {};
	}

	std::string dir = directory;
	if (dir.empty())
		dir = "benchmarks";

	if (!ensureDir(dir))
	{
		m_lastSaveError = "failed to create directory '" + dir + "': " + std::strerror(errno);
		return {};
	}

	// Filename: bench_YYYYMMDD_HHMMSS_<hash>_s<seed>_sc<score>.txt
	std::time_t now = std::time(nullptr);
	std::tm tmUtc{};
#if defined(_WIN32)
	gmtime_s(&tmUtc, &now);
#else
	gmtime_r(&now, &tmUtc);
#endif
	char timeBuf[32];
	std::snprintf(timeBuf, sizeof(timeBuf), "%04d%02d%02d_%02d%02d%02d", tmUtc.tm_year + 1900,
				  tmUtc.tm_mon + 1, tmUtc.tm_mday, tmUtc.tm_hour, tmUtc.tm_min, tmUtc.tm_sec);

	const std::string rev = sanitizeFilenameToken(m_report.revisionLabel);
	char name[256];
	std::snprintf(name, sizeof(name), "bench_%s_%s_s%d_sc%d.txt", timeBuf, rev.c_str(),
				  m_report.seed, m_report.score);

	const std::string path = dir + "/" + name;
	std::ofstream out(path, std::ios::out | std::ios::trunc);
	if (!out)
	{
		m_lastSaveError = "failed to open '" + path + "' for writing: " + std::strerror(errno);
		return {};
	}

	out << formatReportText();
	out.flush();
	const bool writeFailed = out.fail();
	out.close();
	if (writeFailed || out.fail())
	{
		m_lastSaveError = "failed to write/close '" + path + "': " + std::strerror(errno);
		return {};
	}

	m_lastSavedPath = path;
	return path;
}
