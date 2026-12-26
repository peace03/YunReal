// Phase K: see damping.hpp.
#include "yunreal/camera/damping.hpp"

namespace yr::camera {

f32 wrap_deg(f32 a) noexcept {
    a = std::fmod(a + 180.0f, 360.0f);
    if (a < 0.0f) a += 360.0f;
    return a - 180.0f;
}

f32 damp_alpha(f32 lambda, f32 dt) noexcept {
    if (!(dt > 0.0f)) return 0.0f;
    if (!(lambda > 0.0f)) return 1.0f;
    return -std::expm1(-lambda * dt);
}

f32 damp_angle(f32 current, f32 target, f32 lambda, f32 dt) noexcept {
    return wrap_deg(current + delta_deg(current, target) * damp_alpha(lambda, dt));
}

} // namespace yr::camera
