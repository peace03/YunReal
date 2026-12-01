#include "player_app.hpp"
#include "player_options.hpp"
#include "yunreal/core/log.hpp"

#include <exception>
#include <filesystem>
#include <iostream>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace {

/// Packaged builds keep shaders/, samples/ and sdk/ next to the exe. When launched from another
/// working directory (shortcut, script), move the cwd there so every asset lookup resolves.
/// A dev checkout (shaders/ found from the cwd upward) is left untouched.
void anchor_cwd_to_packaged_assets(yr::player::PlayerOptions& opts) {
#ifdef _WIN32
    std::error_code ec;
    for (auto dir = std::filesystem::current_path(ec); !ec && !dir.empty();) {
        if (std::filesystem::is_directory(dir / "shaders", ec)) {
            return;
        }
        const auto parent = dir.parent_path();
        if (parent == dir) {
            break;
        }
        dir = parent;
    }
    wchar_t buf[MAX_PATH]{};
    const DWORD len = GetModuleFileNameW(nullptr, buf, MAX_PATH);
    if (len == 0 || len >= MAX_PATH) {
        return;
    }
    const auto exe_dir = std::filesystem::path(buf).parent_path();
    if (!std::filesystem::is_directory(exe_dir / "shaders", ec)) {
        return;
    }
    // Keep a user-supplied relative --scene pointing at the same file.
    const std::filesystem::path scene(
        std::u8string(reinterpret_cast<const char8_t*>(opts.scene_path.data()), opts.scene_path.size()));
    if (scene.is_relative() && std::filesystem::exists(scene, ec)) {
        const std::u8string abs = std::filesystem::absolute(scene, ec).u8string();
        opts.scene_path.assign(reinterpret_cast<const char*>(abs.data()), abs.size());
    }
    std::filesystem::current_path(exe_dir, ec);
#else
    (void)opts;
#endif
}

} // namespace

int main(int argc, char** argv) {
    try {
        auto opts_res = yr::player::parse_player_options(argc, argv);
        if (!opts_res) {
            std::cerr << "Error: " << opts_res.error().message << "\n\n";
            yr::player::print_player_usage();
            return 1;
        }

        anchor_cwd_to_packaged_assets(*opts_res);

        // Keep stdout clean for JSON-RPC 2.0 frames in MCP mode.
        const yr::LogLevel log_level =
            opts_res->mcp_mode ? yr::LogLevel::Error : yr::LogLevel::Info;
        yr::init_logging("yunreal_player", log_level);

        return yr::player::run_player_app(*opts_res);
    } catch (const std::exception& e) {
        std::cerr << "Unhandled exception: " << e.what() << '\n';
        return 1;
    } catch (...) {
        std::cerr << "Unhandled unknown exception.\n";
        return 1;
    }
}
