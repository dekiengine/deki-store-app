#include "TactilityInstall.h"

#include "StoreFiles.h"

#include <cstdio>
#include <cstring>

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

}  // namespace

std::string TarManifestId(const std::string& path)
{
    FILE* file = std::fopen(path.c_str(), "rb");
    if (!file)
    {
        return {};
    }
    std::string id;
    char header[kBlock];
    // Headers one after another, each followed by its file in whole blocks;
    // two empty blocks end the tar.
    while (std::fread(header, 1, kBlock, file) == kBlock && header[0] != '\0')
    {
        uint64_t size = 0;
        if (!Octal(header + 124, 12, size))
        {
            break;
        }
        std::string name = Field(header, 100);
        if (std::memcmp(header + 257, "ustar", 5) == 0 && header[345] != '\0')
        {
            name = Field(header + 345, 155) + "/" + name;
        }
        if (name.rfind("./", 0) == 0)
        {
            name.erase(0, 2);
        }
        const char type = header[156];
        if (name == "manifest.properties" && (type == '0' || type == '\0'))
        {
            if (size > kMaxManifest)
            {
                break;
            }
            std::string text(static_cast<size_t>(size), '\0');
            if (std::fread(text.data(), 1, text.size(), file) != text.size())
            {
                break;
            }
            size_t at = 0;
            while (at < text.size())
            {
                size_t end = text.find('\n', at);
                if (end == std::string::npos)
                {
                    end = text.size();
                }
                std::string line = text.substr(at, end - at);
                if (!line.empty() && line.back() == '\r')
                {
                    line.pop_back();
                }
                if (line.rfind("id=", 0) == 0)
                {
                    id = line.substr(3);
                    break;
                }
                at = end + 1;
            }
            break;
        }
        const uint64_t skip = (size + kBlock - 1) / kBlock * kBlock;
        if (std::fseek(file, static_cast<long>(skip), SEEK_CUR) != 0)
        {
            break;
        }
    }
    std::fclose(file);
    return id;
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
