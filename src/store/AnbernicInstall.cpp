#include "AnbernicInstall.h"

// Not on Tactility, whose apps are installed by the system (TactilityInstall).
#ifndef ESP_PLATFORM

#include "../catalog/CatalogJson.h"
#include "StoreFiles.h"
#include "StoredZip.h"

#include <cctype>
#include <filesystem>
#include <system_error>

namespace fs = std::filesystem;

namespace Store
{

namespace
{
// The first line of the store's mark; the second names the app.
constexpr const char* kMarkLine = "Installed by the Deki Store, which replaces this folder when it updates the app.";

// The line every script the store writes has, so it knows the script is its
// own to replace.
constexpr const char* kScriptMark = "# Made with Deki: the Deki Store replaces this script when it updates the app.";

std::string MarkText(const std::string& appId)
{
    return std::string(kMarkLine) + "\napp " + appId + "\n";
}

// `text` with no line breaks or other control characters, for a comment.
std::string OneLine(const std::string& text)
{
    std::string out;
    for (const unsigned char c : text)
    {
        out += c < 0x20 || c == 0x7F ? ' ' : static_cast<char>(c);
    }
    return out;
}

bool ScriptIsOurs(const fs::path& script)
{
    std::string text;
    if (!ReadFile(TextOf(script), 64 * 1024, text))
    {
        return false;
    }
    return text.find(kScriptMark) != std::string::npos;
}
}  // namespace

AnbernicInstall::AnbernicInstall(std::string appsFolder)
    : m_Apps(std::move(appsFolder))
{
}

std::string AnbernicInstall::FolderName(const std::string& name)
{
    std::string out;
    for (const unsigned char c : name)
    {
        if (out.size() == 48)
        {
            break;
        }
        out += std::isalnum(c) || c == '-' || c == '_' ? static_cast<char>(c) : '_';
    }
    while (!out.empty() && out.back() == '_')
    {
        out.pop_back();
    }
    while (!out.empty() && out.front() == '_')
    {
        out.erase(out.begin());
    }
    // "Imgs" is where the list's pictures are.
    std::string lower = out;
    for (char& c : lower)
    {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    if (out.empty() || lower == "imgs")
    {
        return "App";
    }
    return out;
}

std::string AnbernicInstall::LaunchScript(const std::string& name, const std::string& folder)
{
    return "#!/bin/sh\n" + std::string(kScriptMark) + "\n# Starts " + OneLine(name) + ". It runs from its folder, " +
           folder +
           "/ beside this script,\n"
           "# where it finds flash/ (its data) and writes its files; what it prints goes to dekigame.out.\n"
           "cd \"$(dirname \"$0\")/" +
           folder +
           "\" || exit 1\n"
           "chmod +x ./DekiGame 2>/dev/null\n"
           "./DekiGame > ./dekigame.out 2>&1\n"
           "code=$?\n"
           "# 126: the card does not let programs run from it, so from memory instead.\n"
           "if [ \"$code\" -eq 126 ]; then\n"
           "    cp ./DekiGame /tmp/" +
           folder + ".DekiGame && chmod +x /tmp/" + folder +
           ".DekiGame\n"
           "    /tmp/" +
           folder +
           ".DekiGame > ./dekigame.out 2>&1\n"
           "    code=$?\n"
           "    rm -f /tmp/" +
           folder +
           ".DekiGame\n"
           "fi\n"
           "sync\n"
           "exit $code\n";
}

bool AnbernicInstall::IsOurs(const std::string& folder, const std::string& appId) const
{
    std::string mark;
    return ReadFile(m_Apps + "/" + folder + "/" + kStoreMark, 4096, mark) && mark == MarkText(appId);
}

bool AnbernicInstall::IsFree(const std::string& folder) const
{
    std::error_code ec;
    return !fs::exists(PathOf(m_Apps + "/" + folder), ec) && !fs::exists(PathOf(m_Apps + "/" + folder + ".sh"), ec) &&
           !fs::exists(PathOf(m_Apps + "/Imgs/" + folder + ".png"), ec);
}

bool AnbernicInstall::Install(const std::string& file, const DekiStore::CatalogApp& app, const InstalledApp* before,
                              std::string& place, std::string& why)
{
    StoredZip zip;
    if (!zip.Open(file, why))
    {
        return false;
    }
    const ZipEntry* game = zip.Find("DekiGame");
    const ZipEntry* description = zip.Find("deki-app.json");
    if (!game || !description)
    {
        why = "the app's zip has no game in it";
        return false;
    }
    // The zip says which app it is; it must be the one the catalog names.
    std::string text;
    DekiStore::JsonValue json;
    if (!zip.Read(*description, 16 * 1024, text, why) || !DekiStore::ParseCatalogJson(text, json) ||
        json.type != DekiStore::JsonValue::Type::Object || !json.Find("id") ||
        json.Find("id")->type != DekiStore::JsonValue::Type::String || json.Find("id")->text != app.id)
    {
        why = "the app's zip says it is another app";
        return false;
    }

    // The folder: the one it has, or a free one from its name.
    std::string folder;
    if (before && !before->place.empty() && IsOurs(before->place, app.id))
    {
        folder = before->place;
    }
    else
    {
        const std::string base = FolderName(app.name);
        for (int n = 1; n <= 9 && folder.empty(); ++n)
        {
            const std::string name = n == 1 ? base : base + "_" + std::to_string(n);
            if (IsOurs(name, app.id) || IsFree(name))
            {
                folder = name;
            }
        }
        if (folder.empty())
        {
            why = "Roms/APPS already has apps named " + base + " that the store did not install";
            return false;
        }
    }

    // Unpacked beside it first and checked, then swapped in, so a cut leaves
    // the old version or the new one.
    const std::string staging = m_Apps + "/." + folder + ".store-install";
    const std::string old = m_Apps + "/." + folder + ".store-old";
    std::error_code ec;
    fs::remove_all(PathOf(staging), ec);
    fs::remove_all(PathOf(old), ec);
    fs::create_directories(PathOf(staging), ec);
    if (ec || !zip.ExtractAll(staging, why) || !WriteFileWhole(staging + "/" + kStoreMark, MarkText(app.id)))
    {
        why = why.empty() ? "cannot write to the card" : why;
        fs::remove_all(PathOf(staging), ec);
        return false;
    }
    fs::permissions(PathOf(staging + "/DekiGame"),
                    fs::perms::owner_exec | fs::perms::group_exec | fs::perms::others_exec, fs::perm_options::add, ec);

    const fs::path target = PathOf(m_Apps + "/" + folder);
    const bool hadOne = fs::exists(target, ec);
    if (hadOne)
    {
        fs::rename(target, PathOf(old), ec);
        if (ec)
        {
            why = "cannot replace the version installed now";
            fs::remove_all(PathOf(staging), ec);
            return false;
        }
    }
    fs::rename(PathOf(staging), target, ec);
    if (ec)
    {
        // Put the old one back.
        if (hadOne)
        {
            std::error_code back;
            fs::rename(PathOf(old), target, back);
        }
        fs::remove_all(PathOf(staging), ec);
        why = "cannot put the app in place on the card";
        return false;
    }
    fs::remove_all(PathOf(old), ec);

    // The script and the picture last: until they are there, the list does not
    // show a half-installed app.
    const fs::path script = PathOf(m_Apps + "/" + folder + ".sh");
    if (!fs::exists(script, ec) || ScriptIsOurs(script))
    {
        if (!WriteFileWhole(TextOf(script), LaunchScript(app.name, folder)))
        {
            why = "cannot write the app's script on the card";
            return false;
        }
    }
    if (fs::exists(target / "icon.png", ec))
    {
        fs::create_directories(PathOf(m_Apps + "/Imgs"), ec);
        fs::copy_file(target / "icon.png", PathOf(m_Apps + "/Imgs/" + folder + ".png"),
                      fs::copy_options::overwrite_existing, ec);
    }
    place = folder;
    return true;
}

bool AnbernicInstall::Remove(const InstalledApp& app, std::string& why)
{
    if (app.place.empty() || !IsOurs(app.place, app.id))
    {
        // Gone already, or no longer the store's: nothing of it to take off.
        return true;
    }
    std::error_code ec;
    const fs::path script = PathOf(m_Apps + "/" + app.place + ".sh");
    if (fs::exists(script, ec) && ScriptIsOurs(script))
    {
        fs::remove(script, ec);
    }
    fs::remove(PathOf(m_Apps + "/Imgs/" + app.place + ".png"), ec);
    fs::remove_all(PathOf(m_Apps + "/" + app.place), ec);
    if (ec)
    {
        why = "cannot delete the app from the card";
        return false;
    }
    return true;
}

bool AnbernicInstall::IsThere(const InstalledApp& app) const
{
    return !app.place.empty() && IsOurs(app.place, app.id);
}

}  // namespace Store

#endif  // ESP_PLATFORM
