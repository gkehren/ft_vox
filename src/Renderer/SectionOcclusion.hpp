#pragma once

#include "Vulkan/VkBuffer.hpp"
#include "Vulkan/VkFrame.hpp"

#include <glm/glm.hpp>
#include <volk.h>

#include <array>
#include <cstdint>
#include <unordered_map>
#include <vector>

class VkContext;

/// Occlusion test of terrain sections inside the depth prepass (#577).
///
/// The prepass draws the sections seen a few frames ago, then the bounding box
/// of every candidate against that depth. A box with a visible pixel enables
/// the draws of its section in the same frame, so nothing appears late.
/// History only selects what is drawn first: a wrong guess costs time, never
/// pixels.
class SectionOcclusion
{
public:
	static constexpr uint32_t kMaxCandidates = 16384;
	static constexpr uint32_t kNoCommand = UINT32_MAX;

	/// Box of one candidate. Matches SectionBox in occlusion_box.vert/.frag.
	struct Candidate
	{
		glm::ivec3 origin{0};
		float height{0.f};
		float margin{0.f};
		/// Indirect commands to enable when the box is visible.
		uint32_t solidCommand{kNoCommand}, cutoutCommand{kNoCommand};
		uint32_t unused{0};
	};
	static_assert(sizeof(Candidate) == 32);

	/// False when the device cannot run the test. `commandCapacity`: commands
	/// in the indirect buffer that `test` reads.
	bool init(VkContext &context, uint32_t commandCapacity);
	void createPipeline(VkDescriptorSetLayout frameSet, VkFormat depthFormat);
	void destroyPipeline();
	void shutdown();

	bool ready() const { return m_pipeline != VK_NULL_HANDLE; }

	/// Start a frame: read back the results of this slot's previous use.
	void beginFrame(uint32_t slot);
	/// Results of one chunk column.
	struct Column
	{
		uint16_t recent{0}; // sections visible when last tested
		uint32_t frame{0};
	};
	/// Valid until this slot's results are read back.
	Column &column(const glm::ivec3 &origin);
	bool full() const { return m_candidates.size() >= kMaxCandidates; }
	/// `bit` is the section's bit in Column::recent. Requires !full().
	void add(const Candidate &candidate, Column &column, uint32_t bit)
	{
		m_candidates.push_back(candidate);
		m_slots[m_slot].tested.push_back({&column, static_cast<uint16_t>(1u << bit)});
	}
	std::vector<Candidate> &candidates() { return m_candidates; }

	/// Outside of a render pass: upload the candidates and the `count` commands
	/// at `first` of `commands`, whose instance counts must be 0.
	void upload(VkCommandBuffer cmd, VkBuffer commands, uint32_t first, uint32_t count);
	/// Inside the depth pass, after the recent sections.
	void drawBoxes(VkCommandBuffer cmd, VkDescriptorSet set0) const;
	/// After that pass: make the commands readable and copy the results.
	void finish(VkCommandBuffer cmd);

	/// Indirect commands enabled by the test, at the indices of the source.
	VkBuffer commands() const { return m_slots[m_slot].commands.buffer; }
	/// Hidden candidates in the last results read back.
	uint32_t lastHidden() const { return m_lastHidden; }

private:
	struct Tested
	{
		Column *column;
		uint16_t mask;
	};
	struct Slot
	{
		AllocatedBuffer boxes{}, commands{}, visible{}, readback{};
		void *boxesMapped{nullptr};
		const uint32_t *results{nullptr};
		VkDescriptorSet set{VK_NULL_HANDLE};
		std::vector<Tested> tested;
	};
	static uint64_t key(const glm::ivec3 &origin)
	{
		return (uint64_t(uint32_t(origin.x)) << 32) | uint32_t(origin.z);
	}

	VkContext *m_context{nullptr};
	VkDescriptorSetLayout m_setLayout{VK_NULL_HANDLE};
	VkDescriptorPool m_pool{VK_NULL_HANDLE};
	VkPipelineLayout m_layout{VK_NULL_HANDLE};
	VkPipeline m_pipeline{VK_NULL_HANDLE};
	std::array<Slot, VkFrameContext::kMaxFramesInFlight> m_slots{};
	std::unordered_map<uint64_t, Column> m_columns;
	std::vector<Candidate> m_candidates;
	uint32_t m_slot{0}, m_frame{0};
	uint32_t m_lastHidden{0};
};
