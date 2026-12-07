#include "StoreModel.h"

#include <algorithm>
#include <ctime>

namespace Store
{

namespace
{
// 2026-01-01: a clock before it has not been set.
constexpr int64_t kClockSetAfter = 1767225600;
constexpr int64_t kDay = 24 * 60 * 60;

// The messages about the catalog, which a newer one clears.
bool IsCatalogMessage(const std::string& message)
{
    return message.rfind("Offline", 0) == 0 || message.rfind("Not updated", 0) == 0 ||
           message.rfind("The store's list is", 0) == 0;
}
}  // namespace

int64_t CatalogAgeDays(int64_t issued, int64_t now)
{
    if (issued <= 0 || now < kClockSetAfter || now < issued)
    {
        return -1;
    }
    return (now - issued) / kDay;
}

int64_t StoreModel::CatalogAge() const
{
    const DekiStore::Catalog* catalog = m_Cache.Current();
    const int64_t now = m_Config.now ? m_Config.now() : static_cast<int64_t>(std::time(nullptr));
    return catalog ? CatalogAgeDays(catalog->issuedAt, now) : -1;
}

StoreModel::StoreModel(StoreConfig config, IStoreNet& net, IStoreInstaller& installer)
    : m_Config(std::move(config)),
      m_Net(net),
      m_Installer(installer),
      m_Cache(m_Config.dataFolder, m_Config.keys, m_Config.keyCount, m_Config.minimumSequence),
      m_Installed(m_Config.dataFolder + "/installed.json"),
      m_Jobs(net, installer, m_Config.dataFolder + "/downloads")
{
}

StoreModel::~StoreModel()
{
    if (m_RefreshThread.joinable())
    {
        m_RefreshThread.join();
    }
}

void StoreModel::Start()
{
    m_Cache.LoadKept();
    m_Installed.Load();
    // An app deleted by hand is no longer installed.
    bool changed = false;
    for (const InstalledApp& app : std::vector<InstalledApp>(m_Installed.Apps()))
    {
        if (!m_Installer.IsThere(app))
        {
            m_Installed.Remove(app.id);
            changed = true;
        }
    }
    if (changed)
    {
        m_Installed.Save();
    }
    StartRefresh();
}

void StoreModel::StartRefresh()
{
    if (m_Refreshing)
    {
        return;
    }
    if (m_RefreshThread.joinable())
    {
        m_RefreshThread.join();
    }
    m_Refreshing = true;
    m_Fetched = false;
    m_RefreshThread = std::thread(
        [this]()
        {
            CatalogCache::Fetch(m_Net, m_Config.host, m_FetchedText, m_FetchedSignature);
            m_Fetched = true;
        });
}

void StoreModel::Update()
{
    if (m_Fetched)
    {
        m_RefreshThread.join();
        m_Fetched = false;
        m_Refreshing = false;
        std::string why;
        const RefreshResult result = m_Cache.Accept(m_FetchedText, m_FetchedSignature, why);
        m_FetchedText = NetResponse{};
        m_FetchedSignature = NetResponse{};
        // The catalog's age, where the clock can tell: a host can keep
        // serving an old one, so an old one is said, never refused.
        const int64_t age = CatalogAge();
        const std::string ago = age == 0 ? "today" : age == 1 ? "a day ago" : std::to_string(age) + " days ago";
        const bool stale = age > kStaleCatalogDays;
        if (result == RefreshResult::Offline)
        {
            m_Message = !HasCatalog() ? "Offline: " + why + "."
                        : age < 0     ? "Offline, showing the store as it was last time: " + why + "."
                                      : "Offline, showing the store as it was " + ago + ": " + why + ".";
        }
        else if (result == RefreshResult::Refused)
        {
            m_Message = "Not updated: " + why + "." +
                        (stale ? " The list here is " + std::to_string(age) + " days old." : std::string());
        }
        else if (stale)
        {
            m_Message =
                "The store's list is " + std::to_string(age) + " days old: updates and removals may be missing.";
        }
        else if (IsCatalogMessage(m_Message))
        {
            m_Message.clear();
        }
    }
    TakeJob();
    RemovePulled();
}

void StoreModel::TakeJob()
{
    JobResult result;
    if (!m_Jobs.TakeFinished(result))
    {
        return;
    }
    AppRow row;
    const std::string name = Row(result.appId, row) ? row.name : result.appId;
    if (result.cancelled)
    {
        m_Message = "Stopped.";
        return;
    }
    if (!result.ok)
    {
        m_Message = name + " was not " +
                    (result.kind == JobKind::Remove   ? "removed"
                     : result.kind == JobKind::Update ? "updated"
                                                      : "installed") +
                    ": " + result.why + ".";
        return;
    }
    if (result.kind == JobKind::Remove)
    {
        m_Installed.Remove(result.appId);
        if (m_Message.rfind("Taken off the store", 0) != 0)
        {
            m_Message = name + " was removed.";
        }
    }
    else
    {
        m_Installed.Put(result.installed);
        m_Message = name + (result.kind == JobKind::Update ? " was updated." : " was installed.");
    }
    if (!m_Installed.Save())
    {
        m_Message = "The list of installed apps could not be saved.";
    }
}

void StoreModel::RemovePulled()
{
    const DekiStore::Catalog* catalog = m_Cache.Current();
    if (!catalog || m_Jobs.Busy())
    {
        return;
    }
    for (const DekiStore::PulledApp& pulled : catalog->pulled)
    {
        const InstalledApp* app = m_Installed.Find(pulled.id);
        if (!app || std::find(m_PulledDone.begin(), m_PulledDone.end(), pulled.id) != m_PulledDone.end())
        {
            continue;
        }
        m_PulledDone.push_back(pulled.id);
        m_Message = "Taken off the store, so removed: " + app->name +
                    (pulled.reason.empty() ? std::string(".") : " (" + pulled.reason + ").");
        m_Jobs.StartRemove(*app);
        return;
    }
}

const DekiStore::CatalogFile* StoreModel::FileFor(const DekiStore::CatalogApp& app) const
{
    const DeviceProfile& d = m_Config.device;
    return DekiStore::FileForDevice(app, d.target, d.family, d.has, d.screenWidth, d.screenHeight);
}

std::vector<AppRow> StoreModel::Rows() const
{
    std::vector<AppRow> rows;
    const DekiStore::Catalog* catalog = m_Cache.Current();
    if (catalog)
    {
        for (const DekiStore::CatalogApp& app : catalog->apps)
        {
            const DekiStore::CatalogFile* file = FileFor(app);
            const InstalledApp* installed = m_Installed.Find(app.id);
            if (!file && !installed)
            {
                continue;  // does not run here
            }
            AppRow row;
            row.id = app.id;
            row.name = app.name;
            row.developer = app.developer;
            row.summary = app.summary;
            row.version = app.version;
            row.isGame = app.category == DekiStore::AppCategory::Game;
            row.sizeBytes = file ? file->sizeBytes : 0;
            row.mark = file ? DekiStore::MarkForDevice(*file, m_Config.device.family) : DekiStore::DeviceMark::Unknown;
            row.app = &app;
            row.state = !installed                                         ? AppState::Available
                        : file && installed->versionCode < app.versionCode ? AppState::UpdateAvailable
                                                                           : AppState::Installed;
            rows.push_back(row);
        }
    }
    for (const InstalledApp& installed : m_Installed.Apps())
    {
        if (catalog && catalog->FindApp(installed.id))
        {
            continue;
        }
        AppRow row;
        row.id = installed.id;
        row.name = installed.name;
        row.version = installed.version;
        row.state = AppState::Gone;
        rows.push_back(row);
    }
    return rows;
}

bool StoreModel::Row(const std::string& id, AppRow& out) const
{
    for (const AppRow& row : Rows())
    {
        if (row.id == id)
        {
            out = row;
            return true;
        }
    }
    return false;
}

bool StoreModel::Install(const std::string& id)
{
    const DekiStore::Catalog* catalog = m_Cache.Current();
    const DekiStore::CatalogApp* app = catalog ? catalog->FindApp(id) : nullptr;
    const DekiStore::CatalogFile* file = app ? FileFor(*app) : nullptr;
    if (!file || catalog->IsPulled(id))
    {
        return false;
    }
    m_Message.clear();
    return m_Jobs.StartInstall(m_Config.host, *app, *file, m_Installed.Find(id));
}

bool StoreModel::Remove(const std::string& id)
{
    const InstalledApp* app = m_Installed.Find(id);
    if (!app)
    {
        return false;
    }
    m_Message.clear();
    return m_Jobs.StartRemove(*app);
}

}  // namespace Store
