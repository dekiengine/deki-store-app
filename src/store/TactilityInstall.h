#pragma once

// Apps on Tactility: the system installs them. A store file for Tactility is
// the app itself (a .app, a tar with manifest.properties at its root), and
// app_install() puts it in place, replacing any app with the same id.
//
// So before installing, the store reads the id from the app's own manifest
// and refuses it when it is not the id the catalog gives, when it is the
// store's own, or when an app with that id is on the device already and the
// store did not put it there.

#include "StoreInstaller.h"

#include <string>

namespace Store
{

/// The `id=` of the manifest.properties at the root of the tar file `path`,
/// or empty when there is none or the tar is not one.
std::string TarManifestId(const std::string& path);

class TactilityInstall : public IStoreInstaller
{
public:
    /// `storeId` is the store's own app id, never installed over.
    explicit TactilityInstall(std::string storeId);

    bool Install(const std::string& file, const DekiStore::CatalogApp& app, const InstalledApp* before,
                 std::string& place, std::string& why) override;
    bool Remove(const InstalledApp& app, std::string& why) override;
    bool IsThere(const InstalledApp& app) const override;

private:
    std::string m_StoreId;
};

}  // namespace Store
