#include "TestMain.hpp"
#include "utils.hpp"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <string>

namespace fs = std::filesystem;

namespace
{
void touchFile(const fs::path &path)
{
	fs::create_directories(path.parent_path());
	std::ofstream out(path, std::ios::binary);
	out << "x";
}

struct TempDir
{
	fs::path path;
	explicit TempDir(const std::string &tag)
	{
		const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
		path = fs::temp_directory_path() / ("ft_vox_res_root_" + tag + "_" + std::to_string(stamp));
		std::error_code ec;
		fs::remove_all(path, ec);
		fs::create_directories(path, ec);
	}
	~TempDir()
	{
		std::error_code ec;
		fs::remove_all(path, ec);
	}
};

void populateCompleteManifest(const fs::path &resDir)
{
	touchFile(resDir / "default-resource-pack.zip");
	touchFile(resDir / "fonts/source-sans-3/SourceSans3-Regular.ttf");
	touchFile(resDir / "fonts/source-sans-3/SourceSans3-Semibold.ttf");
	touchFile(resDir / "shaders/spv/terrain.vert.spv");
	touchFile(resDir / "shaders/spv/terrain.frag.spv");
}
} // namespace

int main()
{
	// Empty exe directory falls back to CWD.
	{
		TempDir tmp("empty");
		CHECK(resolveResourceRoot(tmp.path) == "./ressources/",
		      "empty exeDir must fall back to CWD ressources/");
	}

	// Complete manifest anchors on exeDir/ressources/.
	{
		TempDir tmp("complete");
		populateCompleteManifest(tmp.path / "ressources");
		const std::string expected = (tmp.path / "ressources").string() + "/";
		CHECK(resolveResourceRoot(tmp.path) == expected,
		      "complete exeDir/ressources must be selected");
	}

	// Partial tree holding only default-resource-pack.zip must NOT shadow CWD.
	{
		TempDir tmp("zip_only");
		touchFile(tmp.path / "ressources/default-resource-pack.zip");
		CHECK(resolveResourceRoot(tmp.path) == "./ressources/",
		      "ZIP-only exeDir tree must fall back to CWD");
	}

	// Partial tree missing a font must fall back.
	{
		TempDir tmp("missing_font");
		populateCompleteManifest(tmp.path / "ressources");
		fs::remove(tmp.path / "ressources/fonts/source-sans-3/SourceSans3-Semibold.ttf");
		CHECK(resolveResourceRoot(tmp.path) == "./ressources/",
		      "exeDir tree missing font must fall back to CWD");
	}

	// Partial tree missing compiled SPIR-V must fall back.
	{
		TempDir tmp("missing_spv");
		populateCompleteManifest(tmp.path / "ressources");
		fs::remove(tmp.path / "ressources/shaders/spv/terrain.frag.spv");
		CHECK(resolveResourceRoot(tmp.path) == "./ressources/",
		      "exeDir tree missing SPIR-V must fall back to CWD");
	}

	return testmain::exitCode();
}
