#include "StoreFiles.h"

#include "../catalog/Hash.h"

#include <cstdio>
#include <vector>

#ifdef _WIN32
#include <fstream>
#include <system_error>
#else
#include <cerrno>
#include <sys/stat.h>
#endif

namespace Store
{

#ifndef ESP_PLATFORM

std::filesystem::path PathOf(const std::string& utf8)
{
    return std::filesystem::path(std::u8string(utf8.begin(), utf8.end()));
}

std::string TextOf(const std::filesystem::path& path)
{
    const std::u8string text = path.generic_u8string();
    return std::string(text.begin(), text.end());
}

#endif

#ifdef _WIN32

namespace fs = std::filesystem;

namespace
{

// The file opened for reading or writing, as the C library's FILE.
FILE* Open(const std::string& path, bool write)
{
    return _wfopen(PathOf(path).c_str(), write ? L"wb" : L"rb");
}

bool Rename(const std::string& from, const std::string& to)
{
    std::error_code ec;
    fs::rename(PathOf(from), PathOf(to), ec);
    return !ec;
}

}  // namespace

bool MakeFolders(const std::string& path)
{
    std::error_code ec;
    fs::create_directories(PathOf(path), ec);
    return fs::is_directory(PathOf(path), ec);
}

void RemoveFile(const std::string& path)
{
    std::error_code ec;
    fs::remove(PathOf(path), ec);
}

bool Exists(const std::string& path)
{
    std::error_code ec;
    return fs::exists(PathOf(path), ec);
}

#else

namespace
{

FILE* Open(const std::string& path, bool write)
{
    return std::fopen(path.c_str(), write ? "wb" : "rb");
}

bool Rename(const std::string& from, const std::string& to)
{
    if (std::rename(from.c_str(), to.c_str()) == 0)
    {
        return true;
    }
    // Some file systems (FAT on a device's card) do not rename onto a file
    // that is there: the old one goes only once the new one is whole.
    std::remove(to.c_str());
    return std::rename(from.c_str(), to.c_str()) == 0;
}

}  // namespace

bool MakeFolders(const std::string& path)
{
    std::string sofar;
    size_t at = 0;
    while (at <= path.size())
    {
        size_t slash = path.find('/', at);
        if (slash == std::string::npos)
        {
            slash = path.size();
        }
        sofar = path.substr(0, slash);
        if (!sofar.empty())
        {
            mkdir(sofar.c_str(), 0777);  // already there is fine
        }
        at = slash + 1;
    }
    struct stat info{};
    return stat(path.c_str(), &info) == 0 && S_ISDIR(info.st_mode);
}

void RemoveFile(const std::string& path)
{
    std::remove(path.c_str());
}

bool Exists(const std::string& path)
{
    struct stat info{};
    return stat(path.c_str(), &info) == 0;
}

#endif

bool ReadFile(const std::string& path, size_t maxBytes, std::string& out)
{
    FILE* file = Open(path, false);
    if (!file)
    {
        return false;
    }
    out.clear();
    std::vector<char> buffer(16 * 1024);
    size_t got = 0;
    bool ok = true;
    while ((got = std::fread(buffer.data(), 1, buffer.size(), file)) > 0)
    {
        out.append(buffer.data(), got);
        if (out.size() > maxBytes)
        {
            ok = false;
            break;
        }
    }
    ok = ok && !std::ferror(file);
    std::fclose(file);
    return ok;
}

bool WriteFileWhole(const std::string& path, const std::string& data)
{
    const std::string part = path + ".new";
    FILE* file = Open(part, true);
    if (!file)
    {
        return false;
    }
    const bool written = std::fwrite(data.data(), 1, data.size(), file) == data.size();
    if (std::fclose(file) != 0 || !written || !Rename(part, path))
    {
        RemoveFile(part);
        return false;
    }
    return true;
}

bool HashFile(const std::string& path, std::string& sha256, uint64_t& size)
{
    FILE* file = Open(path, false);
    if (!file)
    {
        return false;
    }
    DekiStore::Sha256 hash;
    std::vector<uint8_t> buffer(16 * 1024);
    size = 0;
    size_t got = 0;
    while ((got = std::fread(buffer.data(), 1, buffer.size(), file)) > 0)
    {
        hash.Update(buffer.data(), got);
        size += got;
    }
    const bool ok = !std::ferror(file);
    std::fclose(file);
    if (!ok)
    {
        return false;
    }
    uint8_t digest[DekiStore::Sha256::kDigestSize];
    hash.Finish(digest);
    sha256 = DekiStore::ToHex(digest, sizeof(digest));
    return true;
}

}  // namespace Store
