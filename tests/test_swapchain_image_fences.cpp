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
	return testmain::exitCode();
}
