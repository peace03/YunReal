#pragma once

#include "player_options.hpp"

#include "yunreal/runtime/engine_runtime.hpp"

namespace yr::player {

struct PlayerHostServices;

[[nodiscard]] int run_player_app(const PlayerOptions& options);

/// Shared by the headless, MCP and windowed runs (player_app.cpp).
[[nodiscard]] runtime::RuntimeConfig make_runtime_config(const PlayerOptions& opts,
                                                         bool headless,
                                                         platform::IWindow* window,
                                                         u32 width,
                                                         u32 height);

/// Windowed game loop (player_windowed.cpp).
[[nodiscard]] int run_windowed(const PlayerOptions& opts, PlayerHostServices& host);

} // namespace yr::player
