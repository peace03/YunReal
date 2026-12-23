#pragma once

// Phase G2-a: Sparse-override nested prefab registry, resolver, diff engine, and live ECS sync.

#include "yunreal/core/result.hpp"
#include "yunreal/ecs/world.hpp"
#include "yunreal/prefab/prefab_types.hpp"

#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace yr::prefab {

/// Registry of sparse-override PrefabAssets and live PrefabInstanceDescs.
/// Instances store ONLY source_prefab_guid + changed property paths. Source edits propagate
/// transitively through nested prefabs to all non-overriding instances while preserving overrides.
class PrefabRegistry {
public:
    PrefabRegistry() = default;
    ~PrefabRegistry() = default;

    PrefabRegistry(const PrefabRegistry&) = delete;
    PrefabRegistry& operator=(const PrefabRegistry&) = delete;
    PrefabRegistry(PrefabRegistry&&) noexcept = default;
    PrefabRegistry& operator=(PrefabRegistry&&) noexcept = default;

    void clear() noexcept;

    /// Registers or replaces a PrefabAsset by GUID. Validates structure and checks for cycles.
    [[nodiscard]] Result<void> register_prefab(PrefabAsset asset);
    [[nodiscard]] bool unregister_prefab(std::string_view prefab_guid);
    [[nodiscard]] const PrefabAsset* find_prefab(std::string_view prefab_guid) const noexcept;
    [[nodiscard]] std::vector<const PrefabAsset*> list_prefabs() const;

    /// Registers or replaces a PrefabInstanceDesc (validates source GUID existence).
    [[nodiscard]] Result<void> register_instance(PrefabInstanceDesc instance);
    [[nodiscard]] bool remove_instance(std::string_view instance_guid, ecs::World* world = nullptr);
    [[nodiscard]] const PrefabInstanceDesc* find_instance(std::string_view instance_guid) const noexcept;
    [[nodiscard]] const PrefabInstanceDesc* find_instance_by_entity(std::string_view entity_id) const noexcept;
    [[nodiscard]] std::vector<const PrefabInstanceDesc*> list_instances() const;

    /// Resolves a prefab instance into flat ordered entities (base -> nested -> overrides).
    [[nodiscard]] Result<std::vector<ResolvedPrefabEntity>> resolve_instance(
        const PrefabInstanceDesc& instance) const;
    [[nodiscard]] Result<std::vector<ResolvedPrefabEntity>> resolve_instance_by_guid(
        std::string_view instance_guid) const;

    /// Computes the base (un-overridden by the instance) components JSON for one node path.
    [[nodiscard]] Result<std::string> resolve_source_node_components(
        std::string_view source_prefab_guid,
        std::string_view target_node_path) const;

    /// Instantiates (or updates in-place) a registered instance into `world`, preserving stable
    /// entity IDs and flecs handles whenever entities already exist.
    [[nodiscard]] Result<std::vector<ResolvedPrefabEntity>> sync_instance_to_world(
        std::string_view instance_guid,
        ecs::World& world);

    /// Registers and immediately instantiates `instance` into `world`.
    [[nodiscard]] Result<std::vector<ResolvedPrefabEntity>> instantiate_into_world(
        PrefabInstanceDesc instance,
        ecs::World& world);

    /// Sets a sparse property override on an instance. If the new value equals the resolved source
    /// value, the override is automatically pruned so storage remains strictly sparse.
    /// Returns the previous effective JSON value at `property_path` (for Undo/Redo capture).
    [[nodiscard]] Result<std::string> set_instance_override(
        std::string_view instance_guid,
        std::string_view target_node_path,
        std::string_view property_path,
        std::string_view value_json,
        ecs::World* world = nullptr,
        std::string_view op = "replace");

    /// Removes a sparse override on an instance so it falls back to the source prefab value.
    [[nodiscard]] Result<std::string> revert_instance_override(
        std::string_view instance_guid,
        std::string_view target_node_path,
        std::string_view property_path,
        ecs::World* world = nullptr);

    /// Edits a single property on a source PrefabAsset node and propagates the change to every
    /// live instance (including nested parents/children) that did NOT override that property.
    [[nodiscard]] Result<PropagationReport> edit_source_property(
        std::string_view prefab_guid,
        std::string_view node_guid,
        std::string_view property_path,
        std::string_view value_json,
        ecs::World* world = nullptr,
        std::string* out_before_json = nullptr);

    /// Propagates the current state of `prefab_guid` to all dependent instances (and `world`).
    [[nodiscard]] Result<PropagationReport> propagate_source_edit(
        std::string_view prefab_guid,
        ecs::World* world = nullptr);

    /// Pushes an instance's sparse override back into its source prefab and propagates to siblings.
    [[nodiscard]] Result<PropagationReport> apply_override_to_source(
        std::string_view instance_guid,
        std::string_view target_node_path,
        std::string_view property_path,
        ecs::World* world = nullptr);

    /// Computes minimal leaf-level sparse PropertyOverrides transforming `base_components_json`
    /// into `edited_components_json`.
    [[nodiscard]] static Result<std::vector<PropertyOverride>> diff_sparse_overrides(
        std::string_view target_node_path,
        std::string_view base_components_json,
        std::string_view edited_components_json);

    /// Reads the JSON value at RFC 6901 `property_path` from `components_json`.
    [[nodiscard]] static Result<std::string> get_json_pointer(
        std::string_view components_json,
        std::string_view property_path);

    /// Applies one RFC 6901 JSON Pointer mutation ("replace" | "add" | "remove") to `components_json`.
    [[nodiscard]] static Result<std::string> apply_json_pointer(
        std::string_view components_json,
        std::string_view property_path,
        std::string_view op,
        std::string_view value_json);

    /// Exports all prefabs and sparse instances as one PrefabLibraryBundle JSON string.
    [[nodiscard]] Result<std::string> export_library_json() const;
    /// Imports a PrefabLibraryBundle JSON string (replaces current registry on success).
    [[nodiscard]] Result<void> import_library_json(std::string_view json_text,
                                                   ecs::World* world = nullptr);

    /// Looks up which instance + node_path owns a live entity_id (empty if not prefab-managed).
    struct EntityOwnership {
        std::string instance_guid;
        std::string source_prefab_guid;
        std::string target_node_path;
        std::string stable_guid_hex;
    };
    [[nodiscard]] std::optional<EntityOwnership> find_entity_ownership(
        std::string_view entity_id) const;

    /// Serializes an entity's live ECS components into a SceneComponents JSON object string.
    [[nodiscard]] static Result<std::string> read_entity_components_json(
        const ecs::World& world,
        std::string_view entity_id);

    /// Mutates a single RFC 6901 property path on a live ECS entity (optionally returning the
    /// previous JSON value for Undo/Redo).
    [[nodiscard]] static Result<void> write_entity_property_json(
        ecs::World& world,
        std::string_view entity_id,
        std::string_view property_path,
        std::string_view value_json,
        std::string* out_before_json = nullptr);

private:
    [[nodiscard]] bool depends_on_prefab(std::string_view root_guid,
                                         std::string_view target_guid,
                                         u32 depth = 0) const;
    [[nodiscard]] Result<void> check_prefab_cycles(const PrefabAsset& candidate) const;

    std::vector<std::string> prefab_order_;
    std::unordered_map<std::string, PrefabAsset> prefabs_;

    std::vector<std::string> instance_order_;
    std::unordered_map<std::string, PrefabInstanceDesc> instances_;

    /// Tracks instantiated entity IDs per instance_guid for in-place updates and cleanup.
    std::unordered_map<std::string, std::vector<std::string>> spawned_entities_;
    /// Reverse index: live entity_id -> EntityOwnership.
    std::unordered_map<std::string, EntityOwnership> entity_owners_;
};

} // namespace yr::prefab
