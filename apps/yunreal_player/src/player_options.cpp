#include "player_options.hpp"

#include <algorithm>
#include <array>
#include <cerrno>
#include <charconv>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <sstream>
#include <system_error>

namespace yr::player {

namespace {

constexpr std::array<std::string_view, 10> kSupportedAovs = {
    "lit",
    "hdr_lit",
    "albedo",
    "normal",
    "roughness_metallic",
    "depth",
    "meshlet_id",
    "overdraw",
    "gi_irradiance",
    "physics_colliders",
};

[[nodiscard]] bool is_supported_aov(std::string_view aov) noexcept {
    return std::find(kSupportedAovs.begin(), kSupportedAovs.end(), aov) != kSupportedAovs.end();
}

[[nodiscard]] bool parse_u32_range(std::string_view sv, u32 min_val, u32 max_val, u32& out) noexcept {
    if (sv.empty()) {
        return false;
    }
    u32 parsed = 0;
    const auto res = std::from_chars(sv.data(), sv.data() + sv.size(), parsed, 10);
    if (res.ec != std::errc{} || res.ptr != sv.data() + sv.size()) {
        return false;
    }
    if (parsed < min_val || parsed > max_val) {
        return false;
    }
    out = parsed;
    return true;
}

[[nodiscard]] bool parse_u64(std::string_view sv, u64& out) noexcept {
    if (sv.empty()) {
        return false;
    }
    u64 parsed = 0;
    const auto res = std::from_chars(sv.data(), sv.data() + sv.size(), parsed, 10);
    if (res.ec != std::errc{} || res.ptr != sv.data() + sv.size()) {
        return false;
    }
    out = parsed;
    return true;
}

[[nodiscard]] bool parse_positive_f32(std::string_view sv, f32& out) noexcept {
    if (sv.empty()) {
        return false;
    }
    const std::string buf(sv);
    errno = 0;
    char* end_ptr = nullptr;
    const double parsed = std::strtod(buf.c_str(), &end_ptr);
    if (errno == ERANGE || end_ptr != buf.c_str() + buf.size() ||
        !std::isfinite(parsed) || parsed <= 0.0 || parsed > 1.0) {
        return false;
    }
    out = static_cast<f32>(parsed);
    return true;
}

[[nodiscard]] bool is_valid_ts_sdk_dir(const std::filesystem::path& dir) {
    if (dir.empty()) {
        return false;
    }
    std::error_code ec;
    if (std::filesystem::is_regular_file(
            dir / "node_modules" / "@esbuild" / "win32-x64" / "esbuild.exe", ec) && !ec) {
        return true;
    }
    if (std::filesystem::is_regular_file(dir / "node_modules" / ".bin" / "esbuild.cmd", ec) && !ec) {
        return true;
    }
    return std::filesystem::is_regular_file(dir / "node_modules" / ".bin" / "esbuild", ec) && !ec;
}

[[nodiscard]] std::filesystem::path find_git_common_repo_root(const std::filesystem::path& start) {
    std::error_code ec;
    std::filesystem::path cur = start;
    for (int depth = 0; depth < 12 && !cur.empty(); ++depth) {
        const auto git_entry = cur / ".git";
        if (std::filesystem::is_regular_file(git_entry, ec) && !ec) {
            std::ifstream ifs(git_entry);
            std::string line;
            if (std::getline(ifs, line)) {
                constexpr std::string_view kPrefix = "gitdir:";
                if (line.starts_with(kPrefix)) {
                    std::string_view rest(line.data() + kPrefix.size(),
                                          line.size() - kPrefix.size());
                    while (!rest.empty() && (rest.front() == ' ' || rest.front() == '\t')) {
                        rest.remove_prefix(1);
                    }
                    while (!rest.empty() && (rest.back() == '\r' || rest.back() == '\n' ||
                                             rest.back() == ' ')) {
                        rest.remove_suffix(1);
                    }
                    std::filesystem::path gitdir = path_from_utf8(rest);
                    if (gitdir.is_relative()) {
                        gitdir = (cur / gitdir).lexically_normal();
                    }
                    for (std::filesystem::path p = gitdir; !p.empty(); p = p.parent_path()) {
                        if (p.filename() == ".git" && p.has_parent_path()) {
                            return p.parent_path();
                        }
                        if (p == p.parent_path()) {
                            break;
                        }
                    }
                }
            }
            break;
        }
        if (std::filesystem::is_directory(git_entry, ec) && !ec) {
            return cur;
        }
        const auto parent = cur.parent_path();
        if (parent == cur) {
            break;
        }
        cur = parent;
    }
    return {};
}

} // namespace

void print_player_usage() {
    std::cout
        << "yunreal_player - YunReal Engine Standalone Player (Phase 4)\n\n"
        << "Usage: yunreal_player [options]\n\n"
        << "Options:\n"
        << "  --scene <path>       Scene file to load (default: samples/03_vertical_slice/scenes/arena.yun.scene.json)\n"
        << "  --headless           Run offscreen headless Vulkan simulation and rendering\n"
        << "  --frames <N>         Number of simulation/render frames in headless mode (default: 10)\n"
        << "  --width <W>          Viewport/render width in pixels (default: 1280)\n"
        << "  --height <H>         Viewport/render height in pixels (default: 720)\n"
        << "  --fixed-dt <dt>      Fixed simulation timestep in seconds (default: 0.016666667)\n"
        << "  --seed <u64>         Deterministic simulation seed (default: 42)\n"
        << "  --aov <list>         Comma-separated AOVs to capture in headless mode\n"
        << "                       (lit|albedo|normal|depth|meshlet_id|overdraw|gi_irradiance|physics_colliders)\n"
        << "  --out <dir>          Output directory for captured AOV PNGs and frame_report.json\n"
        << "  --mcp                Start JSON-RPC 2.0 MCP stdio server attached to EngineRuntime\n"
        << "  --no-validation      Disable Vulkan validation layers\n"
        << "  --rt-gi              Ray-traced shadows/reflections/GI composited into the frame\n"
        << "                       (needs VK_KHR_ray_query; also enabled by --aov gi_irradiance)\n"
        << "  --rt-gi-half-res     --rt-gi traced at half resolution, bilaterally upsampled\n"
        << "  --bg-input           Accept input posted by scripts/bg_input.ps1 (no real mouse/keyboard)\n"
        << "  --help, -h           Show this help message\n";
}

Result<PlayerOptions> parse_player_options(int argc, char** argv) {
    PlayerOptions opts{};
    bool aov_specified = false;

    for (int i = 1; i < argc; ++i) {
        const std::string_view arg = argv[i];
        auto require_value = [&](std::string_view flag) -> Result<std::string_view> {
            if (i + 1 >= argc) {
                return make_error(ErrorCode::InvalidArgument,
                                  "Option requires a value: " + std::string(flag));
            }
            return std::string_view(argv[++i]);
        };

        if (arg == "--help" || arg == "-h") {
            opts.show_help = true;
            return opts;
        }
        if (arg == "--headless") {
            opts.headless = true;
            continue;
        }
        if (arg == "--mcp") {
            opts.mcp_mode = true;
            continue;
        }
        if (arg == "--no-validation") {
            opts.enable_validation = false;
            continue;
        }
        if (arg == "--rt-gi") {
            opts.enable_rt_gi = true;
            continue;
        }
        if (arg == "--rt-gi-half-res") {
            opts.enable_rt_gi = true;
            opts.rt_gi_half_res = true;
            continue;
        }
        if (arg == "--bg-input") {
            opts.bg_input = true;
            continue;
        }
        if (arg == "--scene") {
            auto val = require_value(arg);
            if (!val) return std::unexpected(val.error());
            opts.scene_path = std::string(*val);
            continue;
        }
        if (arg == "--out") {
            auto val = require_value(arg);
            if (!val) return std::unexpected(val.error());
            opts.out_dir = std::string(*val);
            continue;
        }
        if (arg == "--frames") {
            auto val = require_value(arg);
            if (!val) return std::unexpected(val.error());
            if (!parse_u32_range(*val, 1u, 1000000u, opts.frames)) {
                return make_error(ErrorCode::InvalidArgument,
                                  "--frames must be an integer in [1, 1000000].");
            }
            continue;
        }
        if (arg == "--width") {
            auto val = require_value(arg);
            if (!val) return std::unexpected(val.error());
            if (!parse_u32_range(*val, 16u, 16384u, opts.width)) {
                return make_error(ErrorCode::InvalidArgument,
                                  "--width must be an integer in [16, 16384].");
            }
            continue;
        }
        if (arg == "--height") {
            auto val = require_value(arg);
            if (!val) return std::unexpected(val.error());
            if (!parse_u32_range(*val, 16u, 16384u, opts.height)) {
                return make_error(ErrorCode::InvalidArgument,
                                  "--height must be an integer in [16, 16384].");
            }
            continue;
        }
        if (arg == "--fixed-dt") {
            auto val = require_value(arg);
            if (!val) return std::unexpected(val.error());
            if (!parse_positive_f32(*val, opts.fixed_dt)) {
                return make_error(ErrorCode::InvalidArgument,
                                  "--fixed-dt must be a finite number in (0, 1].");
            }
            continue;
        }
        if (arg == "--seed") {
            auto val = require_value(arg);
            if (!val) return std::unexpected(val.error());
            if (!parse_u64(*val, opts.seed)) {
                return make_error(ErrorCode::InvalidArgument,
                                  "--seed must be an unsigned 64-bit integer.");
            }
            continue;
        }
        if (arg == "--aov") {
            auto val = require_value(arg);
            if (!val) return std::unexpected(val.error());
            if (!aov_specified) {
                opts.aovs.clear();
                aov_specified = true;
            }
            std::stringstream ss{std::string(*val)};
            std::string token;
            while (std::getline(ss, token, ',')) {
                if (token.empty()) {
                    continue;
                }
                if (!is_supported_aov(token)) {
                    return make_error(ErrorCode::InvalidArgument,
                                      "Unsupported --aov channel: " + token);
                }
                if (std::find(opts.aovs.begin(), opts.aovs.end(), token) == opts.aovs.end()) {
                    opts.aovs.push_back(token);
                }
            }
            if (opts.aovs.empty()) {
                return make_error(ErrorCode::InvalidArgument, "--aov requires at least one channel.");
            }
            continue;
        }

        return make_error(ErrorCode::InvalidArgument,
                          "Unknown argument: " + std::string(arg));
    }

    return opts;
}

std::filesystem::path path_from_utf8(std::string_view utf8) {
    return std::filesystem::path(
        std::u8string_view(reinterpret_cast<const char8_t*>(utf8.data()), utf8.size()));
}

std::string path_to_utf8(const std::filesystem::path& path) {
    const std::u8string u8 = path.u8string();
    return std::string(reinterpret_cast<const char*>(u8.data()), u8.size());
}

std::filesystem::path resolve_repo_or_existing_path(std::string_view raw_path) {
    const std::filesystem::path rel = path_from_utf8(raw_path);
    std::error_code ec;
    if (std::filesystem::exists(rel, ec) && !ec) {
        return rel.lexically_normal();
    }
    auto search_up = [&](std::filesystem::path base) -> std::filesystem::path {
        for (int depth = 0; depth < 10 && !base.empty(); ++depth) {
            const auto candidate = base / rel;
            if (std::filesystem::exists(candidate, ec) && !ec) {
                return candidate.lexically_normal();
            }
            const auto parent = base.parent_path();
            if (parent == base) {
                break;
            }
            base = parent;
        }
        return {};
    };
    if (auto cur = std::filesystem::current_path(ec); !ec) {
        if (auto found = search_up(cur); !found.empty()) {
            return found;
        }
    }
    if (auto found = search_up(std::filesystem::path(__FILE__).parent_path()); !found.empty()) {
        return found;
    }
    return rel;
}

std::filesystem::path discover_ts_sdk_dir() {
    auto search_root = [](std::filesystem::path cur) -> std::filesystem::path {
        for (int depth = 0; depth < 10 && !cur.empty(); ++depth) {
            const auto candidate = cur / "sdk" / "ts";
            if (is_valid_ts_sdk_dir(candidate)) {
                return candidate.lexically_normal();
            }
            const auto parent = cur.parent_path();
            if (parent == cur) {
                break;
            }
            cur = parent;
        }
        return {};
    };

    std::error_code ec;
    const auto cwd = std::filesystem::current_path(ec);
    if (!ec) {
        if (auto found = search_root(cwd); !found.empty()) {
            return found;
        }
        if (const auto common_root = find_git_common_repo_root(cwd); !common_root.empty()) {
            const auto candidate = common_root / "sdk" / "ts";
            if (is_valid_ts_sdk_dir(candidate)) {
                return candidate.lexically_normal();
            }
        }
    }

    const auto src_dir = std::filesystem::path(__FILE__).parent_path();
    if (auto found = search_root(src_dir); !found.empty()) {
        return found;
    }
    if (const auto common_root = find_git_common_repo_root(src_dir); !common_root.empty()) {
        const auto candidate = common_root / "sdk" / "ts";
        if (is_valid_ts_sdk_dir(candidate)) {
            return candidate.lexically_normal();
        }
    }
    return {};
}

} // namespace yr::player
