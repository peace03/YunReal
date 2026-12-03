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

struct ScriptComponent {
    std::string module_path;
    std::string props_json = "{}";
    bool enabled = true;
};

struct SkyAtmosphere {
    f32 sun_intensity = 20.0f;
    std::array<f32, 3> rayleigh_scattering{5.8e-6f, 13.5e-6f, 33.1e-6f};
    f32 mie_scattering = 3.996e-6f;
    f32 mie_anisotropy = 0.8f;
    f32 planet_radius_km = 6360.0f;
    f32 atmosphere_height_km = 60.0f;
    f32 ozone_density = 1.0f;
};

struct PostProcessVolume {
    bool bloom_enabled = true;
    f32 bloom_intensity = 0.08f;
    f32 bloom_threshold = 1.0f;
    bool taa_enabled = true;
    f32 exposure_ev = 0.0f;
    bool volumetric_fog_enabled = true;
    f32 fog_density = 0.015f;
    f32 fog_anisotropy = 0.6f;
    f32 gtao_radius = 1.2f;
    f32 gtao_intensity = 1.0f;
    f32 fog_max_distance = 200.0f;
    f32 fog_height_falloff = 0.035f;
    f32 fog_base_height = 0.0f;
    f32 aerial_perspective_strength = 1.0f;
    f32 tonemap_contrast = 1.0f;
    f32 tonemap_saturation = 1.0f;
    u32 tonemap_look = 0; // 0 = Default, 1 = Punchy
};

// ---- Phase 3 components -------------------------------------------------

struct RigidBody {
    std::string motion_type = "dynamic"; // static | kinematic | dynamic
    f32 mass = 1.0f;
    f32 linear_damping = 0.05f;
    f32 angular_damping = 0.05f;
    f32 gravity_factor = 1.0f;
    bool allow_sleeping = true;
};

struct Collider {
    std::string shape = "box"; // box | sphere | capsule
    std::array<f32, 3> half_extents{0.5f, 0.5f, 0.5f};
    f32 radius = 0.5f;
    f32 height = 1.0f;
    f32 friction = 0.5f;
    f32 restitution = 0.0f;
    bool is_trigger = false;
};

struct AudioSource {
    std::string clip;
    f32 volume = 1.0f;
    f32 pitch = 1.0f;
    bool looping = false;
    bool play_on_start = true;
    bool spatial = true;
    f32 min_distance = 1.0f;
    f32 max_distance = 50.0f;
};

struct AudioListener {
    bool active = true;
    f32 master_volume = 1.0f;
};

struct AnimationPlayer {
    std::string skeleton;
    std::string clip;
    f32 speed = 1.0f;
    f32 time_sec = 0.0f;
    bool looping = true;
    bool playing = true;
};

struct ParticleEmitter {
    f32 rate_per_sec = 100.0f;
    f32 lifetime_sec = 2.0f;
    f32 start_speed = 2.0f;
    f32 start_size = 0.1f;
    std::array<f32, 4> start_color{1.0f, 1.0f, 1.0f, 1.0f};
    std::array<f32, 3> gravity{0.0f, -9.81f, 0.0f};
    u32 max_particles = 4096;
    bool enabled = true;
};

} // namespace yr::ecs
