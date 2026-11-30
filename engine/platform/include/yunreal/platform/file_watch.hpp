#pragma once

#include "yunreal/core/types.hpp"

#include <string>
#include <unordered_map>
#include <vector>

namespace yr::platform {

/// Lightweight polling file modification watcher for shader/script/scene hot-reload.
class FileWatcher {
public:
    void watch(const std::string& path);
    void unwatch(const std::string& path);

    /// Returns paths whose filesystem modification time changed since last poll.
    [[nodiscard]] std::vector<std::string> poll_changes();

    [[nodiscard]] usize tracked_count() const noexcept {
        return tracked_mtimes_ns_.size();
    }

private:
    std::unordered_map<std::string, i64> tracked_mtimes_ns_;
};

} // namespace yr::platform
