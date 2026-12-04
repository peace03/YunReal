#pragma once

#include "yunreal/core/result.hpp"
#include "yunreal/core/types.hpp"
#include "yunreal/ecs/world.hpp"

#include <array>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace yr::platform {
class UserStore;
class InputActionSystem;
} // namespace yr::platform

namespace yr::script {

struct ScriptDiagnostic {
    std::string file;
    u32 line = 0;
    u32 column = 0;
    std::string message;
    bool is_error = true;
};

struct ScriptReloadResult {
    std::string module_path;
    f64 bundle_ms = 0.0;
    f64 eval_ms = 0.0;
    f64 total_ms = 0.0;
    std::vector<ScriptDiagnostic> diagnostics;
};

struct ScriptEngineDesc {
    std::filesystem::path ts_sdk_dir;
    std::filesystem::path cache_dir;
    bool enable_hot_reload = true;
    u64 memory_limit_bytes = 64ull * 1024ull * 1024ull;
};

/// TypeScript / QuickJS-NG scripting runtime interface for entity lifecycle and hot-reload.
/// Pointer state read by ctx.getMouse() / isMouseDown() / getWheel(). x/y are window client
/// coordinates, `buttons` bit 0 = left, 1 = right, 2 = middle. Wheel notches (+y = away from the
/// user) ACCUMULATE across set_mouse_state calls until the next step_update consumes them, so a
/// scroll is seen exactly once even when a frame runs zero or several fixed steps.
struct ScriptMouseState {
    f32 x = 0.0f;
    f32 y = 0.0f;
    u32 buttons = 0;
    f32 wheel_x = 0.0f;
    f32 wheel_y = 0.0f;
    f32 dx = 0.0f; // relative motion since the previous frame (mouse-lock friendly)
    f32 dy = 0.0f;
};

/// Audio request queued by ctx.playSound() / ctx.setAudioPlaying() / ctx.audio.setParameter(),
/// drained by the runtime. SetParameter: `clip` = parameter name, `volume` = value.
struct ScriptAudioRequest {
    enum class Kind : u8 { PlayOneShot, SetPlaying, SetParameter };
    Kind kind = Kind::PlayOneShot;
    u64 entity_id = 0;
    std::string clip;
    f32 volume = 1.0f;
    f32 pitch = 1.0f;
    bool playing = true;
};

/// HUD text command queued by ctx.hudText() / ctx.hudClear(), drained by the player.
struct ScriptHudCommand {
    std::string id;
    std::string text;
    f32 x = 0.0f;
    f32 y = 0.0f;
    f32 size = 16.0f;
    std::array<f32, 4> color = {1.0f, 1.0f, 1.0f, 1.0f};
    bool remove = false;
    bool clear_all = false;
};

/// Declarative UI command queued by ctx.ui.draw / remove / clear / toast, drained by the player.
/// Draw carries the tree as JSON; the host parses and validates it (depth, node count, numbers).
struct ScriptUiCommand {
    enum class Kind : u8 { Draw, Remove, Clear, Toast };
    Kind kind = Kind::Draw;
    std::string id;   ///< Draw / Remove
    std::string json; ///< Draw: tree; Toast: text (UTF-8)
    f32 seconds = 3.0f; ///< Toast lifetime
};

/// Gamepad rumble queued by ctx.input.rumble(), drained by the player (motors in [0, 1]).
struct ScriptRumbleRequest {
    f32 low_freq = 0.0f;
    f32 high_freq = 0.0f;
    u32 duration_ms = 0;
};

/// Photo-mode capture queued by ctx.captureScreenshot() (one pending at most), drained by the
/// player. Scripts never choose the path: the host writes into its screenshot folder.
struct ScriptScreenshotRequest {
    u32 width = 3840;
    u32 height = 2160;
    bool hide_ui = true;
};

/// ECR-G03 GPU foliage counters of the last completed frame, read by ctx.getFoliageStats().
/// The host pushes them after every rendered frame; valid = false without rendered foliage.
struct ScriptFoliageStats {
    u32 total_instances = 0;
    u32 visible_instances = 0;
    u32 culled_instances = 0;
    std::array<u32, 3> lod_instances{}; ///< LOD0 / LOD1 / impostor (fade bands count twice)
    u32 phase1_rejected = 0;
    u32 phase2_recovered = 0;
    u32 shadow_casters = 0;
    u32 draw_calls = 0;        ///< indirect G-Buffer draws
    u32 shadow_draw_calls = 0; ///< indirect shadow draws
    bool valid = false;
};

/// Result of IScriptSceneQuery::raycast (entity_id = 0 when nothing was hit).
struct ScriptRayHit {
    bool hit = false;
    u64 entity_id = 0;
    std::array<f32, 3> point{0.0f, 0.0f, 0.0f};
    std::array<f32, 3> normal{0.0f, 1.0f, 0.0f};
    f32 distance = 0.0f;
};

/// Synchronous scene queries behind ctx.raycast / ctx.overlapSphere, implemented by the host
/// (yr_runtime adapts physics::PhysicsWorld) so yr_script does not link the physics layer.
/// Results reflect the last physics sync. Triggers are excluded; `ignore_entity` (the calling
/// script's entity, 0 = none) is never returned.
class IScriptSceneQuery {
public:
    virtual ~IScriptSceneQuery() = default;

    [[nodiscard]] virtual ScriptRayHit raycast(const std::array<f32, 3>& origin,
                                               const std::array<f32, 3>& direction,
                                               f32 max_distance,
                                               u32 layer_mask,
                                               u64 ignore_entity) const = 0;
    /// Entity ids overlapping the sphere, unique and sorted ascending.
    [[nodiscard]] virtual std::vector<u64> overlap_sphere(const std::array<f32, 3>& center,
                                                          f32 radius,
                                                          u32 layer_mask,
                                                          u64 ignore_entity) const = 0;
};

class IScriptEngine {
public:
    virtual ~IScriptEngine() = default;

    [[nodiscard]] virtual Result<void> generate_sdk_dts(
        const std::filesystem::path& output_dts_path) = 0;

    [[nodiscard]] virtual Result<ScriptReloadResult> bundle_and_load_module(
        const std::filesystem::path& ts_entry_path,
        ecs::World& world) = 0;

    [[nodiscard]] virtual Result<std::vector<ScriptReloadResult>> hot_reload_if_changed(
        ecs::World& world) = 0;

    [[nodiscard]] virtual Result<void> attach_entity_script(
        ecs::World& world,
        flecs::entity entity,
        const std::filesystem::path& ts_entry_path,
        std::string_view props_json = "{}") = 0;

    [[nodiscard]] virtual Result<void> step_on_init(ecs::World& world) = 0;
    [[nodiscard]] virtual Result<void> step_fixed_update(ecs::World& world, f32 fixed_dt) = 0;
    [[nodiscard]] virtual Result<void> step_update(ecs::World& world, f32 dt) = 0;

    [[nodiscard]] virtual Result<void> detach_entity_script(ecs::World& world,
                                                            flecs::entity entity) = 0;

    [[nodiscard]] virtual std::vector<ScriptDiagnostic> poll_diagnostics() = 0;

    /// Replaces script-visible Math.random with a deterministic PRNG seeded by `seed`
    /// (scene `settings.seed` / `sim.step` seed), so gameplay randomness replays exactly.
    [[nodiscard]] virtual Result<void> set_random_seed(u64 seed) = 0;

    /// Keys currently held by the player (lower-case names, e.g. "w", "space"), read by
    /// ctx.isKeyDown(). Headless/MCP stepping passes none, so simulation stays deterministic.
    virtual void set_pressed_keys(std::vector<std::string> keys) = 0;

    /// Mouse state for ctx.getMouse(). Headless/MCP stepping never calls it: x = y = 0, no
    /// buttons, no wheel, so simulation stays deterministic.
    virtual void set_mouse_state(const ScriptMouseState& state) = 0;

    /// Drains audio requests queued by scripts since the last call.
    [[nodiscard]] virtual std::vector<ScriptAudioRequest> take_audio_requests() { return {}; }

    /// Drains HUD commands queued by scripts since the last call.
    [[nodiscard]] virtual std::vector<ScriptHudCommand> take_hud_commands() { return {}; }

    /// Latest ctx.setMouseLocked() request since the last call (nullopt = no change).
    [[nodiscard]] virtual std::optional<bool> take_mouse_lock_request() { return std::nullopt; }

    /// Non-owning query provider for ctx.raycast / ctx.overlapSphere (nullptr = none: raycast
    /// misses, overlapSphere returns []). Must outlive the engine or be cleared first.
    virtual void set_scene_query(const IScriptSceneQuery* query) { (void)query; }

    /// Non-owning host services behind ctx.save / ctx.settings (store) and ctx.input (input).
    /// nullptr = not connected (headless/MCP/--scene): save.write -> false, read -> undefined,
    /// settings.get -> fallback, actions -> false / 0. Applies the stored input.* settings to
    /// `input`. Both must outlive the engine or be cleared first. Call before loading scripts so
    /// onInit can read saves and settings.
    virtual void set_host_services(platform::UserStore* store, platform::InputActionSystem* input) {
        (void)store;
        (void)input;
    }

    /// True once a script called ctx.quit(); the host should shut down normally.
    [[nodiscard]] virtual bool quit_requested() const noexcept { return false; }

    /// False after ctx.setQuitOnEscape(false): Escape no longer closes the player.
    [[nodiscard]] virtual bool quit_on_escape() const noexcept { return true; }

    /// Latest ctx.input.rumble() request since the last call (nullopt = none).
    [[nodiscard]] virtual std::optional<ScriptRumbleRequest> take_rumble_request() { return std::nullopt; }

    /// Game time scale set by ctx.setTimeScale() (0..4; 0 = paused, host then calls
    /// step_paused instead of fixed steps). Reset to 1 by the host on scene load.
    [[nodiscard]] virtual f32 time_scale() const noexcept { return 1.0f; }
    virtual void set_time_scale(f32 scale) { (void)scale; }

    /// Real seconds represented by the next update (ctx.unscaledDt). While paused the host also
    /// uses it as the input system's stick -> delta step.
    virtual void set_unscaled_dt(f32 seconds) { (void)seconds; }

    /// Foliage counters returned by ctx.getFoliageStats() until the next call.
    virtual void set_foliage_stats(const ScriptFoliageStats& stats) { (void)stats; }

    /// Queued ctx.ui commands in call order; clears the queue.
    [[nodiscard]] virtual std::vector<ScriptUiCommand> take_ui_commands() { return {}; }

    /// Pending ctx.captureScreenshot() request (nullopt = none); clears it.
    [[nodiscard]] virtual std::optional<ScriptScreenshotRequest> take_screenshot_request() {
        return std::nullopt;
    }
};

/// Range check for a user setting the engine consumes (video.*, ui.scale, accessibility.*,
/// subtitle.*, input.*, audio.master_volume). Used by ctx.settings.set and by hosts reading
/// settings.json (hand-edited values must not slip through). Unknown keys are accepted.
[[nodiscard]] bool is_valid_setting(std::string_view key, std::string_view json);

/// Creates the QuickJS-NG TypeScript scripting runtime instance.
[[nodiscard]] Result<std::unique_ptr<IScriptEngine>> create_quickjs_script_engine(
    const ScriptEngineDesc& desc = {});

} // namespace yr::script
