#pragma once

// Item 194 (Phase C1): fixed-timestep clock and input latch.
// FixedStepClock turns variable frame times into whole simulation steps of `fixed_dt` (60 Hz by
// default) plus a render interpolation factor alpha in [0, 1): the rendered state is
// lerp(previous step, latest step, alpha). Backlog beyond `max_steps` is dropped (no spiral of
// death). InputLatch keeps presses and relative motion of frames that ran no step (high refresh
// rates) until a step consumes them, so a click shorter than one step is never lost.

#include "yunreal/core/types.hpp"

namespace yr {

struct FixedStepConfig {
    f32 fixed_dt = 1.0f / 60.0f;
    u32 max_steps = 8;        ///< per frame; the rest of the backlog is dropped
    f32 max_frame_dt = 0.1f;  ///< longer frames (hitches, breakpoints) are clamped first
};

class FixedStepClock {
public:
    FixedStepClock() = default;
    explicit FixedStepClock(const FixedStepConfig& config) : config_(config) {}

    /// Adds one frame (seconds, scaled by `time_scale`) and returns the steps to run now.
    /// time_scale <= 0 (paused) drops the backlog and returns 0.
    [[nodiscard]] u32 advance(f32 frame_dt, f32 time_scale = 1.0f);
    /// Interpolation factor between the last two steps for rendering, in [0, 1).
    [[nodiscard]] f32 alpha() const noexcept;
    /// Drops the backlog (scene load, pause by a script mid-frame).
    void reset() noexcept { accumulator_ = 0.0f; }
    [[nodiscard]] f32 accumulator() const noexcept { return accumulator_; }
    [[nodiscard]] u64 dropped_steps() const noexcept { return dropped_steps_; }
    [[nodiscard]] const FixedStepConfig& config() const noexcept { return config_; }

private:
    FixedStepConfig config_{};
    f32 accumulator_ = 0.0f;
    u64 dropped_steps_ = 0;
};

/// Pointer / button state accumulated between fixed steps.
struct LatchedInput {
    u32 held = 0;     ///< buttons down at the latest frame (bit mask)
    u32 pressed = 0;  ///< buttons that went down since the last consume (even if released again)
    u32 released = 0; ///< buttons that went up since the last consume
    f32 dx = 0.0f;    ///< relative motion since the last consume
    f32 dy = 0.0f;
    f32 wheel = 0.0f;
};

class InputLatch {
public:
    /// One frame of input: the current button mask and this frame's relative motion.
    void push(u32 buttons, f32 dx, f32 dy, f32 wheel = 0.0f) noexcept;
    /// Takes everything since the previous consume; `steps` > 1 splits motion evenly (the first
    /// call returns 1/steps of it, edges are reported once). Call once per fixed step.
    [[nodiscard]] LatchedInput consume(u32 step_index, u32 steps) noexcept;
    [[nodiscard]] const LatchedInput& pending() const noexcept { return pending_; }

private:
    LatchedInput pending_{};
    LatchedInput frame_{}; // what consume() splits across the steps of one frame
};

} // namespace yr
