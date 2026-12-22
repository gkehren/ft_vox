#include "Vulkan/SwapchainImageFences.hpp"
#include "TestMain.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace
{
void checkSequence(std::size_t images, const std::vector<std::size_t> &acquired)
{
	std::vector<unsigned> imageFences(images);
	// Submission serial, not slot handle, is the oracle for each association.
	std::vector<std::size_t> submitted(images);
	std::array<std::size_t, 3> latest{};
	for (std::size_t i = 0; i < acquired.size(); ++i)
	{
		const auto slot = 1u + static_cast<unsigned>(i % 2);
		const auto image = acquired[i];
		const auto serial = i + 1;
		const auto completed = latest[slot]; // beginFrame waited the current slot
		wsi::retireImageFence(imageFences, slot);
		for (std::size_t candidate = 0; candidate < images; ++candidate)
			if (submitted[candidate] == completed)
				submitted[candidate] = 0;
		const auto wait = imageFences[image];
		CHECK((wait ? latest[wait] : 0) == submitted[image], "must not wait the wrong submission");
		imageFences[image] = slot;
		submitted[image] = serial;
		latest[slot] = serial;
	}
}
} // namespace

int main()
{
	checkSequence(2, {0, 1, 0, 1, 1, 0, 0, 1});
	checkSequence(3, {0, 1, 2, 0, 2, 1, 0, 2});
	checkSequence(4, {0, 1, 2, 3, 0, 2, 2, 1, 3, 0});
	std::vector<unsigned> fences{1, 2, 1}; // defensively retire all aliases
	wsi::retireImageFence(fences, 1u);
	CHECK((fences == std::vector<unsigned>{0, 2, 0}), "out-of-date acquire must leave other slot intact");
	fences[2] = 1;
	wsi::retireImageFence(fences, 1u);
	CHECK((fences == std::vector<unsigned>{0, 2, 0}), "failed submit must not leave the destroyed fence in the table");
	fences.assign(4, 0);
	wsi::retireImageFence(fences, 2u);
	CHECK((fences == std::vector<unsigned>(4)), "recreated swapchain starts without associations");

	// Issue #497: acquire-side SUBOPTIMAL latches recreation while allowing
	// the already-acquired image to be submitted and presented first.
	{
		wsi::FrameLifecycleState state;
		CHECK(state.canAcquire(), "fresh lifecycle allows acquire");
		CHECK(state.onAcquireResult(wsi::AcquireStatus::Suboptimal),
		      "suboptimal acquire must still proceed to submit/present");
		CHECK(state.isRecreateRequested(),
		      "suboptimal acquire must latch recreate request");
		CHECK(!state.onPresentResult(wsi::PresentStatus::Success),
		      "present success after suboptimal acquire must request recreate");
		CHECK(!state.canAcquire(),
		      "latched recreate must block next acquire until recreate completes");
		state.onSwapchainRecreate();
		CHECK(state.canAcquire() && !state.isPoisoned() && !state.isRecreateRequested(),
		      "swapchain recreate must clear latched recreate");
	}

	// Issue #497: post-acquire and submit failures poison the context until
	// full WSI sync rebuild on swapchain recreate.
	{
		wsi::FrameLifecycleState state;
		CHECK(state.onAcquireResult(wsi::AcquireStatus::Success), "normal acquire proceeds");
		state.onPostAcquireFailure();
		CHECK(state.isPoisoned() && !state.canAcquire(),
		      "post-acquire failure must poison context");
		state.onSwapchainRecreate();
		CHECK(state.canAcquire() && !state.isPoisoned(),
		      "recreate clears post-acquire poison");

		CHECK(state.onAcquireResult(wsi::AcquireStatus::Success), "second acquire proceeds");
		state.onSubmitFailure();
		CHECK(state.isPoisoned() && !state.canAcquire(),
		      "submit failure must poison context");
		CHECK(!state.onPresentResult(wsi::PresentStatus::Success),
		      "poisoned context cannot report healthy present");
		state.onSwapchainRecreate();
		CHECK(state.canAcquire() && !state.isPoisoned(),
		      "recreate clears submit poison");
	}

	return testmain::exitCode();
}
