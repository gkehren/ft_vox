#pragma once

#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <string>
#include <vector>

/// Abstraction for reading Minecraft block textures from a .zip archive or directory.
class ResourcePackReader
{
public:
	ResourcePackReader();
	explicit ResourcePackReader(const std::string &path);
	~ResourcePackReader();

	ResourcePackReader(const ResourcePackReader &) = delete;
	ResourcePackReader &operator=(const ResourcePackReader &) = delete;
	ResourcePackReader(ResourcePackReader &&) noexcept;
	ResourcePackReader &operator=(ResourcePackReader &&) noexcept;

	/// Open a zip file or directory path.
	bool open(const std::string &path);
	void close();

	bool isValid() const { return m_isOpen; }
	bool isZip() const { return m_isZip; }
	const std::string &getPath() const { return m_path; }

	static constexpr size_t kDefaultBlockByteLimit = 16u * 1024u * 1024u;
	static constexpr size_t kDefaultEntityByteLimit = 32u * 1024u * 1024u;

	/// Read raw PNG byte stream for `assets/minecraft/textures/block/<basename>`.
	/// Enforces `byteLimit` strictly BEFORE allocating `outBuffer`.
	/// Returns true if found and read into `outBuffer`.
	bool readBlockTexture(const std::string &basename, std::vector<uint8_t> &outBuffer,
                          size_t byteLimit = kDefaultBlockByteLimit);

    bool readEntityTexture(const std::string &relativePath, std::vector<uint8_t> &outBuffer,
                           size_t byteLimit = kDefaultEntityByteLimit);

private:
	bool readIndexedZipEntry(const std::string &canonicalPath, std::vector<uint8_t> &outBuffer,
	                         size_t byteLimit);

	std::string m_path;
	bool m_isZip{false};
	bool m_isOpen{false};
	/// Directory packs: resolved `<...>/assets/minecraft` (root or one wrapped
	/// subdirectory), empty when the pack keeps `assets/` elsewhere.
	std::string m_minecraftRoot;

	struct Impl;
	std::unique_ptr<Impl> m_impl;
};
