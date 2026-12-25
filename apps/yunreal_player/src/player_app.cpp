#include "player_app.hpp"

#include "player_aov_extras.hpp"
#include "player_hud.hpp"
#include "player_input.hpp"
#include "yunreal/script/script_engine.hpp"
#include "yunreal/ai_bridge/mcp_server.hpp"
#include "yunreal/asset/shader_compiler.hpp"
#include "yunreal/core/log.hpp"
#include "yunreal/platform/window.hpp"
#include "yunreal/runtime/engine_runtime.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <filesystem>
#include <glaze/glaze.hpp>
#include <iostream>
#include <iterator>
#include <memory>
#include <string>
#include <system_error>
#include <vector>

namespace yr::player {

namespace player_detail {

struct HeadlessRunSummary {
    bool ok = true;
    std::string scene;
    u32 frames = 0;
    u32 width = 0;
    u32 height = 0;
    u64 physics_state_hash = 0;
    u32 validation_errors = 0;
    /// Vulkan validation layer really loaded (validation_errors == 0 without it proves nothing).
    bool validation_layer_active = false;
    f64 total_gpu_ms = 0.0;
    /// Mean per-frame GPU time over the second half of the run (steady state, frames in flight).
    f64 avg_gpu_ms = 0.0;
    std::vector<std::string> outputs;
    std::string frame_report;
    /// Wall time of each loop iteration (simulation + render), warm-up frames excluded.
    ai_bridge::FrameTimeStats frame_ms;
    f64 hitch_percent = 0.0;
    /// Phase G4-c: what the run rendered with.
    std::string adapter;
    std::string quality;
    std::string gi;
    u32 render_width = 0;
    u32 render_height = 0;
    u32 shader_permutations = 0;
};

} // namespace player_detail

namespace {

[[nodiscard]] bool has_aov(const std::vector<std::string>& aovs, std::string_view name) noexcept {
    return std::find(aovs.begin(), aovs.end(), name) != aovs.end();
}

} // namespace

void apply_start_quality(const PlayerOptions& opts, const PlayerHostServices* host, runtime::EngineRuntime& runtime,
                         bool windowed) {
    using Q = runtime::QualityPreset;
    std::string name = opts.quality;
    if (windowed && name == "auto") name.clear();
    if (name.empty() && !windowed) return;
    if (name.empty() && host && host->store) {
        if (const auto saved = host->store->get_setting("video.graphics_preset")) {
            std::string value;
            if (!glz::read_json(value, *saved)) {
                std::ranges::transform(value, std::back_inserter(name), [](char c) { return static_cast<char>(std::tolower(static_cast<unsigned char>(c))); });
            }
        }
    }
    Q preset = runtime.graphics_status().recommended;
    for (const Q q : {Q::Low, Q::Medium, Q::High, Q::Ultra}) {
        if (runtime::to_string(q) == name) preset = q;
    }
    runtime.set_quality_preset(preset);
}

runtime::RuntimeConfig make_runtime_config(const PlayerOptions& opts,
                                           bool headless,
                                           platform::IWindow* window,
                                           u32 width,
                                           u32 height) {
    const std::filesystem::path ts_sdk = discover_ts_sdk_dir();
    if (ts_sdk.empty()) {
        yr::log_warn("TypeScript SDK (sdk/ts/node_modules) not found; running with scripts disabled. "
                     "Run once: npm ci --prefix <engine>/sdk/ts");
    }
    runtime::RuntimeConfig cfg{};
    cfg.headless = headless;
    cfg.enable_validation = opts.enable_validation;
    cfg.compute_pipeline_journal = opts.compute_prewarm;
    cfg.enable_gpu_timestamps = true;
    cfg.enable_rhi = true;
    cfg.enable_physics = true;
    cfg.enable_audio = true;
    cfg.enable_animation = true;
    cfg.enable_scripts = !ts_sdk.empty();
    cfg.enable_meshlets = has_aov(opts.aovs, "meshlet_id") || has_aov(opts.aovs, "overdraw");
    cfg.enable_rt_gi = opts.enable_rt_gi || has_aov(opts.aovs, "gi_irradiance");
    cfg.rt_gi_half_res = opts.rt_gi_half_res;
    cfg.force_no_rt = opts.force_no_rt;
    cfg.allow_emulated_rt = opts.allow_emulated_rt;
    cfg.render_scale = opts.render_scale;
    cfg.dynamic_resolution_ms = opts.dynamic_res_ms;
    cfg.enable_particles = true;
    cfg.enable_hot_reload = !headless;
    cfg.asset_hot_reload_debounce_ms = headless ? 0u : opts.hot_reload_ms;
    cfg.width = width;
    cfg.height = height;
    cfg.fixed_dt = opts.fixed_dt;
    cfg.seed = opts.seed;
    cfg.ts_sdk_dir = ts_sdk;
    if (!opts.project_dir.empty()) {
        cfg.writable_roots = {path_from_utf8(opts.project_dir)}; // scene.save / asset tools
    }
    cfg.window = window;
    return cfg;
}

namespace {

int run_headless(const PlayerOptions& opts, PlayerHostServices& host) {
    const std::filesystem::path scene_path = resolve_repo_or_existing_path(opts.scene_path);
    std::error_code ec;
    if (!std::filesystem::is_regular_file(scene_path, ec) || ec) {
        std::cerr << "Error: scene file not found: " << opts.scene_path << '\n';
        return 1;
    }

    runtime::EngineRuntime runtime;
    const auto cfg = make_runtime_config(opts, true, nullptr, opts.width, opts.height);
    if (auto r = runtime.initialize(cfg); !r) {
        std::cerr << "Error: failed to initialize headless EngineRuntime: "
                  << r.error().message << '\n';
        return 1;
    }

    apply_start_quality(opts, &host, runtime, false);
    attach_host_services(host, runtime, opts.fixed_dt); // before onInit runs
    if (auto r = runtime.load_scene_file(scene_path); !r) {
        std::cerr << "Error: failed to load scene '" << opts.scene_path
                  << "': " << describe(r.error()) << '\n';
        runtime.shutdown();
        return 1;
    }

    u64 last_physics_hash = 0;
    runtime::RuntimeFrameStats last_frame{};
    f64 gpu_ms_sum = 0.0;
    u32 gpu_ms_count = 0;
    // The first frames compile pipelines and upload assets: not steady state.
    const u32 stats_warmup = (std::min)(opts.frames / 2u, 30u);
    std::vector<f64> frame_samples;
    frame_samples.reserve(opts.frames);
    for (u32 f = 0; f < opts.frames; ++f) {
        const auto frame_begin = std::chrono::steady_clock::now();
        if (runtime.time_scale() <= 0.0f) { // ctx.setTimeScale(0): scripts tick, sim frozen
            if (auto r = step_paused_frame(host, runtime, opts.fixed_dt, opts.fixed_dt); !r) {
                std::cerr << "Error: paused step failed: " << r.error().message << '\n';
                runtime.shutdown();
                return 1;
            }
        } else {
            auto sim_res = runtime.step_simulation(1u, opts.fixed_dt, opts.seed);
            if (!sim_res) {
                std::cerr << "Error: simulation step failed: " << sim_res.error().message << '\n';
                runtime.shutdown();
                return 1;
            }
            last_physics_hash = sim_res->physics_state_hash;
        }
        // No window/overlay in headless mode: drain script queues so they never grow.
        if (auto* scripts = runtime.script_engine()) {
            (void)scripts->take_hud_commands();
            (void)scripts->take_ui_commands();
            (void)scripts->take_mouse_lock_request();
            (void)scripts->take_rumble_request();
        }
        if (auto shot = process_screenshot_request(runtime, opts.project_name, nullptr, 0u);
            shot && !*shot) {
            std::cerr << "Warning: screenshot failed: " << describe(shot->error()) << '\n';
        }

        auto frame_res = runtime.render_frame();
        if (!frame_res) {
            std::cerr << "Error: render_frame failed: " << frame_res.error().message << '\n';
            runtime.shutdown();
            return 1;
        }
        last_frame = *frame_res;
        if (f >= stats_warmup) {
            frame_samples.push_back(std::chrono::duration<f64, std::milli>(
                                        std::chrono::steady_clock::now() - frame_begin)
                                        .count());
        }
        if (f >= opts.frames / 2u) {
            gpu_ms_sum += last_frame.gpu_ms;
            ++gpu_ms_count;
        }
    }

    player_detail::HeadlessRunSummary summary{
        .ok = true,
        .scene = path_to_utf8(scene_path),
        .frames = opts.frames,
        .width = opts.width,
        .height = opts.height,
        .physics_state_hash = last_physics_hash,
        .validation_errors = last_frame.validation_errors,
        .total_gpu_ms = last_frame.gpu_ms,
        .avg_gpu_ms = gpu_ms_count > 0 ? gpu_ms_sum / gpu_ms_count : 0.0,
    };
    summary.frame_ms = ai_bridge::compute_frame_time_stats(frame_samples);
    if (summary.frame_ms.frames_sampled > 0) {
        summary.hitch_percent = 100.0 * summary.frame_ms.hitch_count / summary.frame_ms.frames_sampled;
    }

    if (!opts.out_dir.empty()) {
        const std::filesystem::path out_dir = path_from_utf8(opts.out_dir);
        std::error_code dir_ec;
        std::filesystem::create_directories(out_dir, dir_ec);
        if (dir_ec) {
            std::cerr << "Error: failed to create output directory '" << opts.out_dir
                      << "': " << dir_ec.message() << '\n';
            runtime.shutdown();
            return 1;
        }

        std::vector<std::string> native_aovs;
        bool want_depth = false;
        bool want_colliders = false;
        for (const auto& aov : opts.aovs) {
            if (aov == "depth") {
                want_depth = true;
            } else if (aov == "physics_colliders") {
                want_colliders = true;
            } else {
                native_aovs.push_back(aov);
            }
        }

        if (!native_aovs.empty()) {
            ai_bridge::AovCaptureRequest req{
                .width = opts.width,
                .height = opts.height,
                .aovs = native_aovs,
                .output_dir = opts.out_dir,
                .frames = 1u,
            };
            auto cap_res = runtime.capture_aov(req);
            if (!cap_res) {
                std::cerr << "Error: AOV capture failed: " << cap_res.error().message << '\n';
                runtime.shutdown();
                return 1;
            }
            for (auto& path : *cap_res) {
                summary.outputs.push_back(std::move(path));
            }
        }

        if (want_depth) {
            auto depth_res =
                capture_depth_aov_png(runtime, opts.width, opts.height, out_dir / "depth.png");
            if (!depth_res) {
                std::cerr << "Error: depth AOV capture failed: " << depth_res.error().message << '\n';
                runtime.shutdown();
                return 1;
            }
            summary.outputs.push_back(std::move(*depth_res));
        }

        if (want_colliders) {
            auto col_res = capture_physics_colliders_png(
                runtime, opts.width, opts.height, out_dir / "physics_colliders.png");
            if (!col_res) {
                std::cerr << "Error: physics_colliders AOV capture failed: "
                          << col_res.error().message << '\n';
                runtime.shutdown();
                return 1;
            }
            summary.outputs.push_back(std::move(*col_res));
        }

        auto prof_res = runtime.profile_frame(1u);
        if (!prof_res) {
            std::cerr << "Error: profile_frame failed: " << prof_res.error().message << '\n';
            runtime.shutdown();
            return 1;
        }
        summary.validation_errors = prof_res->validation_errors;
        summary.total_gpu_ms = prof_res->total_gpu_ms;

        auto rep_res = write_frame_report_json(*prof_res, out_dir / "frame_report.json");
        if (!rep_res) {
            std::cerr << "Error: writing frame_report.json failed: "
                      << rep_res.error().message << '\n';
            runtime.shutdown();
            return 1;
        }
        summary.frame_report = std::move(*rep_res);
    }

    if (const auto* dev = runtime.rhi_device()) {
        summary.validation_errors = dev->validation_error_count();
        summary.validation_layer_active = dev->validation_layer_active();
    }
    const runtime::GraphicsStatus graphics = runtime.graphics_status();
    summary.adapter = graphics.adapter;
    summary.quality = runtime::to_string(graphics.quality);
    summary.gi = graphics.gi;
    summary.render_width = graphics.render_width;
    summary.render_height = graphics.render_height;
    summary.shader_permutations = asset::shader_permutation_stats().total;
    runtime.shutdown();

    std::string summary_json;
    if (!glz::write_json(summary, summary_json)) {
        std::cout << summary_json << '\n';
    }
    return summary.validation_errors == 0u ? 0 : 2;
}

int run_mcp_server(const PlayerOptions& opts) {
    runtime::EngineRuntime runtime;
    const auto cfg = make_runtime_config(opts, true, nullptr, opts.width, opts.height);
    if (auto r = runtime.initialize(cfg); !r) {
        std::cerr << "Error: failed to initialize EngineRuntime for MCP mode: "
                  << r.error().message << '\n';
        return 1;
    }

    apply_start_quality(opts, nullptr, runtime, false);

    const std::filesystem::path scene_path = resolve_repo_or_existing_path(opts.scene_path);
    std::error_code ec;
    if (std::filesystem::is_regular_file(scene_path, ec) && !ec) {
        if (auto r = runtime.load_scene_file(scene_path); !r) {
            yr::log_warn("Initial scene load skipped in MCP mode: " + describe(r.error()));
        }
    }

    ai_bridge::run_mcp_stdio_loop(runtime.mcp_registry(), std::cin, std::cout);
    runtime.shutdown();
    return 0;
}

} // namespace

int run_player_app(const PlayerOptions& options) {
    // External project: shaders/, sdk/ and schemas/ are looked up from the cwd upward, so when
    // the cwd is outside the engine (and not an already-anchored package) run from engine_root.
    if (!options.engine_root.empty()) {
        std::error_code ec;
        bool has_shaders = false;
        for (auto dir = std::filesystem::current_path(ec); !ec && !dir.empty() && !has_shaders;) {
            has_shaders = std::filesystem::is_directory(dir / "shaders", ec);
            const auto parent = dir.parent_path();
            if (parent == dir) break;
            dir = parent;
        }
        const auto root = path_from_utf8(options.engine_root);
        if (!has_shaders && std::filesystem::is_directory(root / "shaders", ec)) {
            std::filesystem::current_path(root, ec);
        }
    }
    if (options.show_help) {
        print_player_usage();
        return 0;
    }
    if (options.mcp_mode) {
        return run_mcp_server(options);
    }
    // Declared before the runtime inside run_*: the script engine holds raw pointers to it.
    PlayerHostServices host;
    PlayerOptions opts = options;
    if (opts.frontend_ui && opts.project_name.empty()) {
        // Save slots and settings need a per-game folder; a bare --scene run is named after its scene.
        const std::string file = path_to_utf8(path_from_utf8(opts.scene_path).filename());
        opts.project_name = file.substr(0, file.find('.'));
    }
    open_user_store(opts, opts.headless, host);
    apply_video_settings(host, opts); // before the window is created; --width/--height win
    if (opts.headless) {
        return run_headless(opts, host);
    }
    return run_windowed(opts, host);
}

} // namespace yr::player
