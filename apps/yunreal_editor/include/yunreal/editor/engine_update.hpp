#pragma once

#include "yunreal/core/result.hpp"
#include "yunreal/core/types.hpp"

#include <atomic>
#include <filesystem>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace yr::editor {

enum class UpdateState : u32 {
    Skipped = 0, ///< offline, not a git checkout, git missing or timed out (`note` says which)
    UpToDate,
    Available,
};

struct UpdateStatus {
    UpdateState state = UpdateState::Skipped;
    u32 commit_count = 0;             ///< HEAD..origin/main
    std::vector<std::string> commits; ///< "<short hash> <subject>", newest first, at most kMaxListedCommits
    std::string blocker;              ///< why update_engine.ps1 would refuse (dirty tree, other branch); empty = none
    std::string note;
};

inline constexpr u32 kMaxListedCommits = 200;

/// Compares the engine checkout with origin/main on a worker thread. No window, no credential prompt.
class UpdateChecker {
public:
    UpdateChecker() = default;
    ~UpdateChecker() { stop(); }
    UpdateChecker(const UpdateChecker&) = delete;
    UpdateChecker& operator=(const UpdateChecker&) = delete;

    /// Returns at once; ignored while a check is running.
    void start(std::filesystem::path engine_root, u32 fetch_timeout_ms);
    /// Cancels a running check (its git processes are terminated) and joins the worker.
    void stop();
    /// The finished result, once.
    [[nodiscard]] std::optional<UpdateStatus> take_result();
    [[nodiscard]] bool running() const noexcept { return running_.load(); }

private:
    std::thread worker_;
    std::atomic<bool> cancel_{false};
    std::atomic<bool> running_{false};
    std::mutex mutex_;
    std::optional<UpdateStatus> result_;
};

/// The synchronous check behind UpdateChecker.
[[nodiscard]] UpdateStatus check_engine_update(const std::filesystem::path& engine_root,
                                               u32 fetch_timeout_ms,
                                               const std::atomic<bool>& cancel);

/// Folder with scripts/update_engine.ps1 above the running executable; empty when there is none.
[[nodiscard]] std::filesystem::path find_engine_root();

/// Folder of the external game project (yunreal.project.json) that owns `scene`; empty for engine samples.
[[nodiscard]] std::filesystem::path find_scene_project(const std::filesystem::path& scene,
                                                       const std::filesystem::path& engine_root);

struct UpdateLaunch {
    std::filesystem::path engine_root;
    std::filesystem::path scene;
    std::filesystem::path project; ///< may be empty
    bool headless = false;         ///< the relaunched editor opens no window either
};

/// Starts scripts/update_engine.ps1 detached and hidden; it waits for this process to exit.
[[nodiscard]] Result<void> launch_engine_updater(const UpdateLaunch& launch);

/// What update_engine.ps1 left for the relaunched editor: "ok" or "failed", a message, the log path (one per line).
struct UpdateReport {
    bool ok = false;
    std::string message;
    std::string log_path;
};
[[nodiscard]] std::optional<UpdateReport> read_update_report(const std::filesystem::path& file);

} // namespace yr::editor
