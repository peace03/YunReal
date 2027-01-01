#include "player_options.hpp"

#include "yunreal/core/vfs.hpp"
#include "yunreal/platform/user_store.hpp"
#include "yunreal/core/source_path.hpp"

#include <algorithm>
#include <array>
#include <cerrno>
#include <charconv>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <glaze/glaze.hpp>
#include <iostream>
#include <iterator>
#include <sstream>
#include <system_error>

namespace yr::player {

/// yunreal.project.json (schemas/yun.project.schema.json); unknown keys such as "$schema" are ignored.
struct ProjectManifest {
    std::string version;
    std::string name;
    std::string engine_root;
    std::string default_scene;
    std::string active_scene; ///< optional; overrides default_scene (scripts/run.ps1 reads it the same way)
    u32 width = 1280;
    u32 height = 720;
    bool rt_gi = false;
    bool rt_gi_half_res = false;
    std::string play_script; ///< packaged games (scripts/package.ps1): --play, relative to the project
    bool frontend_ui = false;
};

namespace {

/// Reads `<project>/yunreal.project.json` (`project` may be the folder or the manifest file).
[[nodiscard]] Result<ProjectManifest> load_project_manifest(const std::filesystem::path& project,
                                                            std::filesystem::path& project_dir) {
    std::error_code ec;
    std::filesystem::path manifest_path = project;
    if (std::filesystem::is_directory(project, ec)) {
        manifest_path = project / "yunreal.project.json";
    }
    project_dir = std::filesystem::absolute(manifest_path, ec).parent_path();
    std::ifstream ifs(manifest_path, std::ios::binary);
    if (!ifs) {
        return make_error(ErrorCode::InvalidArgument,
                          "Project manifest not found: " + path_to_utf8(manifest_path));
    }
    const std::string text((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
    ProjectManifest manifest{};
    if (const auto err = glz::read<glz::opts{.error_on_unknown_keys = false}>(manifest, text)) {
        return make_error(ErrorCode::InvalidArgument,
                          "Invalid project manifest " + path_to_utf8(manifest_path) + ": " +
                              glz::format_error(err, text));
    }
    if (manifest.active_scene.empty()) manifest.active_scene = manifest.default_scene;
    if (manifest.active_scene.empty()) manifest.active_scene = "scenes/main.yun.scene.json";
    return manifest;
}

constexpr std::array<std::string_view, 12> kSupportedAovs = {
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
    "clay",
    "wireframe",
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
        << "  --project <path>     Project folder or yunreal.project.json (loads active_scene or default_scene, size, rt-gi;\n"
        << "                       explicit flags win; auto-detected next to the exe when no --scene)\n"
        << "  --headless           Run offscreen headless Vulkan simulation and rendering\n"
        << "  --frames <N>         Number of simulation/render frames in headless mode (default: 10)\n"
        << "  --width <W>          Viewport/render width in pixels (default: 1280)\n"
        << "  --height <H>         Viewport/render height in pixels (default: 720)\n"
        << "  --fixed-dt <dt>      Fixed simulation timestep in seconds (default: 0.016666667)\n"
        << "  --seed <u64>         Deterministic simulation seed (default: 42)\n"
        << "  --aov <list>         Comma-separated AOVs to capture in headless mode\n"
        << "                       (lit|albedo|normal|depth|meshlet_id|overdraw|gi_irradiance|physics_colliders|clay|wireframe)\n"
        << "  --out <dir>          Output directory for captured AOV PNGs and frame_report.json\n"
        << "  --mcp                Start JSON-RPC 2.0 MCP stdio server attached to EngineRuntime\n"
        << "  --no-validation      Disable Vulkan validation layers\n"
        << "  --rt-gi              Ray-traced shadows/reflections/GI composited into the frame\n"
        << "                       (needs VK_KHR_ray_query; also enabled by --aov gi_irradiance)\n"
        << "  --rt-gi-half-res     --rt-gi traced at half resolution, bilaterally upsampled\n"
        << "  --force-no-rt        Run as on a GPU without ray tracing: no RT extensions, raster lighting,\n"
           "                       probe GI through a compute BVH (test flag for the compatibility path)\n"
        << "  --allow-emulated-rt  Use ray query even on adapters that emulate it (GTX; very slow)\n"
        << "  --quality <preset>   auto | low | medium | high | ultra (default auto: the saved setting, else\n"
           "                       the adapter's tier; high in --headless / --mcp)\n"
        << "  --render-scale <s>   Internal render scale 0.5-1, upscaled with FSR 1 (default: the preset's)\n"
        << "  --dynamic-res <ms>   Dynamic resolution GPU budget; 0 = off (default: on for low / medium in a window)\n"
        << "  --bg-input           Accept input posted by scripts/bg_input.ps1 (no real mouse/keyboard)\n"
        << "  --compute-prewarm    Keep a compute/ray tracing pipeline journal next to the pipeline cache\n"
           "                       and compile it on a worker during scene transitions\n"
        << "  --play <file.luau>   Play the scene with a Luau gameplay script (windowed only)\n"
        << "  --input-bindings <f> JSON key / pad rebinding: {\"<context>\":{\"<action>\":[\"key:f\"]}}\n"
        << "  --virtual-pad <f>    QA: drive --play / --frontend-ui with an SDL virtual gamepad from a command file\n"
        << "  --hot-reload <ms>    Live reload of shaders, textures, materials, Luau, UI strings and\n"
           "                       dialogue graphs; <ms> = write debounce, 50-150 (default off)\n"
        << "  --no-prewarm         Skip the off-screen warm-up frame at the end of the loading screen\n"
        << "  --interpolate        Render physics bodies / characters between fixed steps (smooth >60 Hz)\n"
        << "  --frontend-ui        Enable RmlUi 6.3 GameFlow frontend (Title/SaveLoad/Pause/Settings/Ending; default off)\n"
           "                       With --play: the whole game, from the title to the ending, in one run\n"
        << "  --edit-overlay       Start with the Phase G2-a light in-game edit/debug overlay enabled (F1 toggles; default off)\n"
        << "  --help, -h           Show this help message\n";
}

Result<PlayerOptions> parse_player_options(int argc, char** argv) {
    PlayerOptions opts{};
    bool aov_specified = false;
    bool scene_set = false, width_set = false, height_set = false, rt_gi_set = false;
    std::string project_arg;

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
            rt_gi_set = true;
            continue;
        }
        if (arg == "--force-no-rt") {
            opts.force_no_rt = true;
            continue;
        }
        if (arg == "--allow-emulated-rt") {
            opts.allow_emulated_rt = true;
            continue;
        }
        if (arg == "--quality") {
            auto val = require_value(arg);
            if (!val) return std::unexpected(val.error());
            constexpr std::string_view kPresets[] = {"auto", "low", "medium", "high", "ultra"};
            if (std::ranges::find(kPresets, *val) == std::end(kPresets)) {
                return make_error(ErrorCode::InvalidArgument, "--quality must be auto, low, medium, high or ultra.");
            }
            opts.quality = std::string(*val);
            continue;
        }
        if (arg == "--render-scale" || arg == "--dynamic-res") {
            auto val = require_value(arg);
            if (!val) return std::unexpected(val.error());
            f32 v = 0.0f;
            const auto [end, ec] = std::from_chars(val->data(), val->data() + val->size(), v);
            const bool scale = arg == "--render-scale";
            if (ec != std::errc{} || end != val->data() + val->size() ||
                (scale ? !(v >= 0.5f && v <= 1.0f) : !(v == 0.0f || (v >= 1.0f && v <= 200.0f)))) {
                return make_error(ErrorCode::InvalidArgument, scale ? "--render-scale must be in [0.5, 1]."
                                                                    : "--dynamic-res must be 0 or 1-200 (ms).");
            }
            if (scale) opts.render_scale = v;
            else opts.dynamic_res_ms = v == 0.0f ? -1.0f : v;
            continue;
        }
        if (arg == "--rt-gi-half-res") {
            opts.enable_rt_gi = true;
            rt_gi_set = true;
            opts.rt_gi_half_res = true;
            continue;
        }
        if (arg == "--play" || arg == "--input-bindings" || arg == "--virtual-pad") {
            auto val = require_value(arg);
            if (!val) return std::unexpected(val.error());
            (arg == "--play" ? opts.play_script
             : arg == "--input-bindings" ? opts.input_bindings
                                         : opts.virtual_pad) = std::string(*val);
            continue;
        }
        if (arg == "--hot-reload") {
            auto val = require_value(arg);
            if (!val) return std::unexpected(val.error());
            const std::string_view text = *val;
            const auto [end, ec] = std::from_chars(text.data(), text.data() + text.size(), opts.hot_reload_ms);
            if (ec != std::errc{} || end != text.data() + text.size() || opts.hot_reload_ms < 50u ||
                opts.hot_reload_ms > 150u) {
                return make_error(ErrorCode::InvalidArgument, "--hot-reload expects a debounce of 50-150 (ms)");
            }
            continue;
        }
        if (arg == "--bg-input") {
            opts.bg_input = true;
            continue;
        }
        if (arg == "--no-prewarm") {
            opts.prewarm = false;
            continue;
        }
        if (arg == "--compute-prewarm") {
            opts.compute_prewarm = true;
            continue;
        }
        if (arg == "--interpolate") {
            opts.interpolate = true;
            continue;
        }
        if (arg == "--frontend-ui") {
            opts.frontend_ui = true;
            continue;
        }
        if (arg == "--edit-overlay") {
            opts.edit_overlay = true;
            continue;
        }
        if (arg == "--scene") {
            auto val = require_value(arg);
            if (!val) return std::unexpected(val.error());
            opts.scene_path = std::string(*val);
            scene_set = true;
            continue;
        }
        if (arg == "--project") {
            auto val = require_value(arg);
            if (!val) return std::unexpected(val.error());
            project_arg = std::string(*val);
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
            width_set = true;
            continue;
        }
        if (arg == "--height") {
            auto val = require_value(arg);
            if (!val) return std::unexpected(val.error());
            if (!parse_u32_range(*val, 16u, 16384u, opts.height)) {
                return make_error(ErrorCode::InvalidArgument,
                                  "--height must be an integer in [16, 16384].");
            }
            height_set = true;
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

    // --project, or a yunreal.project.json next to the exe when no --scene was given.
    if (project_arg.empty() && !scene_set && argc > 0) {
        std::error_code ec;
        const auto exe_dir = std::filesystem::absolute(path_from_utf8(argv[0]), ec).parent_path();
        if (std::filesystem::is_regular_file(exe_dir / "yunreal.project.json", ec) && !ec) {
            project_arg = path_to_utf8(exe_dir);
        }
    }
    if (!project_arg.empty()) {
        std::filesystem::path project_dir;
        auto manifest = load_project_manifest(path_from_utf8(project_arg), project_dir);
        if (!manifest) return std::unexpected(manifest.error());
        opts.project_dir = path_to_utf8(project_dir);
        if (!manifest->name.empty() && !platform::is_safe_user_name(manifest->name)) {
            return make_error(ErrorCode::InvalidArgument,
                              "Project name must match ^[A-Za-z0-9_-]{1,64}$ and not be a reserved device name: " +
                                  manifest->name);
        }
        opts.project_name = manifest->name;
        if (!manifest->engine_root.empty()) {
            std::filesystem::path root = path_from_utf8(manifest->engine_root);
            if (root.is_relative()) root = project_dir / root;
            opts.engine_root = path_to_utf8(root.lexically_normal());
        }
        if (!scene_set) {
            const std::array<std::filesystem::path, 1> roots{project_dir};
            auto scene = validate_path_within_roots(path_from_utf8(manifest->active_scene), roots, project_dir);
            if (!scene) {
                return make_error(ErrorCode::InvalidArgument,
                                  "Project active_scene/default_scene must be an existing file inside the project directory: " +
                                      manifest->active_scene + " (" + scene.error().message + ")");
            }
            opts.scene_path = path_to_utf8(*scene);
        }
        if (opts.play_script.empty() && !manifest->play_script.empty()) {
            const std::array<std::filesystem::path, 1> roots{project_dir};
            auto script = validate_path_within_roots(path_from_utf8(manifest->play_script), roots, project_dir);
            if (!script) return std::unexpected(script.error());
            opts.play_script = path_to_utf8(*script);
        }
        opts.frontend_ui = opts.frontend_ui || manifest->frontend_ui;
        if (!width_set) opts.width = std::clamp<u32>(manifest->width, 16u, 16384u);
        if (!height_set) opts.height = std::clamp<u32>(manifest->height, 16u, 16384u);
        if (!rt_gi_set) {
            opts.rt_gi_half_res = manifest->rt_gi_half_res;
            opts.enable_rt_gi = manifest->rt_gi || manifest->rt_gi_half_res;
        }
    }

    opts.width_from_cli = width_set;
    opts.height_from_cli = height_set;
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
    if (auto found = search_up(yr::source_path(__FILE__).parent_path()); !found.empty()) {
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

    const auto src_dir = yr::source_path(__FILE__).parent_path();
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
