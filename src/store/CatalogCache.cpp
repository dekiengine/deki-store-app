#include "CatalogCache.h"

#include "StoreFiles.h"

#include <algorithm>
#include <cstdlib>

namespace Store
{

namespace
{
// Room for the signature file, which is three short lines.
constexpr size_t kMaxSignatureBytes = 4096;

// The newest sequence accepted, kept twice and written one after the other.
// On FAT a file is replaced by deleting the old one and then renaming the new
// one into place (StoreFiles.cpp), so a cut between the two leaves no file;
// with two, the other one is always whole, and the larger is taken.
const char* const kSequenceFiles[] = { "last-sequence", "last-sequence-2" };
}  // namespace

CatalogCache::CatalogCache(std::string folder, const DekiStore::TrustedKey* keys, size_t keyCount,
                           int64_t minimumSequence)
    : m_Folder(std::move(folder)),
      m_Keys(keys),
      m_KeyCount(keyCount),
      m_MinimumSequence(minimumSequence)
{
}

std::string CatalogCache::Path(const char* name) const
{
    return m_Folder + "/" + name;
}

int64_t CatalogCache::LastSequence() const
{
    return std::max(m_KeptSequence, m_MinimumSequence);
}

bool CatalogCache::LoadKept()
{
    // The sequence kept on its own, so a catalog file put back from an older
    // copy is refused as older.
    for (const char* name : kSequenceFiles)
    {
        std::string sequenceText;
        if (ReadFile(Path(name), 32, sequenceText))
        {
            m_KeptSequence = std::max<int64_t>(m_KeptSequence, std::strtoll(sequenceText.c_str(), nullptr, 10));
        }
    }
    std::string text;
    std::string signature;
    if (!ReadFile(Path("catalog.json"), DekiStore::kMaxCatalogBytes, text) ||
        !ReadFile(Path("catalog.json.sig"), kMaxSignatureBytes, signature))
    {
        return false;
    }
    DekiStore::Catalog catalog;
    if (DekiStore::ReadCatalog(text, signature, m_Keys, m_KeyCount, LastSequence(), catalog) !=
        DekiStore::CatalogResult::Ok)
    {
        return false;
    }
    // The catalog read is itself a floor: with both sequence files lost, an
    // older catalog is still refused.
    m_KeptSequence = std::max(m_KeptSequence, catalog.sequence);
    m_Catalog = std::move(catalog);
    m_KeptText = std::move(text);
    m_HasCatalog = true;
    return true;
}

void CatalogCache::Fetch(IStoreNet& net, const std::string& host, NetResponse& text, NetResponse& signature)
{
    text = net.Get(host + "/catalog.json", DekiStore::kMaxCatalogBytes);
    signature = NetResponse{};
    if (text.status >= 200 && text.status <= 299)
    {
        signature = net.Get(host + "/catalog.json.sig", kMaxSignatureBytes);
    }
}

RefreshResult CatalogCache::Refresh(IStoreNet& net, const std::string& host, std::string& why)
{
    NetResponse text;
    NetResponse signature;
    Fetch(net, host, text, signature);
    return Accept(text, signature, why);
}

RefreshResult CatalogCache::Accept(const NetResponse& text, const NetResponse& signature, std::string& why)
{
    if (text.status < 200 || text.status > 299)
    {
        why = text.status < 0 ? "the store could not be reached" : "the store answered with an error";
        if (!text.error.empty())
        {
            why += " (" + text.error + ")";
        }
        return RefreshResult::Offline;
    }
    if (signature.status < 200 || signature.status > 299)
    {
        why = "the store's signature could not be fetched";
        return RefreshResult::Offline;
    }
    if (m_HasCatalog && text.body == m_KeptText)
    {
        return RefreshResult::Same;
    }
    DekiStore::Catalog catalog;
    const DekiStore::CatalogResult read =
        DekiStore::ReadCatalog(text.body, signature.body, m_Keys, m_KeyCount, LastSequence(), catalog);
    if (read != DekiStore::CatalogResult::Ok)
    {
        why = std::string("the store sent a catalog that is ") + DekiStore::CatalogResultName(read);
        return RefreshResult::Refused;
    }

    // Kept before it is used: the sequence first, so a cut between the
    // writes can only make the device stricter.
    MakeFolders(m_Folder);
    const std::string sequence = std::to_string(catalog.sequence);
    if (!WriteFileWhole(Path(kSequenceFiles[0]), sequence) || !WriteFileWhole(Path(kSequenceFiles[1]), sequence) ||
        !WriteFileWhole(Path("catalog.json"), text.body) || !WriteFileWhole(Path("catalog.json.sig"), signature.body))
    {
        why = "the catalog could not be kept on this device";
    }
    m_KeptSequence = std::max(m_KeptSequence, catalog.sequence);
    m_Catalog = std::move(catalog);
    m_KeptText = text.body;
    m_HasCatalog = true;
    return RefreshResult::Updated;
}

}  // namespace Store
