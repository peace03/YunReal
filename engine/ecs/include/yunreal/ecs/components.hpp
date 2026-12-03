#pragma once

#include "yunreal/core/types.hpp"

#include <array>
#include <string>
#include <vector>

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

    // ECR-G08 camera finishing. Defaults keep existing scenes unchanged (AE, DoF, motion blur,
    // flare and LUT off; vignette 0.15; CA 0).
    bool auto_exposure_enabled = false;
    f32 min_ev = -4.0f;
    f32 max_ev = 8.0f;
    f32 adaptation_speed_up = 3.0f;
    f32 adaptation_speed_down = 1.5f;
    /// Fraction of the luminance histogram ignored at the dark / bright end (AE metering).
    f32 histogram_low_percentile = 0.1f;
    f32 histogram_high_percentile = 0.9f;
    bool dof_enabled = false;
    f32 focus_distance_m = 10.0f;
    f32 aperture_f_stop = 2.8f;
    f32 sensor_height_mm = 24.0f;
    bool motion_blur_enabled = false;
    f32 shutter_angle_deg = 180.0f;
    f32 lens_flare_intensity = 0.0f;
    f32 vignette_intensity = 0.15f;
    f32 chromatic_aberration = 0.0f;
    /// Linear RGB gains applied before tone mapping.
    std::array<f32, 3> white_balance{1.0f, 1.0f, 1.0f};
    f32 lut_intensity = 1.0f;
    /// Scene-relative 1024x32 PNG strip (32 slices of 32x32, slice = blue); empty = no LUT.
    /// Kept last: flecs reflection registers the members before it only.
    std::string lut_texture;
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

/// "mesh" / "convex" build the shape from this entity's MeshRenderer.mesh (world matrix incl.
/// parents and scale); without a RigidBody they are static. "mesh" cannot be dynamic.
struct Collider {
    std::string shape = "box"; // box | sphere | capsule | mesh | convex
    std::array<f32, 3> half_extents{0.5f, 0.5f, 0.5f};
    f32 radius = 0.5f;
    f32 height = 1.0f;
    f32 friction = 0.5f;
    f32 restitution = 0.0f;
    bool is_trigger = false;
    /// Query layer bit mask matched by ctx.raycast / ctx.overlapSphere layerMask.
    u32 layer = 1u;
};

/// Jolt CharacterVirtual capsule driven by ctx.moveCharacter (ECR-U04). The entity's Transform
/// position is the feet position + eye_height (a first-person camera entity can own it).
/// Characters must be root entities (the Transform is treated as world space).
struct CharacterController {
    f32 radius = 0.3f;
    f32 height = 1.8f;
    f32 max_slope_deg = 35.0f;
    f32 step_height = 0.2f;
    f32 eye_height = 0.0f;
    f32 gravity_factor = 1.0f;
    f32 coyote_time = 0.1f;
    f32 jump_buffer = 0.1f;
    bool enabled = true;
};

/// One terrain material layer (ECR-G01). Textures tile in world XZ every `tiling_m` meters; all
/// layers of a terrain must share one resolution per map. `height` (R) drives height blending.
struct TerrainLayer {
    std::string albedo;
    std::string normal;
    std::string orm; // R occlusion, G roughness, B metallic
    std::string height;
    f32 tiling_m = 2.0f;
};

/// Heightfield terrain (ECR-G01/G02) rooted at Transform.position (rotation/scale must be
/// identity). Sample (x, z) of the `.r16` heightmap sits at position + (x, 0, z) *
/// sample_spacing_m with height height_offset + height_scale * normalized sample. Rendered as a
/// geometry clipmap; `generate_collider` adds a static Jolt HeightFieldShape.
struct Terrain {
    std::string heightmap; // raw 16-bit little-endian .r16
    u32 heightmap_width = 0;
    u32 heightmap_height = 0;
    f32 sample_spacing_m = 1.0f;
    f32 height_scale = 100.0f;
    f32 height_offset = 0.0f;
    std::vector<std::string> splatmaps; // RGBA8 weights, 1-2 maps (layers 0-3, 4-7)
    std::vector<TerrainLayer> layers;   // 1-8
    u32 cliff_layer = 0;
    f32 cliff_slope_threshold = 0.82f; // |N.y| below this switches to the triplanar cliff layer
    f32 blend_depth = 0.2f;
    std::string macro_albedo;          // far-distance color (replaces the layers past the fade)
    std::string virtual_texture_pack;  // optional .yun.vt SVT pack streamed instead of macro_albedo
    f32 detail_fade_start_m = 40.0f;
    f32 detail_fade_end_m = 120.0f;
    f32 clipmap_cell_m = 0.5f;
    u32 clipmap_levels = 7;
    bool visible = true;
    bool cast_shadows = true;
    bool generate_collider = true;
    f32 friction = 0.5f;
    u32 layer = 1u; // query layer bit mask (like Collider.layer)
};

// ---- Transient runtime components (never serialized into scenes) ----------------------

/// Movement request for the next physics step; consumed (removed) by physics sync_to_ecs.
struct CharacterInput {
    std::array<f32, 3> velocity{0.0f, 0.0f, 0.0f}; // horizontal m/s, y ignored
    f32 jump_speed = 0.0f;                          // > 0 requests a jump (initial up speed)
};

/// Character status written by physics sync_to_ecs after each step.
struct CharacterState {
    bool grounded = false;
    bool on_steep_slope = false;
    std::array<f32, 3> velocity{0.0f, 0.0f, 0.0f};
    std::array<f32, 3> ground_normal{0.0f, 1.0f, 0.0f};
};

/// Render-only camera-space offset (ctx.setCameraOffset): head-bob / shake never move the
/// Transform, so physics and raycast aiming stay steady. Transient, never serialized.
struct CameraOffset {
    std::array<f32, 3> position{0.0f, 0.0f, 0.0f};
    std::array<f32, 3> rotation_deg{0.0f, 0.0f, 0.0f}; // pitch (x), yaw (y), roll (z)
};

/// Render-only rim highlight (ctx.setHighlight); added to the G-Buffer emissive.
struct Highlight {
    std::array<f32, 3> color{1.0f, 0.8f, 0.2f};
    f32 intensity = 1.0f;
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
