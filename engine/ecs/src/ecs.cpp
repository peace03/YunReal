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
        .member<float>("scale", 3);

    world_.component<Camera>("yr.Camera")
        .member<float>("fov_deg")
        .member<float>("near_plane")
        .member<float>("far_plane")
        .member<bool>("primary");

    world_.component<DirectionalLight>("yr.DirectionalLight")
        .member<float>("color", 3)
        .member<float>("intensity_lux")
        .member<bool>("cast_shadows");

    world_.component<PointLight>("yr.PointLight")
        .member<float>("color", 3)
        .member<float>("intensity_lumens")
        .member<float>("radius");

    // Note: std::string members can use custom opaque Flecs serialization in Phase 1;
    // register as opaque components in Phase 0 so entity/prefab queries work cleanly.
    world_.component<Name>("yr.Name");
    world_.component<MeshRenderer>("yr.MeshRenderer");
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

} // namespace yr::ecs
