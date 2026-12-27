#include <World/WorldPersistence.hpp>

#include <Chunk/TerrainGenerator.hpp>
#include <Items/ItemEntitySystem.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <limits>
#include <stdexcept>
#include <utility>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace
{
using Clock = std::chrono::steady_clock;

bool identityRegistryAllowsSolo(const std::filesystem::path &registry, const worldsave::WorldMeta &meta)
{
	std::vector<uint8_t> bytes;
	const auto status = worldsave::readFileInto(registry, bytes, worldsave::kEmptyIdentityRegistryBytes);
	if (status == worldsave::SaveStatus::NotFound)
		return true;
	if (status != worldsave::SaveStatus::Ok)
		return false;
	worldsave::ByteReader reader(bytes.data(), bytes.size());
	worldsave::IdentityRegistryHeader header;
	return worldsave::readIdentityRegistryHeader(bytes, reader, header) &&
		!header.checkpointRequired && !header.roleRevision &&
		header.seed == meta.seed && header.generatorVersion == meta.generatorVersion;
}

double elapsedMs(Clock::time_point from)
{
	return std::chrono::duration<double, std::milli>(Clock::now() - from).count();
}

std::string statusName(worldsave::SaveStatus status)
{
	switch (status)
	{
	case worldsave::SaveStatus::Ok: return "ok";
	case worldsave::SaveStatus::NotFound: return "not found";
	case worldsave::SaveStatus::BadMagic: return "bad magic";
	case worldsave::SaveStatus::UnsupportedVersion: return "unsupported version";
	case worldsave::SaveStatus::Corrupt: return "corrupt";
	case worldsave::SaveStatus::CoordinateMismatch: return "coordinate mismatch";
	case worldsave::SaveStatus::IoError: return "I/O error";
	}
	return "unknown";
}

// World-block origin of a chunk coordinate. TerrainGenerator takes block
// origins, save requests carry chunk coordinates. Saturates: the generator
// clamps extreme origins itself.
int chunkOriginBlock(int32_t chunkCoord)
{
	return static_cast<int>(std::clamp<int64_t>(int64_t{chunkCoord} * CHUNK_SIZE,
	                                            std::numeric_limits<int>::min(),
	                                            std::numeric_limits<int>::max()));
}

// Thrown by processJob when the revision check finds the job superseded
// mid-flight; unwinds before any file system mutation happened.
struct StaleJobException {};

// ChunkEdit is a plain aggregate (no operator==); both vectors are kept in
// ascending localIndex order by every producer, so a zip compare is exact.
// Base values are not compared: they are not part of the saved content.
bool sameEditList(const std::vector<worldsave::ChunkEdit> &a,
                  const std::vector<worldsave::ChunkEdit> &b)
{
	if (a.size() != b.size())
		return false;
	for (size_t i = 0; i < a.size(); ++i)
		if (a[i].localIndex != b[i].localIndex || a[i].blockType != b[i].blockType)
			return false;
	return true;
}

// Last write wins for the block. A voxel's base never changes, so a known one
// is kept; two known bases that disagree cannot both be right, so neither is
// trusted and the save worker generates the chunk instead.
void overlayEdit(std::unordered_map<uint32_t, worldsave::ChunkEdit> &edits,
                 const worldsave::ChunkEdit &edit)
{
	constexpr int16_t kUnknown = worldsave::ChunkEdit::kUnknownBase;
	const auto [it, added] = edits.try_emplace(edit.localIndex, edit);
	if (added)
		return;
	worldsave::ChunkEdit &kept = it->second;
	kept.blockType = edit.blockType;
	if (kept.baseType == kUnknown)
		kept.baseType = edit.baseType;
	else if (edit.baseType != kUnknown && edit.baseType != kept.baseType)
		kept.baseType = kUnknown;
}

// Merge a captured DELTA into the coordinate's desired state (issue #180
// review round 5): base entries win first, delta entries overwrite, the
// result is canonical (ascending localIndex, unique). Sizes are small (a
// chunk's edit count); an ordered merge of two sorted vectors would be a
// later optimization if profiling ever demands it.
void mergeEdits(std::vector<worldsave::ChunkEdit> &base,
                const std::vector<worldsave::ChunkEdit> &delta)
{
	std::unordered_map<uint32_t, worldsave::ChunkEdit> merged;
	merged.reserve(base.size() + delta.size());
	for (const worldsave::ChunkEdit &edit : base)
		overlayEdit(merged, edit);
	for (const worldsave::ChunkEdit &edit : delta)
		overlayEdit(merged, edit);
	base.clear();
	base.reserve(merged.size());
	for (const auto &[localIndex, edit] : merged)
		base.push_back(edit);
	std::sort(base.begin(), base.end(),
	          [](const worldsave::ChunkEdit &a, const worldsave::ChunkEdit &b)
	          { return a.localIndex < b.localIndex; });
}

// Canonical capture order: ascending localIndex with duplicates collapsing to
// the LAST value (true last-write-wins, issue #180 review - a stable_sort
// followed by keep-first would preserve a stale value).
std::vector<worldsave::ChunkEdit> collapseAndSort(const std::vector<worldsave::ChunkEdit> &edits)
{
	std::vector<worldsave::ChunkEdit> collapsed;
	mergeEdits(collapsed, edits);
	return collapsed;
}

#ifdef _WIN32
// Debugging nicety only: name the I/O thread so stacks are readable.
void nameCurrentThread(const char *name)
{
#pragma pack(push, 2)
	struct
	{
		ULONG dwType;
		LPCWSTR szName;
		ULONG dwThreadId;
		ULONG dwFlags;
	} info{};
#pragma pack(pop)
	info.dwType = 0x1000;
	info.szName = nullptr;
	WCHAR wide[64];
	if (MultiByteToWideChar(CP_UTF8, 0, name, -1, wide, 64) > 0)
	{
		info.szName = wide;
		// Raise 0x406D1388 = thread-name-attachment exception; MSVC debuggers
		// and Windows 10+ SetThreadDescription semantics.
		__try
		{
			RaiseException(0x406D1388, 0, sizeof(info) / sizeof(ULONG),
			               reinterpret_cast<const ULONG_PTR *>(&info));
		}
		__except (EXCEPTION_CONTINUE_EXECUTION)
		{
		}
	}
}
#else
void nameCurrentThread(const char *) {}
#endif
} // namespace

// Dirty means "the desired revision is not yet confirmed durable": pending
// work, a failed attempt, or desiredRevision > durableRevision. Comparing only
// desired vs durable content is unsafe across rejected A->B->A captures while
// B is still in flight (issue #477).
bool WorldPersistence::ChunkPersistenceState::dirty() const
{
	if (pending || failed)
		return true;
	return desiredRevision > durableRevision;
}

// ---------------------------------------------------------------------------
// SaveService
// ---------------------------------------------------------------------------

SaveService::SaveService(std::filesystem::path chunksDir, int seed)
	: m_chunksDir(std::move(chunksDir)), m_seed(seed)
{
	m_worker = std::jthread([this](std::stop_token stop) {
		nameCurrentThread("ft-vox-save-io");
		workerLoop(std::move(stop));
	});
}

SaveService::~SaveService()
{
	shutdown();
}

uint64_t SaveService::coordKey(int32_t chunkX, int32_t chunkZ)
{
	return (static_cast<uint64_t>(static_cast<uint32_t>(chunkX)) << 32) |
	       static_cast<uint64_t>(static_cast<uint32_t>(chunkZ));
}

void SaveService::setCompletionCallback(CompletionCallback callback)
{
	std::lock_guard<std::mutex> lock(m_mutex);
	m_completion = std::move(callback);
}

void SaveService::setWriteTmpFnForTests(WriteTmpFn fn)
{
	std::lock_guard<std::mutex> lock(m_mutex);
	m_writeTmp = std::move(fn);
}

void SaveService::setSerializeFnForTests(SerializeFn fn)
{
	std::lock_guard<std::mutex> lock(m_mutex);
	m_serialize = std::move(fn);
}

void SaveService::setBeforeCommitFnForTests(BeforeCommitFn fn)
{
	std::lock_guard<std::mutex> lock(m_mutex);
	m_beforeCommit = std::move(fn);
}

bool SaveService::enqueue(ChunkSaveRequest &&request)
{
	if (request.revision == 0)
		return false; // revisions are owned by WorldPersistence and start at 1

	std::lock_guard<std::mutex> lock(m_mutex);
	if (m_shuttingDown)
		return false;

	const uint64_t key = coordKey(request.chunkX, request.chunkZ);

	// Commit gate (issue #180 review round 3): the coordinate's rename/
	// delete is in flight outside the mutex. Refuse with Busy and NO
	// bookkeeping (no ticket, no latestRevision, no queue entry) exactly
	// like the queue-bound case - a ticket created here could never be
	// resolved before the flush barrier sampled it, recreating the
	// revision-barrier deadlock in ticket form. The caller keeps the state
	// dirty and retries.
	if (m_committingCoords.count(key) != 0)
	{
		++m_rejectedBusyCommitGate;
		return false;
	}

	// Per-coordinate coalescing (issue #180 review): a newer capture REPLACES
	// the queued payload in place, so one coordinate is at most one pending
	// job and the bound below counts distinct chunks - the main thread is
	// never blocked waiting for disk I/O.
	const auto existing = m_pendingByCoord.find(key);
	if (existing == m_pendingByCoord.end() && m_pendingByCoord.size() >= kMaxPendingCoords)
	{
		++m_rejectedBusyQueueFull;
		return false; // Busy: caller keeps the state dirty and retries later.
	}
		              // Ticket/revision bookkeeping MUST NOT happen for a
		              // rejected request: the flush barrier waits for
		              // accepted tickets only, and a rejected ticket would
		              // never resolve -> deadlock.

	// In-place replacement resolves the replaced request's ticket as
	// SUPERSEDED (issue #180 review round 2): it will never be popped, and a
	// flush waiting on it must not block forever. The new ticket becomes the
	// only pending one for this coordinate.
	const bool replaced = existing != m_pendingByCoord.end();
	if (replaced)
	{
		resolveTicketLocked(existing->second.barrierTicket);
		++m_superseded;
	}

	request.barrierTicket = m_nextBarrierTicket++;
	m_lastAcceptedTicket = request.barrierTicket;
	m_unfinishedTickets.insert(request.barrierTicket);
	m_latestRevision[key] = request.revision;

	if (replaced)
	{
		existing->second = std::move(request);
		return true;
	}

	m_pendingByCoord.emplace(key, std::move(request));
	m_order.push_back(key);
	++m_enqueued;
	m_queueDepthPeak = std::max(m_queueDepthPeak, m_pendingByCoord.size());
	m_queueCv.notify_one();
	return true;
}

bool SaveService::flush()
{
	std::unique_lock<std::mutex> lock(m_mutex);
	if (m_shuttingDown)
		return false;
	// Ticket barrier (issue #180 review round 2): completion order is NOT
	// revision order under per-coordinate coalescing (a replaced revision is
	// never finished), so the barrier tracks ACCEPTANCE tickets: wait until
	// no ticket <= the sampled target remains. The ordered set makes the
	// predicate O(1).
	const uint64_t target = m_lastAcceptedTicket;
	const uint64_t failuresBeforeBarrier = m_failureCheckpoint;
	m_doneCv.wait(lock, [&] {
		return m_shuttingDown || m_unfinishedTickets.empty() ||
		       *m_unfinishedTickets.begin() > target;
	});
	if (m_shuttingDown)
		return false;
	// Failure accounting per barrier range: the baseline is the checkpoint of
	// the last OBSERVED flush (not the counter at call time), so a failure
	// that completed after the previous flush but before this call is
	// reported by THIS flush. The checkpoint advances only once observed.
	const bool ok = m_failureCount == failuresBeforeBarrier;
	m_failureCheckpoint = m_failureCount;
	return ok;
}

void SaveService::shutdown()
{
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		if (m_shuttingDown)
		{
			// Already stopped (or stopping): just make sure a concurrent
			// first-time caller's join below is skipped via joinable().
		}
		else
		{
			m_shuttingDown = true;
			m_pendingByCoord.clear();
			m_order.clear();
			m_latestRevision.clear();
			m_unfinishedTickets.clear();
			m_queueCv.notify_all();
			m_doneCv.notify_all();
		}
	}
	if (m_worker.joinable())
	{
		m_worker.request_stop();
		m_worker.join();
	}
}

SaveService::Stats SaveService::stats() const
{
	std::lock_guard<std::mutex> lock(m_mutex);
	Stats s;
	s.enqueued = m_enqueued;
	s.completed = m_completed;
	s.superseded = m_superseded;
	s.failed = m_failed;
	s.deleted = m_deleted;
	s.bytesWritten = m_bytesWritten;
	s.baseRegenerations = m_baseRegenerations;
	s.queueDepth = m_pendingByCoord.size();
	s.queueDepthPeak = m_queueDepthPeak;
	s.rejectedBusyQueueFull = m_rejectedBusyQueueFull;
	s.rejectedBusyCommitGate = m_rejectedBusyCommitGate;
	const uint64_t processed = m_completed + m_deleted;
	s.avgSerializeMs = processed ? m_serializeTotalMs / static_cast<double>(processed) : 0.0;
	s.maxSerializeMs = m_serializeMaxMs;
	s.avgWriteMs = processed ? m_writeTotalMs / static_cast<double>(processed) : 0.0;
	s.maxWriteMs = m_writeMaxMs;
	s.lastError = m_lastError;
	return s;
}

void SaveService::workerLoop(std::stop_token stop)
{
	// Defensive wake-up: a raw jthread destruction path requests stop without
	// notifying the condition_variable - the stop callback covers it.
	const std::stop_callback<std::function<void()>> onStop(
		stop, [this] { m_queueCv.notify_all(); });

	for (;;)
	{
		Job job;
		{
			std::unique_lock<std::mutex> lock(m_mutex);
			m_queueCv.wait(lock, [&] { return stop.stop_requested() || !m_order.empty(); });
			if (stop.stop_requested())
			{
				// Shutdown discards pending work by contract (flush() first
				// for durability).
				m_pendingByCoord.clear();
				m_order.clear();
				m_latestRevision.clear();
				m_unfinishedTickets.clear();
				m_doneCv.notify_all();
				return;
			}
			// The FIFO holds coordinates; the payload lives in the coalescing
			// map and is always the newest one captured for that coordinate.
			const uint64_t key = m_order.front();
			m_order.pop_front();
			const auto it = m_pendingByCoord.find(key);
			if (it == m_pendingByCoord.end())
				continue; // defensive: cannot happen (one slot per coordinate)
			job.request = std::move(it->second);
			m_pendingByCoord.erase(it);
		}

		processJob(job);

		// The ticket is resolved for EVERY outcome (written, deleted,
		// superseded, failed): it represents "this accepted enqueue is no
		// longer pending in the service".
		{
			std::lock_guard<std::mutex> lock(m_mutex);
			resolveTicketLocked(job.request.barrierTicket);
		}
		m_doneCv.notify_all();
	}
}

void SaveService::resolveTicketLocked(uint64_t ticket)
{
	m_unfinishedTickets.erase(ticket);
	m_doneCv.notify_all();
}

void SaveService::processJob(Job &job)
{
	const int32_t chunkX = job.request.chunkX;
	const int32_t chunkZ = job.request.chunkZ;
	const uint64_t revision = job.request.revision;
	const uint64_t key = coordKey(chunkX, chunkZ);

	bool ok = false;
	bool stale = false;
	bool deleted = false;
	bool regenerated = false;
	std::string error;
	std::vector<worldsave::ChunkEdit> overrides;
	double serializeMs = 0.0;
	double writeMs = 0.0;

	// Test seams are copied out and invoked WITHOUT the service mutex so a
	// test can block the worker while the main thread enqueues.
	SerializeFn serialize;
	WriteTmpFn writeTmp;
	BeforeCommitFn beforeCommit;
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		serialize = m_serialize;
		writeTmp = m_writeTmp;
		beforeCommit = m_beforeCommit;
	}

	try
	{
		// (1) Keep the edits that differ from the generated terrain. The
		// chunk recorded the base value of most edits (issue #598); if one is
		// unknown (edited before generation finished, or read from an older
		// save and never re-applied), generate the chunk again rather than
		// guess. The payload is immutable, so the source chunk was free to
		// recycle the moment it was captured. The serialize step is
		// injectable for tests.
		const Clock::time_point t0 = Clock::now();
		if (serialize)
			overrides = serialize(chunkX, chunkZ, job.request.currentValues);
		else if (auto known = worldsave::diffEditsAgainstKnownBases(job.request.currentValues))
			overrides = std::move(*known);
		else
		{
			regenerated = true;
			auto base = TerrainGenerator::getThreadLocal(m_seed).generateChunk(
				chunkOriginBlock(chunkX), chunkOriginBlock(chunkZ));
			if (base.voxels.size() < static_cast<size_t>(CHUNK_VOLUME))
				throw std::runtime_error("regenerated base has wrong voxel count");
			static_assert(sizeof(Voxel) == 1, "diff walks the voxel bytes as u8");
			overrides = worldsave::diffEditsAgainstBase(
				reinterpret_cast<const uint8_t *>(base.voxels.data()), job.request.currentValues);
		}
		serializeMs = elapsedMs(t0);

		// (2) Optimistic stale check before ANY file system work: a job
		// superseded while its base was regenerating is dropped without
		// spending a tmp write. This check is NOT the authority - step (4)
		// re-checks atomically with the commit.
		{
			std::lock_guard<std::mutex> lock(m_mutex);
			const auto it = m_latestRevision.find(key);
			stale = it != m_latestRevision.end() && it->second != revision;
		}
		if (stale)
			throw StaleJobException{};

		// (3) Build the payload on disk but OUTSIDE the service mutex: the
		// tmp sidecar is transient and never authoritative.
		const Clock::time_point t1 = Clock::now();
		std::filesystem::path tmpPath;
		bool haveTmp = false;
		if (!overrides.empty())
		{
			const worldsave::SaveStatus st =
				writeTmp ? writeTmp(m_chunksDir, chunkX, chunkZ, overrides, tmpPath)
			             : worldsave::writeChunkFileTmp(m_chunksDir, chunkX, chunkZ, overrides,
			                                            tmpPath);
			if (st != worldsave::SaveStatus::Ok)
			{
				ok = false;
				error = "writeChunkFileTmp failed (" + statusName(st) + ")";
			}
			else
			{
				haveTmp = true;
			}
		}

		// (4) Authoritative commit, ATOMIC with the revision check
		// (issue #180 review round 2) WITHOUT holding the mutex during the
		// filesystem mutation (issue #180 review round 3): the check+mark
		// runs under the mutex, the rename/delete runs outside it, and
		// enqueue() refuses marked coordinates - so no newer revision can
		// slip between the check and the mutation, and enqueue() is never
		// blocked by disk I/O. Invariant: only the coordinate's
		// latestRevision may modify its authoritative file. Applies to BOTH
		// commits: a delete (empty diff) is as authoritative as a rename.
		if (haveTmp || overrides.empty())
		{
			if (beforeCommit)
				beforeCommit(chunkX, chunkZ, revision);
			bool marked = false;
			{
				std::lock_guard<std::mutex> lock(m_mutex);
				const auto it = m_latestRevision.find(key);
				stale = it != m_latestRevision.end() && it->second != revision;
				if (!stale)
				{
					m_committingCoords.insert(key);
					marked = true;
				}
			}
			if (marked)
			{
				// Scope guard: the coordinate is un-marked on every path,
				// including exceptions from the filesystem layer.
				struct CommitGateGuard
				{
					SaveService *service;
					uint64_t key;
					~CommitGateGuard()
					{
						std::lock_guard<std::mutex> lock(service->m_mutex);
						service->m_committingCoords.erase(key);
					}
				} gate{this, key};

				if (overrides.empty())
				{
					deleted = true;
					const worldsave::SaveStatus st =
						worldsave::removeChunkFile(m_chunksDir, chunkX, chunkZ);
					// removeChunkFile is Ok for both "removed" and "was
					// already absent" (idempotent delete).
					ok = (st == worldsave::SaveStatus::Ok);
					if (!ok)
						error = "removeChunkFile failed (" + statusName(st) + ")";
				}
				else
				{
					const worldsave::SaveStatus st = worldsave::commitChunkFile(tmpPath);
					ok = (st == worldsave::SaveStatus::Ok);
					if (ok)
						haveTmp = false; // renamed over the final file
					else
						error = "commitChunkFile failed (" + statusName(st) + ")";
				}
			}
		}
		if (stale && haveTmp)
		{
			// A stale job's tmp sidecar is garbage: it must never linger.
			std::error_code removeEc;
			std::filesystem::remove(tmpPath, removeEc);
			haveTmp = false;
		}
		writeMs = elapsedMs(t1);
	}
	catch (const StaleJobException &)
	{
		stale = true;
	}
	catch (const std::exception &e)
	{
		ok = false;
		error = std::string("serialize exception: ") + e.what();
	}

	// (4) Commit accounting under the mutex (failure bookkeeping is atomic
	// with the revision progress flush() waits on), then run the completion
	// callback WITHOUT holding the service mutex (it locks the persistence
	// state; no lock-order cycle). Stale jobs are neither a completion nor a
	// failure: the newer revision owns the coordinate and reports for it.
	CompletionCallback completion;
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		m_baseRegenerations += regenerated ? 1 : 0;
		if (stale)
		{
			++m_superseded;
		}
		else if (ok)
		{
			if (deleted)
				++m_deleted;
			else
			{
				++m_completed;
				// Format geometry from the single definition in WorldSave.hpp
				// (review §4.3: no duplicated magic numbers).
				m_bytesWritten += worldsave::kChunkHeaderBytes +
				                  worldsave::kChunkRecordBytes * static_cast<uint64_t>(overrides.size());
			}
			m_serializeTotalMs += serializeMs;
			m_serializeMaxMs = std::max(m_serializeMaxMs, serializeMs);
			m_writeTotalMs += writeMs;
			m_writeMaxMs = std::max(m_writeMaxMs, writeMs);
		}
		else
		{
			++m_failed;
			++m_failureCount;
			m_lastError = "chunk (" + std::to_string(chunkX) + ", " + std::to_string(chunkZ) +
			              "): " + error;
		}
		completion = m_completion;
	}
	if (!stale && completion)
	{
		if (deleted)
		{
			static const std::vector<worldsave::ChunkEdit> kEmpty;
			completion(chunkX, chunkZ, revision, ok, kEmpty, error);
		}
		else
		{
			completion(chunkX, chunkZ, revision, ok, overrides, error);
		}
	}
}

// ---------------------------------------------------------------------------
// WorldPersistence
// ---------------------------------------------------------------------------

WorldPersistence::~WorldPersistence()
{
	shutdown();
}

uint64_t WorldPersistence::coordKey(int32_t chunkX, int32_t chunkZ)
{
	return (static_cast<uint64_t>(static_cast<uint32_t>(chunkX)) << 32) |
	       static_cast<uint64_t>(static_cast<uint32_t>(chunkZ));
}

bool WorldPersistence::isValidWorldName(std::string_view name)
{
	if (name.empty() || name == "." || name == ".." || name.find("..") != std::string_view::npos)
		return false;
	if (name.back() == '.' || name.back() == ' ')
		return false;
	constexpr std::string_view kForbidden = "/\\:*?\"<>|";
	for (const unsigned char uc : name)
	{
		if (uc < 0x20u || uc == 0x7Fu)
			return false;
		if (kForbidden.find(static_cast<char>(uc)) != std::string_view::npos)
			return false;
	}
	// Reject Windows reserved device names (case-insensitive, bare or with extension).
	std::string_view stem = name;
	if (const size_t dot = stem.find('.'); dot != std::string_view::npos)
		stem = stem.substr(0, dot);
	std::string upper;
	upper.reserve(stem.size());
	for (const char c : stem)
		upper.push_back((c >= 'a' && c <= 'z') ? static_cast<char>(c - ('a' - 'A')) : c);
	if (upper == "CON" || upper == "PRN" || upper == "AUX" || upper == "NUL")
		return false;
	if (upper.size() == 4 && (upper.starts_with("COM") || upper.starts_with("LPT")) &&
		upper[3] >= '1' && upper[3] <= '9')
		return false;
	return true;
}

void WorldPersistence::recordError(const std::string &error) const
{
	std::lock_guard<std::mutex> lock(m_indexMutex);
	recordErrorLocked(error);
}

void WorldPersistence::recordErrorLocked(const std::string &error) const
{
	if (!m_errorLog.empty())
		m_errorLog += "\n";
	m_errorLog += error;
	// Bounded log: keep the tail so a long session cannot grow it forever.
	constexpr size_t kMaxErrorLogBytes = 8192;
	if (m_errorLog.size() > kMaxErrorLogBytes)
		m_errorLog.erase(0, m_errorLog.size() - kMaxErrorLogBytes);
}

const std::vector<worldsave::ChunkEdit> &
WorldPersistence::applicableLocked(const ChunkPersistenceState &state) const
{
	// A capture this session makes `desired` authoritative (an override
	// superset is always safe to re-apply); before the first capture the
	// durable baseline loaded from disk is what a reload applies.
	return state.desiredRevision != 0 ? state.desired : state.durable;
}

bool WorldPersistence::worldExists(const std::filesystem::path &savesRoot, const std::string &name)
{
	if (!isValidWorldName(name))
		return false;
	std::error_code ec;
	return std::filesystem::exists(savesRoot / name / "world.meta", ec) && !ec;
}

bool WorldPersistence::peekStoredSeed(const std::filesystem::path &savesRoot,
                                      const std::string &name, int &outSeed, std::string &error)
{
	if (!isValidWorldName(name))
	{
		error = "invalid world name";
		return false;
	}
	worldsave::WorldMeta meta;
	const worldsave::SaveStatus st =
		worldsave::readWorldMeta(savesRoot / name / "world.meta", meta);
	switch (st)
	{
	case worldsave::SaveStatus::Ok:
		outSeed = meta.seed;
		return true;
	case worldsave::SaveStatus::NotFound:
		error = "world '" + name + "' not found";
		break;
	case worldsave::SaveStatus::BadMagic:
		error = "world '" + name + "' has a corrupt world.meta (bad magic)";
		break;
	case worldsave::SaveStatus::UnsupportedVersion:
		error = "world '" + name + "' uses unsupported format version " +
		        std::to_string(meta.formatVersion);
		break;
	default:
		error = "world '" + name + "' world.meta unreadable (" + statusName(st) + ")";
		break;
	}
	return false;
}

WorldPersistence::OpenInfo WorldPersistence::openOrCreate(const std::filesystem::path &savesRoot,
                                                          const std::string &name,
                                                          int currentSeed,
                                                          uint32_t currentGeneratorVersion,
                                                          bool dedicatedServer, bool existingOnly)
{
	// A prior open keeps its service alive until shutdown; reopening on top
	// would leak a running worker.
	shutdown();

	OpenInfo info;
	if (!isValidWorldName(name))
	{
		info.error = "invalid world name (must be non-empty and free of path separators)";
		return info;
	}

	const std::filesystem::path worldDir = savesRoot / name;
	const std::filesystem::path metaPath = worldDir / "world.meta";
	const std::filesystem::path chunksDir = worldDir / "chunks";

	worldsave::WorldMeta meta;
	const worldsave::SaveStatus read = worldsave::readWorldMeta(metaPath, meta);
	if (read == worldsave::SaveStatus::Ok)
	{
		info.created = false;
		info.storedFormatVersion = meta.formatVersion;
		info.seed = meta.seed;
		if (meta.generatorVersion != currentGeneratorVersion)
		{
			info.error = "generator version mismatch: world '" + name + "' was generated with version " +
			             std::to_string(meta.generatorVersion) + ", this build provides version " +
			             std::to_string(currentGeneratorVersion) +
			             " (no migration available in save format v1)";
			return info;
		}
		if (meta.seed != currentSeed)
		{
			info.error = "seed mismatch: world '" + name + "' has seed " +
			             std::to_string(meta.seed) + ", requested seed " +
			             std::to_string(currentSeed) + " (opening never overwrites identity)";
			return info;
		}
	}
	else if (read == worldsave::SaveStatus::NotFound)
	{
		if (existingOnly)
		{
			info.error = "world '" + name + "' no longer exists";
			return info;
		}
		info.created = true;
		// Publish identity before making chunks/, so a failed metadata
		// write can leave a native creation reservation empty and retryable.
		std::error_code ec;
		std::filesystem::create_directories(worldDir, ec);
		if (ec)
		{
			info.error = "failed to create world directories: " + ec.message();
			return info;
		}
		meta = worldsave::WorldMeta{worldsave::kWorldSaveFormatVersion, currentSeed,
		                            currentGeneratorVersion};
		if (worldsave::writeWorldMeta(metaPath, meta) != worldsave::SaveStatus::Ok)
		{
			info.error = "failed to write " + metaPath.string();
			return info;
		}
		std::filesystem::create_directories(chunksDir, ec);
		if (ec)
		{
			info.error = "failed to create chunk directory: " + ec.message();
			return info;
		}
		info.storedFormatVersion = meta.formatVersion;
		info.seed = meta.seed;
	}
	else
	{
		// BadMagic / UnsupportedVersion / Corrupt / IoError: identity is
		// unreadable, refuse to touch anything.
		info.storedFormatVersion = meta.formatVersion;
		info.seed = meta.seed;
		if (read == worldsave::SaveStatus::BadMagic)
			info.error = "world '" + name + "' has a corrupt world.meta (bad magic)";
		else if (read == worldsave::SaveStatus::UnsupportedVersion)
			info.error = "world '" + name + "' uses unsupported format version " +
			             std::to_string(meta.formatVersion) + " (this build supports up to " +
			             std::to_string(worldsave::kWorldSaveFormatVersion) + ")";
		else
			info.error = "world '" + name + "' world.meta unreadable (" + statusName(read) + ")";
		return info;
	}

	// Stabilization PR5b (Phase 3): checkpoint recovery selects the
	// authoritative durable baseline BEFORE the live scan. Legacy mode (no
	// checkpoints) keeps the historical behavior byte-for-byte. A recovered
	// generation re-seeds the live working set so the next commit snapshots
	// exactly the recovered state + this session's edits — never pre-crash
	// uncommitted leftovers (ADR §2.4/§2.6). Unrecoverable corruption refuses
	// the open explicitly; it is NEVER silently mixed with the live set.
	m_lastCommit.reset();
	m_checkpoints = std::make_unique<worldsave::CheckpointStore>(worldDir);
	std::string checkpointNote;
	const auto checkpointStatus = m_checkpoints->recover(checkpointNote);
	if (checkpointStatus == worldsave::CheckpointStore::RecoveryStatus::Unrecoverable)
	{
		info.error = "world '" + name + "' " + checkpointNote;
		return info;
	}
	const bool checkpointMode =
		checkpointStatus == worldsave::CheckpointStore::RecoveryStatus::Recovered;
	if (!dedicatedServer && (m_checkpoints->publishedMultiplayerWorldId() ||
							 !identityRegistryAllowsSolo(worldDir / worldsave::kIdentityFile, meta)))
	{
		info.error = "world '" + name + "' requires the dedicated server persistence path";
		return info;
	}
	// Clean the live working set only after checking persistence mode.
	if (worldsave::cleanTempFiles(chunksDir) != worldsave::SaveStatus::Ok)
	{
		info.error = "world '" + name + "' chunk directory could not be cleaned (I/O error)";
		return info;
	}
	if (dedicatedServer && !checkpointMode)
	{
		// Migration may start from missing legacy files, but a corrupt legacy
		// file must never become an authoritative empty server checkpoint.
		const auto validLegacy = [&]<class State>(const char *file, auto decode, State &state, size_t maxBytes) {
			std::vector<uint8_t> bytes;
			const auto status = worldsave::readFileInto(worldDir / file, bytes, maxBytes);
			if (status == worldsave::SaveStatus::NotFound ||
				(status == worldsave::SaveStatus::Ok &&
				 decode(bytes.data(), bytes.size(), state) == worldsave::SaveStatus::Ok))
				return true;
			info.error = "world '" + name + "' corrupt or unreadable legacy " + file;
			return false;
		};
		worldsave::PlayerPersistState player;
		worldsave::InventoryPersistState inventory;
		worldsave::ItemsPersistState items;
		if (!validLegacy("player.state", worldsave::decodePlayerState, player, worldsave::kPlayerStateBytes) ||
			!validLegacy("inventory.state", worldsave::decodeInventoryState, inventory,
						 worldsave::kInventoryStateBytes) ||
			!validLegacy("items.state", worldsave::decodeItemsState, items,
						 worldsave::kItemsStateHeaderBytes +
							items::ItemEntitySettings::capacity * worldsave::kItemEntityRecordBytes))
			return info;
	}
	std::vector<worldsave::CheckpointChunk> recoveredChunks = m_checkpoints->takeRecoveredChunks();
	if (checkpointMode)
	{
		if (!reseedLiveFromCheckpoint(recoveredChunks, worldDir, chunksDir, checkpointNote))
		{
			info.error = "world '" + name + "' checkpoint recovery failed: " + checkpointNote;
			return info;
		}
		// Best-effort orphan/retention cleanup at open (ADR §2.4/§2.8): never
		// invalidates the recovered generation. After a fallback to
		// manifest.prev, the newer generation may be committed data behind a
		// damaged manifest, and the host may still refuse this open. Keep it
		// until the next successful commit.
		std::string cleanupNote;
		if (!m_checkpoints->recoveredFromPrevious())
			m_checkpoints->cleanup(cleanupNote);
		if (!cleanupNote.empty())
		{
			if (!checkpointNote.empty())
				checkpointNote += "; ";
			checkpointNote += cleanupNote;
		}
	}

	// Load every chunk file as the DURABLE baseline of the per-coordinate
	// state machine. A file that fails to read is loudly reported and
	// SKIPPED (procedural fallback for that chunk); a directory SCAN error
	// (permission denied, path is a file, ...) refuses the open instead - an
	// I/O error must never be misread as "no overrides saved". In checkpoint
	// mode the baseline is the recovered generation's chunk set, which
	// recover() already read and validated as a whole.
	if (checkpointMode)
	{
		std::lock_guard<std::mutex> lock(m_indexMutex);
		m_states.clear();
		m_errorLog.clear();
		for (worldsave::CheckpointChunk &chunk : recoveredChunks)
		{
			ChunkPersistenceState state;
			state.chunkX = chunk.chunkX;
			state.chunkZ = chunk.chunkZ;
			state.durable = std::move(chunk.edits);
			m_states.emplace(coordKey(chunk.chunkX, chunk.chunkZ), std::move(state));
		}
	}
	else
	{
		const worldsave::ScanResult scan = worldsave::scanChunkFiles(chunksDir);
		if (scan.status != worldsave::SaveStatus::Ok)
		{
			info.error = "world '" + name + "' chunk directory is not readable (I/O error); "
			             "refusing to open rather than treating saves as absent";
			return info;
		}
		std::lock_guard<std::mutex> lock(m_indexMutex);
		m_states.clear();
		m_errorLog.clear();
		for (const std::filesystem::path &path : scan.files)
		{
			int32_t cx = 0;
			int32_t cz = 0;
			(void)worldsave::parseChunkFileName(path.filename().string(), cx, cz);
			std::vector<worldsave::ChunkEdit> edits;
			const worldsave::SaveStatus st = worldsave::readChunkFile(path, cx, cz, edits);
			if (st == worldsave::SaveStatus::Ok)
			{
				ChunkPersistenceState state;
				state.chunkX = cx;
				state.chunkZ = cz;
				state.durable = std::move(edits);
				m_states.emplace(coordKey(cx, cz), std::move(state));
			}
			else
			{
				if (dedicatedServer)
				{
					info.error = "world '" + name + "' chunk file " + path.filename().string() +
								 " failed validation (" + statusName(st) + ")";
					return info;
				}
				const std::string message = "chunk file " + path.filename().string() +
				                            " failed to load (" + statusName(st) +
				                            "); using procedural fallback for that chunk";
				recordErrorLocked(message);
			}
		}
	}

	m_worldDir = worldDir;
	m_chunksDir = chunksDir;
	m_name = name;
	m_seed = currentSeed;
	// Recovery notes (manifest.prev fallback / best-effort shim warnings)
	// are recorded AFTER the baseline scan cleared the error log.
	if (!checkpointNote.empty())
		recordError("checkpoint recovery: " + checkpointNote);
	m_service = std::make_unique<SaveService>(chunksDir, currentSeed);
	// Completion handling (issue #180 review): a completion only commits when
	// its revision is still the coordinate's desired one. A job superseded
	// in flight by a newer capture can never overwrite the newer state in
	// memory. Called from the worker thread.
	m_service->setCompletionCallback(
		[this](int32_t cx, int32_t cz, uint64_t revision, bool ok,
		       const std::vector<worldsave::ChunkEdit> &finalOverrides, const std::string &error) {
			std::lock_guard<std::mutex> lock(m_indexMutex);
			const auto key = coordKey(cx, cz);
			const auto it = m_states.find(key);
			if (it == m_states.end())
				return;
			ChunkPersistenceState &state = it->second;
			// Record what actually reached disk even for stale completions
			// (issue #477): an in-flight older write that commits while a newer
			// capture was rejected must update durable/durableRevision so
			// dirty() and flush() never mistake the older disk state for clean.
			if (ok && revision > state.durableRevision)
			{
				state.durable = finalOverrides;
				state.durableRevision = revision;
			}
			if (revision != state.desiredRevision)
				return; // stale completion: a newer capture owns this coordinate
			            // (and must NOT canonicalize desired - issue #180
			            // review round 5, item 8)
			state.pending = false;
			if (!ok)
			{
				// desiredRevision stays > durableRevision: the next capture,
				// flush or close retries the write (never dropped silently).
				state.failed = true;
				recordErrorLocked("chunk (" + std::to_string(cx) + ", " + std::to_string(cz) +
				                  ") save failed: " + error);
				return;
			}
			// Canonicalize desired to the true minimal override set: entries
			// that reverted to procedural terrain are dropped here.
			state.desired = finalOverrides;
			state.failed = false;
		});
	m_enabled = true;

	info.ok = true;
	return info;
}

bool WorldPersistence::hasOverrides(int32_t chunkX, int32_t chunkZ) const
{
	std::lock_guard<std::mutex> lock(m_indexMutex);
	const auto it = m_states.find(coordKey(chunkX, chunkZ));
	return it != m_states.end() && !applicableLocked(it->second).empty();
}

std::vector<worldsave::ChunkEdit> WorldPersistence::overridesSnapshot(int32_t chunkX,
                                                                      int32_t chunkZ) const
{
	std::lock_guard<std::mutex> lock(m_indexMutex);
	const auto it = m_states.find(coordKey(chunkX, chunkZ));
	return it != m_states.end() ? applicableLocked(it->second)
	                            : std::vector<worldsave::ChunkEdit>{};
}

void WorldPersistence::captureChunkEdits(int32_t chunkX, int32_t chunkZ,
                                         std::vector<worldsave::ChunkEdit> currentValues)
{
	// Canonical capture payload: ascending localIndex, duplicates collapsed
	// last-write-wins (defensive - captures from Chunk edit maps already
	// hold unique indices).
	currentValues = collapseAndSort(currentValues);

	if (!m_enabled || !m_service)
	{
		recordError("save service not running: capture for chunk (" + std::to_string(chunkX) +
		            ", " + std::to_string(chunkZ) + ") was dropped");
		return;
	}

	uint64_t revision = 0;
	std::vector<worldsave::ChunkEdit> payload;
	{
		std::lock_guard<std::mutex> lock(m_indexMutex);
		const uint64_t key = coordKey(chunkX, chunkZ);
		ChunkPersistenceState &state = m_states[key];
		state.chunkX = chunkX;
		state.chunkZ = chunkZ;

		// Delta merge (issue #180 review round 5): the payload carries only
		// the edits since the chunk's edit map was last taken, so it is
		// MERGED into desired (seeded from the durable baseline on the first
		// capture of the session) instead of replacing it. The procedural
		// base is unknown here - reverts capture the base VALUE and the save
		// worker's diff drops them from the persisted file.
		std::vector<worldsave::ChunkEdit> merged =
			state.desiredRevision != 0 ? state.desired : state.durable;
		if (!currentValues.empty())
			mergeEdits(merged, currentValues);
		state.desired = std::move(merged);

		// Enqueue decision (issue #180 review): work is only needed when the
		// desired content is not already durable, not pending, and the last
		// attempt did not fail. A re-capture of identical content on a clean
		// coordinate skips; a FAILED coordinate retries even for identical
		// content (its durable copy is not confirmed).
		const bool clean = sameEditList(state.desired, state.durable) && !state.failed &&
		                   !state.pending && state.desiredRevision <= state.durableRevision;
		if (clean)
		{
			// Same content, but this capture may have brought the base values
			// that a list read from disk lacks. Keep them for the next save.
			state.durable = state.desired;
			return;
		}

		// (Re)enqueue with a FRESH revision: the service's flush barrier
		// tracks progress by revision, so a retry that reused the already
		// finished revision of the failed attempt would not be waited for.
		state.pending = true; // completion or rejection clears it
		state.failed = false;
		state.desiredRevision = m_nextCaptureRevision++;
		revision = state.desiredRevision;
		payload = state.desired;
	}

	ChunkSaveRequest request;
	request.chunkX = chunkX;
	request.chunkZ = chunkZ;
	request.revision = revision;
	request.currentValues = std::move(payload);
	if (!m_service->enqueue(std::move(request)))
	{
		// Busy (distinct-coordinate bound reached) or shutting down: the
		// state stays dirty (desiredRevision > durableRevision) and is
		// retried by the next capture or flush - never dropped silently.
		std::lock_guard<std::mutex> lock(m_indexMutex);
		const auto it = m_states.find(coordKey(chunkX, chunkZ));
		if (it != m_states.end() && it->second.desiredRevision == revision)
			it->second.pending = false;
		recordErrorLocked("save service queue rejected capture for chunk (" +
		                  std::to_string(chunkX) + ", " + std::to_string(chunkZ) +
		                  "); retrying on the next capture/flush");
	}
}

void WorldPersistence::setWriteTmpFnForTests(SaveService::WriteTmpFn fn)
{
	if (m_service)
		m_service->setWriteTmpFnForTests(std::move(fn));
}

void WorldPersistence::setSerializeFnForTests(SaveService::SerializeFn fn)
{
	if (m_service)
		m_service->setSerializeFnForTests(std::move(fn));
}

void WorldPersistence::setBeforeCommitFnForTests(SaveService::BeforeCommitFn fn)
{
	if (m_service)
		m_service->setBeforeCommitFnForTests(std::move(fn));
}

bool WorldPersistence::flush()
{
	if (!m_service)
		return !m_enabled; // never opened: trivially consistent; open+shut: reported by shutdown

	// Bounded retry loop (issue #180 review): each round re-enqueues every
	// coordinate whose desired content is not durable and not pending
	// (failed writes, captures the queue rejected with Busy), then barrier-
	// waits for the service. Rounds repeat while progress is made, so a
	// queue-full overload drains across rounds; a genuine I/O failure stops
	// making progress and the loop exits with the failure reported.
	constexpr int kMaxFlushRounds = 8;
	bool ok = true;
	for (int round = 0; round < kMaxFlushRounds; ++round)
	{
		std::vector<ChunkSaveRequest> retries;
		{
			std::lock_guard<std::mutex> lock(m_indexMutex);
			for (auto &[key, state] : m_states)
			{
				(void)key;
				if (state.pending || state.desiredRevision == 0 || !state.dirty())
					continue;
				// Fresh revision for the retried attempt: the service's flush
				// barrier tracks progress by revision, so a retry must not
				// reuse a revision the barrier already saw finished.
				state.pending = true;
				state.failed = false;
				state.desiredRevision = m_nextCaptureRevision++;
				ChunkSaveRequest request;
				request.chunkX = state.chunkX;
				request.chunkZ = state.chunkZ;
				request.revision = state.desiredRevision;
				request.currentValues = state.desired;
				retries.push_back(std::move(request));
			}
		}
		for (ChunkSaveRequest &request : retries)
		{
			if (!m_service->enqueue(std::move(request)))
			{
				// Busy/shutdown: leave the state dirty for the next round.
				std::lock_guard<std::mutex> lock(m_indexMutex);
				const auto it = m_states.find(coordKey(request.chunkX, request.chunkZ));
				if (it != m_states.end())
				{
					if (it->second.desiredRevision == request.revision)
						it->second.pending = false;
					recordErrorLocked("save service queue rejected retry for chunk (" +
					                  std::to_string(request.chunkX) + ", " +
					                  std::to_string(request.chunkZ) + ")");
				}
			}
		}

		if (!m_service->flush())
			ok = false; // barrier range reported failures; keep sweeping/re-checking

		bool anyDirty = false;
		{
			std::lock_guard<std::mutex> lock(m_indexMutex);
			for (auto &[key, state] : m_states)
			{
				(void)key;
				if (state.dirty())
				{
					anyDirty = true;
					break;
				}
			}
		}
		if (!anyDirty)
			return ok;
	}
	// Still dirty after kMaxFlushRounds: report failure and record WHICH
	// coordinates stayed dirty so the error log/debug UI points at them.
	{
		std::lock_guard<std::mutex> lock(m_indexMutex);
		std::string coords;
		int listed = 0;
		for (const auto &[key, state] : m_states)
		{
			(void)key;
			if (!state.dirty())
				continue;
			coords += " (" + std::to_string(state.chunkX) + "," + std::to_string(state.chunkZ) + ")";
			if (++listed >= 8)
			{
				coords += " ...";
				break;
			}
		}
		if (!coords.empty())
			recordErrorLocked("flush exhausted retries, still dirty:" + coords);
	}
	return false;
}

// ---------------------------------------------------------------------------
// Gameplay checkpoints (stabilization PR5b, Phase 3) — the transactional
// multi-file commit layer. See WorldCheckpoint.hpp and
// docs/adr/gameplay-persistence-transactions.md.
// ---------------------------------------------------------------------------

bool WorldPersistence::checkpointMode() const
{
	return m_checkpoints && m_checkpoints->activeGeneration() != 0;
}

uint64_t WorldPersistence::checkpointGeneration() const
{
	return m_checkpoints ? m_checkpoints->activeGeneration() : 0;
}

uint64_t WorldPersistence::checkpointWorldId() const
{
	return m_checkpoints ? m_checkpoints->activeWorldId() : 0;
}

std::optional<uint64_t> WorldPersistence::publishedMultiplayerWorldId() const
{
	return m_checkpoints ? m_checkpoints->publishedMultiplayerWorldId() : std::nullopt;
}

worldsave::SaveStatus WorldPersistence::readPlayerRoster(worldsave::PlayerRoster &out) const
{
	return checkpointWorldId() ? worldsave::readPlayerRoster(gameplaySourceDir() / worldsave::kRosterFile, out)
							   : worldsave::SaveStatus::NotFound;
}

std::filesystem::path WorldPersistence::gameplaySourceDir() const
{
	if (checkpointMode())
		return m_checkpoints->activeDir();
	return m_worldDir;
}

void WorldPersistence::setCheckpointFaultForTests(worldsave::CheckpointFaultPoint point)
{
	if (m_checkpoints)
		m_checkpoints->setFaultForTests(point);
}

bool WorldPersistence::commitCheckpoint(const worldsave::CheckpointPayloads &payloads)
{
	if (!m_enabled || !m_checkpoints)
	{
		recordError("checkpoint commit skipped: no world open");
		return false;
	}
	m_lastCommit.reset();
	uint64_t nextCaptureRevision = 0;
	bool flushed = true;
	{
		std::lock_guard<std::mutex> lock(m_indexMutex);
		nextCaptureRevision = m_nextCaptureRevision;
		for (const auto &[key, state] : m_states)
			flushed = flushed && !state.dirty();
	}
	std::string error;
	if (!m_checkpoints->commit(m_chunksDir, payloads, error))
	{
		recordError("checkpoint commit failed: " + error);
		return false;
	}
	// A non-empty error on success is a cleanup note (the commit IS durable;
	// cleanup is best-effort and retried at the next commit/open).
	if (!error.empty())
		recordError("checkpoint note: " + error);
	else if (flushed)
		m_lastCommit = LastCommit{payloads, nextCaptureRevision};
	return true;
}

bool WorldPersistence::commitCarryForwardCheckpoint(uint64_t worldEditRevision)
{
	if (!m_enabled || !m_checkpoints)
	{
		recordError("checkpoint carry-forward skipped: no world open");
		return false;
	}
	const std::filesystem::path source = gameplaySourceDir();
	worldsave::CheckpointPayloads payloads;
	payloads.worldEditRevision = worldEditRevision;
	payloads.playerPresent = false; // the store carries the player forward

	// Inventory + items: missing = canonical fresh (the legacy missing-file
	// policy); corrupt/unreadable = REFUSE (never silently erase state).
	const auto load = [&](const char *name, std::vector<uint8_t> &out, size_t maxBytes) {
		const worldsave::SaveStatus st = worldsave::readFileInto(source / name, out, maxBytes);
		if (st == worldsave::SaveStatus::NotFound)
		{
			out.clear();
			return true;
		}
		if (st != worldsave::SaveStatus::Ok)
		{
			recordError(std::string("carry-forward ") + name + " unreadable");
			return false;
		}
		return true;
	};
	std::vector<uint8_t> invBytes;
	std::vector<uint8_t> itemBytes;
	if (!load("inventory.state", invBytes, worldsave::kInventoryStateBytes) ||
		!load("items.state", itemBytes, worldsave::kMaxItemsStateBytes))
		return false;
	if (invBytes.empty())
		invBytes = worldsave::encodeInventoryState(worldsave::InventoryPersistState{});
	else
	{
		worldsave::InventoryPersistState s;
		if (worldsave::decodeInventoryState(invBytes.data(), invBytes.size(), s) != worldsave::SaveStatus::Ok)
		{
			recordError("carry-forward inventory.state is corrupt; refusing the commit");
			return false;
		}
	}
	if (itemBytes.empty())
		itemBytes = worldsave::encodeItemsState(worldsave::ItemsPersistState{});
	else
	{
		worldsave::ItemsPersistState s;
		if (worldsave::decodeItemsState(itemBytes.data(), itemBytes.size(), s) != worldsave::SaveStatus::Ok)
		{
			recordError("carry-forward items.state is corrupt; refusing the commit");
			return false;
		}
	}
	payloads.inventory = std::move(invBytes);
	payloads.items = std::move(itemBytes);
	return commitCheckpoint(payloads);
}

bool WorldPersistence::lastCommitHolds(const worldsave::CheckpointPayloads *gameplay,
									   uint64_t worldEditRevision) const
{
	if (!m_enabled || !m_checkpoints || !m_lastCommit ||
		m_lastCommit->payloads.worldEditRevision != worldEditRevision)
		return false;
	const worldsave::CheckpointPayloads &last = m_lastCommit->payloads;
	if (gameplay)
	{
		if (gameplay->worldEditRevision != worldEditRevision || gameplay->inventory != last.inventory ||
			gameplay->items != last.items || gameplay->roster != last.roster)
			return false;
		if (gameplay->playerPresent && (!last.playerPresent || gameplay->player != last.player))
			return false;
	}
	// Without an explicit player the store carries the active one forward. If
	// the active generation has none, a root player.state may have appeared.
	if (!(gameplay && gameplay->playerPresent) && !m_checkpoints->activePlayerPresent())
		return false;
	{
		std::lock_guard<std::mutex> lock(m_indexMutex);
		if (m_nextCaptureRevision != m_lastCommit->nextCaptureRevision)
			return false;
	}
	return m_checkpoints->activeManifestOnDisk();
}

bool WorldPersistence::commitCheckpointIfChanged(const worldsave::CheckpointPayloads *gameplay,
												 uint64_t worldEditRevision)
{
	if (lastCommitHolds(gameplay, worldEditRevision))
		return true;
	return gameplay ? commitCheckpoint(*gameplay) : commitCarryForwardCheckpoint(worldEditRevision);
}

bool WorldPersistence::reseedLiveFromCheckpoint(const std::vector<worldsave::CheckpointChunk> &chunks,
												const std::filesystem::path &worldDir,
												const std::filesystem::path &chunksDir,
												std::string &outError)
{
	namespace fs = std::filesystem;
	const fs::path genDir = m_checkpoints->activeDir();
	const auto writeIfDifferent = [](const fs::path &path, const std::vector<uint8_t> &bytes) {
		std::vector<uint8_t> current;
		return (worldsave::readFileInto(path, current, bytes.size()) == worldsave::SaveStatus::Ok &&
				current == bytes) ||
			   worldsave::writeFileAtomic(path, bytes);
	};

	// Bring the live working set to the generation's immutable chunk set.
	std::unordered_set<std::string> generationNames;
	for (const worldsave::CheckpointChunk &chunk : chunks)
	{
		std::string name = worldsave::chunkFileName(chunk.chunkX, chunk.chunkZ);
		if (!writeIfDifferent(chunksDir / name, chunk.bytes))
		{
			outError = "failed to re-seed live chunk " + name;
			return false;
		}
		generationNames.insert(std::move(name));
	}
	// Remove live leftovers the generation does not reference (pre-crash
	// uncommitted edits): the next checkpoint must never resurrect them.
	const worldsave::ScanResult live = worldsave::scanChunkFiles(chunksDir);
	if (live.status != worldsave::SaveStatus::Ok)
	{
		outError = "live chunk directory is not readable during recovery re-seed";
		return false;
	}
	for (const fs::path &file : live.files)
	{
		if (generationNames.count(file.filename().string()) != 0)
			continue;
		std::error_code ec;
		fs::remove(file, ec);
		if (ec)
		{
			outError = "failed to remove uncommitted live chunk " + file.filename().string();
			return false;
		}
	}

	if (m_checkpoints->activeWorldId())
		return true;

	// Root state shims (rollback compatibility): best-effort, loud on
	// failure — the committed generation stays authoritative regardless.
	const auto reseedShim = [&](const char *name, size_t maxBytes) {
		std::vector<uint8_t> bytes;
		if (worldsave::readFileInto(genDir / name, bytes, maxBytes) == worldsave::SaveStatus::Ok)
		{
			if (!writeIfDifferent(worldDir / name, bytes))
				outError += std::string("legacy shim re-seed failed for ") + name + "; ";
		}
	};
	reseedShim("inventory.state", worldsave::kInventoryStateBytes);
	reseedShim("items.state", worldsave::kMaxItemsStateBytes);
	if (m_checkpoints->activePlayerPresent())
		reseedShim("player.state", worldsave::kPlayerStateBytes);
	else
	{
		// No player in the committed state: a stale root shim would restore
		// an unrelated player on rollback — remove it (best-effort).
		std::error_code ec;
		fs::remove(worldDir / "player.state", ec);
	}
	return true;
}

// ---------------------------------------------------------------------------
// Player state (issue #180, Phase 5) — <world>/player.state, format in
// WorldSave.hpp (magic "FTVP", version 1, 45 bytes, explicit little-endian).
// ---------------------------------------------------------------------------

bool WorldPersistence::writePlayerState(const PlayerPersistState &state) const
{
	if (!m_enabled || m_worldDir.empty())
	{
		recordError("player state write skipped: no world open");
		return false;
	}
	if (!worldsave::writeFileAtomic(m_worldDir / "player.state", worldsave::encodePlayerState(state)))
	{
		recordError("failed to write player.state (I/O error)");
		return false;
	}
	return true;
}

bool WorldPersistence::readPlayerState(PlayerPersistState &out) const
{
	out = PlayerPersistState{};
	if (!m_enabled || m_worldDir.empty())
		return false; // no world open: quiet (nothing was ever saved)

	std::vector<uint8_t> bytes;
	// Checkpoint mode reads the committed generation (the root file is a
	// legacy shim); a generation without a player payload has no file here
	// -> the quiet fresh-world NotFound path, exactly the legacy policy.
	const worldsave::SaveStatus read =
		worldsave::readFileInto(gameplaySourceDir() / "player.state", bytes, worldsave::kPlayerStateBytes);
	if (read == worldsave::SaveStatus::NotFound)
		return false; // fresh world: normal, NOT an error
	if (read != worldsave::SaveStatus::Ok)
	{
		recordError("player.state unreadable (" + statusName(read) + ")");
		return false;
	}

	// Stabilization PR5: the codec (exact size, magic/version, finite
	// position/orientation, y range) lives in worldsave::decodePlayerState so
	// the checkpoint validator shares it; the file-level policy (missing =
	// quiet fresh world, malformed = loud error) stays here, unchanged.
	PlayerPersistState s;
	const worldsave::SaveStatus status = worldsave::decodePlayerState(bytes.data(), bytes.size(), s);
	if (status == worldsave::SaveStatus::BadMagic)
	{
		recordError("player.state has a bad magic");
		return false;
	}
	if (status == worldsave::SaveStatus::UnsupportedVersion)
	{
		recordError("player.state uses an unsupported version (this build supports up to " +
		            std::to_string(worldsave::kPlayerStateFormatVersion) + ")");
		return false;
	}
	if (status != worldsave::SaveStatus::Ok)
	{
		if (bytes.size() != 45)
			recordError("player.state is truncated (expected 45 bytes, got " +
			            std::to_string(bytes.size()) + ")");
		else
			recordError("player.state rejected: position/orientation out of range");
		return false;
	}

	out = s;
	return true;
}

// ---------------------------------------------------------------------------
// Gameplay state (issue #228, Epic #223 Phase E) — <world>/inventory.state
// (magic "FTVI") and <world>/items.state (magic "FTVJ"), formats in
// WorldSave.hpp. Exact player.state policy: atomic tmp+rename, missing file
// = fresh world (quiet), malformed = loud status().lastError entry.
// ---------------------------------------------------------------------------

bool WorldPersistence::writeInventoryState(const worldsave::InventoryPersistState &state) const
{
	if (!m_enabled || m_worldDir.empty())
	{
		recordError("inventory state write skipped: no world open");
		return false;
	}
	if (!worldsave::writeFileAtomic(m_worldDir / "inventory.state", worldsave::encodeInventoryState(state)))
	{
		recordError("failed to write inventory.state (I/O error)");
		return false;
	}
	return true;
}

bool WorldPersistence::readInventoryState(worldsave::InventoryPersistState &out) const
{
	out = worldsave::InventoryPersistState{};
	if (!m_enabled || m_worldDir.empty())
		return false; // no world open: quiet (nothing was ever saved)

	std::vector<uint8_t> bytes;
	const worldsave::SaveStatus read =
		worldsave::readFileInto(gameplaySourceDir() / "inventory.state", bytes, worldsave::kInventoryStateBytes);
	if (read == worldsave::SaveStatus::NotFound)
		return false; // fresh world / old save: normal, NOT an error
	if (read != worldsave::SaveStatus::Ok)
	{
		recordError("inventory.state unreadable (" + statusName(read) + ")");
		return false;
	}
	const worldsave::SaveStatus status = worldsave::decodeInventoryState(bytes.data(), bytes.size(), out);
	if (status != worldsave::SaveStatus::Ok)
	{
		recordError("inventory.state rejected (" + statusName(status) + ")");
		return false;
	}
	return true;
}

bool WorldPersistence::writeItemsState(const worldsave::ItemsPersistState &state) const
{
	if (!m_enabled || m_worldDir.empty())
	{
		recordError("items state write skipped: no world open");
		return false;
	}
	if (!worldsave::writeFileAtomic(m_worldDir / "items.state", worldsave::encodeItemsState(state)))
	{
		recordError("failed to write items.state (I/O error)");
		return false;
	}
	return true;
}

bool WorldPersistence::readItemsState(worldsave::ItemsPersistState &out) const
{
	out = worldsave::ItemsPersistState{};
	if (!m_enabled || m_worldDir.empty())
		return false; // no world open: quiet (nothing was ever saved)

	std::vector<uint8_t> bytes;
	const worldsave::SaveStatus read =
		worldsave::readFileInto(gameplaySourceDir() / "items.state", bytes, worldsave::kMaxItemsStateBytes);
	if (read == worldsave::SaveStatus::NotFound)
		return false; // fresh world / old save: normal, NOT an error
	if (read != worldsave::SaveStatus::Ok)
	{
		recordError("items.state unreadable (" + statusName(read) + ")");
		return false;
	}
	const worldsave::SaveStatus status = worldsave::decodeItemsState(bytes.data(), bytes.size(), out);
	if (status != worldsave::SaveStatus::Ok)
	{
		recordError("items.state rejected (" + statusName(status) + ")");
		return false;
	}
	return true;
}

bool WorldPersistence::shutdown()
{
	if (!m_service)
	{
		m_enabled = false;
		return true;
	}
	const bool flushed = flush();
	if (!flushed)
		recordError("world save flush during shutdown reported failures (see save stats)");
	m_service->shutdown();
	m_service.reset();
	m_enabled = false;
	return flushed;
}

WorldPersistence::Status WorldPersistence::status() const
{
	Status s;
	s.name = m_name;
	s.seed = m_seed;
	if (m_service)
	{
		const SaveService::Stats st = m_service->stats();
		s.queueDepth = st.queueDepth;
		s.queueDepthPeak = st.queueDepthPeak;
		s.rejectedBusyQueueFull = st.rejectedBusyQueueFull;
		s.rejectedBusyCommitGate = st.rejectedBusyCommitGate;
		s.enqueued = st.enqueued;
		s.completed = st.completed;
		s.superseded = st.superseded;
		s.failed = st.failed;
		s.deleted = st.deleted;
		s.bytesWritten = st.bytesWritten;
		s.baseRegenerations = st.baseRegenerations;
		s.avgSerializeMs = st.avgSerializeMs;
		s.maxSerializeMs = st.maxSerializeMs;
		s.avgWriteMs = st.avgWriteMs;
		s.maxWriteMs = st.maxWriteMs;
		if (!st.lastError.empty())
			s.lastError = st.lastError;
	}
	uint64_t dirty = 0;
	uint64_t failedCoords = 0;
	{
		std::lock_guard<std::mutex> lock(m_indexMutex);
		s.pendingCaptureEntries = m_states.size();
		for (const auto &[key, state] : m_states)
		{
			(void)key;
			if (state.dirty())
				++dirty;
			if (state.failed)
				++failedCoords;
		}
		if (!m_errorLog.empty())
			s.lastError = s.lastError.empty() ? m_errorLog : (s.lastError + "\n" + m_errorLog);
	}
	s.dirtyCoordinates = dirty;
	s.failedCoordinates = failedCoords;
	return s;
}
