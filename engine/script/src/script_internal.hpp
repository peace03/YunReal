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

#include <filesystem>
#include <memory>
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
