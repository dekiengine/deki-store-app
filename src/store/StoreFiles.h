#pragma once

// Files as the store keeps them: paths are UTF-8 text, a file is written
// whole or not at all, and nothing read is larger than asked for.

#include <cstdint>
#include <filesystem>
#include <string>

namespace Store
{

/// A UTF-8 path as the file system takes it.
std::filesystem::path PathOf(const std::string& utf8);

/// `path` as UTF-8 text.
std::string TextOf(const std::filesystem::path& path);

/// The whole file, or false when it is missing, unreadable or larger than
/// `maxBytes`.
bool ReadFile(const std::string& path, size_t maxBytes, std::string& out);

/// Writes `data` beside `path` first and then puts it in place, so a cut
/// leaves the old file or the new one, never half of one.
bool WriteFileWhole(const std::string& path, const std::string& data);

/// The SHA-256 (lowercase hex) and size of a file, read in pieces.
bool HashFile(const std::string& path, std::string& sha256, uint64_t& size);

}  // namespace Store
