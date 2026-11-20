#pragma once

// What the store owner does to publish: sign a catalog and hash a file.
// Only the editor's tools use this; nothing here is built into an app.
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace DekiStore
{

/// How far one signing may move the sequence. A publish goes up by one; a
/// typed "120000" for "12" would otherwise be signed and shut devices out of
/// everything in between.
constexpr int64_t kMaxSignStep = 1000;

struct SignRequest
{
    std::string catalogPath;
    std::string keyPath;
    std::string signaturePath;

    // The catalog published last and its signature file. Required unless
    // `first` is set. Both are read from the owner's own copy and the
    // signature is checked, so a copy changed on the file host cannot choose
    // the next sequence.
    std::string previousCatalogPath;
    std::string previousSignaturePath;

    // True for the store's very first catalog only, when there is no
    // previous one to go up from.
    bool first = false;

    // Public keys (hex) that may have signed the previous catalog besides
    // this key: the backup key, after it took over once.
    std::vector<std::string> otherKeys;
};

struct SignedCatalogInfo
{
    int64_t sequence = 0;
    int64_t previousSequence = 0;
    int appCount = 0;
    std::vector<std::string> pulledIds;  // the apps this catalog removes
    std::string publicKey;               // hex
};

/// Signs the catalog and writes the signature file.
///
/// It refuses, and writes nothing, when a device would refuse the result or
/// when the result would be a mistake that cannot be taken back:
/// - the catalog does not read back, or has a member name the format lacks;
/// - there is no verified previous catalog and `first` is not set;
/// - the sequence is not above the previous one, or is more than
///   kMaxSignStep above it.
/// The file is signed byte for byte, so it must reach devices unchanged.
bool SignCatalogFile(const SignRequest& request, SignedCatalogInfo& info, std::string& error);

/// The SHA-256 (lowercase hex) and size of a file, as a catalog lists them.
bool HashFile(const std::string& path, std::string& sha256, uint64_t& sizeBytes, std::string& error);

/// Reads a whole file as bytes, up to `maxBytes`.
bool ReadWholeFile(const std::string& path, size_t maxBytes, std::string& out, std::string& error);

}  // namespace DekiStore

