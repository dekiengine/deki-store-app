#include "StoreJobs.h"

#include "StoreFiles.h"

#include <filesystem>
#include <system_error>

namespace fs = std::filesystem;

namespace Store
{

StoreJobs::StoreJobs(IStoreNet& net, IStoreInstaller& installer, std::string downloads)
    : m_Net(net),
      m_Installer(installer),
      m_Downloads(std::move(downloads))
{
}

StoreJobs::~StoreJobs()
{
    m_Cancel = true;
    if (m_Thread.joinable())
    {
        m_Thread.join();
    }
}

bool StoreJobs::Busy() const
{
    return m_Running;
}

JobStatus StoreJobs::Status() const
{
    std::lock_guard<std::mutex> lock(m_Mutex);
    return m_Status;
}

bool StoreJobs::TakeFinished(JobResult& out)
{
    std::lock_guard<std::mutex> lock(m_Mutex);
    if (!m_HasResult)
    {
        return false;
    }
    out = m_Result;
    m_HasResult = false;
    return true;
}

void StoreJobs::Cancel()
{
    m_Cancel = true;
}

void StoreJobs::Begin(JobKind kind, const std::string& appId)
{
    if (m_Thread.joinable())
    {
        m_Thread.join();  // the last job has ended (m_Running was false)
    }
    m_Cancel = false;
    m_Running = true;
    std::lock_guard<std::mutex> lock(m_Mutex);
    m_Status = JobStatus{};
    m_Status.kind = kind;
    m_Status.appId = appId;
    m_Status.stage = kind == JobKind::Remove ? JobStage::Removing : JobStage::Downloading;
    m_HasResult = false;
}

void StoreJobs::SetStage(JobStage stage)
{
    std::lock_guard<std::mutex> lock(m_Mutex);
    m_Status.stage = stage;
}

void StoreJobs::Finish(JobResult result)
{
    std::lock_guard<std::mutex> lock(m_Mutex);
    m_Status.stage = result.ok ? JobStage::Done : (result.cancelled ? JobStage::Cancelled : JobStage::Failed);
    m_Result = std::move(result);
    m_HasResult = true;
    m_Running = false;
}

bool StoreJobs::StartInstall(const std::string& host, const DekiStore::CatalogApp& app,
                             const DekiStore::CatalogFile& file, const InstalledApp* before)
{
    if (m_Running)
    {
        return false;
    }
    const JobKind kind = before ? JobKind::Update : JobKind::Install;
    Begin(kind, app.id);
    // The thread gets its own copies: the catalog may be replaced meanwhile.
    m_Thread = std::thread(
        [this, kind, host, app, file, hasBefore = before != nullptr, previous = before ? *before : InstalledApp{}]()
        {
            JobResult result;
            result.kind = kind;
            result.appId = app.id;
            std::error_code ec;
            fs::create_directories(PathOf(m_Downloads), ec);
            const std::string path = m_Downloads + "/" + app.id + "-" + std::to_string(app.versionCode) + ".download";

            const int status = m_Net.Download(
                host + "/" + file.path, path, file.sizeBytes,
                [this](uint64_t received, uint64_t total)
                {
                    std::lock_guard<std::mutex> lock(m_Mutex);
                    m_Status.received = received;
                    m_Status.total = total;
                },
                &m_Cancel);
            if (m_Cancel)
            {
                fs::remove(PathOf(path), ec);
                result.cancelled = true;
                result.why = "stopped";
                Finish(result);
                return;
            }
            if (status < 200 || status > 299)
            {
                fs::remove(PathOf(path), ec);
                result.why = status < 0 ? "the download did not finish" : "the store does not have the file";
                Finish(result);
                return;
            }

            SetStage(JobStage::Checking);
            std::string sha256;
            uint64_t size = 0;
            if (!HashFile(path, sha256, size) || size != file.sizeBytes || sha256 != file.sha256)
            {
                fs::remove(PathOf(path), ec);
                result.why = "the file is not the one the store signed, so it was not installed";
                Finish(result);
                return;
            }

            SetStage(JobStage::Installing);
            std::string place;
            const bool installed = m_Installer.Install(path, app, hasBefore ? &previous : nullptr, place, result.why);
            fs::remove(PathOf(path), ec);
            if (installed)
            {
                result.ok = true;
                result.installed.id = app.id;
                result.installed.name = app.name;
                result.installed.version = app.version;
                result.installed.versionCode = app.versionCode;
                result.installed.target = file.target;
                result.installed.place = place;
            }
            Finish(result);
        });
    return true;
}

bool StoreJobs::StartRemove(const InstalledApp& app)
{
    if (m_Running)
    {
        return false;
    }
    Begin(JobKind::Remove, app.id);
    m_Thread = std::thread(
        [this, app]()
        {
            JobResult result;
            result.kind = JobKind::Remove;
            result.appId = app.id;
            result.ok = m_Installer.Remove(app, result.why);
            Finish(result);
        });
    return true;
}

}  // namespace Store
