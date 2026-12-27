#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <cassert>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <initializer_list>
#include <mutex>
#include <utility>
#include <vector>

// Independent of the CPU/GPU profilers. Gauges describe ownership; events
// describe a capture interval. No worker-owned vector is read by the sampler.
namespace telemetry {
enum Gauge : size_t {
    VoxelBytes, ShellBytes, ShellCapacity, OpaqueVertexBytes, OpaqueVertexCapacity,
    OpaqueIndexBytes, OpaqueIndexCapacity, WaterVertexBytes, WaterVertexCapacity,
    WaterIndexBytes, WaterIndexCapacity, ColumnBytes, OccupancyBytes,
    GpuOpaqueVertex, GpuOpaqueIndex, GpuWaterVertex, GpuWaterIndex,
    RetiredBytes, RetiredBuffers, PoolCapacity, PoolAcquired, PoolFree,
    ActiveChunks, DeferredChunks, StagingUsed, CpuMeshCapacity, GpuLiveBytes,
    VoxelPoolCapacity, VoxelPoolActive, VoxelPoolFree, VoxelPoolCapacityBytes,
    BorderPoolCapacity, BorderPoolActive, BorderPoolFree, BorderPoolCapacityBytes,
    MeshPoolCapacity, MeshPoolActive, MeshPoolFree, MeshPoolCapacityBytes,
    LightPoolCapacity, LightPoolActive, LightPoolFree, LightPoolCapacityBytes,
    ArenaPages, ArenaFreeBytes, ArenaHighWater, GaugeCount
};
inline constexpr const char* gaugeNames[] = {
    "voxel.bytes", "shell.sizeBytes", "shell.capacityBytes",
    "cpu.opaque.vertex.sizeBytes", "cpu.opaque.vertex.capacityBytes",
    "cpu.opaque.index.sizeBytes", "cpu.opaque.index.capacityBytes",
    "cpu.water.vertex.sizeBytes", "cpu.water.vertex.capacityBytes",
    "cpu.water.index.sizeBytes", "cpu.water.index.capacityBytes",
    "column.bytes", "occupancy.bytes", "gpu.opaque.vertex.bytes",
    "gpu.opaque.index.bytes", "gpu.water.vertex.bytes", "gpu.water.index.bytes",
    "gpu.retired.bytes", "gpu.retired.buffers", "pool.capacity", "pool.acquired",
    "pool.free", "chunks.active", "chunks.deferred", "staging.slice.bytes",
    "cpu.mesh.capacityBytes", "gpu.live.bytes",
    "voxel.pool.capacity", "voxel.pool.active", "voxel.pool.free",
    "voxel.pool.capacityBytes", "border.pool.capacity", "border.pool.active",
    "border.pool.free", "border.pool.capacityBytes",
    "mesh.pool.capacity", "mesh.pool.active", "mesh.pool.free",
    "mesh.pool.capacityBytes",
    "light.pool.capacity", "light.pool.active", "light.pool.free",
    "light.pool.capacityBytes",
    "arena.pages", "arena.freeBytes",
    "arena.highWaterBytes"
};
enum Event : size_t {
    AllocCreated, AllocDestroyed, PoolRejected, UploadChunks, UploadVertexBytes,
    UploadIndexBytes, UploadDeferred, StagingFailures, OpaqueDraws, WaterDraws,
    Shadow0, Shadow1, Shadow2, VoxelPoolGrow, BorderPoolGrow, MeshPoolGrow,
    ArenaBinds, ArenaGrow, WaterHistoryCopies,
    ShadowCandidates0, ShadowCandidates1, ShadowCandidates2, EventCount
};
inline constexpr const char* eventNames[] = {
    "mesh.allocations.created", "mesh.allocations.destroyed", "pool.rejected",
    "upload.chunks", "upload.vertexBytes", "upload.indexBytes", "upload.deferred",
    "staging.failures", "draws.opaque", "draws.water", "draws.shadow.0",
    "draws.shadow.1", "draws.shadow.2", "voxel.pool.growEvents",
    "border.pool.growEvents", "mesh.pool.growEvents", "arena.binds",
    "arena.growEvents", "water.historyCopies",
    "shadow.commandCandidates.0", "shadow.commandCandidates.1", "shadow.commandCandidates.2"
};
enum Stage : size_t { Skylight, Blocklight, Occupancy, FacesGreedyAO, Lod, HaloFill, HaloCapture, StageCount };
inline constexpr const char* stageNames[] = {"skylight", "blocklight", "occupancy", "facesGreedyAO", "LOD", "haloFill", "haloCapture"};
// Sample families (issue #173 review): a real full/LOD mesh build reports
// under "mesh.*"; an entity light-cache-only build (no geometry) reports
// under "lightCache.*". Both share the stage-chain timing mechanics, but a
// family never publishes into the other's gauges or per-build totals.
enum Family : size_t { MeshFamily, LightCacheFamily, FamilyCount };
inline constexpr const char* familyNames[] = {"mesh", "lightCache"};

// Capture-local gauges describe transient state sampled during a capture
// window (staging slice usage; end-of-frame chunk-manager samples; the
// VoxelPool active/free split). Unlike ownership gauges they are NOT
// carried across a beginCapture() boundary: a warmup high-water mark must
// not become a measurement peak. Gauges default to persistent ownership;
// classify one here only if its value is meaningless outside the currently
// running capture. Note VoxelPoolCapacity/VoxelPoolCapacityBytes stay
// persistent: retained backing memory really exists at the boundary.
inline constexpr bool isCaptureLocalGauge(Gauge g) {
    switch (g) {
    case StagingUsed:
    case ActiveChunks:
    case DeferredChunks:
    case VoxelPoolActive:
    case VoxelPoolFree:
    case BorderPoolActive:
    case BorderPoolFree:
    case MeshPoolActive:
    case MeshPoolFree:
    case LightPoolActive:
    case LightPoolFree:
        return true;
    default:
        return false;
    }
}
struct Snapshot {
    bool enabled{false};
    std::array<uint64_t, GaugeCount> current{}, peak{};
    std::array<uint64_t, EventCount> events{};
    std::array<std::array<uint64_t, StageCount>, FamilyCount> stageNs{}, stageCalls{};
    // Per-call durations (ms) retained alongside the stage totals: one entry
    // per completed stage segment (MeshSample::next / StageSample scope), so
    // the benchmark can report avg + p95 per stage. Same capture lifetime as
    // the totals: cleared by beginCapture(), merged under the registry mutex.
    std::array<std::array<std::vector<float>, StageCount>, FamilyCount> stageSamplesMs{};
    // One sample per completed MeshSample (a finished full or LOD mesh build
    // for MeshFamily, an entity light-cache-only build for LightCacheFamily):
    // the sum of that sample's stage-chain segments in ms.
    std::array<std::vector<float>, FamilyCount> totalSamplesMs{};
    uint64_t maskCells{}, aoVertices{}, opaqueVertices{}, opaqueIndices{}, waterVertices{}, waterIndices{};
};
class Registry {
public:
    const bool enabled = [] { const char* e = std::getenv("FT_VOX_TELEMETRY"); return !e || std::strcmp(e, "0") != 0; }();
    void replace(Gauge g, uint64_t before, uint64_t after) {
        if (!enabled || g >= GaugeCount) return;
        std::lock_guard lock(mutex);
        replaceGaugeLocked(g, before, after);
        if (isGpuComponentGauge(g))
            recomputeGpuLiveLocked();
    }
    void set(Gauge g, uint64_t value) {
        if (!enabled || g >= GaugeCount) return;
        std::lock_guard lock(mutex);
        data.current[g] = value;
        data.peak[g] = std::max(data.peak[g], value);
        if (isGpuComponentGauge(g))
            recomputeGpuLiveLocked();
    }
    // Batch gauge publication (review §4.8): one mutex acquisition for a
    // whole frame's worth of gauges instead of one per set() call — the
    // main thread no longer contends with worker mesh-sample commits ~27
    // times per frame. Same semantics as set() for each entry.
    void setBatch(std::initializer_list<std::pair<Gauge, uint64_t>> values) {
        if (!enabled) return;
        std::lock_guard lock(mutex);
        bool touchedGpu = false;
        for (const auto &[g, v] : values) {
            if (g >= GaugeCount) continue;
            data.current[g] = v;
            data.peak[g] = std::max(data.peak[g], v);
            if (isGpuComponentGauge(g))
                touchedGpu = true;
        }
        if (touchedGpu)
            recomputeGpuLiveLocked();
    }
    template<size_t N> void replaceCpu(const std::array<uint64_t, N>& before, const std::array<uint64_t, N>& after) {
        if (!enabled) return;
        std::lock_guard lock(mutex);
        const size_t limit = std::min<size_t>(N, GaugeCount);
        bool touchedGpu = false;
        for (size_t i = 0; i < limit; ++i) {
            const Gauge g = static_cast<Gauge>(i);
            replaceGaugeLocked(g, before[i], after[i]);
            if (isGpuComponentGauge(g))
                touchedGpu = true;
        }
        if (touchedGpu)
            recomputeGpuLiveLocked();
        // CpuMeshCapacity is NOT derived here anymore (issue #104): mesh
        // build buffers no longer live on Chunks, so the engine publishes
        // it (with the cpu.opaque/water.* gauges) from MeshResultPoolStats.
    }
    void add(Event e, uint64_t n = 1) {
        if (!enabled || e >= EventCount) return;
        std::lock_guard lock(mutex);
        data.events[e] += n;
    }
    // Epoch-tagged event publication (issue #480): drops events originating
    // from a prior capture epoch so capture boundaries never misattribute work.
    void addForEpoch(uint64_t tag, Event e, uint64_t n = 1) {
        if (!enabled || e >= EventCount) return;
        std::lock_guard lock(mutex);
        if (tag != epoch) return;
        data.events[e] += n;
    }
    // Only the main thread resets events. Worker batches and epoch-tagged
    // events carry an epoch; untagged add() serializes on mutex with reset.
    void beginCapture() {
        std::lock_guard lock(mutex);
        ++epoch;
        const auto previousCurrent = data.current;
        data = {};
        // Ownership gauges describe state that still exists at the capture
        // boundary: carry the value over and rebase the peak to it, so the
        // world built during warmup is not under-reported. Capture-local
        // gauges start at zero so warmup high-water marks (staging slice
        // usage, chunk-manager frame samples) cannot leak into measurement.
        for (size_t i = 0; i < GaugeCount; ++i) {
            if (!isCaptureLocalGauge(static_cast<Gauge>(i)))
                data.current[i] = data.peak[i] = previousCurrent[i];
        }
    }
    uint64_t captureEpoch() {
        if (!enabled) return 0;
        std::lock_guard lock(mutex);
        return epoch;
    }
    void worker(uint64_t tag, const Snapshot& s) {
        if (!enabled) return;
        std::lock_guard lock(mutex);
        if (tag != epoch) return;
        for (size_t f=0; f<FamilyCount; ++f) {
            for (size_t i=0; i<StageCount; ++i) {
                data.stageNs[f][i] += s.stageNs[f][i]; data.stageCalls[f][i] += s.stageCalls[f][i];
                data.stageSamplesMs[f][i].insert(data.stageSamplesMs[f][i].end(),
                                                  s.stageSamplesMs[f][i].begin(), s.stageSamplesMs[f][i].end());
            }
            data.totalSamplesMs[f].insert(data.totalSamplesMs[f].end(),
                                          s.totalSamplesMs[f].begin(), s.totalSamplesMs[f].end());
        }
        data.maskCells += s.maskCells; data.aoVertices += s.aoVertices;
        data.opaqueVertices += s.opaqueVertices; data.opaqueIndices += s.opaqueIndices;
        data.waterVertices += s.waterVertices; data.waterIndices += s.waterIndices;
    }
    // Terminal read for a measurement window (benchmark finalize): totals and
    // gauges are copied, per-call samples are moved out so the registry does
    // not keep multi-megabyte duration buffers after the report is built.
    Snapshot snapshot() {
        std::lock_guard lock(mutex);
        Snapshot s = std::move(data);
        s.enabled = enabled;
        return s;
    }
    // Non-destructive live view for the developer UI (issue #179): copies the
    // current gauges, peaks, event totals and per-stage cumulative totals
    // without touching data, peaks, samples, or the capture epoch, so a UI
    // panel can read at its own refresh rate while a benchmark capture is
    // running without consuming or resetting anything snapshot() would
    // report. The copy cost is bounded (fixed arrays, no per-call sample
    // vectors); call at UI refresh rate (5-10 Hz), not per rendered frame.
    struct LiveSnapshot {
        bool enabled{false};
        std::array<uint64_t, GaugeCount> current{}, peak{};
        std::array<uint64_t, EventCount> events{};
        std::array<std::array<uint64_t, StageCount>, FamilyCount> stageNs{}, stageCalls{};
    };
    LiveSnapshot sampleLive() {
        LiveSnapshot s;
        if (!enabled) return s;
        std::lock_guard lock(mutex);
        s.enabled = true;
        s.current = data.current;
        s.peak = data.peak;
        s.stageNs = data.stageNs;
        s.stageCalls = data.stageCalls;
        s.events = data.events;
        return s;
    }
private:
    static bool isGpuComponentGauge(Gauge g) {
        return g >= GpuOpaqueVertex && g <= GpuWaterIndex;
    }
    void replaceGaugeLocked(Gauge g, uint64_t before, uint64_t after) {
        // Runtime underflow clamp (issue #480): never wrap unsigned subtraction
        // in Release even if a caller passes before > current.
        const uint64_t base = (data.current[g] >= before) ? (data.current[g] - before) : 0;
        data.current[g] = base + after;
        data.peak[g] = std::max(data.peak[g], data.current[g]);
    }
    void recomputeGpuLiveLocked() {
        data.current[GpuLiveBytes] = data.current[GpuOpaqueVertex] + data.current[GpuOpaqueIndex]
            + data.current[GpuWaterVertex] + data.current[GpuWaterIndex];
        data.peak[GpuLiveBytes] = std::max(data.peak[GpuLiveBytes], data.current[GpuLiveBytes]);
    }
    std::mutex mutex;
    Snapshot data{};
    uint64_t epoch{1};
};
inline Registry& registry() { static Registry r; return r; }

// A few clock reads per build, one mutex acquisition on completion. Face/AO
// counts are local; no clock or atomic operation in the inner voxel loops.
// Each completed stage segment pushes one ms duration into
// data.stageSamplesMs[family]; the destructor pushes one chain-sum ms sample
// into data.totalSamplesMs[family], giving one per-build total per completed
// sample. The family selects the gauge namespace: mesh stages stay exclusive
// to real mesh builds (issue #173 review).
class MeshSample {
    using Clock = std::chrono::steady_clock;
    uint64_t tag = registry().captureEpoch();
    Stage stage;
    Family family;
    Clock::time_point start{};
public:
    Snapshot data{};
    explicit MeshSample(Stage s, Family f = MeshFamily) : stage(s), family(f) { if (tag) start = Clock::now(); }
    void next(Stage s) {
        if (!tag) return;
        auto now = Clock::now();
        const uint64_t ns = uint64_t(
            std::chrono::duration_cast<std::chrono::nanoseconds>(now-start).count());
        data.stageNs[family][stage] += ns;
        data.stageSamplesMs[family][stage].push_back(float(double(ns) / 1e6));
        ++data.stageCalls[family][stage]; start = now; stage = s;
    }
    ~MeshSample() {
        if (!tag) return;
        next(stage);
        uint64_t chainNs = 0;
        for (size_t i=0; i<StageCount; ++i) chainNs += data.stageNs[family][i];
        data.totalSamplesMs[family].push_back(float(double(chainNs) / 1e6));
        registry().worker(tag, data);
    }
};

// Single-stage scope for timed work that sits outside MeshSample's
// sequential phase chain (e.g. the occupancy prepass in Chunk::buildMesh,
// which runs before the Skylight/Blocklight/FacesGreedyAO phases and may
// end in an early return). The family selects the gauge namespace, matching
// the build the scope belongs to. One clock-read pair and one worker() merge
// per scope; zero cost when telemetry is disabled.
class StageSample {
    using Clock = std::chrono::steady_clock;
    uint64_t tag = registry().captureEpoch();
    Stage stage;
    Family family;
    Clock::time_point start{};
public:
    explicit StageSample(Stage s, Family f = MeshFamily) : stage(s), family(f) { if (tag) start = Clock::now(); }
    ~StageSample() {
        if (!tag) return;
        Snapshot s{};
        const uint64_t ns = uint64_t(
            std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - start).count());
        s.stageNs[family][stage] = ns;
        s.stageSamplesMs[family][stage].push_back(float(double(ns) / 1e6));
        s.stageCalls[family][stage] = 1;
        registry().worker(tag, s);
    }
};
} // namespace telemetry
