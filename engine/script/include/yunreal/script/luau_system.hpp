#pragma once

// Item 234: sandboxed Luau (MIT) gameplay system. One script = one system, called once per
// simulation step with every selected entity as struct-of-arrays buffers (no per-entity calls).
//
//   return {
//     entities = {"SN4", "Varga"},                 -- ECS entity names, batch order
//     init = function(state, yr) end,              -- once, not again after a hot swap
//     restored = function(state, yr) end,          -- instead of init when a saved state was given
//     update = function(yr, batch, state, dt) end,
//   }
//   batch: n, pos (buffer of 3 f32 per entity), yaw (buffer of f32, degrees), alive (buffer of u8).
//   Changed pos / yaw values are written back to Transform.
//
// `state` must hold only plain data (boolean, number, string, table): a hot swap copies it through
// JSON into the new code, and a script that stores anything else keeps the old code running.
// The sandbox has no file, OS or require access; memory and time per call are capped.

#include "yunreal/core/result.hpp"
#include "yunreal/core/types.hpp"
#include "yunreal/ecs/world.hpp"
#include "yunreal/script/script_engine.hpp"

#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace yr::platform {
class InputActionSystem;
}

namespace yr::script {

struct LuauDesc {
    usize memory_limit_bytes = 32u * 1024u * 1024u;
    f32 time_limit_ms = 50.0f; ///< per load / init / update call
};

/// Host services behind the `yr` table. Unset members answer false / 0 / nil.
struct LuauHost {
    platform::InputActionSystem* input = nullptr;
    /// yr.call(tool, params): engine tool by name with JSON params -> JSON result.
    std::function<Result<std::string>(std::string_view tool, std::string_view params_json)> call;
};

class LuauSystem {
public:
    [[nodiscard]] static Result<std::unique_ptr<LuauSystem>> create(const LuauDesc& desc = {}, LuauHost host = {});
    ~LuauSystem();
    LuauSystem(const LuauSystem&) = delete;
    LuauSystem& operator=(const LuauSystem&) = delete;

    /// Saved state_json() of an earlier run. Call before the first load: the script then gets
    /// `restored` instead of `init`.
    [[nodiscard]] Result<void> restore_state(std::string_view json);
    /// Syntax check only (no state, any thread): what load() would reject before running anything.
    [[nodiscard]] static Result<void> check_syntax(std::string_view source, std::string_view chunk_name);
    /// Compiles and swaps in new code. On any error the running code and state stay as they are.
    [[nodiscard]] Result<void> load(std::string_view source, std::string_view chunk_name);
    [[nodiscard]] Result<void> load_file(const std::filesystem::path& path);
    /// Reloads the load_file() path when its write time changed; true = swapped.
    [[nodiscard]] Result<bool> reload_if_changed();

    [[nodiscard]] Result<void> update(ecs::World& world, f32 dt);

    [[nodiscard]] Result<std::string> state_json() const;
    /// Commands queued by yr.hud() since the last call.
    [[nodiscard]] std::vector<ScriptHudCommand> take_hud_commands();

    struct Impl;

private:
    LuauSystem();
    std::unique_ptr<Impl> impl_;
};

} // namespace yr::script
