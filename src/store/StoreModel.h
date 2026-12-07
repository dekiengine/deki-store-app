#pragma once

// The store as its screens see it: the apps for this device and what is
// installed, the job running, and one line saying how things are. Everything
// here runs on the main thread; the network and the installing run on
// threads of their own, and their results are taken in by Update().

#include "../catalog/StoreCatalog.h"
#include "CatalogCache.h"
#include "Installed.h"
#include "StoreDevice.h"
#include "StoreInstaller.h"
#include "StoreJobs.h"
#include "StoreNet.h"

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <thread>
#include <vector>

namespace Store
{

enum class AppState : uint8_t
{
    Available,        // runs here, not installed
    Installed,        // installed, the newest version
    UpdateAvailable,  // installed, and the store has a newer version
    Gone,             // installed, but the store no longer lists it
};

/// One app on the shelf.
struct AppRow
{
    std::string id;
    std::string name;
    std::string developer;
    std::string summary;
    std::string version;
    bool isGame = false;
    uint32_t sizeBytes = 0;
    AppState state = AppState::Available;
    DekiStore::DeviceMark mark = DekiStore::DeviceMark::Unknown;
    const DekiStore::CatalogApp* app = nullptr;  // null for a Gone app
};

struct StoreConfig
{
    std::string dataFolder;  // where the store keeps its catalog, list and downloads
    std::string host;        // "https://store.dekiengine.com", no slash at the end
    DeviceProfile device;
    const DekiStore::TrustedKey* keys = nullptr;
    size_t keyCount = 0;
    int64_t minimumSequence = 1;
    std::function<int64_t()> now;  // seconds since 1970; empty: the system's clock
};

/// A catalog older than this is shown with a warning: a host can keep
/// serving an old one, or none, and pulls would never arrive.
constexpr int64_t kStaleCatalogDays = 30;

/// How many whole days ago a catalog `issued` (seconds since 1970) was made,
/// by a clock reading `now`; -1 when it cannot be said: the catalog has no
/// date, or the clock is not set (before 2026, as a device that has not
/// reached a time server reads), or is behind the catalog.
int64_t CatalogAgeDays(int64_t issued, int64_t now);

class StoreModel
{
public:
    StoreModel(StoreConfig config, IStoreNet& net, IStoreInstaller& installer);
    ~StoreModel();

    /// Reads what was kept from before (the catalog and the installed list),
    /// forgets apps that were deleted by hand, and starts a refresh.
    void Start();

    /// Fetches the catalog again, on its own thread.
    void StartRefresh();
    bool Refreshing() const { return m_Refreshing; }

    /// Each frame: takes in a finished refresh or job, and removes an app the
    /// store pulled.
    void Update();

    /// The apps for this device and the installed ones, in the catalog's
    /// order, installed apps the store dropped last.
    std::vector<AppRow> Rows() const;

    /// One app by id, or false.
    bool Row(const std::string& id, AppRow& out) const;

    bool Install(const std::string& id);
    bool Remove(const std::string& id);
    void Cancel() { m_Jobs.Cancel(); }

    bool Busy() const { return m_Jobs.Busy(); }
    JobStatus Job() const { return m_Jobs.Status(); }

    /// How things are, in a few plain words; empty when there is nothing to say.
    const std::string& Message() const { return m_Message; }
    bool HasCatalog() const { return m_Cache.Current() != nullptr; }
    const DeviceProfile& Device() const { return m_Config.device; }

private:
    const DekiStore::CatalogFile* FileFor(const DekiStore::CatalogApp& app) const;
    int64_t CatalogAge() const;  // in days, of the catalog in use; -1 when it cannot be said
    void TakeJob();
    void RemovePulled();

    StoreConfig m_Config;
    IStoreNet& m_Net;
    IStoreInstaller& m_Installer;
    CatalogCache m_Cache;
    InstalledList m_Installed;
    StoreJobs m_Jobs;

    std::thread m_RefreshThread;
    std::atomic<bool> m_Refreshing{ false };
    std::atomic<bool> m_Fetched{ false };
    NetResponse m_FetchedText;
    NetResponse m_FetchedSignature;

    std::string m_Message;
    std::vector<std::string> m_PulledDone;  // pulled apps already taken off, or tried
};

}  // namespace Store
