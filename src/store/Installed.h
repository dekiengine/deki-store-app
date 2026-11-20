#pragma once

// The apps the store installed on this device, kept in its data folder.

#include <cstdint>
#include <string>
#include <vector>

namespace Store
{

struct InstalledApp
{
    std::string id;    // the app id
    std::string name;  // the name it had, for a store that no longer lists it
    int32_t versionCode = 0;
    std::string version;
    std::string target;
    std::string place;  // where the system keeps it: a folder name, or the system's own id
};

class InstalledList
{
public:
    explicit InstalledList(std::string path);

    /// Reads the list kept from before; an unreadable one is empty.
    void Load();

    /// Writes the list, whole or not at all.
    bool Save() const;

    const std::vector<InstalledApp>& Apps() const { return m_Apps; }
    const InstalledApp* Find(const std::string& id) const;

    /// Adds `app`, or replaces the one with its id.
    void Put(const InstalledApp& app);
    void Remove(const std::string& id);

private:
    std::string m_Path;
    std::vector<InstalledApp> m_Apps;
};

}  // namespace Store
