#pragma once

#include "yunreal/platform/window.hpp"
#include "yunreal/runtime/engine_runtime.hpp"

#include <functional>
#include <string>

namespace yr::player {

class PlayerHudOverlay;
struct PlayerHostServices;

/// HUD tree id of the loading overlay.
inline constexpr const char* kLoadingUiId = "__yr_loading";

/// ctx.ui tree of the loading overlay: dark backdrop, caption with done / total and a progress
/// bar whose fill width is done / total of the track (full when total is 0).
[[nodiscard]] std::string loading_tree_json(const runtime::PreloadProgress& progress);

/// Whether an event ends the loading screen: window close or Escape (the game has not started,
/// so no script opt-out or rebind applies yet).
[[nodiscard]] bool loading_event_quits(const platform::Event& ev) noexcept;

/// Preloads the active scene's models (EngineRuntime::begin_preload / poll_preload) while
/// presenting the loading overlay every frame, so the window stays responsive. Input events are
/// still fed to the action system. `present` draws one frame (blit + HUD). Returns false when
/// the window was closed meanwhile. `prewarm` then renders the scene off-screen once
/// (EngineRuntime::prewarm_frames) so the first gameplay frame does no lazy builds.
[[nodiscard]] bool run_loading_screen(platform::IWindow& window,
                                      runtime::EngineRuntime& runtime,
                                      PlayerHostServices& host,
                                      PlayerHudOverlay& hud,
                                      const std::function<void()>& present,
                                      bool prewarm = true);

} // namespace yr::player
