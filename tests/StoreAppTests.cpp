// The store app's own logic, with a stand-in for the network and real folders
// for the card: keeping the catalog, reading app zips, installing on an
// Anbernic card, and the whole store from refresh to remove.
//
// Built with DEKI_STORE_TEST_KEYS, so catalogs are signed with the test key.

#include <gtest/gtest.h>

#include "../src/catalog/Ed25519.h"
#include "../src/catalog/Hash.h"
#include "../src/catalog/StoreCatalog.h"
#include "../src/store/AnbernicInstall.h"
#include "../src/store/CatalogCache.h"
#include "../src/store/StoreFiles.h"
#include "../src/store/StoreKeys.h"
#include "../src/store/StoreModel.h"
#include "../src/store/StoredZip.h"

#include <chrono>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <mutex>
#include <thread>

namespace fs = std::filesystem;
using namespace Store;

namespace
{

// The test key's seed: 7, then zeros (deki-store-files/tests/signed).
const uint8_t kSeed[DekiStore::kEd25519SeedSize] = { 7 };

std::string Sha(const std::string& data)
{
    DekiStore::Sha256 hash;
    hash.Update(reinterpret_cast<const uint8_t*>(data.data()), data.size());
    uint8_t digest[32];
    hash.Finish(digest);
    return DekiStore::ToHex(digest, 32);
}

// A folder of its own for each test, removed after.
class TempFolder
{
public:
    TempFolder()
    {
        m_Path = fs::temp_directory_path() /
                 ("deki-store-app-test-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        fs::create_directories(m_Path);
    }
    ~TempFolder()
    {
        std::error_code ec;
        fs::remove_all(m_Path, ec);
    }
    std::string Path(const std::string& name = "") const
    {
        return TextOf(name.empty() ? m_Path : m_Path / PathOf(name));
    }

private:
    fs::path m_Path;
};

std::string ReadAll(const std::string& path)
{
    std::string out;
    ReadFile(path, 64 * 1024 * 1024, out);
    return out;
}

void WriteAll(const std::string& path, const std::string& data)
{
    fs::create_directories(PathOf(path).parent_path());
    std::ofstream(PathOf(path), std::ios::binary) << data;
}

// --- Zips, written here as the Anbernic builder writes them ---

uint32_t Crc32(const std::string& data)
{
    uint32_t crc = 0xFFFFFFFFu;
    for (const unsigned char byte : data)
    {
        crc ^= byte;
        for (int k = 0; k < 8; ++k)
        {
            crc = (crc & 1) ? 0xEDB88320u ^ (crc >> 1) : crc >> 1;
        }
    }
    return ~crc;
}

void Put16(std::string& out, uint32_t v)
{
    out += static_cast<char>(v & 0xFF);
    out += static_cast<char>((v >> 8) & 0xFF);
}

void Put32(std::string& out, uint32_t v)
{
    Put16(out, v & 0xFFFF);
    Put16(out, v >> 16);
}

struct ZipFile
{
    std::string name;
    std::string data;
    uint32_t mode = 0100644;
    uint32_t method = 0;
    int64_t at = -1;  // set: only listed, as lying at this offset (written there some other way)
};

std::string MakeZip(const std::vector<ZipFile>& files)
{
    std::string out;
    std::string central;
    for (const ZipFile& f : files)
    {
        const uint32_t offset = static_cast<uint32_t>(f.at >= 0 ? f.at : out.size());
        if (f.at < 0)
        {
            Put32(out, 0x04034b50);
            Put16(out, 20);
            Put16(out, 0);
            Put16(out, f.method);
            Put32(out, 0);
            Put32(out, Crc32(f.data));
            Put32(out, static_cast<uint32_t>(f.data.size()));
            Put32(out, static_cast<uint32_t>(f.data.size()));
            Put16(out, static_cast<uint32_t>(f.name.size()));
            Put16(out, 0);
            out += f.name + f.data;
        }
        Put32(central, 0x02014b50);
        Put16(central, (3 << 8) | 20);
        Put16(central, 20);
        Put16(central, 0);
        Put16(central, f.method);
        Put32(central, 0);
        Put32(central, Crc32(f.data));
        Put32(central, static_cast<uint32_t>(f.data.size()));
        Put32(central, static_cast<uint32_t>(f.data.size()));
        Put16(central, static_cast<uint32_t>(f.name.size()));
        Put16(central, 0);
        Put16(central, 0);
        Put16(central, 0);
        Put16(central, 0);
        Put32(central, f.mode << 16);
        Put32(central, offset);
        central += f.name;
    }
    const uint32_t at = static_cast<uint32_t>(out.size());
    out += central;
    Put32(out, 0x06054b50);
    Put16(out, 0);
    Put16(out, 0);
    Put16(out, static_cast<uint32_t>(files.size()));
    Put16(out, static_cast<uint32_t>(files.size()));
    Put32(out, static_cast<uint32_t>(central.size()));
    Put32(out, at);
    Put16(out, 0);
    return out;
}

std::string AppZip(const std::string& id, int versionCode,
                   const std::string& game = "\x7f"
                                             "ELF game")
{
    const std::string json = "{\"format\":1,\"id\":\"" + id +
                             "\",\"name\":\"Game\",\"version\":\"1.0\",\"versionCode\":" + std::to_string(versionCode) +
                             ",\"target\":\"anbernic-rg40xxh\"}";
    return MakeZip({ { "deki-app.json", json },
                     { "DekiGame", game, 0100755 },
                     { "icon.png", "png" },
                     { "flash/project_data.bin", "data v" + std::to_string(versionCode) } });
}

// --- A store on a stand-in network ---

class FakeNet : public IStoreNet
{
public:
    std::map<std::string, std::string> files;  // url -> body
    bool offline = false;
    int downloads = 0;

    NetResponse Get(const std::string& url, size_t maxBytes) override
    {
        std::lock_guard<std::mutex> lock(m_Mutex);
        const auto found = files.find(url);
        if (offline)
        {
            return {};
        }
        if (found == files.end())
        {
            return { 404, "" };
        }
        if (found->second.size() > maxBytes)
        {
            return {};
        }
        return { 200, found->second };
    }

    int Download(const std::string& url, const std::string& path, uint64_t maxBytes,
                 const std::function<void(uint64_t, uint64_t)>& progress, const std::atomic<bool>* cancel) override
    {
        std::string body;
        {
            std::lock_guard<std::mutex> lock(m_Mutex);
            ++downloads;
            if (offline)
            {
                return -1;
            }
            const auto found = files.find(url);
            if (found == files.end())
            {
                return 404;
            }
            body = found->second;
        }
        if (body.size() > maxBytes || (cancel && cancel->load()))
        {
            return -1;
        }
        WriteAll(path, body);
        if (progress)
        {
            progress(body.size(), body.size());
        }
        return 200;
    }

private:
    std::mutex m_Mutex;
};

const char* kHost = "http://store.test";

struct PublishedApp
{
    std::string id;
    int versionCode;
    std::string zip;
    std::string notOn;
};

// A signed catalog of `apps`, each with its zip, put on the stand-in host.
// `issued`, when set, is when it was made (seconds since 1970).
void Publish(FakeNet& net, int64_t sequence, const std::vector<PublishedApp>& apps,
             const std::vector<std::string>& pulled = {}, int64_t issued = 0)
{
    std::string json = "{\"format\":1,\"sequence\":" + std::to_string(sequence) +
                       (issued ? ",\"issued\":" + std::to_string(issued) : std::string()) + ",\"apps\":[";
    for (size_t i = 0; i < apps.size(); ++i)
    {
        const PublishedApp& a = apps[i];
        const std::string path = "apps/" + a.id + "/" + std::to_string(a.versionCode) + "/anbernic-rg40xxh.zip";
        json += (i ? "," : "") + std::string("{\"id\":\"") + a.id + "\",\"name\":\"Game " + a.id +
                "\",\"developer\":\"dev\",\"version\":\"1." + std::to_string(a.versionCode) +
                "\",\"versionCode\":" + std::to_string(a.versionCode) +
                ",\"category\":\"game\",\"files\":[{\"target\":\"anbernic-rg40xxh\",\"path\":\"" + path +
                "\",\"sizeBytes\":" + std::to_string(a.zip.size()) + ",\"sha256\":\"" + Sha(a.zip) + "\"" +
                (a.notOn.empty() ? "" : ",\"notOn\":\"" + a.notOn + "\"") + "}]}";
        net.files[std::string(kHost) + "/" + path] = a.zip;
    }
    json += "]";
    if (!pulled.empty())
    {
        json += ",\"pulled\":[";
        for (size_t i = 0; i < pulled.size(); ++i)
        {
            json += (i ? "," : "") + std::string("{\"id\":\"") + pulled[i] + "\",\"reason\":\"It broke saves.\"}";
        }
        json += "]";
    }
    json += "}";
    net.files[std::string(kHost) + "/catalog.json"] = json;
    net.files[std::string(kHost) + "/catalog.json.sig"] = DekiStore::SignCatalog(json, kSeed);
}

const DeviceProfile& Rg40xxH()
{
    return *FindDevice("anbernic-rg40xxh");
}

StoreConfig Config(const std::string& data)
{
    StoreConfig config;
    config.dataFolder = data;
    config.host = kHost;
    config.device = Rg40xxH();
    config.keys = TrustedKeys(config.keyCount);
    config.minimumSequence = 1;
    return config;
}

// Runs the model until `done` or a second has passed.
template <typename F>
bool Pump(StoreModel& model, F done)
{
    for (int i = 0; i < 200; ++i)
    {
        model.Update();
        if (done())
        {
            return true;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    return false;
}

}  // namespace

// --- Keys ---

TEST(StoreKeys, TheTestKeyIsTheOneMadeFromItsSeed)
{
    size_t count = 0;
    const DekiStore::TrustedKey* keys = TrustedKeys(count);
    ASSERT_EQ(count, 3u) << "the two store keys and, in this build, the test key";
    uint8_t publicKey[DekiStore::kEd25519KeySize];
    DekiStore::Ed25519PublicKey(kSeed, publicKey);
    EXPECT_EQ(std::memcmp(publicKey, keys[2].bytes, sizeof(publicKey)), 0);
    EXPECT_EQ(DekiStore::ToHex(keys[0].bytes, 32), "61252a96ba7953dcc2f34d142fd56b936a98416f4713635f7f3a6ac9c0d93de1");
    EXPECT_EQ(DekiStore::ToHex(keys[1].bytes, 32), "04644a78e72b5e92e64f9f47152cd1cd6805ca8e921a70332df79ded84b18940");
}

// --- The catalog kept on the device ---

TEST(CatalogCache, ANewerCatalogIsKeptAndAnOlderOneRefused)
{
    TempFolder data;
    FakeNet net;
    size_t count = 0;
    const DekiStore::TrustedKey* keys = TrustedKeys(count);
    Publish(net, 5, { { "com.example.one", 1, AppZip("com.example.one", 1) } });

    CatalogCache cache(data.Path(), keys, count, 1);
    EXPECT_FALSE(cache.LoadKept());
    std::string why;
    EXPECT_EQ(cache.Refresh(net, kHost, why), RefreshResult::Updated);
    ASSERT_NE(cache.Current(), nullptr);
    EXPECT_EQ(cache.Current()->apps.size(), 1u);
    EXPECT_EQ(cache.Refresh(net, kHost, why), RefreshResult::Same);

    // A new start reads the kept one, without a network.
    CatalogCache again(data.Path(), keys, count, 1);
    EXPECT_TRUE(again.LoadKept());
    EXPECT_EQ(again.LastSequence(), 5);

    // An older catalog is refused, and so is one signed by another key.
    Publish(net, 4, {});
    EXPECT_EQ(again.Refresh(net, kHost, why), RefreshResult::Refused);
    EXPECT_NE(why.find("older"), std::string::npos) << why;
    Publish(net, 6, {});
    const uint8_t otherSeed[32] = { 8 };
    net.files[std::string(kHost) + "/catalog.json.sig"] =
        DekiStore::SignCatalog(net.files[std::string(kHost) + "/catalog.json"], otherSeed);
    EXPECT_EQ(again.Refresh(net, kHost, why), RefreshResult::Refused);
    EXPECT_EQ(again.Current()->sequence, 5) << "the catalog in use is kept";

    // An older catalog put back in the data folder by hand is refused too:
    // the sequence is kept on its own.
    Publish(net, 3, {});
    WriteAll(data.Path("catalog.json"), net.files[std::string(kHost) + "/catalog.json"]);
    WriteAll(data.Path("catalog.json.sig"), net.files[std::string(kHost) + "/catalog.json.sig"]);
    CatalogCache third(data.Path(), keys, count, 1);
    EXPECT_FALSE(third.LoadKept());

    net.offline = true;
    EXPECT_EQ(again.Refresh(net, kHost, why), RefreshResult::Offline);
}

TEST(CatalogCache, NothingBelowTheBuiltInMinimumIsTaken)
{
    TempFolder data;
    FakeNet net;
    size_t count = 0;
    const DekiStore::TrustedKey* keys = TrustedKeys(count);
    Publish(net, 9, {});
    CatalogCache cache(data.Path(), keys, count, 10);
    std::string why;
    EXPECT_EQ(cache.Refresh(net, kHost, why), RefreshResult::Refused);
}

TEST(CatalogCache, AnOlderCatalogIsRefusedWhenTheSequenceFileIsLost)
{
    // On FAT, replacing a file deletes the old one before the new one is
    // renamed in: a cut between the two leaves none. The device must still
    // refuse a catalog older than the one it accepted.
    TempFolder data;
    size_t count = 0;
    const DekiStore::TrustedKey* keys = TrustedKeys(count);
    const auto catalog = [](int64_t sequence)
    { return "{\"format\":1,\"sequence\":" + std::to_string(sequence) + ",\"apps\":[]}"; };
    const auto signedAnswer = [&](int64_t sequence, NetResponse& text, NetResponse& signature)
    {
        text = { 200, catalog(sequence) };
        signature = { 200, DekiStore::SignCatalog(catalog(sequence), kSeed) };
    };
    NetResponse text;
    NetResponse signature;
    std::string why;
    {
        CatalogCache cache(data.Path(), keys, count, 1);
        signedAnswer(5, text, signature);
        ASSERT_EQ(cache.Accept(text, signature, why), RefreshResult::Updated);
    }

    // One of the two sequence files lost.
    RemoveFile(data.Path("last-sequence"));
    {
        CatalogCache cache(data.Path(), keys, count, 1);
        ASSERT_TRUE(cache.LoadKept());
        EXPECT_EQ(cache.LastSequence(), 5);
        signedAnswer(3, text, signature);
        EXPECT_EQ(cache.Accept(text, signature, why), RefreshResult::Refused) << why;
        EXPECT_EQ(cache.Current()->sequence, 5);
    }

    // Both lost: the kept catalog's own sequence is the floor.
    RemoveFile(data.Path("last-sequence-2"));
    {
        CatalogCache cache(data.Path(), keys, count, 1);
        ASSERT_TRUE(cache.LoadKept());
        EXPECT_EQ(cache.LastSequence(), 5);
        signedAnswer(3, text, signature);
        EXPECT_EQ(cache.Accept(text, signature, why), RefreshResult::Refused) << why;
        signedAnswer(6, text, signature);
        EXPECT_EQ(cache.Accept(text, signature, why), RefreshResult::Updated) << why;
    }

    // The catalog lost as well, with one sequence file left.
    RemoveFile(data.Path("last-sequence"));
    RemoveFile(data.Path("catalog.json"));
    {
        CatalogCache cache(data.Path(), keys, count, 1);
        EXPECT_FALSE(cache.LoadKept());
        EXPECT_EQ(cache.LastSequence(), 6);
        signedAnswer(4, text, signature);
        EXPECT_EQ(cache.Accept(text, signature, why), RefreshResult::Refused) << why;
    }
}

// --- App zips ---

TEST(StoredZip, AGoodZipReadsAndEveryBadKindIsRefused)
{
    TempFolder folder;
    WriteAll(folder.Path("good.zip"), AppZip("com.example.game", 1));
    StoredZip zip;
    std::string why;
    ASSERT_TRUE(zip.Open(folder.Path("good.zip"), why)) << why;
    ASSERT_NE(zip.Find("DekiGame"), nullptr);
    EXPECT_TRUE(zip.Find("DekiGame")->executable);
    std::string text;
    EXPECT_TRUE(zip.Read(*zip.Find("flash/project_data.bin"), 100, text, why));
    EXPECT_EQ(text, "data v1");

    const std::vector<std::pair<const char*, std::vector<ZipFile>>> bad = {
        { "outside", { { "../escape", "x" } } },
        { "absolute", { { "/etc/passwd", "x" } } },
        { "backslash", { { "flash\\..\\x", "x" } } },
        { "drive", { { "C:/x", "x" } } },
        { "script", { { "start.sh", "x" } } },
        { "python", { { "flash/run.PY", "x" } } },
        { "compressed", { { "DekiGame", "x", 0100755, 8 } } },
        { "twice", { { "Flash/a", "x" }, { "flash/A", "y" } } },
        { "link", { { "DekiGame", "/bin/sh", 0120777 } } },
        { "dot", { { "flash/./x", "x" } } },
    };
    for (const auto& [name, files] : bad)
    {
        WriteAll(folder.Path("bad.zip"), MakeZip(files));
        EXPECT_FALSE(zip.Open(folder.Path("bad.zip"), why)) << name;
    }
    WriteAll(folder.Path("bad.zip"), "not a zip at all");
    EXPECT_FALSE(zip.Open(folder.Path("bad.zip"), why));

    // Files that share their bytes: "b" lies inside the bytes of "a", so the
    // zip would write them twice. A thousand such entries over one large file
    // would fill the card from a small download.
    const std::string inner = MakeZip({ { "b", "x" } }).substr(0, 30 + 1 + 1);
    WriteAll(folder.Path("bad.zip"), MakeZip({ { "a", inner }, { "b", "x", 0100644, 0, 30 + 1 } }));
    EXPECT_FALSE(zip.Open(folder.Path("bad.zip"), why));
    EXPECT_NE(why.find("share"), std::string::npos) << why;
    EXPECT_TRUE(zip.Entries().empty());

    // A byte changed inside a file is found by its checksum.
    std::string changed = AppZip("com.example.game", 1);
    changed[changed.find("data v1")] = 'D';
    WriteAll(folder.Path("changed.zip"), changed);
    ASSERT_TRUE(zip.Open(folder.Path("changed.zip"), why));
    fs::create_directories(PathOf(folder.Path("out")));
    EXPECT_FALSE(zip.ExtractAll(folder.Path("out"), why));
}

// --- Installing on an Anbernic card ---

TEST(AnbernicInstall, AnAppGoesInWithItsScriptAndPicture)
{
    TempFolder card;
    const std::string apps = card.Path("Roms/APPS");
    fs::create_directories(PathOf(apps));
    WriteAll(card.Path("game.zip"), AppZip("com.example.game", 1));
    DekiStore::CatalogApp app;
    app.id = "com.example.game";
    app.name = "Tiny Farm: Deluxe!";
    app.versionCode = 1;

    AnbernicInstall install(apps);
    std::string place;
    std::string why;
    ASSERT_TRUE(install.Install(card.Path("game.zip"), app, nullptr, place, why)) << why;
    EXPECT_EQ(place, "Tiny_Farm__Deluxe");
    EXPECT_EQ(ReadAll(apps + "/Tiny_Farm__Deluxe/DekiGame"), "\x7f"
                                                             "ELF game");
    EXPECT_EQ(ReadAll(apps + "/Tiny_Farm__Deluxe/flash/project_data.bin"), "data v1");
    EXPECT_EQ(ReadAll(apps + "/Imgs/Tiny_Farm__Deluxe.png"), "png");
    const std::string script = ReadAll(apps + "/Tiny_Farm__Deluxe.sh");
    EXPECT_EQ(script, AnbernicInstall::LaunchScript(app.name, place));
    EXPECT_EQ(script.find('\r'), std::string::npos);
    EXPECT_NE(script.find("cd \"$(dirname \"$0\")/Tiny_Farm__Deluxe\""), std::string::npos);
    EXPECT_FALSE(fs::exists(PathOf(apps + "/.Tiny_Farm__Deluxe.store-install")));

    InstalledApp installed;
    installed.id = app.id;
    installed.place = place;
    EXPECT_TRUE(install.IsThere(installed));

    // An update replaces it in the same folder.
    WriteAll(card.Path("game2.zip"), AppZip("com.example.game", 2));
    app.versionCode = 2;
    std::string again;
    ASSERT_TRUE(install.Install(card.Path("game2.zip"), app, &installed, again, why)) << why;
    EXPECT_EQ(again, place);
    EXPECT_EQ(ReadAll(apps + "/Tiny_Farm__Deluxe/flash/project_data.bin"), "data v2");

    ASSERT_TRUE(install.Remove(installed, why));
    EXPECT_FALSE(fs::exists(PathOf(apps + "/Tiny_Farm__Deluxe")));
    EXPECT_FALSE(fs::exists(PathOf(apps + "/Tiny_Farm__Deluxe.sh")));
    EXPECT_FALSE(fs::exists(PathOf(apps + "/Imgs/Tiny_Farm__Deluxe.png")));
}

TEST(AnbernicInstall, WhatTheStoreDidNotPutThereIsLeftAlone)
{
    TempFolder card;
    const std::string apps = card.Path("Roms/APPS");
    // An app of the same name the editor installed, and one of another store app.
    WriteAll(apps + "/Game.sh", "#!/bin/sh\n# Made with Deki: the Deki Editor replaces this script\n");
    WriteAll(apps + "/Game/DekiGame", "the editor's");
    WriteAll(card.Path("game.zip"), AppZip("com.example.game", 1));
    DekiStore::CatalogApp app;
    app.id = "com.example.game";
    app.name = "Game";
    app.versionCode = 1;
    AnbernicInstall install(apps);
    std::string place;
    std::string why;
    ASSERT_TRUE(install.Install(card.Path("game.zip"), app, nullptr, place, why)) << why;
    EXPECT_EQ(place, "Game_2");
    EXPECT_EQ(ReadAll(apps + "/Game/DekiGame"), "the editor's");
    EXPECT_NE(ReadAll(apps + "/Game.sh").find("Deki Editor"), std::string::npos);

    // Removing an app whose folder is not the store's takes nothing.
    InstalledApp notOurs;
    notOurs.id = app.id;
    notOurs.place = "Game";
    EXPECT_TRUE(install.Remove(notOurs, why));
    EXPECT_TRUE(fs::exists(PathOf(apps + "/Game/DekiGame")));

    // A zip that says it is another app is not installed.
    WriteAll(card.Path("other.zip"), AppZip("com.example.other", 1));
    EXPECT_FALSE(install.Install(card.Path("other.zip"), app, nullptr, place, why));
}

TEST(AnbernicInstall, FolderNamesAreSafeOnACard)
{
    EXPECT_EQ(AnbernicInstall::FolderName("Tiny Farm"), "Tiny_Farm");
    EXPECT_EQ(AnbernicInstall::FolderName("ゲーム"), "App");
    EXPECT_EQ(AnbernicInstall::FolderName("Imgs"), "App");
    EXPECT_EQ(AnbernicInstall::FolderName("../.."), "App");
    EXPECT_EQ(AnbernicInstall::FolderName(std::string(80, 'a')).size(), 48u);
    // A name that would break the script's comment stays on one line.
    EXPECT_EQ(AnbernicInstall::LaunchScript("a\nrm -rf /", "a").find("\nrm -rf /"), std::string::npos);
}

// --- The whole store ---

TEST(StoreModel, BrowseInstallUpdateAndRemove)
{
    TempFolder root;
    const std::string apps = root.Path("card/Roms/APPS");
    fs::create_directories(PathOf(apps));
    FakeNet net;
    Publish(net, 2,
            { { "com.example.farm", 1, AppZip("com.example.farm", 1) },
              { "com.example.notforyou", 1, AppZip("com.example.notforyou", 1), "anbernic-rg40xxh" } });
    AnbernicInstall install(apps);
    StoreModel model(Config(root.Path("data")), net, install);
    model.Start();
    ASSERT_TRUE(Pump(model, [&] { return model.HasCatalog() && !model.Refreshing(); }));

    // Only what runs here is on the shelf.
    auto rows = model.Rows();
    ASSERT_EQ(rows.size(), 1u);
    EXPECT_EQ(rows[0].id, "com.example.farm");
    EXPECT_EQ(rows[0].state, AppState::Available);
    EXPECT_TRUE(rows[0].isGame);

    ASSERT_TRUE(model.Install("com.example.farm"));
    ASSERT_TRUE(Pump(model, [&] { return !model.Busy() && model.Rows()[0].state == AppState::Installed; }))
        << model.Message();
    EXPECT_EQ(model.Message(), "Game com.example.farm was installed.");
    EXPECT_TRUE(fs::exists(PathOf(apps + "/Game_com_example_farm/DekiGame")));

    // A newer version in a newer catalog is an update.
    Publish(net, 3, { { "com.example.farm", 2, AppZip("com.example.farm", 2) } });
    model.StartRefresh();
    ASSERT_TRUE(Pump(model, [&] { return model.Rows()[0].state == AppState::UpdateAvailable; }));
    ASSERT_TRUE(model.Install("com.example.farm"));
    ASSERT_TRUE(Pump(model, [&] { return !model.Busy() && model.Rows()[0].state == AppState::Installed; }));
    EXPECT_EQ(ReadAll(apps + "/Game_com_example_farm/flash/project_data.bin"), "data v2");

    // The installed list is kept: a new start knows it.
    {
        StoreModel again(Config(root.Path("data")), net, install);
        again.Start();
        ASSERT_TRUE(Pump(again, [&] { return !again.Refreshing(); }));
        EXPECT_EQ(again.Rows()[0].state, AppState::Installed);
    }

    ASSERT_TRUE(model.Remove("com.example.farm"));
    ASSERT_TRUE(Pump(model, [&] { return !model.Busy() && model.Rows()[0].state == AppState::Available; }));
    EXPECT_FALSE(fs::exists(PathOf(apps + "/Game_com_example_farm")));
}

TEST(StoreModel, AFileThatIsNotTheOneSignedIsNotInstalled)
{
    TempFolder root;
    const std::string apps = root.Path("card/Roms/APPS");
    fs::create_directories(PathOf(apps));
    FakeNet net;
    Publish(net, 2, { { "com.example.farm", 1, AppZip("com.example.farm", 1) } });
    // The host serves other bytes than the catalog names.
    net.files[std::string(kHost) + "/apps/com.example.farm/1/anbernic-rg40xxh.zip"] = AppZip("com.example.farm", 1,
                                                                                             "\x7f"
                                                                                             "ELF evil");
    AnbernicInstall install(apps);
    StoreModel model(Config(root.Path("data")), net, install);
    model.Start();
    ASSERT_TRUE(Pump(model, [&] { return model.HasCatalog(); }));
    ASSERT_TRUE(model.Install("com.example.farm"));
    ASSERT_TRUE(Pump(model, [&] { return !model.Busy() && !model.Message().empty(); }));
    EXPECT_NE(model.Message().find("not the one the store signed"), std::string::npos) << model.Message();
    EXPECT_EQ(model.Rows()[0].state, AppState::Available);
    EXPECT_TRUE(fs::is_empty(PathOf(apps)));
}

TEST(StoreModel, APulledAppIsRemovedAndAnAppDeletedByHandIsForgotten)
{
    TempFolder root;
    const std::string apps = root.Path("card/Roms/APPS");
    fs::create_directories(PathOf(apps));
    FakeNet net;
    Publish(net, 2,
            { { "com.example.farm", 1, AppZip("com.example.farm", 1) },
              { "com.example.bad", 1, AppZip("com.example.bad", 1) } });
    AnbernicInstall install(apps);
    StoreModel model(Config(root.Path("data")), net, install);
    model.Start();
    ASSERT_TRUE(Pump(model, [&] { return model.HasCatalog(); }));
    for (const char* id : { "com.example.farm", "com.example.bad" })
    {
        ASSERT_TRUE(model.Install(id));
        ASSERT_TRUE(Pump(model, [&] { return !model.Busy(); }));
    }

    // The store pulls one: it goes, with the reason said.
    Publish(net, 3, { { "com.example.farm", 1, AppZip("com.example.farm", 1) } }, { "com.example.bad" });
    model.StartRefresh();
    ASSERT_TRUE(Pump(model, [&] { return !fs::exists(PathOf(apps + "/Game_com_example_bad")) && !model.Busy(); }));
    EXPECT_NE(model.Message().find("It broke saves."), std::string::npos) << model.Message();
    EXPECT_EQ(model.Rows().size(), 1u);

    // Deleted by hand: a new start forgets it.
    fs::remove_all(PathOf(apps + "/Game_com_example_farm"));
    StoreModel again(Config(root.Path("data")), net, install);
    again.Start();
    ASSERT_TRUE(Pump(again, [&] { return !again.Refreshing(); }));
    EXPECT_EQ(again.Rows()[0].state, AppState::Available);
}

TEST(StoreModel, OfflineTheStoreShowsWhatItKept)
{
    TempFolder root;
    FakeNet net;
    Publish(net, 2, { { "com.example.farm", 1, AppZip("com.example.farm", 1) } });
    AnbernicInstall install(root.Path("apps"));
    {
        StoreModel model(Config(root.Path("data")), net, install);
        model.Start();
        ASSERT_TRUE(Pump(model, [&] { return model.HasCatalog(); }));
    }
    net.offline = true;
    StoreModel model(Config(root.Path("data")), net, install);
    model.Start();
    ASSERT_TRUE(Pump(model, [&] { return !model.Refreshing() && !model.Message().empty(); }));
    EXPECT_EQ(model.Message(), "Offline, showing the store as it was last time: the store could not be reached.");
    EXPECT_EQ(model.Rows().size(), 1u);
}

TEST(StoreModel, AnOldCatalogIsShownWithItsAge)
{
    EXPECT_EQ(CatalogAgeDays(1795000000, 1795000000 + 40 * 86400 + 5), 40);
    EXPECT_EQ(CatalogAgeDays(0, 1795000000), -1) << "no date in the catalog";
    EXPECT_EQ(CatalogAgeDays(1795000000, 86400), -1) << "a clock that was never set";
    EXPECT_EQ(CatalogAgeDays(1795000000, 1795000000 - 60), -1) << "a clock behind the catalog";

    // A host that keeps serving the same catalog: still taken, with a warning.
    const int64_t issued = 1795000000;
    TempFolder root;
    FakeNet net;
    Publish(net, 2, { { "com.example.farm", 1, AppZip("com.example.farm", 1) } }, {}, issued);
    AnbernicInstall install(root.Path("apps"));
    int64_t now = issued + 40 * 86400;
    StoreConfig config = Config(root.Path("data"));
    config.now = [&] { return now; };
    {
        StoreModel model(config, net, install);
        model.Start();
        ASSERT_TRUE(Pump(model, [&] { return !model.Refreshing() && model.HasCatalog(); }));
        EXPECT_EQ(model.Message(), "The store's list is 40 days old: updates and removals may be missing.");
        EXPECT_EQ(model.Rows().size(), 1u);
    }

    // Offline, the age is said.
    net.offline = true;
    now = issued + 3 * 86400;
    {
        StoreModel model(config, net, install);
        model.Start();
        ASSERT_TRUE(Pump(model, [&] { return !model.Refreshing() && !model.Message().empty(); }));
        EXPECT_EQ(model.Message(), "Offline, showing the store as it was 3 days ago: the store could not be reached.");
    }

    // A new enough one says nothing.
    net.offline = false;
    now = issued + 29 * 86400;
    StoreModel model(config, net, install);
    model.Start();
    ASSERT_TRUE(Pump(model, [&] { return !model.Refreshing(); }));
    EXPECT_EQ(model.Message(), "");
}
