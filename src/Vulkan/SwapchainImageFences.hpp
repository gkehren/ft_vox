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

enum class AcquireStatus
{
	Success,
	Suboptimal,
	OutOfDate,
	Error,
};

enum class PresentStatus
{
	Success,
	Suboptimal,
	OutOfDate,
	Error,
};

/// Pure WSI frame-lifecycle state machine shared by VkFrameContext and unit
/// tests (issue #497). Latches acquire-side suboptimal so the already-acquired
/// image is still submitted and presented before recreating at the next
/// pre-acquire boundary, and poisons the frame context on post-acquire or
/// submit failures until full WSI sync state is rebuilt on recreate.
class FrameLifecycleState
{
public:
	bool canAcquire() const { return !m_poisoned && !m_recreateRequested; }
	bool isPoisoned() const { return m_poisoned; }
	bool isRecreateRequested() const { return m_recreateRequested; }

	/// Returns true if the caller should proceed with the acquired image.
	bool onAcquireResult(AcquireStatus status)
	{
		switch (status)
		{
		case AcquireStatus::Success:
			return true;
		case AcquireStatus::Suboptimal:
			// Latch recreation, but finish submitting & presenting this image.
			m_recreateRequested = true;
			return true;
		case AcquireStatus::OutOfDate:
			m_recreateRequested = true;
			return false;
		case AcquireStatus::Error:
			return false;
		}
		return false;
	}

	void onPostAcquireFailure()
	{
		m_poisoned = true;
		m_recreateRequested = true;
	}

	void onSubmitFailure()
	{
		m_poisoned = true;
		m_recreateRequested = true;
	}

	/// Returns false if the caller should recreate the swapchain before the
	/// next acquire (either because present reported out-of-date/suboptimal
	/// or because acquire already latched suboptimal for this frame).
	bool onPresentResult(PresentStatus status)
	{
		if (status == PresentStatus::OutOfDate || status == PresentStatus::Suboptimal)
			m_recreateRequested = true;
		return !m_recreateRequested && !m_poisoned;
	}

	void onSwapchainRecreate()
	{
		m_poisoned = false;
		m_recreateRequested = false;
	}

private:
	bool m_poisoned{false};
	bool m_recreateRequested{false};
};
} // namespace wsi
