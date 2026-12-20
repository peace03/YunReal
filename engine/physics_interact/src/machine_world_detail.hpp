#pragma once

// Item 195: helpers shared by the MachineWorld translation units (doors / pistons, cables).

#include "yunreal/ecs/components.hpp"
#include "yunreal/ecs/transform_math.hpp"
#include "yunreal/physics_interact/rig_math.hpp"

#include <array>
#include <string>

namespace yr::physics_interact::machine_detail {

[[nodiscard]] inline Vec3 v3(const std::array<f32, 3>& a) { return Vec3(a[0], a[1], a[2]); }

[[nodiscard]] inline Vec3 world_point(flecs::entity e, const Vec3& local) {
    if (!e.is_valid() || !e.is_alive() || !e.has<ecs::Transform>()) return Vec3(0.0f);
    const Mat4 m = ecs::world_matrix(e, e.get<ecs::Transform>());
    return Vec3(m * glm::vec4(local, 1.0f));
}

/// Appends the raw bytes of each value (settings signature: a change rebuilds the simulation).
template <class... T>
void put_sig(std::string& sig, const T&... v) {
    (sig.append(reinterpret_cast<const char*>(&v), sizeof v), ...);
}

} // namespace yr::physics_interact::machine_detail
