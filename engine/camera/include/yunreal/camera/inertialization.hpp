#pragma once
// Phase K: camera transitions by inertialization. Instead of cross-fading two cameras, the output jumps
// to the new camera at once and carries the difference to the old one as an offset that a quintic
// polynomial brings to zero. The quintic starts with the measured offset, velocity and acceleration, so
// the picture keeps its motion (C2) through the switch, and ends with all three at zero.
//
// Rotation is handled per yaw / pitch / roll channel with yaw on the shortest way round: a level camera
// stays level during the whole transition, which a quaternion offset does not guarantee.
#include "yunreal/core/types.hpp"

#include <array>

namespace yr::camera {

struct Pose {
    Vec3 position{0.0f};
    f32 yaw_deg = 0.0f;   ///< forward = (-sin yaw, 0, -cos yaw)
    f32 pitch_deg = 0.0f; ///< + looks up
    f32 roll_deg = 0.0f;
    f32 fov_deg = 60.0f;
};

/// Recent values with their time, newest first, for finite differences.
template <typename T>
class History {
public:
    static constexpr u32 kCapacity = 16;
    /// A sample at the time of the newest one replaces it; an earlier time restarts the history.
    void push(f64 time_s, const T& value) noexcept {
        if (count_ > 0 && time_s < time(0)) count_ = 0; // the clock was reset
        if (count_ == 0 || time_s > time(0)) {
            head_ = (head_ + 1u) % kCapacity;
            count_ = count_ < kCapacity ? count_ + 1u : kCapacity;
        }
        samples_[head_] = {time_s, value};
    }
    void clear() noexcept { count_ = 0; }
    [[nodiscard]] u32 size() const noexcept { return count_; }
    [[nodiscard]] const T& operator[](u32 i) const noexcept { return at(i).value; }
    [[nodiscard]] f64 time(u32 i) const noexcept { return at(i).time; }

private:
    struct Sample {
        f64 time = 0.0;
        T value{};
    };
    [[nodiscard]] const Sample& at(u32 i) const noexcept { return samples_[(head_ + kCapacity - i) % kCapacity]; }
    std::array<Sample, kCapacity> samples_{};
    u32 head_ = 0;
    u32 count_ = 0;
};
using PoseHistory = History<Pose>;

/// x(0) = x0, x'(0) = v0, x''(0) = a0, x(T) = x'(T) = x''(T) = 0.
struct Quintic {
    f32 a = 0.0f, b = 0.0f, c = 0.0f, d = 0.0f, e = 0.0f, f = 0.0f;
    [[nodiscard]] static Quintic decay(f32 x0, f32 v0, f32 a0, f32 duration) noexcept;
    [[nodiscard]] f32 at(f32 t) const noexcept { return ((((a * t + b) * t + c) * t + d) * t + e) * t + f; }
};

class Inertializer {
public:
    /// `from`: poses shown so far; `to`: the new camera at the same times (its older samples may be
    /// missing: then it counts as standing still). duration_s <= 0 or an empty history = cut.
    /// A velocity that already closes the gap shortens the transition, so it does not swing past.
    /// `min_gap_s`: least time between the samples used for velocity and acceleration (a world stepping at
    /// 60 Hz under a 240 Hz picture stands still in three of four frames).
    void start(const PoseHistory& from, const PoseHistory& to, f32 duration_s, f64 min_gap_s = 0.0) noexcept;
    void cancel() noexcept { duration_ = 0.0f; }
    [[nodiscard]] bool active() const noexcept { return time_ < duration_; }
    [[nodiscard]] f32 duration() const noexcept { return duration_; }
    [[nodiscard]] f32 time() const noexcept { return time_; }
    void advance(f32 dt) noexcept { time_ += dt > 0.0f ? dt : 0.0f; }
    /// The new camera's pose plus what is left of the offset.
    [[nodiscard]] Pose apply(const Pose& target) const noexcept;

private:
    static constexpr u32 kChannels = 7; ///< position xyz, yaw, pitch, roll, fov
    std::array<Quintic, kChannels> curves_{};
    f32 duration_ = 0.0f;
    f32 time_ = 0.0f;
};

} // namespace yr::camera
