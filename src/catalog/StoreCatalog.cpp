#include "StoreCatalog.h"

#include "CatalogJson.h"
#include "Hash.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <initializer_list>
#include <utility>

namespace DekiStore
{

namespace
{

constexpr const char* kSignatureHeader = "deki-store-signature 1";

// Signed in front of the catalog, so a signature made for a catalog can
// never be taken for a signature of anything else this key signs.
constexpr const char* kCatalogDomain = "deki-store catalog v1\n";

// Limits on what a signed catalog may hold. The signer is trusted, and these
// still keep a mistake on its side from filling a device's memory.
constexpr size_t kMaxApps = 2000;
constexpr size_t kMaxFilesPerApp = 32;
constexpr size_t kMaxPulled = 2000;

void FillParts(MessagePart parts[2], const std::string& catalogText)
{
    parts[0].data = reinterpret_cast<const uint8_t*>(kCatalogDomain);
    parts[0].size = std::strlen(kCatalogDomain);
    parts[1].data = reinterpret_cast<const uint8_t*>(catalogText.data());
    parts[1].size = catalogText.size();
}

// The next line of `text` from `position`, without its line end. Returns
// false at the end of the text.
bool NextLine(const std::string& text, size_t& position, std::string& line)
{
    if (position >= text.size())
    {
        return false;
    }
    size_t end = text.find('\n', position);
    if (end == std::string::npos)
    {
        end = text.size();
    }
    line = text.substr(position, end - position);
    if (!line.empty() && line.back() == '\r')
    {
        line.pop_back();
    }
    position = end + 1;
    return true;
}

bool ReadSignatureFile(const std::string& text, uint8_t key[kEd25519KeySize], uint8_t signature[kEd25519SignatureSize])
{
    // Header, key, signature and at most a final line end: about 220 bytes.
    if (text.size() > 256)
    {
        return false;
    }
    size_t position = 0;
    std::string line;
    if (!NextLine(text, position, line) || line != kSignatureHeader)
    {
        return false;
    }
    if (!NextLine(text, position, line) || !FromHex(line, key, kEd25519KeySize))
    {
        return false;
    }
    if (!NextLine(text, position, line) || !FromHex(line, signature, kEd25519SignatureSize))
    {
        return false;
    }
    return position >= text.size();
}

bool IsTrusted(const uint8_t key[kEd25519KeySize], const TrustedKey* keys, size_t keyCount)
{
    // A slot of a key list that was never filled is all zero. Zero is a
    // value anyone can sign for, so it is no key at all. (Ed25519Verify
    // refuses it too; this says why, and does not depend on it.)
    uint8_t any = 0;
    for (size_t i = 0; i < kEd25519KeySize; ++i)
    {
        any |= key[i];
    }
    if (any == 0)
    {
        return false;
    }
    for (size_t i = 0; i < keyCount; ++i)
    {
        if (std::memcmp(keys[i].bytes, key, kEd25519KeySize) == 0)
        {
            return true;
        }
    }
    return false;
}

// What looking for a member of an object found.
enum class Member : uint8_t
{
    Missing,
    Ok,
    Wrong,  // there, but of another type or out of range
};

// A whole number in [minimum, maximum] under `key`.
Member GetWhole(const JsonValue& object, const char* key, double minimum, double maximum, double& out)
{
    const JsonValue* value = object.Find(key);
    if (!value)
    {
        return Member::Missing;
    }
    if (value->type != JsonValue::Type::Number || !(value->number >= minimum && value->number <= maximum) ||
        std::floor(value->number) != value->number)
    {
        return Member::Wrong;
    }
    out = value->number;
    return Member::Ok;
}

// Text under `key`, within the length a catalog allows.
Member GetText(const JsonValue& object, const char* key, std::string& out)
{
    const JsonValue* value = object.Find(key);
    if (!value)
    {
        out.clear();
        return Member::Missing;
    }
    if (value->type != JsonValue::Type::String || value->text.size() > kMaxTextBytes)
    {
        return Member::Wrong;
    }
    out = value->text;
    return Member::Ok;
}

// Text that must be there and not empty.
bool GetRequiredText(const JsonValue& object, const char* key, std::string& out)
{
    return GetText(object, key, out) == Member::Ok && !out.empty();
}

// Text that may be left out, which reads as empty.
bool GetOptionalText(const JsonValue& object, const char* key, std::string& out)
{
    return GetText(object, key, out) != Member::Wrong;
}

// The array under `key`, or nullptr when it is missing or not an array.
const JsonValue* GetArray(const JsonValue& object, const char* key)
{
    const JsonValue* value = object.Find(key);
    return value && value->type == JsonValue::Type::Array ? value : nullptr;
}

// True when every member of `object` has one of these names.
bool HasOnly(const JsonValue& object, std::initializer_list<const char*> names)
{
    for (const auto& member : object.members)
    {
        bool known = false;
        for (const char* name : names)
        {
            known = known || member.first == name;
        }
        if (!known)
        {
            return false;
        }
    }
    return true;
}

bool IsLowerHex(const std::string& text, size_t length)
{
    if (text.size() != length)
    {
        return false;
    }
    for (char c : text)
    {
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f')))
        {
            return false;
        }
    }
    return true;
}

// A version as shown: letters, digits, '.', '+' and '-', 32 at most.
bool IsVersionText(const std::string& text)
{
    if (text.empty() || text.size() > 32)
    {
        return false;
    }
    for (char c : text)
    {
        const bool allowed = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '.' ||
                             c == '+' || c == '-';
        if (!allowed)
        {
            return false;
        }
    }
    return true;
}

// Capability names separated by spaces: lowercase letters, digits, '-' and
// ' '.
bool IsNeedsList(const std::string& text)
{
    for (char c : text)
    {
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == ' '))
        {
            return false;
        }
    }
    return true;
}

bool IsLetterOrDigit(char c)
{
    return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9');
}

// One part of an id: lowercase letters, digits, '-' and '_', starting and
// ending with a letter or digit.
bool IsIdPart(const std::string& text, size_t start, size_t end)
{
    if (end <= start || !IsLetterOrDigit(text[start]) || !IsLetterOrDigit(text[end - 1]))
    {
        return false;
    }
    for (size_t i = start; i < end; ++i)
    {
        if (!IsLetterOrDigit(text[i]) && text[i] != '-' && text[i] != '_')
        {
            return false;
        }
    }
    return true;
}

// True when `name` is one Windows keeps for a device, with any ending:
// "con", "nul.txt", "com1.app".
bool IsDeviceName(const std::string& name)
{
    const std::string stem = name.substr(0, name.find('.'));
    for (const char* reserved : { "con", "prn", "aux", "nul" })
    {
        if (stem == reserved)
        {
            return true;
        }
    }
    if (stem.size() == 4 && (stem.compare(0, 3, "com") == 0 || stem.compare(0, 3, "lpt") == 0))
    {
        return stem[3] >= '0' && stem[3] <= '9';
    }
    return false;
}

// "<width>x<height>", each a whole number from 1 to 4096 without leading
// zeros, as in "320x240".
bool ReadScreenSize(const std::string& text, uint32_t& width, uint32_t& height)
{
    const size_t x = text.find('x');
    if (x == std::string::npos)
    {
        return false;
    }
    uint32_t values[2] = {};
    const std::string parts[2] = { text.substr(0, x), text.substr(x + 1) };
    for (int i = 0; i < 2; ++i)
    {
        const std::string& part = parts[i];
        if (part.empty() || part.size() > 4 || part[0] == '0')
        {
            return false;
        }
        for (char c : part)
        {
            if (c < '0' || c > '9')
            {
                return false;
            }
            values[i] = values[i] * 10 + static_cast<uint32_t>(c - '0');
        }
        if (values[i] > 4096)
        {
            return false;
        }
    }
    width = values[0];
    height = values[1];
    return true;
}

// Device model ids separated by single spaces: at most kMaxTestedOn, each a
// safe store id, none twice. Empty is no list.
bool IsModelList(const std::string& text)
{
    if (text.empty())
    {
        return true;
    }
    std::vector<std::string> ids;
    size_t start = 0;
    while (start <= text.size())
    {
        size_t end = text.find(' ', start);
        if (end == std::string::npos)
        {
            end = text.size();
        }
        const std::string id = text.substr(start, end - start);
        if (!IsSafeStoreId(id) || std::find(ids.begin(), ids.end(), id) != ids.end())
        {
            return false;
        }
        ids.push_back(id);
        if (ids.size() > kMaxTestedOn)
        {
            return false;
        }
        start = end + 1;
    }
    return true;
}

bool ReadFile(const JsonValue& object, bool strict, CatalogFile& file)
{
    if (object.type != JsonValue::Type::Object ||
        (strict && !HasOnly(object, { "target", "path", "sizeBytes", "sha256", "download", "needs", "minScreen",
                                      "testedOn", "notOn", "verifiedOn" })))
    {
        return false;
    }
    if (!GetRequiredText(object, "target", file.target) || !GetRequiredText(object, "path", file.path) ||
        !GetRequiredText(object, "sha256", file.sha256))
    {
        return false;
    }
    if (!IsSafeStoreId(file.target) || !IsSafeStorePath(file.path) || !IsLowerHex(file.sha256, 64))
    {
        return false;
    }
    double size = 0.0;
    if (GetWhole(object, "sizeBytes", 1.0, kMaxFileBytes, size) != Member::Ok)
    {
        return false;
    }
    file.sizeBytes = static_cast<uint32_t>(size);

    std::string download;
    const Member found = GetText(object, "download", download);
    if (found == Member::Wrong)
    {
        return false;
    }
    if (found == Member::Missing || download == "public")
    {
        file.download = DownloadKind::Public;
    }
    else if (download == "owned")
    {
        file.download = DownloadKind::Owned;
    }
    else
    {
        return false;
    }

    std::string minScreen;
    if (!GetOptionalText(object, "needs", file.needs) || !IsNeedsList(file.needs) ||
        !GetOptionalText(object, "minScreen", minScreen) || !GetOptionalText(object, "testedOn", file.testedOn) ||
        !IsModelList(file.testedOn) || !GetOptionalText(object, "notOn", file.notOn) || !IsModelList(file.notOn) ||
        !GetOptionalText(object, "verifiedOn", file.verifiedOn) || !IsModelList(file.verifiedOn))
    {
        return false;
    }
    // A model the file was run on and does not run on: one of the two is
    // wrong, and nothing says which.
    size_t start = 0;
    while (start < file.notOn.size())
    {
        size_t end = file.notOn.find(' ', start);
        if (end == std::string::npos)
        {
            end = file.notOn.size();
        }
        const std::string model = file.notOn.substr(start, end - start);
        if (ListsModel(file.testedOn, model) || ListsModel(file.verifiedOn, model))
        {
            return false;
        }
        start = end + 1;
    }
    if (!minScreen.empty() && !ReadScreenSize(minScreen, file.minWidth, file.minHeight))
    {
        return false;
    }
    return true;
}

bool EndsWith(const std::string& text, const char* ending)
{
    const size_t length = std::strlen(ending);
    return text.size() > length && text.compare(text.size() - length, length, ending) == 0;
}

bool ReadImage(const JsonValue& object, bool strict, CatalogImage& image)
{
    if (object.type != JsonValue::Type::Object ||
        (strict && !HasOnly(object, { "path", "width", "height", "sizeBytes", "sha256" })))
    {
        return false;
    }
    if (!GetRequiredText(object, "path", image.path) || !GetRequiredText(object, "sha256", image.sha256))
    {
        return false;
    }
    // A PNG and nothing else: the store's review writes every picture out
    // again as one, so no other kind of file is ever published as a picture.
    if (!IsSafeStorePath(image.path) || !EndsWith(image.path, ".png") || !IsLowerHex(image.sha256, 64))
    {
        return false;
    }
    double width = 0.0;
    double height = 0.0;
    double size = 0.0;
    if (GetWhole(object, "width", 1.0, 4096.0, width) != Member::Ok ||
        GetWhole(object, "height", 1.0, 4096.0, height) != Member::Ok ||
        GetWhole(object, "sizeBytes", 1.0, kMaxImageBytes, size) != Member::Ok)
    {
        return false;
    }
    image.width = static_cast<uint32_t>(width);
    image.height = static_cast<uint32_t>(height);
    image.sizeBytes = static_cast<uint32_t>(size);
    return true;
}

bool ReadApp(const JsonValue& object, bool strict, CatalogApp& app)
{
    if (object.type != JsonValue::Type::Object ||
        (strict && !HasOnly(object, { "id", "name", "developer", "summary", "version", "versionCode", "category",
                                      "priceCents", "files", "screenshots" })))
    {
        return false;
    }
    if (!GetRequiredText(object, "id", app.id) || !IsSafeAppId(app.id))
    {
        return false;
    }
    if (!GetRequiredText(object, "name", app.name) || !GetRequiredText(object, "developer", app.developer) ||
        !GetOptionalText(object, "summary", app.summary) || !GetRequiredText(object, "version", app.version))
    {
        return false;
    }
    if (!IsVersionText(app.version))
    {
        return false;
    }
    std::string category;
    if (!GetRequiredText(object, "category", category) || !IsSafeStoreId(category))
    {
        return false;
    }
    if (category == "game")
    {
        app.category = AppCategory::Game;
    }
    else if (category == "app" || !strict)
    {
        // A kind from a later catalog is shown as an app.
        app.category = AppCategory::App;
    }
    else
    {
        return false;
    }
    double versionCode = 0.0;
    double price = 0.0;
    if (GetWhole(object, "versionCode", 1.0, 2000000000.0, versionCode) != Member::Ok)
    {
        return false;
    }
    if (GetWhole(object, "priceCents", 0.0, 100000000.0, price) == Member::Wrong)
    {
        return false;
    }
    app.versionCode = static_cast<int32_t>(versionCode);
    app.priceCents = static_cast<int32_t>(price);

    const JsonValue* files = GetArray(object, "files");
    if (!files || files->items.empty() || files->items.size() > kMaxFilesPerApp)
    {
        return false;
    }
    app.files.reserve(files->items.size());
    for (const JsonValue& item : files->items)
    {
        CatalogFile file;
        if (!ReadFile(item, strict, file) || app.FindFile(file.target) != nullptr)
        {
            return false;
        }
        app.files.push_back(std::move(file));
    }

    // Pictures may be left out. When they are there they must be the list.
    if (object.Find("screenshots") != nullptr)
    {
        const JsonValue* screenshots = GetArray(object, "screenshots");
        if (!screenshots || screenshots->items.size() > kMaxScreenshots)
        {
            return false;
        }
        app.screenshots.reserve(screenshots->items.size());
        for (const JsonValue& item : screenshots->items)
        {
            CatalogImage image;
            if (!ReadImage(item, strict, image))
            {
                return false;
            }
            // One path is one picture, and never also a file of the app.
            for (const CatalogImage& other : app.screenshots)
            {
                if (other.path == image.path)
                {
                    return false;
                }
            }
            for (const CatalogFile& file : app.files)
            {
                if (file.path == image.path)
                {
                    return false;
                }
            }
            app.screenshots.push_back(std::move(image));
        }
    }
    return true;
}

CatalogResult ReadCatalogWith(const std::string& catalogText, const std::string& signatureText, const TrustedKey* keys,
                              size_t keyCount, int64_t lastSequence, bool strict, Catalog& out)
{
    if (catalogText.size() > kMaxCatalogBytes)
    {
        return CatalogResult::TooLarge;
    }
    uint8_t key[kEd25519KeySize];
    uint8_t signature[kEd25519SignatureSize];
    if (!ReadSignatureFile(signatureText, key, signature))
    {
        return CatalogResult::BadSignatureFile;
    }
    if (!IsTrusted(key, keys, keyCount))
    {
        return CatalogResult::UnknownKey;
    }
    MessagePart parts[2];
    FillParts(parts, catalogText);
    if (!Ed25519Verify(key, signature, parts, 2))
    {
        return CatalogResult::BadSignature;
    }

    // From here the text is known to be what the store owner signed.
    JsonValue root;
    if (!ParseCatalogJson(catalogText, root) || root.type != JsonValue::Type::Object)
    {
        return CatalogResult::BadCatalog;
    }
    double format = 0.0;
    if (GetWhole(root, "format", 1.0, 1000000.0, format) != Member::Ok)
    {
        return CatalogResult::BadCatalog;
    }
    if (static_cast<int>(format) != kCatalogFormat)
    {
        return CatalogResult::UnknownFormat;
    }
    if (strict && !HasOnly(root, { "format", "sequence", "issued", "apps", "pulled" }))
    {
        return CatalogResult::BadCatalog;
    }
    double sequence = 0.0;
    // 2^53 - 1: the largest whole number every JSON reader carries exactly.
    if (GetWhole(root, "sequence", 1.0, 9007199254740991.0, sequence) != Member::Ok)
    {
        return CatalogResult::BadCatalog;
    }
    double issued = 0.0;
    if (GetWhole(root, "issued", 1.0, 9007199254740991.0, issued) == Member::Wrong)
    {
        return CatalogResult::BadCatalog;
    }

    Catalog catalog;
    catalog.sequence = static_cast<int64_t>(sequence);
    catalog.issuedAt = static_cast<int64_t>(issued);
    if (catalog.sequence < lastSequence)
    {
        return CatalogResult::Older;
    }
    if (lastSequence > 0 && catalog.sequence - lastSequence > kMaxSequenceStep)
    {
        return CatalogResult::TooFarAhead;
    }

    const JsonValue* apps = GetArray(root, "apps");
    if (!apps || apps->items.size() > kMaxApps)
    {
        return CatalogResult::BadCatalog;
    }
    catalog.apps.reserve(apps->items.size());
    for (const JsonValue& item : apps->items)
    {
        CatalogApp app;
        if (!ReadApp(item, strict, app) || catalog.FindApp(app.id) != nullptr)
        {
            return CatalogResult::BadCatalog;
        }
        catalog.apps.push_back(std::move(app));
    }

    // "pulled" may be left out. When it is there it must be the list: a
    // wrong type read as "nothing pulled" would keep a removed app installed.
    if (root.Find("pulled") != nullptr)
    {
        const JsonValue* pulled = GetArray(root, "pulled");
        if (!pulled || pulled->items.size() > kMaxPulled)
        {
            return CatalogResult::BadCatalog;
        }
        catalog.pulled.reserve(pulled->items.size());
        for (const JsonValue& item : pulled->items)
        {
            PulledApp app;
            // An app is listed or pulled, never both, and pulled once.
            if (item.type != JsonValue::Type::Object || (strict && !HasOnly(item, { "id", "reason" })) ||
                !GetRequiredText(item, "id", app.id) || !IsSafeAppId(app.id) ||
                !GetOptionalText(item, "reason", app.reason) || catalog.FindApp(app.id) != nullptr ||
                catalog.IsPulled(app.id))
            {
                return CatalogResult::BadCatalog;
            }
            catalog.pulled.push_back(std::move(app));
        }
    }

    out = std::move(catalog);
    return CatalogResult::Ok;
}

}  // namespace

const CatalogFile* CatalogApp::FindFile(const std::string& target) const
{
    for (const CatalogFile& file : files)
    {
        if (file.target == target)
        {
            return &file;
        }
    }
    return nullptr;
}

const CatalogApp* Catalog::FindApp(const std::string& id) const
{
    for (const CatalogApp& app : apps)
    {
        if (app.id == id)
        {
            return &app;
        }
    }
    return nullptr;
}

bool Catalog::IsPulled(const std::string& id) const
{
    for (const PulledApp& app : pulled)
    {
        if (app.id == id)
        {
            return true;
        }
    }
    return false;
}

const char* CatalogResultName(CatalogResult result)
{
    switch (result)
    {
        case CatalogResult::Ok: return "ok";
        case CatalogResult::TooLarge: return "catalog too large";
        case CatalogResult::BadSignatureFile: return "signature file not readable";
        case CatalogResult::UnknownKey: return "signed by an unknown key";
        case CatalogResult::BadSignature: return "signature does not match";
        case CatalogResult::UnknownFormat: return "newer catalog format";
        case CatalogResult::BadCatalog: return "catalog not valid";
        case CatalogResult::Older: return "older than the last catalog";
        case CatalogResult::TooFarAhead: return "sequence too far past the last catalog";
    }
    return "unknown";
}

CatalogResult ReadCatalog(const std::string& catalogText, const std::string& signatureText, const TrustedKey* keys,
                          size_t keyCount, int64_t lastSequence, Catalog& out)
{
    return ReadCatalogWith(catalogText, signatureText, keys, keyCount, lastSequence, false, out);
}

CatalogResult ReadCatalogStrictly(const std::string& catalogText, const std::string& signatureText,
                                  const TrustedKey* keys, size_t keyCount, int64_t lastSequence, Catalog& out)
{
    return ReadCatalogWith(catalogText, signatureText, keys, keyCount, lastSequence, true, out);
}

std::string SignCatalog(const std::string& catalogText, const uint8_t seed[kEd25519SeedSize])
{
    uint8_t key[kEd25519KeySize];
    uint8_t signature[kEd25519SignatureSize];
    Ed25519PublicKey(seed, key);
    MessagePart parts[2];
    FillParts(parts, catalogText);
    Ed25519Sign(seed, parts, 2, signature);

    std::string text = kSignatureHeader;
    text += '\n';
    text += ToHex(key, sizeof(key));
    text += '\n';
    text += ToHex(signature, sizeof(signature));
    text += '\n';
    return text;
}

bool IsSafeStorePath(const std::string& path)
{
    if (path.empty() || path.size() > 200)
    {
        return false;
    }
    size_t partStart = 0;
    for (size_t i = 0; i <= path.size(); ++i)
    {
        if (i < path.size() && path[i] != '/')
        {
            continue;
        }
        // The end of a part.
        const std::string part = path.substr(partStart, i - partStart);
        if (part.empty() || !IsLetterOrDigit(part.front()) || !IsLetterOrDigit(part.back()) || IsDeviceName(part))
        {
            return false;
        }
        for (char c : part)
        {
            if (!IsLetterOrDigit(c) && c != '.' && c != '-' && c != '_')
            {
                return false;
            }
        }
        partStart = i + 1;
    }
    return true;
}

bool IsSafeStoreId(const std::string& id)
{
    if (id.empty() || id.size() > 64)
    {
        return false;
    }
    size_t partStart = 0;
    for (size_t i = 0; i <= id.size(); ++i)
    {
        if (i < id.size() && id[i] != '.')
        {
            continue;
        }
        if (!IsIdPart(id, partStart, i))
        {
            return false;
        }
        partStart = i + 1;
    }
    return true;
}

bool IsSafeAppId(const std::string& id)
{
    return IsSafeStoreId(id) && id.find('.') != std::string::npos;
}

std::vector<std::string> MissingNeeds(const CatalogFile& file, const std::vector<std::string>& provided)
{
    std::vector<std::string> missing;
    size_t start = 0;
    while (start < file.needs.size())
    {
        size_t end = file.needs.find(' ', start);
        if (end == std::string::npos)
        {
            end = file.needs.size();
        }
        const std::string need = file.needs.substr(start, end - start);
        const bool known = std::find(provided.begin(), provided.end(), need) != provided.end() ||
                           std::find(missing.begin(), missing.end(), need) != missing.end();
        if (!need.empty() && !known)
        {
            missing.push_back(need);
        }
        start = end + 1;
    }
    return missing;
}

bool FitsScreen(const CatalogFile& file, uint32_t width, uint32_t height)
{
    return width >= file.minWidth && height >= file.minHeight;
}

bool ListsModel(const std::string& models, const std::string& model)
{
    if (model.empty())
    {
        return false;
    }
    size_t start = 0;
    while (start < models.size())
    {
        size_t end = models.find(' ', start);
        if (end == std::string::npos)
        {
            end = models.size();
        }
        if (models.compare(start, end - start, model) == 0)
        {
            return true;
        }
        start = end + 1;
    }
    return false;
}

DeviceMark MarkForDevice(const CatalogFile& file, const std::string& family)
{
    if (ListsModel(file.verifiedOn, family))
    {
        return DeviceMark::Verified;
    }
    return ListsModel(file.testedOn, family) ? DeviceMark::Tested : DeviceMark::Unknown;
}

const CatalogFile* FileForDevice(const CatalogApp& app, const std::string& target, const std::string& family,
                                 const std::vector<std::string>& provided, uint32_t width, uint32_t height)
{
    const CatalogFile* file = app.FindFile(target);
    if (file == nullptr || ListsModel(file->notOn, family) || !MissingNeeds(*file, provided).empty() ||
        !FitsScreen(*file, width, height))
    {
        return nullptr;
    }
    return file;
}

}  // namespace DekiStore
