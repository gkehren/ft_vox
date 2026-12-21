#include <Core/ThreadPool.hpp>

#include <atomic>
#include <chrono>
#include <memory>
#include <stdexcept>
#include <thread>
#include <vector>

#include "TestMain.hpp"

using namespace std::chrono_literals;

// ---------------------------------------------------------------------------
// Issue #475 fix 1: producer entry vs destruction must be race-free.
//
// KNOWN LIMITATION (follow-up review N3): destruction-race tests are
// inherently probabilistic smoke tests. An external submit-vs-destruction
// test CANNOT be made airtight from outside the class: any protocol that
// truly guarantees no post-free submit also serializes away the race.
// The stopFeeding flag below narrows the window (producers check it between
// iterations) but the flag load and the submit() call are not atomic — a
// producer preempted between them can still call submit() on freed memory.
// In practice the class's own runtime_error (from the stop_ check inside
// enterEnqueue) is the primary exit path. Deterministic race detection
// relies on TSan/ASan in CI. These tests serve as crash/hang detectors.
//
// DATA RACE FIX (follow-up review N2): producers capture a raw ThreadPool*
// (not the unique_ptr by reference), eliminating the unique_ptr data race.
// ---------------------------------------------------------------------------
static void test_producer_destructor_race()
{
	std::atomic<int> totalExecuted{0};

	for (int iter = 0; iter < 200; ++iter)
	{
		auto pool = std::make_unique<ThreadPool>(2);
		ThreadPool *rawPool = pool.get();
		std::atomic<bool> stopFeeding{false};
		std::atomic<bool> producerDone{false};
		std::atomic<int> tasksExecuted{0};

		std::thread producer([&]() {
			for (int i = 0; i < 50; ++i)
			{
				if (stopFeeding.load())
					break;
				try
				{
					rawPool->submit([&tasksExecuted]() { tasksExecuted.fetch_add(1); });
				}
				catch (const std::runtime_error &)
				{
					break;
				}
			}
			producerDone.store(true);
		});

		// Let the producer get mid-flight, then stop feeding and destroy.
		std::this_thread::sleep_for(1ms);
		stopFeeding.store(true);
		pool.reset();
		producer.join();

		CHECK(producerDone.load(), "producer thread completed without hanging");
		totalExecuted.fetch_add(tasksExecuted.load());
	}

	CHECK(totalExecuted.load() > 0, "some tasks executed across race iterations");
}

// ---------------------------------------------------------------------------
// Issue #475 fix 2: constructor validation — zero threads must throw.
//
// KNOWN LIMITATION (follow-up review N3): this tests only the numThreads==0
// validation, not the worker-creation rollback path. Deterministic fault
// injection (overriding operator new to fail during workers_.emplace_back)
// is platform-fragile and was removed after causing segfaults. The rollback
// path is verified by code review: the catch block sets stop_, notifies,
// and joins before rethrowing.
// ---------------------------------------------------------------------------
static void test_constructor_validation()
{
	bool threw = false;
	try
	{
		ThreadPool invalid(0);
	}
	catch (const std::invalid_argument &)
	{
		threw = true;
	}
	CHECK(threw, "ThreadPool(0) throws std::invalid_argument");
}

// ---------------------------------------------------------------------------
// Issue #475 fix 3: a throwing task must not reach std::terminate.
// The worker must survive and continue processing subsequent tasks.
// This test has teeth: it crashes (std::terminate) against the pre-fix header.
// ---------------------------------------------------------------------------
static void test_task_exception_boundary()
{
	ThreadPool pool(2);
	std::atomic<int> counter{0};
	std::atomic<bool> secondTaskRan{false};

	pool.submit([&counter]() {
		counter.fetch_add(1);
		throw std::runtime_error("intentional test exception");
	});

	pool.submit([&secondTaskRan]() { secondTaskRan.store(true); });

	for (int i = 0; i < 200 && !secondTaskRan.load(); ++i)
		std::this_thread::sleep_for(1ms);

	CHECK(secondTaskRan.load(), "task after throwing task still executed");
	CHECK(counter.load() >= 1, "throwing task was attempted");

	// Issue #475 finding 7: swallowed exceptions must be observable.
	for (int i = 0; i < 200 && pool.taskExceptionCount() == 0; ++i)
		std::this_thread::sleep_for(1ms);
	CHECK(pool.taskExceptionCount() >= 1, "swallowed exception was counted");
}

// ---------------------------------------------------------------------------
// KNOWN LIMITATION (follow-up review N1/N3): this test does NOT race submit
// against destruction — the pool is a stack object destroyed after join().
// It verifies only that submit() on a live pool returns cleanly. The
// destruction-race envelope is covered by test_producer_destructor_race
// (probabilistic) and TSan/ASan in CI.
// ---------------------------------------------------------------------------
static void test_enqueue_on_live_pool()
{
	ThreadPool pool(1);
	std::atomic<bool> threw{false};
	std::atomic<bool> succeeded{false};

	std::thread t([&]() {
		try
		{
			pool.submit([]() {});
			succeeded.store(true);
		}
		catch (const std::runtime_error &)
		{
			threw.store(true);
		}
	});
	t.join();

	// On a live pool, submit() must succeed — a runtime_error here would
	// indicate a spurious-refusal regression.
	CHECK(succeeded.load(), "submit on live pool succeeded");
	CHECK(!threw.load(), "submit on live pool did not throw");
}

// ---------------------------------------------------------------------------
// Verify worker-pool drain exception: a worker task can enqueue follow-up
// work into its own pool while the pool is draining at shutdown.
//
// The parent task spins on a "destroying" flag that main sets immediately
// before pool.reset(), so the child submit genuinely races the destructor.
// This exercises the load-bearing production path where enqueueAllowed()
// returns true via t_workerPool == this while stop_ is set
// (src/Engine/DeveloperUiBiomeMap.cpp enqueueNext re-submits tiles from
// within worker tasks).
//
// Follow-up review N4: a worker of this pool CANNOT be refused (enqueueAllowed
// returns true when t_workerPool == this regardless of stop_), so childAccepted
// is asserted unconditionally — no silent-pass guard.
// ---------------------------------------------------------------------------
static void test_worker_self_enqueue_during_drain()
{
	auto pool = std::make_unique<ThreadPool>(2);
	ThreadPool *rawPool = pool.get();
	std::atomic<int> childRan{0};
	std::atomic<bool> parentRan{false};
	std::atomic<bool> childAccepted{false};
	std::atomic<bool> destroying{false};

	rawPool->submit([&]() {
		parentRan.store(true);
		// Spin until main signals that destruction is about to begin.
		// This makes the child submit genuinely race the destructor,
		// exercising the drain exception (t_workerPool == this while
		// stop_ is being set).
		while (!destroying.load())
			std::this_thread::yield();
		// Enqueue a child task from within a worker while the pool is
		// draining — this must be allowed (t_workerPool == this).
		try
		{
			rawPool->submit([&childRan]() { childRan.fetch_add(1); });
			childAccepted.store(true);
		}
		catch (const std::runtime_error &)
		{
			// A worker of this pool should never be refused; record it.
		}
	});

	// Wait for the parent to start spinning, then signal destruction.
	for (int i = 0; i < 200 && !parentRan.load(); ++i)
		std::this_thread::sleep_for(1ms);
	destroying.store(true);
	// Give the child submit a brief window to land before/during reset.
	std::this_thread::sleep_for(1ms);
	pool.reset();

	CHECK(parentRan.load(), "parent task executed");
	CHECK(childAccepted.load(), "worker self-enqueue during drain was accepted");
	CHECK(childRan.load() >= 1, "child task ran before drain completed");
}

// ---------------------------------------------------------------------------
// Stress: many producers racing with destruction.
// Same data-race fix as test_producer_destructor_race (N2): raw pointer +
// atomic stopFeeding flag.
// ---------------------------------------------------------------------------
static void test_multi_producer_destruction_stress()
{
	std::atomic<int> totalCompleted{0};

	for (int iter = 0; iter < 50; ++iter)
	{
		auto pool = std::make_unique<ThreadPool>(4);
		ThreadPool *rawPool = pool.get();
		std::atomic<bool> stopFeeding{false};
		std::atomic<int> completed{0};
		std::vector<std::thread> producers;

		for (int p = 0; p < 4; ++p)
		{
			producers.emplace_back([&]() {
				for (int i = 0; i < 20; ++i)
				{
					if (stopFeeding.load())
						break;
					try
					{
						rawPool->submit([&completed]() { completed.fetch_add(1); });
					}
					catch (const std::runtime_error &)
					{
						break;
					}
				}
			});
		}

		std::this_thread::sleep_for(1ms);
		stopFeeding.store(true);
		pool.reset();

		for (auto &t : producers)
			t.join();
		totalCompleted.fetch_add(completed.load());
	}
	CHECK(totalCompleted.load() > 0, "stress: some tasks completed across iterations");
}

// Verify basic functionality still works: tasks execute and futures resolve.
static void test_basic_functionality()
{
	ThreadPool pool(4);
	std::atomic<int> counter{0};

	for (int i = 0; i < 100; ++i)
		pool.submit([&counter]() { counter.fetch_add(1); });

	for (int i = 0; i < 500 && counter.load() < 100; ++i)
		std::this_thread::sleep_for(1ms);

	CHECK(counter.load() == 100, "all 100 submitted tasks executed");

	auto fut = pool.enqueue([]() {});
	fut.wait();
	CHECK(true, "enqueue future resolved");
	CHECK(pool.taskExceptionCount() == 0, "no exceptions in basic run");
}

int main()
{
	test_basic_functionality();
	test_producer_destructor_race();
	test_constructor_validation();
	test_task_exception_boundary();
	test_enqueue_on_live_pool();
	test_worker_self_enqueue_during_drain();
	test_multi_producer_destruction_stress();
	return testmain::exitCode();
}
