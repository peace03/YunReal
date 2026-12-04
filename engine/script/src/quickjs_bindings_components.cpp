// ECR-03/06/07 ScriptContext methods: component control (own entity only), audio/HUD request
// queues and mouse-lock requests. Split from quickjs_bindings.cpp to keep both files small.
#include "script_internal.hpp"
#include "yunreal/core/log.hpp"
#include "yunreal/ecs/components.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <string>
#include <utility>

namespace yr::script::detail {

/// Resolves argv[0] to the script's own live entity. Returns JS_EXCEPTION after throwing.
JSValue resolve_own_entity(JSContext* ctx, int argc, JSValueConst* argv, flecs::entity& out) {
    auto* bridge = static_cast<JsBridgeState*>(JS_GetContextOpaque(ctx));
    if (!bridge || !bridge->active_world) {
        return JS_ThrowInternalError(ctx, "No active ECS world bound to script context");
    }
    flecs::entity_t id = 0;
    if (argc < 1 || !extract_entity_id(ctx, argv[0], id)) {
        return JS_ThrowTypeError(ctx, "Invalid entityId");
    }
    if (bridge->active_entity_id != 0 && id != bridge->active_entity_id) {
        return JS_ThrowRangeError(ctx, "Script context cannot modify another entity");
    }
    const flecs::entity e(bridge->active_world->raw(), id);
    if (!e.is_valid() || !e.is_alive()) {
        return JS_ThrowRangeError(ctx, "Target entity is invalid or not alive");
    }
    out = e;
    return JS_UNDEFINED;
}

/// Narrows a JS number to a finite f32; a finite double such as 1e308 still overflows to Inf.
bool to_finite_f32(double d, f32& out) {
    const f32 f = static_cast<f32>(d);
    if (!std::isfinite(f)) {
        return false;
    }
    out = f;
    return true;
}

namespace {

// ponytail: bounded queues drop the oldest entry when a host never drains them (editor/headless
// HUD); raise or switch to a ring buffer if scripts legitimately queue more per frame.
constexpr std::size_t kMaxQueued = 1024;

template <typename T>
void push_bounded(std::vector<T>& q, T item) {
    if (q.size() >= kMaxQueued) {
        q.erase(q.begin());
    }
    q.push_back(std::move(item));
}

[[nodiscard]] JsBridgeState* get_bridge(JSContext* ctx) noexcept {
    return static_cast<JsBridgeState*>(JS_GetContextOpaque(ctx));
}

/// Reads an optional finite number property; false on a present but invalid value.
[[nodiscard]] bool read_number(JSContext* ctx, JSValueConst obj, const char* name, f32& out) {
    if (!JS_IsObject(obj)) {
        return true;
    }
    ScopedJsValue v(ctx, JS_GetPropertyStr(ctx, obj, name));
    if (JS_IsUndefined(v.get())) {
        return true;
    }
    double d = 0.0;
    return JS_ToFloat64(ctx, &d, v.get()) == 0 && to_finite_f32(d, out);
}

[[nodiscard]] bool read_arg_number(JSContext* ctx, int argc, JSValueConst* argv, int i, f32& out) {
    double d = 0.0;
    return i < argc && JS_ToFloat64(ctx, &d, argv[i]) == 0 && to_finite_f32(d, out);
}

[[nodiscard]] bool read_arg_string(JSContext* ctx, int argc, JSValueConst* argv, int i,
                                   std::string& out) {
    if (i >= argc) {
        return false;
    }
    const char* raw = JS_ToCString(ctx, argv[i]);
    if (raw == nullptr) {
        return false;
    }
    out = raw;
    JS_FreeCString(ctx, raw);
    return true;
}

[[nodiscard]] bool arg_bool(JSContext* ctx, int argc, JSValueConst* argv, int i) {
    return i < argc && JS_ToBool(ctx, argv[i]) > 0;
}

JSValue js_yr_set_visible(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv) {
    flecs::entity e;
    if (JSValue r = resolve_own_entity(ctx, argc, argv, e); JS_IsException(r)) return r;
    if (e.has<ecs::MeshRenderer>()) {
        ecs::MeshRenderer mr = e.get<ecs::MeshRenderer>();
        mr.visible = arg_bool(ctx, argc, argv, 1);
        e.set<ecs::MeshRenderer>(std::move(mr));
    }
    return JS_UNDEFINED;
}

JSValue js_yr_set_camera_fov(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv) {
    flecs::entity e;
    if (JSValue r = resolve_own_entity(ctx, argc, argv, e); JS_IsException(r)) return r;
    f32 fov = 0.0f;
    if (!read_arg_number(ctx, argc, argv, 1, fov)) {
        return JS_ThrowTypeError(ctx, "setCameraFov requires a finite number");
    }
    if (e.has<ecs::Camera>()) {
        ecs::Camera cam = e.get<ecs::Camera>();
        cam.fov_deg = std::clamp(fov, 0.1f, 179.0f); // scene schema: 0 < fov_deg <= 179
        e.set<ecs::Camera>(cam);
    }
    return JS_UNDEFINED;
}

/// PointLight: intensity = lumens, radius applies. DirectionalLight: intensity = lux.
JSValue js_yr_set_light(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv) {
    flecs::entity e;
    if (JSValue r = resolve_own_entity(ctx, argc, argv, e); JS_IsException(r)) return r;
    const JSValueConst opts = argc > 1 ? argv[1] : JS_UNDEFINED;
    const bool is_point = e.has<ecs::PointLight>();
    if (!is_point && !e.has<ecs::DirectionalLight>()) {
        return JS_UNDEFINED;
    }
    ecs::PointLight pl = is_point ? e.get<ecs::PointLight>() : ecs::PointLight{};
    ecs::DirectionalLight dl = is_point ? ecs::DirectionalLight{} : e.get<ecs::DirectionalLight>();
    std::array<f32, 3> color = is_point ? pl.color : dl.color;
    f32 intensity = is_point ? pl.intensity_lumens : dl.intensity_lux;
    f32 radius = pl.radius;
    const bool ok = (!JS_IsObject(opts) || read_vec3_property(ctx, opts, "color", color)) &&
                    read_number(ctx, opts, "intensity", intensity) &&
                    read_number(ctx, opts, "radius", radius);
    if (!ok || intensity < 0.0f || radius < 0.0f ||
        std::ranges::any_of(color, [](f32 c) { return c < 0.0f; })) {
        return JS_ThrowRangeError(ctx, "setLight values must be finite and non-negative");
    }
    if (is_point) {
        e.set<ecs::PointLight>({.color = color, .intensity_lumens = intensity, .radius = radius});
    } else {
        dl.color = color;
        dl.intensity_lux = intensity;
        e.set<ecs::DirectionalLight>(dl);
    }
    return JS_UNDEFINED;
}

/// WindSettings of this entity: direction [x, z] (normalized), strength and gust (>= 0, clamped
/// to kMaxWindStrength so the shader's offsets stay finite: no Inf * 0 = NaN downstream).
JSValue js_yr_set_wind(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv) {
    constexpr f32 kMaxWindStrength = 100.0f;
    flecs::entity e;
    if (JSValue r = resolve_own_entity(ctx, argc, argv, e); JS_IsException(r)) return r;
    if (!e.has<ecs::WindSettings>()) {
        auto* bridge = static_cast<JsBridgeState*>(JS_GetContextOpaque(ctx));
        if (bridge != nullptr && !bridge->warned_set_wind) {
            bridge->warned_set_wind = true;
            log_warn(std::string("[yr_script] ctx.setWind ignored: entity '") + e.name().c_str() +
                     "' has no WindSettings (setWind only changes the script's own entity; attach the "
                     "script to the WindSettings entity)");
        }
        return JS_UNDEFINED;
    }
    const JSValueConst opts = argc > 1 ? argv[1] : JS_UNDEFINED;
    ecs::WindSettings w = e.get<ecs::WindSettings>();
    bool ok = read_number(ctx, opts, "strength", w.strength) && read_number(ctx, opts, "gust", w.gust_strength) &&
              w.strength >= 0.0f && w.gust_strength >= 0.0f;
    if (ok && JS_IsObject(opts)) {
        ScopedJsValue dir(ctx, JS_GetPropertyStr(ctx, opts, "direction"));
        if (!JS_IsUndefined(dir.get())) {
            std::array<f32, 2> d{};
            ok = JS_IsArray(dir.get());
            for (uint32_t i = 0; ok && i < 2; ++i) {
                ScopedJsValue c(ctx, JS_GetPropertyUint32(ctx, dir.get(), i));
                double v = 0.0;
                ok = JS_ToFloat64(ctx, &v, c.get()) == 0 && to_finite_f32(v, d[i]);
            }
            const f32 len = std::hypot(d[0], d[1]); // no overflow for huge finite components
            ok = ok && std::isfinite(len) && len > 1e-6f;
            if (ok) {
                w.direction = {d[0] / len, d[1] / len};
            }
        }
    }
    if (!ok) {
        return JS_ThrowRangeError(ctx, "setWind needs a finite non-zero [x, z] direction, strength >= 0 and gust >= 0");
    }
    w.strength = std::min(w.strength, kMaxWindStrength);
    w.gust_strength = std::min(w.gust_strength, kMaxWindStrength);
    e.set<ecs::WindSettings>(w);
    return JS_UNDEFINED;
}

JSValue js_yr_set_particle_enabled(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv) {
    flecs::entity e;
    if (JSValue r = resolve_own_entity(ctx, argc, argv, e); JS_IsException(r)) return r;
    if (e.has<ecs::ParticleEmitter>()) {
        ecs::ParticleEmitter pe = e.get<ecs::ParticleEmitter>();
        pe.enabled = arg_bool(ctx, argc, argv, 1);
        e.set<ecs::ParticleEmitter>(pe);
    }
    return JS_UNDEFINED;
}

JSValue js_yr_play_sound(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv) {
    flecs::entity e;
    if (JSValue r = resolve_own_entity(ctx, argc, argv, e); JS_IsException(r)) return r;
    ScriptAudioRequest req{.kind = ScriptAudioRequest::Kind::PlayOneShot, .entity_id = e.id()};
    if (!read_arg_string(ctx, argc, argv, 1, req.clip) || req.clip.empty()) {
        return JS_ThrowTypeError(ctx, "playSound requires a clip id");
    }
    const JSValueConst opts = argc > 2 ? argv[2] : JS_UNDEFINED;
    if (!read_number(ctx, opts, "volume", req.volume) || !read_number(ctx, opts, "pitch", req.pitch) ||
        req.volume < 0.0f || req.pitch <= 0.0f) {
        return JS_ThrowRangeError(ctx, "playSound needs finite volume >= 0 and pitch > 0");
    }
    push_bounded(get_bridge(ctx)->audio_requests, std::move(req));
    return JS_UNDEFINED;
}

JSValue js_yr_set_audio_playing(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv) {
    flecs::entity e;
    if (JSValue r = resolve_own_entity(ctx, argc, argv, e); JS_IsException(r)) return r;
    if (e.has<ecs::AudioSource>()) {
        push_bounded(get_bridge(ctx)->audio_requests,
                     ScriptAudioRequest{.kind = ScriptAudioRequest::Kind::SetPlaying,
                                        .entity_id = e.id(),
                                        .playing = arg_bool(ctx, argc, argv, 1)});
    }
    return JS_UNDEFINED;
}

JSValue js_yr_audio_set_parameter(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv) {
    auto* bridge = get_bridge(ctx);
    if (bridge == nullptr) return JS_UNDEFINED;
    ScriptAudioRequest req{.kind = ScriptAudioRequest::Kind::SetParameter};
    if (!read_arg_string(ctx, argc, argv, 0, req.clip) || req.clip.empty() ||
        !read_arg_number(ctx, argc, argv, 1, req.volume)) {
        return JS_ThrowRangeError(ctx, "audio.setParameter requires (name, finite value)");
    }
    push_bounded(bridge->audio_requests, std::move(req));
    return JS_UNDEFINED;
}

JSValue js_yr_set_mouse_locked(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv) {
    if (auto* bridge = get_bridge(ctx); bridge != nullptr) {
        bridge->mouse_lock_request = arg_bool(ctx, argc, argv, 0);
    }
    return JS_UNDEFINED;
}

JSValue js_yr_hud_text(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv) {
    auto* bridge = get_bridge(ctx);
    if (bridge == nullptr) return JS_UNDEFINED;
    ScriptHudCommand cmd;
    if (!read_arg_string(ctx, argc, argv, 0, cmd.id) || !read_arg_string(ctx, argc, argv, 1, cmd.text) ||
        !read_arg_number(ctx, argc, argv, 2, cmd.x) || !read_arg_number(ctx, argc, argv, 3, cmd.y)) {
        return JS_ThrowTypeError(ctx, "hudText requires (id, text, finite x, finite y)");
    }
    const JSValueConst opts = argc > 4 ? argv[4] : JS_UNDEFINED;
    bool ok = read_number(ctx, opts, "size", cmd.size) && cmd.size > 0.0f;
    if (ok && JS_IsObject(opts)) {
        ScopedJsValue color(ctx, JS_GetPropertyStr(ctx, opts, "color"));
        if (!JS_IsUndefined(color.get())) {
            ok = JS_IsArray(color.get());
            for (uint32_t i = 0; ok && i < 4; ++i) {
                ScopedJsValue c(ctx, JS_GetPropertyUint32(ctx, color.get(), i));
                double d = 0.0;
                ok = JS_ToFloat64(ctx, &d, c.get()) == 0 && to_finite_f32(d, cmd.color[i]);
            }
        }
    }
    if (!ok) {
        return JS_ThrowRangeError(ctx, "hudText opts need size > 0 and a finite [r, g, b, a] color");
    }
    push_bounded(bridge->hud_commands, std::move(cmd));
    return JS_UNDEFINED;
}

JSValue js_yr_hud_clear(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv) {
    auto* bridge = get_bridge(ctx);
    if (bridge == nullptr) return JS_UNDEFINED;
    ScriptHudCommand cmd;
    if (argc < 1 || JS_IsUndefined(argv[0])) {
        cmd.clear_all = true;
    } else if (read_arg_string(ctx, argc, argv, 0, cmd.id)) {
        cmd.remove = true;
    } else {
        return JS_EXCEPTION;
    }
    push_bounded(bridge->hud_commands, std::move(cmd));
    return JS_UNDEFINED;
}

// Wraps the base context factory so ctx objects gain the methods registered here.
constexpr const char* kComponentsJs = R"js(
(function(base) {
    globalThis.__yr_create_context = function(entityId, props) {
        var c = base(entityId, props);
        c.setVisible = function(v) { __yr_set_visible(entityId, !!v); };
        c.setCameraFov = function(f) { __yr_set_camera_fov(entityId, Number(f)); };
        c.setLight = function(o) { __yr_set_light(entityId, o); };
        c.setParticleEnabled = function(v) { __yr_set_particle_enabled(entityId, !!v); };
        c.setWind = function(o) { __yr_set_wind(entityId, o); };
        c.playSound = function(clip, o) { __yr_play_sound(entityId, String(clip), o); };
        c.setAudioPlaying = function(v) { __yr_set_audio_playing(entityId, !!v); };
        c.audio = { setParameter: function(n, v) { __yr_audio_set_parameter(String(n), Number(v)); } };
        c.setMouseLocked = function(v) { __yr_set_mouse_locked(!!v); };
        c.hudText = function(id, text, x, y, o) {
            __yr_hud_text(String(id), String(text), Number(x), Number(y), o);
        };
        c.hudClear = function(id) { __yr_hud_clear(id === undefined ? undefined : String(id)); };
        return c;
    };
})(globalThis.__yr_create_context);
)js";

} // namespace

Result<void> install_component_bindings(JSContext* ctx) {
    struct Fn {
        const char* name;
        JSCFunction* fn;
        int length;
    };
    static constexpr Fn kFns[] = {
        {"__yr_set_visible", js_yr_set_visible, 2},
        {"__yr_set_camera_fov", js_yr_set_camera_fov, 2},
        {"__yr_set_light", js_yr_set_light, 2},
        {"__yr_set_particle_enabled", js_yr_set_particle_enabled, 2},
        {"__yr_set_wind", js_yr_set_wind, 2},
        {"__yr_play_sound", js_yr_play_sound, 3},
        {"__yr_audio_set_parameter", js_yr_audio_set_parameter, 2},
        {"__yr_set_audio_playing", js_yr_set_audio_playing, 2},
        {"__yr_set_mouse_locked", js_yr_set_mouse_locked, 1},
        {"__yr_hud_text", js_yr_hud_text, 5},
        {"__yr_hud_clear", js_yr_hud_clear, 1},
    };
    ScopedJsValue global(ctx, JS_GetGlobalObject(ctx));
    for (const Fn& f : kFns) {
        JS_SetPropertyStr(ctx, global.get(), f.name, JS_NewCFunction(ctx, f.fn, f.name, f.length));
    }
    ScopedJsValue res(ctx, JS_Eval(ctx, kComponentsJs, std::strlen(kComponentsJs),
                                   "<yr_bootstrap_components>", JS_EVAL_TYPE_GLOBAL));
    if (JS_IsException(res.get())) {
        const ScriptDiagnostic diag = extract_js_exception(ctx, "<yr_bootstrap_components>");
        return make_error(ErrorCode::CompilationError,
                          "Failed to initialize QuickJS component bindings", diag.message);
    }
    return {};
}

} // namespace yr::script::detail
