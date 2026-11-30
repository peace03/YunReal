#pragma once

#include "yunreal/core/types.hpp"

#include <array>
#include <string>

namespace yr::ecs {

// All core ECS components are C++23 aggregate structs so Glaze automatically
// generates JSON codecs and JSON Schemas while Flecs registers runtime fields.

struct Transform {
    std::array<f32, 3> position{0.0f, 0.0f, 0.0f};
    std::array<f32, 3> rotation_euler_deg{0.0f, 0.0f, 0.0f};
    std::array<f32, 3> scale{1.0f, 1.0f, 1.0f};
};

struct Name {
    std::string value;
};

struct Camera {
    f32 fov_deg = 60.0f;
    f32 near_plane = 0.1f;
    f32 far_plane = 1000.0f;
    bool primary = false;
};

struct MeshRenderer {
    std::string mesh;
    std::string material;
    bool cast_shadows = true;
    bool visible = true;
};

struct DirectionalLight {
    std::array<f32, 3> color{1.0f, 0.96f, 0.9f};
    f32 intensity_lux = 95000.0f;
    bool cast_shadows = true;
};

struct PointLight {
    std::array<f32, 3> color{1.0f, 1.0f, 1.0f};
    f32 intensity_lumens = 1500.0f;
    f32 radius = 10.0f;
};

} // namespace yr::ecs
