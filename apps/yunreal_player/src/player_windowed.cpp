// Windowed game loop of yunreal_player: input pumping, fixed-step simulation, presentation
// (blit, HUD, color filter) and the user display settings (window mode, VSync, FPS cap).
#include "player_app.hpp"

#include "frame_pacer.hpp"
#include "player_flow.hpp"
#include "player_frame_log.hpp"
#include "player_hud.hpp"
#include "player_input.hpp"
#include "player_loading.hpp"
#include "player_pad_driver.hpp"
#include "player_play.hpp"
#include "player_sequence.hpp"
#include "player_settings.hpp"
#include "swapchain_blit.hpp"

#include "yunreal/core/fixed_step.hpp"
#include "yunreal/core/log.hpp"
#include "yunreal/hot_reload/hot_reloader.hpp"
#include "yunreal/core/profile.hpp"
#include "yunreal/editor_overlay/editor_overlay.hpp"
#include "yunreal/platform/window.hpp"
#include "yunreal/runtime/engine_runtime.hpp"
#include "yunreal/script/script_engine.hpp"

#include <algorithm>
#include <chrono>
#include <cstring>
#include <filesystem>
#include <glm/gtc/type_ptr.hpp>
#include <iostream>
#include <memory>
#include <span>
#include <string>
#include <system_error>
#include <vector>

namespace yr::player {

namespace {

constexpr usize kReloadErrorLines = 4;

/// --hot-reload: one line per broken file, until it is fixed.
[[nodiscard]] std::vector<std::string> reload_error_lines(const hot_reload::HotReloader& reloader) {
    std::vector<std::string> lines;
    for (const auto& error : reloader.diagnostics()) {
        if (lines.size() == kReloadErrorLines) break;
        // "material:C:/long/path/a.json" -> "material a.json": the reason has to fit on the line.
        std::string source = error.group.substr(0, error.group.find(':'));
        if (const auto slash = error.group.find_last_of("/\\"); slash != std::string::npos) {
            const std::string file = error.group.substr(slash + 1u);
            if (!error.message.starts_with(file)) source += " " + file;
        }
        lines.push_back("[hot reload] " + source + ": " + error.message);
        std::ranges::replace(lines.back(), '\n', ' ');
        const auto gap = std::ranges::unique(lines.back(), [](char x, char y) { return x == ' ' && y == ' '; });
        lines.back().erase(gap.begin(), gap.end());
    }
    return lines;
}

/// The lines as red HUD text. The edit overlay shows them in its own message area instead, so the
/// caller passes none while that is open.
void show_reload_errors(std::span<const std::string> errors, PlayerHudOverlay& hud, u32 fb_height) {
    const f32 scale = static_cast<f32>(fb_height) / 720.0f;
    std::array<script::ScriptHudCommand, kReloadErrorLines> lines{};
    for (usize i = 0; i < lines.size(); ++i) {
        script::ScriptHudCommand& c = lines[i];
        c.id = "hot_reload_" + std::to_string(i);
        c.remove = i >= errors.size();
        if (c.remove) continue;
        c.text = errors[i];
        c.x = 16.0f * scale;
        c.y = (560.0f + 22.0f * static_cast<f32>(i)) * scale;
        c.size = 16.0f * scale;
        c.color = {1.0f, 0.35f, 0.3f, 1.0f};
    }
    hud.apply_commands(lines);
}

} // namespace

namespace {

constexpr i32 kKeyEscape = 27; // SDLK_ESCAPE

[[nodiscard]] i64 steady_now_ns() {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

/// Real and injected (--bg-input) input -> action system + script key/mouse state.
class InputPump {
public:
    /// Returns true when the player should quit (window close, Escape). `escape_exits` false: a
    /// frontend owns Escape (pause / back).
    [[nodiscard]] bool pump(platform::IWindow& window, runtime::EngineRuntime& runtime, PlayerHostServices& host,
                            bool escape_exits) {
        bool quit = false;
        window.poll_events(events_);
        f32 wheel_x = 0.0f; // notches accumulated this frame (real + injected)
        f32 wheel_y = 0.0f;
        f32 mouse_dx = 0.0f; // relative motion accumulated this frame (consumed by step_update)
        f32 mouse_dy = 0.0f;
        for (const auto& ev : events_) {
            if (ev.type == platform::EventType::FocusLost) focused_ = false;
            if (ev.type == platform::EventType::FocusGained) focused_ = true;
            const bool escape_quit = escape_exits && ev.type == platform::EventType::KeyDown &&
                                     ev.key_code == kKeyEscape && escape_quits(runtime, host); // before the event can end a rebind
            host.input.handle_event(ev);
            if (ev.type == platform::EventType::MouseMove) {
                real_x_ = ev.mouse_x;
                real_y_ = ev.mouse_y;
                mouse_dx += ev.mouse_dx;
                mouse_dy += ev.mouse_dy;
            } else if (ev.type == platform::EventType::MouseButtonDown ||
                       ev.type == platform::EventType::MouseButtonUp) {
                real_x_ = ev.mouse_x;
                real_y_ = ev.mouse_y;
                // SDL: 1 left, 2 middle, 3 right -> script bits 1 left, 2 right, 4 middle.
                const u32 bit = ev.key_code == 1   ? platform::kInjectedButtonLeft
                                : ev.key_code == 3 ? platform::kInjectedButtonRight
                                : ev.key_code == 2 ? platform::kInjectedButtonMiddle
                                                   : 0u;
                if (ev.type == platform::EventType::MouseButtonDown) real_buttons_ |= bit;
                else real_buttons_ &= ~bit;
            } else if (ev.type == platform::EventType::MouseWheel) {
                wheel_x += ev.wheel_x;
                wheel_y += ev.wheel_y;
            }
            if (ev.type == platform::EventType::Quit || escape_quit) {
                quit = true;
            } else if (ev.type == platform::EventType::KeyDown && !ev.key_name.empty() &&
                       std::ranges::find(pressed_keys_, ev.key_name) == pressed_keys_.end()) {
                pressed_keys_.push_back(ev.key_name);
            } else if (ev.type == platform::EventType::KeyUp) {
                std::erase(pressed_keys_, ev.key_name);
            }
        }
        // Keys posted by another process (scripts/bg_input.ps1) behave like real key events.
        platform::InjectedInput injected;
        window.poll_injected_input(injected);
        replayer_.push(std::move(injected));
        replayer_.step(injected_frame_);
        // Releases are applied one frame late: a tap that is pressed and released between two
        // polls (slow frame) must still be visible to scripts for one frame.
        for (const auto& name : deferred_releases_) {
            std::erase(pressed_keys_, name);
        }
        deferred_releases_.clear();
        for (const auto& injected_event : injected_frame_) {
            if (injected_event.kind == platform::InjectedEvent::Kind::Mouse) {
                wheel_x += injected_event.mouse.wheel_x;
                wheel_y += injected_event.mouse.wheel_y;
            }
            if (injected_event.kind != platform::InjectedEvent::Kind::Key) continue;
            const auto& k = injected_event.key;
            const std::string name = platform::injected_key_name(k.vk);
            if (name.empty()) continue;
            const bool escape_quit = escape_exits && k.down && name == "escape" && escape_quits(runtime, host);
            feed_injected_key(host, name, k.down);
            if (escape_quit) {
                quit = true;
            } else if (k.down) {
                if (std::ranges::find(pressed_keys_, name) == pressed_keys_.end()) {
                    pressed_keys_.push_back(name);
                }
                std::erase(deferred_releases_, name); // pressed again before the release applied
            } else {
                deferred_releases_.push_back(name);
            }
        }
        const bool injected_mouse = replayer_.mouse_driven();
        const auto& im = replayer_.mouse();
        // Item 194: the interaction layer sees every frame's buttons / motion (latched until a
        // fixed step runs); while it drags a door / drawer / valve the camera script gets no motion.
        latch_.push(injected_mouse ? im.buttons : real_buttons_, mouse_dx, mouse_dy, wheel_y);
        const bool captured = runtime.interaction_captures_mouse();
        if (auto* scripts = runtime.script_engine(); scripts != nullptr && !quit && runtime.sequence_blocks_input()) {
            scripts->set_pressed_keys({}); // item 239: raw keys and mouse look are off in a cutscene too
            scripts->set_mouse_state({.x = real_x_, .y = real_y_});
        } else if (scripts != nullptr && !quit) {
            scripts->set_pressed_keys(pressed_keys_);
            scripts->set_mouse_state({
                .x = injected_mouse ? im.x : real_x_,
                .y = injected_mouse ? im.y : real_y_,
                .buttons = injected_mouse ? im.buttons : real_buttons_,
                .wheel_x = wheel_x,
                .wheel_y = wheel_y,
                .dx = captured ? 0.0f : mouse_dx,
                .dy = captured ? 0.0f : mouse_dy,
            });
        }
        return quit;
    }

    /// Mouse input since the last frame that ran fixed steps, for EngineRuntime::set_interaction_input.
    [[nodiscard]] runtime::InteractionInput take_interaction_input() noexcept {
        const LatchedInput li = latch_.consume(0, 1);
        return {.grab_held = (li.held & platform::kInjectedButtonLeft) != 0,
                .grab_pressed = (li.pressed & platform::kInjectedButtonLeft) != 0,
                .throw_pressed = (li.pressed & platform::kInjectedButtonRight) != 0,
                .drag_dx = li.dx,
                .drag_dy = li.dy};
    }

    /// Events of the last pump().
    [[nodiscard]] std::span<const platform::Event> events() const noexcept { return events_; }
    [[nodiscard]] bool window_focused() const noexcept { return focused_; }

private:
    bool focused_ = true;
    InputLatch latch_;
    std::vector<platform::Event> events_;
    std::vector<std::string> pressed_keys_; // fed to scripts as ctx.isKeyDown()
    std::vector<std::string> deferred_releases_;
    // Pointer for ctx.getMouse(): real SDL events, replaced by the injected mouse while an
    // injected gesture is active (same ownership rule as the editor, see InjectedReplayer).
    platform::InjectedReplayer replayer_;
    std::vector<platform::InjectedEvent> injected_frame_;
    f32 real_x_ = 0.0f;
    f32 real_y_ = 0.0f;
    u32 real_buttons_ = 0;
};

[[nodiscard]] HudOptions hud_options_of(const PlayerSettings& s) {
    return {.ui_scale = s.ui_scale,
            .subtitles = s.subtitles,
            .subtitle_size = s.subtitle_size,
            .subtitle_background_opacity = s.subtitle_background_opacity};
}

/// Blit + HUD (+ optional G1-b frontend UI + optional G2-a live edit/debug overlay) into the frame
/// target, color filter onto the backbuffer, present.
void present_frame(rhi::IRhiDevice& device,
                   runtime::EngineRuntime& runtime,
                   SwapchainBlitter& blitter,
                   PlayerHudOverlay& hud,
                   u32 fb_w,
                   u32 fb_h,
                   FlowSession* frontend = nullptr,
                   editor_overlay::EditorOverlay* edit_overlay = nullptr,
                   f32 frame_dt = 1.0f / 60.0f,
                   std::vector<std::string> alerts = {}) {
    auto bb_res = device.begin_swapchain_frame();
    if (!bb_res) {
        yr::log_warn("Swapchain acquire failed: " + bb_res.error().message);
        return;
    }
    auto target = blitter.frame_target(device, *bb_res, fb_w, fb_h, runtime.ui_fx_active());
    if (!target) {
        yr::log_warn("Color filter target unavailable: " + target.error().message);
        blitter.set_color_filter(std::nullopt);
        target = *bb_res;
    }
    if (auto r = blitter.blit(device, runtime.last_lit_texture(), *target, fb_w, fb_h); !r) {
        yr::log_error("Swapchain blit failed: " + r.error().message);
    }
    hud.set_camera(runtime.camera_view());
    {
        // Item 195: reticle from the interaction layer (hover / grab of the last sim step).
        const runtime::InteractionInfo info = runtime.interaction_info(false);
        using Icon = PlayerHudOverlay::HandIcon;
        hud.set_hand_icon(info.interactor.empty() ? Icon::None
                          : !info.grabbed.empty()  ? Icon::Grab
                          : !info.hovered.empty()  ? Icon::Open
                                                   : Icon::Dot);
        hud.set_center_dot(frontend == nullptr && runtime.camera_comfort().reticle); // the frontend HUD has its own
    }
    const auto draw_ui = [&]() -> Result<void> {
        if (auto r = hud.render(device, *target, blitter.target_format(), fb_w, fb_h); !r) {
            yr::log_warn("HUD render failed: " + r.error().message);
        }
        if (frontend != nullptr) {
            if (auto r = frontend->render(device, *target, blitter.target_format(), fb_w, fb_h); !r) {
                yr::log_warn("Frontend UI render failed: " + r.error().message);
            }
        }
        return {};
    };
    if (auto r = runtime.draw_ui_layer(*target, true, draw_ui); !r) { // Phase I-4 (off = draw_ui only)
        yr::log_warn("UI effects failed: " + r.error().message);
    }
    if (edit_overlay != nullptr && edit_overlay->is_enabled()) {
        const runtime::CameraView cv = runtime.camera_view();
        editor_overlay::GizmoCamera gcam{};
        if (cv.valid) {
            std::memcpy(glm::value_ptr(gcam.view_proj), cv.view_proj.data(), sizeof(cv.view_proj));
            gcam.position = {cv.position[0], cv.position[1], cv.position[2]};
            gcam.width = fb_w;
            gcam.height = fb_h;
            gcam.valid = true;
        }
        const u64 ts_ms = static_cast<u64>(steady_now_ns() / 1'000'000ll);
        editor_overlay::OverlayRenderParams op{};
        op.world = &runtime.world();
        op.prefabs = &runtime.prefab_registry();
        op.commands = &runtime.edit_commands();
        op.physics_world = runtime.physics_world();
        op.navmesh = runtime.navmesh();
        op.ensure_subsystem_inspector = [&runtime]() { return runtime.ensure_subsystem_inspector(); };
        op.camera_splash = [&runtime](std::string_view kind, f32 intensity) {
            if (auto r = runtime.splash_camera(kind, intensity); !r) yr::log_warn(r.error().message);
        };
        op.camera = gcam;
        op.color_target = *target;
        op.color_format = blitter.target_format();
        op.depth_target = runtime.aov_texture("depth");
        op.width = fb_w;
        op.height = fb_h;
        op.dt = frame_dt;
        op.timestamp_ms = ts_ms;
        op.alerts = std::move(alerts);
        if (auto r = edit_overlay->render(device, op); !r) {
            yr::log_warn("Edit overlay render failed: " + r.error().message);
        }
    }
    if (auto r = blitter.resolve(device, *bb_res, fb_w, fb_h); !r) {
        yr::log_warn("Color filter pass failed: " + r.error().message);
    }
    if (auto r = device.present_swapchain(); !r) {
        yr::log_warn("Swapchain present failed: " + r.error().message);
    }
}

} // namespace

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
        .title = "YunReal - " + scene_name + (opts.frontend_ui ? "" : "  |  WASD/Arrows move, Esc quits"),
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
        std::cerr << "Error: failed to initialize windowed EngineRuntime: " << r.error().message << '\n';
        return 1;
    }

    apply_start_quality(opts, &host, runtime, true);
    attach_host_services(host, runtime, opts.fixed_dt); // before onInit runs
    if (auto r = runtime.load_scene_file(scene_path); !r) {
        std::cerr << "Error: failed to load scene '" << opts.scene_path << "': " << describe(r.error()) << '\n';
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
        std::cerr << "Error: failed to initialize swapchain blitter: " << r.error().message << '\n';
        runtime.shutdown();
        return 1;
    }

    // HUD overlay is optional: a failure (e.g. missing imgui shader) only disables it.
    PlayerHudOverlay hud;
    if (auto r = hud.initialize(*device); !r) {
        yr::log_warn("HUD overlay disabled: " + r.error().message);
    }

    (void)sync_host_settings(host, runtime);
    apply_display_settings(host.settings, nullptr, *window, *device, blitter);
    hud.set_options(hud_options_of(host.settings));
    PlayerSettings applied = host.settings;

    // Scene models load on worker threads behind a progress bar (the simulation waits).
    const bool loaded = run_loading_screen(*window, runtime, host, hud, [&] {
        const UVec2 fb = window->framebuffer_size();
        if (fb.x > 0u && fb.y > 0u) {
            present_frame(*device, runtime, blitter, hud, fb.x, fb.y);
        } else {
            platform::precise_sleep(16'000'000); // minimized: no vsync pacing, don't spin
        }
    }, opts.prewarm);

    int exit_code = 0;
    const auto fail = [&](const char* what, const Error& e) {
        std::cerr << "Error: " << what << ": " << describe(e) << '\n';
        exit_code = 1; // fall through to the normal teardown
    };
    std::unique_ptr<PlaySession> play; // item 234: only with --play
    // Item 235 / Phase G1.5: frontend screens (default off = no cost, no pixel). It starts `play` itself
    // when a game begins; without it the script runs from the first frame.
    std::unique_ptr<FlowSession> frontend;
    if (loaded && opts.frontend_ui) {
        auto created = FlowSession::create({.opts = opts, .services = host, .runtime = runtime, .window = *window,
                                            .hud = hud, .play = play}, fb_w, fb_h);
        if (created) frontend = std::move(*created);
        else fail("--frontend-ui", created.error());
    } else if (loaded && !opts.play_script.empty()) {
        auto created = PlaySession::create(opts, host, runtime);
        if (created) play = std::move(*created);
        else fail("--play", created.error());
    }
    std::unique_ptr<PadDriver> driver; // --virtual-pad
    if (loaded && exit_code == 0 && !opts.virtual_pad.empty()) {
        PadDriver::Host dh{.script_state = [&play]() -> Result<std::string> {
            return play ? play->state_json() : Result<std::string>(std::string("{}"));
        }};
        if (frontend) {
            dh.screen = [&frontend] { return frontend->screen(); };
            dh.audio = [&frontend] { return frontend->audio_state(); };
            dh.focus = [&frontend](bool focused) { frontend->set_focus(focused); };
            dh.click = [&frontend](f32 x, f32 y) { frontend->click(x, y); };
            dh.draw_ui = [&frontend](rhi::IRhiDevice& d, rhi::TextureHandle t, u32 w, u32 h) {
                return frontend->render_capture(d, t, w, h);
            };
        }
        auto created = PadDriver::create(opts.virtual_pad, runtime, host.input, std::move(dh));
        if (created) driver = std::move(*created);
        else fail("--virtual-pad", created.error());
    }

    InputPump input;
    SequenceOverlay sequence_overlay;
    // Phase G2-a: light in-game edit/debug overlay (default off: zero GPU/CPU cost; F1 toggles).
    editor_overlay::EditorOverlay edit_overlay;
    if (opts.edit_overlay) {
        edit_overlay.set_enabled(true);
    }
    bool quit_requested = !loaded || exit_code != 0;
    FixedStepClock clock(FixedStepConfig{.fixed_dt = opts.fixed_dt, .max_steps = 8u, .max_frame_dt = 0.1f});
    runtime.set_render_interpolation(opts.interpolate);
    i64 frame_deadline = 0;
    auto prev_time = std::chrono::steady_clock::now();
    FrameLog frame_log; // Phase B2: YR_FRAME_LOG=<csv>
    // Phase B2: a hot-reload poll stats every watched file on this thread (~0.5 ms on path D);
    // four polls a second still pick up an edit at once.
    constexpr auto kHotReloadPollInterval = std::chrono::milliseconds(250);
    auto next_hot_reload_poll = prev_time;

    while (!window->should_close() && !quit_requested && !frame_log.done()) {
        // FPS cap: wait before polling input, so the frame starts with the freshest input.
        const FramePace pace = pace_frame(host.settings.max_fps, steady_now_ns(), frame_deadline);
        frame_deadline = pace.next_deadline_ns;
        platform::precise_sleep(static_cast<u64>(pace.sleep_ns));
        frame_log.begin_frame();
        const u64 pso_before = device->pipeline_create_counters().created;

        if (input.pump(*window, runtime, host, frontend == nullptr)) {
            window->set_relative_mouse_mode(false); // ESC/quit must never leave the cursor locked
            break;
        }
        if (window->should_close()) {
            break;
        }

        if (frontend) frontend->handle_events(input.events());
        for (const auto& ev : input.events()) {
            if (ev.type == platform::EventType::KeyDown && ev.key_name == "f1") {
                edit_overlay.toggle_enabled();
                if (edit_overlay.is_enabled()) {
                    window->set_relative_mouse_mode(false);
                }
                continue;
            }
            if (edit_overlay.is_enabled()) {
                (void)edit_overlay.handle_event(ev, &runtime.edit_commands());
            }
        }

        const UVec2 cur_fb = window->framebuffer_size();
        if (cur_fb.x == 0u || cur_fb.y == 0u) { // minimized: skip sim and rendering until restored
            platform::precise_sleep(16'000'000);
            prev_time = std::chrono::steady_clock::now();
            continue;
        }
        if (cur_fb.x != fb_w || cur_fb.y != fb_h) {
            fb_w = cur_fb.x;
            fb_h = cur_fb.y;
            if (auto r = runtime.resize(fb_w, fb_h); !r) {
                yr::log_warn("Resize failed: " + r.error().message);
            }
            if (frontend) frontend->resize(fb_w, fb_h);
        }

        frame_log.mark(FrameLog::Input);
        const auto now = std::chrono::steady_clock::now();
        const f32 frame_dt = std::clamp(std::chrono::duration<f32>(now - prev_time).count(), 0.0f, 0.1f);
        prev_time = now;
        // ctx.setTimeScale: sim time advances by frame_dt * scale; at 0 only scripts tick
        // (photo-mode free camera) with the real frame time.
        f32 time_scale = runtime.time_scale();
        if (frontend) {
            frontend->update(frame_dt);
            if (frontend->simulation_paused()) time_scale = 0.0f;
            quit_requested = quit_requested || frontend->quit_requested();
        }
        if (driver == nullptr && (play || frontend)) { // mouse look: the script reads it as an action
            const bool lock = !edit_overlay.is_enabled() && input.window_focused() &&
                              (frontend ? frontend->wants_cursor_lock() : play != nullptr);
            if (lock != window->relative_mouse_mode()) window->set_relative_mouse_mode(lock);
        }
        // Item 194: FixedStepClock (60 Hz, <= 8 steps, backlog dropped) + render alpha.
        const u32 steps = clock.advance(frame_dt, time_scale);
        if (time_scale <= 0.0f) {
            if (driver) driver->tick(frame_dt);
            if (auto r = step_paused_frame(host, runtime, frame_dt, opts.fixed_dt); !r) {
                yr::log_error("Paused step failed: " + r.error().message);
                quit_requested = true;
            }
            if (runtime.script_engine() == nullptr) host.input.end_step(); // else the script step did it
        }

        YR_PROFILE_ZONE(zone_sim, "simulation");
        if (steps > 0u) {
            const runtime::InteractionInput hands = input.take_interaction_input(); // consumed even while blocked
            runtime.set_interaction_input(runtime.sequence_blocks_input() ? runtime::InteractionInput{} : hands, steps);
        }
        if (const std::string hold = runtime.fx_hold_action(); !hold.empty()) { // Phase I-4 charge effect
            runtime.set_fx_hold(host.input.hold_progress(hold));
        }
        for (u32 s = 0; s < steps; ++s) {
            if (driver) driver->tick(opts.fixed_dt);
            step_sequence_input(runtime, host.input); // item 239
            if (play) play->step(opts.fixed_dt); // reads this step's input before end_step consumes it
            if (auto r = runtime.step_simulation(1u, opts.fixed_dt, opts.seed); !r) {
                yr::log_error("Simulation step failed: " + r.error().message);
                quit_requested = true;
                break;
            }
            if (runtime.script_engine() == nullptr) host.input.end_step();
            if (runtime.time_scale() <= 0.0f) {
                clock.reset(); // paused by a script: drop the remaining backlog
                break;
            }
        }
        runtime.set_render_alpha(clock.alpha());
        if (auto* scripts = runtime.script_engine()) {
            if (const auto lock = scripts->take_mouse_lock_request()) {
                window->set_relative_mouse_mode(*lock);
            }
            hud.apply_commands(scripts->take_hud_commands());
            (void)hud.apply_ui_commands(scripts->take_ui_commands());
            if (const auto rumble = scripts->take_rumble_request()) {
                window->rumble(rumble->low_freq, rumble->high_freq, rumble->duration_ms);
            }
            quit_requested = quit_requested || scripts->quit_requested(); // ctx.quit()
        }
        if (play) hud.apply_commands(play->take_hud_commands(fb_h));
        std::vector<std::string> reload_errors;
        if (const auto* reloader = runtime.hot_reloader()) {
            reload_errors = reload_error_lines(*reloader);
            show_reload_errors(edit_overlay.is_enabled() ? std::span<const std::string>{} : reload_errors, hud, fb_h);
        }
        if (frontend) frontend->after_steps(); // the script may have ended the game: drops its session and HUD
        sequence_overlay.update(runtime, hud, frontend ? frontend->locale() : std::string("ko")); // item 239
        quit_requested = quit_requested || (driver && driver->quit_requested());
        if (sync_host_settings(host, runtime)) {
            apply_display_settings(host.settings, &applied, *window, *device, blitter);
            applied = host.settings;
            hud.set_options(hud_options_of(host.settings));
        }
        // absolute(): HUD images need a directory even when --scene was a bare file name.
        std::error_code scene_ec;
        hud.update({.dt = frame_dt,
                    .scene_dir = std::filesystem::absolute(runtime.active_scene_path(), scene_ec).parent_path()});
        zone_sim.end();
        frame_log.mark(FrameLog::Simulation);
        if (quit_requested) {
            break;
        }

        if (const auto poll_now = std::chrono::steady_clock::now(); poll_now >= next_hot_reload_poll) {
            YR_PROFILE_SCOPE("poll_hot_reload");
            next_hot_reload_poll = poll_now + kHotReloadPollInterval;
            if (auto r = runtime.poll_hot_reload(); !r) {
                yr::log_warn("Hot reload poll warning: " + r.error().message);
            }
        }
        frame_log.mark(FrameLog::HotReload);

        if (auto shot = process_screenshot_request(runtime, opts.project_name, &hud, fb_h); shot) {
            if (*shot) {
                yr::log_info("Screenshot saved: " + shot->value().filename().string());
            } else {
                yr::log_warn("Screenshot failed: " + describe(shot->error()));
            }
        }
        // The overlay depth-tests its lines against the frame's depth: the sizes must match.
        runtime.set_render_scaling_allowed(!edit_overlay.is_enabled());
        runtime.set_camera_frame_time(frame_dt * time_scale, frame_dt); // Phase K
        if (auto r = runtime.render_frame(); !r) {
            yr::log_error("Render frame failed: " + r.error().message);
            break;
        }
        frame_log.mark(FrameLog::Render);
        if (driver) driver->capture_pending(hud, fb_h);
        {
            YR_PROFILE_SCOPE("present_frame");
            present_frame(*device, runtime, blitter, hud, fb_w, fb_h, frontend.get(),
                          edit_overlay.is_enabled() ? &edit_overlay : nullptr, frame_dt, std::move(reload_errors));
        }
        frame_log.mark(FrameLog::Present);
        frame_log.end_frame(static_cast<u32>(device->pipeline_create_counters().created - pso_before));
    }

    driver.reset();
    play.reset();
    window->set_relative_mouse_mode(false);
    device->wait_idle();
    edit_overlay.shutdown(device);
    if (frontend) frontend->shutdown(*device);
    hud.destroy(*device);
    blitter.destroy(*device);
    runtime.shutdown();
    window.reset();
    return exit_code;
}

} // namespace yr::player
