// Reading the id from a Tactility app before installing it: Tactility's
// app_install() replaces whatever app has the id in the file, so the store
// reads it first and compares it with the catalog's.

#include <gtest/gtest.h>

#include "../src/store/TactilityInstall.h"

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <utility>
#include <vector>

namespace fs = std::filesystem;
using namespace Store;

namespace
{

struct TarEntry
{
    std::string name;
    std::string data;
    char type = '0';  // a file
};

// A tar of `files` as Tactility's app.py writes one: ustar headers, each file
// padded to whole blocks, two empty blocks at the end.
std::string Tar(const std::vector<TarEntry>& files)
{
    std::string tar;
    for (const auto& [name, data, type] : files)
    {
        std::string header(512, '\0');
        header.replace(0, name.size(), name);
        std::snprintf(&header[100], 8, "%07o", 0644);
        std::snprintf(&header[124], 12, "%011o", static_cast<unsigned>(data.size()));
        header[156] = type;
        header.replace(257, 6, std::string("ustar\0", 6));
        tar += header;
        tar += data;
        tar += std::string((512 - data.size() % 512) % 512, '\0');
    }
    tar += std::string(1024, '\0');
    return tar;
}

std::string Write(const std::string& name, const std::string& bytes)
{
    const fs::path path = fs::temp_directory_path() / name;
    std::ofstream(path, std::ios::binary) << bytes;
    return path.string();
}

}  // namespace

const char* const kManifest = "manifest.version=0.3\ntarget.sdk=0.8.0-dev\ntarget.platforms=esp32s3\n"
                              "id=com.example.farm\nversion.name=1.0\nversion.code=1\napp.0.id=com.example.farm\n";

TEST(TactilityInstall, TheIdComesFromTheAppsManifest)
{
    const std::string path =
        Write("deki-tt-app.app", Tar({ { "app.elf", std::string(700, 'x') }, { "manifest.properties", kManifest } }));
    EXPECT_EQ(TarManifestId(path), "com.example.farm");
    fs::remove(path);
}

TEST(TactilityInstall, TheManifestIsReadAsTactilityReadsIt)
{
    // Trimmed, with comments and line ends of either kind.
    const std::string trimmed = Write(
        "deki-tt-dot.app", Tar({ { "./manifest.properties",
                                   "# made by hand\r\n manifest.version = 0.3 \r\n id = com.example.dot\r\n" } }));
    EXPECT_EQ(TarManifestId(trimmed), "com.example.dot");
    // A 0.2 manifest names its package by app.id.
    const std::string older =
        Write("deki-tt-old.app", Tar({ { "manifest.properties", "manifest.version=0.2\napp.id=com.example.old\n" } }));
    EXPECT_EQ(TarManifestId(older), "com.example.old");
    // No version Tactility reads: it would not install it.
    const std::string none =
        Write("deki-tt-nover.app", Tar({ { "manifest.properties", "[manifest]\nversion=0.1\nid=com.example.x\n" } }));
    EXPECT_EQ(TarManifestId(none), "");
    // A key given twice: Tactility takes the last, so the store takes neither.
    const std::string twice = Write(
        "deki-tt-twice.app", Tar({ { "manifest.properties", std::string(kManifest) + "id=com.dekiengine.store\n" } }));
    EXPECT_EQ(TarManifestId(twice), "");
    // A zero byte: Tactility drops the rest of the line and joins the next to
    // it, so "i" and "d=..." would be its "id".
    const std::string zero = Write(
        "deki-tt-zero.app", Tar({ { "manifest.properties", std::string(kManifest) + std::string("i\0\nd=x\n", 7) } }));
    EXPECT_EQ(TarManifestId(zero), "");
    for (const std::string& path : { trimmed, older, none, twice, zero })
    {
        fs::remove(path);
    }
}

TEST(TactilityInstall, ATarTactilityMightReadAnotherWayIsRefused)
{
    const std::string other = "manifest.version=0.3\nid=com.dekiengine.store\n";
    const std::vector<std::pair<const char*, std::vector<TarEntry>>> refused = {
        // A second manifest, which Tactility writes over the first.
        { "twice", { { "manifest.properties", kManifest }, { "manifest.properties", other } } },
        { "twice from the root", { { "manifest.properties", kManifest }, { "./manifest.properties", other } } },
        { "twice from slash", { { "manifest.properties", kManifest }, { "/manifest.properties", other } } },
        { "twice in capitals", { { "manifest.properties", kManifest }, { "MANIFEST.PROPERTIES", other } } },
        // pax and GNU headers name the entry after them another way.
        { "pax",
          { { "manifest.properties", kManifest },
            { "PaxHeader", "30 path=manifest.properties\n", 'x' },
            { "other", other } } },
        { "pax global", { { "pax_global_header", "10 a=bcd\n", 'g' }, { "manifest.properties", kManifest } } },
        { "GNU long name",
          { { "manifest.properties", kManifest }, { "././@LongLink", "manifest.properties", 'L' }, { "x", other } } },
        { "GNU long link", { { "././@LongLink", "x", 'K' }, { "manifest.properties", kManifest } } },
        // Not a file.
        { "a folder", { { "manifest.properties", "", '5' } } },
        { "a link", { { "manifest.properties", "", '2' } } },
    };
    for (const auto& [why, entries] : refused)
    {
        const std::string path = Write("deki-tt-bad.app", Tar(entries));
        EXPECT_EQ(TarManifestId(path), "") << why;
        fs::remove(path);
    }

    // An entry claiming more than the file holds (once a seek that wrapped
    // on a 32-bit long), before and after the manifest.
    for (const size_t header : { size_t{ 0 }, size_t{ 1024 } })
    {
        std::string tar = Tar({ { "a", "x" }, { "manifest.properties", kManifest } });
        if (header == 1024)
        {
            tar = Tar({ { "manifest.properties", kManifest }, { "a", "x" } });
        }
        tar.replace(header + 124, 11, "77777777777");
        const std::string path = Write("deki-tt-big.app", tar);
        EXPECT_EQ(TarManifestId(path), "") << header;
        fs::remove(path);
    }
}

TEST(TactilityInstall, NoManifestOrNoTarGivesNoId)
{
    const std::string none = Write("deki-tt-none.app", Tar({ { "app.elf", "x" } }));
    EXPECT_EQ(TarManifestId(none), "");
    // In a folder: not the one at the root.
    const std::string deep = Write("deki-tt-deep.app", Tar({ { "sub/manifest.properties", kManifest } }));
    EXPECT_EQ(TarManifestId(deep), "");
    const std::string junk = Write("deki-tt-junk.app", std::string(300, 'z'));
    EXPECT_EQ(TarManifestId(junk), "");
    EXPECT_EQ(TarManifestId((fs::temp_directory_path() / "deki-tt-missing.app").string()), "");
    fs::remove(none);
    fs::remove(deep);
    fs::remove(junk);
}

TEST(TactilityInstall, AHugeManifestIsRefused)
{
    const std::string path =
        Write("deki-tt-huge.app", Tar({ { "manifest.properties", std::string(10000, '#') + "\n" + kManifest } }));
    EXPECT_EQ(TarManifestId(path), "");
    fs::remove(path);
}

TEST(TactilityInstall, OffTactilityNothingInstalls)
{
    TactilityInstall installer("com.dekiengine.store");
    DekiStore::CatalogApp app;
    app.id = "com.example.farm";
    std::string place;
    std::string why;
    EXPECT_FALSE(installer.Install("whatever.app", app, nullptr, place, why));
    EXPECT_FALSE(why.empty());
}
