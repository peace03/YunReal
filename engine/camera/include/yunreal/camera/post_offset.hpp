#pragma once
// Phase K: everything that only moves the picture. The layer is summed onto the logical camera pose just
// before rendering and never written back, so aim, scripts and collision do not see it and nothing
// accumulates: when the effects end the offset is exactly zero again.
#include "yunreal/camera/damping.hpp"

#include <string_view>

namespace yr::camera {

/// Camera-local offset: position (right, up, back) in metres, angles and field of view in degrees.
struct PostOffset {
    Vec3 position{0.0f};
    Vec3 rotation_deg{0.0f}; ///< pitch, yaw, roll
    f32 fov_deg = 0.0f;

    PostOffset& operator+=(const PostOffset& o) noexcept {
        position += o.position;
        rotation_deg += o.rotation_deg;
        fov_deg += o.fov_deg;
        return *this;
    }
    [[nodiscard]] PostOffset scaled(f32 k) const noexcept { return {position * k, rotation_deg * k, fov_deg * k}; }
};

/// Gradient noise in about [-1, 1], 0 at every integer, C2. `channel` picks an independent curve.
[[nodiscard]] f32 perlin1(f32 x, u32 channel) noexcept;

struct ShakeConfig {
    f32 decay = 1.2f;                          ///< trauma lost per second (linear)
    f32 frequency_hz = 14.0f;
    Vec3 max_rotation_deg{4.0f, 4.0f, 6.0f};   ///< at trauma 1
    Vec3 max_position_m{0.04f, 0.04f, 0.0f};   ///< small: translation reads as the world moving
};

/// Trauma 0-1; amplitude = trauma^3, so light hits barely register and stacked ones do.
class TraumaShake {
public:
    void add(f32 trauma) noexcept;
    void clear() noexcept { trauma_ = 0.0f; }
    void advance(f32 dt, const ShakeConfig& c) noexcept;
    [[nodiscard]] f32 trauma() const noexcept { return trauma_; }
    [[nodiscard]] PostOffset sample(const ShakeConfig& c) const noexcept;

private:
    f32 trauma_ = 0.0f;
    f32 phase_ = 0.0f; ///< noise cycles, wrapped
};

/// Directional kick (hit from a side, recoil): out and back once, without ringing.
class Kick {
public:
    /// `peak`: offset at the peak, reached 1 / omega seconds later.
    void add(const PostOffset& peak, f32 omega) noexcept;
    void clear() noexcept { *this = {}; }
    void advance(f32 dt) noexcept;
    [[nodiscard]] PostOffset sample() const noexcept { return {position_.value, rotation_.value, fov_.value}; }

private:
    Spring<Vec3> position_;
    Spring<Vec3> rotation_;
    Spring<f32> fov_;
    f32 omega_ = 18.0f;
};

/// One hit, step or shot: what gameplay hands to the camera.
struct Impulse {
    f32 trauma = 0.0f;          ///< 0-1, added to the running trauma
    PostOffset kick;            ///< peak of the directional kick
    f32 kick_omega = 18.0f;     ///< peak after 1 / omega seconds
};

/// Kick away from where a hit came from. `away`: world direction source -> camera; the camera looks along
/// `yaw_deg`. A hit from the front tips the view up, one from the right pushes it to the left.
[[nodiscard]] PostOffset directional_kick(const Vec3& away, f32 yaw_deg, f32 strength_deg) noexcept;

struct HeadBobConfig {
    f32 walk_speed = 1.6f;        ///< m/s
    f32 run_speed = 5.0f;
    f32 walk_stride_m = 1.5f;     ///< distance of two steps
    f32 run_stride_m = 2.8f;
    f32 walk_height_m = 0.018f;
    f32 run_height_m = 0.045f;
    f32 sway = 0.6f;              ///< sideways, share of the height
    f32 roll_deg = 0.35f;
};

/// Driven by the distance walked, not by time: steps match the ground speed and stop with it.
class HeadBob {
public:
    void clear() noexcept { *this = {}; }
    void advance(f32 ground_speed, bool grounded, f32 dt, const HeadBobConfig& c) noexcept;
    [[nodiscard]] PostOffset sample(const HeadBobConfig& c) const noexcept;
    [[nodiscard]] f32 phase() const noexcept { return phase_; } ///< 0-1 over two steps

private:
    f32 phase_ = 0.0f;
    f32 weight_ = 0.0f; ///< 0 standing, 1 moving
    f32 run_ = 0.0f;    ///< 0 walk, 1 run
};

/// How the camera is carried.
enum class Move : u8 { Locked, Handheld, Steadicam, Crane };
[[nodiscard]] std::string_view move_name(Move m) noexcept;
/// False = unknown name (`out` untouched).
[[nodiscard]] bool parse_move(std::string_view name, Move& out) noexcept;

/// Texture of a carried camera at time `t`: handheld wanders at 1-3 Hz, a steadicam floats below
/// 0.5 Hz, a crane sways slowly at the end of its arm.
[[nodiscard]] PostOffset move_offset(Move m, f64 time_s, f32 strength) noexcept;

/// Engine, wind or machinery hum: small, fast and constant.
[[nodiscard]] PostOffset vibration_offset(f64 time_s, f32 frequency_hz, f32 rotation_deg) noexcept;

/// Field of view of dash and aiming. Critically damped, so releasing either never overshoots.
class DynamicFov {
public:
    void clear() noexcept { *this = {}; }
    /// `offset_deg`: wanted change now (+ dash, - aim). `cap_deg` >= 0 limits widening only.
    void advance(f32 offset_deg, f32 cap_deg, f32 omega, f32 dt) noexcept;
    [[nodiscard]] f32 value() const noexcept { return spring_.value; }

private:
    Spring<f32> spring_;
};

/// Player comfort settings, applied to the summed layer. Defaults change nothing.
struct Comfort {
    f32 shake = 1.0f;          ///< 0-1: shake, kicks, vibration, carried-camera texture
    f32 head_bob = 1.0f;       ///< 0-1
    bool horizon_lock = false; ///< final roll is 0, whatever its source
    bool reticle = false;
    f32 speed_vignette = 0.0f; ///< 0-1
    f32 fov_deg = 0.0f;        ///< 0 = the scene's own
    f32 fov_kick_cap_deg = 20.0f;
    bool operator==(const Comfort&) const = default;
};
[[nodiscard]] Comfort sanitize(Comfort c) noexcept;

/// Extra vignette for a camera speed / turn rate; 0 while slow.
[[nodiscard]] f32 speed_vignette(f32 speed_mps, f32 turn_dps, f32 strength) noexcept;

} // namespace yr::camera
