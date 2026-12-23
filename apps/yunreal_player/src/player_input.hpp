#pragma once

#include "player_options.hpp"
#include "player_settings.hpp"

#include "yunreal/platform/input_actions.hpp"
#include "yunreal/platform/user_store.hpp"
#include "yunreal/platform/window.hpp"

#include <optional>
#include <string>

namespace yr::runtime {
class EngineRuntime;
}

namespace yr::player {

/// Player-owned UserStore + InputActionSystem handed to the script engine (ctx.save / settings /
/// input). Must outlive the EngineRuntime's script engine.
struct PlayerHostServices {
    std::optional<platform::UserStore> store;
    platform::InputActionSystem input;
    PlayerSettings settings;        ///< last applied (sync_host_settings)
    /// The frontend applies the master volume (with its pause / menu ducking), sync_host_settings must not.
    bool frontend_owns_audio = false;
    std::string settings_signature; ///< settings_signature() of `settings`; empty = never applied
};

/// Opens the per-project UserStore when the run may persist user data: a valid project name and
/// a window, or headless with YR_USER_DATA_DIR set (plain headless/--scene stays deterministic).
void open_user_store(const PlayerOptions& opts, bool headless, PlayerHostServices& host);

/// video.width / video.height from settings, unless --width / --height were given.
void apply_video_settings(const PlayerHostServices& host, PlayerOptions& opts);

/// Hands the services to the script engine (call before load_scene_file so onInit can read them)
/// and applies audio.master_volume.
void attach_host_services(PlayerHostServices& host, runtime::EngineRuntime& runtime, f32 fixed_dt);

/// Re-reads host.settings when a watched setting changed (always on the first call) and applies
/// the parts every host shares (audio volume). Returns true when host.settings was refreshed,
/// so a windowed host can apply the display part (apply_display_settings).
bool sync_host_settings(PlayerHostServices& host, runtime::EngineRuntime& runtime);

/// One paused frame (time scale 0): ctx.input stick look deltas scale with the real frame time
/// so a gamepad free camera turns at the same speed at any frame rate. step_dt is set back to
/// `fixed_dt` afterwards (also on failure) for the next simulated step.
[[nodiscard]] Result<void> step_paused_frame(PlayerHostServices& host,
                                             runtime::EngineRuntime& runtime,
                                             f32 frame_dt,
                                             f32 fixed_dt);

/// Whether Escape should close the player now (scripts may opt out; a pending rebind owns it).
[[nodiscard]] bool escape_quits(runtime::EngineRuntime& runtime, const PlayerHostServices& host);

/// Feeds a key posted by another process (--bg-input) to the action system as keyboard input.
void feed_injected_key(PlayerHostServices& host, const std::string& name, bool down);

} // namespace yr::player
