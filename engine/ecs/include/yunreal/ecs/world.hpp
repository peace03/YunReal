#pragma once

#include "yunreal/core/result.hpp"
#include "yunreal/ecs/components.hpp"

#include <flecs.h>
#include <string>
#include <string_view>

namespace yr::ecs {

/// Canonical ECS world backed by Flecs (native ChildOf hierarchies, IsA prefabs, reflection, JSON).
class World {
public:
    World();
    ~World() = default;

    World(const World&) = delete;
    World& operator=(const World&) = delete;
    World(World&&) = default;
    World& operator=(World&&) = default;

    [[nodiscard]] flecs::world& raw() noexcept {
        return world_;
    }

    [[nodiscard]] const flecs::world& raw() const noexcept {
        return world_;
    }

    /// Creates a named entity, optionally parented via Flecs ChildOf.
    flecs::entity create_entity(std::string_view name, flecs::entity parent = {});

    /// Creates a reusable prefab entity that can be instantiated via (flecs::IsA, prefab).
    flecs::entity create_prefab(std::string_view name);

    /// Instantiates a prefab entity using Flecs native IsA inheritance.
    flecs::entity instantiate_prefab(flecs::entity prefab, std::string_view instance_name = {});

    /// Serializes the active world entities/components to JSON using Flecs reflection.
    [[nodiscard]] Result<std::string> export_world_json() const;

    /// Generates a JSON Schema string for any Glaze-reflectable component/config struct.
    template <typename T>
    [[nodiscard]] static Result<std::string> json_schema_for();

    void step(f32 dt);

private:
    void register_core_components();

    flecs::world world_;
};

} // namespace yr::ecs
