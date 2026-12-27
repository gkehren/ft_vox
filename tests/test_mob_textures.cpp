#if defined(_MSC_VER)
#pragma warning(push)
#pragma warning(disable: 4244) // vendored stb internals
#endif
#define STB_IMAGE_IMPLEMENTATION
#include <stb_image/stb_image.h>
#if defined(_MSC_VER)
#pragma warning(pop)
#endif
#include <Renderer/MobTextures.hpp>
#include <Renderer/TextureAtlasBudget.hpp>
#include <miniz.h>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <chrono>

namespace fs = std::filesystem;
#include "TestMain.hpp"
static void write(const fs::path &p, const std::vector<uint8_t> &data)
{
    fs::create_directories(p.parent_path());
    std::ofstream f(p, std::ios::binary);
    f.write(reinterpret_cast<const char *>(data.data()), data.size());
}
// Minimal RGBA PNG encoder for synthetic high-resolution resource-pack fixtures.
static std::vector<uint8_t> png(int w, int h)
{
    std::vector<uint8_t> out{137, 80, 78, 71, 13, 10, 26, 10};
    auto be = [](std::vector<uint8_t> &v, uint32_t n) {
        for (int s : {24, 16, 8, 0})
            v.push_back(uint8_t(n >> s));
    };
    auto chunk = [&](const char *type, const std::vector<uint8_t> &payload) {
        be(out, uint32_t(payload.size()));
        auto start = out.size();
        out.insert(out.end(), type, type + 4);
        out.insert(out.end(), payload.begin(), payload.end());
        be(out, uint32_t(mz_crc32(0, out.data() + start, out.size() - start)));
    };
    std::vector<uint8_t> header;
    be(header, w);
    be(header, h);
    header.insert(header.end(), {8, 6, 0, 0, 0});
    chunk("IHDR", header);
    std::vector<uint8_t> raw(size_t(h) * (w * 4 + 1), 255);
    for (int y = 0; y < h; ++y)
    {
        raw[size_t(y) * (w * 4 + 1)] = 0;
        for (int x = 0; x < w; ++x)
            raw[size_t(y) * (w * 4 + 1) + 1 + x * 4] = uint8_t(x);
    }
    mz_ulong size = mz_compressBound(static_cast<mz_ulong>(raw.size()));
    std::vector<uint8_t> compressed(size);
    CHECK_EXPR(mz_compress(compressed.data(), &size, raw.data(), static_cast<mz_ulong>(raw.size())) == MZ_OK);
    compressed.resize(size);
    chunk("IDAT", compressed);
    chunk("IEND", {});
    return out;
}
int main(int argc, char **argv)
{
    if (argc != 2)
        return 2;
    const std::string defaultPack = argv[1];
    const auto fixture = fs::temp_directory_path() /
                         ("ft-vox-mob-textures-" +
                          std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    fs::create_directories(fixture);
    try
    {
        auto pack = loadMobTextures("", defaultPack);
        CHECK_EXPR(pack.report.hits == 0);
        CHECK_EXPR(pack.report.misses == 0);
        CHECK_EXPR(pack.images[0].width == 64 && pack.images[0].height == 64);
        CHECK_EXPR(pack.images[3].width == 64 && pack.images[3].height == 32);
        ResourcePackReader reader(defaultPack);
        std::vector<uint8_t> cow;
        CHECK_EXPR(reader.readEntityTexture(kMobTextures[0], cow));
        std::vector<uint8_t> scratch;
        CHECK_EXPR(!reader.readEntityTexture("../../block/stone.png", scratch));
        CHECK_EXPR(reader.readBlockTexture("stone.png", scratch));
        const auto custom = fixture / "custom";
        write(custom / "assets/minecraft/textures/entity/cow/cow_temperate.png", cow);
        pack = loadMobTextures(custom.string(), defaultPack);
        CHECK_EXPR(pack.report.hits == 1);
        CHECK_EXPR(pack.report.misses == 5);
        // A malformed custom image falls back even when the PNG entry exists.
        write(custom / "assets/minecraft/textures/entity/pig/pig_temperate.png", {1, 2, 3});
        pack = loadMobTextures(custom.string(), defaultPack);
        CHECK_EXPR(pack.report.hits == 1);
        CHECK_EXPR(pack.images[1].width == 64);
        const auto high = png(256, 128);
        write(custom / "assets/minecraft/textures/entity/chicken.png", high);
        pack = loadMobTextures(custom.string(), defaultPack);
        CHECK_EXPR(pack.report.hits == 2);
        CHECK_EXPR(pack.images[3].width == 256 && pack.images[3].height == 128);
        write(custom / "assets/minecraft/textures/entity/pig/pig.png", png(128, 64));
        pack = loadMobTextures(custom.string(), defaultPack);
        CHECK_EXPR(pack.report.hits == 3);
        CHECK_EXPR(pack.images[1].height == 64);
        // Wrong aspect ratio must not stretch a resource-pack texture.
        write(custom / "assets/minecraft/textures/entity/chicken/chicken_temperate.png", png(64, 64));
        pack = loadMobTextures(custom.string(), defaultPack);
        CHECK_EXPR(pack.images[3].width == 256);
        const auto zip = fixture / "entities-only.zip";
        mz_zip_archive archive{};
        CHECK_EXPR(mz_zip_writer_init_file(&archive, zip.string().c_str(), 0));
        CHECK_EXPR(mz_zip_writer_add_mem(&archive,
                                    "wrapped/assets/minecraft/textures/entity/cow/cow_temperate.png",
                                    cow.data(), cow.size(), MZ_BEST_SPEED));
        CHECK_EXPR(mz_zip_writer_finalize_archive(&archive));
        mz_zip_writer_end(&archive);
        pack = loadMobTextures(zip.string(), defaultPack);
        CHECK_EXPR(pack.report.hits == 1);
        CHECK_EXPR(pack.report.misses == 5);
        // Directory packs may wrap assets under one folder, like ZIP packs.
        const auto wrapped = fixture / "wrapped-pack";
        write(wrapped / "wrapper/assets/minecraft/textures/entity/cow/cow_temperate.png", cow);
        pack = loadMobTextures(wrapped.string(), defaultPack);
        CHECK_EXPR(pack.report.hits == 1);
        CHECK_EXPR(pack.report.misses == 5);
        pack = loadMobTextures((fixture / "missing").string(), defaultPack);
        CHECK_EXPR(pack.report.hits == 0);
        CHECK_EXPR(pack.report.misses == 6);
        bool threw = false;
        try
        {
            loadMobTextures("", (fixture / "missing").string());
        }
        catch (...)
        {
            threw = true;
        }
        CHECK_EXPR(threw);

        // --- Issue #487 regressions ----------------------------------------
        // 1. Wrapped directory packs resolve block and _surface companion textures.
        const auto wrappedBlocks = fixture / "wrapped-blocks";
        const std::vector<uint8_t> blockBytes = png(16, 16);
        write(wrappedBlocks / "pack/assets/minecraft/textures/block/stone.png", blockBytes);
        write(wrappedBlocks / "pack/assets/minecraft/textures/block/stone_surface.png", blockBytes);
        {
            ResourcePackReader wr(wrappedBlocks.string());
            CHECK_EXPR(wr.isValid());
            std::vector<uint8_t> buf;
            CHECK_EXPR(wr.readBlockTexture("stone.png", buf) && buf == blockBytes);
            CHECK_EXPR(wr.readBlockTexture("stone_surface.png", buf) && buf == blockBytes);
            // Byte limit enforced strictly before allocation.
            std::vector<uint8_t> capped;
            CHECK_EXPR(!wr.readBlockTexture("stone.png", capped, 4));
            CHECK_EXPR(capped.empty() && capped.capacity() == 0);
            // Path traversal rejected.
            CHECK_EXPR(!wr.readBlockTexture("../entity/cow/cow_temperate.png", buf));
        }

        // 2. ZIP namespace boundary & exact-path index: foreign namespace rejected,
        //    non-component prefix rejected, oversized entry rejected before alloc.
        const auto nsZip = fixture / "namespace-boundary.zip";
        {
            mz_zip_archive archive{};
            CHECK_EXPR(mz_zip_writer_init_file(&archive, nsZip.string().c_str(), 0));
            CHECK_EXPR(mz_zip_writer_add_mem(&archive,
                                        "assets/other/textures/block/stone.png",
                                        blockBytes.data(), blockBytes.size(), MZ_BEST_SPEED));
            CHECK_EXPR(mz_zip_writer_add_mem(&archive,
                                        "myassets/minecraft/textures/block/dirt.png",
                                        blockBytes.data(), blockBytes.size(), MZ_BEST_SPEED));
            CHECK_EXPR(mz_zip_writer_add_mem(&archive,
                                        "wrap/assets/minecraft/textures/block/sand.png",
                                        blockBytes.data(), blockBytes.size(), MZ_BEST_SPEED));
            CHECK_EXPR(mz_zip_writer_finalize_archive(&archive));
            mz_zip_writer_end(&archive);

            ResourcePackReader nr(nsZip.string());
            CHECK_EXPR(nr.isValid());
            std::vector<uint8_t> buf;
            CHECK_EXPR(!nr.readBlockTexture("stone.png", buf));
            CHECK_EXPR(!nr.readBlockTexture("dirt.png", buf));
            CHECK_EXPR(nr.readBlockTexture("sand.png", buf) && buf == blockBytes);
            std::vector<uint8_t> capped;
            CHECK_EXPR(!nr.readBlockTexture("sand.png", capped, 4));
            CHECK_EXPR(capped.empty() && capped.capacity() == 0);
        }

        // 3. Streaming single-image mob decoder works without vector copy.
        {
            ResourcePackReader emptyCustom;
            ResourcePackReader defReader(defaultPack);
            MobTextureReport streamReport{};
            DecodedMobImage img = loadSingleMobTexture(0, emptyCustom, defReader, false, streamReport);
            CHECK_EXPR(img.pixels != nullptr && img.width == 64 && img.height == 64);
            CHECK_EXPR(streamReport.hits == 0 && streamReport.misses == 0);
        }

        // 4. TextureAtlasBudget checkedAtlasBytes enforces 128 MiB limit.
        {
            CHECK_EXPR(texture_atlas::checkedAtlasBytes(16, 16) == size_t(16) * 16 * 16 * 4);
            bool overflowed = false;
            try
            {
                (void)texture_atlas::checkedAtlasBytes(512, 200);
            }
            catch (const std::runtime_error &)
            {
                overflowed = true;
            }
            CHECK_EXPR(overflowed);
        }

        // --- Issue #605 regressions ----------------------------------------
        // 5. Entries sharing a canonical path resolve to the first one in archive
        //    order, whichever way their raw names would sort.
        const auto firstBytes = png(16, 16), secondBytes = png(32, 32);
        for (const bool wrappedFirst : {true, false})
        {
            const std::string plain = "assets/minecraft/textures/block/stone.png";
            const std::string wrappedName = "wrap/" + plain;
            const auto dupZip = fixture / (wrappedFirst ? "dup-wrapped-first.zip" : "dup-plain-first.zip");
            mz_zip_archive archive{};
            CHECK_EXPR(mz_zip_writer_init_file(&archive, dupZip.string().c_str(), 0));
            CHECK_EXPR(mz_zip_writer_add_mem(&archive, (wrappedFirst ? wrappedName : plain).c_str(),
                                             firstBytes.data(), firstBytes.size(), MZ_BEST_SPEED));
            CHECK_EXPR(mz_zip_writer_add_mem(&archive, (wrappedFirst ? plain : wrappedName).c_str(),
                                             secondBytes.data(), secondBytes.size(), MZ_BEST_SPEED));
            CHECK_EXPR(mz_zip_writer_finalize_archive(&archive));
            mz_zip_writer_end(&archive);

            ResourcePackReader reader(dupZip.string());
            std::vector<uint8_t> buf;
            CHECK_EXPR(reader.readBlockTexture("stone.png", buf) && buf == firstBytes);
        }

        // 6. A custom root naming the bundled pack shares its reader; anything
        //    else, including a missing or corrupt pack, stays a separate one.
        const auto ownPack = fixture / "own-default.zip";
        fs::copy_file(defaultPack, ownPack);
        {
            ResourcePacks same((fixture / "." / "own-default.zip").string(), ownPack.string());
            CHECK_EXPR(same.customRequested() && same.custom().isValid());
            CHECK_EXPR(&same.custom() == &same.bundled());
            const auto report = loadMobTextures(same).report;
            CHECK_EXPR(report.hits == 6 && report.misses == 0);

            ResourcePacks none("", ownPack.string());
            CHECK_EXPR(!none.customRequested() && !none.custom().isValid() && none.bundled().isValid());

            const auto corrupt = fixture / "corrupt.zip";
            write(corrupt, {'n', 'o', 't', 'z', 'i', 'p'});
            for (const auto &bad : {corrupt, fixture / "missing.zip"})
            {
                ResourcePacks broken(bad.string(), ownPack.string());
                CHECK_EXPR(broken.customRequested() && !broken.custom().isValid());
                const auto fallback = loadMobTextures(broken).report;
                CHECK_EXPR(fallback.hits == 0 && fallback.misses == 6);
            }

            ResourcePacks unbundled(ownPack.string(), (fixture / "missing.zip").string());
            CHECK_EXPR(unbundled.custom().isValid() && !unbundled.bundled().isValid());
        }
#ifndef _WIN32
        // 7. Successive loads reuse the open packs: they still work once the file
        //    is unlinked, which a second open could not (POSIX only).
        {
            ResourcePacks shared(ownPack.string(), ownPack.string());
            fs::remove(ownPack);
            std::vector<uint8_t> buf;
            CHECK_EXPR(shared.custom().readBlockTexture("stone.png", buf));
            CHECK_EXPR(loadMobTextures(shared).report.hits == 6);
            CHECK_EXPR(loadMobTextures(shared).report.hits == 6);
        }
#endif
    }
    catch (const std::exception &e)
    {
        std::cerr << e.what() << "\n";
        ++testmain::fails;
    }
    // Only this invocation's unique temporary fixture is removed.
    fs::remove_all(fixture);
    std::cout << "Mob textures: " << testmain::fails << " testmain::fails\n";
    return testmain::exitCode();
}
