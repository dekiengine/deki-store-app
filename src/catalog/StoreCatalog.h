#pragma once

#include "Ed25519.h"

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace DekiStore
{

// The catalog is the store's list of apps: one JSON file, signed as a whole.
// Each file of each app is listed with its size and SHA-256, so the one
// signature covers every byte a device will install.
//
// The catalog file:
//
//     {
//       "format": 1,
//       "sequence": 12,
//       "issued": 1795000000,
//       "apps": [
//         {
//           "id": "com.example.game", "name": "Game", "developer": "Example",
//           "summary": "One line.", "version": "1.2.0", "versionCode": 3,
//           "category": "game", "priceCents": 0,
//           "files": [
//             { "target": "tactility-esp32s3", "path": "apps/com.example.game/3/game.app",
//               "sizeBytes": 123456, "sha256": "<64 hex>", "download": "public",
//               "needs": "wifi bluetooth", "minScreen": "320x240", "testedOn": "lilygo-t-deck",
//               "notOn": "lilygo-t-deck-plus", "verifiedOn": "lilygo-t-deck" }
//           ],
//           "screenshots": [
//             { "path": "apps/com.example.game/3/shot-1.png", "width": 320, "height": 240,
//               "sizeBytes": 20480, "sha256": "<64 hex>" }
//           ]
//         }
//       ],
//       "pulled": [ { "id": "com.example.bad", "reason": "Why it was removed." } ]
//     }
//
// "issued" (seconds since 1970), "pulled", an app's "summary", "priceCents"
// and "screenshots", and a file's "download", "needs", "minScreen", "testedOn",
// "notOn" and "verifiedOn" may be left out. Member names are exact: "Sequence" is not
// "sequence".
//
// What a device needs, how large its screen must be, which models it was
// tried on and which it does not run on belong to a file, not the app: one app may have a file for a
// handheld with buttons and one for a board with a keyboard.
//
// The signature file, three lines of text:
//
//     deki-store-signature 1
//     <public key, 64 hex>
//     <signature, 128 hex>

/// The catalog and signature formats this code reads.
constexpr int kCatalogFormat = 1;

/// A catalog larger than this is refused before anything else is done with
/// it. A device holds the whole catalog in memory while it reads it.
constexpr size_t kMaxCatalogBytes = 512 * 1024;

/// The largest file the store hosts (25 MiB), and so the largest a catalog
/// may list.
constexpr uint32_t kMaxFileBytes = 25 * 1024 * 1024;

/// The most screenshots an app may list, and the largest one may be (2 MiB).
/// A screenshot is a PNG; the store page shows it, and a device may.
constexpr size_t kMaxScreenshots = 6;
constexpr uint32_t kMaxImageBytes = 2 * 1024 * 1024;

/// The longest a name, summary or other text of a catalog may be, in bytes.
/// The store takes 200 characters, which is at most this in any language.
constexpr size_t kMaxTextBytes = 800;

/// How far past the last accepted catalog a new one's sequence may be. A
/// catalog signed with a huge sequence, by mistake or with a stolen key,
/// would otherwise shut every device out of all later ones.
constexpr int64_t kMaxSequenceStep = 1000000;

/// How a file is fetched.
enum class DownloadKind : uint8_t
{
    Public,  // a plain file anyone can fetch
    Owned,   // served only to an account that owns the app
};

/// The most device models a file may say it was tried on, and the most it may
/// say it does not run on.
constexpr size_t kMaxTestedOn = 16;

/// One file of an app, built for one target.
struct CatalogFile
{
    std::string target;
    std::string path;  // relative to the store's file root, always forward slashes
    uint32_t sizeBytes = 0;
    std::string sha256;  // lowercase hex
    DownloadKind download = DownloadKind::Public;
    // What a device must have for this file to work, separated by spaces: the
    // capability names a platform provides ("wifi", "bluetooth"...). It is
    // the developer's word. MissingNeeds compares it with a device.
    std::string needs;
    // The smallest screen the file works on, in pixels, or 0 by 0 when any
    // screen will do. FitsScreen compares it with a device.
    uint32_t minWidth = 0;
    uint32_t minHeight = 0;
    // The device families the developer tried the file on, as the store's
    // device list names them ("lilygo-t-deck"), separated by spaces. A family
    // is the boards that are one machine for an app (same build, screen and
    // controls), so a T-Deck tried counts for every T-Deck model. A family
    // that is not here still gets the file when it fits: a board added to
    // the store later is offered every app it can run.
    std::string testedOn;
    // The device families the developer says the file does not run on, named
    // the same way. FileForDevice gives them nothing. A family in this list
    // is in neither of the others.
    std::string notOn;
    // The device families the store itself ran the file on, named the same
    // way. The store owner's word, not the developer's.
    std::string verifiedOn;
};

/// What the store can say about how a file runs on one device family, from
/// the most it knows to the least.
enum class DeviceMark : uint8_t
{
    Unknown,   // it fits, and nobody said they ran it there
    Tested,    // the developer ran it there
    Verified,  // the store ran it there
};

/// One picture of an app, as the store shows it. Listed with its size and
/// SHA-256 like a file, so the signature covers the pictures too.
struct CatalogImage
{
    std::string path;  // relative to the store's file root, ends in ".png"
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t sizeBytes = 0;
    std::string sha256;  // lowercase hex
};

/// How the store files an app.
enum class AppCategory : uint8_t
{
    App,
    Game,
};

struct CatalogApp
{
    std::string id;
    std::string name;
    std::string developer;
    std::string summary;
    std::string version;
    int32_t versionCode = 0;
    // "game" or "app" in the catalog. A device reads a kind it does not know,
    // from a later catalog, as an app; the signer refuses one.
    AppCategory category = AppCategory::App;
    int32_t priceCents = 0;
    std::vector<CatalogFile> files;
    std::vector<CatalogImage> screenshots;  // may be empty; the first is the cover

    /// The file built for `target`, or nullptr when the app has none.
    const CatalogFile* FindFile(const std::string& target) const;
};

/// An app the store removed. A device deletes it.
struct PulledApp
{
    std::string id;
    std::string reason;
};

struct Catalog
{
    int64_t sequence = 0;
    // When the catalog was signed, in seconds since 1970, or 0 when it does
    // not say. A device with a clock can tell a stale catalog by it.
    int64_t issuedAt = 0;
    std::vector<CatalogApp> apps;
    std::vector<PulledApp> pulled;

    /// The app with this id, or nullptr.
    const CatalogApp* FindApp(const std::string& id) const;
    bool IsPulled(const std::string& id) const;
};

/// A public key a device trusts to sign catalogs.
struct TrustedKey
{
    uint8_t bytes[kEd25519KeySize] = {};
};

enum class CatalogResult : uint8_t
{
    Ok,
    TooLarge,          // over kMaxCatalogBytes
    BadSignatureFile,  // the signature file is not in its format
    UnknownKey,        // signed by a key this device does not trust
    BadSignature,      // the signature does not match the catalog
    UnknownFormat,     // a newer catalog format: the store app needs an update
    BadCatalog,        // signed, but a field is missing or not allowed
    Older,             // an earlier catalog than the last one accepted
    TooFarAhead,       // its sequence is over kMaxSequenceStep past the last one
};

/// A short English name for a result, for logs.
const char* CatalogResultName(CatalogResult result);

/// Checks the signature, then reads the catalog into `out`. Nothing in
/// `catalogText` is parsed until its signature is known to be one of `keys`'.
///
/// `lastSequence` is the newest sequence this device knows of: the larger of
/// the last catalog it accepted and the minimum built into the store app.
/// An older catalog is refused, so a removed app cannot be brought back by
/// serving an old catalog. Build that minimum into each release of the store
/// app (the sequence current when it was built): a device that has stored
/// nothing yet, new or wiped, would otherwise take any catalog ever signed.
///
/// A key that is not a real key (all zero, or any of the few values anyone
/// can sign for) is never trusted, even when it is in `keys`. `out` is
/// changed only on Ok.
CatalogResult ReadCatalog(const std::string& catalogText, const std::string& signatureText,
                                         const TrustedKey* keys, size_t keyCount, int64_t lastSequence, Catalog& out);

/// ReadCatalog as the owner's signing tool uses it: it also refuses a member
/// name the format does not have, so a misspelt "pulled" is caught before
/// signing instead of being skipped by every device.
CatalogResult ReadCatalogStrictly(const std::string& catalogText, const std::string& signatureText,
                                                 const TrustedKey* keys, size_t keyCount, int64_t lastSequence,
                                                 Catalog& out);

/// The signature file for `catalogText`, signed with the secret `seed`.
std::string SignCatalog(const std::string& catalogText, const uint8_t seed[kEd25519SeedSize]);

/// The capabilities `file` needs that are not in `provided`, the capability
/// names of the device's platform. Empty when the device has all of them.
std::vector<std::string> MissingNeeds(const CatalogFile& file, const std::vector<std::string>& provided);

/// True when a screen of `width` by `height` pixels is at least as large as
/// `file` asks for. A file that asks for nothing fits any screen.
bool FitsScreen(const CatalogFile& file, uint32_t width, uint32_t height);

/// True when `models`, ids separated by spaces as a file's testedOn and
/// notOn hold them, names `model`. An empty `model` is never named.
bool ListsModel(const std::string& models, const std::string& model);

/// What the store says about how `file` runs on the device family `family`,
/// for a device that FileForDevice gave it.
DeviceMark MarkForDevice(const CatalogFile& file, const std::string& family);

/// The file of `app` this device can run: built for `target`, with nothing
/// it needs missing from `provided`, on a screen that is large enough, and
/// not on a family the developer says it does not run on. `family` is the
/// device's family in the store's device list (the model's own id when it
/// is a family of one), or empty when it has none. Null when there is no
/// such file, and the store shows the app as one that does not run there.
/// The same check the store's web page makes for each device model.
const CatalogFile* FileForDevice(const CatalogApp& app, const std::string& target,
                                                const std::string& family, const std::vector<std::string>& provided,
                                                uint32_t width, uint32_t height);

/// True when `path` may name a store file. It is relative, with parts joined
/// by '/'. Each part is lowercase letters, digits, '.', '-' and '_', starts
/// with a letter or digit, ends with a letter or digit, and is not a name
/// Windows keeps for devices (con, nul, com1...). So two paths never differ
/// only by something a file system drops or folds.
bool IsSafeStorePath(const std::string& path);

/// True when `id` may name a target: parts joined by '.', each of lowercase
/// letters, digits, '-' and '_' that starts and ends with a letter or digit.
/// At most 64 characters.
bool IsSafeStoreId(const std::string& id);

/// True when `id` may name an app: a safe id of two parts or more, as in
/// "com.example.game".
bool IsSafeAppId(const std::string& id);

}  // namespace DekiStore
