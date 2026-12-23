#pragma once

// Item 234: --play <script.luau>. Runs a sandboxed Luau gameplay system before every fixed step and
// gives it a small whitelist of engine tools. Phase G1.5: with --frontend-ui one session lives from
// the Loading screen to the Ending / Title screen and can start from a saved state.

#include "player_options.hpp"

#include "yunreal/core/result.hpp"
#include "yunreal/script/script_engine.hpp"

#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace yr::script {
class LuauSystem;
}
namespace yr::runtime {
class EngineRuntime;
}

namespace yr::player {

struct PlayerHostServices;

class PlaySession {
public:
    /// Frontend services behind the script tools game.ending / game.subtitle. Unset (no
    /// --frontend-ui): the tools answer {"shown": false}.
    struct Frontend {
        std::function<void(std::string id, std::map<std::string, std::string> params)> ending;
        std::function<void(std::string_view key, f32 seconds)> subtitle;
    };

    /// `saved_state`: state_json() of an earlier session (the script gets `restored`, not `init`).
    [[nodiscard]] static Result<std::unique_ptr<PlaySession>> create(const PlayerOptions& opts,
                                                                     PlayerHostServices& host,
                                                                     runtime::EngineRuntime& runtime,
                                                                     Frontend frontend = {},
                                                                     std::string_view saved_state = {});
    ~PlaySession();

    void step(f32 dt);
    /// yr.hud coordinates are for a 720-pixel-high window; scaled to `fb_height`.
    [[nodiscard]] std::vector<script::ScriptHudCommand> take_hud_commands(u32 fb_height);
    [[nodiscard]] Result<std::string> state_json() const;

private:
    explicit PlaySession(runtime::EngineRuntime& runtime);

    void watch_script(const std::filesystem::path& path); ///< --hot-reload

    runtime::EngineRuntime& runtime_;
    std::unique_ptr<script::LuauSystem> script_;
    f32 reload_s_ = 0.0f;
};

} // namespace yr::player
