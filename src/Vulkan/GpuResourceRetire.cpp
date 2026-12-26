#include "Vulkan/GpuResourceRetire.hpp"

#include <stdexcept>

void GpuResourceRetire::init(VmaAllocator allocator, uint32_t framesInFlight)
{
	if (!m_pending.empty())
		throw std::logic_error("GpuResourceRetire::init called with pending retired buffers");
	m_allocator = allocator;
	m_delay = framesInFlight > 0 ? framesInFlight : 2;
	m_frame = 0;
	m_pending.reserve(256);
}

void GpuResourceRetire::shutdown()
{
	flush();
	m_allocator = VK_NULL_HANDLE;
}

void GpuResourceRetire::beginFrame(uint64_t frameNumber)
{
	m_frame = frameNumber;
	if (m_allocator == VK_NULL_HANDLE || m_pending.empty())
		return;

	size_t write = 0;
	for (size_t i = 0; i < m_pending.size(); ++i)
	{
		if (m_frame >= m_pending[i].destroyAfterFrame)
		{
			destroyBuffer(m_allocator, m_pending[i].buffer);
		}
		else
		{
			if (write != i)
				m_pending[write] = std::move(m_pending[i]);
			++write;
		}
	}
	m_pending.resize(write);
}

void GpuResourceRetire::retireBuffer(AllocatedBuffer &&buffer)
{
	if (buffer.buffer == VK_NULL_HANDLE)
		return;
	Entry e;
	e.buffer = buffer;
	buffer = {}; // true ownership transfer: source cannot double-destroy (#508)
	e.destroyAfterFrame = m_frame + m_delay;
	m_pending.push_back(std::move(e));
    if (m_pending.back().buffer.meshKind >= 0) {
        const AllocatedBuffer &retiredBuf = m_pending.back().buffer;
        m_pending.back().buffer.retired = true;
        auto& t = telemetry::registry();
        t.replace(static_cast<telemetry::Gauge>(retiredBuf.meshKind), retiredBuf.size, 0);
        t.replace(telemetry::RetiredBytes, 0, retiredBuf.size);
        t.replace(telemetry::RetiredBuffers, 0, 1);
    }
}

void GpuResourceRetire::flush()
{
	if (m_allocator == VK_NULL_HANDLE)
	{
		m_pending.clear();
		return;
	}
	for (auto &e : m_pending)
		destroyBuffer(m_allocator, e.buffer);
	m_pending.clear();
}
