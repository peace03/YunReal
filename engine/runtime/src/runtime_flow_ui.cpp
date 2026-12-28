// Item 235 (Phase G1-b): Runtime MCP integration for GameFlowStack + RmlUi 6.3 frontend UI.
// Default OFF: flow_ui_rt stays nullptr until enabled via `flow.status {"enable": true}` or a
// flow/ui tool, ensuring 0-pixel diff and 0-ms frame overhead when unused.

#include "runtime_internal.hpp"

#ifdef YR_RUNTIME_HAS_FLOW_UI
#include "yunreal/flow/game_flow.hpp"
#include "yunreal/ui/rmlui_backend.hpp"
#endif

#include <glaze/glaze.hpp>

#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace yr::runtime {

struct EngineRuntime::Impl::FlowUiRuntime {
#ifdef YR_RUNTIME_HAS_FLOW_UI
    std::unique_ptr<ui::IUIBackend> ui;
    platform::InputActionSystem input;
    flow::PlatformInputContextPort input_port;
    flow::AudioSnapshotController audio_ctrl;
    std::unique_ptr<flow::GameFlowStack> flow;

    FlowUiRuntime() : input_port(&input) {}
#endif
};

void EngineRuntime::Impl::FlowUiRuntimeDeleter::operator()(FlowUiRuntime* p) const noexcept {
    delete p;
}

void EngineRuntime::Impl::shutdown_flow_ui() {
#ifdef YR_RUNTIME_HAS_FLOW_UI
    if (flow_ui_rt) {
        if (flow_ui_rt->flow) flow_ui_rt->flow->shutdown();
        if (flow_ui_rt->ui && device) {
            flow_ui_rt->ui->release_gpu_resources(*device);
        }
        if (flow_ui_rt->ui) flow_ui_rt->ui->shutdown();
        flow_ui_rt.reset();
    }
#endif
}

namespace flow_mcp_json {

constexpr glz::opts kLenient{.error_on_unknown_keys = false};

struct EnableParams {
    std::optional<bool> enable;
    std::string initial_screen = "title";
    std::string locale = "ko";
    std::string strings; ///< a game's *.strings.json merged over the defaults
    u32 width = 1280;
    u32 height = 720;
};

struct ScreenParams {
    std::string screen;
};

struct NavParams {
    std::string action;
    std::string device = "keyboard"; ///< keyboard | gamepad
};

struct ActionParams {
    std::string action;
    std::string arg;
};

struct SlotParams {
    u32 slot = 0;
};

struct FocusParams {
    bool focused = true;
};

struct UpdateParams {
    f32 dt = 0.016f;
};

struct LocaleParams {
    std::string locale = "ko";
};

struct ThemeParams {
    std::string name;
    std::string value;
};

struct DebuggerParams {
    bool visible = false;
};

struct AuditParams {
    std::string document;
    std::vector<std::string> locales;
};

struct CaptureParams {
    std::string path;
    u32 width = 1280;
    u32 height = 720;
};

struct FlowStatusResp {
    bool enabled = false;
    std::string active_screen;
    std::vector<std::string> stack;
    std::string active_input_context;
    std::vector<std::string> input_context_stack;
    std::string active_audio_snapshot;
    f32 effective_master_volume = 1.0f;
    bool simulation_paused = true;
    bool window_focused = true;
    bool quit_requested = false;
    std::string focused_element;
    std::string locale;
    u64 tx_commits = 0;
    u64 tx_rollbacks = 0;
    u32 draw_calls = 0;
    u32 msdf_glyphs_cached = 0;
    u32 var_cycle_warnings = 0;
    bool debugger_visible = false;
};

struct CaptureResp {
    bool ok = true;
    std::string path;
    std::string screen;
    std::string focused_element;
    u32 width = 0;
    u32 height = 0;
    u32 validation_errors = 0;
};

template <typename T>
[[nodiscard]] Result<T> parse_p(std::string_view json, const char* name) {
    T out{};
    if (!json.empty() && glz::read<kLenient>(out, json)) {
        return make_error(ErrorCode::ParseError, std::string("Failed to parse ") + name + " params.");
    }
    return out;
}

template <typename T>
[[nodiscard]] Result<std::string> write_r(const T& v, const char* name) {
    std::string out;
    if (glz::write_json(v, out)) {
        return make_error(ErrorCode::ParseError, std::string("Failed to serialize ") + name + " response.");
    }
    return out;
}

#ifdef YR_RUNTIME_HAS_FLOW_UI
[[nodiscard]] platform::Event make_nav_event(std::string_view action, std::string_view device, bool down) {
    platform::Event ev{};
    if (device == "gamepad") {
        using platform::GamepadButton;
        ev.type = down ? platform::EventType::GamepadButtonDown : platform::EventType::GamepadButtonUp;
        ev.gamepad_id = 1;
        if (action == "up") ev.gamepad_button = static_cast<u8>(GamepadButton::DpadUp);
        else if (action == "down") ev.gamepad_button = static_cast<u8>(GamepadButton::DpadDown);
        else if (action == "left") ev.gamepad_button = static_cast<u8>(GamepadButton::DpadLeft);
        else if (action == "right") ev.gamepad_button = static_cast<u8>(GamepadButton::DpadRight);
        else if (action == "confirm") ev.gamepad_button = static_cast<u8>(GamepadButton::South);
        else if (action == "cancel") ev.gamepad_button = static_cast<u8>(GamepadButton::East);
        else if (action == "tab_next") ev.gamepad_button = static_cast<u8>(GamepadButton::RightShoulder);
        else if (action == "tab_prev") ev.gamepad_button = static_cast<u8>(GamepadButton::LeftShoulder);
        else if (action == "pause") ev.gamepad_button = static_cast<u8>(GamepadButton::Start);
    } else {
        ev.type = down ? platform::EventType::KeyDown : platform::EventType::KeyUp;
        if (action == "up") ev.key_name = "up";
        else if (action == "down") ev.key_name = "down";
        else if (action == "left") ev.key_name = "left";
        else if (action == "right") ev.key_name = "right";
        else if (action == "confirm") ev.key_name = "return";
        else if (action == "cancel") ev.key_name = "escape";
        else if (action == "tab_next") ev.key_name = "tab";
        else if (action == "pause") ev.key_name = "escape";
    }
    return ev;
}
#endif

} // namespace flow_mcp_json

void EngineRuntime::Impl::register_flow_ui_tools(ai_bridge::IMcpToolRegistry& registry,
                                                 EngineRuntime& runtime) {
#ifndef YR_RUNTIME_HAS_FLOW_UI
    (void)registry;
    (void)runtime;
    return;
#else
    using namespace flow_mcp_json;

    const auto make_status = [this]() -> FlowStatusResp {
        FlowStatusResp r{};
        if (!flow_ui_rt || !flow_ui_rt->flow) return r;
        const auto st = flow_ui_rt->flow->status();
        const auto us = flow_ui_rt->ui->stats();
        r.enabled = true;
        r.active_screen = st.active_screen;
        r.stack = st.stack;
        r.active_input_context = st.active_input_context;
        r.input_context_stack = flow_ui_rt->input_port.context_stack();
        r.active_audio_snapshot = st.active_audio_snapshot;
        r.effective_master_volume = st.effective_master_volume;
        r.simulation_paused = st.simulation_paused;
        r.window_focused = st.window_focused;
        r.quit_requested = st.quit_requested;
        r.focused_element = flow_ui_rt->ui->focused_element_id();
        r.locale = st.locale;
        r.tx_commits = st.transactions.commits;
        r.tx_rollbacks = st.transactions.rollbacks;
        r.draw_calls = us.draw_calls;
        r.msdf_glyphs_cached = us.msdf_glyphs_cached;
        r.var_cycle_warnings = us.var_cycle_warnings;
        r.debugger_visible = us.debugger_visible;
        return r;
    };

    const auto ensure_enabled = [this](u32 w, u32 h, std::string_view locale,
                                       flow::ScreenId initial, const std::string& strings = {}) -> Result<void> {
        if (flow_ui_rt && flow_ui_rt->flow) return {};
        auto rt = std::unique_ptr<FlowUiRuntime, FlowUiRuntimeDeleter>(new FlowUiRuntime());
        rt->ui = ui::create_rmlui_backend();
        ui::UiBackendDesc desc{};
        desc.width = w > 0u ? w : config.width;
        desc.height = h > 0u ? h : config.height;
        desc.initial_locale = locale.empty() ? "ko" : std::string(locale);
        desc.shader_root = config.shader_root;
        desc.dp_ratio = ui::reference_dp_ratio(desc.width, desc.height);
        desc.enable_debugger = true;
        if (auto r = rt->ui->initialize(desc); !r) return r;
        if (!strings.empty()) {
            std::ifstream in(detail::path_from_utf8(strings), std::ios::binary);
            if (!in) return make_error(ErrorCode::IoError, "cannot read strings file", strings);
            const std::string text{std::istreambuf_iterator<char>(in), {}};
            ui::StringTable table = ui::make_default_frontend_strings();
            ui::StringTable own;
            if (auto r = own.load_json(text); !r) return r;
            table.merge(own);
            rt->ui->load_string_table(table);
        }

        flow::PlatformInputContextPort::register_default_flow_contexts(rt->input);
        rt->input.set_context("gameplay");
        rt->input.handle_event({.type = platform::EventType::GamepadConnected, .gamepad_id = 1});
#ifdef YR_RUNTIME_HAS_PHASE3
        if (config.enable_audio) rt->audio_ctrl.set_engine(&audio_engine);
#endif
        rt->flow = std::make_unique<flow::GameFlowStack>(
            rt->ui.get(), &rt->input_port, &rt->audio_ctrl, nullptr);

        // Hook delta save slots to the live ECS world and active baseline scene.
        rt->flow->set_host_hooks({
            .capture_baseline_and_current_scene = [this]() -> Result<std::pair<std::string, std::string>> {
                auto current = ecs::save_scene_json(world, active_settings);
                if (!current) return std::unexpected(current.error());
                std::string baseline = *current;
                if (!active_scene_path.empty()) {
                    ecs::World scratch;
                    if (auto bdoc = ecs::load_scene_file(scratch, active_scene_path)) {
                        if (auto bj = ecs::save_scene_json(scratch, bdoc->settings.value_or(ecs::SceneSettings{}))) {
                            baseline = std::move(*bj);
                        }
                    }
                }
                return std::pair<std::string, std::string>{std::move(baseline), std::move(*current)};
            },
            .apply_loaded_scene = [this](std::string_view merged_json) -> Result<void> {
                release_narrative(); // progress comes from the saved scene
                auto res = activate_scene(active_scene_path, [&](ecs::World& w) {
                    return ecs::load_scene_json(w, merged_json);
                });
                return res ? Result<void>{} : std::unexpected(res.error());
            },
            // Only a change made on the settings screen: applying a locale keeps what camera.comfort set.
            .on_settings_applied = [this, last = camera::Comfort{}](const flow::FlowSettings& s) mutable {
                if (s.comfort != last) camera_comfort = last = s.comfort;
            },
        });

        if (auto r = rt->flow->initialize(initial); !r) return r;
        flow_ui_rt = std::move(rt);
        return {};
    };

    registry.register_tool(
        {.name = "flow.status",
         .description = "Item 235 (G1-b) GameFlow & RmlUi 6.3 status and enable/disable toggle (default off, 0-pixel).",
         .input_schema_json = R"({"type":"object","properties":{"enable":{"type":"boolean"},"initial_screen":{"type":"string"},"locale":{"type":"string"},"strings":{"type":"string"},"width":{"type":"integer"},"height":{"type":"integer"}}})"},
        [this, ensure_enabled, make_status](std::string_view params) -> Result<std::string> {
            auto p = parse_p<EnableParams>(params, "flow.status");
            if (!p) return std::unexpected(p.error());
            if (p->enable.has_value()) {
                if (*p->enable) {
                    if (auto r = ensure_enabled(p->width, p->height, p->locale,
                                                flow::parse_screen_id(p->initial_screen), p->strings); !r) {
                        return std::unexpected(r.error());
                    }
                } else {
                    shutdown_flow_ui();
                }
            }
            return write_r(make_status(), "flow.status");
        });

    registry.register_tool(
        {.name = "flow.push",
         .description = "Push a frontend screen (title|saveload|loading|gameplay|pause|settings|camera_comfort|ending|credits).",
         .input_schema_json = R"({"type":"object","properties":{"screen":{"type":"string"}},"required":["screen"]})"},
        [this, ensure_enabled, make_status](std::string_view params) -> Result<std::string> {
            auto p = parse_p<ScreenParams>(params, "flow.push");
            if (!p) return std::unexpected(p.error());
            if (auto e = ensure_enabled(0, 0, "ko", flow::ScreenId::Title); !e) return std::unexpected(e.error());
            if (auto r = flow_ui_rt->flow->push(flow::parse_screen_id(p->screen)); !r) return std::unexpected(r.error());
            return write_r(make_status(), "flow.push");
        });

    registry.register_tool(
        {.name = "flow.pop",
         .description = "Pop the active frontend screen and atomically restore input context + audio snapshot.",
         .input_schema_json = R"({"type":"object"})"},
        [this, make_status](std::string_view) -> Result<std::string> {
            if (!flow_ui_rt || !flow_ui_rt->flow) return make_error(ErrorCode::InvalidArgument, "Flow UI not enabled.");
            if (auto r = flow_ui_rt->flow->pop(); !r) return std::unexpected(r.error());
            return write_r(make_status(), "flow.pop");
        });

    registry.register_tool(
        {.name = "flow.navigate",
         .description = "Feed a real keyboard or gamepad event through G1-a InputActionSystem context stack into GameFlowStack.",
         .input_schema_json = R"({"type":"object","properties":{"action":{"type":"string"},"device":{"type":"string"}},"required":["action"]})"},
        [this, make_status](std::string_view params) -> Result<std::string> {
            if (!flow_ui_rt || !flow_ui_rt->flow) return make_error(ErrorCode::InvalidArgument, "Flow UI not enabled.");
            auto p = parse_p<NavParams>(params, "flow.navigate");
            if (!p) return std::unexpected(p.error());
            const auto down_ev = make_nav_event(p->action, p->device, true);
            const auto up_ev = make_nav_event(p->action, p->device, false);
            flow_ui_rt->input.handle_event(down_ev);
            if (auto nav = flow::PlatformInputContextPort::poll_nav_action(flow_ui_rt->input)) {
                (void)flow_ui_rt->flow->handle_nav(*nav);
            }
            flow_ui_rt->input.end_step();
            flow_ui_rt->input.handle_event(up_ev);
            flow_ui_rt->input.end_step();
            flow_ui_rt->flow->update(0.016f);
            return write_r(make_status(), "flow.navigate");
        });

    registry.register_tool(
        {.name = "flow.action",
         .description = "Invoke a named UI action on GameFlowStack.",
         .input_schema_json = R"({"type":"object","properties":{"action":{"type":"string"},"arg":{"type":"string"}},"required":["action"]})"},
        [this, make_status](std::string_view params) -> Result<std::string> {
            if (!flow_ui_rt || !flow_ui_rt->flow) return make_error(ErrorCode::InvalidArgument, "Flow UI not enabled.");
            auto p = parse_p<ActionParams>(params, "flow.action");
            if (!p) return std::unexpected(p.error());
            (void)flow_ui_rt->flow->handle_action(p->action, p->arg);
            flow_ui_rt->flow->update(0.016f);
            return write_r(make_status(), "flow.action");
        });

    registry.register_tool(
        {.name = "flow.update",
         .description = "Advance GameFlowStack and RmlUi transitions by dt seconds.",
         .input_schema_json = R"({"type":"object","properties":{"dt":{"type":"number"}}})"},
        [this, make_status](std::string_view params) -> Result<std::string> {
            if (!flow_ui_rt || !flow_ui_rt->flow) return make_error(ErrorCode::InvalidArgument, "Flow UI not enabled.");
            auto p = parse_p<UpdateParams>(params, "flow.update");
            if (!p) return std::unexpected(p.error());
            flow_ui_rt->flow->update(p->dt);
            return write_r(make_status(), "flow.update");
        });

    registry.register_tool(
        {.name = "flow.focus",
         .description = "Trigger OnFocusLost / OnFocusGained atomic transaction.",
         .input_schema_json = R"({"type":"object","properties":{"focused":{"type":"boolean"}}})"},
        [this, make_status](std::string_view params) -> Result<std::string> {
            if (!flow_ui_rt || !flow_ui_rt->flow) return make_error(ErrorCode::InvalidArgument, "Flow UI not enabled.");
            auto p = parse_p<FocusParams>(params, "flow.focus");
            if (!p) return std::unexpected(p.error());
            auto r = p->focused ? flow_ui_rt->flow->on_window_focus_gained()
                                : flow_ui_rt->flow->on_window_focus_lost();
            if (!r) return std::unexpected(r.error());
            return write_r(make_status(), "flow.focus");
        });

    registry.register_tool(
        {.name = "ui.set_locale",
         .description = "Switch frontend UI locale (ko|en|ja|de).",
         .input_schema_json = R"({"type":"object","properties":{"locale":{"type":"string"}},"required":["locale"]})"},
        [this, make_status](std::string_view params) -> Result<std::string> {
            if (!flow_ui_rt || !flow_ui_rt->ui) return make_error(ErrorCode::InvalidArgument, "Flow UI not enabled.");
            auto p = parse_p<LocaleParams>(params, "ui.set_locale");
            if (!p) return std::unexpected(p.error());
            auto s = flow_ui_rt->flow->settings();
            s.locale = p->locale;
            if (auto r = flow_ui_rt->flow->apply_settings(s, false); !r) return std::unexpected(r.error());
            return write_r(make_status(), "ui.set_locale");
        });

    registry.register_tool(
        {.name = "ui.set_theme",
         .description = "Set an RmlUi 6.3 custom CSS variable (--name) across active documents.",
         .input_schema_json = R"({"type":"object","properties":{"name":{"type":"string"},"value":{"type":"string"}},"required":["name","value"]})"},
        [this, make_status](std::string_view params) -> Result<std::string> {
            if (!flow_ui_rt || !flow_ui_rt->ui) return make_error(ErrorCode::InvalidArgument, "Flow UI not enabled.");
            auto p = parse_p<ThemeParams>(params, "ui.set_theme");
            if (!p) return std::unexpected(p.error());
            flow_ui_rt->ui->set_theme_variable(p->name, p->value);
            return write_r(make_status(), "ui.set_theme");
        });

    registry.register_tool(
        {.name = "ui.debugger",
         .description = "Toggle the RmlUi 6.3 visual debugger overlay.",
         .input_schema_json = R"({"type":"object","properties":{"visible":{"type":"boolean"}}})"},
        [this, make_status](std::string_view params) -> Result<std::string> {
            if (!flow_ui_rt || !flow_ui_rt->ui) return make_error(ErrorCode::InvalidArgument, "Flow UI not enabled.");
            auto p = parse_p<DebuggerParams>(params, "ui.debugger");
            if (!p) return std::unexpected(p.error());
            flow_ui_rt->ui->set_debugger_visible(p->visible);
            flow_ui_rt->ui->update(0.016f);
            return write_r(make_status(), "ui.debugger");
        });

    registry.register_tool(
        {.name = "ui.audit_overflow",
         .description = "Run automated text/box overflow QA across one or more locales.",
         .input_schema_json = R"({"type":"object","properties":{"document":{"type":"string"},"locales":{"type":"array","items":{"type":"string"}}}})"},
        [this](std::string_view params) -> Result<std::string> {
            if (!flow_ui_rt || !flow_ui_rt->ui) return make_error(ErrorCode::InvalidArgument, "Flow UI not enabled.");
            auto p = parse_p<AuditParams>(params, "ui.audit_overflow");
            if (!p) return std::unexpected(p.error());
            if (p->locales.empty()) {
                const auto rep = flow_ui_rt->ui->audit_layout_overflow(p->document);
                return write_r(rep, "ui.audit_overflow");
            }
            const auto qa = ui::run_localization_overflow_qa(*flow_ui_rt->ui, p->document, p->locales);
            return write_r(qa, "ui.audit_overflow");
        });

    registry.register_tool(
        {.name = "ui.capture_screen",
         .description = "Render the 3D scene and composite the active RmlUi frontend screen to a PNG file.",
         .input_schema_json = R"({"type":"object","properties":{"path":{"type":"string"},"width":{"type":"integer"},"height":{"type":"integer"}},"required":["path"]})"},
        [this, &runtime](std::string_view params) -> Result<std::string> {
            if (!flow_ui_rt || !flow_ui_rt->ui) return make_error(ErrorCode::InvalidArgument, "Flow UI not enabled.");
            auto p = parse_p<CaptureParams>(params, "ui.capture_screen");
            if (!p || p->path.empty()) return make_error(ErrorCode::InvalidArgument, "ui.capture_screen requires path.");
            const u32 w = std::clamp(p->width, 320u, 3840u);
            const u32 h = std::clamp(p->height, 240u, 2160u);
            flow_ui_rt->ui->set_viewport(w, h, ui::reference_dp_ratio(w, h)); // as the player draws it
            flow_ui_rt->ui->update(0.016f);

            const std::filesystem::path dst = detail::path_from_utf8(p->path);
            auto cap = runtime.capture_screenshot(
                w, h, dst,
                [this, &runtime](rhi::IRhiDevice& dev, rhi::TextureHandle target, u32 cw, u32 ch) -> Result<void> {
                    return runtime.draw_ui_layer(target, true, [&] {
                        return flow_ui_rt->ui->render(dev, target, rhi::Format::RGBA8_UNORM, cw, ch);
                    });
                });
            if (!cap) return std::unexpected(cap.error());
            CaptureResp resp{
                .ok = true,
                .path = p->path,
                .screen = flow_ui_rt->flow->status().active_screen,
                .focused_element = flow_ui_rt->ui->focused_element_id(),
                .width = w,
                .height = h,
                .validation_errors = device ? device->validation_error_count() : 0u,
            };
            return write_r(resp, "ui.capture_screen");
        });
#endif
}

} // namespace yr::runtime
