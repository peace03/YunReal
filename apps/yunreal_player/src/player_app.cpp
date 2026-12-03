#include "player_app.hpp"

#include "player_aov_extras.hpp"
#include "player_hud.hpp"
#include "player_input.hpp"
#include "swapchain_blit.hpp"
#include "yunreal/script/script_engine.hpp"
#include "yunreal/ai_bridge/mcp_server.hpp"
#include "yunreal/core/log.hpp"
#include "yunreal/platform/window.hpp"
#include "yunreal/runtime/engine_runtime.hpp"

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <glaze/glaze.hpp>
#include <iostream>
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
    f64 total_gpu_ms = 0.0;
    /// Mean per-frame GPU time over the second half of the run (steady state, frames in flight).
    f64 avg_gpu_ms = 0.0;
    std::vector<std::string> outputs;
    std::string frame_report;
};

} // namespace player_detail

namespace {

constexpr i32 kKeyEscape = 27; // SDLK_ESCAPE

[[nodiscard]] bool has_aov(const std::vector<std::string>& aovs, std::string_view name) noexcept {
    return std::find(aovs.begin(), aovs.end(), name) != aovs.end();
}

[[nodiscard]] runtime::RuntimeConfig make_runtime_config(const PlayerOptions& opts,
                                                         bool headless,
                                                         platform::IWindow* window,
                                                         u32 width,
                                                         u32 height) {
    const std::filesystem::path ts_sdk = discover_ts_sdk_dir();
    if (ts_sdk.empty()) {
        yr::log_warn("TypeScript SDK (sdk/ts/node_modules) not found; running with scripts disabled.");
    }
    runtime::RuntimeConfig cfg{};
    cfg.headless = headless;
    cfg.enable_validation = opts.enable_validation;
    cfg.enable_gpu_timestamps = true;
    cfg.enable_rhi = true;
    cfg.enable_physics = true;
    cfg.enable_audio = true;
    cfg.enable_animation = true;
    cfg.enable_scripts = !ts_sdk.empty();
    cfg.enable_meshlets = has_aov(opts.aovs, "meshlet_id") || has_aov(opts.aovs, "overdraw");
    cfg.enable_rt_gi = opts.enable_rt_gi || has_aov(opts.aovs, "gi_irradiance");
    cfg.rt_gi_half_res = opts.rt_gi_half_res;
    cfg.enable_particles = true;
    cfg.enable_hot_reload = !headless;
    cfg.width = width;
    cfg.height = height;
    cfg.fixed_dt = opts.fixed_dt;
    cfg.seed = opts.seed;
    cfg.ts_sdk_dir = ts_sdk;
    cfg.window = window;
    return cfg;
}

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
    for (u32 f = 0; f < opts.frames; ++f) {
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
    }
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

int run_windowed(const PlayerOptions& opts, PlayerHostServices& host) {
    const std::filesystem::path scene_path = resolve_repo_or_existing_path(opts.scene_path);
    std::error_code ec;
    if (!std::filesystem::is_regular_file(scene_path, ec) || ec) {
        std::cerr << "Error: scene file not found: " << opts.scene_path << '\n';
        return 1;
    }

    // "arena.yun.scene.json" -> "YunReal - arena  |  WASD/Arrows move, Esc quits"
    std::string scene_name = path_to_utf8(scene_path.filename());
    scene_name = scene_name.substr(0, scene_name.find('.'));
    auto win_res = platform::create_window({
        .title = "YunReal - " + scene_name + "  |  WASD/Arrows move, Esc quits",
        .width = opts.width,
        .height = opts.height,
        .headless = false,
        .resizable = true,
        .hidpi = true,
        .accept_injected_input = opts.bg_input,
    });
    if (!win_res) {
        std::cerr << "Error: failed to create SDL3 window: " << win_res.error().message << '\n';
        return 1;
    }
    std::unique_ptr<platform::IWindow> window = std::move(*win_res);

    const UVec2 init_fb = window->framebuffer_size();
    u32 fb_w = (std::max)(1u, init_fb.x);
    u32 fb_h = (std::max)(1u, init_fb.y);

    runtime::EngineRuntime runtime;
    const auto cfg = make_runtime_config(opts, false, window.get(), fb_w, fb_h);
    if (auto r = runtime.initialize(cfg); !r) {
        std::cerr << "Error: failed to initialize windowed EngineRuntime: "
                  << r.error().message << '\n';
        return 1;
    }

    attach_host_services(host, runtime, opts.fixed_dt); // before onInit runs
    if (auto r = runtime.load_scene_file(scene_path); !r) {
        std::cerr << "Error: failed to load scene '" << opts.scene_path
                  << "': " << describe(r.error()) << '\n';
        runtime.shutdown();
        return 1;
    }

    SwapchainBlitter blitter;
    rhi::IRhiDevice* device = runtime.rhi_device();
    if (!device) {
        std::cerr << "Error: windowed EngineRuntime has no RHI device.\n";
        runtime.shutdown();
        return 1;
    }
    if (auto r = blitter.initialize(*device); !r) {
        std::cerr << "Error: failed to initialize swapchain blitter: "
                  << r.error().message << '\n';
        runtime.shutdown();
        return 1;
    }

    // HUD overlay is optional: a failure (e.g. missing imgui shader) only disables it.
    PlayerHudOverlay hud;
    if (auto r = hud.initialize(*device); !r) {
        yr::log_warn("HUD overlay disabled: " + r.error().message);
    }

    std::vector<platform::Event> events;
    std::vector<std::string> pressed_keys; // fed to scripts as ctx.isKeyDown()
    std::vector<std::string> deferred_key_releases;
    // Pointer for ctx.getMouse(): real SDL events, replaced by the injected mouse while an
    // injected gesture is active (same ownership rule as the editor, see InjectedReplayer).
    platform::InjectedReplayer injected_replayer;
    std::vector<platform::InjectedEvent> injected_frame;
    f32 real_mouse_x = 0.0f;
    f32 real_mouse_y = 0.0f;
    u32 real_mouse_buttons = 0;
    bool quit_requested = false;
    f32 accumulator = 0.0f;
    auto prev_time = std::chrono::steady_clock::now();

    while (!window->should_close() && !quit_requested) {
        window->poll_events(events);
        f32 wheel_x = 0.0f; // notches accumulated this frame (real + injected)
        f32 wheel_y = 0.0f;
        f32 mouse_dx = 0.0f; // relative motion accumulated this frame (consumed by step_update)
        f32 mouse_dy = 0.0f;
        for (const auto& ev : events) {
            const bool escape_quit = ev.type == platform::EventType::KeyDown && ev.key_code == kKeyEscape &&
                                     escape_quits(runtime, host); // before the event can end a rebind
            host.input.handle_event(ev);
            if (ev.type == platform::EventType::MouseMove) {
                real_mouse_x = ev.mouse_x;
                real_mouse_y = ev.mouse_y;
                mouse_dx += ev.mouse_dx;
                mouse_dy += ev.mouse_dy;
            } else if (ev.type == platform::EventType::MouseButtonDown ||
                       ev.type == platform::EventType::MouseButtonUp) {
                real_mouse_x = ev.mouse_x;
                real_mouse_y = ev.mouse_y;
                // SDL: 1 left, 2 middle, 3 right -> script bits 1 left, 2 right, 4 middle.
                const u32 bit = ev.key_code == 1 ? platform::kInjectedButtonLeft
                                : ev.key_code == 3 ? platform::kInjectedButtonRight
                                : ev.key_code == 2 ? platform::kInjectedButtonMiddle
                                                   : 0u;
                if (ev.type == platform::EventType::MouseButtonDown) real_mouse_buttons |= bit;
                else real_mouse_buttons &= ~bit;
            } else if (ev.type == platform::EventType::MouseWheel) {
                wheel_x += ev.wheel_x;
                wheel_y += ev.wheel_y;
            }
            if (ev.type == platform::EventType::Quit) {
                quit_requested = true;
            } else if (escape_quit) {
                quit_requested = true;
            } else if (ev.type == platform::EventType::KeyDown && !ev.key_name.empty() &&
                       std::ranges::find(pressed_keys, ev.key_name) == pressed_keys.end()) {
                pressed_keys.push_back(ev.key_name);
            } else if (ev.type == platform::EventType::KeyUp) {
                std::erase(pressed_keys, ev.key_name);
            }
        }
        // Keys posted by another process (scripts/bg_input.ps1) behave like real key events.
        platform::InjectedInput injected;
        window->poll_injected_input(injected);
        injected_replayer.push(std::move(injected));
        injected_replayer.step(injected_frame);
        // Releases are applied one frame late: a tap that is pressed and released between two
        // polls (slow frame) must still be visible to scripts for one frame.
        for (const auto& name : deferred_key_releases) {
            std::erase(pressed_keys, name);
        }
        deferred_key_releases.clear();
        for (const auto& injected_event : injected_frame) {
            if (injected_event.kind == platform::InjectedEvent::Kind::Mouse) {
                wheel_x += injected_event.mouse.wheel_x;
                wheel_y += injected_event.mouse.wheel_y;
            }
            if (injected_event.kind != platform::InjectedEvent::Kind::Key) continue;
            const auto& k = injected_event.key;
            const std::string name = platform::injected_key_name(k.vk);
            if (name.empty()) continue;
            const bool escape_quit = k.down && name == "escape" && escape_quits(runtime, host);
            feed_injected_key(host, name, k.down);
            if (escape_quit) {
                quit_requested = true;
            } else if (k.down) {
                if (std::ranges::find(pressed_keys, name) == pressed_keys.end()) {
                    pressed_keys.push_back(name);
                }
                std::erase(deferred_key_releases, name); // pressed again before the release applied
            } else {
                deferred_key_releases.push_back(name);
            }
        }
        if (quit_requested) {
            window->set_relative_mouse_mode(false); // ESC/quit must never leave the cursor locked
            break;
        }
        if (auto* scripts = runtime.script_engine()) {
            scripts->set_pressed_keys(pressed_keys);
            const bool injected_mouse = injected_replayer.mouse_driven();
            const auto& im = injected_replayer.mouse();
            scripts->set_mouse_state({
                .x = injected_mouse ? im.x : real_mouse_x,
                .y = injected_mouse ? im.y : real_mouse_y,
                .buttons = injected_mouse ? im.buttons : real_mouse_buttons,
                .wheel_x = wheel_x,
                .wheel_y = wheel_y,
                .dx = mouse_dx,
                .dy = mouse_dy,
            });
        }
        if (quit_requested || window->should_close()) {
            break;
        }

        const UVec2 cur_fb = window->framebuffer_size();
        if (cur_fb.x == 0u || cur_fb.y == 0u) {
            prev_time = std::chrono::steady_clock::now();
            continue;
        }
        if (cur_fb.x != fb_w || cur_fb.y != fb_h) {
            fb_w = cur_fb.x;
            fb_h = cur_fb.y;
            if (auto r = runtime.resize(fb_w, fb_h); !r) {
                yr::log_warn("Resize failed: " + r.error().message);
            }
        }

        const auto now = std::chrono::steady_clock::now();
        const f32 frame_dt =
            std::clamp(std::chrono::duration<f32>(now - prev_time).count(), 0.0f, 0.1f);
        prev_time = now;
        // ctx.setTimeScale: sim time advances by frame_dt * scale; at 0 only scripts tick
        // (photo-mode free camera) with the real frame time.
        const f32 time_scale = runtime.time_scale();
        if (time_scale <= 0.0f) {
            accumulator = 0.0f;
            if (auto r = step_paused_frame(host, runtime, frame_dt, opts.fixed_dt); !r) {
                yr::log_error("Paused step failed: " + r.error().message);
                quit_requested = true;
            }
        } else {
            accumulator += frame_dt * time_scale;
        }

        u32 substeps = 0;
        while (accumulator >= opts.fixed_dt && substeps < 8u) {
            if (auto r = runtime.step_simulation(1u, opts.fixed_dt, opts.seed); !r) {
                yr::log_error("Simulation step failed: " + r.error().message);
                quit_requested = true;
                break;
            }
            accumulator -= opts.fixed_dt;
            ++substeps;
            if (runtime.time_scale() <= 0.0f) {
                accumulator = 0.0f; // paused by a script: drop the remaining backlog
                break;
            }
        }
        if (substeps == 8u) {
            accumulator = 0.0f; // drop backlog instead of growing it forever (spiral of death)
        }
        if (auto* scripts = runtime.script_engine()) {
            if (const auto lock = scripts->take_mouse_lock_request()) {
                window->set_relative_mouse_mode(*lock);
            }
            const auto hud_cmds = scripts->take_hud_commands();
            hud.apply_commands(hud_cmds);
            if (const auto rumble = scripts->take_rumble_request()) {
                window->rumble(rumble->low_freq, rumble->high_freq, rumble->duration_ms);
            }
            quit_requested = quit_requested || scripts->quit_requested(); // ctx.quit()
        }
        sync_host_settings(host, runtime);
        if (quit_requested) {
            break;
        }

        if (auto r = runtime.poll_hot_reload(); !r) {
            yr::log_warn("Hot reload poll warning: " + r.error().message);
        }

        if (auto shot = process_screenshot_request(runtime, opts.project_name, &hud, fb_h); shot) {
            if (*shot) {
                yr::log_info("Screenshot saved: " + shot->value().filename().string());
            } else {
                yr::log_warn("Screenshot failed: " + describe(shot->error()));
            }
        }
        if (auto r = runtime.render_frame(); !r) {
            yr::log_error("Render frame failed: " + r.error().message);
            break;
        }

        auto bb_res = device->begin_swapchain_frame();
        if (!bb_res) {
            yr::log_warn("Swapchain acquire failed: " + bb_res.error().message);
            continue;
        }
        if (auto r = blitter.blit(*device, runtime.last_lit_texture(), *bb_res, fb_w, fb_h); !r) {
            yr::log_error("Swapchain blit failed: " + r.error().message);
        }
        if (auto r = hud.render(*device, *bb_res, device->swapchain_format(), fb_w, fb_h); !r) {
            yr::log_warn("HUD render failed: " + r.error().message);
        }
        if (auto r = device->present_swapchain(); !r) {
            yr::log_warn("Swapchain present failed: " + r.error().message);
        }
    }

    window->set_relative_mouse_mode(false);
    device->wait_idle();
    hud.destroy(*device);
    blitter.destroy(*device);
    runtime.shutdown();
    window.reset();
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
    open_user_store(opts, opts.headless, host);
    apply_video_settings(host, opts); // before the window is created; --width/--height win
    if (opts.headless) {
        return run_headless(opts, host);
    }
    return run_windowed(opts, host);
}

} // namespace yr::player
