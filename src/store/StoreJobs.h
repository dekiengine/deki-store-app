#pragma once

// Installing, updating and removing, one app at a time, on a thread of its
// own so the store keeps drawing while a file comes in. The thread only
// downloads, checks and installs; what is installed is changed on the main
// thread, from the result the job leaves (TakeFinished).

#include "../catalog/StoreCatalog.h"
#include "Installed.h"
#include "StoreInstaller.h"
#include "StoreNet.h"

#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <thread>

namespace Store
{

enum class JobKind : uint8_t
{
    None,
    Install,
    Update,
    Remove,
};

enum class JobStage : uint8_t
{
    Downloading,
    Checking,
    Installing,
    Removing,
    Done,
    Failed,
    Cancelled,
};

/// How the job is going, for the screen.
struct JobStatus
{
    JobKind kind = JobKind::None;
    std::string appId;
    JobStage stage = JobStage::Done;
    uint64_t received = 0;
    uint64_t total = 0;
};

/// What a finished job did.
struct JobResult
{
    JobKind kind = JobKind::None;
    std::string appId;
    bool ok = false;
    bool cancelled = false;
    InstalledApp installed;  // after an install or update that went well
    std::string why;         // after one that did not, in a few plain words
};

class StoreJobs
{
public:
    /// `downloads` is a folder for files on their way in.
    StoreJobs(IStoreNet& net, IStoreInstaller& installer, std::string downloads);
    ~StoreJobs();

    StoreJobs(const StoreJobs&) = delete;
    StoreJobs& operator=(const StoreJobs&) = delete;

    /// Starts installing `file` of `app` from `host`, replacing `before` when
    /// it is set (an update). False while another job runs.
    bool StartInstall(const std::string& host, const DekiStore::CatalogApp& app, const DekiStore::CatalogFile& file,
                      const InstalledApp* before);

    /// Starts taking `app` off. False while another job runs.
    bool StartRemove(const InstalledApp& app);

    /// Asks the job to stop; a download stops at once, an install that has
    /// begun finishes.
    void Cancel();

    bool Busy() const;
    JobStatus Status() const;

    /// The result of the job that ended, once; false when none ended since.
    bool TakeFinished(JobResult& out);

private:
    void Begin(JobKind kind, const std::string& appId);
    void Finish(JobResult result);
    void SetStage(JobStage stage);

    IStoreNet& m_Net;
    IStoreInstaller& m_Installer;
    std::string m_Downloads;
    std::thread m_Thread;
    std::atomic<bool> m_Cancel{ false };
    std::atomic<bool> m_Running{ false };
    mutable std::mutex m_Mutex;
    JobStatus m_Status;
    JobResult m_Result;
    bool m_HasResult = false;
};

}  // namespace Store
