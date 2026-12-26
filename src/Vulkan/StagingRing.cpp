#include "Vulkan/StagingRing.hpp"
#include "Vulkan/VkBounds.hpp"

#include <iostream>
#include <stdexcept>
#include <string>

void StagingRing::init(VmaAllocator allocator, uint32_t framesInFlight, VkDeviceSize totalSize)
{
	if (allocator == VK_NULL_HANDLE || totalSize == 0)
		throw std::runtime_error("StagingRing::init: invalid args");

	shutdown();

	m_allocator = allocator;
	m_framesInFlight = framesInFlight > 0 ? framesInFlight : 2;
	// Align total size down to a multiple of frames so slices are equal.
	m_totalSize = (totalSize / m_framesInFlight) * m_framesInFlight;
	if (m_totalSize < m_framesInFlight * kMinSliceBytes)
	{
		// Observable clamp (review §4.7): the requested size is never
		// silently replaced — the minimum is documented in the header.
		std::cout << "StagingRing: requested " << totalSize << " bytes raised to the "
				  << kMinSliceBytes << " bytes/frame minimum ("
				  << m_framesInFlight * kMinSliceBytes << " bytes total)\n";
		m_totalSize = m_framesInFlight * kMinSliceBytes;
	}
	m_sliceSize = m_totalSize / m_framesInFlight;

	m_buffer = createBuffer(
		allocator,
		m_totalSize,
		VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
		VMA_MEMORY_USAGE_AUTO,
		VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT);

	m_mapped = m_buffer.info.pMappedData;
	if (!m_mapped)
		m_mapped = mapBuffer(allocator, m_buffer);

	m_sliceStart = 0;
	m_head = 0;
}

void StagingRing::shutdown()
{
	telemetry::registry().set(telemetry::StagingUsed, 0);
	if (m_allocator != VK_NULL_HANDLE && m_buffer.buffer != VK_NULL_HANDLE)
	{
		// Only unmap if we mapped explicitly (VMA MAPPED keeps it mapped).
		if (!m_buffer.info.pMappedData && m_mapped)
			unmapBuffer(m_allocator, m_buffer);
		destroyBuffer(m_allocator, m_buffer);
	}
	m_mapped = nullptr;
	m_allocator = VK_NULL_HANDLE;
	m_totalSize = 0;
	m_sliceSize = 0;
	m_sliceStart = 0;
	m_head = 0;
	m_lastFrameUsed = 0;
}

void StagingRing::beginFrame(uint32_t frameIndex)
{
	if (!isValid())
		return;
	const uint32_t idx = m_framesInFlight > 0 ? (frameIndex % m_framesInFlight) : 0;
	m_lastFrameUsed = m_head - m_sliceStart;
	m_sliceStart = static_cast<VkDeviceSize>(idx) * m_sliceSize;
	m_head = m_sliceStart;
	telemetry::registry().set(telemetry::StagingUsed, 0);
}

bool StagingRing::alloc(VkDeviceSize size, VkDeviceSize &outOffset, void *&outPtr)
{
	if (!isValid() || !m_mapped || size == 0)
		return false;

	const auto aligned = vkbounds::checkedAlignUp(size, kAlignment);
	if (!aligned || !vkbounds::checkedRangeFits(m_head, *aligned, m_sliceStart + m_sliceSize))
	{
		telemetry::registry().add(telemetry::StagingFailures);
		return false;
	}

	outOffset = m_head;
	outPtr = static_cast<char *>(m_mapped) + m_head;
	m_head += *aligned;
	telemetry::registry().set(telemetry::StagingUsed, usedThisFrame());
	return true;
}

void StagingRing::flush(VkDeviceSize offset, VkDeviceSize size)
{
	if (!isValid())
		throw std::runtime_error("StagingRing::flush: ring is not initialized");
	if (size == 0)
		return;
	if (!vkbounds::checkedRangeFits(offset, size, m_totalSize))
		throw std::runtime_error("StagingRing::flush: range out of bounds");
	const VkResult res = vmaFlushAllocation(m_allocator, m_buffer.allocation, offset, size);
	if (res != VK_SUCCESS)
		throw std::runtime_error("StagingRing::flush: vmaFlushAllocation failed (VkResult " +
								 std::to_string(res) + ")");
}

void StagingRing::flushFrame()
{
	const VkDeviceSize used = usedThisFrame();
	if (used > 0)
		flush(m_sliceStart, used);
}
