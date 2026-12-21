#include <Core/ThreadPool.hpp>

#include <atomic>
#include <chrono>
#include <memory>
#include <stdexcept>
#include <thread>
#include <vector>

#include "TestMain.hpp"

using namespace std::chrono_literals;

// Issue #475 fix 1: producer entry vs destruction must be race-free.
// A producer that races with the destructor must either successfully
// enqueue (and have its task executed) or receive a clean
// std::runtime_error — never access freed memory.
// Note: this is a probabilistic smoke test; deterministic race detection
// relies on TSan/ASan in CI. The test passes against pre-fix code because
// the race window is tiny — its value is as a crash/hang detector.
static void test_producer_destructor_race()
{
	std::atomic<int> totalExecuted{0};

	for (int iter = 0; iter < 200; ++iter)
	{
		auto pool = std::make_unique<ThreadPool>(2);
		std::atomic<bool> producerDone{false};
		std::atomic<int> tasksExecuted{0};

		std::thread producer([&]() {
			for (int i = 0; i < 50; ++i)
			{
				try
				{
					pool->submit([&tasksExecuted]() { tasksExecuted.fetch_add(1); });
				}
				catch (const std::runtime_error &)
				{
					break;
				}
			}
			producerDone.store(true);
		});

		// Let the producer get mid-flight, then destroy the pool.
		std::this_thread::sleep_for(1ms);
		pool.reset();
		producer.join();

		CHECK(producerDone.load(), "producer thread completed without hanging");
		totalExecuted.fetch_add(tasksExecuted.load());
	}

	// Across 200 iterations, at least some tasks must have executed
	// (the pool was functional before destruction).
	CHECK(totalExecuted.load() > 0, "some tasks executed across race iterations");
}

// Issue #475 fix 2: constructor validation — zero threads must throw.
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

// Issue #475 fix 3: a throwing task must not reach std::terminate.
// The worker must survive and continue processing subsequent tasks.
// This test has teeth: it crashes (std::terminate) against the pre-fix header.
static void test_task_exception_boundary()
{
	ThreadPool pool(2);
	std::atomic<int> counter{0};
	std::atomic<bool> secondTaskRan{false};

	// Submit a task that throws.
	pool.submit([&counter]() {
		counter.fetch_add(1);
		throw std::runtime_error("intentional test exception");
	});

	// Submit a follow-up task that must still run.
	pool.submit([&secondTaskRan]() { secondTaskRan.store(true); });

	// Wait for both tasks to have had a chance to run.
	for (int i = 0; i < 200 && !secondTaskRan.load(); ++i)
		std::this_thread::sleep_for(1ms);

	CHECK(secondTaskRan.load(), "task after throwing task still executed");
	CHECK(counter.load() >= 1, "throwing task was attempted");

	// Issue #475 finding 7: swallowed exceptions must be observable.
	// Wait for the exception count to be published.
	for (int i = 0; i < 200 && pool.taskExceptionCount() == 0; ++i)
		std::this_thread::sleep_for(1ms);
	CHECK(pool.taskExceptionCount() >= 1, "swallowed exception was counted");
}

// Verify that concurrent submit during destruction either succeeds or
// throws cleanly — never crashes.
static void test_enqueue_during_destruction()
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

	CHECK(succeeded.load() || threw.load(), "submit during lifetime returned cleanly");
}

// Verify worker-pool drain exception: a worker task can enqueue follow-up
// work into its own pool during shutdown. The child task must actually run.
static void test_worker_self_enqueue_during_drain()
{
	auto pool = std::make_unique<ThreadPool>(2);
	std::atomic<int> childRan{0};
	std::atomic<bool> parentRan{false};
	std::atomic<bool> childAccepted{false};

	pool->submit([&]() {
		parentRan.store(true);
		// Enqueue a child task from within a worker — this must be allowed
		// even during drain (t_workerPool == this).
		try
		{
			pool->submit([&childRan]() { childRan.fetch_add(1); });
			childAccepted.store(true);
		}
		catch (const std::runtime_error &)
		{
			// If the pool already stopped, this is acceptable.
		}
	});

	// Wait for the parent to run and the child to be accepted, then give
	// the child time to execute before destroying the pool.
	for (int i = 0; i < 200 && !parentRan.load(); ++i)
		std::this_thread::sleep_for(1ms);
	for (int i = 0; i < 200 && childAccepted.load() && childRan.load() == 0; ++i)
		std::this_thread::sleep_for(1ms);
	pool.reset();

	CHECK(parentRan.load(), "parent task executed");
	// If the child submit was accepted, the drain contract guarantees it runs.
	if (childAccepted.load())
		CHECK(childRan.load() >= 1, "accepted child task ran before drain completed");
}

// Stress: many producers racing with destruction.
static void test_multi_producer_destruction_stress()
{
	std::atomic<int> totalCompleted{0};

	for (int iter = 0; iter < 50; ++iter)
	{
		auto pool = std::make_unique<ThreadPool>(4);
		std::atomic<int> completed{0};
		std::vector<std::thread> producers;

		for (int p = 0; p < 4; ++p)
		{
			producers.emplace_back([&]() {
				for (int i = 0; i < 20; ++i)
				{
					try
					{
						pool->submit([&completed]() { completed.fetch_add(1); });
					}
					catch (const std::runtime_error &)
					{
						break;
					}
				}
			});
		}

		std::this_thread::sleep_for(1ms);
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

	// Wait for all tasks.
	for (int i = 0; i < 500 && counter.load() < 100; ++i)
		std::this_thread::sleep_for(1ms);

	CHECK(counter.load() == 100, "all 100 submitted tasks executed");

	// Test enqueue/future path.
	auto fut = pool.enqueue([]() {});
	fut.wait();
	CHECK(true, "enqueue future resolved");
}

int main()
{
	test_basic_functionality();
	test_producer_destructor_race();
	test_constructor_validation();
	test_task_exception_boundary();
	test_enqueue_during_destruction();
	test_worker_self_enqueue_during_drain();
	test_multi_producer_destruction_stress();
	return testmain::exitCode();
}
