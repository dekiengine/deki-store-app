#include "StorePublish.h"

#include "Hash.h"
#include "StoreCatalog.h"
#include "StoreKeyFile.h"

#include <filesystem>
#include <fstream>

namespace DekiStore
{

namespace
{

namespace fs = std::filesystem;

// The sequence of the catalog published last, read from the owner's copy
// with its signature checked. Returns false with the reason in `error`.
bool PreviousSequence(const SignRequest& request, const TrustedKey& ownKey, int64_t& sequence, std::string& error)
{
    std::vector<TrustedKey> keys;
    keys.push_back(ownKey);
    for (const std::string& hex : request.otherKeys)
    {
        TrustedKey key;
        if (!FromHex(hex, key.bytes, sizeof(key.bytes)))
        {
            error = "each other key is 64 hex characters";
            return false;
        }
        keys.push_back(key);
    }

    const std::string signaturePath =
        request.previousSignaturePath.empty() ? request.previousCatalogPath + ".sig" : request.previousSignaturePath;
    std::string catalogText;
    std::string signatureText;
    if (!ReadWholeFile(request.previousCatalogPath, kMaxCatalogBytes, catalogText, error) ||
        !ReadWholeFile(signaturePath, 4096, signatureText, error))
    {
        return false;
    }
    Catalog previous;
    const CatalogResult result = ReadCatalog(catalogText, signatureText, keys.data(), keys.size(), 0, previous);
    if (result != CatalogResult::Ok)
    {
        error = std::string("the previous catalog is not one this key (or an other key given) signed: ") +
                CatalogResultName(result);
        return false;
    }
    sequence = previous.sequence;
    return true;
}

}  // namespace

bool ReadWholeFile(const std::string& path, size_t maxBytes, std::string& out, std::string& error)
{
    // Binary: the bytes are signed and hashed, so a line end may not change.
    std::ifstream file(fs::path(path), std::ios::binary);
    if (!file)
    {
        error = "could not open '" + path + "'";
        return false;
    }
    out.clear();
    char buffer[4096];
    while (file.read(buffer, sizeof(buffer)) || file.gcount() > 0)
    {
        out.append(buffer, static_cast<size_t>(file.gcount()));
        if (out.size() > maxBytes)
        {
            error = "'" + path + "' is larger than " + std::to_string(maxBytes) + " bytes";
            return false;
        }
    }
    return true;
}

bool SignCatalogFile(const SignRequest& request, SignedCatalogInfo& info, std::string& error)
{
    if (request.first == !request.previousCatalogPath.empty())
    {
        error = request.first ? "a first catalog has no previous one: give one or the other"
                              : "give the catalog published last (--previous), or --first for the "
                                "store's very first catalog";
        return false;
    }
    std::string catalogText;
    if (!ReadWholeFile(request.catalogPath, kMaxCatalogBytes, catalogText, error))
    {
        return false;
    }

    uint8_t seed[kEd25519SeedSize];
    if (!LoadKeyFile(request.keyPath, seed, error))
    {
        return false;
    }
    TrustedKey key;
    Ed25519PublicKey(seed, key.bytes);
    const std::string signature = SignCatalog(catalogText, seed);
    WipeMemory(seed, sizeof(seed));

    int64_t previousSequence = 0;
    if (!request.first && !PreviousSequence(request, key, previousSequence, error))
    {
        return false;
    }

    // Read it back the way a device will, one step past the last catalog, and
    // more strictly: a member name the format lacks is a typing mistake.
    Catalog catalog;
    const CatalogResult result = ReadCatalogStrictly(catalogText, signature, &key, 1, previousSequence + 1, catalog);
    if (result == CatalogResult::Older)
    {
        error = "the catalog's sequence must be above the last one published (" + std::to_string(previousSequence) +
                "): devices refuse an older catalog";
        return false;
    }
    if (result != CatalogResult::Ok)
    {
        error = std::string("a device would refuse this catalog: ") + CatalogResultName(result);
        return false;
    }
    if (catalog.sequence - previousSequence > kMaxSignStep)
    {
        error = "the catalog's sequence (" + std::to_string(catalog.sequence) + ") is more than " +
                std::to_string(kMaxSignStep) + " above the last one published (" + std::to_string(previousSequence) +
                "); a sequence can never be taken back, so this is refused as a likely mistake";
        return false;
    }
    // The format has room for paid apps, but nothing sells them yet: a price
    // or an owned download would be a promise the store cannot keep.
    for (const CatalogApp& app : catalog.apps)
    {
        bool owned = false;
        for (const CatalogFile& file : app.files)
        {
            owned = owned || file.download == DownloadKind::Owned;
        }
        if (app.priceCents != 0 || owned)
        {
            error = "'" + app.id + "' is a paid app; the store does not sell apps yet, so every app is free " +
                    "(priceCents 0) with public downloads";
            return false;
        }
    }

    std::ofstream file(fs::path(request.signaturePath), std::ios::binary | std::ios::trunc);
    file << signature;
    file.close();
    if (!file.good())
    {
        error = "could not write '" + request.signaturePath + "'";
        return false;
    }

    info.sequence = catalog.sequence;
    info.previousSequence = previousSequence;
    info.appCount = static_cast<int>(catalog.apps.size());
    info.pulledIds.clear();
    for (const PulledApp& app : catalog.pulled)
    {
        info.pulledIds.push_back(app.id);
    }
    info.publicKey = ToHex(key.bytes, sizeof(key.bytes));
    return true;
}

bool HashFile(const std::string& path, std::string& sha256, uint64_t& sizeBytes, std::string& error)
{
    std::ifstream file(fs::path(path), std::ios::binary);
    if (!file)
    {
        error = "could not open '" + path + "'";
        return false;
    }
    Sha256 hash;
    sizeBytes = 0;
    char buffer[4096];
    while (file.read(buffer, sizeof(buffer)) || file.gcount() > 0)
    {
        const size_t read = static_cast<size_t>(file.gcount());
        hash.Update(reinterpret_cast<const uint8_t*>(buffer), read);
        sizeBytes += read;
    }
    uint8_t digest[Sha256::kDigestSize];
    hash.Finish(digest);
    sha256 = ToHex(digest, sizeof(digest));
    return true;
}

}  // namespace DekiStore
