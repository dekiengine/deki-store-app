#pragma once

// The store's catalog on this device: the last one it accepted, kept in its
// data folder so the store opens without a network, and a fresh one when the
// host has it.

#include "../catalog/StoreCatalog.h"
#include "StoreNet.h"

#include <cstdint>
#include <string>

namespace Store
{

enum class RefreshResult : uint8_t
{
    Updated,  // a newer catalog, now kept
    Same,     // the host has the one already kept
    Offline,  // the host could not be reached, or answered with an error
    Refused,  // the host sent one the device does not trust: older, or not signed by the store
};

class CatalogCache
{
public:
    /// `folder` is where the catalog is kept. `keys` must outlive the cache.
    CatalogCache(std::string folder, const DekiStore::TrustedKey* keys, size_t keyCount, int64_t minimumSequence);

    /// Reads the catalog kept from before, checked again as if it had just
    /// come. False when there is none, or it no longer reads.
    bool LoadKept();

    /// Fetches `host`/catalog.json and its signature. `why` says what went
    /// wrong, in a few plain words, for anything but Updated and Same.
    RefreshResult Refresh(IStoreNet& net, const std::string& host, std::string& why);

    /// The two answers a refresh fetched, fetched on another thread: checks
    /// them and keeps the catalog when it is newer. Quick, so it can run where
    /// the catalog is used.
    RefreshResult Accept(const NetResponse& text, const NetResponse& signature, std::string& why);

    /// Fetches the two answers Accept takes. Touches nothing of the cache, so
    /// it can run on another thread.
    static void Fetch(IStoreNet& net, const std::string& host, NetResponse& text, NetResponse& signature);

    /// The catalog in use, or nullptr before one was loaded or fetched.
    const DekiStore::Catalog* Current() const { return m_HasCatalog ? &m_Catalog : nullptr; }

    /// The newest sequence this device has accepted (never below the minimum).
    int64_t LastSequence() const;

private:
    std::string Path(const char* name) const;

    std::string m_Folder;
    const DekiStore::TrustedKey* m_Keys;
    size_t m_KeyCount;
    int64_t m_MinimumSequence;
    int64_t m_KeptSequence = 0;
    std::string m_KeptText;
    DekiStore::Catalog m_Catalog;
    bool m_HasCatalog = false;
};

}  // namespace Store
