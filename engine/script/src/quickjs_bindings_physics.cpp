// ECR-U04/U05 ScriptContext methods: character movement (own entity, via ECS components), scene
// queries through the host IScriptSceneQuery, and render-only highlights of any entity.
#include "script_internal.hpp"
#include "yunreal/ecs/components.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <string>
#include <vector>

namespace yr::script::detail {

namespace {

[[nodiscard]] JsBridgeState* get_bridge(JSContext* ctx) noexcept {
    return static_cast<JsBridgeState*>(JS_GetContextOpaque(ctx));
}

/// Reads a JS [x, y, z] array of finite f32 values.
[[nodiscard]] bool read_vec3_value(JSContext* ctx, JSValueConst val, std::array<f32, 3>& out) {
    if (!JS_IsArray(val)) {
        return false;
    }
    std::array<f32, 3> parsed{};
    for (uint32_t i = 0; i < 3; ++i) {
        ScopedJsValue elem(ctx, JS_GetPropertyUint32(ctx, val, i));
        double d = 0.0;
        if (JS_ToFloat64(ctx, &d, elem.get()) != 0 || !to_finite_f32(d, parsed[i])) {
            return false;
        }
    }
    out = parsed;
    return true;
}

[[nodiscard]] bool read_arg_f32(JSContext* ctx, int argc, JSValueConst* argv, int i, f32& out) {
    double d = 0.0;
    return i < argc && JS_ToFloat64(ctx, &d, argv[i]) == 0 && to_finite_f32(d, out);
}

/// Optional layer mask argument: undefined = every layer.
[[nodiscard]] bool read_layer_mask(JSContext* ctx, int argc, JSValueConst* argv, int i, u32& out) {
    out = 0xFFFFFFFFu;
    if (i >= argc || JS_IsUndefined(argv[i])) {
        return true;
    }
    double d = 0.0;
    if (JS_ToFloat64(ctx, &d, argv[i]) != 0 || !std::isfinite(d) || d < 0.0 || d > 4294967295.0 ||
        d != std::floor(d)) {
        return false;
    }
    out = static_cast<u32>(d);
    return true;
}

[[nodiscard]] JSValue vec3_to_js(JSContext* ctx, const std::array<f32, 3>& v) {
    JSValue arr = JS_NewArray(ctx);
    for (uint32_t i = 0; i < 3; ++i) {
        JS_SetPropertyUint32(ctx, arr, i, JS_NewFloat64(ctx, static_cast<double>(v[i])));
    }
    return arr;
}

/// Calling entity id for queries (excluded from results); 0 when not bound.
[[nodiscard]] u64 caller_entity(JSContext* ctx, int argc, JSValueConst* argv) {
    flecs::entity_t id = 0;
    return (argc > 0 && extract_entity_id(ctx, argv[0], id)) ? static_cast<u64>(id) : 0u;
}

JSValue js_yr_move_character(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv) {
    flecs::entity e;
    if (JSValue r = resolve_own_entity(ctx, argc, argv, e); JS_IsException(r)) return r;
    std::array<f32, 3> v{};
    if (argc < 2 || !read_vec3_value(ctx, argv[1], v)) {
        return JS_ThrowTypeError(ctx, "moveCharacter requires a finite [x, y, z] velocity");
    }
    f32 jump = 0.0f;
    const JSValueConst opts = argc > 2 ? argv[2] : JS_UNDEFINED;
    if (JS_IsObject(opts)) {
        ScopedJsValue j(ctx, JS_GetPropertyStr(ctx, opts, "jump"));
        double d = 0.0;
        if (!JS_IsUndefined(j.get()) &&
            (JS_ToFloat64(ctx, &d, j.get()) != 0 || !to_finite_f32(d, jump) || jump < 0.0f)) {
            return JS_ThrowRangeError(ctx, "moveCharacter jump must be a finite number >= 0");
        }
    }
    if (e.has<ecs::CharacterController>()) {
        e.set<ecs::CharacterInput>({.velocity = {v[0], 0.0f, v[2]}, .jump_speed = jump});
    }
    return JS_UNDEFINED;
}

JSValue js_yr_get_character_state(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv) {
    flecs::entity e;
    if (JSValue r = resolve_own_entity(ctx, argc, argv, e); JS_IsException(r)) return r;
    if (!e.has<ecs::CharacterController>()) {
        return JS_UNDEFINED;
    }
    const ecs::CharacterState s = e.has<ecs::CharacterState>() ? e.get<ecs::CharacterState>() : ecs::CharacterState{};
    JSValue obj = JS_NewObject(ctx);
    JS_SetPropertyStr(ctx, obj, "grounded", JS_NewBool(ctx, s.grounded));
    JS_SetPropertyStr(ctx, obj, "onSteepSlope", JS_NewBool(ctx, s.on_steep_slope));
    JS_SetPropertyStr(ctx, obj, "velocity", vec3_to_js(ctx, s.velocity));
    JS_SetPropertyStr(ctx, obj, "groundNormal", vec3_to_js(ctx, s.ground_normal));
    return obj;
}

JSValue js_yr_set_character_enabled(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv) {
    flecs::entity e;
    if (JSValue r = resolve_own_entity(ctx, argc, argv, e); JS_IsException(r)) return r;
    if (e.has<ecs::CharacterController>()) {
        ecs::CharacterController cc = e.get<ecs::CharacterController>();
        cc.enabled = argc > 1 && JS_ToBool(ctx, argv[1]) > 0;
        e.set<ecs::CharacterController>(cc);
    }
    return JS_UNDEFINED;
}

JSValue js_yr_raycast(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv) {
    auto* bridge = get_bridge(ctx);
    std::array<f32, 3> origin{};
    std::array<f32, 3> dir{};
    f32 max_dist = 0.0f;
    u32 mask = 0;
    if (argc < 4 || !read_vec3_value(ctx, argv[1], origin) || !read_vec3_value(ctx, argv[2], dir) ||
        !read_arg_f32(ctx, argc, argv, 3, max_dist) || !read_layer_mask(ctx, argc, argv, 4, mask)) {
        return JS_ThrowTypeError(ctx, "raycast requires (origin: Vec3, dir: Vec3, maxDist, layerMask?) "
                                      "with finite numbers");
    }
    JSValue obj = JS_NewObject(ctx);
    ScriptRayHit hit{};
    const bool usable = bridge != nullptr && bridge->scene_query != nullptr && max_dist > 0.0f &&
                        (dir[0] != 0.0f || dir[1] != 0.0f || dir[2] != 0.0f);
    if (usable) {
        hit = bridge->scene_query->raycast(origin, dir, max_dist, mask, caller_entity(ctx, argc, argv));
    }
    JS_SetPropertyStr(ctx, obj, "hit", JS_NewBool(ctx, hit.hit));
    if (hit.hit) {
        if (bridge->active_world != nullptr && hit.entity_id != 0) {
            const std::string id = scene_entity_id(flecs::entity(bridge->active_world->raw(), hit.entity_id));
            if (!id.empty()) {
                JS_SetPropertyStr(ctx, obj, "entity", JS_NewStringLen(ctx, id.data(), id.size()));
            }
        }
        JS_SetPropertyStr(ctx, obj, "point", vec3_to_js(ctx, hit.point));
        JS_SetPropertyStr(ctx, obj, "normal", vec3_to_js(ctx, hit.normal));
        JS_SetPropertyStr(ctx, obj, "distance", JS_NewFloat64(ctx, static_cast<double>(hit.distance)));
    }
    return obj;
}

JSValue js_yr_overlap_sphere(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv) {
    auto* bridge = get_bridge(ctx);
    std::array<f32, 3> center{};
    f32 radius = 0.0f;
    u32 mask = 0;
    if (argc < 3 || !read_vec3_value(ctx, argv[1], center) || !read_arg_f32(ctx, argc, argv, 2, radius) ||
        !read_layer_mask(ctx, argc, argv, 3, mask)) {
        return JS_ThrowTypeError(ctx, "overlapSphere requires (center: Vec3, radius, layerMask?) "
                                      "with finite numbers");
    }
    std::vector<std::string> ids;
    if (bridge != nullptr && bridge->scene_query != nullptr && bridge->active_world != nullptr && radius > 0.0f) {
        for (const u64 eid : bridge->scene_query->overlap_sphere(center, radius, mask,
                                                                  caller_entity(ctx, argc, argv))) {
            std::string id = scene_entity_id(flecs::entity(bridge->active_world->raw(), eid));
            if (!id.empty()) {
                ids.push_back(std::move(id));
            }
        }
    }
    std::ranges::sort(ids);
    ids.erase(std::unique(ids.begin(), ids.end()), ids.end());
    JSValue arr = JS_NewArray(ctx);
    for (uint32_t i = 0; i < ids.size(); ++i) {
        JS_SetPropertyUint32(ctx, arr, i, JS_NewStringLen(ctx, ids[i].data(), ids[i].size()));
    }
    return arr;
}

constexpr f32 kMaxHighlightColor = 10.0f;
constexpr f32 kMaxHighlightIntensity = 100.0f;

/// D3: any MeshRenderer entity may be highlighted (render-only, never serialized).
JSValue js_yr_set_highlight(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv) {
    auto* bridge = get_bridge(ctx);
    if (bridge == nullptr || bridge->active_world == nullptr) {
        return JS_ThrowInternalError(ctx, "No active ECS world bound to script context");
    }
    if (argc < 1 || !JS_IsString(argv[0])) {
        return JS_ThrowTypeError(ctx, "setHighlight requires a scene entity id string");
    }
    const char* raw = JS_ToCString(ctx, argv[0]);
    if (raw == nullptr) {
        return JS_EXCEPTION;
    }
    const std::string id(raw);
    JS_FreeCString(ctx, raw);
    ecs::Highlight h{};
    const JSValueConst opts = argc > 2 ? argv[2] : JS_UNDEFINED;
    if (JS_IsObject(opts)) {
        bool ok = read_vec3_property(ctx, opts, "color", h.color);
        ScopedJsValue v(ctx, JS_GetPropertyStr(ctx, opts, "intensity"));
        double d = 0.0;
        if (ok && !JS_IsUndefined(v.get())) {
            ok = JS_ToFloat64(ctx, &d, v.get()) == 0 && to_finite_f32(d, h.intensity);
        }
        if (!ok || h.intensity < 0.0f || std::ranges::any_of(h.color, [](f32 c) { return c < 0.0f; })) {
            return JS_ThrowRangeError(ctx, "setHighlight color/intensity must be finite and non-negative");
        }
        // Finite caps: an extreme emissive would poison TAA history and bloom for many frames.
        for (f32& c : h.color) {
            c = std::min(c, kMaxHighlightColor);
        }
        h.intensity = std::min(h.intensity, kMaxHighlightIntensity);
    }
    const flecs::entity e = bridge->active_world->raw().lookup(id.c_str());
    if (!e.is_valid() || !e.is_alive() || !e.has<ecs::MeshRenderer>()) {
        return JS_UNDEFINED; // unknown or non-renderable id: nothing to highlight
    }
    if (argc > 1 && JS_ToBool(ctx, argv[1]) > 0) {
        e.set<ecs::Highlight>(h);
    } else {
        e.remove<ecs::Highlight>();
    }
    return JS_UNDEFINED;
}

constexpr const char* kPhysicsJs = R"js(
(function(base) {
    globalThis.__yr_create_context = function(entityId, props) {
        var c = base(entityId, props);
        c.moveCharacter = function(v, o) { __yr_move_character(entityId, v, o); };
        c.getCharacterState = function() { return __yr_get_character_state(entityId); };
        c.setCharacterEnabled = function(v) { __yr_set_character_enabled(entityId, !!v); };
        c.raycast = function(origin, dir, maxDist, layerMask) {
            return __yr_raycast(entityId, origin, dir, Number(maxDist), layerMask);
        };
        c.overlapSphere = function(center, radius, layerMask) {
            return __yr_overlap_sphere(entityId, center, Number(radius), layerMask);
        };
        c.setHighlight = function(id, on, o) { __yr_set_highlight(String(id), !!on, o); };
        return c;
    };
})(globalThis.__yr_create_context);
)js";

} // namespace

std::string scene_entity_id(flecs::entity e) {
    if (!e.is_valid() || !e.is_alive()) {
        return {};
    }
    const char* name = e.name().c_str();
    if (name == nullptr || *name == 0) {
        return {};
    }
    // Children resolve as "parent::child", which World::lookup (findTransform) accepts.
    return std::string(e.path("::", "").c_str());
}

Result<void> install_physics_bindings(JSContext* ctx) {
    struct Fn {
        const char* name;
        JSCFunction* fn;
        int length;
    };
    static constexpr Fn kFns[] = {
        {"__yr_move_character", js_yr_move_character, 3},
        {"__yr_get_character_state", js_yr_get_character_state, 1},
        {"__yr_set_character_enabled", js_yr_set_character_enabled, 2},
        {"__yr_raycast", js_yr_raycast, 5},
        {"__yr_overlap_sphere", js_yr_overlap_sphere, 4},
        {"__yr_set_highlight", js_yr_set_highlight, 3},
    };
    ScopedJsValue global(ctx, JS_GetGlobalObject(ctx));
    for (const Fn& f : kFns) {
        JS_SetPropertyStr(ctx, global.get(), f.name, JS_NewCFunction(ctx, f.fn, f.name, f.length));
    }
    ScopedJsValue res(ctx, JS_Eval(ctx, kPhysicsJs, std::strlen(kPhysicsJs), "<yr_bootstrap_physics>",
                                   JS_EVAL_TYPE_GLOBAL));
    if (JS_IsException(res.get())) {
        const ScriptDiagnostic diag = extract_js_exception(ctx, "<yr_bootstrap_physics>");
        return make_error(ErrorCode::CompilationError, "Failed to initialize QuickJS physics bindings",
                          diag.message);
    }
    return {};
}

} // namespace yr::script::detail
