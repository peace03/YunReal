#pragma once

#include "player_options.hpp"

#include "yunreal/runtime/engine_runtime.hpp"

namespace yr::player {

struct PlayerHostServices;

[[nodiscard]] int run_player_app(const PlayerOptions& options);

/// Shared by the headless, MCP and windowed runs (player_app.cpp).
/// Phase G4-c start-up preset: --quality, else (windowed) the saved video.graphics_preset, else the
/// adapter's tier; headless / MCP runs stay at High unless --quality says otherwise.
void apply_start_quality(const PlayerOptions& opts, const PlayerHostServices* host, runtime::EngineRuntime& runtime,
                         bool windowed);

[[nodiscard]] runtime::RuntimeConfig make_runtime_config(const PlayerOptions& opts,
                                                         bool headless,
                                                         platform::IWindow* window,
                                                         u32 width,
                                                         u32 height);

/// Windowed game loop (player_windowed.cpp).
[[nodiscard]] int run_windowed(const PlayerOptions& opts, PlayerHostServices& host);

} // namespace yr::player
