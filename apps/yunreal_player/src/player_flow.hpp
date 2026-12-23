#pragma once

// Phase G1.5: --frontend-ui in the windowed player. Joins the frontend screens (yr_flow), the scene
// transition loader and the --play session into one loop: Title -> Save / Load -> Loading ->
// Gameplay -> Pause -> Settings -> Ending -> Title. Only created with --frontend-ui.

#include "player_options.hpp"

#include "yunreal/core/result.hpp"
#include "yunreal/core/types.hpp"
#include "yunreal/platform/window.hpp"
#include "yunreal/rhi/rhi_device.hpp"

#include <memory>
#include <span>
#include <string>

namespace yr::runtime {
class EngineRuntime;
}

namespace yr::player {

struct PlayerHostServices;
class PlayerHudOverlay;
class PlaySession;

class FlowSession {
public:
    /// References must outlive the session. `play` is the player's session slot: filled when the
    /// Loading screen finishes, emptied on the way to Title / Ending.
    struct Host {
        const PlayerOptions& opts;
        PlayerHostServices& services;
        runtime::EngineRuntime& runtime;
        platform::IWindow& window;
        PlayerHudOverlay& hud;
        std::unique_ptr<PlaySession>& play;
    };

    /// Null when this build has no frontend UI.
    [[nodiscard]] static Result<std::unique_ptr<FlowSession>> create(Host host, u32 fb_width, u32 fb_height);
    ~FlowSession();

    /// Window focus and menu mouse input (skipped while a --virtual-pad run drives the player).
    void handle_events(std::span<const platform::Event> events);
    void set_focus(bool focused);
    void click(f32 x, f32 y); ///< 1280x720 frontend coordinates (QA driver)
    void resize(u32 fb_width, u32 fb_height);

    /// Once per frame, before the simulation: menu navigation, loading progress, screen changes.
    void update(f32 dt);
    /// After the fixed steps: a script may have ended the game.
    void after_steps();

    [[nodiscard]] bool simulation_paused() const;
    [[nodiscard]] bool wants_cursor_lock() const;
    [[nodiscard]] bool quit_requested() const;
    [[nodiscard]] std::string screen() const;
    [[nodiscard]] std::string locale() const; ///< UI language of the settings screen
    [[nodiscard]] std::string audio_state() const; ///< applied audio snapshot, for the QA log

    [[nodiscard]] Result<void> render(rhi::IRhiDevice& device, rhi::TextureHandle target, rhi::Format format,
                                      u32 width, u32 height);
    /// Same screens at another size (screenshots); the live layout is put back afterwards.
    [[nodiscard]] Result<void> render_capture(rhi::IRhiDevice& device, rhi::TextureHandle target, u32 width, u32 height);
    void shutdown(rhi::IRhiDevice& device);

private:
    struct Impl;
    explicit FlowSession(std::unique_ptr<Impl> impl);
    std::unique_ptr<Impl> impl_;
};

} // namespace yr::player
