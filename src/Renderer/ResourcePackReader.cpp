#include "ResourcePackReader.hpp"
#include <miniz.h>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <unordered_map>

namespace fs = std::filesystem;

namespace
{
/// Validate a pack-relative path component (no absolute root, no `..` traversal).
bool normalizeRelativePath(const std::string &input, std::string &out)
{
	out.clear();
	if (input.empty())
		return false;
	std::string norm = input;
	std::replace(norm.begin(), norm.end(), '\\', '/');
	const fs::path p(norm);
	if (p.is_absolute() || p.has_root_name() || p.has_root_directory())
		return false;
	for (const auto &part : p)
	{
		if (part == "..")
			return false;
	}
	out = p.lexically_normal().generic_string();
	if (out.empty() || out == "." || out.rfind("..", 0) == 0 || out.front() == '/')
		return false;
	return true;
}

/// Extract a namespace-bounded `assets/minecraft/...` suffix from a ZIP entry name.
/// Accepts either root-level `assets/minecraft/...` or wrapped `<prefix>/assets/minecraft/...`,
/// and rejects foreign namespaces (e.g. `assets/other/...`) or non-component matches
/// (e.g. `myassets/minecraft/...`).
bool extractMinecraftAssetPath(std::string entryName, std::string &outCanonical)
{
	std::replace(entryName.begin(), entryName.end(), '\\', '/');
	while (entryName.rfind("./", 0) == 0)
		entryName.erase(0, 2);
	while (!entryName.empty() && entryName.front() == '/')
		entryName.erase(0, 1);

	static const std::string kMarker = "assets/minecraft/";
	size_t searchFrom = 0;
	while (true)
	{
		const size_t pos = entryName.find(kMarker, searchFrom);
		if (pos == std::string::npos)
			return false;
		if (pos == 0 || entryName[pos - 1] == '/')
		{
			outCanonical = entryName.substr(pos);
			return true;
		}
		searchFrom = pos + 1;
	}
}

bool readFileBounded(const fs::path &filePath, std::vector<uint8_t> &outBuffer, size_t byteLimit)
{
	outBuffer.clear();
	if (byteLimit == 0)
		return false;
	std::error_code ec;
	if (!fs::exists(filePath, ec) || !fs::is_regular_file(filePath, ec))
		return false;
	const uintmax_t fileSize = fs::file_size(filePath, ec);
	if (ec || fileSize == 0 || fileSize > byteLimit)
		return false;
	std::ifstream file(filePath, std::ios::binary);
	if (!file)
		return false;
	outBuffer.resize(static_cast<size_t>(fileSize));
	if (file.read(reinterpret_cast<char *>(outBuffer.data()), static_cast<std::streamsize>(fileSize)) &&
	    static_cast<size_t>(file.gcount()) == outBuffer.size())
		return true;
	outBuffer.clear();
	return false;
}
} // namespace

struct ResourcePackReader::Impl
{
	mz_zip_archive zip{};
	bool zipInitialized{false};
	/// Normalized exact-path index built once at open() for O(1) lookups
	/// shared by block, companion, and entity reads (issue #487).
	std::unordered_map<std::string, mz_uint> zipIndex;
};

ResourcePackReader::ResourcePackReader() = default;

ResourcePackReader::ResourcePackReader(const std::string &path)
{
	open(path);
}

ResourcePackReader::~ResourcePackReader()
{
	close();
}

ResourcePackReader::ResourcePackReader(ResourcePackReader &&other) noexcept
	: m_path(std::move(other.m_path)), m_isZip(other.m_isZip), m_isOpen(other.m_isOpen),
	  m_minecraftRoot(std::move(other.m_minecraftRoot)),
	  m_impl(std::move(other.m_impl))
{
	other.m_isOpen = false;
	other.m_isZip = false;
}

ResourcePackReader &ResourcePackReader::operator=(ResourcePackReader &&other) noexcept
{
	if (this != &other)
	{
		close();
		m_path = std::move(other.m_path);
		m_isZip = other.m_isZip;
		m_isOpen = other.m_isOpen;
		m_minecraftRoot = std::move(other.m_minecraftRoot);
		m_impl = std::move(other.m_impl);
		other.m_isOpen = false;
		other.m_isZip = false;
	}
	return *this;
}

void ResourcePackReader::close()
{
	if (m_impl && m_impl->zipInitialized)
	{
		mz_zip_reader_end(&m_impl->zip);
		m_impl->zipInitialized = false;
	}
	m_impl.reset();
	m_isOpen = false;
	m_isZip = false;
	m_minecraftRoot.clear();
	m_path.clear();
}

bool ResourcePackReader::open(const std::string &path)
{
	close();
	if (path.empty())
		return false;

	m_path = path;
	m_impl = std::make_unique<Impl>();

	// Check if path exists
	std::error_code ec;
	const fs::path p(path);
	if (!fs::exists(p, ec))
		return false;

	if (fs::is_directory(p, ec))
	{
		m_isZip = false;
		m_isOpen = true;
		// Resolve assets/minecraft once: pack root, or one wrapped subdirectory
		// (same shape as the wrapped roots ZIP packs commonly ship).
		if (fs::exists(p / "assets/minecraft", ec))
			m_minecraftRoot = (p / "assets/minecraft").string();
		else
		{
			std::error_code itEc;
			for (const fs::directory_entry &entry : fs::directory_iterator(p, itEc))
			{
				if (!entry.is_directory(itEc) || !fs::exists(entry.path() / "assets/minecraft", ec))
					continue;
				m_minecraftRoot = (entry.path() / "assets/minecraft").string();
				break;
			}
		}
		return true;
	}

	// Attempt opening as ZIP archive
	mz_zip_zero_struct(&m_impl->zip);
	// miniz only needs its sorted directory for mz_zip_reader_locate_file();
	// lookups here go through zipIndex, so skip that sort (issue #605).
	if (mz_zip_reader_init_file(&m_impl->zip, path.c_str(), MZ_ZIP_FLAG_DO_NOT_SORT_CENTRAL_DIRECTORY))
	{
		m_impl->zipInitialized = true;
		m_isZip = true;
		m_isOpen = true;

		// Build one normalized, namespace-bounded exact-path index at open
		// so block, companion, and entity lookups are O(1) without rescans
		// or cross-namespace suffix collisions (issue #487). File indices
		// follow the archive's central directory, and emplace keeps the first
		// of several entries that share a canonical path.
		const mz_uint numFiles = mz_zip_reader_get_num_files(&m_impl->zip);
		m_impl->zipIndex.reserve(numFiles);
		for (mz_uint i = 0; i < numFiles; ++i)
		{
			if (mz_zip_reader_is_file_a_directory(&m_impl->zip, i))
				continue;
			const mz_uint nameLen = mz_zip_reader_get_filename(&m_impl->zip, i, nullptr, 0);
			if (nameLen == 0)
				continue;
			std::string fn(nameLen, '\0');
			mz_zip_reader_get_filename(&m_impl->zip, i, fn.data(), nameLen);
			if (!fn.empty() && fn.back() == '\0')
				fn.pop_back();
			std::string canonical;
			if (extractMinecraftAssetPath(std::move(fn), canonical))
				m_impl->zipIndex.emplace(std::move(canonical), i);
		}
		return true;
	}

	return false;
}

bool ResourcePackReader::readIndexedZipEntry(const std::string &canonicalPath,
                                             std::vector<uint8_t> &outBuffer,
                                             size_t byteLimit)
{
	outBuffer.clear();
	if (!m_isZip || !m_impl || !m_impl->zipInitialized || byteLimit == 0)
		return false;
	const auto it = m_impl->zipIndex.find(canonicalPath);
	if (it == m_impl->zipIndex.end())
		return false;
	mz_zip_archive_file_stat stat{};
	if (!mz_zip_reader_file_stat(&m_impl->zip, it->second, &stat) ||
	    stat.m_uncomp_size == 0 || stat.m_uncomp_size > byteLimit)
		return false;
	outBuffer.resize(static_cast<size_t>(stat.m_uncomp_size));
	if (!mz_zip_reader_extract_to_mem(&m_impl->zip, it->second, outBuffer.data(), outBuffer.size(), 0))
	{
		outBuffer.clear();
		return false;
	}
	return true;
}

bool ResourcePackReader::readBlockTexture(const std::string &basename, std::vector<uint8_t> &outBuffer,
                                          size_t byteLimit)
{
	outBuffer.clear();
	if (!m_isOpen || byteLimit == 0)
		return false;

	std::string rel;
	if (!normalizeRelativePath(basename, rel))
		return false;

	const std::string canonical = "assets/minecraft/textures/block/" + rel;
	if (m_isZip)
		return readIndexedZipEntry(canonical, outBuffer, byteLimit);

	// Directory mode: honor resolved m_minecraftRoot (root or wrapped folder),
	// falling back to direct basename only for flat unwrapped packs.
	const fs::path blockPath = m_minecraftRoot.empty()
		? fs::path(m_path) / canonical
		: fs::path(m_minecraftRoot) / "textures/block" / rel;
	if (readFileBounded(blockPath, outBuffer, byteLimit))
		return true;
	if (m_minecraftRoot.empty() && rel.find('/') == std::string::npos)
		return readFileBounded(fs::path(m_path) / rel, outBuffer, byteLimit);
	return false;
}

// Exact namespace-relative paths; ZIPs and directories may wrap assets/minecraft.
bool ResourcePackReader::readEntityTexture(const std::string &relativePath, std::vector<uint8_t> &out,
                                           size_t byteLimit)
{
	out.clear();
	if (!m_isOpen || byteLimit == 0)
		return false;

	std::string rel;
	if (!normalizeRelativePath(relativePath, rel))
		return false;

	const std::string canonical = "assets/minecraft/textures/entity/" + rel;
	if (m_isZip)
		return readIndexedZipEntry(canonical, out, byteLimit);

	const fs::path entityPath = m_minecraftRoot.empty()
		? fs::path(m_path) / canonical
		: fs::path(m_minecraftRoot) / "textures/entity" / rel;
	return readFileBounded(entityPath, out, byteLimit);
}

ResourcePacks::ResourcePacks(const std::string &customRoot, const std::string &bundledPath)
	: m_customRoot(customRoot), m_bundled(bundledPath)
{
	if (m_customRoot.empty())
		return;
	std::error_code ec;
	m_customIsBundled = m_bundled.isValid() && fs::equivalent(m_customRoot, bundledPath, ec) && !ec;
	if (!m_customIsBundled)
		m_custom.open(m_customRoot);
}
