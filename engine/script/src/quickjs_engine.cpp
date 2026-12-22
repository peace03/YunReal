#include "script_internal.hpp"
#include "yunreal/ecs/components.hpp"
#include "yunreal/platform/file_watch.hpp"

#include <chrono>
#include <cmath>
#include <format>
#include <algorithm>
#include <exception>
#include <optional>
#include <set>
#include <unordered_map>
#include <utility>
#include <vector>

namespace yr::script {

namespace {

struct ScopedActiveWorld {
    detail::JsBridgeState& state;
    ecs::World* previous;
    ScopedActiveWorld(detail::JsBridgeState& s, ecs::World* world) noexcept
        : state(s), previous(s.active_world) {
        state.active_world = world;
    }
    ~ScopedActiveWorld() {
        state.active_world = previous;
    }
};

struct ScopedActiveEntity {
    detail::JsBridgeState& state;
    flecs::entity_t previous;
    ScopedActiveEntity(detail::JsBridgeState& s, flecs::entity_t id) noexcept
        : state(s), previous(s.active_entity_id) {
        state.active_entity_id = id;
    }
    ~ScopedActiveEntity() {
        state.active_entity_id = previous;
    }
};

struct ExecutionGuard {
    bool active = false;
    std::chrono::steady_clock::time_point deadline{};
};

int js_interrupt_handler(JSRuntime*, void* opaque) noexcept {
    const auto* guard = static_cast<const ExecutionGuard*>(opaque);
    if (!guard || !guard->active) {
        return 0;
    }
    return std::chrono::steady_clock::now() > guard->deadline ? 1 : 0;
}

struct ScopedExecTimeout {
    ExecutionGuard& guard;
    ScopedExecTimeout(ExecutionGuard& g, std::chrono::milliseconds budget) noexcept
        : guard(g) {
        guard.deadline = std::chrono::steady_clock::now() + budget;
        guard.active = true;
    }
    ~ScopedExecTimeout() {
        guard.active = false;
    }
};

struct EntityScriptBinding {
    flecs::entity_t entity_id = 0;
    std::string module_key;
    std::string props_json;
    detail::ScopedJsValue props_val;
    bool initialized = false;
};

class QuickJsScriptEngine final : public IScriptEngine {
public:
    explicit QuickJsScriptEngine(ScriptEngineDesc desc)
        : desc_(std::move(desc)), bundler_(desc_.ts_sdk_dir) {}

    ~QuickJsScriptEngine() override {
        shutdown_runtime();
    }

    [[nodiscard]] Result<void> init() {
        rt_ = JS_NewRuntime();
        if (rt_ == nullptr) {
            return make_error(ErrorCode::OutOfMemory, "Failed to allocate QuickJS-NG JSRuntime");
        }
        if (desc_.memory_limit_bytes > 0) {
            JS_SetMemoryLimit(rt_, static_cast<size_t>(desc_.memory_limit_bytes));
        }
        JS_SetMaxStackSize(rt_, 1024u * 1024u);

        ctx_ = JS_NewContext(rt_);
        if (ctx_ == nullptr) {
            shutdown_runtime();
            return make_error(ErrorCode::OutOfMemory, "Failed to allocate QuickJS-NG JSContext");
        }

        JS_SetInterruptHandler(rt_, js_interrupt_handler, &exec_guard_);

        bridge_.diagnostics = &diagnostics_;
        if (auto bind_res = detail::install_quickjs_bindings(ctx_, &bridge_); !bind_res) {
            shutdown_runtime();
            return bind_res;
        }
        return {};
    }

    void set_pressed_keys(std::vector<std::string> keys) override {
        bridge_.pressed_keys = std::move(keys);
    }

    void set_mouse_state(const ScriptMouseState& state) override {
        bridge_.mouse_x = state.x;
        bridge_.mouse_y = state.y;
        bridge_.mouse_buttons = state.buttons;
        bridge_.wheel_x += state.wheel_x;
        bridge_.wheel_y += state.wheel_y;
        bridge_.mouse_dx += state.dx;
        bridge_.mouse_dy += state.dy;
    }

    std::vector<ScriptAudioRequest> take_audio_requests() override {
        return std::exchange(bridge_.audio_requests, {});
    }

    std::vector<ScriptHudCommand> take_hud_commands() override {
        return std::exchange(bridge_.hud_commands, {});
    }

    std::optional<bool> take_mouse_lock_request() override {
        return std::exchange(bridge_.mouse_lock_request, std::nullopt);
    }

    void set_scene_query(const IScriptSceneQuery* query) override {
        bridge_.scene_query = query;
    }

    void set_host_services(platform::UserStore* store, platform::InputActionSystem* input) override {
        bridge_.user_store = store;
        bridge_.input = input;
        detail::apply_input_settings(bridge_);
    }

    bool quit_requested() const noexcept override {
        return bridge_.quit_requested;
    }

    bool quit_on_escape() const noexcept override {
        return bridge_.quit_on_escape;
    }

    std::optional<ScriptRumbleRequest> take_rumble_request() override {
        return std::exchange(bridge_.rumble_request, std::nullopt);
    }

    f32 time_scale() const noexcept override {
        return bridge_.time_scale;
    }

    void set_time_scale(f32 scale) override {
        bridge_.time_scale = std::isfinite(scale) ? std::clamp(scale, 0.0f, 4.0f) : 1.0f;
    }

    void set_unscaled_dt(f32 seconds) override {
        bridge_.unscaled_dt = std::isfinite(seconds) ? std::max(seconds, 0.0f) : 0.0f;
    }

    void set_foliage_stats(const ScriptFoliageStats& stats) override {
        bridge_.foliage_stats = stats;
    }

    std::vector<ScriptUiCommand> take_ui_commands() override {
        return std::exchange(bridge_.ui_commands, {});
    }

    std::optional<ScriptScreenshotRequest> take_screenshot_request() override {
        return std::exchange(bridge_.screenshot_request, std::nullopt);
    }

    Result<void> set_random_seed(u64 seed) override {
        // sfc32 seeded from the two 32-bit halves; warm-up rounds decorrelate small seeds.
        const std::string src = std::format(
            "(function(lo, hi) {{"
            " let a = lo >>> 0, b = hi >>> 0, c = (lo ^ 0x9E3779B9) >>> 0, d = (hi ^ 0x85EBCA6B) >>> 0;"
            " const next = function() {{"
            "  let t = (a + b) | 0; a = b ^ (b >>> 9); b = (c + (c << 3)) | 0;"
            "  c = (c << 21) | (c >>> 11); d = (d + 1) | 0; t = (t + d) | 0; c = (c + t) | 0;"
            "  return (t >>> 0) / 4294967296; }};"
            " for (let i = 0; i < 16; ++i) next();"
            " Math.random = next; }})({}, {});",
            static_cast<u32>(seed & 0xFFFFFFFFull), static_cast<u32>(seed >> 32u));
        detail::ScopedJsValue result(
            ctx_, JS_Eval(ctx_, src.c_str(), src.size(), "<yr_seed_rng>", JS_EVAL_TYPE_GLOBAL));
        if (JS_IsException(result.get())) {
            const ScriptDiagnostic diag = detail::extract_js_exception(ctx_, "<yr_seed_rng>");
            return make_error(ErrorCode::Unknown, "Failed to seed script RNG", diag.message);
        }
        return {};
    }

    Result<void> generate_sdk_dts(const std::filesystem::path& output_dts_path) override {
        return detail::generate_yunreal_dts(output_dts_path);
    }

    Result<ScriptReloadResult> bundle_and_load_module(const std::filesystem::path& ts_entry_path,
                                                      ecs::World& world) override {
        try {
            const auto total_t0 = std::chrono::steady_clock::now();
            const std::string key = detail::normalize_path_key(ts_entry_path);
            const std::string path_utf8 = detail::path_to_utf8(ts_entry_path);

            auto bundle_res = bundler_.bundle(ts_entry_path);
            if (!bundle_res) {
                diagnostics_.push_back(ScriptDiagnostic{
                    .file = path_utf8,
                    .line = 0,
                    .column = 0,
                    .message = bundle_res.error().message,
                    .is_error = true,
                });
                return std::unexpected(bundle_res.error());
            }

            bool has_bundle_errors = false;
            for (const auto& d : bundle_res->diagnostics) {
                diagnostics_.push_back(d);
                if (d.is_error) {
                    has_bundle_errors = true;
                }
            }
            if (has_bundle_errors) {
                const std::string first_msg = bundle_res->diagnostics.empty()
                                                  ? "TypeScript compilation failed"
                                                  : bundle_res->diagnostics.front().message;
                return make_error(ErrorCode::CompilationError,
                                  "TypeScript compilation failed: " + path_utf8, first_msg);
            }

            ScopedActiveWorld world_guard(bridge_, &world);
            const auto eval_t0 = std::chrono::steady_clock::now();
            Result<detail::LoadedModule> loaded = make_error(ErrorCode::Unknown, "Not evaluated");
            {
                ScopedExecTimeout eval_timeout(exec_guard_, std::chrono::milliseconds(2000));
                loaded = detail::eval_and_validate_module(
                    ctx_, ts_entry_path, path_utf8, bundle_res->js_code, diagnostics_);
            }
            if (!loaded) {
                return std::unexpected(loaded.error());
            }
            drain_pending_jobs();
            const auto eval_t1 = std::chrono::steady_clock::now();

            // Atomically replace module (previous module preserved on any failure above).
            modules_[key] = std::move(*loaded);

            if (desc_.enable_hot_reload) {
                if (!watched_keys_.contains(key)) {
                    if (!dep_entries_.contains(path_utf8)) {
                        watcher_.watch(path_utf8);
                    }
                    watched_keys_[key] = path_utf8;
                    watch_utf8_to_path_[path_utf8] = ts_entry_path;
                }
                if (bundle_res->deps_valid) { // unknown deps must not unwatch shared modules
                    update_watched_deps(key, std::move(bundle_res->deps));
                }
            }

            const auto total_t1 = std::chrono::steady_clock::now();
            ScriptReloadResult result;
            result.module_path = path_utf8;
            result.bundle_ms = bundle_res->bundle_ms;
            result.eval_ms = std::chrono::duration<f64, std::milli>(eval_t1 - eval_t0).count();
            result.total_ms = std::chrono::duration<f64, std::milli>(total_t1 - total_t0).count();
            result.diagnostics = std::move(bundle_res->diagnostics);
            return result;
        } catch (const std::exception& e) {
            return make_error(ErrorCode::Unknown,
                              "Unexpected exception while loading TypeScript module", e.what());
        }
    }

    Result<std::vector<ScriptReloadResult>> hot_reload_if_changed(ecs::World& world) override {
        try {
            std::vector<ScriptReloadResult> results;
            if (!desc_.enable_hot_reload) {
                return results;
            }
            // Changed entries plus every entry importing a changed module, each bundled once.
            std::vector<std::filesystem::path> to_reload;
            std::set<std::string> queued;
            auto enqueue = [&](const std::filesystem::path& entry) {
                if (queued.insert(detail::normalize_path_key(entry)).second) {
                    to_reload.push_back(entry);
                }
            };
            for (const std::string& path_utf8 : watcher_.poll_changes()) {
                const auto path_it = watch_utf8_to_path_.find(path_utf8);
                if (path_it != watch_utf8_to_path_.end()) {
                    enqueue(path_it->second);
                }
                if (const auto dep_it = dep_entries_.find(path_utf8); dep_it != dep_entries_.end()) {
                    for (const std::string& key : dep_it->second) {
                        enqueue(watch_utf8_to_path_.at(watched_keys_.at(key)));
                    }
                } else if (path_it == watch_utf8_to_path_.end()) {
                    enqueue(detail::path_from_utf8(path_utf8));
                }
            }
            results.reserve(to_reload.size());

            for (const std::filesystem::path& fs_path : to_reload) {
                const std::string path_utf8 = detail::path_to_utf8(fs_path);

                const std::size_t diag_before = diagnostics_.size();
                const auto t0 = std::chrono::steady_clock::now();
                auto reloaded = bundle_and_load_module(fs_path, world);
                if (reloaded) {
                    invoke_hot_reload_for_module(world, detail::normalize_path_key(fs_path));
                    results.push_back(std::move(*reloaded));
                } else {
                    const auto t1 = std::chrono::steady_clock::now();
                    ScriptReloadResult failed_res;
                    failed_res.module_path = path_utf8;
                    failed_res.total_ms =
                        std::chrono::duration<f64, std::milli>(t1 - t0).count();
                    for (std::size_t i = diag_before; i < diagnostics_.size(); ++i) {
                        failed_res.diagnostics.push_back(diagnostics_[i]);
                    }
                    results.push_back(std::move(failed_res));
                }
            }
            return results;
        } catch (const std::exception& e) {
            return make_error(ErrorCode::Unknown,
                              "Unexpected exception during script hot-reload", e.what());
        }
    }

    Result<void> attach_entity_script(ecs::World& world,
                                      flecs::entity entity,
                                      const std::filesystem::path& ts_entry_path,
                                      std::string_view props_json) override {
        try {
            if (!entity.is_valid() || !entity.is_alive()) {
                return make_error(ErrorCode::InvalidArgument,
                                  "Cannot attach script to invalid or dead entity");
            }

            const std::string key = detail::normalize_path_key(ts_entry_path);
            if (!modules_.contains(key)) {
                auto loaded = bundle_and_load_module(ts_entry_path, world);
                if (!loaded) {
                    return std::unexpected(loaded.error());
                }
            }

            const std::string props_str =
                props_json.empty() ? std::string("{}") : std::string(props_json);
            detail::ScopedJsValue parsed_props(
                ctx_, JS_ParseJSON(ctx_, props_str.c_str(), props_str.size(), "<props>"));
            if (JS_IsException(parsed_props.get())) {
                const ScriptDiagnostic diag = detail::extract_js_exception(ctx_, "<props>");
                diagnostics_.push_back(diag);
                return make_error(ErrorCode::ParseError, "Invalid script props JSON", diag.message);
            }

            entity.set<ecs::ScriptComponent>(ecs::ScriptComponent{
                .module_path = detail::path_to_utf8(ts_entry_path),
                .props_json = props_str,
                .enabled = true,
            });

            EntityScriptBinding binding;
            binding.entity_id = entity.id();
            binding.module_key = key;
            binding.props_json = props_str;
            binding.props_val = std::move(parsed_props);
            binding.initialized = false;
            bindings_[entity.id()] = std::move(binding);
            return {};
        } catch (const std::exception& e) {
            return make_error(ErrorCode::Unknown,
                              "Unexpected exception while attaching entity script", e.what());
        }
    }

    Result<void> step_on_init(ecs::World& world) override {
        return step_hook(world, detail::HookKind::Init, 0.0f);
    }

    Result<void> step_fixed_update(ecs::World& world, f32 fixed_dt) override {
        return step_hook(world, detail::HookKind::FixedUpdate, fixed_dt);
    }

    Result<void> step_update(ecs::World& world, f32 dt) override {
        // Item 221 ctx.coro: advance the script clock, resolve due waits before the onUpdate hooks.
        bridge_.coro_frame += 1;
        bridge_.coro_time += std::isfinite(dt) ? std::max(dt, 0.0f) : 0.0f;
        bridge_.coro_unscaled_time += bridge_.unscaled_dt;
        if (bridge_.coro_pending > 0) {
            ScopedActiveWorld world_guard(bridge_, &world);
            call_global("__yr_coro_tick", nullptr);
        }
        auto result = step_hook(world, detail::HookKind::Update, dt);
        // Wheel and relative motion are visible to one step only (fixed + update hooks).
        bridge_.wheel_x = bridge_.wheel_y = 0.0f;
        bridge_.mouse_dx = bridge_.mouse_dy = 0.0f;
        detail::end_input_step(bridge_);
        return result;
    }

    Result<void> detach_entity_script(ecs::World& world, flecs::entity entity) override {
        try {
            const auto it = bindings_.find(entity.id());
            Result<void> hook_res;
            if (it != bindings_.end()) {
                if (entity.is_valid() && entity.is_alive()) {
                    ScopedActiveWorld world_guard(bridge_, &world);
                    hook_res = invoke_entity_hook(it->second, detail::HookKind::Destroy, 0.0f);
                }
                bindings_.erase(it);
            }
            drop_coro_waits(entity.id());
            if (entity.is_valid() && entity.is_alive() && entity.has<ecs::ScriptComponent>()) {
                entity.remove<ecs::ScriptComponent>();
            }
            return hook_res;
        } catch (const std::exception& e) {
            return make_error(ErrorCode::Unknown,
                              "Unexpected exception while detaching entity script", e.what());
        }
    }

    std::vector<ScriptDiagnostic> poll_diagnostics() override {
        std::vector<ScriptDiagnostic> out;
        out.swap(diagnostics_);
        return out;
    }

private:
    void shutdown_runtime() noexcept {
        bindings_.clear();
        modules_.clear();
        if (rt_ != nullptr) {
            JS_RunGC(rt_);
        }
        if (ctx_ != nullptr) {
            JS_FreeContext(ctx_);
            ctx_ = nullptr;
        }
        if (rt_ != nullptr) {
            JS_FreeRuntime(rt_);
            rt_ = nullptr;
        }
    }

    /// Calls a bootstrap global with an optional number argument (exceptions become diagnostics).
    void call_global(const char* name, const f64* arg) {
        ScopedExecTimeout timeout(exec_guard_, std::chrono::milliseconds(250));
        detail::ScopedJsValue global(ctx_, JS_GetGlobalObject(ctx_));
        detail::ScopedJsValue fn(ctx_, JS_GetPropertyStr(ctx_, global.get(), name));
        if (JS_IsFunction(ctx_, fn.get())) {
            JSValue a = arg != nullptr ? JS_NewFloat64(ctx_, *arg) : JS_UNDEFINED;
            detail::ScopedJsValue res(ctx_, JS_Call(ctx_, fn.get(), global.get(), arg != nullptr ? 1 : 0, &a));
            if (JS_IsException(res.get())) diagnostics_.push_back(detail::extract_js_exception(ctx_, name));
        }
        drain_pending_jobs();
    }

    /// Item 221: waits of a detached / destroyed entity never resolve.
    void drop_coro_waits(flecs::entity_t id) {
        if (bridge_.coro_pending == 0 || ctx_ == nullptr) return;
        const f64 v = static_cast<f64>(id);
        call_global("__yr_coro_drop", &v);
    }

    void drain_pending_jobs() noexcept {
        if (rt_ == nullptr) {
            return;
        }
        JSContext* job_ctx = nullptr;
        for (int iter = 0; iter < 64; ++iter) {
            const int rc = JS_ExecutePendingJob(rt_, &job_ctx);
            if (rc <= 0) {
                break;
            }
        }
    }

    [[nodiscard]] Result<void> invoke_entity_hook(EntityScriptBinding& binding,
                                                  detail::HookKind kind,
                                                  f32 dt) {
        const auto mod_it = modules_.find(binding.module_key);
        if (mod_it == modules_.end()) {
            return {};
        }
        ScopedActiveEntity entity_guard(bridge_, binding.entity_id);
        ScopedExecTimeout hook_timeout(exec_guard_, std::chrono::milliseconds(250));
        auto hook_res = detail::invoke_loaded_module_hook(
            ctx_, mod_it->second, binding.entity_id, binding.props_val.get(), kind, dt, diagnostics_);
        drain_pending_jobs();
        return hook_res;
    }

    [[nodiscard]] Result<void> step_hook(ecs::World& world, detail::HookKind kind, f32 dt) {
        try {
            ScopedActiveWorld world_guard(bridge_, &world);
            std::vector<flecs::entity_t> ids;
            ids.reserve(bindings_.size());
            for (const auto& [id, _] : bindings_) {
                ids.push_back(id);
            }

            std::optional<Error> first_error;
            for (const flecs::entity_t id : ids) {
                auto it = bindings_.find(id);
                if (it == bindings_.end()) {
                    continue;
                }
                flecs::entity e = world.raw().entity(id);
                if (!e.is_valid() || !e.is_alive()) {
                    bindings_.erase(it);
                    drop_coro_waits(id);
                    continue;
                }
                if (e.has<ecs::ScriptComponent>() && !e.get<ecs::ScriptComponent>().enabled) {
                    continue;
                }
                if (kind == detail::HookKind::Init) {
                    if (it->second.initialized) {
                        continue;
                    }
                    it->second.initialized = true;
                }
                if (auto res = invoke_entity_hook(it->second, kind, dt); !res) {
                    if (!first_error.has_value()) {
                        first_error = res.error();
                    }
                }
            }
            if (first_error.has_value()) {
                return std::unexpected(*first_error);
            }
            return {};
        } catch (const std::exception& e) {
            return make_error(ErrorCode::Unknown,
                              "Unexpected exception during script lifecycle step", e.what());
        }
    }

    /// Replaces `key`'s dependency set after a successful bundle: newly imported modules start
    /// being watched, modules no entry imports any more are unwatched (entries stay watched).
    void update_watched_deps(const std::string& key, std::vector<std::string> deps) {
        for (std::string& d : deps) {
            d = detail::path_to_utf8(detail::path_from_utf8(d).lexically_normal());
        }
        std::ranges::sort(deps);
        deps.erase(std::ranges::unique(deps).begin(), deps.end());
        std::vector<std::string>& old = entry_deps_[key];
        for (const std::string& d : old) {
            if (std::ranges::binary_search(deps, d)) {
                continue;
            }
            const auto it = dep_entries_.find(d);
            if (it == dep_entries_.end()) {
                continue;
            }
            it->second.erase(key);
            if (it->second.empty()) {
                dep_entries_.erase(it);
                if (!watch_utf8_to_path_.contains(d)) {
                    watcher_.unwatch(d);
                }
            }
        }
        for (const std::string& d : deps) {
            std::set<std::string>& users = dep_entries_[d];
            if (users.empty() && !watch_utf8_to_path_.contains(d)) {
                watcher_.watch(d);
            }
            users.insert(key);
        }
        old = std::move(deps);
    }

    void invoke_hot_reload_for_module(ecs::World& world, const std::string& mod_key) {
        ScopedActiveWorld world_guard(bridge_, &world);
        for (auto& [id, binding] : bindings_) {
            if (binding.module_key != mod_key) {
                continue;
            }
            flecs::entity e = world.raw().entity(id);
            if (e.is_valid() && e.is_alive()) {
                (void)invoke_entity_hook(binding, detail::HookKind::HotReload, 0.0f);
            }
        }
    }

    ScriptEngineDesc desc_;
    detail::TsBundler bundler_;
    platform::FileWatcher watcher_;
    std::unordered_map<std::string, std::string> watched_keys_;
    std::unordered_map<std::string, std::filesystem::path> watch_utf8_to_path_;
    std::unordered_map<std::string, std::vector<std::string>> entry_deps_;  // entry key -> deps
    std::unordered_map<std::string, std::set<std::string>> dep_entries_;    // dep -> entry keys

    JSRuntime* rt_ = nullptr;
    JSContext* ctx_ = nullptr;
    ExecutionGuard exec_guard_{};
    detail::JsBridgeState bridge_{};

    std::unordered_map<std::string, detail::LoadedModule> modules_;
    std::unordered_map<flecs::entity_t, EntityScriptBinding> bindings_;
    std::vector<ScriptDiagnostic> diagnostics_;
};

} // namespace

Result<std::unique_ptr<IScriptEngine>> create_quickjs_script_engine(const ScriptEngineDesc& desc) {
    try {
        auto engine = std::make_unique<QuickJsScriptEngine>(desc);
        if (auto res = engine->init(); !res) {
            return std::unexpected(res.error());
        }
        return engine;
    } catch (const std::exception& e) {
        return make_error(ErrorCode::Unknown,
                          "Unexpected exception while creating QuickJS-NG script engine",
                          e.what());
    }
}

} // namespace yr::script
