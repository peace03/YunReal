// Phase K: see lens.hpp.
#include "yunreal/camera/lens.hpp"

#include <algorithm>
#include <cmath>

namespace yr::camera {

namespace {
constexpr f32 kDeg = 57.29577951308232f;
[[nodiscard]] f32 dioptres(f32 m) noexcept { return 1.0f / std::clamp(m, 0.01f, 1.0e5f); }
} // namespace

f32 sensor_height_mm(f32 aspect) noexcept {
    return std::min(kSensorHeightMm, kSensorWidthMm / std::max(aspect, 0.01f));
}

f32 vertical_fov_deg(f32 focal_mm, f32 aspect) noexcept {
    return 2.0f * std::atan(0.5f * sensor_height_mm(aspect) / std::max(focal_mm, 1.0f)) * kDeg;
}

f32 horizontal_fov_deg(f32 focal_mm, f32 aspect) noexcept {
    return 2.0f * std::atan(0.5f * sensor_height_mm(aspect) * aspect / std::max(focal_mm, 1.0f)) * kDeg;
}

f32 focal_length_mm(f32 fov_deg, f32 aspect) noexcept {
    return 0.5f * sensor_height_mm(aspect) / std::tan(0.5f * std::clamp(fov_deg, 0.1f, 179.0f) / kDeg);
}

DepthOfField depth_of_field(f32 focal_mm, f32 f_stop, f32 focus_m) noexcept {
    const f32 f = std::max(focal_mm, 1.0f);
    const f32 s = std::max(focus_m * 1000.0f, f + 1.0f);
    const f32 h = f * f / (std::max(f_stop, 0.1f) * kSharpCocMm) + f;
    return {.near_m = s * (h - f) / (h + s - 2.0f * f) * 0.001f,
            .far_m = s >= h ? 1.0e9f : s * (h - f) / (h - s) * 0.001f,
            .hyperfocal_m = h * 0.001f};
}

f32 exposure_time_s(f32 shutter_angle_deg, f32 fps) noexcept {
    return std::clamp(shutter_angle_deg, 0.0f, 360.0f) / 360.0f / std::max(fps, 1.0f);
}

void FocusPull::set(f32 distance_m) noexcept {
    from_ = to_ = dioptres(distance_m);
    time_ = duration_ = 0.0f;
}

void FocusPull::pull(f32 to_m, f32 seconds) noexcept {
    from_ = 1.0f / distance_m();
    to_ = dioptres(to_m);
    time_ = 0.0f;
    duration_ = std::max(seconds, 0.0f);
}

void FocusPull::retarget(f32 to_m) noexcept { to_ = dioptres(to_m); }

void FocusPull::advance(f32 dt) noexcept { time_ = std::min(time_ + std::max(dt, 0.0f), duration_); }

f32 FocusPull::distance_m() const noexcept {
    const f32 u = duration_ > 0.0f ? time_ / duration_ : 1.0f;
    return 1.0f / (from_ + (to_ - from_) * u * u * (3.0f - 2.0f * u));
}

} // namespace yr::camera
