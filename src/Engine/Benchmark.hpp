#pragma once

#include <Core/WorkloadTelemetry.hpp>
#include <Camera/Camera.hpp>
#include <Engine/GpuProfile.hpp>
#include <Chunk/StreamHelpers.hpp>

#include <cstddef>
#include <cstdint>
#include <algorithm>
#include <string>
#include <vector>
#include <array>

enum class BenchmarkPhase
{
	Idle,
	Reloading,
	Warmup,
	Running,
	Done
};

struct BenchmarkConfig
{
	int seed{42};
	float durationSec{60.f};
	float warmupSec{3.f};
	int pathOrbits{2};
	float pathRadius{160.f};
	float pathHeight{48.f}; // above surface Y at center
	bool forceVsyncOff{false};
	float biomeMapZoom{0.f}; // >0 opens a fixed-center map during the benchmark
	bool biomeMapSequential{false}; // control measurement of the previous path
	std::string qualityLabel; // graphics preset name ("low"/"medium"/"high"/"cinematic"); empty = unset
	/// >0: partway through the measurement the engine switches maxRenderDistance
	/// to this value (from the starting view distance) so the run exercises the
	/// incremental ChunkPool growth and reports its PoolGrow cost.
	int viewDistanceSwitch{0};
};

struct BenchmarkWorkTiming
{
	uint64_t count{0};
	double totalMs{0};
};

/// Queue-wait buckets tracked as background work (must match
/// kBackgroundNames in Benchmark.cpp). LightCacheQueue is the entity
/// light-cache dispatch wait (issue #173 review).
inline constexpr size_t kBackgroundWorkCount = 4;

struct BenchmarkWindow
{
	size_t frames{0};
	float p95Ms{0.f}, p99Ms{0.f};
	size_t peakChunks{0}, peakDraw{0}, peakIndirect{0};
	size_t peakLoad{0}, peakGen{0}, peakMesh{0}, peakLight{0};
	BenchmarkWorkTiming lod{};
};

struct BenchmarkReport
{
	BenchmarkWindow beforeSwitch{}, loading{}, settled{};
	telemetry::Snapshot workload{};
	bool valid{false};
	bool gpuAvailable{false}, gpuPercentilesAvailable{false};
	uint64_t gpuSamples{0};
	float gpuAvgMs{0.f}, gpuP95Ms{0.f}, gpuP99Ms{0.f};
	std::array<BenchmarkWorkTiming, kGpuPassCount> gpuPasses{};
	std::array<BenchmarkWorkTiming, kBackgroundWorkCount> backgroundWork{};
	float biomeMapZoom{0.f};
	bool biomeMapSequential{false};

	int seed{0};
	float durationSec{0.f};
	float warmupSec{0.f};
	float measuredSec{0.f};
	int frames{0};

	float avgMs{0.f};
	float minMs{0.f};
	float maxMs{0.f};
	float p50Ms{0.f};
	float p95Ms{0.f};
	float p99Ms{0.f};
	float p1LowMs{0.f}; // ~99th percentile frame time (slow frames)
	float avgFps{0.f};
	float onePercentLowFps{0.f};

	float avgStreaming{0.f};
	float avgAcquire{0.f};
	float avgRecord{0.f};
	float p50RecordMs{0.f};
	float p95RecordMs{0.f};
	float p99RecordMs{0.f};
	// Collection includes its nested lock-acquire scope, so never sum the two.
	std::array<float, 3> waterGridMs{}, waterGridLockMs{};
	size_t waterGridFrames{0};
	float avgImGui{0.f};
	float avgPresent{0.f};
	float avgVisibility{0.f};
	float avgMeshUpload{0.f};

	// Incremental ChunkPool growth (PoolGrow profiler scope). Stats are over
	// ACTIVE steps only — frames without growth contribute nothing — so
	// avg/p95/max describe the real cost of one growth operation; the frame
	// contribution is the mean cost over every measured frame. Zero steps
	// means the run never grew the pool.
	float avgPoolGrow{0.f};
	float p95PoolGrow{0.f};
	float maxPoolGrow{0.f};
	float avgPoolGrowFrameMs{0.f};
	int poolGrowSteps{0};

	uint64_t terrainGenJobs{0};
	float terrainGenTotalMs{0.f};
	float terrainGenAvgMs{0.f};
	uint64_t meshBuildJobs{0};
	float meshBuildTotalMs{0.f};
	float meshBuildAvgMs{0.f};
	uint64_t meshLodJobs{0};
	float meshLodTotalMs{0.f};
	float meshLodAvgMs{0.f};
	uint64_t lightCacheJobs{0}; // entity light-cache-only jobs (issue #172)
	float lightCacheTotalMs{0.f};
	float lightCacheAvgMs{0.f};

	size_t peakChunks{0};
	size_t peakDraw{0};
	size_t peakIndirectCommands{0};
	size_t peakPendingLoad{0};
	size_t peakPendingGen{0};
	size_t peakPendingMesh{0};
	size_t peakPendingLight{0}; // entity light-cache dispatch queue peak

	StreamingMaintenanceStats streamStats{};

	int framesOver16ms{0};
	int framesOver33ms{0};

	int viewDistance{0};
	/// >0 only if the scripted switch was actually consumed/applied by the
	/// engine during the measurement; 0 when absent, never fired, or the run
	/// ended before the switch point.
	int viewDistanceSwitch{0};
	int windowW{0};
	int windowH{0};
	bool vsync{false};
	bool multiDrawIndirect{false};
	uint32_t maxDrawIndirectCount{0};
	float streamFrontBias{0.f};
	std::string presentMode;
	std::string deviceName;
	std::string qualityLabel; // preset active during the run (issue #138 per-tier tracing)

	/// Build-time code identity (git hash, dirty flag, branch, build UTC).
	std::string gitHash;
	std::string gitBranch;
	std::string gitDescribe;
	std::string revisionLabel; // short hash + optional '*'
	std::string buildUtc;
	bool gitDirty{false};

	int score{0}; // 0–10000
	char grade{'F'};
};

/// Percentile (0..1) of an ASCENDING-SORTED sample vector — nearest-index
/// rule, no interpolation. Header-level so Benchmark::finalize and the
/// benchmark telemetry test (test_gpu_profile) pin the same rule.
inline float percentileOfSorted(std::vector<float> &sorted, float p01)
{
	if (sorted.empty())
		return 0.f;
	const float p = std::clamp(p01, 0.f, 1.f);
	const size_t n = sorted.size();
	if (p <= 0.f)
		return sorted.front();
	if (p >= 1.f)
		return sorted.back();
	const size_t i = static_cast<size_t>(p * static_cast<float>(n - 1));
	return sorted[i];
}

/// Avg / p95 / max over the ACTIVE pool-growth samples (frames without
/// growth are excluded by the sampler before they get here, so the stats
/// describe the real cost of one growth step). Pure — unit-tested.
inline void summarizePoolGrowSamples(const std::vector<float> &samples,
									 float &outAvg, float &outP95, float &outMax)
{
	outAvg = outP95 = outMax = 0.f;
	if (samples.empty())
		return;
	double sum = 0.0;
	for (float v : samples)
		sum += v;
	outAvg = static_cast<float>(sum / static_cast<double>(samples.size()));
	outMax = *std::max_element(samples.begin(), samples.end());
	std::vector<float> sorted = samples;
	std::sort(sorted.begin(), sorted.end());
	outP95 = percentileOfSorted(sorted, 0.95f);
}

/// One measured frame, named fields (review §4.8). Replaces the 23
/// positional parameters of the old sampleFrame: adjacent floats could be
/// swapped without any compiler diagnostic. Designated initializers at the
/// call sites make each value's role explicit.
struct BenchmarkFrameSample
{
	float frameMs{0.f};
	float scopeStreaming{0.f};
	float scopeAcquire{0.f};
	float scopeRecord{0.f};
	float scopeWaterGrid{0.f};
	float scopeWaterGridLock{0.f};
	float scopeImGui{0.f};
	float scopePresent{0.f};
	float scopeVisibility{0.f};
	float scopeMeshUpload{0.f};
	float scopePoolGrow{0.f};
	size_t chunks{0};
	size_t drawCount{0};
	size_t pendingLoad{0};
	size_t pendingGen{0};
	size_t pendingMesh{0};
	size_t pendingLight{0};
	uint64_t terrainJobs{0};
	float terrainMs{0.f};
	uint64_t meshJobs{0};
	float meshMs{0.f};
	uint64_t lodJobs{0};
	float lodMs{0.f};
	uint64_t lightCacheJobs{0};
	float lightCacheMs{0.f};
};

/// Scripted orbit benchmark: reload world, fly path, aggregate metrics, score.
class Benchmark
{
public:
	BenchmarkConfig &config() { return m_config; }
	const BenchmarkConfig &config() const { return m_config; }

	BenchmarkPhase phase() const { return m_phase; }
	bool isActive() const
	{
		return m_phase == BenchmarkPhase::Reloading || m_phase == BenchmarkPhase::Warmup ||
			   m_phase == BenchmarkPhase::Running;
	}
	bool locksInput() const
	{
		return m_phase == BenchmarkPhase::Warmup || m_phase == BenchmarkPhase::Running;
	}
	bool showReport() const { return m_showReport; }
	void setShowReport(bool v) { m_showReport = v; }

	const BenchmarkReport &report() const { return m_report; }

	/// Request start (Engine will reload on Reloading phase).
	void requestStart();
	void cancel();

	/// Called by Engine after reloadWorld succeeds.
	void onWorldReady(const glm::vec3 &surfaceCenter);

	/// Drive camera along path; advance timers. Call every frame while active (after reload).
	void tick(double dt, Camera &camera);

	/// After profiler endFrame: record sample if in Running (post-warmup).
	/// Named fields (review §4.8): the old 23 positional parameters — mostly
	/// adjacent floats — compiled silently when two were swapped.
	void sampleFrame(const BenchmarkFrameSample &sample);

	/// Queue waits and completed map latency from the frame's profiler snapshot.
	void sampleBackgroundWork(const char *name, uint64_t count, double totalMs);
	/// Per-frame indirect command demand (all passes); tracks the peak.
	void sampleIndirectCommands(size_t commands)
	{
		if (m_phase == BenchmarkPhase::Running)
		{
			m_peakIndirectCommands = std::max(m_peakIndirectCommands, commands);
			auto &peak = activeWindow().peakIndirect;
			peak = std::max(peak, commands);
		}
	}
	/// Zero outside measurement; tags exclude delayed warmup/previous-run results.
	uint64_t gpuCaptureTag() const { return m_phase == BenchmarkPhase::Running ? m_gpuTag : 0; }
	void sampleGpu(const GpuFrameSample &sample);
	/// Progress 0–1 over warmup+duration total wall time for UI bar (full run).
	float totalProgress() const;
	/// Progress 0–1 of measurement only (warmup excluded).
	float measureProgress() const;
	float elapsedSec() const { return m_elapsed; }
	float remainingMeasureSec() const;

	/// Build multi-line text for clipboard / file.
	std::string formatReportText() const;

	/// Write summary next to the executable (or cwd). Returns path on success, empty on failure.
	std::string saveReportToFile(const std::string &directory = {}) const;

	/// Path of the last successful save (empty if never saved or last save failed).
	const std::string &lastSavedPath() const { return m_lastSavedPath; }
	/// Diagnostic message from the last failed saveReportToFile() call.
	const std::string &lastSaveError() const { return m_lastSaveError; }

private:
	void finalize();
	void applyCamera(Camera &camera, float t01) const;
	static float percentileSorted(std::vector<float> &sorted, float p01);
	static int computeScore(const BenchmarkReport &r);
	static char gradeForScore(int score);

	BenchmarkConfig m_config{};
	BenchmarkPhase m_phase{BenchmarkPhase::Idle};
	bool m_showReport{false};

	float m_elapsed{0.f}; // wall time since world ready
	glm::vec3 m_center{0.f};
	float m_surfaceY{80.f};

	// Saved VSync to restore after run
	bool m_hadForceVsync{false};
	bool m_prevVsync{true};
	bool m_vsyncRestorePending{false};

public:
	// Engine applies VSync toggle via these
	bool consumeForceVsyncOff(bool &outPrev) 
	{
		if (!m_hadForceVsync)
			return false;
		m_hadForceVsync = false;
		outPrev = m_prevVsync;
		return true;
	}
	void setPrevVsync(bool v) { m_prevVsync = v; }
	bool needsVsyncRestore() const { return m_vsyncRestorePending; }
	bool prevVsync() const { return m_prevVsync; }
	void clearVsyncRestore() { m_vsyncRestorePending = false; }

private:
	std::array<BenchmarkWorkTiming, kBackgroundWorkCount> m_backgroundWork{};
	uint64_t m_gpuTag{0}, m_lastGpuSerial{0};
	std::vector<float> m_gpuFrames;
	std::array<BenchmarkWorkTiming, kGpuPassCount> m_gpuPasses{};
	std::vector<float> m_frameMs;
	BenchmarkWindow m_beforeSwitch{}, m_loading{}, m_settled{};
	float m_quietSince{-1.f};
	bool m_settledStarted{false};
	BenchmarkWindow &activeWindow()
	{
		if (m_config.viewDistanceSwitch > 0 && !m_viewSwitchFired)
			return m_beforeSwitch;
		return m_settledStarted ? m_settled : m_loading;
	}
	std::vector<float> m_recordMs;
	std::vector<float> m_waterGridMs, m_waterGridLockMs;
	double m_sumStreaming{0}, m_sumAcquire{0}, m_sumRecord{0}, m_sumImGui{0}, m_sumPresent{0};
	double m_sumVisibility{0}, m_sumMeshUpload{0};
	/// PoolGrow samples of frames that actually grew the pool (zero-cost
	/// frames excluded — see summarizePoolGrowSamples) plus the raw sum over
	/// all measured frames for the per-frame contribution average.
	std::vector<float> m_poolGrowMs;
	double m_sumPoolGrow{0.0};

	uint64_t m_terrainJobs{0};
	double m_terrainMs{0};
	uint64_t m_meshJobs{0};
	double m_meshMs{0};
	uint64_t m_lodJobs{0};
	double m_lodMs{0};
	uint64_t m_lightCacheJobs{0};
	double m_lightCacheMs{0};

	size_t m_peakChunks{0}, m_peakDraw{0}, m_peakLoad{0}, m_peakGen{0}, m_peakMesh{0}, m_peakLight{0};
	size_t m_peakIndirectCommands{0};
	int m_over16{0}, m_over33{0};
	StreamingMaintenanceStats m_streamStats{};
	StreamingMaintenanceStats m_streamStatsStart{};
	StreamingMaintenanceStats m_streamStatsLatest{};
	bool m_streamStatsStarted{false};
	bool m_streamWindowStartPending{false};
	bool m_viewSwitchFired{false};
	/// Target of the scripted switch actually handed to Engine.
	/// 0 means the configured switch never fired during this run.
	int m_appliedViewDistanceSwitch{0};

	// Settings snapshotted at start of measurement
	int m_viewDistance{0};
	int m_windowW{0}, m_windowH{0};
	bool m_vsync{false};
	bool m_multiDrawIndirect{false};
	uint32_t m_maxDrawIndirectCount{0};
	float m_streamFrontBias{0.f};
	std::string m_presentMode;
	std::string m_deviceName;

public:
	void setSettingsSnapshot(int viewDist, int w, int h, bool vsync,
							 const char *presentMode, const char *device,
							 bool multiDrawIndirect = false,
							 uint32_t maxDrawIndirectCount = 0,
							 float streamFrontBias = 0.f);
	/// Latest streaming maintenance counters, sampled by the engine each frame
	/// and published in the report (issue #108).
	void setStreamingMaintenanceStats(const StreamingMaintenanceStats &s) { m_streamStats = s; }

	/// Streaming-counter measurement window (issue #108 review): the engine
	/// calls beginStreamingMeasurement exactly once when the benchmark leaves
	/// warmup (before that frame's tickStreaming), keeps calling
	/// sampleStreamingStats after each measured frame's streaming tick, and
	/// finalize reports latest - start — warmup work stays out of the report.
	void beginStreamingMeasurement(const StreamingMaintenanceStats &s)
	{
		m_streamStatsStart = s;
		m_streamStatsLatest = s;
		m_streamStatsStarted = true;
	}
	void sampleStreamingStats(const StreamingMaintenanceStats &s)
	{
		if (m_streamStatsStarted)
			m_streamStatsLatest = s;
	}
	/// True exactly once, on the frame where Warmup flipped to Running. The
	/// engine must snapshot the streaming counters before that frame's
	/// tickStreaming so the window opens on a known boundary.
	bool consumeStreamingWindowStart()
	{
		const bool v = m_streamWindowStartPending;
		m_streamWindowStartPending = false;
		return v;
	}
	/// One-shot view-distance switch (config.viewDistanceSwitch > 0): fires
	/// true once 25% into the measurement, handing the target view distance
	/// to the engine so the rest of the run exercises incremental pool
	/// growth (PoolGrow). Reset by requestStart. The moment this returns
	/// true is the benchmark's point of truth that the switch happened —
	/// the report is built from m_appliedViewDistanceSwitch, never from the
	/// configured value, so a switch that was set up but never fired (run
	/// too short, cancelled) is not reported as one.
	bool consumeViewDistanceSwitch(int &outViewDistance)
	{
		if (m_phase != BenchmarkPhase::Running || m_config.viewDistanceSwitch <= 0 || m_viewSwitchFired)
			return false;
		if (measureProgress() < 0.25f)
			return false;
		m_viewSwitchFired = true;
		outViewDistance = m_config.viewDistanceSwitch;
		m_appliedViewDistanceSwitch = outViewDistance;
		return true;
	}
	void markForceVsync(bool prevVsync)
	{
		m_hadForceVsync = true;
		m_prevVsync = prevVsync;
		m_vsyncRestorePending = true;
	}

private:
	BenchmarkReport m_report{};
	mutable std::string m_lastSavedPath;
	mutable std::string m_lastSaveError;
};
