#pragma once

#include <atomic>
#include <chrono>
#include <cstdint>
#include <deque>
#include <functional>
#include <future>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace TomCat {

enum class AutomationJobStatus : uint8_t {
    Queued = 0,
    Running = 1,
    Completed = 2,
    Failed = 3,
    Cancelled = 4
};

const char* AutomationJobStatusToString(AutomationJobStatus status);

struct AutomationJobLogEntry {
    uint64_t Sequence = 0;
    std::string Level;
    std::string Message;
    double ElapsedSeconds = 0.0;
};

struct AutomationJobSnapshot {
    std::string Id;
    std::string Type;
    std::string Label;
    AutomationJobStatus Status = AutomationJobStatus::Queued;
    float Progress = 0.0f;
    std::string Stage;
    std::string ResultJson = "{}";
    std::string ErrorCode;
    std::string ErrorMessage;
    double ElapsedSeconds = 0.0;
    size_t LogCount = 0;
};

class AutomationJobContext {
public:
    AutomationJobContext(
        std::shared_ptr<std::atomic<bool>> cancelFlag,
        std::function<void(float, const std::string&)> progressFn,
        std::function<void(const std::string&, const std::string&)> logFn)
        : m_CancelFlag(std::move(cancelFlag)),
          m_ProgressFn(std::move(progressFn)),
          m_LogFn(std::move(logFn)) {}

    bool IsCancelled() const { return m_CancelFlag && m_CancelFlag->load(std::memory_order_relaxed); }
    void SetProgress(float progress, const std::string& stage = "") const {
        if (m_ProgressFn) m_ProgressFn(progress, stage);
    }
    void Log(const std::string& message, const std::string& level = "info") const {
        if (m_LogFn) m_LogFn(level, message);
    }

private:
    std::shared_ptr<std::atomic<bool>> m_CancelFlag;
    std::function<void(float, const std::string&)> m_ProgressFn;
    std::function<void(const std::string&, const std::string&)> m_LogFn;
};

class AutomationJobManager {
public:
    AutomationJobManager() = default;
    ~AutomationJobManager();

    AutomationJobManager(const AutomationJobManager&) = delete;
    AutomationJobManager& operator=(const AutomationJobManager&) = delete;

    // Submit a background worker job that returns a JSON data string on success
    // or throws std::runtime_error on failure.
    std::string SubmitAsync(
        const std::string& type,
        const std::string& label,
        std::function<std::string(AutomationJobContext&)> worker);

    // Create a completed synchronous job record (useful for uniform job tracking).
    std::string RecordCompleted(
        const std::string& type,
        const std::string& label,
        const std::string& resultJson,
        const std::string& initialLog = "");

    // Register a cooperatively polled main-thread job (e.g., script_compile, lightmap_bake, project_open).
    std::string RegisterPolledJob(
        const std::string& type,
        const std::string& label,
        std::function<bool(AutomationJobContext&, std::string& outResultJson, std::string& outError)> pollFn,
        std::function<void()> cancelFn = nullptr);

    void Tick();
    void Shutdown();

    bool Cancel(const std::string& jobId, std::string& outError);
    bool GetSnapshot(const std::string& jobId, AutomationJobSnapshot& outSnapshot) const;
    std::vector<AutomationJobSnapshot> List(const std::string& statusFilter = "") const;
    bool GetLogs(const std::string& jobId, uint64_t afterSequence, size_t limit,
        std::vector<AutomationJobLogEntry>& outLogs) const;

private:
    struct JobRecord {
        std::string Id;
        std::string Type;
        std::string Label;
        AutomationJobStatus Status = AutomationJobStatus::Queued;
        float Progress = 0.0f;
        std::string Stage;
        std::string ResultJson = "{}";
        std::string ErrorCode;
        std::string ErrorMessage;
        std::chrono::steady_clock::time_point StartedAt{};
        std::chrono::steady_clock::time_point FinishedAt{};
        bool HasFinished = false;
        std::shared_ptr<std::atomic<bool>> CancelFlag;
        std::future<void> Future;
        std::function<bool(AutomationJobContext&, std::string&, std::string&)> PollFn;
        std::function<void()> CancelFn;
        uint64_t NextLogSequence = 1;
        std::deque<AutomationJobLogEntry> Logs;
    };

    static AutomationJobSnapshot SnapshotLocked(const JobRecord& job);
    void PruneOldJobsLocked();

    mutable std::mutex m_Mutex;
    uint64_t m_NextId = 1;
    std::unordered_map<std::string, std::shared_ptr<JobRecord>> m_Jobs;
    std::deque<std::string> m_Order;
};

} // namespace TomCat
