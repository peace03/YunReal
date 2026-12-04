// ECR-U06/U03 ScriptContext members for photo mode and camera feel: time scale, post-process
// access to the first PostProcessVolume, render-only camera offsets and screenshot requests.
// Also ECR-G03 ctx.getFoliageStats() (render counters pushed by the host).
#include "script_internal.hpp"
#include "yunreal/ecs/components.hpp"

#include <glaze/glaze.hpp>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <string>
#include <utility>

namespace yr::script::detail {

namespace {

constexpr f32 kMaxTimeScale = 4.0f;
constexpr u32 kMinCaptureExtent = 16u;
constexpr u32 kMaxCaptureExtent = 8192u;
constexpr f32 kMaxOffsetMeters = 10.0f;
constexpr f32 kMaxOffsetDegrees = 180.0f;

[[nodiscard]] JsBridgeState* get_bridge(JSContext* ctx) noexcept {
    return static_cast<JsBridgeState*>(JS_GetContextOpaque(ctx));
}

[[nodiscard]] flecs::entity first_post_process_volume(JsBridgeState* bridge) {
    flecs::entity found;
    if (bridge != nullptr && bridge->active_world != nullptr) {
        bridge->active_world->raw().each([&](flecs::entity e, const ecs::PostProcessVolume&) {
            if (!found.is_valid()) {
                found = e;
            }
        });
    }
    return found;
}

[[nodiscard]] bool in_range(f32 v, f32 lo, f32 hi) noexcept {
    return std::isfinite(v) && v >= lo && v <= hi;
}

/// Ranges a script may set; everything else is rejected without touching the volume.
[[nodiscard]] bool valid_volume(const ecs::PostProcessVolume& v) noexcept {
    const bool base = in_range(v.bloom_intensity, 0.0f, 10.0f) && in_range(v.bloom_threshold, 0.0f, 100.0f) &&
                      in_range(v.exposure_ev, -20.0f, 20.0f) && in_range(v.fog_density, 0.0f, 10.0f) &&
                      in_range(v.fog_anisotropy, -0.99f, 0.99f) && in_range(v.gtao_radius, 0.0f, 100.0f) &&
                      in_range(v.gtao_intensity, 0.0f, 10.0f) && in_range(v.fog_max_distance, 0.0f, 100000.0f) &&
                      in_range(v.fog_height_falloff, 0.0f, 100.0f) && std::isfinite(v.fog_base_height) &&
                      in_range(v.aerial_perspective_strength, 0.0f, 100.0f) &&
                      in_range(v.tonemap_contrast, 0.0f, 4.0f) && in_range(v.tonemap_saturation, 0.0f, 4.0f) &&
                      v.tonemap_look <= 1u;
    const bool exposure = in_range(v.min_ev, -20.0f, 20.0f) && in_range(v.max_ev, v.min_ev + 0.5f, 24.0f) &&
                          in_range(v.adaptation_speed_up, 0.0f, 100.0f) &&
                          in_range(v.adaptation_speed_down, 0.0f, 100.0f) &&
                          in_range(v.histogram_low_percentile, 0.0f, 0.49f) &&
                          in_range(v.histogram_high_percentile, v.histogram_low_percentile + 0.01f, 1.0f);
    const bool camera = in_range(v.focus_distance_m, 0.01f, 100000.0f) && in_range(v.aperture_f_stop, 0.5f, 64.0f) &&
                        in_range(v.sensor_height_mm, 1.0f, 100.0f) && in_range(v.shutter_angle_deg, 0.0f, 360.0f);
    const bool finish = in_range(v.lens_flare_intensity, 0.0f, 10.0f) && in_range(v.vignette_intensity, 0.0f, 1.0f) &&
                        in_range(v.chromatic_aberration, 0.0f, 0.05f) && in_range(v.lut_intensity, 0.0f, 1.0f) &&
                        std::ranges::all_of(v.white_balance, [](f32 c) { return in_range(c, 0.0f, 4.0f); }) &&
                        v.lut_texture.size() <= 1024u;
    return base && exposure && camera && finish;
}

JSValue js_yr_set_time_scale(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv) {
    double d = 0.0;
    if (argc < 1 || JS_ToFloat64(ctx, &d, argv[0]) != 0 || !std::isfinite(d)) {
        return JS_ThrowRangeError(ctx, "setTimeScale requires a finite number (0..4)");
    }
    if (auto* bridge = get_bridge(ctx)) {
        bridge->time_scale = std::clamp(static_cast<f32>(d), 0.0f, kMaxTimeScale);
    }
    return JS_UNDEFINED;
}

JSValue js_yr_get_time_scale(JSContext* ctx, JSValueConst, int, JSValueConst*) {
    const auto* bridge = get_bridge(ctx);
    return JS_NewFloat64(ctx, bridge != nullptr ? bridge->time_scale : 1.0);
}

JSValue js_yr_get_unscaled_dt(JSContext* ctx, JSValueConst, int, JSValueConst*) {
    const auto* bridge = get_bridge(ctx);
    return JS_NewFloat64(ctx, bridge != nullptr ? bridge->unscaled_dt : 0.0);
}

JSValue js_yr_get_post_process(JSContext* ctx, JSValueConst, int, JSValueConst*) {
    const flecs::entity e = first_post_process_volume(get_bridge(ctx));
    if (!e.is_valid()) {
        return JS_UNDEFINED;
    }
    std::string json;
    if (glz::write_json(e.get<ecs::PostProcessVolume>(), json)) {
        return JS_ThrowInternalError(ctx, "getPostProcess: serialization failed");
    }
    return JS_ParseJSON(ctx, json.c_str(), json.size(), "<post_process>");
}

JSValue js_yr_set_post_process(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv) {
    const flecs::entity e = first_post_process_volume(get_bridge(ctx));
    if (!e.is_valid() || argc < 1 || !JS_IsObject(argv[0]) || JS_IsArray(argv[0])) {
        return JS_FALSE;
    }
    ScopedJsValue json_val(ctx, JS_JSONStringify(ctx, argv[0], JS_UNDEFINED, JS_UNDEFINED));
    if (JS_IsException(json_val.get())) {
        return JS_EXCEPTION;
    }
    const char* raw = JS_ToCString(ctx, json_val.get());
    if (raw == nullptr) {
        return JS_EXCEPTION;
    }
    const std::string json(raw);
    JS_FreeCString(ctx, raw);
    // Partial update: only the given keys change; unknown keys or wrong types fail the read.
    ecs::PostProcessVolume updated = e.get<ecs::PostProcessVolume>();
    if (glz::read_json(updated, json) || !valid_volume(updated)) {
        return JS_FALSE;
    }
    e.set<ecs::PostProcessVolume>(updated);
    return JS_TRUE;
}

JSValue js_yr_set_camera_offset(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv) {
    flecs::entity e;
    if (JSValue r = resolve_own_entity(ctx, argc, argv, e); JS_IsException(r)) return r;
    ecs::CameraOffset offset{};
    const JSValueConst opts = argc > 1 ? argv[1] : JS_UNDEFINED;
    if (JS_IsObject(opts)) {
        if (!read_vec3_property(ctx, opts, "position", offset.position) ||
            !read_vec3_property(ctx, opts, "rotationDeg", offset.rotation_deg)) {
            return JS_ThrowTypeError(ctx, "setCameraOffset position/rotationDeg must be finite [x, y, z]");
        }
    }
    for (f32& v : offset.position) v = std::clamp(v, -kMaxOffsetMeters, kMaxOffsetMeters);
    for (f32& v : offset.rotation_deg) v = std::clamp(v, -kMaxOffsetDegrees, kMaxOffsetDegrees);
    const auto is_zero = [](const std::array<f32, 3>& a) { return a[0] == 0.0f && a[1] == 0.0f && a[2] == 0.0f; };
    if (is_zero(offset.position) && is_zero(offset.rotation_deg)) {
        e.remove<ecs::CameraOffset>();
    } else {
        e.set<ecs::CameraOffset>(offset);
    }
    return JS_UNDEFINED;
}

/// Optional integer option in [kMinCaptureExtent, kMaxCaptureExtent].
[[nodiscard]] bool read_extent(JSContext* ctx, JSValueConst opts, const char* name, u32& out) {
    ScopedJsValue v(ctx, JS_GetPropertyStr(ctx, opts, name));
    if (JS_IsUndefined(v.get())) {
        return true;
    }
    double d = 0.0;
    if (!JS_IsNumber(v.get()) || JS_ToFloat64(ctx, &d, v.get()) != 0 || d != std::floor(d) ||
        d < kMinCaptureExtent || d > kMaxCaptureExtent) {
        return false;
    }
    out = static_cast<u32>(d);
    return true;
}

JSValue js_yr_capture_screenshot(JSContext* ctx, JSValueConst, int argc, JSValueConst* argv) {
    auto* bridge = get_bridge(ctx);
    // Screenshots go to the project's folder: without a connected project there is nowhere to go.
    if (bridge == nullptr || bridge->user_store == nullptr || bridge->screenshot_request.has_value()) {
        return JS_FALSE;
    }
    ScriptScreenshotRequest req{};
    const JSValueConst opts = argc > 0 ? argv[0] : JS_UNDEFINED;
    if (!JS_IsUndefined(opts)) {
        if (!JS_IsObject(opts) || !read_extent(ctx, opts, "width", req.width) ||
            !read_extent(ctx, opts, "height", req.height)) {
            return JS_FALSE;
        }
        ScopedJsValue fmt(ctx, JS_GetPropertyStr(ctx, opts, "format"));
        if (!JS_IsUndefined(fmt.get())) {
            const char* f = JS_IsString(fmt.get()) ? JS_ToCString(ctx, fmt.get()) : nullptr;
            const bool png = f != nullptr && std::strcmp(f, "png") == 0;
            if (f != nullptr) JS_FreeCString(ctx, f);
            if (!png) {
                return JS_FALSE;
            }
        }
        ScopedJsValue hide(ctx, JS_GetPropertyStr(ctx, opts, "hideUI"));
        if (!JS_IsUndefined(hide.get())) {
            req.hide_ui = JS_ToBool(ctx, hide.get()) > 0;
        }
    }
    bridge->screenshot_request = req;
    return JS_TRUE;
}

JSValue js_yr_get_foliage_stats(JSContext* ctx, JSValueConst, int, JSValueConst*) {
    const auto* bridge = get_bridge(ctx);
    const ScriptFoliageStats s = bridge != nullptr ? bridge->foliage_stats : ScriptFoliageStats{};
    JSValue o = JS_NewObject(ctx);
    JS_SetPropertyStr(ctx, o, "valid", JS_NewBool(ctx, s.valid));
    const std::pair<const char*, u32> fields[] = {
        {"totalInstances", s.total_instances},   {"visibleInstances", s.visible_instances},
        {"culledInstances", s.culled_instances}, {"lod0Instances", s.lod_instances[0]},
        {"lod1Instances", s.lod_instances[1]},   {"impostorInstances", s.lod_instances[2]},
        {"phase1Rejected", s.phase1_rejected},   {"phase2Recovered", s.phase2_recovered},
        {"shadowCasters", s.shadow_casters},     {"drawCalls", s.draw_calls},
        {"shadowDrawCalls", s.shadow_draw_calls},
    };
    for (const auto& [name, v] : fields) JS_SetPropertyStr(ctx, o, name, JS_NewUint32(ctx, v));
    return o;
}

constexpr const char* kPhotoJs = R"js(
(function(base) {
    globalThis.__yr_create_context = function(entityId, props) {
        var c = base(entityId, props);
        c.setTimeScale = function(s) { __yr_set_time_scale(Number(s)); };
        Object.defineProperty(c, "timeScale", { get: function() { return __yr_get_time_scale(); }, enumerable: true });
        Object.defineProperty(c, "unscaledDt", { get: function() { return __yr_get_unscaled_dt(); }, enumerable: true });
        c.getPostProcess = function() { return __yr_get_post_process(); };
        c.setPostProcess = function(v) { return __yr_set_post_process(v); };
        c.setCameraOffset = function(o) { __yr_set_camera_offset(entityId, o); };
        c.captureScreenshot = function(o) { return __yr_capture_screenshot(o); };
        c.getFoliageStats = function() { return __yr_get_foliage_stats(); };
        return c;
    };
})(globalThis.__yr_create_context);
)js";

} // namespace

Result<void> install_photo_bindings(JSContext* ctx) {
    struct Fn {
        const char* name;
        JSCFunction* fn;
        int length;
    };
    static constexpr Fn kFns[] = {
        {"__yr_set_time_scale", js_yr_set_time_scale, 1},
        {"__yr_get_time_scale", js_yr_get_time_scale, 0},
        {"__yr_get_unscaled_dt", js_yr_get_unscaled_dt, 0},
        {"__yr_get_post_process", js_yr_get_post_process, 0},
        {"__yr_set_post_process", js_yr_set_post_process, 1},
        {"__yr_set_camera_offset", js_yr_set_camera_offset, 2},
        {"__yr_capture_screenshot", js_yr_capture_screenshot, 1},
        {"__yr_get_foliage_stats", js_yr_get_foliage_stats, 0},
    };
    ScopedJsValue global(ctx, JS_GetGlobalObject(ctx));
    for (const Fn& f : kFns) {
        JS_SetPropertyStr(ctx, global.get(), f.name, JS_NewCFunction(ctx, f.fn, f.name, f.length));
    }
    ScopedJsValue res(ctx, JS_Eval(ctx, kPhotoJs, std::strlen(kPhotoJs), "<yr_bootstrap_photo>",
                                   JS_EVAL_TYPE_GLOBAL));
    if (JS_IsException(res.get())) {
        const ScriptDiagnostic diag = extract_js_exception(ctx, "<yr_bootstrap_photo>");
        return make_error(ErrorCode::CompilationError, "Failed to initialize QuickJS photo bindings",
                          diag.message);
    }
    return {};
}

} // namespace yr::script::detail
