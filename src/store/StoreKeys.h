#pragma once

// The keys a catalog must be signed with, and the oldest catalog this release
// takes. Both are built into the app: nothing it downloads can change them.

#include "../catalog/StoreCatalog.h"

#include <cstddef>
#include <cstdint>

namespace Store
{

/// The catalog sequence when this release was made. A device that has kept
/// no catalog (new, or wiped) still refuses anything older.
///
/// Raise it with every release, to the sequence of the catalog live then
/// (deki-store-files/files/catalog.json): below that, a new device takes any
/// older catalog ever signed, apps pulled since still in it. 1 while no
/// catalog has been published.
constexpr int64_t kMinimumSequence = 1;

/// The trusted public keys: the store's daily key and its backup key
/// (deki-store-files/keys.json). The editor's Play view, and a build made
/// with DEKI_STORE_TEST_KEYS, also trust the throwaway test key, so a store
/// served from this computer can be tried; a release never does.
const DekiStore::TrustedKey* TrustedKeys(size_t& count);

}  // namespace Store
