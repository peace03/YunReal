#pragma once

#include "yunreal/core/types.hpp"

#include <cmath>
#include <glm/glm.hpp>

namespace yr::combat::detail {

/// yaw 0 = +Z, 90 = +X.
[[nodiscard]] inline Vec3 facing(f32 yaw_deg) noexcept {
    const f32 r = glm::radians(yaw_deg);
    return {std::sin(r), 0.0f, std::cos(r)};
}

[[nodiscard]] inline Vec3 to_world(Vec3 local, Vec3 origin, f32 yaw_deg) noexcept {
    const Vec3 f = facing(yaw_deg);
    const Vec3 right(f.z, 0.0f, -f.x);
    return origin + right * local.x + Vec3(0.0f, local.y, 0.0f) + f * local.z;
}

} // namespace yr::combat::detail
