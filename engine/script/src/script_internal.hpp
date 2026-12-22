#pragma once

#include "yunreal/core/result.hpp"
#include "yunreal/ecs/world.hpp"
#include "yunreal/script/script_engine.hpp"

#if defined(_MSC_VER)
#pragma warning(push)
#pragma warning(disable : 4100 4244 4267)
#endif
#include <quickjs.h>
#if defined(_MSC_VER)
#pragma warning(pop)
#endif

#include <array>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace yr::script::detail {

[[nodiscard]] std::string path_to_utf8(const std::filesystem::path& path);
[[nodiscard]] std::filesystem::path path_from_utf8(std::string_view utf8);
[[nodiscard]] std::string normalize_path_key(const std::filesystem::path& path);
[[nodiscard]] std::filesystem::path resolve_sdk_dir(const std::filesystem::path& configured,
                                                    const std::filesystem::path& hint_entry);

struct BundleOutput {
    std::string js_code;
    std::vector<ScriptDiagnostic> diagnostics;
    f64 bundle_ms = 0.0;
    /// Absolute UTF-8 paths of project modules the entry imports (entry and node_modules excluded).
    std::vector<std::string> deps;
    /// False when the dependency list could not be determined; callers keep the previous one.
    bool deps_valid = false;
};

struct DaemonRequest {
    u64 id = 0;
    std::string entry;
    std::string sdkDir;
};

struct DaemonMessage {
    std::string file;
    u32 line = 0;
    u32 column = 0;
    std::string text;
};

struct DaemonResponse {
    u64 id = 0;
    bool ok = false;
    std::string code;
    std::vector<DaemonMessage> errors;
    std::vector<DaemonMessage> warnings;
    std::optional<std::vector<std::string>> deps; // absent = unknown (keep previous watches)
};

class TsBundler {
public:
    explicit TsBundler(std::filesystem::path configured_sdk_dir);
    ~TsBundler();

    TsBundler(const TsBundler&) = delete;
    TsBundler& operator=(const TsBundler&) = delete;

    [[nodiscard]] Result<BundleOutput> bundle(const std::filesystem::path& ts_entry_path);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

[[nodiscard]] std::vector<ScriptDiagnostic> parse_esbuild_stderr(std::string_view stderr_text,
                                                                 std::string_view fallback_file);

/// Extracts project-module dependencies from an esbuild metafile JSON. Input keys are relative to
/// `working_dir`; the entry itself, node_modules and non-file inputs are skipped.
/// nullopt when the metafile is missing or malformed.
[[nodiscard]] std::optional<std::vector<std::string>> parse_esbuild_metafile_deps(
    std::string_view metafile_json,
    const std::filesystem::path& working_dir,
    const std::filesystem::path& entry);

[[nodiscard]] Result<void> generate_yunreal_dts(const std::filesystem::path& output_dts_path);

struct JsBridgeState {
    ecs::World* active_world = nullptr;
    flecs::entity_t active_entity_id = 0;
    std::vector<ScriptDiagnostic>* diagnostics = nullptr;
    /// Lower-case names of keys currently held (set by the host each frame).
    std::vector<std::string> pressed_keys;
    /// Pointer state (window client coordinates); wheel_* is cleared after each step_update.
    f32 mouse_x = 0.0f;
    f32 mouse_y = 0.0f;
    u32 mouse_buttons = 0;
    f32 wheel_x = 0.0f;
    f32 wheel_y = 0.0f;
    /// Relative motion, accumulated like the wheel and cleared after each step_update.
    f32 mouse_dx = 0.0f;
    f32 mouse_dy = 0.0f;
    /// Host-drained request queues (take_audio_requests / take_hud_commands / ...).
    std::vector<ScriptAudioRequest> audio_requests;
    std::vector<ScriptHudCommand> hud_commands;
    std::optional<bool> mouse_lock_request;
    /// Host scene query provider for ctx.raycast / ctx.overlapSphere (non-owning, may be null).
    const IScriptSceneQuery* scene_query = nullptr;
    /// Host services for ctx.save / ctx.settings / ctx.input (non-owning, may be null).
    platform::UserStore* user_store = nullptr;
    platform::InputActionSystem* input = nullptr;
    bool quit_requested = false;
    bool quit_on_escape = true;
    /// ctx.setWind on an entity without WindSettings warned (once per engine: it is a silent
    /// no-op otherwise, and wind is global, so scripts on a camera easily miss it).
    bool warned_set_wind = false;
    std::optional<ScriptRumbleRequest> rumble_request;
    /// ECR-U06 photo mode: script-set time scale (0..4), the real dt of the current step and a
    /// pending ctx.captureScreenshot request (one at a time).
    f32 time_scale = 1.0f;
    f32 unscaled_dt = 0.0f;
    std::optional<ScriptScreenshotRequest> screenshot_request;
    /// ECR-G03 ctx.getFoliageStats() (host-pushed after each rendered frame).
    ScriptFoliageStats foliage_stats;
    /// ECR-U01 ctx.ui commands (bounded; see quickjs_bindings_ui.cpp).
    std::vector<ScriptUiCommand> ui_commands;
    /// Item 221 ctx.coro clock (advanced once per step_update) and the pending wait count.
    u64 coro_frame = 0;
    f64 coro_time = 0.0;
    f64 coro_unscaled_time = 0.0;
    u32 coro_pending = 0;
};

class ScopedJsValue {
public:
    ScopedJsValue() noexcept = default;
    ScopedJsValue(JSContext* ctx, JSValue val) noexcept : ctx_(ctx), val_(val) {}

    ~ScopedJsValue() {
        reset();
    }

    ScopedJsValue(const ScopedJsValue&) = delete;
    ScopedJsValue& operator=(const ScopedJsValue&) = delete;

    ScopedJsValue(ScopedJsValue&& other) noexcept : ctx_(other.ctx_), val_(other.val_) {
        other.ctx_ = nullptr;
        other.val_ = JS_UNDEFINED;
    }

    ScopedJsValue& operator=(ScopedJsValue&& other) noexcept {
        if (this != &other) {
            reset();
            ctx_ = other.ctx_;
            val_ = other.val_;
            other.ctx_ = nullptr;
            other.val_ = JS_UNDEFINED;
        }
        return *this;
    }

    void reset() noexcept {
        if (ctx_ != nullptr) {
            JS_FreeValue(ctx_, val_);
            ctx_ = nullptr;
            val_ = JS_UNDEFINED;
        }
    }

    [[nodiscard]] JSValue get() const noexcept {
        return val_;
    }

    [[nodiscard]] JSValue release() noexcept {
        JSValue out = val_;
        ctx_ = nullptr;
        val_ = JS_UNDEFINED;
        return out;
    }

    [[nodiscard]] bool is_valid() const noexcept {
        return ctx_ != nullptr;
    }

private:
    JSContext* ctx_ = nullptr;
    JSValue val_ = JS_UNDEFINED;
};

[[nodiscard]] Result<void> install_quickjs_bindings(JSContext* ctx, JsBridgeState* state);
/// Registers the ECR-03 component/audio/HUD/mouse-lock ctx methods (quickjs_bindings_components.cpp).
[[nodiscard]] Result<void> install_component_bindings(JSContext* ctx);
/// Registers the ECR-U04/U05 character/query/highlight ctx methods (quickjs_bindings_physics.cpp).
[[nodiscard]] Result<void> install_physics_bindings(JSContext* ctx);
/// Registers the ECR-U07/U02 ctx.save / settings / input / quit members
/// (quickjs_bindings_persistence_input.cpp).
[[nodiscard]] Result<void> install_persistence_input_bindings(JSContext* ctx);
/// Registers the ECR-U06/U03 time scale / post-process / camera offset / screenshot members
/// (quickjs_bindings_photo.cpp).
[[nodiscard]] Result<void> install_photo_bindings(JSContext* ctx);
/// Registers the ECR-U01 ctx.ui members (quickjs_bindings_ui.cpp).
[[nodiscard]] Result<void> install_ui_bindings(JSContext* ctx);
/// Registers the item 221 ctx.coro members (quickjs_bindings_coro.cpp).
[[nodiscard]] Result<void> install_coro_bindings(JSContext* ctx);
/// Applies the stored input.* settings (sensitivity, invert_y, binding overrides) to state.input.
void apply_input_settings(JsBridgeState& state);
/// End of one simulation step: persists a finished rebind, then consumes input edges/deltas.
void end_input_step(JsBridgeState& state);
/// Resolves argv[0] to the script's own live entity. Returns JS_EXCEPTION after throwing.
[[nodiscard]] JSValue resolve_own_entity(JSContext* ctx, int argc, JSValueConst* argv, flecs::entity& out);
/// Narrows a JS number to a finite f32; a finite double such as 1e308 still overflows to Inf.
[[nodiscard]] bool to_finite_f32(double d, f32& out);
/// Scene id string of an entity ("parent::child" for children; World::lookup round-trips it),
/// empty for unnamed or dead entities.
[[nodiscard]] std::string scene_entity_id(flecs::entity e);
[[nodiscard]] bool extract_entity_id(JSContext* ctx, JSValueConst val, flecs::entity_t& out_id);
[[nodiscard]] bool read_vec3_property(JSContext* ctx,
                                      JSValueConst obj,
                                      const char* prop_name,
                                      std::array<f32, 3>& out_vec);
[[nodiscard]] ScriptDiagnostic extract_js_exception(JSContext* ctx, std::string_view fallback_file);

struct LoadedModule {
    std::filesystem::path source_path;
    std::string source_utf8;
    ScopedJsValue module_obj;
    ScopedJsValue on_init;
    ScopedJsValue on_fixed_update;
    ScopedJsValue on_update;
    ScopedJsValue on_destroy;
    ScopedJsValue on_hot_reload;
};

enum class HookKind {
    Init,
    FixedUpdate,
    Update,
    Destroy,
    HotReload,
};

[[nodiscard]] Result<LoadedModule> eval_and_validate_module(
    JSContext* ctx,
    const std::filesystem::path& source_path,
    std::string_view path_utf8,
    std::string_view bundled_js,
    std::vector<ScriptDiagnostic>& diagnostics);

[[nodiscard]] Result<void> invoke_loaded_module_hook(
    JSContext* ctx,
    LoadedModule& mod,
    flecs::entity_t entity_id,
    JSValueConst props_val,
    HookKind kind,
    f32 dt,
    std::vector<ScriptDiagnostic>& diagnostics);

} // namespace yr::script::detail
