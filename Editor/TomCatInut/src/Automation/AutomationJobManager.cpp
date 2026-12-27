#include "AutomationJobManager.h"
#include <algorithm>

namespace TomCat {

const char* AutomationJobStatusToString(AutomationJobStatus status)
{
    switch (status)
    {
    case AutomationJobStatus::Queued: return "queued";
    case AutomationJobStatus::Running: return "running";
    case AutomationJobStatus::Completed: return "completed";
    case AutomationJobStatus::Failed: return "failed";
    case AutomationJobStatus::Cancelled: return "cancelled";
    default: return "unknown";
    }
}

AutomationJobManager::~AutomationJobManager()
{
    Shutdown();
}

void AutomationJobManager::Shutdown()
{
    std::vector<std::shared_ptr<JobRecord>> jobs;
    {
        std::lock_guard lock(m_Mutex);
        for (auto& [id, job] : m_Jobs)
        {
            if (job->CancelFlag)
                job->CancelFlag->store(true, std::memory_order_relaxed);
            jobs.push_back(job);
        }
    }
    for (auto& job : jobs)
    {
        if (job->Future.valid())
        {
            try { job->Future.wait(); }
            catch (...) {}
        }
    }
}

AutomationJobSnapshot AutomationJobManager::SnapshotLocked(const JobRecord& job)
{
    AutomationJobSnapshot snap;
    snap.Id = job.Id;
    snap.Type = job.Type;
    snap.Label = job.Label;
    snap.Status = job.Status;
    snap.Progress = job.Progress;
    snap.Stage = job.Stage;
    snap.ResultJson = job.ResultJson;
    snap.ErrorCode = job.ErrorCode;
    snap.ErrorMessage = job.ErrorMessage;
    const auto end = job.HasFinished ? job.FinishedAt : std::chrono::steady_clock::now();
    snap.ElapsedSeconds = std::chrono::duration<double>(end - job.StartedAt).count();
    snap.LogCount = job.Logs.size();
    return snap;
}

void AutomationJobManager::PruneOldJobsLocked()
{
    constexpr size_t MaxRetainedJobs = 128;
    while (m_Order.size() > MaxRetainedJobs)
    {
        const std::string oldestId = m_Order.front();
        auto it = m_Jobs.find(oldestId);
        if (it == m_Jobs.end())
        {
            m_Order.pop_front();
            continue;
        }
        const auto st = it->second->Status;
        if (st == AutomationJobStatus::Running || st == AutomationJobStatus::Queued)
            break;
        m_Jobs.erase(it);
        m_Order.pop_front();
    }
}

std::string AutomationJobManager::SubmitAsync(
    const std::string& type,
    const std::string& label,
    std::function<std::string(AutomationJobContext&)> worker)
{
    auto job = std::make_shared<JobRecord>();
    job->Type = type;
    job->Label = label;
    job->Status = AutomationJobStatus::Running;
    job->Stage = "running";
    job->StartedAt = std::chrono::steady_clock::now();
    job->CancelFlag = std::make_shared<std::atomic<bool>>(false);

    {
        std::lock_guard lock(m_Mutex);
        job->Id = "job-" + std::to_string(m_NextId++);
        m_Jobs[job->Id] = job;
        m_Order.push_back(job->Id);
        PruneOldJobsLocked();
    }

    auto progressFn = [this, job](float p, const std::string& stage) {
        std::lock_guard lock(m_Mutex);
        job->Progress = std::clamp(p, 0.0f, 1.0f);
        if (!stage.empty()) job->Stage = stage;
    };
    auto logFn = [this, job](const std::string& level, const std::string& message) {
        std::lock_guard lock(m_Mutex);
        AutomationJobLogEntry entry;
        entry.Sequence = job->NextLogSequence++;
        entry.Level = level;
        entry.Message = message;
        entry.ElapsedSeconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - job->StartedAt).count();
        job->Logs.push_back(std::move(entry));
        if (job->Logs.size() > 512) job->Logs.pop_front();
    };

    job->Future = std::async(std::launch::async,
        [this, job, worker = std::move(worker), progressFn = std::move(progressFn), logFn = std::move(logFn)]() mutable {
            AutomationJobContext ctx(job->CancelFlag, progressFn, logFn);
            try
            {
                std::string result = worker(ctx);
                std::lock_guard lock(m_Mutex);
                job->FinishedAt = std::chrono::steady_clock::now();
                job->HasFinished = true;
                if (job->CancelFlag->load(std::memory_order_relaxed))
                {
                    job->Status = AutomationJobStatus::Cancelled;
                    job->Stage = "cancelled";
                }
                else
                {
                    job->Status = AutomationJobStatus::Completed;
                    job->Progress = 1.0f;
                    job->Stage = "completed";
                    job->ResultJson = result.empty() ? "{}" : std::move(result);
                }
            }
            catch (const std::exception& ex)
            {
                std::lock_guard lock(m_Mutex);
                job->FinishedAt = std::chrono::steady_clock::now();
                job->HasFinished = true;
                if (job->CancelFlag->load(std::memory_order_relaxed))
                {
                    job->Status = AutomationJobStatus::Cancelled;
                    job->Stage = "cancelled";
                }
                else
                {
                    job->Status = AutomationJobStatus::Failed;
                    job->Stage = "failed";
                    job->ErrorCode = "JOB_FAILED";
                    job->ErrorMessage = ex.what();
                }
            }
        });

    return job->Id;
}

std::string AutomationJobManager::RecordCompleted(
    const std::string& type,
    const std::string& label,
    const std::string& resultJson,
    const std::string& initialLog)
{
    auto job = std::make_shared<JobRecord>();
    job->Type = type;
    job->Label = label;
    job->Status = AutomationJobStatus::Completed;
    job->Progress = 1.0f;
    job->Stage = "completed";
    job->ResultJson = resultJson.empty() ? "{}" : resultJson;
    job->StartedAt = std::chrono::steady_clock::now();
    job->FinishedAt = job->StartedAt;
    job->HasFinished = true;
    job->CancelFlag = std::make_shared<std::atomic<bool>>(false);
    if (!initialLog.empty())
        job->Logs.push_back({job->NextLogSequence++, "info", initialLog, 0.0});

    std::lock_guard lock(m_Mutex);
    job->Id = "job-" + std::to_string(m_NextId++);
    m_Jobs[job->Id] = job;
    m_Order.push_back(job->Id);
    PruneOldJobsLocked();
    return job->Id;
}

std::string AutomationJobManager::RegisterPolledJob(
    const std::string& type,
    const std::string& label,
    std::function<bool(AutomationJobContext&, std::string&, std::string&)> pollFn,
    std::function<void()> cancelFn)
{
    auto job = std::make_shared<JobRecord>();
    job->Type = type;
    job->Label = label;
    job->Status = AutomationJobStatus::Running;
    job->Stage = "running";
    job->StartedAt = std::chrono::steady_clock::now();
    job->CancelFlag = std::make_shared<std::atomic<bool>>(false);
    job->PollFn = std::move(pollFn);
    job->CancelFn = std::move(cancelFn);

    std::lock_guard lock(m_Mutex);
    job->Id = "job-" + std::to_string(m_NextId++);
    m_Jobs[job->Id] = job;
    m_Order.push_back(job->Id);
    PruneOldJobsLocked();
    return job->Id;
}

void AutomationJobManager::Tick()
{
    std::vector<std::shared_ptr<JobRecord>> activePolled;
    {
        std::lock_guard lock(m_Mutex);
        for (auto& [id, job] : m_Jobs)
        {
            if (job->PollFn && job->Status == AutomationJobStatus::Running)
                activePolled.push_back(job);
        }
    }
    for (auto& job : activePolled)
    {
        auto progressFn = [this, job](float p, const std::string& stage) {
            std::lock_guard lock(m_Mutex);
            job->Progress = std::clamp(p, 0.0f, 1.0f);
            if (!stage.empty()) job->Stage = stage;
        };
        auto logFn = [this, job](const std::string& level, const std::string& message) {
            std::lock_guard lock(m_Mutex);
            AutomationJobLogEntry entry;
            entry.Sequence = job->NextLogSequence++;
            entry.Level = level;
            entry.Message = message;
            entry.ElapsedSeconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - job->StartedAt).count();
            job->Logs.push_back(std::move(entry));
            if (job->Logs.size() > 512) job->Logs.pop_front();
        };
        AutomationJobContext ctx(job->CancelFlag, progressFn, logFn);
        std::string resultJson, errorMsg;
        bool done = false;
        try
        {
            done = job->PollFn(ctx, resultJson, errorMsg);
        }
        catch (const std::exception& ex)
        {
            done = true;
            errorMsg = ex.what();
        }
        if (done)
        {
            std::lock_guard lock(m_Mutex);
            job->FinishedAt = std::chrono::steady_clock::now();
            job->HasFinished = true;
            job->PollFn = nullptr;
            job->CancelFn = nullptr;
            if (job->CancelFlag->load(std::memory_order_relaxed))
            {
                job->Status = AutomationJobStatus::Cancelled;
                job->Stage = "cancelled";
            }
            else if (!errorMsg.empty())
            {
                job->Status = AutomationJobStatus::Failed;
                job->Stage = "failed";
                job->ErrorCode = "JOB_FAILED";
                job->ErrorMessage = errorMsg;
            }
            else
            {
                job->Status = AutomationJobStatus::Completed;
                job->Progress = 1.0f;
                job->Stage = "completed";
                job->ResultJson = resultJson.empty() ? "{}" : resultJson;
            }
        }
    }
}

bool AutomationJobManager::Cancel(const std::string& jobId, std::string& outError)
{
    std::function<void()> cancelFn;
    {
        std::lock_guard lock(m_Mutex);
        auto it = m_Jobs.find(jobId);
        if (it == m_Jobs.end())
        {
            outError = "Unknown job_id: " + jobId;
            return false;
        }
        auto& job = it->second;
        if (job->Status != AutomationJobStatus::Running && job->Status != AutomationJobStatus::Queued)
        {
            outError = "Job is already in terminal state: " + std::string(AutomationJobStatusToString(job->Status));
            return false;
        }
        if (job->CancelFlag)
            job->CancelFlag->store(true, std::memory_order_relaxed);
        cancelFn = std::move(job->CancelFn);
        if (!job->Future.valid())
        {
            job->Status = AutomationJobStatus::Cancelled;
            job->Stage = "cancelled";
            job->FinishedAt = std::chrono::steady_clock::now();
            job->HasFinished = true;
            job->PollFn = nullptr;
        }
    }
    if (cancelFn)
        cancelFn();
    return true;
}

bool AutomationJobManager::GetSnapshot(const std::string& jobId, AutomationJobSnapshot& outSnapshot) const
{
    std::lock_guard lock(m_Mutex);
    auto it = m_Jobs.find(jobId);
    if (it == m_Jobs.end())
        return false;
    outSnapshot = SnapshotLocked(*it->second);
    return true;
}

std::vector<AutomationJobSnapshot> AutomationJobManager::List(const std::string& statusFilter) const
{
    std::lock_guard lock(m_Mutex);
    std::vector<AutomationJobSnapshot> out;
    for (const auto& id : m_Order)
    {
        auto it = m_Jobs.find(id);
        if (it == m_Jobs.end()) continue;
        if (!statusFilter.empty() && statusFilter != "all"
            && statusFilter != AutomationJobStatusToString(it->second->Status))
            continue;
        out.push_back(SnapshotLocked(*it->second));
    }
    return out;
}

bool AutomationJobManager::GetLogs(
    const std::string& jobId,
    uint64_t afterSequence,
    size_t limit,
    std::vector<AutomationJobLogEntry>& outLogs) const
{
    std::lock_guard lock(m_Mutex);
    auto it = m_Jobs.find(jobId);
    if (it == m_Jobs.end())
        return false;
    outLogs.clear();
    for (const auto& entry : it->second->Logs)
    {
        if (entry.Sequence > afterSequence && outLogs.size() < limit)
            outLogs.push_back(entry);
    }
    return true;
}

} // namespace TomCat
