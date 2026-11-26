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

// A tar of `files` as Tactility's app.py writes one: ustar headers, each file
// padded to whole blocks, two empty blocks at the end.
std::string Tar(const std::vector<std::pair<std::string, std::string>>& files)
{
    std::string tar;
    for (const auto& [name, data] : files)
    {
        std::string header(512, '\0');
        header.replace(0, name.size(), name);
        std::snprintf(&header[100], 8, "%07o", 0644);
        std::snprintf(&header[124], 12, "%011o", static_cast<unsigned>(data.size()));
        header[156] = '0';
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

TEST(TactilityInstall, TheIdComesFromTheAppsManifest)
{
    const std::string path =
        Write("deki-tt-app.app", Tar({ { "app.elf", std::string(700, 'x') },
                                       { "manifest.properties", "[manifest]\nversion=0.1\nid=com.example.farm\n" } }));
    EXPECT_EQ(TarManifestId(path), "com.example.farm");
    fs::remove(path);
}

TEST(TactilityInstall, AManifestNamedFromTheRootCounts)
{
    const std::string path =
        Write("deki-tt-dot.app", Tar({ { "./manifest.properties", "id=com.example.dot\r\nname=Dot\r\n" } }));
    EXPECT_EQ(TarManifestId(path), "com.example.dot");
    fs::remove(path);
}

TEST(TactilityInstall, NoManifestOrNoTarGivesNoId)
{
    const std::string none = Write("deki-tt-none.app", Tar({ { "app.elf", "x" } }));
    EXPECT_EQ(TarManifestId(none), "");
    // In a folder: not the one at the root.
    const std::string deep = Write("deki-tt-deep.app", Tar({ { "sub/manifest.properties", "id=com.example.deep\n" } }));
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
    const std::string path = Write(
        "deki-tt-huge.app", Tar({ { "manifest.properties", std::string(10000, '#') + "\nid=com.example.huge\n" } }));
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
