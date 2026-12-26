// ECR-U07/U02 ScriptContext members: ctx.save / ctx.settings (host UserStore), ctx.input (host
// InputActionSystem) and ctx.quit / ctx.setQuitOnEscape. Without host services (headless, MCP,
// --scene) everything degrades to defaults: write -> false, read -> undefined, get -> fallback,
// actions -> false / 0 / "keyboard_mouse".
#include "script_internal.hpp"
#include "yunreal/core/log.hpp"
#include "yunreal/platform/input_actions.hpp"
#include "yunreal/platform/user_store.hpp"

#include <glaze/glaze.hpp>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <initializer_list>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace yr::script::detail {

/// ctx.input.define() action entry (glaze reflection needs external linkage).
struct InputActionJson {
    std::string kind = "button";
    std::vector<std::string> bindings;
};

namespace {

constexpr std::string_view kBindingsKey = "input.bindings";

[[nodiscard]] JsBridgeState* get_bridge(JSContext* ctx) noexcept {
    return static_cast<JsBridgeState*>(JS_GetContextOpaque(ctx));
}

[[nodiscard]] std::optional<std::string> arg_string(JSContext* ctx, int argc, JSValueConst* argv, int i) {
    if (i >= argc || !JS_IsString(argv[i])) {
        return std::nullopt;
    }
    std::size_t len = 0;
    const char* raw = JS_ToCStringLen(ctx, &len, argv[i]);
    if (raw == nullptr) {
        return std::nullopt;
    }
    std::string out(raw, len);
    JS_FreeCString(ctx, raw);
    return out;
}

/// Optional data version argument: a non-negative integer that fits u32.
[[nodiscard]] bool arg_version(JSContext* ctx, int argc, JSValueConst* argv, int i, u32& out) {
    double d = 0.0;
    if (i >= argc || JS_ToFloat64(ctx, &d, argv[i]) != 0 || !std::isfinite(d) || d < 0.0 ||
        d > 4294967295.0 || d != std::floor(d)) {
        return false;
    }
    out = static_cast<u32>(d);
    return true;
}

template <class T>
[[nodiscard]] std::optional<T> parse_json(std::string_view json) {
    T value{};
    const std::string buffer(json);
    if (glz::read_json(value, buffer)) {
        return std::nullopt;
    }
    return value;
}

[[nodiscard]] bool known_setting_valid(std::string_view key, std::string_view json) {
    return is_valid_setting(key, json);
}

void persist_bindings(JsBridgeState& b) {
    if (b.user_store == nullptr || b.input == nullptr) {
        return;
    }
    if (auto r = b.user_store->set_setting(kBindingsKey, b.input->overrides_json()); !r) {
        yr::log_warn("[yr_script] failed to save input bindings: " + r.error().message);
    }
}

JSValue js_save_write(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv) {
    auto* b = get_bridge(ctx);
    const auto slot = arg_string(ctx, argc, argv, 0);
    const auto payload = arg_string(ctx, argc, argv, 1);
    u32 version = 0;
    if (b == nullptr || b->user_store == nullptr || !slot || !payload || !arg_version(ctx, argc, argv, 2, version)) {
        return JS_FALSE;
    }
    if (auto r = b->user_store->write_save(*slot, version, *payload); !r) {
        yr::log_warn("[yr_script] ctx.save.write('" + *slot + "') failed: " + r.error().message);
        return JS_FALSE;
    }
    return JS_TRUE;
}

/// [data_version, payload] or undefined. A save newer than `version` throws (the game must not
/// mistake it for "no save" and overwrite it); the file is left untouched.
JSValue js_save_read(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv) {
    auto* b = get_bridge(ctx);
    const auto slot = arg_string(ctx, argc, argv, 0);
    u32 version = 0;
    if (b == nullptr || b->user_store == nullptr || !slot || !arg_version(ctx, argc, argv, 1, version)) {
        return JS_UNDEFINED;
    }
    auto r = b->user_store->read_save(*slot, version);
    if (!r) {
        if (r.error().code == ErrorCode::SchemaValidationError) {
            return JS_ThrowRangeError(ctx, "ctx.save.read('%s'): %s", slot->c_str(), r.error().message.c_str());
        }
        if (r.error().code != ErrorCode::NotFound) {
            yr::log_warn("[yr_script] ctx.save.read('" + *slot + "') failed: " + r.error().message);
        }
        return JS_UNDEFINED;
    }
    JSValue arr = JS_NewArray(ctx);
    JS_SetPropertyUint32(ctx, arr, 0, JS_NewUint32(ctx, r->data_version));
    JS_SetPropertyUint32(ctx, arr, 1, JS_NewStringLen(ctx, r->payload.data(), r->payload.size()));
    return arr;
}

JSValue js_settings_get(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv) {
    auto* b = get_bridge(ctx);
    const auto key = arg_string(ctx, argc, argv, 0);
    if (b == nullptr || b->user_store == nullptr || !key) {
        return JS_UNDEFINED;
    }
    const auto raw = b->user_store->get_setting(*key);
    return raw ? JS_NewStringLen(ctx, raw->data(), raw->size()) : JS_UNDEFINED;
}

JSValue js_settings_set(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv) {
    auto* b = get_bridge(ctx);
    const auto key = arg_string(ctx, argc, argv, 0);
    const auto json = arg_string(ctx, argc, argv, 1);
    if (b == nullptr || b->user_store == nullptr || !key || !json || !known_setting_valid(*key, *json)) {
        return JS_FALSE;
    }
    if (auto r = b->user_store->set_setting(*key, *json); !r) {
        yr::log_warn("[yr_script] ctx.settings.set('" + *key + "') failed: " + r.error().message);
        return JS_FALSE;
    }
    if (key->starts_with("input.")) {
        apply_input_settings(*b);
    }
    return JS_TRUE;
}

JSValue js_input_define(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv) {
    auto* b = get_bridge(ctx);
    const auto context = arg_string(ctx, argc, argv, 0);
    const auto json = arg_string(ctx, argc, argv, 1);
    if (!context || !json) {
        return JS_ThrowTypeError(ctx, "input.define requires (context, actions)");
    }
    std::map<std::string, InputActionJson> parsed;
    if (glz::read<glz::opts{.error_on_unknown_keys = false}>(parsed, *json)) {
        return JS_ThrowTypeError(ctx, "input.define actions must be { name: { kind?, bindings: string[] } }");
    }
    std::vector<platform::ActionDef> defs;
    for (auto& [name, a] : parsed) {
        platform::ActionKind kind = platform::ActionKind::Button;
        if (a.kind == "axis") kind = platform::ActionKind::Axis;
        else if (a.kind == "delta") kind = platform::ActionKind::Delta;
        else if (a.kind != "button") return JS_ThrowRangeError(ctx, "input.define kind must be button | axis | delta");
        defs.push_back({.name = name, .kind = kind, .bindings = std::move(a.bindings)});
    }
    if (b != nullptr && b->input != nullptr) {
        b->input->define(*context, std::move(defs));
    }
    return JS_UNDEFINED;
}

JSValue js_input_set_context(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv) {
    auto* b = get_bridge(ctx);
    if (const auto c = arg_string(ctx, argc, argv, 0); c && b != nullptr && b->input != nullptr) {
        b->input->set_context(*c);
    }
    return JS_UNDEFINED;
}

/// __yr_input_query(op, name): 0 held, 1 pressed, 2 axis.
JSValue js_input_query(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv) {
    auto* b = get_bridge(ctx);
    int32_t op = 0;
    if (argc < 1) {
        return JS_FALSE;
    }
    if (JS_ToInt32(ctx, &op, argv[0]) != 0) {
        return JS_EXCEPTION;
    }
    const auto name = arg_string(ctx, argc, argv, 1);
    const bool live = b != nullptr && b->input != nullptr && name;
    if (op == 2) {
        return JS_NewFloat64(ctx, live ? static_cast<double>(b->input->action_axis(*name)) : 0.0);
    }
    if (!live) {
        return JS_FALSE;
    }
    return JS_NewBool(ctx, op == 1 ? b->input->action_pressed(*name) : b->input->action(*name));
}

JSValue js_input_last_device(JSContext* ctx, JSValueConst, int, JSValueConst*) {
    auto* b = get_bridge(ctx);
    const bool pad = b != nullptr && b->input != nullptr && b->input->last_device() == platform::InputDevice::Gamepad;
    return JS_NewString(ctx, pad ? "gamepad" : "keyboard_mouse");
}

JSValue js_input_bindings_of(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv) {
    auto* b = get_bridge(ctx);
    JSValue arr = JS_NewArray(ctx);
    const auto name = arg_string(ctx, argc, argv, 0);
    if (b == nullptr || b->input == nullptr || !name) {
        return arr;
    }
    const auto list = b->input->bindings_of(*name);
    for (uint32_t i = 0; i < list.size(); ++i) {
        JS_SetPropertyUint32(ctx, arr, i, JS_NewStringLen(ctx, list[i].data(), list[i].size()));
    }
    return arr;
}

JSValue js_input_start_rebind(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv) {
    auto* b = get_bridge(ctx);
    const auto context = arg_string(ctx, argc, argv, 0);
    const auto action = arg_string(ctx, argc, argv, 1);
    if (!context || !action) {
        return JS_ThrowTypeError(ctx, "input.startRebind requires (context, action, replace?)");
    }
    if (b != nullptr && b->input != nullptr) {
        b->input->start_rebind(*context, *action, arg_string(ctx, argc, argv, 2).value_or(""));
    }
    return JS_UNDEFINED;
}

JSValue js_input_is_rebinding(JSContext* ctx, JSValueConst, int, JSValueConst*) {
    auto* b = get_bridge(ctx);
    return JS_NewBool(ctx, b != nullptr && b->input != nullptr && b->input->is_rebinding());
}

JSValue js_input_reset_bindings(JSContext* ctx, JSValueConst, int, JSValueConst*) {
    auto* b = get_bridge(ctx);
    if (b != nullptr && b->input != nullptr) {
        b->input->reset_bindings();
        persist_bindings(*b);
    }
    return JS_UNDEFINED;
}

JSValue js_input_rumble(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv) {
    auto* b = get_bridge(ctx);
    double v[3] = {0.0, 0.0, 0.0};
    for (int i = 0; i < 3; ++i) {
        if (i >= argc || JS_ToFloat64(ctx, &v[i], argv[i]) != 0 || !std::isfinite(v[i])) {
            return JS_ThrowTypeError(ctx, "input.rumble requires finite (low, high, ms)");
        }
    }
    if (b != nullptr) {
        b->rumble_request = ScriptRumbleRequest{
            .low_freq = static_cast<f32>(std::clamp(v[0], 0.0, 1.0)),
            .high_freq = static_cast<f32>(std::clamp(v[1], 0.0, 1.0)),
            .duration_ms = static_cast<u32>(std::clamp(v[2], 0.0, 10000.0)),
        };
    }
    return JS_UNDEFINED;
}

JSValue js_quit(JSContext* ctx, JSValueConst, int, JSValueConst*) {
    if (auto* b = get_bridge(ctx)) b->quit_requested = true;
    return JS_UNDEFINED;
}

JSValue js_set_quit_on_escape(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv) {
    if (auto* b = get_bridge(ctx)) b->quit_on_escape = argc > 0 && JS_ToBool(ctx, argv[0]) > 0;
    return JS_UNDEFINED;
}

constexpr const char* kPersistenceInputJs = R"js(
(function(base) {
    function version(o) { return o && o.version !== undefined ? Number(o.version) : 1; }
    var save = {
        write: function(slot, data, o) {
            var json = JSON.stringify(data);
            return json === undefined ? false : __yr_save_write(String(slot), json, version(o));
        },
        read: function(slot, o) {
            var v = version(o);
            var r = __yr_save_read(String(slot), v);
            if (r === undefined) return undefined;
            var d = JSON.parse(r[1]);
            return r[0] < v && o && typeof o.migrate === "function" ? o.migrate(d, r[0]) : d;
        }
    };
    var settings = {
        get: function(key, fallback) {
            var raw = __yr_settings_get(String(key));
            if (raw === undefined) return fallback;
            var v = JSON.parse(raw);
            if (fallback !== undefined && fallback !== null && typeof v !== typeof fallback) return fallback;
            return v;
        },
        set: function(key, value) {
            var json = JSON.stringify(value);
            return json === undefined ? false : __yr_settings_set(String(key), json);
        }
    };
    var input = {
        define: function(context, actions) { __yr_input_define(String(context), JSON.stringify(actions)); },
        setContext: function(context) { __yr_input_set_context(String(context)); },
        action: function(name) { return __yr_input_query(0, String(name)); },
        actionPressed: function(name) { return __yr_input_query(1, String(name)); },
        actionAxis: function(name) { return __yr_input_query(2, String(name)); },
        lastInputDevice: function() { return __yr_input_last_device(); },
        bindingsOf: function(name) { return __yr_input_bindings_of(String(name)); },
        startRebind: function(context, name, replace) {
            __yr_input_start_rebind(String(context), String(name), replace === undefined ? undefined : String(replace));
        },
        isRebinding: function() { return __yr_input_is_rebinding(); },
        resetBindings: function() { __yr_input_reset_bindings(); },
        rumble: function(low, high, ms) { __yr_input_rumble(Number(low), Number(high), Number(ms)); }
    };
    globalThis.__yr_create_context = function(entityId, props) {
        var c = base(entityId, props);
        c.save = save;
        c.settings = settings;
        c.input = input;
        c.quit = function() { __yr_quit(); };
        c.setQuitOnEscape = function(enabled) { __yr_set_quit_on_escape(!!enabled); };
        return c;
    };
})(globalThis.__yr_create_context);
)js";

} // namespace

void apply_input_settings(JsBridgeState& b) {
    if (b.user_store == nullptr || b.input == nullptr) {
        return;
    }
    platform::InputSettings& s = b.input->settings;
    auto read_f32 = [&](std::string_view key, f32& out) {
        if (const auto raw = b.user_store->get_setting(key); raw && known_setting_valid(key, *raw)) {
            out = static_cast<f32>(*parse_json<f64>(*raw));
        }
    };
    read_f32("input.mouse_sensitivity", s.mouse_sensitivity);
    read_f32("input.gamepad_sensitivity", s.gamepad_sensitivity);
    if (const auto raw = b.user_store->get_setting("input.invert_y")) {
        s.invert_y = parse_json<bool>(*raw).value_or(s.invert_y);
    }
    // The stored list is the whole truth: missing or invalid means no toggle actions, so a
    // removed setting never leaves the previous latches configured.
    std::vector<std::string> toggles;
    if (const auto raw = b.user_store->get_setting("input.toggle_actions");
        raw && known_setting_valid("input.toggle_actions", *raw)) {
        toggles = parse_json<std::vector<std::string>>(*raw).value_or(std::vector<std::string>{});
    }
    b.input->set_toggle_actions(std::move(toggles));
    if (const auto raw = b.user_store->get_setting(kBindingsKey)) {
        if (auto r = b.input->load_overrides_json(*raw); !r) {
            yr::log_warn("[yr_script] ignoring invalid input.bindings setting: " + r.error().message);
        }
    }
}

void end_input_step(JsBridgeState& b) {
    if (b.input == nullptr) {
        return;
    }
    if (const auto done = b.input->take_rebind_result(); done && !done->cancelled) {
        persist_bindings(b);
    }
    b.input->end_step();
}

Result<void> install_persistence_input_bindings(JSContext* ctx) {
    struct Fn {
        const char* name;
        JSCFunction* fn;
        int length;
    };
    static constexpr Fn kFns[] = {
        {"__yr_save_write", js_save_write, 3},
        {"__yr_save_read", js_save_read, 2},
        {"__yr_settings_get", js_settings_get, 1},
        {"__yr_settings_set", js_settings_set, 2},
        {"__yr_input_define", js_input_define, 2},
        {"__yr_input_set_context", js_input_set_context, 1},
        {"__yr_input_query", js_input_query, 2},
        {"__yr_input_last_device", js_input_last_device, 0},
        {"__yr_input_bindings_of", js_input_bindings_of, 1},
        {"__yr_input_start_rebind", js_input_start_rebind, 3},
        {"__yr_input_is_rebinding", js_input_is_rebinding, 0},
        {"__yr_input_reset_bindings", js_input_reset_bindings, 0},
        {"__yr_input_rumble", js_input_rumble, 3},
        {"__yr_quit", js_quit, 0},
        {"__yr_set_quit_on_escape", js_set_quit_on_escape, 1},
    };
    ScopedJsValue global(ctx, JS_GetGlobalObject(ctx));
    for (const Fn& f : kFns) {
        JS_SetPropertyStr(ctx, global.get(), f.name, JS_NewCFunction(ctx, f.fn, f.name, f.length));
    }
    ScopedJsValue res(ctx, JS_Eval(ctx, kPersistenceInputJs, std::strlen(kPersistenceInputJs),
                                   "<yr_bootstrap_persistence_input>", JS_EVAL_TYPE_GLOBAL));
    if (JS_IsException(res.get())) {
        const ScriptDiagnostic diag = extract_js_exception(ctx, "<yr_bootstrap_persistence_input>");
        return make_error(ErrorCode::CompilationError, "Failed to initialize QuickJS save/settings/input bindings",
                          diag.message);
    }
    return {};
}

} // namespace yr::script::detail

namespace yr::script {

bool is_valid_setting(std::string_view key, std::string_view json) {
    using detail::parse_json;
    auto number_in = [&](f64 lo, f64 hi, bool integer) {
        const auto v = parse_json<f64>(json);
        return v && std::isfinite(*v) && *v >= lo && *v <= hi && (!integer || *v == std::floor(*v));
    };
    auto one_of = [&](std::initializer_list<std::string_view> names) {
        const auto v = parse_json<std::string>(json);
        return v && std::ranges::find(names, std::string_view(*v)) != names.end();
    };
    auto boolean = [&] { return parse_json<bool>(json).has_value(); };
    if (key == "input.mouse_sensitivity" || key == "input.gamepad_sensitivity") return number_in(0.01, 100.0, false);
    if (key == "audio.master_volume") return number_in(0.0, 1.0, false);
    if (key == "video.width" || key == "video.height") return number_in(16.0, 16384.0, true);
    if (key == "input.invert_y" || key == "video.vsync" || key == "accessibility.motion_blur" ||
        key == "subtitle.enabled" || key == "camera.horizon_lock" || key == "camera.reticle") {
        return boolean();
    }
    if (key == "video.preset") return parse_json<std::string>(json).has_value();
    if (key == "video.window_mode") return one_of({"windowed", "borderless", "fullscreen"});
    if (key == "video.max_fps") return number_in(0.0, 0.0, true) || number_in(30.0, 360.0, true);
    if (key == "ui.scale") return number_in(0.5, 2.0, false);
    if (key == "accessibility.color_filter") return one_of({"off", "protanopia", "deuteranopia", "tritanopia"});
    if (key == "accessibility.color_filter_mode") return one_of({"simulate", "correct"});
    if (key == "accessibility.color_filter_strength" || key == "subtitle.background_opacity" ||
        key == "camera.shake_strength" || key == "camera.head_bob_strength" || key == "camera.speed_vignette") {
        return number_in(0.0, 1.0, false);
    }
    if (key == "camera.fov") return number_in(0.0, 0.0, true) || number_in(40.0, 110.0, false);
    if (key == "camera.fov_kick_cap") return number_in(0.0, 30.0, false);
    if (key == "subtitle.size") return number_in(12.0, 96.0, false);
    if (key == "input.toggle_actions") {
        const auto v = parse_json<std::vector<std::string>>(json);
        return v && v->size() <= 64u &&
               std::ranges::all_of(*v, [](const std::string& s) { return !s.empty() && s.size() <= 64u; });
    }
    if (key == detail::kBindingsKey) return platform::InputActionSystem{}.load_overrides_json(json).has_value();
    return true;
}

} // namespace yr::script
