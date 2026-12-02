#pragma once

#include "yunreal/core/result.hpp"
#include "yunreal/core/types.hpp"

#include <array>
#include <filesystem>
#include <string>
#include <vector>

namespace yr::runtime {

class EngineRuntime;

/// Key state held from `step` until the next event; empty `keys_down` releases every key.
struct ReplayInputEvent {
    u32 step = 0;
    std::vector<std::string> keys_down{};
};

/// `.yun.replay.json` document (Glaze-reflectable C++23 aggregate).
struct ReplayScript {
    std::string version = "1.0";
    u64 seed = 42;
    f32 fixed_dt = 1.0f / 60.0f;
    std::vector<ReplayInputEvent> events{};
};

[[nodiscard]] Result<ReplayScript> load_replay_file(const std::filesystem::path& path);
[[nodiscard]] Result<void> save_replay_file(const std::filesystem::path& path,
                                            const ReplayScript& replay);

/// Headless playtest settings. `fixed_dt` / `seed` drive the run; the replay's own copies are
/// kept only so a `.yun.replay.json` file is self-describing.
struct PlaytestConfig {
    u32 max_steps = 600; ///< <= 10000
    f32 fixed_dt = 1.0f / 60.0f;
    u64 seed = 42;
    std::string tracked_entity_id;
    /// While any key is held, `stuck_window_steps` consecutive steps travelling less than
    /// `stuck_min_distance` count as one stuck event.
    u32 stuck_window_steps = 60;
    f32 stuck_min_distance = 0.05f;
    /// A console log containing this text marks the goal reached and ends the run; empty = off.
    std::string goal_log_substring;
    ReplayScript replay{};
};

struct PlaytestReport {
    u32 completed_steps = 0;
    f32 elapsed_seconds = 0.0f; ///< Simulated time (completed_steps * fixed_dt).
    bool goal_reached = false;
    u32 goal_step = 0;
    u32 stuck_event_count = 0;
    std::vector<u32> stuck_steps{};
    std::array<f32, 3> start_position{0.0f, 0.0f, 0.0f};
    std::array<f32, 3> final_position{0.0f, 0.0f, 0.0f};
    f32 total_distance = 0.0f;
    u64 physics_state_hash = 0;
    std::vector<std::string> recent_logs{};
};

/// Runs the replay against the scene already loaded in `runtime`, one fixed step at a time,
/// feeding key state to scripts (ctx.isKeyDown) and tracking `tracked_entity_id`.
[[nodiscard]] Result<PlaytestReport> run_headless_playtest(EngineRuntime& runtime,
                                                           const PlaytestConfig& config);

} // namespace yr::runtime
