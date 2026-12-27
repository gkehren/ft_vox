#pragma once

#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <string>
#include <vector>

/// Abstraction for reading Minecraft block textures from a .zip archive or directory.
/// Not thread-safe: ZIP reads seek one shared file handle.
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

/// The custom and bundled packs of one texture load (startup or reload), each
/// opened once and shared by the block atlas, surface companions and mob
/// textures. Scope it to that load: it keeps the ZIP handles and entry indexes
/// alive, and a later reload must see the packs as they are on disk then.
class ResourcePacks
{
public:
	/// An empty `customRoot` means bundled only. A pack that cannot be opened
	/// stays closed (`isValid()` false) and its reads miss.
	ResourcePacks(const std::string &customRoot, const std::string &bundledPath);

	/// True when a custom root was given, even if it could not be opened.
	bool customRequested() const { return !m_customRoot.empty(); }
	const std::string &customRoot() const { return m_customRoot; }

	/// Same reader as `bundled()` when the custom root is the bundled pack.
	ResourcePackReader &custom() { return m_customIsBundled ? m_bundled : m_custom; }
	ResourcePackReader &bundled() { return m_bundled; }

private:
	std::string m_customRoot;
	bool m_customIsBundled{false};
	ResourcePackReader m_bundled;
	ResourcePackReader m_custom;
};
