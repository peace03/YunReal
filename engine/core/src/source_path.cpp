#include "yunreal/core/source_path.hpp"

#include <string_view>

// The build root, set for this file only (engine/core/CMakeLists.txt): the one object that differs
// between worktrees, so it is the only one the shared compile cache cannot reuse.
#ifndef YR_BUILD_ROOT
#define YR_BUILD_ROOT ""
#endif

namespace yr {

namespace {

std::filesystem::path from_utf8(std::string_view text) {
    return std::filesystem::path(std::u8string_view(reinterpret_cast<const char8_t*>(text.data()), text.size()));
}

} // namespace

std::filesystem::path source_path(const char* file) {
    auto path = from_utf8(file != nullptr ? file : "");
    constexpr std::string_view kBuildRoot = YR_BUILD_ROOT;
    if (path.is_absolute() || path.empty() || kBuildRoot.empty()) return path;
    return (from_utf8(kBuildRoot) / path).lexically_normal();
}

} // namespace yr
