#pragma once

#include "yunreal/core/types.hpp"
#include "yunreal/ecs/camera_rig.hpp"
#include "yunreal/ecs/surface_fx.hpp"

#include <array>
#include <cmath>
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
    /// perspective | orthographic (parallel rays along the Transform) | isometric (orthographic rig
    /// around iso_target / iso_focus; the Transform is not used and not changed)
    std::string projection = "perspective";
    f32 ortho_height_m = 12.0f;  ///< metres from the bottom to the top of the image
    f32 iso_yaw_deg = 45.0f;     ///< isometric: side the camera stands on
    f32 iso_pitch_deg = 35.264f; ///< isometric: 35.264 = true isometric, 30 = 2:1 pixel-art tiles
    f32 iso_distance_m = 0.0f;   ///< isometric: camera distance; 0 = automatic
    std::string iso_target;      ///< isometric: entity to follow ("" = the world origin)
    std::array<f32, 3> iso_focus{0.0f, 0.0f, 0.0f}; ///< isometric: offset from the target (m)
};

/// Material override of some parts of a glTF mesh (FoliageSpecies trunk / leaves, MeshRenderer
/// rock or window parts). `part` names the glTF material or glTF mesh of the parts, or "#<n>" for
/// the n-th part (0-based, file order).
struct FoliagePartMaterial {
    std::string part;
    std::string material; // .yun.mat.json, applied after FoliageSpecies.material / MeshRenderer.material
};
using PartMaterial = FoliagePartMaterial;

struct MeshRenderer {
    std::string mesh;
    std::string material;
    bool cast_shadows = true;
    bool visible = true;
    /// Distance LOD (meshes of 2000+ triangles get LOD1/LOD2 at load); false = always LOD0.
    bool lod_enabled = true;
    /// Camera distance (m) where LOD1 / LOD2 start; <= 0 = automatic from the mesh size and FOV.
    f32 lod1_distance = 0.0f;
    f32 lod2_distance = 0.0f;
    /// ECR-G15: .yun.mat.json per glTF part, applied after `material` (list order; first 16 count).
    /// Lets materials baked into a glTF use the .yun.mat-only keys (terrain_blend_*, parallax_*
    /// with a height texture, interior_*) on just the parts that need them. Empty = unchanged.
    std::vector<PartMaterial> part_materials;
};

/// A virtual person drawn by the portrait renderer over the scene. The Transform places the soles on the ground (position)
/// and turns the person (yaw, rotation_euler_deg.y; 0 = facing +Z). Paths are relative to the working directory.
struct PortraitPerson {
    std::string person;
    std::string pool = "assets/third_party/nobody/gnm_pool.yhpool";
    std::string shaders = "shaders/third_party/nobody";
    bool hair = true;
};

struct DirectionalLight {
    std::array<f32, 3> color{1.0f, 0.96f, 0.9f};
    f32 intensity_lux = 95000.0f;
    bool cast_shadows = true;
    /// Sun shadow range (m): the 4 CSM cascades cover [near, min(Camera.far_plane, this)], so a
    /// shorter range means denser near-field shadows. <= 0 = no cap (the camera far plane).
    f32 shadow_max_distance = 120.0f;
    /// Texels per side of each CSM cascade (clamped to 256-4096; 0 = the renderer default, 2048 in
    /// the runtime). Lower values cut the cost of alpha-tested casters (foliage) that fill the near
    /// cascades, at the price of softer shadows.
    u32 shadow_resolution = 0;
};

struct PointLight {
    std::array<f32, 3> color{1.0f, 1.0f, 1.0f};
    f32 intensity_lumens = 1500.0f;
    f32 radius = 10.0f;
    /// Emitter sphere radius (m) for the soft ray-traced shadows of PostProcessVolume.many_lights
    /// (0 = hard point shadows). The deferred point-light loop ignores it.
    f32 source_radius = 0.0f;
    /// Fire flicker 0-1 (torches, braziers): the intensity follows a per-light noise of the simulated
    /// clock down to (1 - flicker). 0 (default) = steady.
    f32 flicker = 0.0f;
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

    // ECR-G07 dynamic sky (opt-in: both false keeps the previous sky, IBL and lighting).
    /// Hillaire 2020 LUT sky + per-frame Sky-SH/round-robin IBL; overrides environment_hdri and
    /// tints the DirectionalLight by the atmosphere's sun transmittance (moon below -4 deg).
    bool dynamic_sky = false;
    /// Raymarched volumetric clouds (spherical shell) and their shadow on the ground.
    bool cloud_enabled = false;
    f32 cloud_coverage = 0.5f;     ///< 0 = clear sky, 1 = overcast
    f32 cloud_type = 0.5f;         ///< 0 = stratus (flat) .. 1 = cumulus (towering)
    f32 cloud_density = 1.0f;      ///< extinction multiplier
    f32 cloud_base_m = 1500.0f;    ///< layer bottom above the ground
    f32 cloud_thickness_m = 2500.0f;
    std::array<f32, 2> cloud_wind{10.0f, 0.0f}; ///< XZ drift (m/s of sim time)
    f32 cloud_shadow_strength = 1.0f;           ///< 0 = no cloud shadow on direct sun light
    /// Moonlight as a fraction of the DirectionalLight intensity (opposite the sun, bluish).
    f32 moon_intensity = 0.02f;

    // Sky brightness apart from the camera exposure (defaults keep the previous image).
    /// Radiance scale of the visible sky (environment_hdri / default environment background, the
    /// analytic and dynamic sky) and of its mirror image on water. Raise PostProcessVolume.exposure_ev
    /// for a dark forest floor and lower this to keep the sky from blowing out.
    f32 sky_intensity = 1.0f;
    /// Linear RGB tint of the visible sky (e.g. warm a white-cloud HDRI toward a dusk sky).
    std::array<f32, 3> sky_tint{1.0f, 1.0f, 1.0f};
    /// Scale of the image-based (environment) diffuse and specular light on every lit surface.
    f32 ibl_intensity = 1.0f;

    // Time of day (opt-in; the default keeps the DirectionalLight Transform rotation as the sun).
    /// Local solar time in hours (0-24); >= 0 places the sun from it, latitude_deg and day_of_year
    /// and overrides the DirectionalLight rotation (shadows, sky, fog and water follow).
    f32 time_of_day_h = -1.0f;
    f32 latitude_deg = 45.0f;   ///< -90..90 (north positive)
    f32 day_of_year = 172.0f;   ///< 1..366 (172 = June solstice)
    f32 north_heading_deg = 0.0f; ///< world yaw of north: 0 = north is -Z and east +X (Transform yaw sense)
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
    /// ECR-G09 screen-space contact shadows of the sun (depth-buffer march toward the sun) and
    /// micro-shadowing (AO-driven direct light occlusion). Defaults (off) keep existing scenes bit-identical.
    bool contact_shadows_enabled = false;
    f32 contact_shadow_max_length_m = 0.5f;
    f32 micro_shadow_intensity = 0.0f; ///< 0 = off, 1 = full saturate(|NdotL| + 2 ao^2 - 1)
    /// Screen-space reflection occlusion of the environment (sky) specular on opaque surfaces:
    /// a reflected ray that hits on-screen geometry (trees over a roof, a wall beside a window)
    /// reflects that geometry's sky-lit colour instead of the open sky. 0 (default) = off, 1 = full.
    f32 ssr_sky_occlusion = 0.0f;
    /// Sky-lit fog (needs SkyAtmosphere.dynamic_sky): > 0 replaces the fixed bluish ambient of the
    /// froxel fog and local fog volumes with this scale of the dynamic sky's radiance (Sky-SH),
    /// phase-weighted by fog_anisotropy. 0 (default) keeps the fixed ambient (image unchanged).
    f32 fog_sky_ambient = 0.0f;
    /// Smooth froxel reconstruction: the fog composite samples the froxel volume with a cubic
    /// B-spline across the screen (4 taps instead of 1), so fog volumes with high-contrast noise
    /// (wisps, smoke) lose their froxel-sized blocks. false (default) keeps trilinear (unchanged).
    bool fog_smooth_froxels = false;
    /// Leaf transmission (back-lit thin translucency, stage 2.5 bundle 4): 0 (default) keeps the
    /// previous thin-translucency term. 1 tints the light through a leaf by its pigment (albedo^2 /
    /// luminance: same brightness, deeper yellow-green, as light crosses the pigment layer twice)
    /// and adds the sky light that reaches the back face (irradiance from -N). Between = blend.
    f32 foliage_transmission = 0.0f;
    /// GTAO distance fade: where the world gtao_radius projects to fewer than this many pixels the
    /// horizon search cannot resolve it (its samples land meters apart on far slopes and paint
    /// column streaks), so the AO fades to none from this size down to a third of it. 0 (default)
    /// keeps the previous image (the radius is clamped to 3 px and AO stays on at any distance).
    f32 gtao_min_radius_px = 0.0f;
    /// 2026 lighting A (needs ray query): DDGI-style probe GI. Camera-centred scrolling probe grid in
    /// 3 cascades (spacing probe_gi_spacing_m, x4 per cascade), rays against the RT meshes and the
    /// terrain, Chebyshev visibility against light leaks, no bake. Replaces the IBL irradiance where
    /// probes cover. false (default) = the previous image.
    bool probe_gi_enabled = false;
    f32 probe_gi_spacing_m = 2.0f;
    f32 probe_gi_intensity = 1.0f;
    u32 probe_gi_rays = 64;
    u32 probe_gi_method = 0; // 0 = DDGI probe cascades, 1 = surface hash cache (comparison path)
    /// ECR-G14 probe GI look (defaults = the previous image, bit for bit). ground_bounce scales the
    /// albedo of terrain ray hits (the warm bounce of sunlit sand / grass, 0-4); tint multiplies the
    /// probe irradiance; ibl_mix 0-1 blends it back toward the IBL irradiance (1 = IBL only).
    f32 probe_gi_ground_bounce = 1.0f;
    std::array<f32, 3> probe_gi_tint{1.0f, 1.0f, 1.0f};
    f32 probe_gi_ibl_mix = 0.0f;
    /// 2026 lighting B (needs ray query): ReSTIR DI over every PointLight, with ray-traced shadows
    /// and a spatio-temporal denoiser, at a fixed cost per pixel. Replaces the unshadowed point-light
    /// loop. false (default) = the previous image.
    bool many_lights_enabled = false;
    u32 many_lights_candidates = 8;
    bool many_lights_reuse = true; // spatiotemporal reservoir reuse (false = per-pixel RIS only)
    /// Item 176 low-cost photoreal finish (all 0 by default = the previous image, bit for bit).
    /// Procedural, texture-free surface finish of every mesh 0-1: macro albedo / roughness variation
    /// against tiling repeats, a micro detail normal up close, and smudges / fine scratches / dust
    /// that break "perfect CG" reflections. A material opts out with scalars.surface_detail 0.
    f32 surface_detail = 0.0f;
    /// Terrain cliffs (steeper than Terrain.cliff_slope_threshold) 0-1: world-aligned strata with
    /// ledge creases, a fracture network and vertical weathering streaks.
    f32 rock_detail = 0.0f;
    f32 rock_detail_scale = 1.0f; ///< feature size multiplier (1 = ~1.5 m strata, ~2.5 m blocks)
    /// ECR-G16: camera distance (m) where rock detail starts fading out, gone at twice it; on huge
    /// walls the strata read as contour lines from afar. 0 (default) = no distance fade.
    f32 rock_detail_fade_distance_m = 0.0f;
    /// ECR-G16 0-1: low-frequency (~40 m) patches where the detail fades out, so a large face is
    /// not banded edge to edge. 0 (default) = uniform.
    f32 rock_detail_patchiness = 0.0f;
    /// Film grain 0-1 (luma-weighted, animated, after tone mapping; ~0.3 = subtle 35 mm stock).
    f32 film_grain = 0.0f;
    /// Item 195 gaze-design debug views at the end of tone mapping (0 = off, the normal image):
    /// 1 value check (perceptual lightness L* as grey), 2 saturation heat map (sRGB HSV saturation,
    /// black 0 -> blue -> green -> yellow -> red 1), 3 value zones (L* posterized into 5 bands).
    u32 debug_view = 0;
    /// Phase H-b lens droplets: rain drops, trickles, splashes and dust on the camera lens that
    /// refract the image before tone mapping. Off (default) = the previous image, no pipeline and no
    /// pass. On, the weather's rain weight (scaled by the camera pitch and the cover above it) wets
    /// the lens and camera.splash throws water / dust at it; a clean lens costs nothing.
    bool lens_droplets_enabled = false;
    f32 lens_droplets_amount = 1.0f;        ///< rain coverage multiplier 0-2
    f32 lens_droplets_size = 1.0f;          ///< drop size multiplier 0.25-4
    f32 lens_droplets_refraction = 1.0f;    ///< UV refraction strength 0-3
    f32 lens_droplets_blur = 1.0f;          ///< blur inside the drops 0-4
    f32 lens_droplets_highlight = 1.0f;     ///< glint strength 0-4
    f32 lens_droplets_trickle = 1.0f;       ///< runner amount and speed 0-4 (0 = resting drops only)
    f32 lens_droplets_evaporation_s = 6.0f; ///< seconds until a wet lens is dry again
    /// Scene-relative 1024x32 PNG strip (32 slices of 32x32, slice = blue); empty = no LUT.
    /// Kept last: flecs reflection registers the members before it only.
    std::string lut_texture;
};

/// ECR-G09 World Partition (one per scene, on a persistent entity; its Transform.position is the
/// grid origin). Cells `cell_<x>_<z>.yun.cell.json` in `cells_dir` (scene-relative) cover
/// [x, x + 1) * cell_size_m by [z, z + 1) * cell_size_m and stream in around the camera: loaded
/// within load_radius_m, unloaded past unload_radius_m (hysteresis), HLOD proxies (cells_dir
/// `hlod.manifest.json`) shown up to hlod_radius_m while the detailed cell is not active.
struct WorldPartition {
    std::string cells_dir;
    f32 cell_size_m = 128.0f;
    f32 load_radius_m = 256.0f;
    f32 unload_radius_m = 320.0f;
    f32 hlod_radius_m = 1200.0f;
    /// Main-thread time per frame spent on GPU uploads and entity creation of loaded cells.
    f32 commit_budget_ms = 1.5f;
    /// Frames an unloaded cell's GPU assets survive (and until their last submission completed).
    u32 destroy_delay_frames = 3;
};

/// ECR-G09 deferred decal: projects onto the G-Buffer inside the entity's unit box
/// (Transform: local [-0.5, 0.5]^3, projected along local -Y). Textures are scene-relative.
struct Decal {
    std::string albedo;
    std::string normal;
    std::array<f32, 4> color{1.0f, 1.0f, 1.0f, 1.0f}; ///< rgb tint, a opacity
    f32 albedo_strength = 1.0f;
    f32 normal_strength = 1.0f;
    f32 roughness = 0.5f;
    f32 roughness_strength = 0.0f; ///< 0 = roughness untouched
    /// Surfaces tilted past this angle from the projection axis fade out.
    f32 angle_fade_deg = 70.0f;
    /// Camera distance (m) past which the decal fades out (0 = never).
    f32 fade_distance_m = 64.0f;
    i32 sort_order = 0; ///< higher draws later (on top)
    bool visible = true;
    /// Item 176 procedural kind, no texture needed: "" (texture / flat colour), "crack",
    /// "water_stain", "moss", "grime". A texture, when set, multiplies the pattern.
    std::string kind;
    f32 pattern_scale_m = 1.0f; ///< pattern feature size on the decal plane (m)
    u32 seed = 0;
    /// Trim sheet: sub-rectangle (u0, v0, u1, v1) of albedo / normal mapped onto the box.
    std::array<f32, 4> uv_rect{0.0f, 0.0f, 1.0f, 1.0f};
    /// ECR-G18: procedural kinds only. The pattern's own albedo (near-black for crack / stain /
    /// grime: a darkening that vanishes on dark basalt) moves toward this linear albedo by
    /// stain_mix 0-1 (e.g. pale salt / lime efflorescence, rust-orange runs). 0 = unchanged.
    std::array<f32, 3> stain_color{0.6f, 0.58f, 0.52f};
    f32 stain_mix = 0.0f;
};

/// Item 176 light shaft card: a cheap art-directed beam of sunlight (window light, a gap in the
/// forest canopy) inside the entity's unit box (Transform: local [-0.5, 0.5]^3), the light
/// travelling along local -Y. Additive in-scattering clipped by the scene depth; brightness follows
/// the sun (DirectionalLight colour x illuminance), so it fades at night. No volumetric fog needed.
struct LightShaft {
    std::array<f32, 3> color{1.0f, 0.92f, 0.8f}; ///< linear tint on top of the sun colour
    f32 intensity = 1.0f;     ///< in-scattering scale (1 = light dusty air)
    f32 phase_g = 0.6f;       ///< forward scattering 0-0.9: brighter looking toward the sun
    f32 softness = 0.5f;      ///< 0-1 share of the cross-section fading to the edge
    f32 noise_strength = 0.5f; ///< 0-1 dust streaks along the beam
    f32 near_fade_m = 2.0f;   ///< dims as the camera nears / enters the beam
    /// true: the box's local -Y turns to the sun direction every frame (position and scale kept).
    bool align_to_sun = false;
    u32 seed = 0;
    bool visible = true;
};

/// Local volumetric fog (valley fog, lake mist, forest-floor haze, smoke column): adds density to
/// the froxel volumetric fog inside the entity's unit box (Transform: local [-0.5, 0.5]^3, like
/// Decal). Needs PostProcessVolume.volumetric_fog_enabled and only shows within fog_max_distance;
/// the 10 visible volumes nearest the camera render (render::kMaxLocalFogVolumes).
struct LocalFogVolume {
    std::string shape = "box";             ///< "box" | "ellipsoid"
    f32 density = 0.05f;                   ///< extinction (1/m) at the lowest point of the volume
    std::array<f32, 3> albedo{1.0f, 1.0f, 1.0f}; ///< linear scattering colour (smoke: grey)
    /// 1/m exponential fall-off with world height above the volume's lowest point (0 = uniform).
    f32 height_falloff = 0.0f;
    f32 edge_softness = 0.3f;              ///< 0..1 share of the half-size faded at the border
    f32 noise_strength = 0.5f;             ///< 0..1 density modulation by drifting 3D noise
    f32 noise_scale_m = 6.0f;              ///< noise feature size (m)
    std::array<f32, 3> wind_mps{0.3f, 0.0f, 0.1f}; ///< noise drift (rising smoke: +Y)
    bool visible = true;
};

/// Runtime-only tag of entities created by World Partition streaming (cells and HLOD proxies):
/// never saved, checkpointed or patched.
struct StreamedCell {};

// ---- Phase 3 components -------------------------------------------------

struct RigidBody {
    std::string motion_type = "dynamic"; // static | kinematic | dynamic
    f32 mass = 1.0f;
    f32 linear_damping = 0.05f;
    f32 angular_damping = 0.05f;
    f32 gravity_factor = 1.0f;
    bool allow_sleeping = true;
    /// Item 195: Jolt LinearCast CCD (fast doors / projectiles); default discrete + speculative contacts.
    bool ccd = false;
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
    /// ECR-A01 acoustic material (AudioListener.acoustics): energy absorbed per bounce 0-1 and the
    /// gain (dB, <= 0) of sound passing through. Static box and mesh colliders take part.
    f32 acoustic_absorption = 0.1f;
    f32 acoustic_transmission_db = -30.0f;
    /// Item 195 object layer: "" (auto: static / interactable / prop) | static | prop | interactable |
    /// player | ai_sensor | debris. Static bodies always use STATIC unless "ai_sensor".
    std::string group;
    /// Item 195: Jolt enhanced internal edge removal (static floor / wall meshes: no seam snagging).
    bool enhanced_edges = false;
    /// Item 195: entity-local offset of the shape (Asset Conditioner proxies off the pivot).
    std::array<f32, 3> center{0.0f, 0.0f, 0.0f};
    /// Item 195: "mesh" / "convex" collision model override (e.g. a conditioned *.collision.glb of
    /// convex hulls); empty = MeshRenderer.mesh.
    std::string mesh;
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

/// One terrain material layer (ECR-G01). Textures tile in world XZ every `tiling_m` meters; sizes may
/// differ (all are resampled to the largest side, square). `height` (R) drives height blending.
struct TerrainLayer {
    std::string albedo;
    std::string normal;
    std::string orm; // R occlusion, G roughness, B metallic
    std::string height;
    f32 tiling_m = 2.0f;
    /// ECR-A02: proc:footsteps `hardness` (0-1: grass 0.2, sand/dirt 0.45, gravel 0.6, stone 0.9) of
    /// this layer; footsteps on the terrain take the splat-weighted mix (the cliff layer on slopes).
    /// < 0 = not set: a terrain with no layer set leaves the clip's hardness unchanged.
    f32 footstep_hardness = -1.0f;
};

/// Terrain-local XZ rectangle (meters from Transform.position) cut out of the rendered terrain:
/// G-Buffer, shadow casters and SVT feedback skip it (e.g. a hero mesh or cave entrance drawn there).
/// `cut_collider` also removes it from the heightfield collider, rounded inward to whole cells.
struct TerrainHole {
    std::array<f32, 2> min{0.0f, 0.0f};
    std::array<f32, 2> max{0.0f, 0.0f};
    bool cut_collider = false;
};

/// Holes past this many valid ones are ignored by the renderer and the collider alike.
inline constexpr u32 kMaxTerrainHoles = 8;
/// Item 213: layer cap of a Terrain with a control map (5-bit layer ids).
inline constexpr u32 kMaxTerrainControlLayers = 32;

/// A hole is used only with finite min < max on both axes (invalid ones do not count toward the cap).
[[nodiscard]] inline bool terrain_hole_valid(const TerrainHole& h) noexcept {
    return std::isfinite(h.min[0]) && std::isfinite(h.min[1]) && std::isfinite(h.max[0]) && std::isfinite(h.max[1]) &&
           h.min[0] < h.max[0] && h.min[1] < h.max[1];
}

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
    std::vector<TerrainLayer> layers;   // 1-8 (1-32 with control_map)
    /// Item 213 (Phase E3, Terrain3D-style control map): raw 32-bit LE `.r32`, one texel per heightmap
    /// sample: base layer = bits 27-31, overlay layer = 22-26, overlay blend = 14-21 (0-255), hole = bit 2
    /// (other bits ignored). Set = up to 32 layers and `splatmaps` ignored; "" = the splat-map path.
    std::string control_map;
    u32 cliff_layer = 0;
    f32 cliff_slope_threshold = 0.82f; // |N.y| below this switches to the triplanar cliff layer
    f32 blend_depth = 0.2f;
    std::string macro_albedo;          // far-distance color (replaces the layers past the fade)
    std::string virtual_texture_pack;  // optional .yun.vt SVT pack streamed instead of macro_albedo
    /// Optional detail normal map over the whole terrain (same UV as macro_albedo, also with the SVT):
    /// RGBA8 tangent normal over the heightmap surface, top-down projected (R = +X, G = +Z, B = up);
    /// (128, 128, 255) is flat up to the 8-bit offset (128 decodes to +1/255: ~0.3 degrees); a failed
    /// load is warned and skipped.
    std::string macro_normal;
    f32 macro_normal_strength = 1.0f;  // 0-1 scale of its tangent xy
    /// Cliff-layer normal map triplanar at this tile size (m) on cliff slopes at every distance (mid /
    /// far cliff relief past the detail fade); 0 = off.
    f32 steep_detail_tiling_m = 0.0f;
    f32 steep_detail_strength = 1.0f;  // 0-1
    f32 detail_fade_start_m = 40.0f;
    f32 detail_fade_end_m = 120.0f;
    /// Near-field macro tint 0-1 (0 = off): layer albedo scaled by low-frequency macro color /
    /// layer tile average, so the layers keep their detail but average to the macro color.
    f32 macro_tint_strength = 0.0f;
    f32 macro_tint_blur_m = 0.0f;      // macro texel floor (m) of the tint color; 0 = macro resolution
    /// Layer anti-tiling: noise-picked per-area UV offsets break the tile repetition (a second
    /// fetch only in transition bands). false = unchanged output.
    bool anti_tiling = false;
    /// Layer arrays block-compressed at load (albedo + height BC3, normal / ORM BC1): ~1/6 of the
    /// RGBA8 VRAM, small color / normal quantization. false = uncompressed, unchanged output.
    bool compress_layers = false;
    std::vector<TerrainHole> holes;    // at most 8
    f32 clipmap_cell_m = 0.5f;
    u32 clipmap_levels = 7;
    bool visible = true;
    bool cast_shadows = true;
    bool generate_collider = true;
    f32 friction = 0.5f;
    u32 layer = 1u; // query layer bit mask (like Collider.layer)
};

/// One scattered foliage species (ECR-G03): LOD0 `mesh`, optional `lod1_mesh` (empty = LOD0 mesh
/// again) and an 8x8 octahedral impostor baked at load past `impostor_distance_m` (0 = none).
/// Density, scale, height, slope (`min_normal_y`) and splat rules drive the deterministic scatter.
/// Most FoliageSpecies.placements one species keeps (the rest are dropped with a warning).
inline constexpr u32 kMaxFoliagePlacements = 65536;

/// One explicitly placed instance (terrain-local XZ like FoliageField.area_min; no scatter rules).
struct FoliagePlacement {
    /// x, z: terrain-local meters. y: meters above the terrain surface (placements_on_terrain) or
    /// above the terrain entity origin (otherwise).
    std::array<f32, 3> position{0.0f, 0.0f, 0.0f};
    f32 yaw_deg = 0.0f; // around +Y
    f32 scale = 1.0f;
};


struct FoliageSpecies {
    std::string mesh;
    std::string lod1_mesh;
    std::string material; // optional .yun.mat.json override of all the mesh materials
    std::vector<FoliagePartMaterial> part_materials; // per-part overrides (LOD0 and LOD1), at most 16
    f32 lod1_distance_m = 30.0f;
    f32 impostor_distance_m = 80.0f;
    f32 cull_distance_m = 400.0f;
    f32 fade_width_m = 4.0f;
    f32 density_per_m2 = 0.1f;
    f32 min_scale = 0.8f;
    f32 max_scale = 1.2f;
    f32 min_height_m = -10000.0f;
    f32 max_height_m = 10000.0f;
    f32 min_normal_y = 0.8f;
    i32 splat_layer = -1; // terrain layer (0-7) whose splat weight gates placement; -1 = any
    f32 min_splat_weight = 0.5f;
    bool cast_shadows = true;
    f32 trunk_sway = 1.0f;     // ECR-G04 wind response weights
    f32 branch_flutter = 1.0f;
    f32 leaf_jitter = 1.0f;
    /// Hierarchical (Pivot Painter) wind: every separate mesh piece (branch, card, frond) rotates
    /// around its attachment point after the pieces hanging from it, the trunk bends length-
    /// preserving. Pivots are baked from the mesh at load. false = the translation weights above.
    bool pivot_wind = false;
    /// Slope grounding of scattered instances (rocks, stumps): the base goes to the lowest terrain
    /// height under a footprint circle of this radius (mesh meters, times the instance scale), so
    /// the downhill side does not float on slopes. 0 = the height at the pivot only.
    f32 ground_radius_m = 0.0f;
    /// Extra burying of scattered instances below that base (mesh meters, times the instance scale).
    f32 sink_m = 0.0f;
    /// Terrain-local XZ rectangle of this species' scatter, inside the field area (both zero = the
    /// field area): small plants that are culled at tens of meters stay near the walkable part and do
    /// not spend the shared max_instances budget over the whole terrain.
    std::array<f32, 2> area_min{0.0f, 0.0f};
    std::array<f32, 2> area_max{0.0f, 0.0f};
    /// Explicit instances, in addition to the density scatter (density_per_m2 = 0: placements only).
    /// They skip the height/slope/splat/hole/area rules and the max_instances thinning.
    std::vector<FoliagePlacement> placements;
    bool placements_on_terrain = true; // placement y is relative to the terrain surface
};

/// GPU-driven foliage scattered over the Terrain of the same entity (ECR-G03). `area_min/max`
/// limit the scatter to a terrain-local XZ rectangle (both zero = whole terrain).
struct FoliageField {
    std::vector<FoliageSpecies> species; // at most 16
    u32 seed = 1;
    u32 max_instances = 500000;
    std::array<f32, 2> area_min{0.0f, 0.0f};
    std::array<f32, 2> area_max{0.0f, 0.0f};
    /// Optional RGBA8 placement masks (0-2, channels 0-3 / 4-7, same UV as Terrain.splatmaps): when set,
    /// FoliageSpecies.splat_layer reads these channels instead of the rendering splat maps.
    std::vector<std::string> placement_masks;
    /// Skip instances inside the Terrain's holes (the renderer's valid ones); false = scatter over them.
    bool respect_holes = false;
    bool visible = true;
    /// Sun shadow cascades (0-4, from the nearest) whose casters use the species' LOD1 mesh. Later
    /// cascades draw every caster of a species with an impostor as that impostor: far cascade
    /// texels are coarser than the mesh card detail, and the mesh casters cost most of the shadow
    /// time. 4 = mesh casters in every cascade.
    u32 shadow_mesh_cascades = 4;
};

/// GPU-generated grass (stage 2.5) over the Terrain of the same entity: every frame a compute pass
/// places opaque cubic Bezier blades on a world-anchored jittered grid around the camera (frustum
/// and distance culled, thinned and widened with distance), clumped by two noise levels (large
/// density patches, small clumps sharing height/lean/tint). Blades inherit the terrain albedo and
/// normal at their root (root AO, far blades shade like the ground) and bend with the WindSettings
/// gust field (large swell + fine flutter) and a top-down interaction render target that
/// CharacterControllers press down and that recovers over `recover_time_s`. No alpha test, no CSM
/// casters (they receive shadows).
struct GrassField {
    bool visible = true;
    f32 density_per_m2 = 48.0f;  // blades per m2 at full density (patch/layer/slope rules multiply)
    f32 radius_m = 32.0f;        // blades end here; they shrink into the ground over fade_m
    f32 fade_m = 10.0f;
    f32 lod_distance_m = 8.0f;   // 7-segment blades inside, 3-segment blades past it
    f32 far_keep = 0.3f;         // share of blades kept at radius_m (kept ones widen to keep coverage)
    f32 min_height_m = 0.25f;    // blade height range (clump and patch scale it)
    f32 max_height_m = 0.55f;
    f32 width_m = 0.012f;        // root width
    f32 bend = 0.35f;            // rest curvature 0-1
    std::array<f32, 3> base_color{0.10f, 0.16f, 0.035f}; // linear albedo above the ground blend
    std::array<f32, 3> tip_color{0.30f, 0.32f, 0.10f};
    f32 color_variation = 0.35f; // per-clump hue/value jitter 0-1
    f32 ground_blend = 0.3f;     // share of the blade height that inherits the terrain albedo
    f32 root_ao = 0.35f;         // material AO at the root (1 = none)
    f32 roughness = 0.55f;
    f32 translucency = 0.45f;
    f32 clump_size_m = 0.7f;     // small clumps (Voronoi): shared height, lean away from the center
    f32 clump_strength = 0.6f;   // 0-1
    f32 patch_size_m = 10.0f;    // large density patches (value noise)
    f32 patch_coverage = 0.65f;  // 0-1 share of the ground the patches cover
    std::array<f32, 8> layer_density{1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f}; // per splat layer
    f32 min_normal_y = 0.75f;    // steeper ground stays bare
    f32 min_altitude_m = -10000.0f; // world Y range of the roots (e.g. above a lake)
    f32 max_altitude_m = 10000.0f;
    f32 wind_response = 1.0f;    // scales the WindSettings bend
    f32 recover_time_s = 2.0f;   // interaction trail recovery (e-folding time)
    u32 max_blades = 400000;
    u32 seed = 1;
    // Phase H-b "one blade, any biome" (samples/grass/biomes/*.yun.grass.json, MCP grass.set). The
    // blade gradient is root (root_color / terrain albedo) -> base_color (middle) -> tip_color. The
    // defaults below render exactly as before.
    f32 tip_taper = 0.6f;        // width falloff exponent toward the tip (small = blunt, large = needle)
    f32 rest_lean = 0.0f;        // extra rest lean 0-1 of every blade; `bend` shapes the arc of it
    f32 clump_tightness = 0.0f;  // 0-1 roots gather toward their clump center (tussocks)
    std::array<f32, 3> root_color{0.05f, 0.06f, 0.02f}; // linear albedo at the root, see root_ground_inherit
    f32 root_ground_inherit = 1.0f; // 1 = the root is the terrain albedo, 0 = root_color
    std::array<f32, 3> macro_color{0.25f, 0.22f, 0.06f}; // large-scale patches blend toward this albedo
    f32 macro_strength = 0.0f;   // 0-1
    f32 macro_scale_m = 12.0f;   // size of the colour patches
    f32 backlight = 0.0f;        // 0-2 extra glow of blades seen against the sun (scales translucency)
    std::array<f32, 3> backlight_color{0.55f, 0.65f, 0.12f}; // albedo the light takes through the blade
};

/// Global wind field (ECR-G04, first one in the world): drives foliage trunk sway, branch flutter
/// and leaf jitter; characters (CharacterController feet) push foliage within interaction_radius_m.
struct WindSettings {
    std::array<f32, 2> direction{1.0f, 0.0f}; // world XZ
    f32 strength = 1.0f;
    f32 gust_strength = 0.5f;
    f32 turbulence_scale_m = 24.0f;
    f32 scroll_speed = 4.0f; // m/s the gust noise travels along direction
    f32 interaction_radius_m = 0.8f;
    f32 interaction_strength = 1.0f;
    bool enabled = true;
    /// Item 191 hierarchical motion of pivot-wind foliage: trunk 1-3 deg, branches 5-10 deg at
    /// 1-2 Hz, leaves 15-30 deg at 4-8 Hz, each child riding its parent's motion from its
    /// attachment point, per-instance rate and phase, a gust front travelling downwind through the
    /// crown. false = the earlier slow sways (item 181 and before).
    bool hierarchy_motion = true;
    /// Foliage shading normals rotate with the swaying elements (lighting follows the motion).
    bool animated_normals = true;
    /// Foliage wind debug view (flat colours in the G-Buffer albedo, emissive in the lit image):
    /// 0 off, 1 hierarchy (trunk grey, branches red/orange/yellow/violet by pivot depth, leaves
    /// black at the attachment point to green at the tip), 2 motion weight (blue 0 -> red 1).
    u32 debug_view = 0;
};

/// Rain wetness (2.5-B2, first enabled one in the world) over the terrain and the opaque meshes:
/// porous surfaces darken and get a water film (roughness toward ~0.1), puddles fill terrain hollows
/// (heightmap centre below its ring average, patch noise, layer micro relief) and the low points of
/// material height maps (`.yun.mat` height_puddles), and rain ripples ring on the puddles.
struct SurfaceWetness {
    f32 wetness = 0.5f;               // 0-1 darkening / film on exposed surfaces
    f32 puddle_coverage = 0.3f;       // 0-1 water level (0 = no puddles)
    f32 puddle_scale_m = 6.0f;        // puddle patch noise size
    f32 hollow_radius_m = 2.0f;       // terrain hollow test radius
    f32 hollow_depth_m = 0.06f;       // hollow depth that counts as fully low
    f32 puddle_roughness = 0.05f;
    f32 puddle_min_normal_y = 0.92f;  // puddles only on flatter ground
    f32 rain_intensity = 0.0f;        // 0-1 ripple drops (0 = no rain)
    f32 ripple_size_m = 0.35f;        // ripple cell size
    f32 ripple_strength = 0.25f;      // ripple normal slope scale
    bool enabled = true;
};

/// Item 181 dynamic weather (first enabled one in the world): one state + intensity drives the sky
/// (cloud cover, haze, sky brightness) and sun, the froxel fog density, the WindSettings (foliage
/// Pivot wind), the water (wave amplitude, chop, whitecaps), the SurfaceWetness (ground darkening,
/// puddles, ripples), camera-centred GPU weather particles (rain streaks, fog motes, wind-blown
/// leaves) and the procedural rain / wind audio, blended over transition_s. Applied on top of the
/// authored components every frame (they are never rewritten), so "clear" with settled weights
/// renders exactly as the scene without a Weather. MCP: weather.set / weather.get.
struct Weather {
    std::string state = "clear"; ///< target: "clear" | "fog" | "rain" | "wind" | "storm" (rain + wind)
    f32 intensity = 1.0f;        ///< 0-1 strength of the target state
    f32 transition_s = 20.0f;    ///< seconds a full 0 -> 1 blend takes (0 = jump)
    bool particles = true;       ///< GPU rain / fog mote / leaf particles around the camera
    f32 particle_density = 1.0f; ///< 0-1 share of the fixed particle budget that is drawn
    bool enabled = true;
    // Live blend weights (0-1), advanced toward the target by the simulation step. Saved, so a scene
    // reloads mid-weather; author them equal to the target for weather that is already settled.
    f32 fog = 0.0f;
    f32 rain = 0.0f;
    f32 wind = 0.0f;
    f32 wetness = 0.0f; ///< ground wetness: follows the rain, dries slower than it stops
};

/// Water surface (ECR-G05/G06): a camera-centered clipmap at `sea_level_y`, infinite (ocean) or
/// clamped to a disc of `radius_m` around the entity's world XZ position and/or the world rectangle
/// `bounds_xz` (lake, pool; the rim fades over `edge_softness_m`). Transform is otherwise ignored. Every visible WaterSurface is rendered with its own parameters (up to 8; unbounded
/// ones first, the first body drives shore wetness, caustics and shore_foam_mask). Waves come from
/// `wave_mode` ("gerstner" | "fft"); `reflection_mode` "ibl" | "ssr" | "planar" (calm water) |
/// "rt" (ray query; falls back to "ssr" without it).
struct WaterSurface {
    bool visible = true;
    f32 sea_level_y = 0.0f;
    std::string wave_mode = "gerstner";
    f32 wave_height_m = 0.6f;  // significant wave height Hs
    f32 wave_length_m = 40.0f; // dominant wavelength (also the shore swell)
    f32 wind_speed_mps = 8.0f;
    f32 wind_dir_deg = 0.0f;   // from +X toward +Z
    f32 wind_spread = 0.7f;    // directional spread 0-1
    f32 choppiness = 0.6f;     // Gerstner steepness Q / FFT lambda
    f32 wave_speed_scale = 1.0f;
    u32 wave_seed = 1u;
    // Optics: Beer-Lambert absorption (1/m) and in-scattering
    std::array<f32, 3> absorption_rgb{0.45f, 0.07f, 0.02f};
    std::array<f32, 3> scatter_color{0.0f, 0.20f, 0.26f};
    f32 scatter_strength = 1.0f;
    f32 max_depth_m = 60.0f; // absorption path cap (independent of the refraction offset cap)
    f32 edge_fade_m = 0.15f;
    // Foam
    f32 shore_foam_depth_m = 1.2f;
    f32 shore_foam_intensity = 1.0f;
    f32 crest_foam_threshold = 0.0f; // Jacobian below threshold (+ soft band) foams
    f32 crest_foam_intensity = 1.0f;
    std::string foam_texture;          // optional (procedural noise without it)
    /// Optional RGBA8 shore foam mask: R (linear 0-1) scales shore_foam_intensity per world XZ, with the
    /// same UV as Terrain.splatmaps / FoliageField.placement_masks of the first Terrain (clamped past its
    /// edges). Crest foam is not masked. Empty = unmasked (bit-identical).
    std::string shore_foam_mask;
    std::string detail_normal_texture; // optional tiling ripple normal map
    // Clipmap
    u32 clipmap_levels = 6;
    f32 clipmap_cell_m = 0.5f;
    // G06
    std::string reflection_mode = "ssr";
    f32 reflection_strength = 1.0f;
    f32 caustics_intensity = 1.0f;
    f32 caustics_scale_m = 6.0f;
    f32 caustics_max_depth_m = 12.0f;
    f32 wet_band_m = 0.6f;  // wet height above sea level
    f32 wet_runup_m = 0.8f; // wave run-up amplitude
    f32 wet_darken = 0.5f;
    f32 wet_roughness_drop = 0.7f;
    /// World XZ rectangle (min x, min z, max x, max z) the surface covers; max <= min on either
    /// axis (default all zero) = unbounded ocean.
    std::array<f32, 4> bounds_xz{0.0f, 0.0f, 0.0f, 0.0f};
    /// Disc radius (m) around the entity's world XZ position; 0 = no disc. With bounds_xz too, the
    /// surface covers their intersection.
    f32 radius_m = 0.0f;
    /// Rim fade width (m) of a disc/rectangle body (also fades its caustics at the rim).
    f32 edge_softness_m = 1.0f;
    // Open-ocean FFT options (all opt-in: the defaults render exactly as before).
    /// Sea state: "manual" (peak wavelength wave_length_m, Hs wave_height_m) | "jonswap" (fetch-limited
    /// peak and Hs from wind_speed_mps and fetch_km) | "phillips" (Tessendorf, fully developed from
    /// wind_speed_mps). Drives the FFT spectrum, the Gerstner set and the shore swell alike.
    std::string wave_spectrum = "manual";
    f32 fetch_km = 100.0f; // "jonswap" fetch (km)
    /// 0-1: breaks the FFT tile repetition (offset-tile blend and cascade amplitude / whitecap
    /// variation by world-space noise). 0 = off.
    f32 detiling = 0.0f;
    /// Waves (displacement, normals) fade out toward the shore over this water depth (m), and crest
    /// foam turns into surf on the way to the shore foam. 0 = off.
    f32 shallow_depth_m = 0.0f;
    /// Longest reflected ray the "ssr" reflection marches (m). Far shores and mountains past the
    /// default reach (0 = a quarter of the camera far plane) reflect the sky instead of themselves.
    f32 ssr_max_distance_m = 0.0f;
    /// FFT crest foam persists and fades over this many seconds after the crest has passed
    /// (accumulated in the FFT tiles). 0 = off (foam only on the breaking crest itself).
    f32 foam_decay_s = 0.0f;
    /// Whitecap coverage follows wind_speed_mps (Monahan whitecap law, W ~ U^3.41): calmer seas lose
    /// their whitecaps, stronger winds foam more; crest_foam_threshold is kept at 8 m/s. false = off.
    bool whitecaps_from_wind = false;
    // Interactive ripples: rigid bodies, character capsules and skinned characters' legs that move
    // through the surface push waves on a small height grid around the camera (added on top of the waves).
    /// 0 = off (default, bit-identical); 1 = natural. The closest body with it on owns the one grid.
    f32 ripple_strength = 0.0f;
    f32 ripple_area_m = 16.0f;    // side of the grid; ripples fade out before its border
    u32 ripple_resolution = 512u; // cells per side (64-1024): area / resolution = finest ripple detail
    f32 ripple_decay_s = 2.5f;    // a ripple shrinks to 1/e in this time; 7x this after the last contact it stops computing
    f32 ripple_caustics = 1.0f;   // sunlight the ripples focus on the bed (0 = off), also without caustics_intensity
    f32 ripple_caustics_depth_m = 1.0f; // water depth that light is sharpest at (about the real depth)
    // Splashes from the same contacts: a tearing film where a body falls in or ploughs fast, and droplets.
    f32 splash_strength = 0.0f; // 0 = off (default, bit-identical); 1 = natural. Same one body as the ripples
    f32 splash_droplets = 1.0f; // number of droplets (0 = film only)
    /// Contact line where the water meets whatever stands in it: a thin groove and highlight, fine bubbles in
    /// patches, and a dark glossy wet band 8 x meniscus_width_m up the solid; 0 = off (default, bit-identical),
    /// 1 = natural.
    f32 meniscus_strength = 0.0f;
    f32 meniscus_width_m = 0.008f;
};

/// Waterfall (2.5-B3): a falling sheet of water along `path` (entity-local points, top first,
/// the entity's world transform applied; its local +X is the across-sheet axis). The streaks flow
/// with a two-phase flowmap and stretch as gravity accelerates the water from `lip_speed_mps`;
/// foam grows with the drop and where the sheet meets rocks or the pool (scene depth). A foam disc
/// of `pool_foam_radius_m` spreads on the pool at the last point. Spray / mist at the foot: add a
/// VfxEffect (flipbook) next to it.
struct Waterfall {
    std::vector<std::array<f32, 3>> path; // 2-16 points, top first
    f32 width_m = 3.0f;
    f32 spread = 1.5f;          // width multiplier at the foot
    f32 bulge_m = 0.15f;        // convex bow of the cross-section
    f32 lip_speed_mps = 1.5f;
    f32 stretch = 1.0f;         // 0-1 gravity stretch of the streaks
    f32 streak_scale_m = 0.5f;
    f32 flow_cycle_s = 1.0f;    // flowmap phase period
    f32 opacity = 0.9f;
    f32 foam = 0.85f;
    f32 foam_depth_m = 0.6f;    // depth-fade foam band at rocks / the pool
    std::array<f32, 3> water_color{0.45f, 0.56f, 0.52f};
    f32 pool_foam_radius_m = 0.0f;
    bool enabled = true;
};

/// Item 194 (Phase C1) tactile mechanism on a dynamic RigidBody + box/convex Collider entity (root
/// entity). The runtime joins it to the world with a Jolt joint built from the spawn pose:
/// "door" hinge about `axis` through `pivot` (limits in rad), "drawer" slider along `axis` (limits in
/// m), "valve" free hinge whose turns are counted, "cable_plug" rope of cable_length_m to
/// `cable_anchor` that snaps into the `socket` entity within snap_radius_m, "prop" a loose throwable
/// body (CCD). pivot / axis are entity-local; value / done are written back every step.
struct Interactable {
    std::string kind = "prop"; // prop | door | drawer | valve | cable_plug
    std::array<f32, 3> pivot{0.0f, 0.0f, 0.0f};
    std::array<f32, 3> axis{0.0f, 1.0f, 0.0f};
    f32 limit_min = 0.0f;
    f32 limit_max = 1.75f;
    f32 friction = 2.0f;        ///< joint friction: N*m (door, valve) or N (drawer)
    f32 target_turns = 2.0f;    ///< valve: turns (either direction) that count as done
    std::string socket;         ///< cable_plug: socket entity id
    f32 snap_radius_m = 0.08f;  ///< cable_plug
    f32 cable_length_m = 1.6f;  ///< cable_plug
    std::array<f32, 3> cable_anchor{0.0f, 0.0f, 0.0f}; ///< cable_plug: world cable root
    f32 max_grab_force_n = 0.0f; ///< 0 = Interactor default
    /// door: acoustic transmission (dB) of the closed door; open doors stop blocking sound.
    f32 closed_transmission_db = -35.0f;
    bool enabled = true;
    // Live state (written by the runtime every step).
    f32 value = 0.0f;  ///< door angle rad / drawer offset m / valve turns / plug distance to socket m
    bool done = false; ///< door open (> half), drawer open (> half), valve at target_turns, plug connected
};

/// Item 194: first-person grabber on the camera / character entity. While its grab input is held
/// the entity under the screen center (within reach_m) is pulled by a soft spring toward a hand
/// anchor; mouse motion drags the anchor (doors, drawers, valves) or the camera carries it (props).
struct Interactor {
    bool enabled = true;
    f32 reach_m = 2.5f;
    f32 drag_m_per_px = 0.0025f;  ///< hand anchor travel per mouse pixel while dragging a mechanism
    std::string grab_mode = "spring"; ///< spring (Jolt 6DOF motors) | pd (direct PD force)
    f32 spring_hz = 6.0f;
    f32 max_force_n = 500.0f;
    f32 break_distance_m = 0.9f;  ///< hand-object separation that releases the grab
    f32 throw_speed_mps = 8.0f;   ///< release speed of a thrown prop along the view
    /// Item 195: render-only first-person arm (two-bone IK from the shoulder to the hand anchor)
    /// while grabbing, in `hand_material` (.yun.mat.json, scene-relative). false = no arm.
    bool show_hand = false;
    std::string hand_material;
};

/// Item 194: collision sounds for the scene (first enabled one). Contacts whose estimated impulse
/// reaches min_impulse play `clip` (default the procedural "proc:impact") at the contact, louder and
/// brighter with the impulse; at most max_per_second.
struct ImpactAudio {
    bool enabled = true;
    std::string clip = "proc:impact";
    f32 min_impulse = 0.6f;   ///< N*s
    f32 full_impulse = 30.0f; ///< N*s that plays at full volume
    f32 volume = 1.0f;
    u32 max_per_second = 24;
};

/// Item 195: hydraulic piston of a rigid machine hierarchy (no skinning). The entity is the
/// cylinder, pivoting about its own origin: every step its local +Y is turned toward the world
/// position of `target` (an attachment entity, e.g. on a moving door leaf) and the `rod` entity
/// (its child) slides along that +Y so the rod end stays on the target:
/// rod local y = distance - rod_offset_m.
struct HydraulicPiston {
    std::string target; ///< entity id of the rod-end attachment point
    std::string rod;    ///< child entity id of the rod
    f32 rod_offset_m = 0.0f;
    bool enabled = true;
    f32 extension = 0.0f; ///< live: base -> target distance (m)
};

/// Item 195: motorized pressure door with a scripted sequence. Locked until `trigger` (an entity
/// with an Interactable, e.g. a valve) is done or `command` is "open": then equalizing (the
/// `steam` ParticleEmitters run, the `status_lights` blink amber) for equalize_s, unlocking (the
/// `bolts` slide along their local +X by bolt_travel_m) for unlock_s, then opening: Jolt slider
/// motors drive `leaf_a` along +axis and `leaf_b` along -axis by travel_m (dynamic bodies, so an
/// obstacle stalls them at motor_force_n). Status lights: red locked, amber blinking busy, green
/// open (PointLight colour); `status_lamps` = up to 3 mesh entities [locked, busy, open] of which
/// only the current one is visible (busy blinks). Live state is saved.
struct PressureDoor {
    std::string leaf_a;
    std::string leaf_b; ///< optional second leaf (opposite direction)
    std::array<f32, 3> axis{1.0f, 0.0f, 0.0f}; ///< world slide direction of leaf_a
    f32 travel_m = 0.7f;
    f32 open_speed_mps = 0.35f;  ///< motor target ramp
    f32 motor_force_n = 6000.0f;
    f32 motor_hz = 4.0f;
    std::string trigger;         ///< entity id with an Interactable; empty = command only
    std::string command;         ///< "" | "open" | "close": set by scripts / MCP
    f32 equalize_s = 2.5f;
    f32 unlock_s = 0.8f;
    std::vector<std::string> bolts;
    f32 bolt_travel_m = 0.08f;
    std::vector<std::string> steam;          ///< ParticleEmitter entities (enabled while equalizing)
    std::vector<std::string> status_lights;  ///< PointLight entities
    std::vector<std::string> status_lamps;   ///< mesh entities [locked, busy, open]
    bool enabled = true;
    // Live state
    std::string state = "locked"; ///< locked | equalizing | unlocking | opening | open
    f32 state_time_s = 0.0f;
    f32 open_fraction = 0.0f;
};

/// Item 195: hanging cable / hose (XPBD particle chain, render-only: nothing else collides with it).
/// Ends follow the world positions of `start` / `end` (+ their entity-local offsets); empty `start`
/// = this entity. Drawn as overlapping cylinder segments in `material`.
struct Cable {
    std::string start;
    std::string end;
    std::array<f32, 3> start_offset{0.0f, 0.0f, 0.0f};
    std::array<f32, 3> end_offset{0.0f, 0.0f, 0.0f};
    f32 length_m = 2.0f;
    u32 segments = 20;
    f32 radius_m = 0.012f;
    std::string material;
    f32 stretch_compliance = 0.0f; ///< m/N (0 = inextensible)
    f32 bend_compliance = 0.5f;    ///< softness of the i..i+2 bending links
    f32 damping = 0.4f;            ///< 1/s velocity damping
    u32 substeps = 6;
    bool collide = true;           ///< particles collide with the physics world (ray per particle)
    f32 friction = 0.5f;
    bool cast_shadows = true;
    bool visible = true;
};

/// Item 195: diegetic render-to-texture screen. A compute pass draws `lines` (monospace grid of
/// columns x rows cells, MSDF glyphs) into a width x height texture that materials sample through
/// the texture path "rtt://<name>" (name = `name`, or the entity id). `{Entity.value}` /
/// `{Entity.done}` / `{Entity.state}` / `{Entity.open}` in a line show live Interactable /
/// PressureDoor state (item 196: `{Stalker.state}` / `{Director.state}` and `open` / `bar` = stalker
/// awareness / director tension); a line starting with '!' uses `alert_color`, '#' `accent_color`.
struct DiegeticScreen {
    std::string name;
    u32 width = 512;
    u32 height = 320;
    u32 columns = 40;
    u32 rows = 14;
    std::vector<std::string> lines;
    std::array<f32, 3> text_color{0.45f, 1.0f, 0.85f};
    std::array<f32, 3> accent_color{1.0f, 0.75f, 0.25f};
    std::array<f32, 3> alert_color{1.0f, 0.25f, 0.18f};
    std::array<f32, 3> background{0.01f, 0.03f, 0.035f};
    f32 brightness = 1.0f;
    f32 scanlines = 0.25f;  ///< 0-1 CRT line darkening
    f32 vignette = 0.3f;
    bool cursor = true;     ///< blinking block after the last line
    f32 refresh_hz = 10.0f; ///< live-value redraw rate (text changes redraw at once)
    std::string font;       ///< TrueType file; empty = system monospace (Consolas), read at runtime
    bool enabled = true;
};

/// Item 196: navigation mesh + crowd settings of the scene (first enabled one; scenes without it,
/// AiDirector or AiStalker never touch the AI layer). Tiled Recast mesh over the static, non-trigger
/// box Colliders; PressureDoor leaves and door Interactables (plus every other moving box when
/// `dynamic_obstacles`) are obstacles: when one moves, the tiles it touched are rebuilt.
struct AiNavigation {
    bool enabled = true;
    f32 cell_size_m = 0.1f;
    f32 cell_height_m = 0.05f;
    f32 agent_radius_m = 0.35f;
    f32 agent_height_m = 1.8f;
    f32 agent_climb_m = 0.35f;
    f32 tile_size_m = 4.0f;
    std::string rebuild = "tiles";   ///< tiles | full | flags
    std::string avoidance = "rvo2";  ///< rvo2 | detour_crowd | none
    u32 max_tiles_per_step = 1;      ///< tile rebuild budget (~1 ms per 4 m tile)
    bool dynamic_obstacles = false;  ///< also crates and other dynamic boxes
    bool debug_draw = false;         ///< marker at each stalker's target (render-only debug)
    std::string debug_material;
};

/// Item 196: AI director (pacing) of the scene's stalkers, separate from their senses. Tension
/// (0-1) rises with stalker proximity / pursuit and decays otherwise. Phases: dormant (until
/// `wake_door` starts opening) -> build_up (hints: every hint_interval_s an idle stalker is sent to
/// a point near the player) -> peak (tension >= peak_threshold, free hunt for peak_hold_s) ->
/// relax (stalkers withdraw and may not come within relax_distance_m of the player for relax_s).
/// Player noise: footsteps (walk / run by speed), PressureDoor sequences, physics impacts.
struct AiDirector {
    bool enabled = true;
    u32 seed = 196;
    std::string player;     ///< entity id; empty = first Interactor / CharacterController
    std::string wake_door;  ///< PressureDoor entity id; empty = awake from the start
    f32 tension_rise_per_s = 0.2f;
    f32 tension_decay_per_s = 0.04f;
    f32 proximity_radius_m = 10.0f;
    f32 peak_threshold = 0.75f;
    f32 peak_hold_s = 8.0f;
    f32 relax_s = 18.0f;
    f32 relax_distance_m = 12.0f;
    f32 hint_interval_s = 25.0f;
    f32 hint_radius_m = 5.0f;
    f32 footstep_sneak_db = 38.0f;   ///< at 1 m, below sneak_speed_mps
    f32 footstep_walk_db = 52.0f;
    f32 footstep_run_db = 70.0f;     ///< at or above run_speed_mps
    f32 sneak_speed_mps = 1.0f;
    f32 run_speed_mps = 2.6f;
    f32 door_db = 88.0f;             ///< PressureDoor equalizing / opening / closing
    f32 impact_db_min = 45.0f;       ///< physics impacts: min .. max by strength
    f32 impact_db_max = 80.0f;
    // Live state (saved)
    std::string phase = "dormant";   ///< dormant | build_up | peak | relax
    f32 tension = 0.0f;
    f32 phase_time_s = 0.0f;
    f32 hint_timer_s = 0.0f;
    u32 hints = 0;
    u64 rng = 0;                     ///< generator state (0 = derive from seed)
};

/// Item 196: hearing / sight-driven stalker (one NavMesh agent). The entity's Transform is the feet
/// position, yawed to its motion. States: dormant | patrol | investigate | search | chase | recover
/// (backs off for 6 s after a catch) | return | retreat. Noises are heard through walls and around door edges (query_sound_attenuation over the
/// acoustic BVH); loud ones are investigated at run speed. Sight: range, field of view and a clear
/// line in the same BVH. `body` (a child entity) bobs with the gait (render-only rigid hierarchy).
struct AiStalker {
    bool enabled = true;
    u32 seed = 1;
    std::vector<std::string> patrol; ///< waypoint entity ids (looped)
    f32 walk_speed_mps = 1.1f;
    f32 run_speed_mps = 3.0f;
    f32 radius_m = 0.35f;
    f32 hearing_threshold_db = 20.0f;
    f32 sight_range_m = 9.0f;
    f32 sight_fov_deg = 110.0f;
    f32 eye_height_m = 1.7f;
    f32 search_radius_m = 3.0f;
    f32 search_s = 8.0f;
    f32 lose_s = 4.0f;
    f32 catch_radius_m = 0.9f;
    f32 position_error_m = 1.5f;     ///< noise position error at the threshold (shrinks when loud)
    f32 patrol_pause_s = 1.5f;
    std::string body;                ///< child entity bobbed by the gait (optional)
    // Live state (saved)
    std::string state = "patrol";
    f32 state_time_s = 0.0f;
    std::array<f32, 3> target{0.0f, 0.0f, 0.0f};
    std::array<f32, 3> last_known{0.0f, 0.0f, 0.0f};
    f32 last_heard_db = -200.0f;
    f32 awareness = 0.0f;            ///< 0-1, sight exposure
    u32 patrol_index = 0;
    u32 heard = 0;                   ///< noises that crossed the threshold
    u32 catches = 0;
    f32 gait_phase = 0.0f;
    u64 rng = 0;
};

/// Item 202 (Phase D1-a): GPU-skinned character conditioned by tools/character_conditioner
/// (MCP character.condition). Transform = feet position, yaw = facing (+Z forward at yaw 0). Walks
/// `path` at `speed_mps` (idle / walk / stop / reach) with stride + orientation warping, distance
/// matching on stops, time warping on the reach, foot IK on the physics ground and URO by screen
/// size. Scenes without SkinnedCharacter / VatCrowd create no skinning pass and no resource.
struct SkinnedCharacter {
    std::string character;                   ///< .character.json, relative to the scene file
    bool enabled = true;
    std::vector<std::array<f32, 3>> path;    ///< world waypoints (feet), walked in order
    bool loop = true;                        ///< false: stop at the last waypoint (distance matching)
    f32 speed_mps = 1.2f;
    f32 turn_rate_deg = 200.0f;              ///< facing turn limit; orientation warping covers the rest
    f32 pause_s = 0.0f;                      ///< idle at every waypoint
    bool reach_at_end = false;               ///< reach once stopped at the end (non-loop paths)
    f32 reach_contact_s = 1.0f;              ///< gameplay time of the reach contact after the stop
    bool foot_ik = true;
    std::string lod = "auto";                ///< auto (URO by screen height) | full | half | quarter
    std::string ik_solver = "two_bone";      ///< two_bone | fabrik
    std::string twist = "deform";            ///< deform (twist joints) | rigid (plain LBS, comparison)
    std::string material;                    ///< .yun.mat.json (optional; overrides the factors below)
    std::array<f32, 4> base_color{0.62f, 0.64f, 0.68f, 1.0f};
    f32 roughness = 0.38f;
    f32 metallic = 0.55f;
    std::array<f32, 3> emissive{0.0f, 0.0f, 0.0f};
    bool ray_traced = true;                  ///< in the RT scene (BLAS refit each skinned frame)
    std::string pose_clip;                   ///< QA: hold this clip at pose_time_s (empty = state machine)
    f32 pose_time_s = 0.0f;
    /// Item 204 soft tissue (XPBD tetrahedral regions on top of the skin): "" = off (default),
    /// "all" or a comma list of face, biceps_l, biceps_r, belly.
    std::string soft_tissue;
    f32 soft_activation = 0.0f;              ///< manual muscle activation of face / belly (biceps follow the elbow)
    u32 soft_substeps = 4;
    /// Phase I-1b sewn garments (pack:garment): "" = none (default), or a comma list of .garment.json
    /// paths relative to the scene, innermost first (e.g. trousers, then the shirt over them).
    std::string garments;
    /// Phase J-1 strand hair: "" = none (default), a .hair.json recipe relative to the scene, or "auto" =
    /// the one the character's own .character.json names. Rigid to the head joint.
    std::string hair;
    /// Phase J-3 skin and eyes: "" = none (default, the plain material), or a .skin.json recipe relative to the scene.
    std::string skin;
    /// Phase J-4 face shape: "" = none (default, the mesh as it is), or a .face.json preset relative to the scene.
    std::string face;
    /// Phase J-2b, all off by default. pose_correctives: strength 0..1 of the character's .correctives.bin
    /// (muscle and fold shapes, near characters only); joint_limits: clamp poses to anatomical ranges;
    /// self_collision: push arms out of the torso, pelvis and thighs.
    f32 pose_correctives = 0.0f;
    bool joint_limits = false;
    bool self_collision = false;
    // Live state (saved)
    std::string state = "idle";
    u32 waypoint = 0;
    f32 state_time_s = 0.0f;
};

/// Item 202: background crowd of a conditioned character as vertex animation (VAT, baked once at
/// load from `clip`): no per-instance skinning, one instanced draw. Instances are scattered in
/// `extent` (x, z half sizes) around the entity with random phase and yaw.
struct VatCrowd {
    std::string character;                   ///< .character.json, relative to the scene file
    std::string clip = "idle";
    bool enabled = true;
    u32 count = 32;
    std::array<f32, 2> extent{6.0f, 6.0f};
    f32 min_spacing_m = 0.9f;
    u32 seed = 1;
    f32 fps = 30.0f;                         ///< bake rate
    f32 playback = 1.0f;
    std::string material;
    std::array<f32, 4> base_color{0.62f, 0.64f, 0.68f, 1.0f};
    f32 roughness = 0.38f;
    f32 metallic = 0.55f;
};

/// Item 205 (Phase D1-c) forensic scan mode (first enabled one of the scene). While `active`, every
/// enabled ForensicScannable is outlined after tone mapping (object-ID mask + edge, dashed X-ray
/// where geometry hides it) and a scan wave expands from the camera (or `origin`) at wave_speed_mps,
/// revealing the targets it passes. Scenes without it register no forensic pass.
struct ForensicScan {
    bool active = false;
    bool origin_camera = true;               ///< wave starts at the camera when the scan starts
    std::array<f32, 3> origin{0.0f, 0.0f, 0.0f};
    f32 wave_speed_mps = 9.0f;
    f32 range_m = 30.0f;
    f32 outline_px = 2.0f;
    bool xray = true;
    std::string mask = "id";                 ///< id | jittered (stencil-like comparison mode)
    // Live state (saved)
    f32 wave_time_s = 0.0f;
};

/// Item 205: object the forensic scan outlines (needs a MeshRenderer on the same entity).
struct ForensicScannable {
    bool enabled = true;
    std::string label;
    std::string category = "clue";           ///< clue | evidence | hazard | person (default colours)
    std::array<f32, 3> color{0.0f, 0.0f, 0.0f}; ///< zero = category colour
    bool revealed = false;                   ///< live: the scan wave reached it (saved)
};

/// Item 205: 3D analysis overlay anchored at the entity: an MSDF label (text + detail line) with a
/// leader line, and an optional trajectory polyline drawn in screen space (dashed behind geometry).
struct ForensicOverlay {
    bool enabled = true;
    std::string text;
    std::string detail;
    std::array<f32, 3> anchor_offset{0.0f, 0.0f, 0.0f};
    std::array<f32, 4> color{0.35f, 0.9f, 1.0f, 1.0f};
    std::vector<std::array<f32, 3>> trajectory; ///< world points
    f32 line_width_px = 2.5f;
};

/// Item 205: hologram of `mesh` at the entity, composited after tone mapping (depth pre-pass +
/// additive Fresnel, scanlines, flicker; the scene hides it). `prepass` false = comparison mode.
struct ForensicHologram {
    bool enabled = true;
    std::string mesh;                        ///< glTF / procedural:// key like MeshRenderer.mesh
    std::array<f32, 3> color{0.3f, 0.85f, 1.0f};
    f32 intensity = 1.0f;
    f32 fresnel_power = 2.5f;
    f32 scanline_density = 140.0f;
    f32 flicker = 0.1f;
    bool prepass = true;
};

/// Item 205: forensic timeline. "record" keeps the last duration_s of character palettes, dynamic
/// bodies and debris at record_hz (keyframe pose cache); "scrub" freezes physics, AI and characters
/// and renders the recorded pose at time_s (seconds since the oldest kept keyframe). Never saved as
/// scrubbing: a loaded scene starts recording.
struct ForensicTimeline {
    bool enabled = true;
    f32 record_hz = 30.0f;
    f32 duration_s = 20.0f;
    std::string mode = "record";             ///< record | scrub
    f32 time_s = 0.0f;
};

/// Item 205: breakable glass pane / prop. Voronoi pre-fracture (manifold) of a box of half_extents
/// (or the entity's MeshRenderer mesh when `source` = "mesh") into `pieces` shards, at scene load
/// ("prefracture") or at the break ("runtime", comparison). Breaking (MCP forensics.break or
/// `broken` = true) hides the MeshRenderer and spawns the shards as dynamic "debris" bodies with a
/// radial impulse from impact_point (entity-local).
struct Destructible {
    bool enabled = true;
    std::string kind = "glass";              ///< glass | prop
    std::string source = "box";              ///< box | mesh
    std::string fracture = "prefracture";    ///< prefracture | runtime
    std::array<f32, 3> half_extents{0.6f, 0.9f, 0.006f};
    u32 pieces = 64;
    u32 seed = 1;
    std::array<f32, 3> impact_point{0.0f, 0.0f, 0.0f};
    f32 impact_bias = 0.6f;
    f32 impulse = 0.6f;                      ///< N*s per kg of shard mass, radial from the impact
    f32 density_kg_m3 = 2500.0f;
    std::string material;                    ///< .yun.mat.json of the shards (empty = MeshRenderer's)
    bool broken = false;                     ///< live (saved)
};

/// Item 213 (Phase E3): streamed chunked SDF voxel volume meshed with Transvoxel (32^3-cell chunks, up to
/// four LODs, sphere edits through MCP voxel.edit). An overlay for caves / diggable ground on top of the
/// heightfield Terrain (cut the overlap with a TerrainHole). World space: the entity Transform is unused.
/// shape: "terrain" (yr::noise height field carved by 3D cave noise) | "blob" (closed noisy sphere).
struct VoxelVolume {
    bool enabled = true;
    std::string shape = "terrain";
    f32 voxel_size_m = 0.5f;         ///< LOD0 sample spacing
    u32 lod_count = 3;               ///< 1-4
    f32 view_distance_m = 128.0f;    ///< x / z half extent of the streamed box around the camera
    f32 lod_split_factor = 1.0f;     ///< a chunk splits while the camera is closer than this x its size
    std::array<f32, 2> y_range_m{-32.0f, 64.0f};
    u32 seed = 1337;
    f32 base_height_m = 0.0f;
    f32 height_amplitude_m = 16.0f;
    f32 height_frequency = 0.006f;
    u32 height_octaves = 4;
    f32 cave_frequency = 0.03f;
    f32 cave_threshold = 0.55f;      ///< >= 1: no caves
    f32 cave_depth_m = 30.0f;
    std::array<f32, 3> blob_center{0.0f, 0.0f, 0.0f};
    f32 blob_radius_m = 20.0f;
    f32 blob_noise_m = 4.0f;
    std::string material;            ///< optional .yun.mat.json (albedo projected triplanar)
    std::array<f32, 3> color{0.42f, 0.37f, 0.31f};
    f32 roughness = 0.9f;
    f32 triplanar_tiling_m = 4.0f;   ///< world size (m) of one albedo repeat
    /// Transvoxel transition cell width (share of a cell, 0-0.5); 0 = cells in the chunk face.
    f32 transition_width = 0.0f;
    bool generate_collider = true;   ///< static mesh bodies for the shown LOD0 chunks
    f32 friction = 0.7f;
    u32 layer = 1u;                  ///< query layer bit mask of the colliders
    u32 workers = 2;                 ///< meshing threads (1-16)
    bool debug_lod_colors = false;   ///< tint chunks by LOD (LOD0 red, 1 green, 2 blue, 3 yellow)
};

/// Item 208 (Phase D1-d): drives a clue / deduction graph (`*.yun.narrative.json`, see
/// yunreal/narrative/narrative_graph.hpp) with Blackboard hint escalation. One per scene (the first
/// enabled one is used).
struct NarrativeDirector {
    bool enabled = true;
    std::string graph;                       ///< .yun.narrative.json, relative to the scene file
    std::array<f32, 3> hint_thresholds_s{45.0f, 90.0f, 150.0f};
    f32 hint_failure_scale = 0.8f;
    f32 hint_min_scale = 0.4f;
    u32 hint_scans_per_level = 3;
    bool hint_highlight = true;              ///< hint level >= 2 highlights the target's NarrativeClue entity
    std::vector<std::string> fired;          ///< live: fired node ids in order (saved, replayed on load)
};

/// Item 208: binds an entity to a graph node. A ForensicScannable on the same entity fires the node
/// when the scan wave reveals it (on_scan); MCP narrative.act fires it directly.
struct NarrativeClue {
    bool enabled = true;
    std::string node;
    bool on_scan = true;
};

/// Item 208: camera director on the camera entity: priority stack of explore / scan / dialogue /
/// cutscene shots (or the FSM + blend tree comparison) with a sphere-cast spring arm. Writes the
/// entity's Transform and Camera.fov_deg every rendered frame.
struct CameraDirector {
    bool enabled = true;
    std::string target;                      ///< followed character entity id
    std::string partner;                     ///< dialogue partner entity id
    std::string focus;                       ///< scan focus entity id
    std::string mode = "stack";              ///< stack | fsm
    std::string shot = "explore";            ///< base shot: explore | scan | dialogue
    f32 arm_length = 3.0f;
    f32 pivot_height = 1.55f;
    f32 probe_radius = 0.2f;                 ///< 0 = ray cast (comparison)
    f32 blend_s = 0.6f;
    bool collide = true;
    // Phase K. The defaults keep the behaviour above.
    /// blend (smooth cross-fade) | inertialize (keeps the camera's velocity and acceleration)
    std::string transition = "blend";
    /// Explore framing: follow (behind the target) | side (fixed direction) | dolly (on `dolly_points`)
    std::string framing = "follow";
    f32 framing_fov_deg = 50.0f;             ///< side and dolly
    f32 side_yaw_deg = 0.0f;                 ///< side: the camera looks along this yaw
    f32 side_distance_m = 9.0f;
    std::vector<std::array<f32, 3>> dolly_points; ///< world space, 2 or more
    bool dolly_closed = false;
    f32 dolly_damping = 4.0f;                ///< speed the dolly follows with (1/s, 0 = rigid)
    std::array<f32, 2> dead_zone{0.0f, 0.0f}; ///< half size, share of the half image: ignored motion
    std::array<f32, 2> soft_zone{0.0f, 0.0f}; ///< the target never leaves it; [0, 0] = zones off
    f32 zone_damping = 6.0f;
    f32 lookahead_s = 0.0f;                  ///< aim where the target will be; 0 = off
    f32 lookahead_max_m = 2.0f;
    f32 ignore_thin_m = 0.0f;                ///< poles and stalks thinner than this do not push the arm
    u32 collide_mask = 0xFFFFFFFFu;          ///< Collider.layer bits that push the arm
    f32 fade_start_m = 0.0f;                 ///< the target dithers out closer than this; 0 = off
    f32 fade_end_m = 0.3f;                   ///< ... and is gone here
};

/// Item 208: authored cutscene shot (this entity's Transform and fov); active pushes a request on
/// every CameraDirector, look_at aims it at another entity.
struct CameraShot {
    bool active = false;
    i32 priority = 30;
    f32 fov_deg = 50.0f;
    std::string look_at;
};

/// Item 208: greybox telemetry: route, dwell and gaze heatmaps (XZ grid) of `target` (or the camera)
/// sampled at sample_hz; the gaze is the camera forward ray against colliders.
struct GreyboxTelemetry {
    bool enabled = true;
    std::string target;
    f32 sample_hz = 10.0f;
    std::array<f32, 2> origin{-8.0f, -8.0f};
    f32 cell_m = 0.5f;
    u32 cells_x = 32;
    u32 cells_z = 32;
    f32 gaze_range_m = 30.0f;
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
    std::string attenuation = "inverse"; // "inverse" | "linear" | "exponential" | "none"
    f32 rolloff = 1.0f;
    f32 doppler_factor = 0.0f; // 0 = no doppler (existing scenes unchanged); ignored with "none"
    bool occlusion_enabled = false;
    f32 occlusion_lpf_min_hz = 800.0f; // low-pass cutoff when fully occluded
    f32 occlusion_gain_db = -12.0f;    // gain when fully occluded
    std::string bus;                   // bus mixer on: "sfx" (default) | "voice" | "ambient" | "bgm"
};

struct AudioListener {
    bool active = true;
    f32 master_volume = 1.0f;
    // 2026 audio (item 175), all off by default:
    bool async_pipeline = false; // snapshot ring -> audio thread, lazy voices beyond max_distance
    bool acoustics = false;      // ray-traced occlusion / edge diffraction / early reflections / reverb
    bool binaural = false;       // HRTF headphone output for new spatial voices (off = stereo pan)
    u32 acoustic_rays = 16;      // listener rays per update (4-64), accumulated over time
    bool mixer = false;          // bus mixer: ducking, snapshots, SoundCue, true-peak limiter (Phase G3-b)
    bool steam_audio = false;    // binaural voices use Steam Audio's measured HRTF (YR_ENABLE_STEAM_AUDIO; turns the mixer on)
    std::string steam_reverb;    // "" | "trace" (simulated while playing) | scene-relative file of audio.bake_reverb
};

/// Listener-driven reverb volume (axis-aligned around the Transform position; rotation/scale
/// ignored). Overlapping zones are blended by priority; parameters cross-fade over ~0.75 s.
struct ReverbZone {
    std::string shape = "box"; // "box" | "sphere"
    std::array<f32, 3> half_extents{5.0f, 5.0f, 5.0f};
    f32 radius = 5.0f;
    f32 blend_distance_m = 2.0f;
    i32 priority = 0;
    f32 decay_time_s = 1.5f;
    f32 early_delay_ms = 20.0f;
    f32 early_gain = 0.3f;
    f32 lowpass_hz = 8000.0f;
    f32 wet = 0.35f;
};

/// Looping ambience bed (non-spatial) faded by a mixer parameter with equal-power edges.
/// Empty `parameter` = always on. Built-in parameter: "altitude" (listener y).
struct AmbientLayer {
    std::string clip;
    f32 volume = 1.0f;
    std::string parameter;
    f32 range_min = 0.0f;
    f32 range_max = 1.0f;
    f32 fade_width = 0.1f;
    f32 fade_seconds = 1.0f;
};

/// Random spatial one-shots around the listener (birds, waves...). Deterministic per seed.
struct AmbientOneShot {
    std::vector<std::string> clips;
    f32 interval_min_s = 5.0f;
    f32 interval_max_s = 15.0f;
    f32 radius_min_m = 5.0f;
    f32 radius_max_m = 20.0f;
    f32 volume = 1.0f;
    f32 pitch_jitter = 0.1f;
    std::string parameter;
    f32 range_min = 0.0f;
    f32 range_max = 1.0f;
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

/// Item 239 (Phase G2-c): spatial trigger volume at the entity Transform (rotation applies to the box).
/// TriggerActor entities entering / leaving it give Enter / Stay / Exit events (MCP trigger.status).
struct TriggerVolume {
    bool enabled = true;
    std::string shape = "box";               ///< "box" | "sphere"
    std::array<f32, 3> half_extents{1.0f, 1.0f, 1.0f};
    f32 radius = 1.0f;
    std::vector<std::string> require_tags;   ///< actor entity needs one of these tags (empty = any)
    std::vector<std::string> exclude_tags;   ///< actor entity must have none of these tags
    u32 mask = 0xFFFFFFFFu;                  ///< passes when mask & TriggerActor.layer != 0
    bool one_shot = false;                   ///< only the first Enter counts
    f32 cooldown_s = 0.0f;                   ///< Enters within this time after an Enter are ignored
    std::string sequence;                    ///< *.yun.seq.json played on Enter ("" = events only)
    bool spent = false;                      ///< state: the one-shot fired (saved with the scene)
};

/// Item 239: this entity is seen by TriggerVolume. Upright capsule from the Transform position (feet).
struct TriggerActor {
    bool enabled = true;
    f32 radius = 0.3f;
    f32 height = 1.8f;
    u32 layer = 1u;                          ///< layer bits tested against TriggerVolume.mask
};

/// AI VFX P2: recipe effect (yun.vfx.json) placed at the entity's world position, composited onto
/// hdr_lit before TAA. No VfxEffect in the scene = no VFX pass and no VFX resource.
struct VfxEffect {
    std::string recipe;        ///< .yun.vfx.json, relative to the scene file
    std::string tier = "high"; ///< low | medium | high (apply_vfx_tier)
    bool enabled = true;
};

} // namespace yr::ecs
