#pragma once

#include <volk.h>

#include <cstdint>
#include <string>
#include <vector>

/// Resolve a compiled shader path (tries CWD, build-vk/, and SDL base path).
std::string resolveSpvPath(const char *fileName);

/// Load SPIR-V words from a file (must be multiple of 4 bytes).
std::vector<uint32_t> readSpirvFile(const std::string &path);

/// Create a shader module from SPIR-V words.
VkShaderModule createShaderModule(VkDevice device, const uint32_t *code, size_t codeSizeBytes);
VkShaderModule createShaderModule(VkDevice device, const std::vector<uint32_t> &spirv);

/// Load a `.spv` file and create a module.
VkShaderModule loadShaderModule(VkDevice device, const std::string &path);

void destroyShaderModule(VkDevice device, VkShaderModule module);

/// RAII owner for a VkShaderModule (non-copyable, movable; issue #508).
class ScopedShaderModule
{
public:
	ScopedShaderModule() = default;
	ScopedShaderModule(VkDevice device, VkShaderModule module) noexcept
		: m_device(device), m_module(module) {}
	~ScopedShaderModule() noexcept { reset(); }

	ScopedShaderModule(const ScopedShaderModule &) = delete;
	ScopedShaderModule &operator=(const ScopedShaderModule &) = delete;
	ScopedShaderModule(ScopedShaderModule &&other) noexcept
		: m_device(other.m_device), m_module(other.m_module)
	{
		other.m_device = VK_NULL_HANDLE;
		other.m_module = VK_NULL_HANDLE;
	}
	ScopedShaderModule &operator=(ScopedShaderModule &&other) noexcept
	{
		if (this != &other)
		{
			reset();
			m_device = other.m_device;
			m_module = other.m_module;
			other.m_device = VK_NULL_HANDLE;
			other.m_module = VK_NULL_HANDLE;
		}
		return *this;
	}

	void reset() noexcept
	{
		if (m_device != VK_NULL_HANDLE && m_module != VK_NULL_HANDLE)
			destroyShaderModule(m_device, m_module);
		m_device = VK_NULL_HANDLE;
		m_module = VK_NULL_HANDLE;
	}

	VkShaderModule get() const noexcept { return m_module; }
	operator VkShaderModule() const noexcept { return m_module; }
	explicit operator bool() const noexcept { return m_module != VK_NULL_HANDLE; }

private:
	VkDevice m_device{VK_NULL_HANDLE};
	VkShaderModule m_module{VK_NULL_HANDLE};
};

inline ScopedShaderModule loadScopedShaderModule(VkDevice device, const std::string &path)
{
	return ScopedShaderModule(device, loadShaderModule(device, path));
}
