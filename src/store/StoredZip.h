#pragma once

// Reading an app's zip as the store sends it: files stored as they are, not
// compressed (deki-anbernic-boards writes them so). Every entry is checked as
// a stranger's before a byte is written: a name that would land outside the
// app's folder, a link, an encrypted or compressed entry, a script, files
// that share their bytes, or a file whose checksum is wrong refuses the whole
// zip.

#include <cstdint>
#include <string>
#include <vector>

namespace Store
{

struct ZipEntry
{
    std::string name;  // relative, with '/' between folders
    uint32_t size = 0;
    uint32_t crc32 = 0;
    uint32_t dataOffset = 0;  // where its bytes start in the zip file
    bool executable = false;  // its Unix mode lets it run
};

class StoredZip
{
public:
    /// Reads the zip's list of files. False, with `why`, when it is not a
    /// zip the store takes.
    bool Open(const std::string& path, std::string& why);

    const std::vector<ZipEntry>& Entries() const { return m_Entries; }
    const ZipEntry* Find(const std::string& name) const;

    /// The bytes of a small entry, checked against its CRC-32.
    bool Read(const ZipEntry& entry, size_t maxBytes, std::string& out, std::string& why) const;

    /// Writes every entry under `folder` (which must exist), checking each
    /// against its CRC-32 as it goes.
    bool ExtractAll(const std::string& folder, std::string& why) const;

private:
    std::string m_Path;
    uint64_t m_FileSize = 0;
    std::vector<ZipEntry> m_Entries;
};

/// Whether `name` is a path an app's file may have: relative, '/' between
/// parts, no part empty or "." or "..", no ':' or '\\', and only characters a
/// FAT card takes.
bool IsSafeEntryName(const std::string& name);

}  // namespace Store
