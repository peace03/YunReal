#include "yunreal/platform/file_watch.hpp"

#include <chrono>
#include <filesystem>

namespace yr::platform {

namespace {

[[nodiscard]] i64 query_file_mtime_ns(const std::string& path) noexcept {
    std::error_code ec;
    const auto ftime = std::filesystem::last_write_time(std::filesystem::path(path), ec);
    if (ec) {
        return 0;
    }
    const auto duration = ftime.time_since_epoch();
    return std::chrono::duration_cast<std::chrono::nanoseconds>(duration).count();
}

} // namespace

void FileWatcher::watch(const std::string& path) {
    tracked_mtimes_ns_[path] = query_file_mtime_ns(path);
}

void FileWatcher::unwatch(const std::string& path) {
    tracked_mtimes_ns_.erase(path);
}

std::vector<std::string> FileWatcher::poll_changes() {
    std::vector<std::string> changed;
    for (auto& [path, last_time] : tracked_mtimes_ns_) {
        const i64 current_time = query_file_mtime_ns(path);
        if (current_time != 0 && current_time != last_time) {
            last_time = current_time;
            changed.push_back(path);
        }
    }
    return changed;
}

} // namespace yr::platform
