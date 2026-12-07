#include "TactilityInstall.h"

#include "StoreFiles.h"

#include <cstdio>
#include <cstring>
#include <map>

#if defined(DEKI_TACTILITY_TARGET) && defined(ESP_PLATFORM) && !defined(DEKI_EDITOR)
#define DEKI_STORE_ON_TACTILITY 1
extern "C"
{
#include <app/install.h>
}
#endif

namespace Store
{
namespace
{

constexpr size_t kBlock = 512;
constexpr size_t kMaxManifest = 4096;

// A tar header's number: octal digits, ended by a space or a zero byte.
bool Octal(const char* field, size_t length, uint64_t& out)
{
    out = 0;
    size_t i = 0;
    while (i < length && field[i] == ' ')
    {
        ++i;
    }
    bool any = false;
    for (; i < length && field[i] >= '0' && field[i] <= '7'; ++i)
    {
        out = out * 8 + static_cast<uint64_t>(field[i] - '0');
        any = true;
    }
    return any;
}

std::string Field(const char* field, size_t length)
{
    return std::string(field, strnlen(field, length));
}

// A name as Tactility's untar writes it: "./a", "/a" and "a//b" land where
// "a" and "a/b" do.
std::string Normalized(const std::string& name)
{
    std::string out;
    size_t at = 0;
    while (at <= name.size())
    {
        size_t slash = name.find('/', at);
        if (slash == std::string::npos)
        {
            slash = name.size();
        }
        const std::string part = name.substr(at, slash - at);
        if (!part.empty() && part != ".")
        {
            out += (out.empty() ? "" : "/") + part;
        }
        at = slash + 1;
    }
    return out;
}

// Whether the entry is written where the manifest goes: on a FAT card, in
// any case.
bool IsManifest(const std::string& name)
{
    std::string lower = Normalized(name);
    for (char& c : lower)
    {
        if (c >= 'A' && c <= 'Z')
        {
            c = static_cast<char>(c - 'A' + 'a');
        }
    }
    return lower == "manifest.properties";
}

std::string Trimmed(const std::string& text)
{
    const size_t start = text.find_first_not_of(" \t\r\n");
    if (start == std::string::npos)
    {
        return {};
    }
    return text.substr(start, text.find_last_not_of(" \t\r\n") - start + 1);
}

// The id Tactility installs the package under, read as Tactility reads the
// manifest (app-module's load_properties): lines trimmed, '#' starts a
// comment, "key=value" with both trimmed. There the last of a key wins, so a
// key given twice is refused here, and so is a zero byte (Tactility drops the
// rest of a line after one, and joins it to the next). The id is "id" in a
// 0.3 manifest and "app.id" in a 0.2 one.
std::string PackageId(const std::string& text)
{
    if (text.find('\0') != std::string::npos)
    {
        return {};
    }
    std::map<std::string, std::string> properties;
    size_t at = 0;
    while (at < text.size())
    {
        size_t end = text.find('\n', at);
        if (end == std::string::npos)
        {
            end = text.size();
        }
        const std::string line = Trimmed(text.substr(at, end - at));
        at = end + 1;
        const size_t equals = line.find('=');
        if (line.empty() || line[0] == '#' || equals == std::string::npos)
        {
            continue;
        }
        if (!properties.emplace(Trimmed(line.substr(0, equals)), Trimmed(line.substr(equals + 1))).second)
        {
            return {};
        }
    }
    const auto version = properties.find("manifest.version");
    const char* key = nullptr;
    if (version != properties.end() && version->second == "0.3")
    {
        key = "id";
    }
    else if (version != properties.end() && version->second == "0.2")
    {
        key = "app.id";
    }
    const auto id = key ? properties.find(key) : properties.end();
    return id == properties.end() ? std::string() : id->second;
}

// The manifest's text, when the tar has exactly one, at its root, and
// nothing Tactility might read another way: no pax or GNU headers (which
// rename the entry after them), no entry larger than what follows it.
bool ReadManifest(FILE* file, std::string& manifest)
{
    // Every offset below is within the file's size, which ftell gave as a
    // long, so seeking to one cannot wrap where a long is 32 bits.
    if (std::fseek(file, 0, SEEK_END) != 0)
    {
        return false;
    }
    const long end = std::ftell(file);
    if (end < 0)
    {
        return false;
    }
    const uint64_t fileSize = static_cast<uint64_t>(end);
    uint64_t at = 0;
    int manifests = 0;
    char header[kBlock];
    // Headers one after another, each followed by its file in whole blocks;
    // an empty block ends the tar.
    while (fileSize - at >= kBlock)
    {
        if (std::fseek(file, static_cast<long>(at), SEEK_SET) != 0 || std::fread(header, 1, kBlock, file) != kBlock)
        {
            return false;
        }
        if (header[0] == '\0')
        {
            break;
        }
        uint64_t size = 0;
        const char type = header[156];
        if (!Octal(header + 124, 12, size) || type == 'x' || type == 'g' || type == 'L' || type == 'K')
        {
            return false;
        }
        const uint64_t blocks = size / kBlock + (size % kBlock != 0 ? 1 : 0);
        if (blocks > (fileSize - at - kBlock) / kBlock)
        {
            return false;  // larger than the file
        }
        std::string name = Field(header, 100);
        if (std::memcmp(header + 257, "ustar", 5) == 0 && header[345] != '\0')
        {
            name = Field(header + 345, 155) + "/" + name;
        }
        if (IsManifest(name))
        {
            if (++manifests > 1 || (type != '0' && type != '\0') || size > kMaxManifest)
            {
                return false;
            }
            manifest.assign(static_cast<size_t>(size), '\0');
            if (std::fread(manifest.data(), 1, manifest.size(), file) != manifest.size())
            {
                return false;
            }
        }
        at += kBlock + blocks * kBlock;
    }
    return manifests == 1;
}

}  // namespace

std::string TarManifestId(const std::string& path)
{
    FILE* file = std::fopen(path.c_str(), "rb");
    if (!file)
    {
        return {};
    }
    std::string manifest;
    const bool read = ReadManifest(file, manifest);
    std::fclose(file);
    return read ? PackageId(manifest) : std::string();
}

TactilityInstall::TactilityInstall(std::string storeId)
    : m_StoreId(std::move(storeId))
{
}

#if DEKI_STORE_ON_TACTILITY

namespace
{

bool InstalledHere(const std::string& id)
{
    char path[256] = {};
    return app_get_install_path(id.c_str(), path, sizeof(path)) == ERROR_NONE && Exists(path);
}

}  // namespace

bool TactilityInstall::Install(const std::string& file, const DekiStore::CatalogApp& app, const InstalledApp* before,
                               std::string& place, std::string& why)
{
    const std::string id = TarManifestId(file);
    if (id.empty() || id != app.id)
    {
        why = "the app does not say it is " + app.name;
        return false;
    }
    if (id == m_StoreId)
    {
        why = "the store does not install itself";
        return false;
    }
    if (!before && InstalledHere(id))
    {
        why = "an app with the same id is on this device already, put there another way";
        return false;
    }
    if (app_install(file.c_str()) != ERROR_NONE)
    {
        why = "Tactility could not install it";
        return false;
    }
    place = id;
    return true;
}

bool TactilityInstall::Remove(const InstalledApp& app, std::string& why)
{
    if (app.place.empty() || app.place == m_StoreId)
    {
        why = "it was not installed by the store";
        return false;
    }
    const error_t result = app_uninstall(app.place.c_str());
    if (result != ERROR_NONE && result != ERROR_NOT_FOUND)
    {
        why = "Tactility could not remove it (it may be in use)";
        return false;
    }
    return true;
}

bool TactilityInstall::IsThere(const InstalledApp& app) const
{
    return !app.place.empty() && InstalledHere(app.place);
}

#else

// Anywhere else (the editor, tests): nothing can be installed.
bool TactilityInstall::Install(const std::string&, const DekiStore::CatalogApp&, const InstalledApp*, std::string&,
                               std::string& why)
{
    why = "apps for Tactility install only on Tactility";
    return false;
}

bool TactilityInstall::Remove(const InstalledApp&, std::string& why)
{
    why = "apps for Tactility install only on Tactility";
    return false;
}

bool TactilityInstall::IsThere(const InstalledApp&) const
{
    return false;
}

#endif

}  // namespace Store
