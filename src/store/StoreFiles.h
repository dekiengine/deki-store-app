#pragma once

// Files as the store keeps them: paths are UTF-8 text, a file is written
// whole or not at all, and nothing read is larger than asked for.
//
// Windows goes through std::filesystem, which takes UTF-8 paths there; every
// other system through the C library's own calls, which an app on Tactility
// can make (its loader refuses anything the firmware does not export, and
// std::filesystem is not).

#include <cstdint>
#include <string>

#ifndef ESP_PLATFORM
#include <filesystem>
#endif

namespace Store
{

#ifndef ESP_PLATFORM
/// A UTF-8 path as std::filesystem takes it (the Anbernic installer's).
std::filesystem::path PathOf(const std::string& utf8);

/// `path` as UTF-8 text.
std::string TextOf(const std::filesystem::path& path);
#endif

/// The whole file, or false when it is missing, unreadable or larger than
/// `maxBytes`.
bool ReadFile(const std::string& path, size_t maxBytes, std::string& out);

/// Writes `data` beside `path` first and then puts it in place, so a cut
/// leaves the old file or the new one, never half of one.
bool WriteFileWhole(const std::string& path, const std::string& data);

/// The SHA-256 (lowercase hex) and size of a file, read in pieces.
bool HashFile(const std::string& path, std::string& sha256, uint64_t& size);

/// Makes the folder and every folder above it that is missing. True when it
/// is there afterwards.
bool MakeFolders(const std::string& path);

/// Deletes the file, if there is one.
void RemoveFile(const std::string& path);

/// Whether a file or folder is at `path`.
bool Exists(const std::string& path);

}  // namespace Store
