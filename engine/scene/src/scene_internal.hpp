#pragma once

#include "yunreal/core/result.hpp"
#include "yunreal/ecs/scene_codec.hpp"
#include "yunreal/ecs/world.hpp"
#include "yunreal/scene/scene_manager.hpp"

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>

namespace yr::scene::detail {

[[nodiscard]] std::string path_to_utf8(const std::filesystem::path& path);
[[nodiscard]] std::filesystem::path path_from_utf8(std::string_view utf8);
[[nodiscard]] std::string normalize_path_key(const std::filesystem::path& path);

[[nodiscard]] ecs::SceneComponents merge_components(
    const std::optional<ecs::SceneComponents>& base,
    const std::optional<ecs::SceneComponents>& override_comps);

void apply_components(flecs::entity entity, const ecs::SceneComponents& components);
void sync_components(flecs::entity entity, const std::optional<ecs::SceneComponents>& components);
[[nodiscard]] ecs::SceneComponents extract_components(flecs::entity entity);

[[nodiscard]] bool is_user_scene_entity(flecs::entity entity);
void copy_prefabs_to_world(const ecs::World& source, ecs::World& destination);
void clear_user_scene_entities(ecs::World& world);

[[nodiscard]] Result<PrefabDocument> load_prefab_document(const std::filesystem::path& prefab_path);

[[nodiscard]] Result<flecs::entity> instantiate_prefab_document(
    ecs::World& world,
    const PrefabDocument& prefab,
    std::string_view instance_name,
    const std::optional<ecs::SceneComponents>& overrides);

void update_existing_prefab_entity(ecs::World& world, const PrefabDocument& prefab);

} // namespace yr::scene::detail
