#pragma once

// Item 234: --play <script.luau>. Runs a sandboxed Luau gameplay system before every fixed step,
// gives it a small whitelist of engine tools, and (QA) drives an SDL virtual gamepad.

#include "player_options.hpp"

#include "yunreal/core/result.hpp"
#include "yunreal/platform/virtual_gamepad.hpp"
#include "yunreal/script/script_engine.hpp"

#include <memory>
#include <string>
#include <vector>

namespace yr::script {
class LuauSystem;
}
namespace yr::runtime {
class EngineRuntime;
}

namespace yr::player {

struct PlayerHostServices;
class PlayerHudOverlay;

class PlaySession {
public:
    [[nodiscard]] static Result<std::unique_ptr<PlaySession>> create(const PlayerOptions& opts,
                                                                     PlayerHostServices& host,
                                                                     runtime::EngineRuntime& runtime);
    ~PlaySession();

    void step(f32 dt);
    [[nodiscard]] std::vector<script::ScriptHudCommand> take_hud_commands();
    /// Writes a capture queued by the QA driver (lit frame + HUD).
    void capture_pending(PlayerHudOverlay& hud, u32 live_height);
    [[nodiscard]] bool quit_requested() const noexcept { return quit_; }

private:
    explicit PlaySession(runtime::EngineRuntime& runtime);
    void drive(f32 dt);

    runtime::EngineRuntime& runtime_;
    std::unique_ptr<script::LuauSystem> script_;
    std::unique_ptr<platform::VirtualGamepad> pad_;
    std::vector<std::vector<std::string>> commands_; ///< --virtual-pad file, one per line
    usize next_ = 0;
    f32 wait_s_ = 0.0f;
    f32 goto_s_ = 0.0f;
    f32 release_s_ = 0.0f;
    int release_button_ = -1;
    bool walking_ = false;
    f32 walk_yaw_deg_ = 0.0f;
    f32 reload_s_ = 0.0f;
    std::string shot_;
    bool quit_ = false;
};

} // namespace yr::player
