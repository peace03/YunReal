#include "yunreal/ecs/world.hpp"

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
        .add(flecs::OnInstantiate, flecs::Inherit);

    world_.component<DirectionalLight>("yr.DirectionalLight")
        .member<float>("color", 3)
        .member<float>("intensity_lux")
        .member<bool>("cast_shadows")
        .add(flecs::OnInstantiate, flecs::Inherit);

    world_.component<PointLight>("yr.PointLight")
        .member<float>("color", 3)
        .member<float>("intensity_lumens")
        .member<float>("radius")
        .add(flecs::OnInstantiate, flecs::Inherit);

    // std::string members registered as opaque components in Flecs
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
        .add(flecs::OnInstantiate, flecs::Inherit);

    world_.component<RigidBody>("yr.RigidBody")
        .member<float>("mass")
        .member<float>("linear_damping")
        .member<float>("angular_damping")
        .member<float>("gravity_factor")
        .member<bool>("allow_sleeping")
        .add(flecs::OnInstantiate, flecs::Inherit);

    world_.component<Collider>("yr.Collider")
        .member<float>("half_extents", 3)
        .member<float>("radius")
        .member<float>("height")
        .member<float>("friction")
        .member<float>("restitution")
        .member<bool>("is_trigger")
        .add(flecs::OnInstantiate, flecs::Inherit);

    world_.component<AudioSource>("yr.AudioSource")
        .member<float>("volume")
        .member<float>("pitch")
        .member<bool>("looping")
        .member<bool>("play_on_start")
        .member<bool>("spatial")
        .member<float>("min_distance")
        .member<float>("max_distance")
        .add(flecs::OnInstantiate, flecs::Inherit);

    world_.component<AudioListener>("yr.AudioListener")
        .member<bool>("active")
        .member<float>("master_volume")
        .add(flecs::OnInstantiate, flecs::Inherit);

    world_.component<AnimationPlayer>("yr.AnimationPlayer")
        .member<float>("speed")
        .member<float>("time_sec")
        .member<bool>("looping")
        .member<bool>("playing")
        .add(flecs::OnInstantiate, flecs::Inherit);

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
template Result<std::string> World::json_schema_for<AnimationPlayer>();
template Result<std::string> World::json_schema_for<ParticleEmitter>();

} // namespace yr::ecs
