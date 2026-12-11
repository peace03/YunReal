#pragma once

// Temp paths for tests. Several worktrees and workers run the same test executables at the same
// time, so a fixed name under %TEMP% let one run overwrite or delete another run's files.
// unique_temp_path() returns a path only this process uses (process id + random salt). Every path
// handed out is removed when the process exits, so a test that fails half way leaves nothing behind.
// Within one process the same name gives the same path, like the fixed names it replaces.

#include <algorithm>
#include <filesystem>
#include <mutex>
#include <random>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

#ifdef _WIN32
#include <process.h>
#else
#include <unistd.h>
#endif

namespace yr::test {

namespace detail {

struct TempRegistry {
    std::mutex mutex;
    std::vector<std::filesystem::path> paths;

    ~TempRegistry() {
        for (const auto& path : paths) {
            std::error_code ec;
            std::filesystem::remove_all(path, ec);
        }
    }
};

inline TempRegistry& temp_registry() {
    static TempRegistry registry;
    return registry;
}

inline const std::string& process_tag() {
    static const std::string tag = [] {
#ifdef _WIN32
        const auto pid = static_cast<unsigned long long>(_getpid());
#else
        const auto pid = static_cast<unsigned long long>(getpid());
#endif
        return std::to_string(pid) + "_" + std::to_string(std::random_device{}());
    }();
    return tag;
}

} // namespace detail

/// `<temp>/<stem>_<pid>_<salt><extensions>`: the tag goes before the first '.', so
/// "scene.yun.scene.json" keeps its ".yun.scene.json". Not created; removed at process exit.
inline std::filesystem::path unique_temp_path(std::string_view name) {
    const std::string n(name);
    const auto dot = n.find('.');
    const std::string stem = dot == std::string::npos ? n : n.substr(0, dot);
    const std::string extensions = dot == std::string::npos ? std::string() : n.substr(dot);
    auto path = std::filesystem::temp_directory_path() / (stem + "_" + detail::process_tag() + extensions);
    auto& registry = detail::temp_registry();
    const std::lock_guard lock(registry.mutex);
    if (std::find(registry.paths.begin(), registry.paths.end(), path) == registry.paths.end()) registry.paths.push_back(path);
    return path;
}

/// unique_temp_path(name), created as a directory.
inline std::filesystem::path unique_temp_dir(std::string_view name) {
    auto path = unique_temp_path(name);
    std::filesystem::create_directories(path);
    return path;
}

} // namespace yr::test
