#pragma once

// Putting an app on this device and taking it off, the way its system wants:
// one installer for each system the store runs on.

#include "../catalog/StoreCatalog.h"
#include "Installed.h"

#include <string>

namespace Store
{

class IStoreInstaller
{
public:
    virtual ~IStoreInstaller() = default;

    /// Installs `file`, the downloaded file of `app` (its size and SHA-256
    /// already checked against the catalog). `before` is the version
    /// installed now, which it replaces, or nullptr. `place` gets where the
    /// app went, as InstalledApp keeps it. False, with `why` in plain words,
    /// leaves what was installed before as it was.
    virtual bool Install(const std::string& file, const DekiStore::CatalogApp& app, const InstalledApp* before,
                         std::string& place, std::string& why) = 0;

    /// Takes the app off. False, with `why`, when it cannot.
    virtual bool Remove(const InstalledApp& app, std::string& why) = 0;

    /// Whether the app is still where it was put (it may have been deleted by
    /// hand).
    virtual bool IsThere(const InstalledApp& app) const = 0;
};

}  // namespace Store
