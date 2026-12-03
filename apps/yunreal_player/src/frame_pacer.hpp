#pragma once

#include "yunreal/core/types.hpp"

namespace yr::player {

/// video.max_fps: 0 = unlimited, otherwise kMinFpsCap..kMaxFpsCap.
inline constexpr u32 kMinFpsCap = 30u;
inline constexpr u32 kMaxFpsCap = 360u;

struct FramePace {
    i64 sleep_ns = 0;         ///< how long to wait before starting this frame
    i64 next_deadline_ns = 0; ///< pass back on the next call (0 = no deadline yet)
};

/// Accumulating-deadline frame cap. Called once per frame at the top of the loop (before input
/// polling) with the current steady clock. Deadlines advance by exactly one period, so the
/// average rate equals max_fps despite sleep jitter; a frame more than one period late resets
/// the schedule instead of bursting to catch up. max_fps 0 never sleeps.
[[nodiscard]] FramePace pace_frame(u32 max_fps, i64 now_ns, i64 deadline_ns) noexcept;

} // namespace yr::player
