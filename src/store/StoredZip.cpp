#include "StoredZip.h"

// Not on Tactility, whose apps are installed by the system (TactilityInstall).
#ifndef ESP_PLATFORM

#include "StoreFiles.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <set>
#include <system_error>
#include <utility>

namespace fs = std::filesystem;

namespace Store
{

namespace
{
constexpr size_t kMaxEntries = 2000;

uint32_t Le16(const uint8_t* p)
{
    return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8);
}

uint32_t Le32(const uint8_t* p)
{
    return Le16(p) | (Le16(p + 2) << 16);
}

uint32_t Crc32Update(uint32_t crc, const uint8_t* data, size_t size)
{
    static const auto table = []
    {
        std::array<uint32_t, 256> t{};
        for (uint32_t n = 0; n < 256; ++n)
        {
            uint32_t c = n;
            for (int k = 0; k < 8; ++k)
            {
                c = (c & 1) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
            }
            t[n] = c;
        }
        return t;
    }();
    crc = ~crc;
    for (size_t i = 0; i < size; ++i)
    {
        crc = table[(crc ^ data[i]) & 0xFF] ^ (crc >> 8);
    }
    return ~crc;
}

bool ReadAt(std::ifstream& in, uint64_t at, uint8_t* out, size_t size)
{
    in.clear();
    in.seekg(static_cast<std::streamoff>(at));
    in.read(reinterpret_cast<char*>(out), static_cast<std::streamsize>(size));
    return static_cast<size_t>(in.gcount()) == size;
}

std::string Lower(std::string text)
{
    std::transform(text.begin(), text.end(), text.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return text;
}

bool IsScript(const std::string& name)
{
    const std::string lower = Lower(name);
    for (const char* end : { ".sh", ".bash", ".py", ".desktop" })
    {
        const size_t n = std::char_traits<char>::length(end);
        if (lower.size() >= n && lower.compare(lower.size() - n, n, end) == 0)
        {
            return true;
        }
    }
    return false;
}
}  // namespace

bool IsSafeEntryName(const std::string& name)
{
    if (name.empty() || name.size() > 200 || name.front() == '/' || name.back() == '/')
    {
        return false;
    }
    size_t start = 0;
    while (start <= name.size())
    {
        const size_t slash = name.find('/', start);
        const std::string part = name.substr(start, slash == std::string::npos ? std::string::npos : slash - start);
        if (part.empty() || part == "." || part == ".." || part.back() == '.' || part.back() == ' ')
        {
            return false;
        }
        for (const unsigned char c : part)
        {
            // Printable ASCII but what FAT or a shell reads as more than a name.
            if (c < 0x20 || c >= 0x7F || std::char_traits<char>::find("\\:*?\"<>|", 8, static_cast<char>(c)))
            {
                return false;
            }
        }
        if (slash == std::string::npos)
        {
            break;
        }
        start = slash + 1;
    }
    return true;
}

bool StoredZip::Open(const std::string& path, std::string& why)
{
    m_Path = path;
    m_Entries.clear();
    std::error_code ec;
    m_FileSize = fs::file_size(PathOf(path), ec);
    std::ifstream in(PathOf(path), std::ios::binary);
    if (ec || !in || m_FileSize < 22)
    {
        why = "the app's file cannot be read";
        return false;
    }

    // The end record is in the last 64 KiB and 22 bytes (it may have a comment).
    const uint64_t tail = std::min<uint64_t>(m_FileSize, 65535 + 22);
    std::vector<uint8_t> end(static_cast<size_t>(tail));
    if (!ReadAt(in, m_FileSize - tail, end.data(), end.size()))
    {
        why = "the app's file cannot be read";
        return false;
    }
    size_t record = std::string::npos;
    for (size_t i = end.size() - 22 + 1; i-- > 0;)
    {
        if (Le32(&end[i]) == 0x06054b50)
        {
            record = i;
            break;
        }
    }
    if (record == std::string::npos)
    {
        why = "the app is not a zip";
        return false;
    }
    const uint32_t count = Le16(&end[record + 10]);
    const uint32_t centralSize = Le32(&end[record + 12]);
    const uint32_t centralAt = Le32(&end[record + 16]);
    if (count > kMaxEntries || static_cast<uint64_t>(centralAt) + centralSize > m_FileSize)
    {
        why = "the app's zip is broken or holds too many files";
        return false;
    }
    std::vector<uint8_t> central(centralSize);
    if (!ReadAt(in, centralAt, central.data(), central.size()))
    {
        why = "the app's zip is broken";
        return false;
    }

    std::set<std::string> seen;  // folded to lower case: a FAT card does
    // Where each file lies, its local header and its bytes: no two may
    // share a byte, or a small zip names the same bytes a thousand times and
    // fills the card when written out.
    std::vector<std::pair<uint64_t, uint64_t>> spans;
    size_t at = 0;
    for (uint32_t n = 0; n < count; ++n)
    {
        if (at + 46 > central.size() || Le32(&central[at]) != 0x02014b50)
        {
            why = "the app's zip is broken";
            return false;
        }
        const uint8_t* e = &central[at];
        const uint32_t madeBy = Le16(e + 4) >> 8;
        const uint32_t flags = Le16(e + 8);
        const uint32_t method = Le16(e + 10);
        const uint32_t crc = Le32(e + 16);
        const uint32_t packed = Le32(e + 20);
        const uint32_t size = Le32(e + 24);
        const uint32_t nameLength = Le16(e + 28);
        const uint32_t extraLength = Le16(e + 30);
        const uint32_t commentLength = Le16(e + 32);
        const uint32_t attributes = Le32(e + 38);
        const uint32_t localAt = Le32(e + 42);
        if (at + 46 + nameLength + extraLength + commentLength > central.size())
        {
            why = "the app's zip is broken";
            return false;
        }
        const std::string name(reinterpret_cast<const char*>(e + 46), nameLength);
        at += 46 + nameLength + extraLength + commentLength;

        const uint32_t mode = madeBy == 3 ? attributes >> 16 : 0;
        if ((flags & 1) != 0)
        {
            why = "the app's zip has an encrypted file: " + name;
            return false;
        }
        if ((mode & 0170000) == 0120000)
        {
            why = "the app's zip has a link: " + name;
            return false;
        }
        if (!name.empty() && name.back() == '/')
        {
            continue;  // a folder: made as its files need it
        }
        if (!IsSafeEntryName(name))
        {
            why = "the app's zip has a file that would land outside its folder: " + name;
            return false;
        }
        if (IsScript(name))
        {
            why = "the app's zip has a script, which the store does not install: " + name;
            return false;
        }
        if (method != 0 || packed != size)
        {
            why = "the app's zip has a compressed file, which the store does not take: " + name;
            return false;
        }
        if (!seen.insert(Lower(name)).second)
        {
            why = "the app's zip has the same file twice: " + name;
            return false;
        }

        // The local header must agree on the name; its own length fields say
        // where the bytes start.
        uint8_t local[30];
        if (static_cast<uint64_t>(localAt) + 30 > m_FileSize || !ReadAt(in, localAt, local, sizeof(local)) ||
            Le32(local) != 0x04034b50)
        {
            why = "the app's zip is broken";
            return false;
        }
        const uint32_t localName = Le16(local + 26);
        const uint32_t localExtra = Le16(local + 28);
        std::string nameThere(localName, '\0');
        if (localName != nameLength ||
            !ReadAt(in, static_cast<uint64_t>(localAt) + 30, reinterpret_cast<uint8_t*>(nameThere.data()), localName) ||
            nameThere != name)
        {
            why = "the app's zip names a file two ways: " + name;
            return false;
        }
        const uint64_t dataAt = static_cast<uint64_t>(localAt) + 30 + localName + localExtra;
        if (dataAt + size > m_FileSize)
        {
            why = "the app's zip is cut short";
            return false;
        }
        spans.emplace_back(localAt, dataAt + size);
        ZipEntry entry;
        entry.name = name;
        entry.size = size;
        entry.crc32 = crc;
        entry.dataOffset = static_cast<uint32_t>(dataAt);
        entry.executable = (mode & 0111) != 0;
        m_Entries.push_back(entry);
    }
    std::sort(spans.begin(), spans.end());
    for (size_t i = 0; i < spans.size(); ++i)
    {
        if ((i > 0 && spans[i].first < spans[i - 1].second) || spans[i].second > centralAt)
        {
            why = "the app's zip has files that share their bytes";
            m_Entries.clear();
            return false;
        }
    }
    return true;
}

const ZipEntry* StoredZip::Find(const std::string& name) const
{
    for (const ZipEntry& entry : m_Entries)
    {
        if (entry.name == name)
        {
            return &entry;
        }
    }
    return nullptr;
}

bool StoredZip::Read(const ZipEntry& entry, size_t maxBytes, std::string& out, std::string& why) const
{
    if (entry.size > maxBytes)
    {
        why = entry.name + " is larger than it may be";
        return false;
    }
    std::ifstream in(PathOf(m_Path), std::ios::binary);
    out.assign(entry.size, '\0');
    if (!in || !ReadAt(in, entry.dataOffset, reinterpret_cast<uint8_t*>(out.data()), entry.size) ||
        Crc32Update(0, reinterpret_cast<const uint8_t*>(out.data()), out.size()) != entry.crc32)
    {
        why = entry.name + " in the app's zip is broken";
        return false;
    }
    return true;
}

bool StoredZip::ExtractAll(const std::string& folder, std::string& why) const
{
    std::ifstream in(PathOf(m_Path), std::ios::binary);
    if (!in)
    {
        why = "the app's file cannot be read";
        return false;
    }
    std::vector<uint8_t> buffer(64 * 1024);
    for (const ZipEntry& entry : m_Entries)
    {
        const fs::path target = PathOf(folder + "/" + entry.name);
        std::error_code ec;
        fs::create_directories(target.parent_path(), ec);
        std::ofstream out(target, std::ios::binary | std::ios::trunc);
        if (ec || !out)
        {
            why = "cannot write " + entry.name;
            return false;
        }
        uint32_t crc = 0;
        uint64_t left = entry.size;
        uint64_t at = entry.dataOffset;
        while (left > 0)
        {
            const size_t n = static_cast<size_t>(std::min<uint64_t>(left, buffer.size()));
            if (!ReadAt(in, at, buffer.data(), n))
            {
                why = "the app's zip is cut short";
                return false;
            }
            crc = Crc32Update(crc, buffer.data(), n);
            out.write(reinterpret_cast<const char*>(buffer.data()), static_cast<std::streamsize>(n));
            at += n;
            left -= n;
        }
        if (!out.flush())
        {
            why = "cannot write " + entry.name + " (is the card full?)";
            return false;
        }
        if (crc != entry.crc32)
        {
            why = entry.name + " in the app's zip is broken";
            return false;
        }
    }
    return true;
}

}  // namespace Store

#endif  // ESP_PLATFORM
