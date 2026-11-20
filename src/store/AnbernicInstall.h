#pragma once

// Apps on an Anbernic handheld with its stock firmware. Its Apps list shows
// the scripts in Roms/APPS on the card, so an app is three things there:
//
//   Roms/APPS/<Folder>.sh        starts it (the store writes it; apps never ship one)
//   Roms/APPS/<Folder>/          the app: DekiGame, flash/, and the store's mark
//   Roms/APPS/Imgs/<Folder>.png  its picture in the list
//
// The store only ever replaces or removes what carries its mark, so an app
// put there another way, or by the Deki Editor, is left alone.

#include "StoreInstaller.h"

#include <string>

namespace Store
{

/// The file in an app's folder that says the store put it there, and for
/// which app.
inline constexpr const char* kStoreMark = ".deki-store";

class AnbernicInstall : public IStoreInstaller
{
public:
    /// `appsFolder` is the card's Roms/APPS.
    explicit AnbernicInstall(std::string appsFolder);

    bool Install(const std::string& file, const DekiStore::CatalogApp& app, const InstalledApp* before,
                 std::string& place, std::string& why) override;
    bool Remove(const InstalledApp& app, std::string& why) override;
    bool IsThere(const InstalledApp& app) const override;

    /// An app's name as a folder name: letters, digits, '-' and '_' kept,
    /// anything else '_', at most 48 characters; "App" when nothing is left.
    static std::string FolderName(const std::string& name);

    /// The script that starts the app in `folder`, with LF line ends.
    static std::string LaunchScript(const std::string& name, const std::string& folder);

private:
    // Whether `folder` holds the store's mark for `appId`.
    bool IsOurs(const std::string& folder, const std::string& appId) const;
    // Whether nothing is at the folder, script or picture of `folder`.
    bool IsFree(const std::string& folder) const;

    std::string m_Apps;
};

}  // namespace Store
