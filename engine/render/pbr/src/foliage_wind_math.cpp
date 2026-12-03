// CPU mirror of shaders/pbr/foliage_wind.slang (culling margins and tests).
#include "yunreal/render/foliage.hpp"

#include <cmath>

namespace yr::render::foliage {

Vec3 instance_local_to_world(const FoliageInstance& instance, Vec3 local) noexcept {
    // Same yaw convention as foliage_rotate_yaw (foliage_common.slang).
    const f32 s = std::sin(instance.yaw);
    const f32 c = std::cos(instance.yaw);
    const Vec3 v = local * instance.scale;
    return Vec3{c * v.x + s * v.z, v.y, -s * v.x + c * v.z};
}

Vec3 wind_displacement(const FoliageWindState& /*wind*/, std::span<const FoliageInteractor> /*interactors*/,
                       const FoliageInstance& /*instance*/, const WindSpecies& /*species*/,
                       const WindVertex& /*vertex*/) noexcept {
    return Vec3{0.0f};
}

f32 wind_max_displacement(const FoliageWindState& /*wind*/, std::span<const FoliageInteractor> /*interactors*/,
                          const WindSpecies& /*species*/, f32 /*scale*/) noexcept {
    return 0.0f;
}

} // namespace yr::render::foliage
