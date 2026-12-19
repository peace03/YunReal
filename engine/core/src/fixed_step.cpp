#include "yunreal/core/fixed_step.hpp"

#include <algorithm>
#include <cmath>

namespace yr {

u32 FixedStepClock::advance(f32 frame_dt, f32 time_scale) {
    if (!std::isfinite(frame_dt) || !std::isfinite(time_scale) || !(config_.fixed_dt > 0.0f)) {
        return 0;
    }
    if (time_scale <= 0.0f) {
        accumulator_ = 0.0f;
        return 0;
    }
    accumulator_ += std::clamp(frame_dt, 0.0f, config_.max_frame_dt) * time_scale;
    u32 steps = 0;
    while (accumulator_ >= config_.fixed_dt && steps < config_.max_steps) {
        accumulator_ -= config_.fixed_dt;
        ++steps;
    }
    if (accumulator_ >= config_.fixed_dt) {
        // Spiral of death guard: forget the backlog instead of growing it every frame.
        dropped_steps_ += static_cast<u64>(accumulator_ / config_.fixed_dt);
        accumulator_ = std::fmod(accumulator_, config_.fixed_dt);
    }
    return steps;
}

f32 FixedStepClock::alpha() const noexcept {
    if (!(config_.fixed_dt > 0.0f)) {
        return 0.0f;
    }
    return std::clamp(accumulator_ / config_.fixed_dt, 0.0f, 0.9999f);
}

void InputLatch::push(u32 buttons, f32 dx, f32 dy, f32 wheel) noexcept {
    pending_.pressed |= buttons & ~pending_.held;
    pending_.released |= pending_.held & ~buttons;
    pending_.held = buttons;
    if (std::isfinite(dx)) pending_.dx += dx;
    if (std::isfinite(dy)) pending_.dy += dy;
    if (std::isfinite(wheel)) pending_.wheel += wheel;
}

LatchedInput InputLatch::consume(u32 step_index, u32 steps) noexcept {
    steps = (std::max)(steps, 1u);
    if (step_index == 0) {
        frame_ = pending_;
        pending_ = LatchedInput{.held = frame_.held};
    }
    const f32 share = 1.0f / static_cast<f32>(steps);
    LatchedInput out{.held = frame_.held, .dx = frame_.dx * share, .dy = frame_.dy * share, .wheel = frame_.wheel * share};
    if (step_index == 0) {
        out.pressed = frame_.pressed;
        out.released = frame_.released;
    }
    return out;
}

} // namespace yr
