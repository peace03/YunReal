// Phase G1.5: see player_flow.hpp.
#include "player_flow.hpp"

#include "player_hud.hpp"
#include "player_input.hpp"
#include "player_play.hpp"

#include "yunreal/core/log.hpp"
#include "yunreal/ecs/scene_codec.hpp"
#include "yunreal/ecs/world.hpp"
#include "yunreal/hot_reload/hot_reloader.hpp"
#include "yunreal/runtime/engine_runtime.hpp"
#ifdef YR_RUNTIME_HAS_FLOW_UI
#include "yunreal/flow/game_flow.hpp"
#include "yunreal/ui/rmlui_backend.hpp"
#endif

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <format>
#include <fstream>
#include <optional>
#include <sstream>

namespace yr::player {

#ifdef YR_RUNTIME_HAS_FLOW_UI

namespace {

/// Base input context of a --play script (samples/skyline42/scripts/play.luau defines it).
constexpr std::string_view kPlayContext = "movement";

[[nodiscard]] runtime::QualityPreset quality_of(flow::GraphicsPreset p) {
    switch (p) {
    case flow::GraphicsPreset::Low: return runtime::QualityPreset::Low;
    case flow::GraphicsPreset::Medium: return runtime::QualityPreset::Medium;
    case flow::GraphicsPreset::High: return runtime::QualityPreset::High;
    case flow::GraphicsPreset::Ultra: return runtime::QualityPreset::Ultra;
    }
    return runtime::QualityPreset::High;
}

[[nodiscard]] flow::GraphicsPreset preset_of(runtime::QualityPreset p) {
    switch (p) {
    case runtime::QualityPreset::Low: return flow::GraphicsPreset::Low;
    case runtime::QualityPreset::Medium: return flow::GraphicsPreset::Medium;
    case runtime::QualityPreset::Ultra: return flow::GraphicsPreset::Ultra;
    default: return flow::GraphicsPreset::High;
    }
}

/// Engine defaults are the sample game's texts; an external project shows its own name instead.
[[nodiscard]] ui::StringTable default_strings(const PlayerOptions& opts) {
    ui::StringTable table = ui::make_default_frontend_strings();
    if (opts.project_dir.empty() || opts.project_name.empty()) return table;
    for (const char* locale : {"ko", "en", "ja", "de"}) {
        for (const char* key : {"game.title", "game.scene_label"}) table.set(locale, key, opts.project_name);
        for (const char* key : {"game.subtitle", "hud.objective", "hud.subtitle_sample", "loading.tip", "ending.summary"}) {
            table.set(locale, key, "");
        }
    }
    return table;
}

/// The game's own texts next to the script ("play.luau" -> "play.strings.json"); optional.
void merge_game_strings(const std::string& script, ui::StringTable& table) {
    if (script.empty()) return;
    const std::filesystem::path path = path_from_utf8(script).replace_extension(".strings.json");
    std::ifstream in(path, std::ios::binary);
    if (!in) return;
    std::ostringstream text;
    text << in.rdbuf();
    ui::StringTable own;
    if (auto r = own.load_json(text.str()); !r) {
        log_warn(path_to_utf8(path) + ": " + r.error().message);
        return;
    }
    table.merge(own);
}

} // namespace

struct FlowSession::Impl {
    Host host;
    std::unique_ptr<ui::IUIBackend> ui;
    flow::PlatformInputContextPort port;
    flow::AudioSnapshotController audio;
    std::unique_ptr<flow::GameFlowStack> flow;
    std::string baseline_json; ///< the scene file as the codec saves it; save slots store the difference
    std::string play_state;    ///< for the session being loaded ("" = new game)
    std::string load_error;
    bool loading = false;
    std::chrono::steady_clock::time_point load_start{};
    std::optional<flow::EndingInfo> ending; ///< requested by the script during a step
    u32 width = 1;
    u32 height = 1;

    explicit Impl(Host h)
        : host(h), port(&h.services.input), audio(h.runtime.audio_engine()) {}

    void apply_settings(const flow::FlowSettings& s) {
        host.runtime.set_quality_preset(quality_of(s.graphics_preset));
        platform::InputSettings& in = host.services.input.settings;
        in.mouse_sensitivity = s.mouse_sensitivity;
        in.gamepad_sensitivity = s.gamepad_sensitivity;
        in.invert_y = s.invert_y;
        host.runtime.set_camera_comfort(s.comfort);
    }

    [[nodiscard]] Result<void> begin_session(const flow::SessionRequest& request) {
        end_session(); // loading a slot from the pause menu replaces the running game
        load_error.clear();
        play_state = request.play_state_json;
        load_start = std::chrono::steady_clock::now();
        auto id = host.runtime.begin_scene_transition({
            .scene_path = path_to_utf8(host.runtime.active_scene_path()),
            .scene_json = request.scene_json,
            .cover = world_stream::CoverMode::None, // the Loading screen is opaque
            .upload_budget_ms = 8.0f,
        });
        if (!id) return std::unexpected(id.error());
        loading = true;
        return {};
    }

    [[nodiscard]] f32 poll_loading() {
        if (!loading) return load_error.empty() ? 1.0f : 0.0f;
        const world_stream::TransitionStatus st = host.runtime.scene_transition();
        if (st.active) return std::min(st.progress, 0.99f);
        loading = false;
        load_error = st.error;
        if (!load_error.empty()) return 0.0f;
        const std::chrono::duration<double> dt = std::chrono::steady_clock::now() - load_start;
        log_info(std::format("Frontend: scene loaded in {:.2f} s", dt.count()));
        return 1.0f;
    }

    [[nodiscard]] Result<void> start_session() {
        if (host.opts.play_script.empty()) return {};
        auto created = PlaySession::create(
            host.opts, host.services, host.runtime,
            {.ending = [this](std::string id, std::map<std::string, std::string> params) {
                 ending = flow::EndingInfo{.id = std::move(id), .params = std::move(params)};
             },
             .subtitle = [this](std::string_view key, f32 seconds) {
                 flow->show_subtitle(key.empty() ? std::string{} : ui->translate(key), seconds);
             }},
            play_state);
        if (!created) return std::unexpected(created.error());
        host.play = std::move(*created);
        log_info(play_state.empty() ? "Frontend: new game" : "Frontend: saved game restored");
        return {};
    }

    void end_session() {
        ending.reset();
        host.play.reset();
        const script::ScriptHudCommand clear{.clear_all = true};
        host.hud.apply_commands(std::span(&clear, 1u));
    }

    [[nodiscard]] flow::FlowHostHooks hooks() {
        return {
            .capture_baseline_and_current_scene = [this]() -> Result<std::pair<std::string, std::string>> {
                auto current = ecs::save_scene_json(host.runtime.world(), host.runtime.active_scene_settings());
                if (!current) return std::unexpected(current.error());
                return std::pair{baseline_json, std::move(*current)};
            },
            .on_settings_applied = [this](const flow::FlowSettings& s) {
                host.window.set_window_mode(s.window_mode);
                if (s.width > 0u && s.height > 0u) host.window.set_size(s.width, s.height);
                apply_settings(s);
            },
            .poll_loading_progress = [this] { return poll_loading(); },
            .begin_session = [this](const flow::SessionRequest& r) { return begin_session(r); },
            .loading_error = [this] { return load_error; },
            .session_started = [this] { return start_session(); },
            .session_ended = [this] { end_session(); },
            .capture_play_state = [this]() -> Result<std::string> {
                return host.play ? host.play->state_json() : Result<std::string>(std::string{});
            },
            // Item 239: not in the middle of a cutscene; its remaining events are not part of a save.
            .can_save = [this] {
                return (host.opts.play_script.empty() || host.play != nullptr) && !host.runtime.sequence_view().active;
            },
        };
    }

    /// --hot-reload: the game's string table; a broken file keeps the texts on screen.
    void watch_strings() {
        auto* reloader = host.runtime.hot_reloader();
        if (reloader == nullptr || host.opts.play_script.empty()) return;
        const std::filesystem::path path = path_from_utf8(host.opts.play_script).replace_extension(".strings.json");
        std::error_code ec;
        if (!std::filesystem::is_regular_file(path, ec)) return;
        reloader->set_group("ui-strings", [this, path](std::span<const std::string>) -> Result<hot_reload::Commit> {
            std::ifstream in(path, std::ios::binary);
            std::ostringstream text;
            text << in.rdbuf();
            ui::StringTable own;
            if (auto r = own.load_json(text.str()); !r) return std::unexpected(r.error());
            auto table = std::make_shared<ui::StringTable>(default_strings(host.opts));
            table->merge(own);
            return hot_reload::Commit([this, table]() -> Result<void> {
                ui->load_string_table(*table);
                return {};
            });
        });
        reloader->set_node("ui:strings", "ui-strings", {{.file = path, .node = {}}});
    }

    [[nodiscard]] Result<void> initialize(u32 w, u32 h) {
        width = std::max(w, 1u);
        height = std::max(h, 1u);
        ui = ui::create_rmlui_backend();
        if (auto r = ui->initialize({.width = width, .height = height, .dp_ratio = ui::reference_dp_ratio(width, height),
                                     .initial_locale = "ko"}); !r) {
            return r;
        }
        ui::StringTable strings = default_strings(host.opts);
        merge_game_strings(host.opts.play_script, strings);
        ui->load_string_table(strings);

        // Canonical baseline of the save slots, before anything can change the world.
        ecs::World scratch;
        auto doc = ecs::load_scene_file(scratch, host.runtime.active_scene_path());
        if (!doc) return std::unexpected(doc.error());
        auto baseline = ecs::save_scene_json(scratch, doc->settings.value_or(ecs::SceneSettings{}));
        if (!baseline) return std::unexpected(baseline.error());
        baseline_json = std::move(*baseline);

        watch_strings();
        flow::PlatformInputContextPort::register_default_flow_contexts(host.services.input);
        flow = std::make_unique<flow::GameFlowStack>(ui.get(), &port, &audio,
                                                     host.services.store ? &*host.services.store : nullptr);
        const runtime::GraphicsStatus status = host.runtime.graphics_status();
        const bool scripted = !host.opts.play_script.empty();
        flow->set_host_profile({
            .gameplay_context = scripted ? std::string(kPlayContext) : std::string("gameplay"),
            .system_layer = scripted,
            .host_gameplay = scripted,
            .scene_label = ui->translate("game.scene_label") == "game.scene_label"
                               ? host.opts.project_name
                               : ui->translate("game.scene_label"),
            .adapter_label = status.adapter,
            .recommended_preset = preset_of(status.recommended),
        });
        flow->set_host_hooks(hooks());
        if (auto r = flow->initialize(flow::ScreenId::Title); !r) return r;
        host.services.frontend_owns_audio = true; // pause ducking sits on top of the user volume
        // The window may have been sized by --width / --height: Settings starts from what is shown.
        flow::FlowSettings s = flow->settings();
        s.width = host.opts.width;
        s.height = host.opts.height;
        // Phase G4-c: --quality, the saved preset or the adapter's tier (apply_start_quality).
        s.graphics_preset = preset_of(host.runtime.quality_preset());
        return flow->apply_settings(s, false);
    }
};

FlowSession::FlowSession(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}
FlowSession::~FlowSession() = default;

Result<std::unique_ptr<FlowSession>> FlowSession::create(Host host, u32 fb_width, u32 fb_height) {
    auto impl = std::make_unique<Impl>(host);
    if (auto r = impl->initialize(fb_width, fb_height); !r) return std::unexpected(r.error());
    return std::unique_ptr<FlowSession>(new FlowSession(std::move(impl)));
}

void FlowSession::set_focus(bool focused) {
    if (auto r = focused ? impl_->flow->on_window_focus_gained() : impl_->flow->on_window_focus_lost(); !r) {
        log_warn("Frontend focus change: " + r.error().message);
    }
}

void FlowSession::handle_events(std::span<const platform::Event> events) {
    using platform::EventType;
    if (!impl_->host.opts.virtual_pad.empty()) return; // scripted run: the real desktop must not interfere
    for (const platform::Event& ev : events) {
        if (ev.type == EventType::FocusLost || ev.type == EventType::FocusGained) {
            set_focus(ev.type == EventType::FocusGained);
            continue;
        }
        if (impl_->flow->wants_cursor_lock()) continue; // gameplay owns the mouse
        if (ev.type == EventType::MouseMove) {
            (void)impl_->ui->process_mouse_move(ev.mouse_x, ev.mouse_y);
        } else if ((ev.type == EventType::MouseButtonDown || ev.type == EventType::MouseButtonUp) && ev.key_code == 1) {
            (void)impl_->ui->process_mouse_move(ev.mouse_x, ev.mouse_y);
            (void)impl_->ui->process_mouse_button(0u, ev.type == EventType::MouseButtonDown);
        }
    }
}

void FlowSession::click(f32 x, f32 y) {
    (void)impl_->ui->process_mouse_move(x / 1280.0f * static_cast<f32>(impl_->width),
                                        y / 720.0f * static_cast<f32>(impl_->height));
    (void)impl_->ui->process_mouse_button(0u, true);
    (void)impl_->ui->process_mouse_button(0u, false);
}

void FlowSession::resize(u32 fb_width, u32 fb_height) {
    impl_->width = std::max(fb_width, 1u);
    impl_->height = std::max(fb_height, 1u);
    impl_->ui->set_viewport(impl_->width, impl_->height, ui::reference_dp_ratio(impl_->width, impl_->height));
}

void FlowSession::update(f32 dt) {
    if (const auto nav = flow::PlatformInputContextPort::poll_nav_action(impl_->host.services.input)) {
        (void)impl_->flow->handle_nav(*nav);
    }
    impl_->flow->update(dt);
}

void FlowSession::after_steps() {
    if (!impl_->ending) return;
    flow::EndingInfo info = std::move(*impl_->ending);
    impl_->ending.reset();
    if (auto r = impl_->flow->finish_game(std::move(info)); !r) log_warn("Ending screen: " + r.error().message);
}

bool FlowSession::simulation_paused() const { return impl_->flow->simulation_paused(); }
bool FlowSession::wants_cursor_lock() const { return impl_->flow->wants_cursor_lock(); }
bool FlowSession::quit_requested() const { return impl_->flow->quit_requested(); }
std::string FlowSession::audio_state() const {
    const flow::AudioSnapshot a = impl_->audio.current();
    return std::format("{}(master {:.2f}, duck {:.2f}, lowpass {:.0f} Hz{})", a.name, a.master_scale, a.duck_factor,
                       a.lowpass_hz, a.muted ? ", muted" : "");
}

std::string FlowSession::locale() const { return impl_->flow->settings().locale; }
std::string FlowSession::screen() const { return std::string(flow::screen_id_name(impl_->flow->top_screen())); }

Result<void> FlowSession::render(rhi::IRhiDevice& device, rhi::TextureHandle target, rhi::Format format, u32 width,
                                 u32 height) {
    return impl_->ui->render(device, target, format, width, height);
}

Result<void> FlowSession::render_capture(rhi::IRhiDevice& device, rhi::TextureHandle target, u32 width, u32 height) {
    impl_->ui->set_viewport(width, height, ui::reference_dp_ratio(width, height));
    impl_->ui->update(0.0f);
    auto r = impl_->ui->render(device, target, rhi::Format::RGBA8_UNORM, width, height);
    resize(impl_->width, impl_->height);
    impl_->ui->update(0.0f);
    return r;
}

void FlowSession::shutdown(rhi::IRhiDevice& device) {
    impl_->host.play.reset();
    if (auto* reloader = impl_->host.runtime.hot_reloader()) reloader->remove_group("ui-strings");
    impl_->flow->shutdown();
    impl_->ui->release_gpu_resources(device);
    impl_->ui->shutdown();
}

#else

struct FlowSession::Impl {};
FlowSession::FlowSession(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}
FlowSession::~FlowSession() = default;
Result<std::unique_ptr<FlowSession>> FlowSession::create(Host, u32, u32) {
    return make_error(ErrorCode::UnsupportedFeature, "This build has no frontend UI (yr_flow / yr_ui).");
}
void FlowSession::set_focus(bool) {}
void FlowSession::handle_events(std::span<const platform::Event>) {}
void FlowSession::click(f32, f32) {}
void FlowSession::resize(u32, u32) {}
void FlowSession::update(f32) {}
void FlowSession::after_steps() {}
bool FlowSession::simulation_paused() const { return false; }
bool FlowSession::wants_cursor_lock() const { return false; }
bool FlowSession::quit_requested() const { return false; }
std::string FlowSession::audio_state() const { return {}; }
std::string FlowSession::locale() const { return "ko"; }
std::string FlowSession::screen() const { return {}; }
Result<void> FlowSession::render(rhi::IRhiDevice&, rhi::TextureHandle, rhi::Format, u32, u32) { return {}; }
Result<void> FlowSession::render_capture(rhi::IRhiDevice&, rhi::TextureHandle, u32, u32) { return {}; }
void FlowSession::shutdown(rhi::IRhiDevice&) {}

#endif

} // namespace yr::player
