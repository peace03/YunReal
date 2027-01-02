#include "yunreal/ecs/world.hpp"
#include "yunreal/ecs/render_style.hpp"

#include <glaze/glaze.hpp>
#include <glaze/json/schema.hpp>

namespace yr::ecs {

World::World() {
    register_core_components();
}

void World::register_core_components() {
    world_.component<Transform>("yr.Transform")
        .member<float>("position", 3)
        .member<float>("rotation_euler_deg", 3)
        .member<float>("scale", 3)
        .add(flecs::OnInstantiate, flecs::Inherit);

    world_.component<Camera>("yr.Camera")
        .member<float>("fov_deg")
        .member<float>("near_plane")
        .member<float>("far_plane")
        .member<bool>("primary")
        .add(flecs::OnInstantiate, flecs::Inherit); // fields after `primary` hold strings: not reflected

    world_.component<DirectionalLight>("yr.DirectionalLight")
        .member<float>("color", 3)
        .member<float>("intensity_lux")
        .member<bool>("cast_shadows")
        .member<float>("shadow_max_distance")
        .member<uint32_t>("shadow_resolution")
        .add(flecs::OnInstantiate, flecs::Inherit);

    world_.component<PortraitPerson>("yr.PortraitPerson"); // strings: opaque

    world_.component<PointLight>("yr.PointLight")
        .member<float>("color", 3)
        .member<float>("intensity_lumens")
        .member<float>("radius")
        .member<float>("source_radius")
        .member<float>("flicker")
        .add(flecs::OnInstantiate, flecs::Inherit);

    // std::string 선두 멤버가 있는 컴포넌트는 member 오프셋이 어긋나므로 불투명(opaque)으로 등록
    // (RigidBody/Collider/AudioSource/AnimationPlayer 포함).
    world_.component<Name>("yr.Name");
    world_.component<MeshRenderer>("yr.MeshRenderer")
        .add(flecs::OnInstantiate, flecs::Inherit);
    world_.component<ScriptComponent>("yr.ScriptComponent")
        .add(flecs::OnInstantiate, flecs::Inherit);

    world_.component<SkyAtmosphere>("yr.SkyAtmosphere")
        .member<float>("sun_intensity")
        .member<float>("rayleigh_scattering", 3)
        .member<float>("mie_scattering")
        .member<float>("mie_anisotropy")
        .member<float>("planet_radius_km")
        .member<float>("atmosphere_height_km")
        .member<float>("ozone_density")
        .member<bool>("dynamic_sky")
        .member<bool>("cloud_enabled")
        .member<float>("cloud_coverage")
        .member<float>("cloud_type")
        .member<float>("cloud_density")
        .member<float>("cloud_base_m")
        .member<float>("cloud_thickness_m")
        .member<float>("cloud_wind", 2)
        .member<float>("cloud_shadow_strength")
        .member<float>("moon_intensity")
        .member<float>("sky_intensity")
        .member<float>("sky_tint", 3)
        .member<float>("ibl_intensity")
        .member<float>("time_of_day_h")
        .member<float>("latitude_deg")
        .member<float>("day_of_year")
        .member<float>("north_heading_deg")
        .add(flecs::OnInstantiate, flecs::Inherit);

    world_.component<PostProcessVolume>("yr.PostProcessVolume")
        .member<bool>("bloom_enabled")
        .member<float>("bloom_intensity")
        .member<float>("bloom_threshold")
        .member<bool>("taa_enabled")
        .member<float>("exposure_ev")
        .member<bool>("volumetric_fog_enabled")
        .member<float>("fog_density")
        .member<float>("fog_anisotropy")
        .member<float>("gtao_radius")
        .member<float>("gtao_intensity")
        .member<float>("fog_max_distance")
        .member<float>("fog_height_falloff")
        .member<float>("fog_base_height")
        .member<float>("aerial_perspective_strength")
        .member<float>("tonemap_contrast")
        .member<float>("tonemap_saturation")
        .member<uint32_t>("tonemap_look")
        .member<bool>("auto_exposure_enabled")
        .member<float>("min_ev")
        .member<float>("max_ev")
        .member<float>("adaptation_speed_up")
        .member<float>("adaptation_speed_down")
        .member<float>("histogram_low_percentile")
        .member<float>("histogram_high_percentile")
        .member<bool>("dof_enabled")
        .member<float>("focus_distance_m")
        .member<float>("aperture_f_stop")
        .member<float>("sensor_height_mm")
        .member<bool>("motion_blur_enabled")
        .member<float>("shutter_angle_deg")
        .member<float>("lens_flare_intensity")
        .member<float>("vignette_intensity")
        .member<float>("chromatic_aberration")
        .member<float>("white_balance", 3)
        .member<float>("lut_intensity")
        .member<bool>("contact_shadows_enabled")
        .member<float>("contact_shadow_max_length_m")
        .member<float>("micro_shadow_intensity")
        .member<float>("ssr_sky_occlusion")
        .member<float>("fog_sky_ambient")
        .member<bool>("fog_smooth_froxels")
        .member<float>("foliage_transmission")
        .member<float>("gtao_min_radius_px")
        .member<bool>("probe_gi_enabled")
        .member<float>("probe_gi_spacing_m")
        .member<float>("probe_gi_intensity")
        .member<uint32_t>("probe_gi_rays")
        .member<uint32_t>("probe_gi_method")
        .member<float>("probe_gi_ground_bounce")
        .member<float>("probe_gi_tint", 3)
        .member<float>("probe_gi_ibl_mix")
        .member<bool>("many_lights_enabled")
        .member<uint32_t>("many_lights_candidates")
        .member<bool>("many_lights_reuse")
        .member<float>("surface_detail")
        .member<float>("rock_detail")
        .member<float>("rock_detail_scale")
        .member<float>("rock_detail_fade_distance_m")
        .member<float>("rock_detail_patchiness")
        .member<float>("film_grain")
        .member<uint32_t>("debug_view")
        .member<bool>("lens_droplets_enabled")
        .member<float>("lens_droplets_amount")
        .member<float>("lens_droplets_size")
        .member<float>("lens_droplets_refraction")
        .member<float>("lens_droplets_blur")
        .member<float>("lens_droplets_highlight")
        .member<float>("lens_droplets_trickle")
        .member<float>("lens_droplets_evaporation_s")
        .add(flecs::OnInstantiate, flecs::Inherit);

    // ECR-G09: std::string 선두 멤버 -> 불투명(opaque) 등록. StreamedCell은 저장되지 않는 태그.
    world_.component<WorldPartition>("yr.WorldPartition")
        .add(flecs::OnInstantiate, flecs::Inherit);
    world_.component<Decal>("yr.Decal")
        .add(flecs::OnInstantiate, flecs::Inherit);
    world_.component<Weather>("yr.Weather")
        .add(flecs::OnInstantiate, flecs::Inherit);
    world_.component<Interactable>("yr.Interactable")
        .add(flecs::OnInstantiate, flecs::Inherit);
    world_.component<Interactor>("yr.Interactor")
        .add(flecs::OnInstantiate, flecs::Inherit);
    world_.component<ImpactAudio>("yr.ImpactAudio")
        .add(flecs::OnInstantiate, flecs::Inherit);
    world_.component<HydraulicPiston>("yr.HydraulicPiston")
        .add(flecs::OnInstantiate, flecs::Inherit);
    world_.component<PressureDoor>("yr.PressureDoor")
        .add(flecs::OnInstantiate, flecs::Inherit);
    world_.component<Cable>("yr.Cable")
        .add(flecs::OnInstantiate, flecs::Inherit);
    world_.component<DiegeticScreen>("yr.DiegeticScreen")
        .add(flecs::OnInstantiate, flecs::Inherit);
    world_.component<AiNavigation>("yr.AiNavigation")
        .add(flecs::OnInstantiate, flecs::Inherit);
    world_.component<AiDirector>("yr.AiDirector")
        .add(flecs::OnInstantiate, flecs::Inherit);
    world_.component<AiStalker>("yr.AiStalker")
        .add(flecs::OnInstantiate, flecs::Inherit);
    world_.component<SkinnedCharacter>("yr.SkinnedCharacter")
        .add(flecs::OnInstantiate, flecs::Inherit);
    world_.component<VatCrowd>("yr.VatCrowd")
        .add(flecs::OnInstantiate, flecs::Inherit);
    world_.component<ForensicScan>("yr.ForensicScan")
        .add(flecs::OnInstantiate, flecs::Inherit);
    world_.component<ForensicScannable>("yr.ForensicScannable")
        .add(flecs::OnInstantiate, flecs::Inherit);
    world_.component<ForensicOverlay>("yr.ForensicOverlay")
        .add(flecs::OnInstantiate, flecs::Inherit);
    world_.component<ForensicHologram>("yr.ForensicHologram")
        .add(flecs::OnInstantiate, flecs::Inherit);
    world_.component<ForensicTimeline>("yr.ForensicTimeline")
        .add(flecs::OnInstantiate, flecs::Inherit);
    world_.component<Destructible>("yr.Destructible")
        .add(flecs::OnInstantiate, flecs::Inherit);
    world_.component<VoxelVolume>("yr.VoxelVolume")
        .add(flecs::OnInstantiate, flecs::Inherit);
    world_.component<NarrativeDirector>("yr.NarrativeDirector")
        .add(flecs::OnInstantiate, flecs::Inherit);
    world_.component<NarrativeClue>("yr.NarrativeClue")
        .add(flecs::OnInstantiate, flecs::Inherit);
    world_.component<CameraDirector>("yr.CameraDirector")
        .add(flecs::OnInstantiate, flecs::Inherit);
    world_.component<CameraShot>("yr.CameraShot")
        .add(flecs::OnInstantiate, flecs::Inherit);
    world_.component<CameraRig>("yr.CameraRig")
        .add(flecs::OnInstantiate, flecs::Inherit);
    world_.component<GreyboxTelemetry>("yr.GreyboxTelemetry")
        .add(flecs::OnInstantiate, flecs::Inherit);
    world_.component<TriggerVolume>("yr.TriggerVolume")
        .add(flecs::OnInstantiate, flecs::Inherit);
    world_.component<TriggerActor>("yr.TriggerActor")
        .add(flecs::OnInstantiate, flecs::Inherit);
    world_.component<LocalFogVolume>("yr.LocalFogVolume")
        .add(flecs::OnInstantiate, flecs::Inherit);
    world_.component<VfxEffect>("yr.VfxEffect")
        .add(flecs::OnInstantiate, flecs::Inherit);
    world_.component<LightShaft>("yr.LightShaft")
        .add(flecs::OnInstantiate, flecs::Inherit);
    world_.component<SurfaceFx>("yr.SurfaceFx")
        .add(flecs::OnInstantiate, flecs::Inherit);
    world_.component<RenderStyle>("yr.RenderStyle")
        .add(flecs::OnInstantiate, flecs::Inherit);
    world_.component<ScreenFx>("yr.ScreenFx")
        .add(flecs::OnInstantiate, flecs::Inherit);
    world_.component<StreamedCell>("yr.StreamedCell");

    world_.component<RigidBody>("yr.RigidBody")
        .add(flecs::OnInstantiate, flecs::Inherit);

    world_.component<Collider>("yr.Collider")
        .add(flecs::OnInstantiate, flecs::Inherit);

    world_.component<AudioSource>("yr.AudioSource")
        .add(flecs::OnInstantiate, flecs::Inherit);

    // The trailing std::string steam_reverb stays out of the reflection: the offsets before it are right.
    world_.component<AudioListener>("yr.AudioListener")
        .member<bool>("active")
        .member<float>("master_volume")
        .member<bool>("async_pipeline")
        .member<bool>("acoustics")
        .member<bool>("binaural")
        .member<uint32_t>("acoustic_rays")
        .member<bool>("mixer")
        .member<bool>("steam_audio")
        .add(flecs::OnInstantiate, flecs::Inherit);

    world_.component<ReverbZone>("yr.ReverbZone")
        .add(flecs::OnInstantiate, flecs::Inherit);
    world_.component<AmbientLayer>("yr.AmbientLayer")
        .add(flecs::OnInstantiate, flecs::Inherit);
    world_.component<AmbientOneShot>("yr.AmbientOneShot")
        .add(flecs::OnInstantiate, flecs::Inherit);

    world_.component<AnimationPlayer>("yr.AnimationPlayer")
        .add(flecs::OnInstantiate, flecs::Inherit);

    world_.component<Terrain>("yr.Terrain")
        .add(flecs::OnInstantiate, flecs::Inherit);

    world_.component<FoliageField>("yr.FoliageField")
        .add(flecs::OnInstantiate, flecs::Inherit);

    world_.component<GrassField>("yr.GrassField")
        .add(flecs::OnInstantiate, flecs::Inherit);

    world_.component<WindSettings>("yr.WindSettings")
        .member<float>("direction", 2)
        .member<float>("strength")
        .member<float>("gust_strength")
        .member<float>("turbulence_scale_m")
        .member<float>("scroll_speed")
        .member<float>("interaction_radius_m")
        .member<float>("interaction_strength")
        .member<bool>("enabled")
        .member<bool>("hierarchy_motion")
        .member<bool>("animated_normals")
        .member<uint32_t>("debug_view")
        .add(flecs::OnInstantiate, flecs::Inherit);

    world_.component<SurfaceWetness>("yr.SurfaceWetness")
        .member<float>("wetness")
        .member<float>("puddle_coverage")
        .member<float>("puddle_scale_m")
        .member<float>("hollow_radius_m")
        .member<float>("hollow_depth_m")
        .member<float>("puddle_roughness")
        .member<float>("puddle_min_normal_y")
        .member<float>("rain_intensity")
        .member<float>("ripple_size_m")
        .member<float>("ripple_strength")
        .member<bool>("enabled")
        .add(flecs::OnInstantiate, flecs::Inherit);

    world_.component<WaterSurface>("yr.WaterSurface")
        .add(flecs::OnInstantiate, flecs::Inherit);

    world_.component<Waterfall>("yr.Waterfall")
        .add(flecs::OnInstantiate, flecs::Inherit);

    world_.component<CharacterController>("yr.CharacterController")
        .member<float>("radius")
        .member<float>("height")
        .member<float>("max_slope_deg")
        .member<float>("step_height")
        .member<float>("eye_height")
        .member<float>("gravity_factor")
        .member<float>("coyote_time")
        .member<float>("jump_buffer")
        .member<bool>("enabled")
        .add(flecs::OnInstantiate, flecs::Inherit);

    // Transient runtime state: registered for ECS use only, never written by the scene codec.
    world_.component<CharacterInput>("yr.CharacterInput");
    world_.component<CharacterState>("yr.CharacterState");
    world_.component<Highlight>("yr.Highlight");
    world_.component<CameraOffset>("yr.CameraOffset");
    world_.component<CameraFade>("yr.CameraFade");

    world_.component<ParticleEmitter>("yr.ParticleEmitter")
        .member<float>("rate_per_sec")
        .member<float>("lifetime_sec")
        .member<float>("start_speed")
        .member<float>("start_size")
        .member<float>("start_color", 4)
        .member<float>("gravity", 3)
        .member<uint32_t>("max_particles")
        .member<bool>("enabled")
        .add(flecs::OnInstantiate, flecs::Inherit);
}

flecs::entity World::create_entity(std::string_view name, flecs::entity parent) {
    auto entity = world_.entity(std::string(name).c_str());
    if (parent.is_valid()) {
        entity.child_of(parent);
    }
    return entity;
}

flecs::entity World::create_prefab(std::string_view name) {
    return world_.prefab(std::string(name).c_str());
}

flecs::entity World::instantiate_prefab(flecs::entity prefab, std::string_view instance_name) {
    auto entity = instance_name.empty() ? world_.entity()
                                        : world_.entity(std::string(instance_name).c_str());
    entity.is_a(prefab);
    return entity;
}

Result<std::string> World::export_world_json() const {
    auto json = world_.to_json();
    return std::string(json.c_str());
}

void World::step(f32 dt) {
    world_.progress(dt);
}

template <typename T>
Result<std::string> World::json_schema_for() {
    std::string buffer;
    auto ec = glz::write_json_schema<T>(buffer);
    if (ec) {
        return make_error(ErrorCode::SchemaValidationError,
                          "Failed to generate JSON schema via Glaze.");
    }
    return buffer;
}

template Result<std::string> World::json_schema_for<Transform>();
template Result<std::string> World::json_schema_for<Name>();
template Result<std::string> World::json_schema_for<Camera>();
template Result<std::string> World::json_schema_for<MeshRenderer>();
template Result<std::string> World::json_schema_for<DirectionalLight>();
template Result<std::string> World::json_schema_for<PointLight>();
template Result<std::string> World::json_schema_for<ScriptComponent>();
template Result<std::string> World::json_schema_for<SkyAtmosphere>();
template Result<std::string> World::json_schema_for<PostProcessVolume>();
template Result<std::string> World::json_schema_for<RigidBody>();
template Result<std::string> World::json_schema_for<Collider>();
template Result<std::string> World::json_schema_for<AudioSource>();
template Result<std::string> World::json_schema_for<AudioListener>();
template Result<std::string> World::json_schema_for<ReverbZone>();
template Result<std::string> World::json_schema_for<AmbientLayer>();
template Result<std::string> World::json_schema_for<AmbientOneShot>();
template Result<std::string> World::json_schema_for<AnimationPlayer>();
template Result<std::string> World::json_schema_for<ParticleEmitter>();
template Result<std::string> World::json_schema_for<Terrain>();
template Result<std::string> World::json_schema_for<FoliageField>();
template Result<std::string> World::json_schema_for<GrassField>();
template Result<std::string> World::json_schema_for<WindSettings>();
template Result<std::string> World::json_schema_for<SurfaceWetness>();
template Result<std::string> World::json_schema_for<WaterSurface>();
template Result<std::string> World::json_schema_for<Waterfall>();
template Result<std::string> World::json_schema_for<WorldPartition>();
template Result<std::string> World::json_schema_for<Decal>();
template Result<std::string> World::json_schema_for<LocalFogVolume>();
template Result<std::string> World::json_schema_for<VfxEffect>();
template Result<std::string> World::json_schema_for<LightShaft>();
template Result<std::string> World::json_schema_for<SurfaceFx>();
template Result<std::string> World::json_schema_for<ScreenFx>();
template Result<std::string> World::json_schema_for<RenderStyle>();
template Result<std::string> World::json_schema_for<Weather>();
template Result<std::string> World::json_schema_for<Interactable>();
template Result<std::string> World::json_schema_for<Interactor>();
template Result<std::string> World::json_schema_for<ImpactAudio>();
template Result<std::string> World::json_schema_for<HydraulicPiston>();
template Result<std::string> World::json_schema_for<PressureDoor>();
template Result<std::string> World::json_schema_for<Cable>();
template Result<std::string> World::json_schema_for<DiegeticScreen>();
template Result<std::string> World::json_schema_for<AiNavigation>();
template Result<std::string> World::json_schema_for<AiDirector>();
template Result<std::string> World::json_schema_for<AiStalker>();
template Result<std::string> World::json_schema_for<SkinnedCharacter>();
template Result<std::string> World::json_schema_for<VatCrowd>();
template Result<std::string> World::json_schema_for<ForensicScan>();
template Result<std::string> World::json_schema_for<ForensicScannable>();
template Result<std::string> World::json_schema_for<ForensicOverlay>();
template Result<std::string> World::json_schema_for<ForensicHologram>();
template Result<std::string> World::json_schema_for<ForensicTimeline>();
template Result<std::string> World::json_schema_for<Destructible>();
template Result<std::string> World::json_schema_for<VoxelVolume>();
template Result<std::string> World::json_schema_for<NarrativeDirector>();
template Result<std::string> World::json_schema_for<NarrativeClue>();
template Result<std::string> World::json_schema_for<CameraDirector>();
template Result<std::string> World::json_schema_for<CameraShot>();
template Result<std::string> World::json_schema_for<CameraRig>();
template Result<std::string> World::json_schema_for<GreyboxTelemetry>();
template Result<std::string> World::json_schema_for<TriggerVolume>();
template Result<std::string> World::json_schema_for<TriggerActor>();

} // namespace yr::ecs
