// The store owner's side: making a key file and signing a catalog with it.
//
// These guard against mistakes that cannot be undone. A key file is never
// written over, because the key is the one secret the store rests on.
// Nothing is signed that a device would refuse. And a sequence only moves up
// from a previous catalog whose own signature checks out, by a small step: a
// signed catalog with a wrong sequence, once published, locks devices out.

#include <gtest/gtest.h>

#include <Hash.h>
#include <StoreCatalog.h>

#include <StoreKeyFile.h>
#include <StorePublish.h>

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>

using namespace DekiStore;
namespace fs = std::filesystem;

namespace
{

class StorePublish : public ::testing::Test
{
protected:
    void SetUp() override
    {
        m_Folder = fs::temp_directory_path() / "deki-store-tests";
        fs::remove_all(m_Folder);
        fs::create_directories(m_Folder);
    }
    void TearDown() override { fs::remove_all(m_Folder); }

    std::string Path(const char* name) const { return (m_Folder / name).string(); }

    void Write(const std::string& path, const std::string& text) const
    {
        std::ofstream file(path, std::ios::binary | std::ios::trunc);
        file << text;
    }

    std::string Read(const std::string& path) const
    {
        std::string text;
        std::string error;
        EXPECT_TRUE(ReadWholeFile(path, 1 << 20, text, error)) << error;
        return text;
    }

    static std::string CatalogText(int64_t sequence, const std::string& rest = "")
    {
        return "{\"format\":1,\"sequence\":" + std::to_string(sequence) + ",\"apps\":[]" + rest + "}";
    }

    // Makes a key named `name` and returns its public key as hex.
    std::string MakeKey(const char* name)
    {
        uint8_t publicKey[kEd25519KeySize];
        std::string error;
        EXPECT_TRUE(CreateKeyFile(Path(name), KeyProtection::Plain, publicKey, error)) << error;
        return ToHex(publicKey, sizeof(publicKey));
    }

    // A request to sign catalog.json with store.key as the store's first catalog.
    SignRequest First() const
    {
        SignRequest request;
        request.catalogPath = Path("catalog.json");
        request.keyPath = Path("store.key");
        request.signaturePath = Path("catalog.json.sig");
        request.first = true;
        return request;
    }

    // A request to sign catalog.json as the one after previous.json.
    SignRequest Next() const
    {
        SignRequest request = First();
        request.first = false;
        request.previousCatalogPath = Path("previous.json");
        return request;
    }

    // Writes previous.json at `sequence` and signs it with `keyName`.
    void PublishPrevious(int64_t sequence, const char* keyName = "store.key")
    {
        Write(Path("previous.json"), CatalogText(sequence));
        SignRequest request;
        request.catalogPath = Path("previous.json");
        request.keyPath = Path(keyName);
        request.signaturePath = Path("previous.json.sig");
        request.first = true;
        SignedCatalogInfo info;
        std::string error;
        ASSERT_TRUE(SignCatalogFile(request, info, error)) << error;
    }

    fs::path m_Folder;
};

}  // namespace

// --- Key files ---

TEST_F(StorePublish, APlainKeyLoadsBackAsTheSameKey)
{
    const std::string publicKey = MakeKey("backup.key");
    uint8_t seed[kEd25519SeedSize];
    std::string error;
    ASSERT_TRUE(LoadKeyFile(Path("backup.key"), seed, error)) << error;
    uint8_t again[kEd25519KeySize];
    Ed25519PublicKey(seed, again);
    EXPECT_EQ(ToHex(again, sizeof(again)), publicKey);
}

TEST_F(StorePublish, AnAccountKeyLoadsBackAndHidesTheSecret)
{
    uint8_t publicKey[kEd25519KeySize];
    std::string error;
    if (!AccountProtectionAvailable())
    {
        EXPECT_FALSE(CreateKeyFile(Path("daily.key"), KeyProtection::Account, publicKey, error));
        EXPECT_FALSE(fs::exists(Path("daily.key")));
        return;
    }
    ASSERT_TRUE(CreateKeyFile(Path("daily.key"), KeyProtection::Account, publicKey, error)) << error;

    uint8_t seed[kEd25519SeedSize];
    ASSERT_TRUE(LoadKeyFile(Path("daily.key"), seed, error)) << error;
    uint8_t again[kEd25519KeySize];
    Ed25519PublicKey(seed, again);
    EXPECT_EQ(ToHex(again, sizeof(again)), ToHex(publicKey, sizeof(publicKey)));

    // The file holds the locked form, not the secret.
    EXPECT_EQ(Read(Path("daily.key")).find(ToHex(seed, sizeof(seed))), std::string::npos);
}

TEST_F(StorePublish, TwoKeysAreDifferent)
{
    EXPECT_NE(MakeKey("a.key"), MakeKey("b.key"));
}

TEST_F(StorePublish, AKeyFileIsNeverWrittenOver)
{
    MakeKey("store.key");
    const std::string before = Read(Path("store.key"));

    uint8_t other[kEd25519KeySize];
    std::string error;
    EXPECT_FALSE(CreateKeyFile(Path("store.key"), KeyProtection::Plain, other, error));
    EXPECT_NE(error.find("exists already"), std::string::npos) << error;
    EXPECT_EQ(Read(Path("store.key")), before);

    // Nor is any other file that happens to be there.
    Write(Path("notes.txt"), "keep me");
    EXPECT_FALSE(CreateKeyFile(Path("notes.txt"), KeyProtection::Plain, other, error));
    EXPECT_EQ(Read(Path("notes.txt")), "keep me");
}

#ifndef _WIN32
TEST_F(StorePublish, AKeyFileIsItsOwnersAlone)
{
    MakeKey("store.key");
    const fs::perms perms = fs::status(Path("store.key")).permissions();
    EXPECT_EQ(perms & (fs::perms::group_all | fs::perms::others_all), fs::perms::none);
}
#endif

TEST_F(StorePublish, RefusesAFileThatIsNotAKey)
{
    uint8_t seed[kEd25519SeedSize];
    std::string error;
    EXPECT_FALSE(LoadKeyFile(Path("missing.key"), seed, error));

    Write(Path("text.key"), "hello\nplain\n00\n");
    EXPECT_FALSE(LoadKeyFile(Path("text.key"), seed, error));
    Write(Path("short.key"), "deki-store-key 1\nplain\nabcd\n");
    EXPECT_FALSE(LoadKeyFile(Path("short.key"), seed, error));
    Write(Path("other.key"), "deki-store-key 1\nvault\nabcd\n");
    EXPECT_FALSE(LoadKeyFile(Path("other.key"), seed, error));
}

// --- Signing a catalog ---

TEST_F(StorePublish, SignsACatalogADeviceThenAccepts)
{
    const std::string publicKey = MakeKey("store.key");
    Write(Path("catalog.json"), CatalogText(1, ",\"pulled\":[{\"id\":\"com.example.bad\"}]"));

    SignedCatalogInfo info;
    std::string error;
    ASSERT_TRUE(SignCatalogFile(First(), info, error)) << error;
    EXPECT_EQ(info.sequence, 1);
    EXPECT_EQ(info.previousSequence, 0);
    EXPECT_EQ(info.appCount, 0);
    EXPECT_EQ(info.publicKey, publicKey);
    // What the catalog removes is reported, so the owner sees it before publishing.
    ASSERT_EQ(info.pulledIds.size(), size_t{ 1 });
    EXPECT_EQ(info.pulledIds[0], "com.example.bad");

    TrustedKey key;
    ASSERT_TRUE(FromHex(info.publicKey, key.bytes, sizeof(key.bytes)));
    Catalog catalog;
    EXPECT_EQ(ReadCatalog(Read(Path("catalog.json")), Read(Path("catalog.json.sig")), &key, 1, 0, catalog),
              CatalogResult::Ok);
}

TEST_F(StorePublish, RefusesToSignACatalogADeviceWouldRefuse)
{
    MakeKey("store.key");
    SignedCatalogInfo info;
    std::string error;
    for (const char* text : { "{\"format\":1,\"sequence\":1,\"apps\":[{\"id\":\"../x\"}]}", "not json",
                              "{\"format\":1,\"sequence\":1,\"sequence\":2,\"apps\":[]}",
                              "{\"format\":1,\"sequence\":1,\"apps\":[],\"pulled\":\"com.example.bad\"}" })
    {
        Write(Path("catalog.json"), text);
        EXPECT_FALSE(SignCatalogFile(First(), info, error)) << text;
        EXPECT_FALSE(fs::exists(Path("catalog.json.sig"))) << text;
    }
}

TEST_F(StorePublish, RefusesAPaidAppUntilTheStoreSellsThem)
{
    MakeKey("store.key");
    SignedCatalogInfo info;
    std::string error;
    const std::string file = "{\"target\":\"tactility-esp32s3\",\"path\":\"apps/com.example.game/3/game.app\","
                             "\"sizeBytes\":10,\"sha256\":\"" +
                             std::string(64, 'a') + "\"";
    const auto app = [&](const std::string& price, const std::string& download)
    {
        return "{\"id\":\"com.example.game\",\"name\":\"Game\",\"developer\":\"Example\",\"version\":\"1.0\","
               "\"versionCode\":1,\"category\":\"game\",\"priceCents\":" +
               price + ",\"files\":[" + file + ",\"download\":\"" + download + "\"}]}";
    };
    const auto catalog = [](const std::string& apps)
    { return "{\"format\":1,\"sequence\":1,\"apps\":[" + apps + "]}"; };

    for (const std::string& paid : { app("299", "public"), app("0", "owned"), app("299", "owned") })
    {
        Write(Path("catalog.json"), catalog(paid));
        EXPECT_FALSE(SignCatalogFile(First(), info, error)) << paid;
        EXPECT_NE(error.find("com.example.game"), std::string::npos) << error;
        EXPECT_FALSE(fs::exists(Path("catalog.json.sig"))) << paid;
    }
    Write(Path("catalog.json"), catalog(app("0", "public")));
    EXPECT_TRUE(SignCatalogFile(First(), info, error)) << error;
    EXPECT_EQ(info.appCount, 1);
}

TEST_F(StorePublish, RefusesAMisspeltMemberName)
{
    // A device would skip "puled" and remove nothing.
    MakeKey("store.key");
    Write(Path("catalog.json"), CatalogText(1, ",\"puled\":[{\"id\":\"com.example.bad\"}]"));
    SignedCatalogInfo info;
    std::string error;
    EXPECT_FALSE(SignCatalogFile(First(), info, error));
    EXPECT_FALSE(fs::exists(Path("catalog.json.sig")));
}

TEST_F(StorePublish, ASequenceGoesUpFromThePreviousCatalog)
{
    MakeKey("store.key");
    PublishPrevious(5);
    SignedCatalogInfo info;
    std::string error;

    for (int sequence : { 4, 5 })
    {
        Write(Path("catalog.json"), CatalogText(sequence));
        EXPECT_FALSE(SignCatalogFile(Next(), info, error)) << sequence;
        EXPECT_FALSE(fs::exists(Path("catalog.json.sig"))) << sequence;
    }
    Write(Path("catalog.json"), CatalogText(6));
    ASSERT_TRUE(SignCatalogFile(Next(), info, error)) << error;
    EXPECT_EQ(info.sequence, 6);
    EXPECT_EQ(info.previousSequence, 5);
}

TEST_F(StorePublish, NeedsThePreviousCatalogOrToBeToldItIsTheFirst)
{
    MakeKey("store.key");
    Write(Path("catalog.json"), CatalogText(6));
    SignedCatalogInfo info;
    std::string error;

    // Neither: without it nothing checks that the sequence goes up.
    SignRequest neither = First();
    neither.first = false;
    EXPECT_FALSE(SignCatalogFile(neither, info, error));
    // Both: one of them is a mistake.
    PublishPrevious(5);
    SignRequest both = Next();
    both.first = true;
    EXPECT_FALSE(SignCatalogFile(both, info, error));
    EXPECT_FALSE(fs::exists(Path("catalog.json.sig")));
}

TEST_F(StorePublish, RefusesAJumpThatCouldNotBeTakenBack)
{
    // 120000 typed for 12. Devices would then refuse everything up to it.
    MakeKey("store.key");
    PublishPrevious(11);
    SignedCatalogInfo info;
    std::string error;
    Write(Path("catalog.json"), CatalogText(11 + kMaxSignStep + 1));
    EXPECT_FALSE(SignCatalogFile(Next(), info, error));
    EXPECT_FALSE(fs::exists(Path("catalog.json.sig")));
    Write(Path("catalog.json"), CatalogText(11 + kMaxSignStep));
    EXPECT_TRUE(SignCatalogFile(Next(), info, error)) << error;

    // The first catalog too.
    Write(Path("catalog.json"), CatalogText(kMaxSignStep + 1));
    EXPECT_FALSE(SignCatalogFile(First(), info, error));
}

TEST_F(StorePublish, ThePreviousCatalogMustBeOneTheOwnerSigned)
{
    // The previous catalog as a file host would hand it back after changing
    // it: a huge sequence, to make the owner sign past it.
    MakeKey("store.key");
    PublishPrevious(5);
    Write(Path("catalog.json"), CatalogText(6));
    SignedCatalogInfo info;
    std::string error;

    const std::string signature = Read(Path("previous.json.sig"));
    Write(Path("previous.json"), CatalogText(4));
    EXPECT_FALSE(SignCatalogFile(Next(), info, error));
    EXPECT_NE(error.find("previous catalog"), std::string::npos) << error;

    // Signed, but by somebody else.
    MakeKey("stranger.key");
    PublishPrevious(5, "stranger.key");
    EXPECT_FALSE(SignCatalogFile(Next(), info, error));

    // With no signature file at all.
    PublishPrevious(5);
    fs::remove(Path("previous.json.sig"));
    EXPECT_FALSE(SignCatalogFile(Next(), info, error));
    EXPECT_FALSE(fs::exists(Path("catalog.json.sig")));
    (void)signature;
}

TEST_F(StorePublish, ThePreviousCatalogMayHaveBeenSignedByTheBackupKey)
{
    MakeKey("store.key");
    const std::string backup = MakeKey("backup.key");
    PublishPrevious(5, "backup.key");
    Write(Path("catalog.json"), CatalogText(6));
    SignedCatalogInfo info;
    std::string error;

    EXPECT_FALSE(SignCatalogFile(Next(), info, error));
    SignRequest request = Next();
    request.otherKeys.push_back(backup);
    EXPECT_TRUE(SignCatalogFile(request, info, error)) << error;

    request.otherKeys = { "not hex" };
    EXPECT_FALSE(SignCatalogFile(request, info, error));
}

TEST_F(StorePublish, SignsTheBytesOnDiskLineEndsIncluded)
{
    // A catalog saved with Windows line ends is signed as it is, and the
    // same text with other line ends is another catalog.
    MakeKey("store.key");
    const std::string windows = "{\"format\":1,\r\n\"sequence\":5,\r\n\"apps\":[]}\r\n";
    Write(Path("catalog.json"), windows);
    SignedCatalogInfo info;
    std::string error;
    ASSERT_TRUE(SignCatalogFile(First(), info, error)) << error;

    TrustedKey key;
    ASSERT_TRUE(FromHex(info.publicKey, key.bytes, sizeof(key.bytes)));
    Catalog catalog;
    const std::string signature = Read(Path("catalog.json.sig"));
    EXPECT_EQ(ReadCatalog(windows, signature, &key, 1, 0, catalog), CatalogResult::Ok);
    const std::string unixEnds = "{\"format\":1,\n\"sequence\":5,\n\"apps\":[]}\n";
    EXPECT_EQ(ReadCatalog(unixEnds, signature, &key, 1, 0, catalog), CatalogResult::BadSignature);
}

// --- Hashing a file ---

TEST_F(StorePublish, HashesAFileAsACatalogListsIt)
{
    Write(Path("abc.bin"), "abc");
    std::string sha256;
    uint64_t size = 0;
    std::string error;
    ASSERT_TRUE(HashFile(Path("abc.bin"), sha256, size, error)) << error;
    EXPECT_EQ(size, uint64_t{ 3 });
    // FIPS 180-4's own example.
    EXPECT_EQ(sha256, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    EXPECT_FALSE(HashFile(Path("missing.bin"), sha256, size, error));
}
