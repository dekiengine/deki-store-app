#include "StoreFiles.h"

#include "../catalog/Hash.h"

#include <fstream>
#include <system_error>
#include <vector>

namespace fs = std::filesystem;

namespace Store
{

fs::path PathOf(const std::string& utf8)
{
    return fs::path(std::u8string(utf8.begin(), utf8.end()));
}

std::string TextOf(const fs::path& path)
{
    const std::u8string text = path.generic_u8string();
    return std::string(text.begin(), text.end());
}

bool ReadFile(const std::string& path, size_t maxBytes, std::string& out)
{
    std::ifstream in(PathOf(path), std::ios::binary);
    if (!in)
    {
        return false;
    }
    out.clear();
    char buffer[16 * 1024];
    while (in)
    {
        in.read(buffer, sizeof(buffer));
        out.append(buffer, static_cast<size_t>(in.gcount()));
        if (out.size() > maxBytes)
        {
            return false;
        }
    }
    return !in.bad();
}

bool WriteFileWhole(const std::string& path, const std::string& data)
{
    const fs::path target = PathOf(path);
    fs::path part = target;
    part += ".new";
    {
        std::ofstream out(part, std::ios::binary | std::ios::trunc);
        out.write(data.data(), static_cast<std::streamsize>(data.size()));
        if (!out.flush())
        {
            std::error_code ec;
            fs::remove(part, ec);
            return false;
        }
    }
    std::error_code ec;
    fs::rename(part, target, ec);
    if (ec)
    {
        fs::remove(part, ec);
        return false;
    }
    return true;
}

bool HashFile(const std::string& path, std::string& sha256, uint64_t& size)
{
    std::ifstream in(PathOf(path), std::ios::binary);
    if (!in)
    {
        return false;
    }
    DekiStore::Sha256 hash;
    std::vector<char> buffer(64 * 1024);
    size = 0;
    while (in)
    {
        in.read(buffer.data(), static_cast<std::streamsize>(buffer.size()));
        const size_t n = static_cast<size_t>(in.gcount());
        hash.Update(reinterpret_cast<const uint8_t*>(buffer.data()), n);
        size += n;
    }
    if (in.bad())
    {
        return false;
    }
    uint8_t digest[DekiStore::Sha256::kDigestSize];
    hash.Finish(digest);
    sha256 = DekiStore::ToHex(digest, sizeof(digest));
    return true;
}

}  // namespace Store
