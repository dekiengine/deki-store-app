// What a device accepts as the store's catalog. The order is the point: the
// signature is checked before a byte of the catalog is parsed, an unknown key
// is refused however good its signature, and an older catalog is refused so
// a removed app cannot come back.
//
// The second half pins the fields a signed catalog may hold and the JSON it
// may be written in. The signer is trusted, but a path that climbs out of
// the store's folder, a size past the limit, or text that two JSON readers
// understand differently must still never reach the code that installs.

#include <gtest/gtest.h>

#include <Hash.h>
#include <StoreCatalog.h>

#include <cstdint>
#include <map>
#include <string>

using namespace DekiStore;

namespace
{

// Two fixed secrets: the store's key and a stranger's.
const uint8_t kStoreSeed[kEd25519SeedSize] = { 1,  2,  3,  4,  5,  6,  7,  8,  9,  10, 11, 12, 13, 14, 15, 16,
                                               17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29, 30, 31, 32 };
const uint8_t kOtherSeed[kEd25519SeedSize] = { 99, 2,  3,  4,  5,  6,  7,  8,  9,  10, 11, 12, 13, 14, 15, 16,
                                               17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29, 30, 31, 32 };

const char* const kHash = "94aa74f9d4bdaf9e7c4b6c43cd26eea26b52a2a1efd8f6c45b35437a216b5f8e";

// Member name -> its value as JSON text. A value of kRemove leaves the
// member out.
using Fields = std::map<std::string, std::string>;
const char* const kRemove = "<remove>";

TrustedKey KeyOf(const uint8_t seed[kEd25519SeedSize])
{
    TrustedKey key;
    Ed25519PublicKey(seed, key.bytes);
    return key;
}

std::string Quoted(const std::string& text)
{
    return "\"" + text + "\"";
}

std::string Object(Fields fields, const Fields& changes)
{
    for (const auto& change : changes)
    {
        if (change.second == kRemove)
        {
            fields.erase(change.first);
        }
        else
        {
            fields[change.first] = change.second;
        }
    }
    std::string text = "{";
    for (const auto& field : fields)
    {
        text += (text.size() > 1 ? "," : "") + Quoted(field.first) + ":" + field.second;
    }
    return text + "}";
}

std::string File(const Fields& changes = {})
{
    return Object({ { "target", Quoted("tactility-esp32s3") },
                    { "path", Quoted("apps/com.example.game/3/game.app") },
                    { "sizeBytes", "123456" },
                    { "sha256", Quoted(kHash) },
                    { "download", Quoted("public") },
                    { "needs", Quoted("wifi bluetooth") },
                    { "minScreen", Quoted("320x240") },
                    { "testedOn", Quoted("lilygo-t-deck lilygo-t-deck-plus") },
                    { "notOn", Quoted("m5stack-cardputer") },
                    { "verifiedOn", Quoted("lilygo-t-deck") } },
                  changes);
}

std::string App(const Fields& changes = {})
{
    return Object({ { "id", Quoted("com.example.game") },
                    { "name", Quoted("Game") },
                    { "developer", Quoted("Example") },
                    { "summary", Quoted("One line.") },
                    { "version", Quoted("1.2.0") },
                    { "versionCode", "3" },
                    { "category", Quoted("game") },
                    { "priceCents", "0" },
                    { "files", "[" + File() + "]" } },
                  changes);
}

std::string AppWithFile(const Fields& fileChanges)
{
    return App({ { "files", "[" + File(fileChanges) + "]" } });
}

std::string CatalogText(const std::string& apps, int64_t sequence = 12, const std::string& rest = "")
{
    return "{\"format\":1,\"sequence\":" + std::to_string(sequence) + ",\"apps\":[" + apps + "]" + rest + "}";
}

CatalogResult Read(const std::string& text, Catalog& out, int64_t lastSequence = 0)
{
    const TrustedKey key = KeyOf(kStoreSeed);
    return ReadCatalog(text, SignCatalog(text, kStoreSeed), &key, 1, lastSequence, out);
}

CatalogResult Read(const std::string& text)
{
    Catalog catalog;
    return Read(text, catalog);
}

CatalogResult ReadStrictly(const std::string& text)
{
    Catalog catalog;
    const TrustedKey key = KeyOf(kStoreSeed);
    return ReadCatalogStrictly(text, SignCatalog(text, kStoreSeed), &key, 1, 0, catalog);
}

// A signature file made of fixed bytes, as someone with no secret would
// make it: `keyHex`, then "01 00 .. 00" and 32 zero bytes.
std::string ForgedSignature(const std::string& keyHex)
{
    return "deki-store-signature 1\n" + keyHex + "\n01" + std::string(126, '0') + "\n";
}

// A JSON escape for the character with this code, as four hex digits. Built
// from pieces so no tool that handles this file turns it into the character.
std::string Escape(const char* fourHexDigits)
{
    return std::string("\\") + "u" + fourHexDigits;
}

}  // namespace

// --- Signature first ---

TEST(StoreCatalog, ReadsASignedCatalog)
{
    Catalog catalog;
    const std::string rest = ",\"issued\":1795000000,\"pulled\":[{\"id\":\"com.example.bad\",\"reason\":\"Removed.\"}]";
    ASSERT_EQ(Read(CatalogText(App(), 12, rest), catalog), CatalogResult::Ok);
    EXPECT_EQ(catalog.sequence, 12);
    EXPECT_EQ(catalog.issuedAt, 1795000000);
    ASSERT_EQ(catalog.apps.size(), size_t{ 1 });

    const CatalogApp* app = catalog.FindApp("com.example.game");
    ASSERT_NE(app, nullptr);
    EXPECT_EQ(app->name, "Game");
    EXPECT_EQ(app->developer, "Example");
    EXPECT_EQ(app->version, "1.2.0");
    EXPECT_EQ(app->versionCode, 3);
    EXPECT_EQ(app->category, AppCategory::Game);
    EXPECT_EQ(app->priceCents, 0);

    const CatalogFile* file = app->FindFile("tactility-esp32s3");
    ASSERT_NE(file, nullptr);
    EXPECT_EQ(file->path, "apps/com.example.game/3/game.app");
    EXPECT_EQ(file->sizeBytes, 123456u);
    EXPECT_EQ(file->sha256, kHash);
    EXPECT_EQ(file->download, DownloadKind::Public);
    EXPECT_EQ(file->needs, "wifi bluetooth");
    EXPECT_EQ(file->minWidth, 320u);
    EXPECT_EQ(file->minHeight, 240u);
    EXPECT_EQ(file->testedOn, "lilygo-t-deck lilygo-t-deck-plus");
    EXPECT_EQ(file->notOn, "m5stack-cardputer");
    EXPECT_EQ(file->verifiedOn, "lilygo-t-deck");
    EXPECT_EQ(app->FindFile("anbernic-rg40xxh"), nullptr);

    EXPECT_TRUE(catalog.IsPulled("com.example.bad"));
    EXPECT_FALSE(catalog.IsPulled("com.example.game"));
}

TEST(StoreCatalog, RefusesACatalogChangedAfterSigning)
{
    const std::string text = CatalogText(App());
    const std::string signature = SignCatalog(text, kStoreSeed);
    const TrustedKey key = KeyOf(kStoreSeed);
    Catalog catalog;
    ASSERT_EQ(ReadCatalog(text, signature, &key, 1, 0, catalog), CatalogResult::Ok);

    // One character anywhere, even in white space a parser would ignore.
    for (size_t i = 0; i < text.size(); ++i)
    {
        std::string changed = text;
        changed[i] = changed[i] == 'x' ? 'y' : 'x';
        EXPECT_EQ(ReadCatalog(changed, signature, &key, 1, 0, catalog), CatalogResult::BadSignature) << i;
    }
    EXPECT_EQ(ReadCatalog(text + " ", signature, &key, 1, 0, catalog), CatalogResult::BadSignature);
}

TEST(StoreCatalog, RefusesAGoodSignatureFromAKeyItDoesNotTrust)
{
    const std::string text = CatalogText(App());
    const TrustedKey key = KeyOf(kStoreSeed);
    Catalog catalog;
    EXPECT_EQ(ReadCatalog(text, SignCatalog(text, kOtherSeed), &key, 1, 0, catalog), CatalogResult::UnknownKey);
    EXPECT_EQ(ReadCatalog(text, SignCatalog(text, kStoreSeed), nullptr, 0, 0, catalog), CatalogResult::UnknownKey);
}

TEST(StoreCatalog, RefusesASignatureFileThatNamesAKeyThatDidNotSign)
{
    // The stranger signs, then writes the store's key into the file.
    const std::string text = CatalogText(App());
    const std::string theirs = SignCatalog(text, kOtherSeed);
    const std::string ours = SignCatalog(text, kStoreSeed);
    const size_t keyStart = theirs.find('\n') + 1;
    const size_t keyEnd = theirs.find('\n', keyStart);
    const std::string forged =
        theirs.substr(0, keyStart) + ours.substr(keyStart, keyEnd - keyStart) + theirs.substr(keyEnd);
    const TrustedKey key = KeyOf(kStoreSeed);
    Catalog catalog;
    EXPECT_EQ(ReadCatalog(text, forged, &key, 1, 0, catalog), CatalogResult::BadSignature);
}

TEST(StoreCatalog, AcceptsEitherOfTwoTrustedKeys)
{
    // A device knows the daily key and the backup key.
    const std::string text = CatalogText(App());
    const TrustedKey keys[2] = { KeyOf(kStoreSeed), KeyOf(kOtherSeed) };
    Catalog catalog;
    EXPECT_EQ(ReadCatalog(text, SignCatalog(text, kStoreSeed), keys, 2, 0, catalog), CatalogResult::Ok);
    EXPECT_EQ(ReadCatalog(text, SignCatalog(text, kOtherSeed), keys, 2, 0, catalog), CatalogResult::Ok);
}

TEST(StoreCatalog, AKeySlotNobodyFilledIsNotAKeyAnyoneCanUse)
{
    // A store app built with room for two keys before the backup key exists:
    // the second slot is all zero. Zero is a point of the curve for which a
    // signature of fixed bytes passes for one text in four, so without this
    // refusal anyone could write a catalog and pad it with spaces until it
    // passed.
    const TrustedKey keys[2] = { KeyOf(kStoreSeed), TrustedKey{} };
    const std::string zeroKey(64, '0');
    const std::string evil = CatalogText(App({ { "id", Quoted("com.evil.app") } }), 9007199254740991);
    Catalog catalog;
    for (int padding = 0; padding < 64; ++padding)
    {
        const std::string text = evil + std::string(static_cast<size_t>(padding), ' ');
        EXPECT_EQ(ReadCatalog(text, ForgedSignature(zeroKey), keys, 2, 0, catalog), CatalogResult::UnknownKey)
            << padding;
    }
    EXPECT_TRUE(catalog.apps.empty());

    // The same for a trusted list that holds another of those values: the
    // neutral point, for which the fixed signature would pass every time.
    TrustedKey neutral;
    neutral.bytes[0] = 1;
    const std::string neutralKey = "01" + std::string(62, '0');
    for (int padding = 0; padding < 16; ++padding)
    {
        const std::string text = evil + std::string(static_cast<size_t>(padding), ' ');
        EXPECT_EQ(ReadCatalog(text, ForgedSignature(neutralKey), &neutral, 1, 0, catalog), CatalogResult::BadSignature)
            << padding;
    }
}

TEST(StoreCatalog, RefusesASignatureFileInAnotherShape)
{
    const std::string text = CatalogText(App());
    const std::string good = SignCatalog(text, kStoreSeed);
    const TrustedKey key = KeyOf(kStoreSeed);
    Catalog catalog;
    EXPECT_EQ(ReadCatalog(text, "", &key, 1, 0, catalog), CatalogResult::BadSignatureFile);
    EXPECT_EQ(ReadCatalog(text, "deki-store-signature 2" + good.substr(good.find('\n')), &key, 1, 0, catalog),
              CatalogResult::BadSignatureFile);
    EXPECT_EQ(ReadCatalog(text, good + "extra\n", &key, 1, 0, catalog), CatalogResult::BadSignatureFile);
    EXPECT_EQ(ReadCatalog(text, good.substr(0, good.size() - 3), &key, 1, 0, catalog), CatalogResult::BadSignatureFile);
    EXPECT_EQ(ReadCatalog(text, std::string(4000, 'a'), &key, 1, 0, catalog), CatalogResult::BadSignatureFile);
}

TEST(StoreCatalog, ASignatureForOtherDataDoesNotPassAsACatalogSignature)
{
    // The same key signing the bare text, without the catalog's own prefix.
    const std::string text = CatalogText(App());
    const MessagePart part{ reinterpret_cast<const uint8_t*>(text.data()), text.size() };
    uint8_t signature[kEd25519SignatureSize];
    Ed25519Sign(kStoreSeed, &part, 1, signature);
    const TrustedKey key = KeyOf(kStoreSeed);
    const std::string file = "deki-store-signature 1\n" + ToHex(key.bytes, sizeof(key.bytes)) + "\n" +
                             ToHex(signature, sizeof(signature)) + "\n";
    Catalog catalog;
    EXPECT_EQ(ReadCatalog(text, file, &key, 1, 0, catalog), CatalogResult::BadSignature);
}

// --- Sequence ---

TEST(StoreCatalog, RefusesAnOlderCatalogAndKeepsWhatItHad)
{
    Catalog catalog;
    ASSERT_EQ(Read(CatalogText(App(), 12), catalog, 0), CatalogResult::Ok);
    EXPECT_EQ(Read(CatalogText("", 11), catalog, 12), CatalogResult::Older);
    EXPECT_EQ(catalog.sequence, 12);
    EXPECT_EQ(catalog.apps.size(), size_t{ 1 });

    // The same catalog again, and a newer one, are fine.
    EXPECT_EQ(Read(CatalogText(App(), 12), catalog, 12), CatalogResult::Ok);
    EXPECT_EQ(Read(CatalogText(App(), 13), catalog, 12), CatalogResult::Ok);
    EXPECT_EQ(catalog.sequence, 13);
}

TEST(StoreCatalog, ADeviceThatStoredNothingStillRefusesBelowTheMinimumItWasBuiltWith)
{
    // A new or wiped device passes the sequence built into the store app.
    Catalog catalog;
    EXPECT_EQ(Read(CatalogText(App(), 49), catalog, 50), CatalogResult::Older);
    EXPECT_EQ(Read(CatalogText(App(), 50), catalog, 50), CatalogResult::Ok);
}

TEST(StoreCatalog, RefusesASequenceFarPastTheLastOne)
{
    // One catalog signed at a huge sequence would shut a device out of every
    // later one. It may go up by a million at most.
    Catalog catalog;
    EXPECT_EQ(Read(CatalogText(App(), 12 + kMaxSequenceStep), catalog, 12), CatalogResult::Ok);
    EXPECT_EQ(Read(CatalogText(App(), 12 + kMaxSequenceStep + 1), catalog, 12), CatalogResult::TooFarAhead);
    EXPECT_EQ(Read(CatalogText(App(), 9007199254740991), catalog, 12), CatalogResult::TooFarAhead);
    EXPECT_EQ(catalog.sequence, 12 + kMaxSequenceStep);
}

// --- The JSON a catalog may be written in ---

TEST(StoreCatalog, RefusesANewerFormatByName)
{
    EXPECT_EQ(Read("{\"format\":2,\"sequence\":1,\"apps\":[]}"), CatalogResult::UnknownFormat);
}

TEST(StoreCatalog, RefusesTextThatIsNotACatalog)
{
    EXPECT_EQ(Read("not json"), CatalogResult::BadCatalog);
    EXPECT_EQ(Read(""), CatalogResult::BadCatalog);
    EXPECT_EQ(Read("[]"), CatalogResult::BadCatalog);
    EXPECT_EQ(Read("{\"sequence\":1,\"apps\":[]}"), CatalogResult::BadCatalog);
    EXPECT_EQ(Read("{\"format\":1,\"apps\":[]}"), CatalogResult::BadCatalog);
    EXPECT_EQ(Read("{\"format\":1,\"sequence\":0,\"apps\":[]}"), CatalogResult::BadCatalog);
    EXPECT_EQ(Read("{\"format\":1,\"sequence\":1.5,\"apps\":[]}"), CatalogResult::BadCatalog);
    EXPECT_EQ(Read("{\"format\":1,\"sequence\":\"1\",\"apps\":[]}"), CatalogResult::BadCatalog);
    EXPECT_EQ(Read("{\"format\":1,\"sequence\":1}"), CatalogResult::BadCatalog);
    EXPECT_EQ(Read("{\"format\":1,\"sequence\":1,\"issued\":\"today\",\"apps\":[]}"), CatalogResult::BadCatalog);
    // Past the largest whole number every JSON reader carries exactly.
    EXPECT_EQ(Read("{\"format\":1,\"sequence\":9007199254740993,\"apps\":[]}"), CatalogResult::BadCatalog);
    EXPECT_EQ(Read("{\"format\":1,\"sequence\":1e400,\"apps\":[]}"), CatalogResult::BadCatalog);
    EXPECT_EQ(Read(std::string(kMaxCatalogBytes + 1, ' ')), CatalogResult::TooLarge);
}

TEST(StoreCatalog, AnEmptyStoreIsACatalog)
{
    Catalog catalog;
    ASSERT_EQ(Read(CatalogText(""), catalog), CatalogResult::Ok);
    EXPECT_TRUE(catalog.apps.empty());
    EXPECT_TRUE(catalog.pulled.empty());
    EXPECT_EQ(catalog.issuedAt, 0);
    // White space around and inside is fine.
    EXPECT_EQ(Read(" \r\n\t{ \"format\" : 1 , \"sequence\" : 1 , \"apps\" : [ ] }\n"), CatalogResult::Ok);
}

TEST(StoreCatalog, RefusesWhatTwoJsonReadersWouldReadDifferently)
{
    // A name used twice: some readers take the first, most take the last.
    EXPECT_EQ(Read("{\"format\":1,\"sequence\":5,\"sequence\":99,\"apps\":[]}"), CatalogResult::BadCatalog);
    EXPECT_EQ(Read("{\"format\":1,\"sequence\":5,\"apps\":[],\"apps\":[" + App() + "]}"), CatalogResult::BadCatalog);
    EXPECT_EQ(Read(CatalogText("{\"id\":\"com.a.b\",\"id\":\"com.c.d\",\"name\":\"n\",\"developer\":\"d\","
                               "\"version\":\"1\",\"versionCode\":1,\"files\":[" +
                               File() + "]}")),
              CatalogResult::BadCatalog);

    // Names are exact: this catalog has no "sequence".
    EXPECT_EQ(Read("{\"format\":1,\"SEQUENCE\":7,\"apps\":[]}"), CatalogResult::BadCatalog);
    EXPECT_EQ(Read("{\"Format\":1,\"sequence\":7,\"apps\":[]}"), CatalogResult::BadCatalog);

    // Anything after the catalog.
    const std::string good = CatalogText("");
    EXPECT_EQ(Read(good + "x"), CatalogResult::BadCatalog);
    EXPECT_EQ(Read(good + good), CatalogResult::BadCatalog);
    EXPECT_EQ(Read(good + std::string(1, '\0')), CatalogResult::BadCatalog);
    EXPECT_EQ(Read(good + std::string(1, '\0') + "{\"format\":1,\"sequence\":9,\"apps\":[]}"),
              CatalogResult::BadCatalog);

    // A zero byte inside an id would end it early for some readers.
    EXPECT_EQ(Read(CatalogText(App({ { "id", Quoted("com.a" + Escape("0000") + "../../x") } }))),
              CatalogResult::BadCatalog);

    // Not UTF-8: a lone Latin-1 byte, a slash written too long, half a pair.
    EXPECT_EQ(Read(CatalogText(App({ { "name", Quoted("caf\xe9") } }))), CatalogResult::BadCatalog);
    EXPECT_EQ(Read(CatalogText(App({ { "name", Quoted("\xc0\xaf") } }))), CatalogResult::BadCatalog);
    EXPECT_EQ(Read(CatalogText(App({ { "name", Quoted("\xed\xa0\x80") } }))), CatalogResult::BadCatalog);

    // Half of a surrogate pair, written as an escape.
    EXPECT_EQ(Read(CatalogText(App({ { "name", Quoted("x" + Escape("d800")) } }))), CatalogResult::BadCatalog);
    EXPECT_EQ(Read(CatalogText(App({ { "name", Quoted("x" + Escape("de00")) } }))), CatalogResult::BadCatalog);

    // Nested deeper than any catalog is.
    EXPECT_EQ(Read("{\"format\":1,\"sequence\":1,\"apps\":[],\"x\":[[[[[[[1]]]]]]]}"), CatalogResult::BadCatalog);

    // Not quite JSON.
    EXPECT_EQ(Read("{\"format\":1,\"sequence\":1,\"apps\":[],}"), CatalogResult::BadCatalog);
    EXPECT_EQ(Read("{'format':1,'sequence':1,'apps':[]}"), CatalogResult::BadCatalog);
    EXPECT_EQ(Read("{\"format\":01,\"sequence\":1,\"apps\":[]}"), CatalogResult::BadCatalog);
    EXPECT_EQ(Read("{\"format\":1,\"sequence\":1,\"apps\":[] // note\n}"), CatalogResult::BadCatalog);
}

TEST(StoreCatalog, RefusesControlCharactersInText)
{
    EXPECT_EQ(Read(CatalogText(App({ { "name", Quoted("line\nbreak") } }))), CatalogResult::BadCatalog);
    EXPECT_EQ(Read(CatalogText(App({ { "name", Quoted("escape\x1b[31m") } }))), CatalogResult::BadCatalog);
    EXPECT_EQ(Read(CatalogText(App({ { "summary", Quoted(std::string("tab") + "\\" + "tinside") } }))),
              CatalogResult::BadCatalog);
    EXPECT_EQ(Read(CatalogText(App({ { "summary", Quoted(std::string("new") + "\\" + "nline") } }))),
              CatalogResult::BadCatalog);
    EXPECT_EQ(Read(CatalogText(App({ { "summary", Quoted("bell" + Escape("0007")) } }))), CatalogResult::BadCatalog);
    EXPECT_EQ(Read(CatalogText(App({ { "summary", Quoted("c1" + Escape("0085")) } }))), CatalogResult::BadCatalog);
}

TEST(StoreCatalog, ReadsTextInAnyLanguage)
{
    // A quote and a backslash escaped, three bytes of Japanese as they are,
    // and an emoji written as a surrogate pair.
    const std::string quote = std::string("\\") + "\"";
    const std::string backslash = std::string("\\") + "\\";
    const std::string name =
        "\xe3\x82\xb2 " + quote + "q" + quote + " " + backslash + " " + Escape("d83d") + Escape("de00");
    Catalog catalog;
    ASSERT_EQ(Read(CatalogText(App({ { "name", Quoted(name) } })), catalog), CatalogResult::Ok);
    EXPECT_EQ(catalog.apps[0].name, "\xe3\x82\xb2 \"q\" \\ \xf0\x9f\x98\x80");

    // 200 characters of three bytes each is the longest summary the store
    // takes, and fits.
    std::string longest;
    for (int i = 0; i < 200; ++i)
    {
        longest += "\xe6\xb8\xb8";
    }
    EXPECT_EQ(Read(CatalogText(App({ { "summary", Quoted(longest) } }))), CatalogResult::Ok);
    EXPECT_EQ(Read(CatalogText(App({ { "summary", Quoted(std::string(kMaxTextBytes, 'a')) } }))), CatalogResult::Ok);
    EXPECT_EQ(Read(CatalogText(App({ { "summary", Quoted(std::string(kMaxTextBytes + 1, 'a')) } }))),
              CatalogResult::BadCatalog);
}

TEST(StoreCatalog, AListThatIsNotAListIsRefusedNotReadAsEmpty)
{
    EXPECT_EQ(Read("{\"format\":1,\"sequence\":1,\"apps\":5}"), CatalogResult::BadCatalog);
    EXPECT_EQ(Read("{\"format\":1,\"sequence\":1,\"apps\":\"x\"}"), CatalogResult::BadCatalog);
    EXPECT_EQ(Read("{\"format\":1,\"sequence\":1,\"apps\":{\"a\":" + App() + "}}"), CatalogResult::BadCatalog);
    EXPECT_EQ(Read(CatalogText(App({ { "files", File() } }))), CatalogResult::BadCatalog);
    EXPECT_EQ(Read(CatalogText("5")), CatalogResult::BadCatalog);

    // The list of removed apps most of all: read as "nothing removed", a
    // pulled app would stay installed.
    EXPECT_EQ(Read(CatalogText("", 12, ",\"pulled\":\"com.example.bad\"")), CatalogResult::BadCatalog);
    EXPECT_EQ(Read(CatalogText("", 12, ",\"pulled\":{\"id\":\"com.example.bad\"}")), CatalogResult::BadCatalog);
    EXPECT_EQ(Read(CatalogText("", 12, ",\"pulled\":[\"com.example.bad\"]")), CatalogResult::BadCatalog);
    EXPECT_EQ(Read(CatalogText("", 12, ",\"pulled\":null")), CatalogResult::BadCatalog);
}

TEST(StoreCatalog, TheSignersReadingAlsoRefusesNamesTheFormatLacks)
{
    // A device skips a member it does not know, so a later catalog can add
    // one. The owner's tool does not: there it is a typing mistake, and the
    // one that matters is "pulled".
    const std::string typo = CatalogText("", 12, ",\"puled\":[{\"id\":\"com.example.bad\"}]");
    EXPECT_EQ(Read(typo), CatalogResult::Ok);
    EXPECT_EQ(ReadStrictly(typo), CatalogResult::BadCatalog);

    EXPECT_EQ(ReadStrictly(CatalogText(App())), CatalogResult::Ok);
    EXPECT_EQ(ReadStrictly(CatalogText(App({ { "sumary", Quoted("x") } }))), CatalogResult::BadCatalog);
    EXPECT_EQ(ReadStrictly(CatalogText(AppWithFile({ { "sha-256", Quoted(kHash) } }))), CatalogResult::BadCatalog);
    EXPECT_EQ(ReadStrictly(CatalogText("", 12, ",\"pulled\":[{\"id\":\"com.example.bad\",\"why\":\"x\"}]")),
              CatalogResult::BadCatalog);
}

// --- What a signed catalog may hold ---

TEST(StoreCatalog, RefusesAPathThatLeavesTheStoreFolder)
{
    const std::string backslash = std::string("\\") + "\\";
    for (const std::string& path :
         { std::string("../secret"), std::string("apps/../../etc/passwd"), std::string("/etc/passwd"),
           std::string("apps//game.app"), std::string("apps/./game.app"), "apps" + backslash + "game.app",
           std::string("apps/game.app/"), std::string("http://evil.example/game.app"), std::string("apps/ga me.app"),
           std::string("apps/game.app?x=1"), std::string() })
    {
        EXPECT_EQ(Read(CatalogText(AppWithFile({ { "path", Quoted(path) } }))), CatalogResult::BadCatalog) << path;
    }
}

TEST(StoreCatalog, RefusesPathsAFileSystemWouldFoldOrKeepForItself)
{
    for (const char* path :
         { "Apps/game.app", "apps/Game.app", "apps/.hidden", "apps/game.", "apps/-rf", "a/.../b", "apps/_x", "con",
           "apps/aux.app", "apps/nul", "apps/com1", "apps/lpt9.app", "apps/prn.x" })
    {
        EXPECT_FALSE(IsSafeStorePath(path)) << path;
        EXPECT_EQ(Read(CatalogText(AppWithFile({ { "path", Quoted(path) } }))), CatalogResult::BadCatalog) << path;
    }
    for (const char* path :
         { "apps/com.example.game/3/game.app", "a", "apps/game-1_2.tar", "apps/com10", "apps/console" })
    {
        EXPECT_TRUE(IsSafeStorePath(path)) << path;
    }
    EXPECT_FALSE(IsSafeStorePath(std::string(201, 'a')));
}

TEST(StoreCatalog, RefusesAFileWithABadSizeOrHash)
{
    EXPECT_EQ(Read(CatalogText(AppWithFile({ { "sizeBytes", "0" } }))), CatalogResult::BadCatalog);
    EXPECT_EQ(Read(CatalogText(AppWithFile({ { "sizeBytes", "-5" } }))), CatalogResult::BadCatalog);
    EXPECT_EQ(Read(CatalogText(AppWithFile({ { "sizeBytes", "26214401" } }))), CatalogResult::BadCatalog);
    EXPECT_EQ(Read(CatalogText(AppWithFile({ { "sizeBytes", "12.5" } }))), CatalogResult::BadCatalog);
    EXPECT_EQ(Read(CatalogText(AppWithFile({ { "sizeBytes", Quoted("123") } }))), CatalogResult::BadCatalog);
    EXPECT_EQ(Read(CatalogText(AppWithFile({ { "sizeBytes", kRemove } }))), CatalogResult::BadCatalog);
    EXPECT_EQ(Read(CatalogText(AppWithFile({ { "sha256", Quoted("abcd") } }))), CatalogResult::BadCatalog);
    EXPECT_EQ(Read(CatalogText(AppWithFile({ { "sha256", Quoted(std::string(64, 'G')) } }))),
              CatalogResult::BadCatalog);
    EXPECT_EQ(Read(CatalogText(AppWithFile({ { "sha256", Quoted(std::string(64, 'A')) } }))),
              CatalogResult::BadCatalog);
    EXPECT_EQ(Read(CatalogText(AppWithFile({ { "sha256", kRemove } }))), CatalogResult::BadCatalog);
    EXPECT_EQ(Read(CatalogText(AppWithFile({ { "download", Quoted("torrent") } }))), CatalogResult::BadCatalog);
    EXPECT_EQ(Read(CatalogText(AppWithFile({ { "download", "1" } }))), CatalogResult::BadCatalog);
    EXPECT_EQ(Read(CatalogText(AppWithFile({ { "target", Quoted("Bad Target") } }))), CatalogResult::BadCatalog);
    // The largest file the store hosts is fine, and so is leaving "download" out.
    EXPECT_EQ(Read(CatalogText(AppWithFile({ { "sizeBytes", "26214400" } }))), CatalogResult::Ok);
    EXPECT_EQ(Read(CatalogText(AppWithFile({ { "download", kRemove } }))), CatalogResult::Ok);
}

TEST(StoreCatalog, ReadsAnOwnedDownload)
{
    Catalog catalog;
    ASSERT_EQ(Read(CatalogText(App({ { "priceCents", "499" },
                                     { "files", "[" + File({ { "download", Quoted("owned") } }) + "]" } })),
                   catalog),
              CatalogResult::Ok);
    EXPECT_EQ(catalog.apps[0].priceCents, 499);
    EXPECT_EQ(catalog.apps[0].files[0].download, DownloadKind::Owned);
}

TEST(StoreCatalog, RefusesAnAppWithABadIdOrMissingFields)
{
    for (const char* id : { "Com.Example", "../x", "", "nodots", "com.a.", "a..b", ".com.a", "com.-", "com.a-",
                            "com._a", "com.example game" })
    {
        EXPECT_EQ(Read(CatalogText(App({ { "id", Quoted(id) } }))), CatalogResult::BadCatalog) << id;
    }
    EXPECT_EQ(Read(CatalogText(App({ { "id", "5" } }))), CatalogResult::BadCatalog);
    EXPECT_EQ(Read(CatalogText(App({ { "name", Quoted("") } }))), CatalogResult::BadCatalog);
    EXPECT_EQ(Read(CatalogText(App({ { "name", kRemove } }))), CatalogResult::BadCatalog);
    EXPECT_EQ(Read(CatalogText(App({ { "name", "7" } }))), CatalogResult::BadCatalog);
    EXPECT_EQ(Read(CatalogText(App({ { "developer", kRemove } }))), CatalogResult::BadCatalog);
    EXPECT_EQ(Read(CatalogText(App({ { "versionCode", "0" } }))), CatalogResult::BadCatalog);
    EXPECT_EQ(Read(CatalogText(App({ { "versionCode", kRemove } }))), CatalogResult::BadCatalog);
    EXPECT_EQ(Read(CatalogText(App({ { "version", Quoted("1.0 beta") } }))), CatalogResult::BadCatalog);
    EXPECT_EQ(Read(CatalogText(App({ { "version", Quoted("<1>") } }))), CatalogResult::BadCatalog);
    EXPECT_EQ(Read(CatalogText(App({ { "category", kRemove } }))), CatalogResult::BadCatalog);
    EXPECT_EQ(Read(CatalogText(App({ { "category", Quoted("") } }))), CatalogResult::BadCatalog);
    EXPECT_EQ(Read(CatalogText(App({ { "category", Quoted("Game") } }))), CatalogResult::BadCatalog);
    EXPECT_EQ(Read(CatalogText(App({ { "category", "1" } }))), CatalogResult::BadCatalog);
    EXPECT_EQ(Read(CatalogText(App({ { "priceCents", "-1" } }))), CatalogResult::BadCatalog);
    EXPECT_EQ(Read(CatalogText(App({ { "priceCents", Quoted("free") } }))), CatalogResult::BadCatalog);
    EXPECT_EQ(Read(CatalogText(App({ { "files", "[]" } }))), CatalogResult::BadCatalog);
    EXPECT_EQ(Read(CatalogText(App({ { "files", kRemove } }))), CatalogResult::BadCatalog);
    // What may be left out.
    EXPECT_EQ(Read(CatalogText(App({ { "summary", kRemove }, { "priceCents", kRemove } }))), CatalogResult::Ok);
}

TEST(StoreCatalog, AnAppIsAGameOrAnApp)
{
    Catalog catalog;
    ASSERT_EQ(Read(CatalogText(App({ { "category", Quoted("app") } })), catalog), CatalogResult::Ok);
    EXPECT_EQ(catalog.apps[0].category, AppCategory::App);
    // A kind from a later catalog reads as an app on a device; the signer
    // takes only the two it knows.
    ASSERT_EQ(Read(CatalogText(App({ { "category", Quoted("tool") } })), catalog), CatalogResult::Ok);
    EXPECT_EQ(catalog.apps[0].category, AppCategory::App);
    EXPECT_EQ(ReadStrictly(CatalogText(App({ { "category", Quoted("tool") } }))), CatalogResult::BadCatalog);
    EXPECT_EQ(ReadStrictly(CatalogText(App())), CatalogResult::Ok);
    // What a device needs is said for a file; the signer refuses it on the app.
    EXPECT_EQ(ReadStrictly(CatalogText(App({ { "needs", Quoted("wifi") } }))), CatalogResult::BadCatalog);
}

TEST(StoreCatalog, AFileSaysWhatDeviceItFits)
{
    // Each may be left out: a file that says nothing needs nothing and fits
    // any screen.
    Catalog catalog;
    ASSERT_EQ(Read(CatalogText(AppWithFile({ { "needs", kRemove },
                                             { "minScreen", kRemove },
                                             { "testedOn", kRemove },
                                             { "notOn", kRemove },
                                             { "verifiedOn", kRemove } })),
                   catalog),
              CatalogResult::Ok);
    const CatalogFile& file = catalog.apps[0].files[0];
    EXPECT_EQ(file.needs, "");
    EXPECT_EQ(file.minWidth, 0u);
    EXPECT_EQ(file.minHeight, 0u);
    EXPECT_EQ(file.testedOn, "");
    EXPECT_EQ(file.notOn, "");
    EXPECT_EQ(file.verifiedOn, "");
    EXPECT_EQ(Read(CatalogText(AppWithFile({ { "needs", Quoted("") },
                                             { "minScreen", Quoted("") },
                                             { "testedOn", Quoted("") },
                                             { "notOn", Quoted("") } }))),
              CatalogResult::Ok);
    EXPECT_EQ(Read(CatalogText(AppWithFile({ { "minScreen", Quoted("4096x4096") } }))), CatalogResult::Ok);
    EXPECT_EQ(ReadStrictly(CatalogText(App())), CatalogResult::Ok);

    for (const char* needs : { "WiFi", "wifi;rm", "wifi_6" })
    {
        EXPECT_EQ(Read(CatalogText(AppWithFile({ { "needs", Quoted(needs) } }))), CatalogResult::BadCatalog) << needs;
    }
    for (const char* size : { "320", "320x", "x240", "0x240", "320x0", "0320x240", "4097x240", "320X240", "320 x 240",
                              " 320x240", "320x240x1", "-320x240", "+320x240" })
    {
        EXPECT_EQ(Read(CatalogText(AppWithFile({ { "minScreen", Quoted(size) } }))), CatalogResult::BadCatalog) << size;
    }
    EXPECT_EQ(Read(CatalogText(AppWithFile({ { "minScreen", "320" } }))), CatalogResult::BadCatalog);
    for (const char* models : { "LilyGO-T-Deck", "a  b", " a", "a ", "a a", "-deck", "deck-", "a..b", "a;b" })
    {
        EXPECT_EQ(Read(CatalogText(AppWithFile({ { "testedOn", Quoted(models) } }))), CatalogResult::BadCatalog)
            << models;
        EXPECT_EQ(Read(CatalogText(AppWithFile({ { "notOn", Quoted(models) } }))), CatalogResult::BadCatalog) << models;
    }
    // A model both tried and said not to run is one of the two by mistake.
    EXPECT_EQ(Read(CatalogText(AppWithFile({ { "notOn", Quoted("lilygo-t-deck-plus") } }))), CatalogResult::BadCatalog);
    EXPECT_EQ(Read(CatalogText(AppWithFile({ { "notOn", Quoted("lilygo-t-deck-pro lilygo-t-deck") } }))),
              CatalogResult::BadCatalog);
    EXPECT_EQ(Read(CatalogText(AppWithFile({ { "notOn", Quoted("lilygo-t-dec lilygo-t-deck-plus-2") } }))),
              CatalogResult::Ok);
    // The store ran it on a model the developer says it does not run on.
    EXPECT_EQ(Read(CatalogText(AppWithFile({ { "notOn", Quoted("lilygo-t-deck") }, { "testedOn", kRemove } }))),
              CatalogResult::BadCatalog);
    EXPECT_EQ(Read(CatalogText(AppWithFile({ { "verifiedOn", Quoted("a  b") } }))), CatalogResult::BadCatalog);
    std::string many;
    for (size_t i = 0; i <= kMaxTestedOn; ++i)
    {
        many += (i ? " d" : "d") + std::to_string(i);
        const CatalogResult expected = i < kMaxTestedOn ? CatalogResult::Ok : CatalogResult::BadCatalog;
        EXPECT_EQ(Read(CatalogText(AppWithFile({ { "testedOn", Quoted(many) }, { "notOn", kRemove } }))), expected)
            << i;
        EXPECT_EQ(Read(CatalogText(AppWithFile({ { "testedOn", kRemove }, { "notOn", Quoted(many) } }))), expected)
            << i;
    }
    EXPECT_EQ(Read(CatalogText(AppWithFile({ { "testedOn", Quoted(std::string(65, 'a')) } }))),
              CatalogResult::BadCatalog);
}

TEST(StoreCatalog, RefusesTheSameAppOrTargetTwice)
{
    EXPECT_EQ(Read(CatalogText(App() + "," + App())), CatalogResult::BadCatalog);
    EXPECT_EQ(Read(CatalogText(App({ { "files", "[" + File() + "," + File() + "]" } }))), CatalogResult::BadCatalog);
    // Listed and pulled at once, and pulled twice.
    EXPECT_EQ(Read(CatalogText(App(), 12, ",\"pulled\":[{\"id\":\"com.example.game\"}]")), CatalogResult::BadCatalog);
    EXPECT_EQ(Read(CatalogText("", 12, ",\"pulled\":[{\"id\":\"com.a.b\"},{\"id\":\"com.a.b\"}]")),
              CatalogResult::BadCatalog);
    EXPECT_EQ(Read(CatalogText("", 12, ",\"pulled\":[{\"id\":\"../x\"}]")), CatalogResult::BadCatalog);
    EXPECT_EQ(Read(CatalogText("", 12, ",\"pulled\":[{\"reason\":\"no id\"}]")), CatalogResult::BadCatalog);
}

TEST(StoreCatalog, IdRules)
{
    EXPECT_TRUE(IsSafeStoreId("tactility-esp32s3"));
    EXPECT_TRUE(IsSafeStoreId("com.example.game_2"));
    EXPECT_TRUE(IsSafeAppId("com.example.game_2"));
    EXPECT_TRUE(IsSafeAppId("io.github.some-one.app"));
    // A target is one part; an app id is two or more.
    EXPECT_FALSE(IsSafeAppId("tactility-esp32s3"));
    for (const char* id : { ".hidden", "has space", "com.a.", "a..b", "-a", "a-", "_a", "a_", "A", "com.A", "" })
    {
        EXPECT_FALSE(IsSafeStoreId(id)) << id;
    }
    EXPECT_FALSE(IsSafeStoreId(std::string(65, 'a')));
    EXPECT_TRUE(IsSafeStoreId(std::string(64, 'a')));
}

// --- Screenshots ---

namespace
{

std::string Shot(const Fields& changes = {})
{
    return Object({ { "path", Quoted("apps/com.example.game/3/shot-1.png") },
                    { "width", "320" },
                    { "height", "240" },
                    { "sizeBytes", "20480" },
                    { "sha256", Quoted(kHash) } },
                  changes);
}

std::string AppWithShots(const std::string& shots)
{
    return App({ { "screenshots", shots } });
}

}  // namespace

TEST(StoreCatalog, ReadsAnAppsScreenshots)
{
    Catalog catalog;
    const std::string second = Shot({ { "path", Quoted("apps/com.example.game/3/shot-2.png") } });
    ASSERT_EQ(Read(CatalogText(AppWithShots("[" + Shot() + "," + second + "]")), catalog), CatalogResult::Ok);
    ASSERT_EQ(catalog.apps[0].screenshots.size(), size_t{ 2 });
    const CatalogImage& shot = catalog.apps[0].screenshots[0];
    EXPECT_EQ(shot.path, "apps/com.example.game/3/shot-1.png");
    EXPECT_EQ(shot.width, 320u);
    EXPECT_EQ(shot.height, 240u);
    EXPECT_EQ(shot.sizeBytes, 20480u);
    EXPECT_EQ(shot.sha256, kHash);

    // An app without pictures, and one with an empty list, are fine.
    EXPECT_EQ(Read(CatalogText(App()), catalog), CatalogResult::Ok);
    EXPECT_TRUE(catalog.apps[0].screenshots.empty());
    EXPECT_EQ(Read(CatalogText(AppWithShots("[]"))), CatalogResult::Ok);
    EXPECT_EQ(ReadStrictly(CatalogText(AppWithShots("[" + Shot() + "]"))), CatalogResult::Ok);
}

TEST(StoreCatalog, AScreenshotIsAPngInsideTheStoreFolderWithItsHash)
{
    for (const char* path : { "apps/x/shot.jpg", "apps/x/shot.svg", "apps/x/shot.png.exe", "apps/x/shot", ".png",
                              "../shot.png", "/shot.png", "apps/x/Shot.png", "http://evil.example/shot.png" })
    {
        EXPECT_EQ(Read(CatalogText(AppWithShots("[" + Shot({ { "path", Quoted(path) } }) + "]"))),
                  CatalogResult::BadCatalog)
            << path;
    }
    EXPECT_EQ(Read(CatalogText(AppWithShots("[" + Shot({ { "sha256", kRemove } }) + "]"))), CatalogResult::BadCatalog);
    EXPECT_EQ(Read(CatalogText(AppWithShots("[" + Shot({ { "sha256", Quoted("abc") } }) + "]"))),
              CatalogResult::BadCatalog);
    EXPECT_EQ(Read(CatalogText(AppWithShots("[" + Shot({ { "sizeBytes", "0" } }) + "]"))), CatalogResult::BadCatalog);
    EXPECT_EQ(Read(CatalogText(AppWithShots("[" + Shot({ { "sizeBytes", "2097153" } }) + "]"))),
              CatalogResult::BadCatalog);
    EXPECT_EQ(Read(CatalogText(AppWithShots("[" + Shot({ { "sizeBytes", "2097152" } }) + "]"))), CatalogResult::Ok);
    EXPECT_EQ(Read(CatalogText(AppWithShots("[" + Shot({ { "width", "0" } }) + "]"))), CatalogResult::BadCatalog);
    EXPECT_EQ(Read(CatalogText(AppWithShots("[" + Shot({ { "height", "4097" } }) + "]"))), CatalogResult::BadCatalog);
    EXPECT_EQ(Read(CatalogText(AppWithShots("[" + Shot({ { "width", kRemove } }) + "]"))), CatalogResult::BadCatalog);
    EXPECT_EQ(Read(CatalogText(AppWithShots("[" + Shot({ { "width", Quoted("320") } }) + "]"))),
              CatalogResult::BadCatalog);
}

TEST(StoreCatalog, RefusesScreenshotsThatAreNotAListOrAreTooMany)
{
    EXPECT_EQ(Read(CatalogText(AppWithShots(Shot()))), CatalogResult::BadCatalog);
    EXPECT_EQ(Read(CatalogText(AppWithShots(Quoted("apps/x/shot.png")))), CatalogResult::BadCatalog);
    EXPECT_EQ(Read(CatalogText(AppWithShots("[" + Quoted("apps/x/shot.png") + "]"))), CatalogResult::BadCatalog);

    std::string many;
    for (size_t i = 0; i <= kMaxScreenshots; ++i)
    {
        const std::string path = "apps/com.example.game/3/shot-" + std::to_string(i) + ".png";
        many += (i ? "," : "") + Shot({ { "path", Quoted(path) } });
        if (i + 1 == kMaxScreenshots)
        {
            EXPECT_EQ(Read(CatalogText(AppWithShots("[" + many + "]"))), CatalogResult::Ok);
        }
    }
    EXPECT_EQ(Read(CatalogText(AppWithShots("[" + many + "]"))), CatalogResult::BadCatalog);

    // The same picture twice, and a picture that is also the app's file.
    EXPECT_EQ(Read(CatalogText(AppWithShots("[" + Shot() + "," + Shot() + "]"))), CatalogResult::BadCatalog);
    const std::string file = File({ { "path", Quoted("apps/com.example.game/3/shot-1.png") } });
    EXPECT_EQ(Read(CatalogText(App({ { "files", "[" + file + "]" }, { "screenshots", "[" + Shot() + "]" } }))),
              CatalogResult::BadCatalog);
    // The signer also refuses a member a picture does not have.
    EXPECT_EQ(ReadStrictly(CatalogText(AppWithShots("[" + Shot({ { "alt", Quoted("x") } }) + "]"))),
              CatalogResult::BadCatalog);
}

TEST(StoreCatalog, NamesWhatADeviceLacksForAFile)
{
    CatalogFile file;
    EXPECT_TRUE(MissingNeeds(file, {}).empty());

    file.needs = "wifi bluetooth";
    EXPECT_TRUE(MissingNeeds(file, { "filesystem", "bluetooth", "wifi" }).empty());
    EXPECT_EQ(MissingNeeds(file, { "wifi" }), std::vector<std::string>({ "bluetooth" }));
    EXPECT_EQ(MissingNeeds(file, {}), std::vector<std::string>({ "wifi", "bluetooth" }));

    // A name is the whole word, and is named once however it is spaced.
    file.needs = "wifi  wifi external-storage ";
    EXPECT_EQ(MissingNeeds(file, { "wifi-6", "storage" }), std::vector<std::string>({ "wifi", "external-storage" }));
}

TEST(StoreCatalog, PicksTheFileADeviceCanRun)
{
    CatalogApp app;
    CatalogFile handheld;
    handheld.target = "anbernic-rg40xxh";
    CatalogFile board;
    board.target = "tactility-esp32s3";
    board.needs = "keyboard";
    board.minWidth = 320;
    board.minHeight = 240;
    app.files = { handheld, board };

    // Any screen fits a file that asks for none; a screen fits when it is at
    // least as large both ways.
    EXPECT_TRUE(FitsScreen(handheld, 1, 1));
    EXPECT_TRUE(FitsScreen(board, 320, 240));
    EXPECT_TRUE(FitsScreen(board, 480, 320));
    EXPECT_FALSE(FitsScreen(board, 240, 320));
    EXPECT_FALSE(FitsScreen(board, 320, 239));

    EXPECT_EQ(FileForDevice(app, "anbernic-rg40xxh", "anbernic-rg40xxh", {}, 640, 480), &app.files[0]);
    EXPECT_EQ(FileForDevice(app, "tactility-esp32s3", "lilygo-t-deck", { "keyboard", "wifi" }, 320, 240),
              &app.files[1]);
    // Each reason a file does not run: no build for the target, a need the
    // device lacks, a screen that is too small.
    EXPECT_EQ(FileForDevice(app, "miyoo-mini", "miyoo-mini", {}, 640, 480), nullptr);
    EXPECT_EQ(FileForDevice(app, "tactility-esp32s3", "lilygo-t-deck", { "wifi" }, 320, 240), nullptr);
    EXPECT_EQ(FileForDevice(app, "tactility-esp32s3", "lilygo-t-deck", { "keyboard" }, 240, 240), nullptr);
}

TEST(StoreCatalog, ABoardNobodyTriedStillGetsTheFile)
{
    CatalogApp app;
    CatalogFile board;
    board.target = "tactility-esp32s3";
    board.needs = "keyboard";
    board.testedOn = "lilygo-t-deck";
    board.notOn = "lilygo-t-deck-plus m5stack-cardputer";
    app.files = { board };

    // A board added to the store after the file was published is in neither
    // list, and gets it when it has what the file needs.
    EXPECT_EQ(FileForDevice(app, "tactility-esp32s3", "lilygo-t-deck", { "keyboard" }, 320, 240), &app.files[0]);
    EXPECT_EQ(FileForDevice(app, "tactility-esp32s3", "new-board", { "keyboard" }, 320, 240), &app.files[0]);
    EXPECT_EQ(FileForDevice(app, "tactility-esp32s3", "", { "keyboard" }, 320, 240), &app.files[0]);
    // A board the developer says it does not run on gets nothing, whatever
    // it has.
    EXPECT_EQ(FileForDevice(app, "tactility-esp32s3", "lilygo-t-deck-plus", { "keyboard" }, 320, 240), nullptr);
    EXPECT_EQ(FileForDevice(app, "tactility-esp32s3", "m5stack-cardputer", { "keyboard" }, 320, 240), nullptr);
    // Whole names only.
    EXPECT_EQ(FileForDevice(app, "tactility-esp32s3", "lilygo-t-deck-p", { "keyboard" }, 320, 240), &app.files[0]);
    EXPECT_EQ(FileForDevice(app, "tactility-esp32s3", "m5stack", { "keyboard" }, 320, 240), &app.files[0]);

    board.verifiedOn = "lilygo-t-deck-pro";
    EXPECT_EQ(MarkForDevice(board, "lilygo-t-deck-pro"), DeviceMark::Verified);
    EXPECT_EQ(MarkForDevice(board, "lilygo-t-deck"), DeviceMark::Tested);
    EXPECT_EQ(MarkForDevice(board, "new-board"), DeviceMark::Unknown);
    EXPECT_EQ(MarkForDevice(board, ""), DeviceMark::Unknown);

    EXPECT_TRUE(ListsModel("a b-c d", "b-c"));
    EXPECT_TRUE(ListsModel("a b-c d", "d"));
    EXPECT_FALSE(ListsModel("a b-c d", "b"));
    EXPECT_FALSE(ListsModel("a b-c d", ""));
    EXPECT_FALSE(ListsModel("", "a"));
}
