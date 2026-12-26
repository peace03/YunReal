#pragma once
// Phase K: physical lens on a full-frame 36 x 24 mm sensor. An image wider than 3:2 uses the whole
// 36 mm width and crops the height (as cameras do for 16:9), a narrower one uses the whole 24 mm height.
#include "yunreal/core/types.hpp"

#include <array>

namespace yr::camera {

inline constexpr f32 kSensorWidthMm = 36.0f;
inline constexpr f32 kSensorHeightMm = 24.0f;
inline constexpr std::array<f32, 5> kPrimeLensesMm{24.0f, 35.0f, 50.0f, 85.0f, 135.0f};
/// Circle of confusion that still looks sharp on full frame.
inline constexpr f32 kSharpCocMm = 0.03f;

/// Used sensor height of an image with this aspect (width / height).
[[nodiscard]] f32 sensor_height_mm(f32 aspect) noexcept;
[[nodiscard]] f32 vertical_fov_deg(f32 focal_mm, f32 aspect) noexcept;
[[nodiscard]] f32 horizontal_fov_deg(f32 focal_mm, f32 aspect) noexcept;
[[nodiscard]] f32 focal_length_mm(f32 vertical_fov_deg, f32 aspect) noexcept;

/// Sharp range around the focus distance (metres); far = infinity (1e9) beyond the hyperfocal distance.
struct DepthOfField {
    f32 near_m = 0.0f;
    f32 far_m = 0.0f;
    f32 hyperfocal_m = 0.0f;
};
[[nodiscard]] DepthOfField depth_of_field(f32 focal_mm, f32 f_stop, f32 focus_m) noexcept;

/// Exposure time of a shutter angle: angle / 360 / fps (180 degrees at 24 fps = 1/48 s).
[[nodiscard]] f32 exposure_time_s(f32 shutter_angle_deg, f32 fps) noexcept;

/// Focus ring move between two distances. Runs evenly in dioptres (1 / m) like a lens barrel, with an
/// eased start and stop: a pull from 1 m to infinity does not rush past the near distances.
class FocusPull {
public:
    void set(f32 distance_m) noexcept;
    void pull(f32 to_m, f32 seconds) noexcept;
    /// The point in focus moved: same move, new end.
    void retarget(f32 to_m) noexcept;
    void advance(f32 dt) noexcept;
    [[nodiscard]] f32 distance_m() const noexcept;
    [[nodiscard]] bool pulling() const noexcept { return time_ < duration_; }

private:
    f32 from_ = 0.1f; ///< dioptres
    f32 to_ = 0.1f;
    f32 time_ = 0.0f;
    f32 duration_ = 0.0f;
};

} // namespace yr::camera
