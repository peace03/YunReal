#include "script_internal.hpp"
#include "yunreal/core/log.hpp"
#include "yunreal/ecs/components.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <string>

namespace yr::script::detail {

namespace {

[[nodiscard]] JsBridgeState* get_bridge(JSContext* ctx) noexcept {
    return static_cast<JsBridgeState*>(JS_GetContextOpaque(ctx));
}

[[nodiscard]] JSValue make_vec3_array(JSContext* ctx, const std::array<f32, 3>& v) {
    JSValue arr = JS_NewArray(ctx);
    JS_SetPropertyUint32(ctx, arr, 0, JS_NewFloat64(ctx, static_cast<double>(v[0])));
    JS_SetPropertyUint32(ctx, arr, 1, JS_NewFloat64(ctx, static_cast<double>(v[1])));
    JS_SetPropertyUint32(ctx, arr, 2, JS_NewFloat64(ctx, static_cast<double>(v[2])));
    return arr;
}

JSValue transform_to_js(JSContext* ctx, const ecs::Transform& tr) {
    JSValue obj = JS_NewObject(ctx);
    JS_SetPropertyStr(ctx, obj, "position", make_vec3_array(ctx, tr.position));
    JS_SetPropertyStr(ctx, obj, "rotation_euler_deg",
                      make_vec3_array(ctx, tr.rotation_euler_deg));
    JS_SetPropertyStr(ctx, obj, "scale", make_vec3_array(ctx, tr.scale));
    return obj;
}

JSValue js_yr_get_transform(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv) {
    auto* bridge = get_bridge(ctx);
    if (!bridge || !bridge->active_world) {
        return JS_ThrowInternalError(ctx, "No active ECS world bound to script context");
    }
    if (argc < 1) {
        return JS_ThrowTypeError(ctx, "__yr_get_transform requires entityId");
    }
    flecs::entity_t id = 0;
    if (!extract_entity_id(ctx, argv[0], id)) {
        return JS_ThrowTypeError(ctx, "Invalid entityId passed to __yr_get_transform");
    }

    ecs::Transform tr{};
    flecs::entity e = bridge->active_world->raw().entity(id);
    if (e.is_valid() && e.is_alive() && e.has<ecs::Transform>()) {
        tr = e.get<ecs::Transform>();
    }

    return transform_to_js(ctx, tr);
}

/// Read-only lookup of another entity's Transform by scene id; undefined when absent.
/// Writes stay restricted to the script's own entity (see js_yr_set_transform).
JSValue js_yr_find_transform(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv) {
    auto* bridge = get_bridge(ctx);
    if (!bridge || !bridge->active_world || argc < 1) {
        return JS_UNDEFINED;
    }
    const char* raw = JS_ToCString(ctx, argv[0]);
    if (raw == nullptr) {
        return JS_UNDEFINED;
    }
    const std::string name(raw);
    JS_FreeCString(ctx, raw);
    const flecs::entity e = bridge->active_world->raw().lookup(name.c_str());
    if (!e.is_valid() || !e.is_alive() || !e.has<ecs::Transform>()) {
        return JS_UNDEFINED;
    }
    return transform_to_js(ctx, e.get<ecs::Transform>());
}

JSValue js_yr_set_transform(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv) {
    auto* bridge = get_bridge(ctx);
    if (!bridge || !bridge->active_world) {
        return JS_ThrowInternalError(ctx, "No active ECS world bound to script context");
    }
    if (argc < 2 || !JS_IsObject(argv[1])) {
        return JS_ThrowTypeError(ctx, "__yr_set_transform requires (entityId, transform)");
    }
    flecs::entity_t id = 0;
    if (!extract_entity_id(ctx, argv[0], id)) {
        return JS_ThrowTypeError(ctx, "Invalid entityId passed to __yr_set_transform");
    }
    if (bridge->active_entity_id != 0 && id != bridge->active_entity_id) {
        return JS_ThrowRangeError(ctx,
                                  "Script context cannot modify another entity's Transform");
    }

    flecs::entity e = bridge->active_world->raw().entity(id);
    if (!e.is_valid() || !e.is_alive() || e.has<EcsComponent>() || e.has(EcsModule) ||
        e.has(EcsPrefab) || e.has<EcsMember>() || e.has(flecs::Observer) ||
        e.has(flecs::System) || e.has(flecs::Pipeline)) {
        return JS_ThrowRangeError(ctx, "Target entity is invalid, internal, or not alive");
    }

    ecs::Transform tr{};
    if (e.has<ecs::Transform>()) {
        tr = e.get<ecs::Transform>();
    }
    if (!read_vec3_property(ctx, argv[1], "position", tr.position) ||
        !read_vec3_property(ctx, argv[1], "rotation_euler_deg", tr.rotation_euler_deg) ||
        !read_vec3_property(ctx, argv[1], "scale", tr.scale)) {
        return JS_ThrowTypeError(ctx, "Transform vector components must be finite numbers");
    }
    e.set<ecs::Transform>(tr);
    return JS_UNDEFINED;
}

JSValue js_yr_get_name(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv) {
    auto* bridge = get_bridge(ctx);
    if (!bridge || !bridge->active_world || argc < 1) {
        return JS_NewString(ctx, "");
    }
    flecs::entity_t id = 0;
    if (!extract_entity_id(ctx, argv[0], id)) {
        return JS_NewString(ctx, "");
    }
    flecs::entity e = bridge->active_world->raw().entity(id);
    if (!e.is_valid() || !e.is_alive()) {
        return JS_NewString(ctx, "");
    }
    if (e.has<ecs::Name>()) {
        const auto& n = e.get<ecs::Name>();
        return JS_NewStringLen(ctx, n.value.c_str(), n.value.size());
    }
    const char* raw_name = e.name();
    return JS_NewString(ctx, raw_name ? raw_name : "");
}

JSValue js_yr_log(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv) {
    std::string combined;
    for (int i = 0; i < argc; ++i) {
        if (i > 0) {
            combined.push_back(' ');
        }
        const char* str = JS_ToCString(ctx, argv[i]);
        if (str != nullptr) {
            combined.append(str);
            JS_FreeCString(ctx, str);
        }
    }
    yr::log_info("[yr_script] " + combined);
    return JS_UNDEFINED;
}

JSValue js_yr_is_key_down(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv) {
    auto* bridge = get_bridge(ctx);
    if (!bridge || argc < 1) {
        return JS_FALSE;
    }
    const char* raw = JS_ToCString(ctx, argv[0]);
    if (raw == nullptr) {
        return JS_FALSE;
    }
    std::string key(raw);
    JS_FreeCString(ctx, raw);
    for (char& c : key) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    const bool down =
        std::find(bridge->pressed_keys.begin(), bridge->pressed_keys.end(), key) !=
        bridge->pressed_keys.end();
    return down ? JS_TRUE : JS_FALSE;
}

// Returns [x, y, buttons, wheelX, wheelY, dx, dy] as one array; the JS side builds the objects.
JSValue js_yr_get_mouse(JSContext* ctx, JSValueConst, int, JSValueConst*) {
    const JsBridgeState empty{};
    const JsBridgeState& b = get_bridge(ctx) ? *get_bridge(ctx) : empty;
    JSValue arr = JS_NewArray(ctx);
    const double v[7] = {b.mouse_x, b.mouse_y, static_cast<double>(b.mouse_buttons),
                         b.wheel_x, b.wheel_y, b.mouse_dx, b.mouse_dy};
    for (uint32_t i = 0; i < 7; ++i) {
        JS_SetPropertyUint32(ctx, arr, i, JS_NewFloat64(ctx, v[i]));
    }
    return arr;
}

constexpr const char* kBootstrapJs = R"js(
globalThis.__yr_create_context = function(entityId, props) {
    return {
        entityId: entityId,
        props: props,
        getTransform: function() { return __yr_get_transform(entityId); },
        setTransform: function(t) { __yr_set_transform(entityId, t); },
        getName: function() { return __yr_get_name(entityId); },
        isKeyDown: function(key) { return __yr_is_key_down(String(key)); },
        getMouse: function() {
            var m = __yr_get_mouse();
            return { x: m[0], y: m[1], buttons: m[2], wheelX: m[3], wheelY: m[4], dx: m[5], dy: m[6] };
        },
        isMouseDown: function(button) {
            var bit = { left: 0, right: 1, middle: 2 }[button];
            if (bit === undefined) bit = Number(button);
            return bit >= 0 && bit <= 2 && (__yr_get_mouse()[2] & (1 << bit)) !== 0;
        },
        getWheel: function() { var m = __yr_get_mouse(); return { x: m[3], y: m[4] }; },
        findTransform: function(id) { return __yr_find_transform(String(id)); },
        log: function(msg) { __yr_log(String(msg)); }
    };
};
)js";

void try_parse_stack_location(std::string_view stack, ScriptDiagnostic& diag) {
    // QuickJS stack lines look like: "    at onUpdate (path/to/file.ts:12:5)"
    const std::size_t open = stack.find('(');
    const std::size_t close = stack.find(')', open == std::string_view::npos ? 0 : open);
    if (open == std::string_view::npos || close == std::string_view::npos || close <= open + 1) {
        return;
    }
    const std::string_view inner = stack.substr(open + 1, close - open - 1);
    const std::size_t last_colon = inner.rfind(':');
    if (last_colon == std::string_view::npos || last_colon == 0) {
        return;
    }
    auto all_digits = [](std::string_view sv) {
        if (sv.empty()) return false;
        for (char c : sv) {
            if (!std::isdigit(static_cast<unsigned char>(c))) return false;
        }
        return true;
    };

    const std::string_view tail = inner.substr(last_colon + 1);
    if (!all_digits(tail)) {
        return;
    }
    const std::size_t prev_colon = inner.rfind(':', last_colon - 1);
    if (prev_colon != std::string_view::npos && prev_colon > 0) {
        const std::string_view mid = inner.substr(prev_colon + 1, last_colon - prev_colon - 1);
        if (all_digits(mid)) {
            diag.file = std::string(inner.substr(0, prev_colon));
            diag.line = static_cast<u32>(std::stoul(std::string(mid)));
            diag.column = static_cast<u32>(std::stoul(std::string(tail)));
            return;
        }
    }
    diag.file = std::string(inner.substr(0, last_colon));
    diag.line = static_cast<u32>(std::stoul(std::string(tail)));
}

} // namespace

[[nodiscard]] bool read_vec3_property(JSContext* ctx,
                                      JSValueConst obj,
                                      const char* prop_name,
                                      std::array<f32, 3>& out_vec) {
    ScopedJsValue prop(ctx, JS_GetPropertyStr(ctx, obj, prop_name));
    if (JS_IsUndefined(prop.get())) {
        return true;
    }
    if (!JS_IsArray(prop.get())) {
        return false;
    }
    std::array<f32, 3> parsed = out_vec;
    for (uint32_t i = 0; i < 3; ++i) {
        ScopedJsValue elem(ctx, JS_GetPropertyUint32(ctx, prop.get(), i));
        double d = 0.0;
        // Check after narrowing: a finite double (e.g. 1e308) can still overflow f32 to Inf.
        if (JS_ToFloat64(ctx, &d, elem.get()) != 0 ||
            !std::isfinite(parsed[i] = static_cast<f32>(d))) {
            return false;
        }
    }
    out_vec = parsed;
    return true;
}

[[nodiscard]] bool extract_entity_id(JSContext* ctx, JSValueConst val, flecs::entity_t& out_id) {
    double id_double = 0.0;
    if (JS_ToFloat64(ctx, &id_double, val) != 0 || !std::isfinite(id_double) ||
        id_double <= 0.0 || id_double >= 9007199254740992.0) {
        return false;
    }
    out_id = static_cast<flecs::entity_t>(id_double);
    return true;
}

Result<void> install_quickjs_bindings(JSContext* ctx, JsBridgeState* state) {
    JS_SetContextOpaque(ctx, state);

    ScopedJsValue global(ctx, JS_GetGlobalObject(ctx));
    JS_SetPropertyStr(ctx, global.get(), "__yr_get_transform",
                      JS_NewCFunction(ctx, js_yr_get_transform, "__yr_get_transform", 1));
    JS_SetPropertyStr(ctx, global.get(), "__yr_set_transform",
                      JS_NewCFunction(ctx, js_yr_set_transform, "__yr_set_transform", 2));
    JS_SetPropertyStr(ctx, global.get(), "__yr_get_name",
                      JS_NewCFunction(ctx, js_yr_get_name, "__yr_get_name", 1));
    JS_SetPropertyStr(ctx, global.get(), "__yr_log",
                      JS_NewCFunction(ctx, js_yr_log, "__yr_log", 1));
    JS_SetPropertyStr(ctx, global.get(), "__yr_find_transform",
                      JS_NewCFunction(ctx, js_yr_find_transform, "__yr_find_transform", 1));
    JS_SetPropertyStr(ctx, global.get(), "__yr_is_key_down",
                      JS_NewCFunction(ctx, js_yr_is_key_down, "__yr_is_key_down", 1));
    JS_SetPropertyStr(ctx, global.get(), "__yr_get_mouse",
                      JS_NewCFunction(ctx, js_yr_get_mouse, "__yr_get_mouse", 0));

    JSValue console_obj = JS_NewObject(ctx);
    JS_SetPropertyStr(ctx, console_obj, "log", JS_NewCFunction(ctx, js_yr_log, "log", 1));
    JS_SetPropertyStr(ctx, console_obj, "warn", JS_NewCFunction(ctx, js_yr_log, "warn", 1));
    JS_SetPropertyStr(ctx, console_obj, "error", JS_NewCFunction(ctx, js_yr_log, "error", 1));
    JS_SetPropertyStr(ctx, global.get(), "console", console_obj);

    ScopedJsValue boot_res(
        ctx, JS_Eval(ctx, kBootstrapJs, std::strlen(kBootstrapJs), "<yr_bootstrap>",
                     JS_EVAL_TYPE_GLOBAL));
    if (JS_IsException(boot_res.get())) {
        const ScriptDiagnostic diag = extract_js_exception(ctx, "<yr_bootstrap>");
        return make_error(ErrorCode::CompilationError,
                          "Failed to initialize QuickJS context bootstrap", diag.message);
    }
    if (auto r = install_component_bindings(ctx); !r) {
        return r;
    }
    if (auto r = install_physics_bindings(ctx); !r) {
        return r;
    }
    if (auto r = install_persistence_input_bindings(ctx); !r) {
        return r;
    }
    if (auto r = install_photo_bindings(ctx); !r) {
        return r;
    }
    if (auto r = install_ui_bindings(ctx); !r) {
        return r;
    }
    return install_coro_bindings(ctx);
}

ScriptDiagnostic extract_js_exception(JSContext* ctx, std::string_view fallback_file) {
    ScriptDiagnostic diag{
        .file = std::string(fallback_file),
        .line = 0,
        .column = 0,
        .message = "Unknown JavaScript exception",
        .is_error = true,
    };

    ScopedJsValue exc(ctx, JS_GetException(ctx));
    if (const char* exc_str = JS_ToCString(ctx, exc.get()); exc_str != nullptr) {
        diag.message = exc_str;
        JS_FreeCString(ctx, exc_str);
    }

    if (JS_IsObject(exc.get())) {
        ScopedJsValue line_val(ctx, JS_GetPropertyStr(ctx, exc.get(), "lineNumber"));
        int32_t ln = 0;
        if (JS_IsNumber(line_val.get()) && JS_ToInt32(ctx, &ln, line_val.get()) == 0 && ln > 0) {
            diag.line = static_cast<u32>(ln);
        }

        ScopedJsValue file_val(ctx, JS_GetPropertyStr(ctx, exc.get(), "fileName"));
        if (JS_IsString(file_val.get())) {
            if (const char* fstr = JS_ToCString(ctx, file_val.get()); fstr != nullptr) {
                if (fstr[0] != '\0') {
                    diag.file = fstr;
                }
                JS_FreeCString(ctx, fstr);
            }
        }

        ScopedJsValue stack_val(ctx, JS_GetPropertyStr(ctx, exc.get(), "stack"));
        if (JS_IsString(stack_val.get())) {
            if (const char* stack_str = JS_ToCString(ctx, stack_val.get()); stack_str != nullptr) {
                std::string_view stack_sv{stack_str};
                if (diag.line == 0) {
                    try_parse_stack_location(stack_sv, diag);
                }
                if (!stack_sv.empty()) {
                    diag.message += "\n";
                    diag.message.append(stack_sv);
                }
                JS_FreeCString(ctx, stack_str);
            }
        }
    }

    return diag;
}

} // namespace yr::script::detail
