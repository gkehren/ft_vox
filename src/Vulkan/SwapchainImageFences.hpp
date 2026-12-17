#pragma once

#include <algorithm>
#include <vector>

namespace wsi
{
// A fence is a reusable slot handle, not a submission ID. Retire its old
// image associations after a successful slot wait and before resetting it.
// The same operation releases references to a fence being destroyed after
// a rejected submission. Do not retire a still-pending fence.
template <class Fence>
void retireImageFence(std::vector<Fence> &imageFences, Fence fence)
{
	std::replace(imageFences.begin(), imageFences.end(), fence, Fence{});
}
} // namespace wsi
