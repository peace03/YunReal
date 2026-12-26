#pragma once
// Phase K: what the camera aims at. Look-ahead predicts where a moving target will be; the dead / soft
// zones decide how much of a target's motion the camera follows at all.
#include "yunreal/camera/damping.hpp"

namespace yr::camera {

struct LookaheadConfig {
    f32 time_s = 0.0f;       ///< 0 = off
    f32 max_m = 3.0f;
    f32 rise_lambda = 3.0f;  ///< speeding up / turning around: slow, a short dash does not swing the camera
    f32 fall_lambda = 8.0f;  ///< slowing down: fast, the camera does not run past a target that stopped
    bool vertical = false;   ///< false: jumps and falls are not predicted
};

class Lookahead {
public:
    void reset() noexcept { *this = {}; }
    /// Offset to add to the target position.
    Vec3 update(const Vec3& target, const LookaheadConfig& c, f32 dt) noexcept;

private:
    Vec3 previous_{0.0f};
    Vec3 velocity_{0.0f};
    bool init_ = false;
};

struct ZoneConfig {
    /// Half sizes as a share of the half image (0-1), x right, y up. The camera ignores motion inside the
    /// dead zone, eases while the target is between dead and soft zone and never lets it leave the soft one.
    Vec2 dead{0.0f};
    Vec2 soft{0.8f};
    f32 lambda = 6.0f; ///< easing speed in the soft zone (1/s)
};

class ZoneFollow {
public:
    void reset() noexcept { init_ = false; }
    /// Point the camera frames. `right` / `up`: camera axes; `half_view`: metres from the image centre to
    /// its right / top edge at the target's depth. Motion along the view axis is followed as it is.
    Vec3 update(const Vec3& target, const Vec3& right, const Vec3& up, const Vec2& half_view, const ZoneConfig& c,
                f32 dt) noexcept;

private:
    Vec3 focus_{0.0f};
    Vec3 previous_{0.0f};
    bool init_ = false;
};

/// Camera-to-character distance -> how much of the character is dithered away (0 = opaque, 1 = gone).
[[nodiscard]] f32 near_fade(f32 distance_m, f32 start_m, f32 end_m) noexcept;

} // namespace yr::camera
