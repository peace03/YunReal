#pragma once

// Phase G2-a: Sparse-Override Nested Prefabs and Undo/Redo Edit Command types.
// All serialized structs are C++23 aggregates with default member initializers so Glaze
// reflection and JSON Schema round-tripping stay automatic and lossless.

#include "yunreal/core/result.hpp"
#include "yunreal/core/types.hpp"

#include <glaze/core/common.hpp>

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace yr::prefab {

inline constexpr std::string_view kPrefabSchemaVersion = "2.0";
inline constexpr std::string_view kEditSchemaVersion = "1.0";
inline constexpr u32 kMaxPrefabNestingDepth = 32u;

/// Deterministic 128-bit GUID used for prefabs, nodes, instances, and stable entity IDs.
struct StableGuid {
    u64 hi = 0;
    u64 lo = 0;

    [[nodiscard]] constexpr bool is_valid() const noexcept { return (hi | lo) != 0; }
    [[nodiscard]] constexpr bool operator==(const StableGuid&) const noexcept = default;
};

/// Generates a deterministic 128-bit GUID from (domain, key) via dual-seed FNV-1a + SplitMix64.
[[nodiscard]] StableGuid make_stable_guid(std::string_view domain, std::string_view key) noexcept;
/// Formats a 128-bit GUID as 32 lowercase hex digits.
[[nodiscard]] std::string format_guid_hex(const StableGuid& guid);
/// Convenience: returns `<prefix>_<32 hex>` for canonical readable GUID strings.
[[nodiscard]] std::string make_prefab_guid(std::string_view canonical_name);
/// Derives a deterministic stable entity ID string for `(instance_guid, node_path)`.
[[nodiscard]] std::string derive_stable_entity_id(std::string_view root_entity_id,
                                                  std::string_view target_node_path);
/// Derives a deterministic 128-bit StableGuid for `(instance_guid, node_path)` that survives
/// node renames, reordering, and scene reloads.
[[nodiscard]] StableGuid derive_stable_entity_guid(std::string_view instance_guid,
                                                   std::string_view target_node_path) noexcept;

/// Single sparse property override stored relative to a prefab source node.
struct PropertyOverride {
    /// Slash-separated stable node_guid chain inside the prefab hierarchy (empty = root node).
    std::string target_node_path;
    /// RFC 6901 JSON Pointer into the node's components object (e.g. "/Transform/position/1").
    std::string property_path;
    /// Operation: "replace" | "add" | "remove".
    std::string op = "replace";
    /// Serialized JSON value string for "add"/"replace" (ignored for "remove").
    std::string value_json = "null";
};

/// Single node inside a sparse-override PrefabAsset. May optionally mount a nested PrefabAsset.
struct PrefabNode {
    std::string node_guid;
    std::string name;
    std::string parent_node_guid;
    std::string nested_prefab_guid;
    std::vector<PropertyOverride> nested_overrides;
    /// Serialized SceneComponents JSON object ("{}" by default).
    std::string components_json = "{}";
    std::vector<std::string> tags;
};

/// Reusable sparse-override prefab blueprint supporting variants (base_prefab_guid) and nesting.
struct PrefabAsset {
    std::optional<std::string> schema;
    std::string kind = "prefab_asset";
    std::string version = "2.0";
    std::string guid;
    std::string name;
    std::string base_prefab_guid;
    std::vector<PrefabNode> nodes;
};

/// Sparse instance record stored in a scene: source GUID + ONLY changed property paths.
struct PrefabInstanceDesc {
    std::optional<std::string> schema;
    std::string kind = "prefab_instance";
    std::string version = "2.0";
    std::string instance_guid;
    std::string source_prefab_guid;
    /// Stable root entity ID in the scene.
    std::string entity_id;
    std::string parent_entity_id;
    /// Strictly sparse list of overrides relative to the source prefab.
    std::vector<PropertyOverride> overrides;
    /// Optional instance-only added child nodes.
    std::vector<PrefabNode> added_nodes;
    /// Optional node_guid paths suppressed on this instance.
    std::vector<std::string> removed_node_paths;
};

/// Bundle of prefabs + instances for saving/loading a project or test fixture as one JSON document.
struct PrefabLibraryBundle {
    std::optional<std::string> schema;
    std::string kind = "prefab_library";
    std::string version = "2.0";
    std::vector<PrefabAsset> prefabs;
    std::vector<PrefabInstanceDesc> instances;
};

/// Fully resolved entity produced by expanding a PrefabInstanceDesc (for ECS sync / inspection).
struct ResolvedPrefabEntity {
    std::string entity_id;
    std::string stable_guid_hex;
    std::string parent_entity_id;
    std::string target_node_path;
    std::string source_prefab_guid;
    std::string name;
    std::string components_json = "{}";
    std::vector<std::string> tags;
    /// List of property paths overridden on this resolved entity relative to its source.
    std::vector<std::string> overridden_paths;
};

/// Summary returned after propagating a source prefab edit across live instances.
struct PropagationReport {
    std::string source_prefab_guid;
    u32 affected_instances = 0;
    u32 updated_entities = 0;
    u32 preserved_overrides = 0;
    u32 spawned_entities = 0;
    u32 removed_entities = 0;
    std::vector<std::string> affected_instance_guids;
};

/// Atomic reversible operation inside an EditCommand.
struct EditOp {
    /// "set_property" | "set_prefab_override" | "revert_prefab_override" |
    /// "edit_prefab_source" | "spawn_prefab_instance" | "remove_prefab_instance" |
    /// "set_subsystem_property"
    std::string kind = "set_property";
    std::string target_id;
    std::string node_path;
    std::string property_path;
    std::string before_json = "null";
    std::string after_json = "null";
};

/// Serializable, mergeable Undo/Redo command shared by live human editing and AI/MCP tools.
struct EditCommand {
    std::optional<std::string> schema;
    std::string schema_version = "1.0";
    u64 id = 0;
    std::string label;
    /// "human" | "ai_mcp" | "gizmo" | "inspector" | "prefab"
    std::string source = "human";
    u64 timestamp_ms = 0;
    std::string merge_key;
    u32 merge_count = 0;
    std::vector<EditOp> ops;
};

/// Complete undo/redo history snapshot for lossless JSON round-trip.
struct EditHistoryDocument {
    std::optional<std::string> schema;
    std::string schema_version = "1.0";
    std::string kind = "edit_history";
    u64 next_id = 1;
    u64 merge_window_ms = 500;
    u32 max_depth = 256;
    std::vector<EditCommand> undo_stack;
    std::vector<EditCommand> redo_stack;
};

struct ValidationIssue {
    std::string path;
    std::string message;
};

struct ValidationReport {
    bool valid = true;
    std::string document_kind;
    std::vector<ValidationIssue> errors;
};

} // namespace yr::prefab

template <>
struct glz::meta<yr::prefab::PrefabAsset> {
    using T = yr::prefab::PrefabAsset;
    static constexpr auto value = glz::object(
        "$schema", &T::schema,
        "kind", &T::kind,
        "version", &T::version,
        "guid", &T::guid,
        "name", &T::name,
        "base_prefab_guid", &T::base_prefab_guid,
        "nodes", &T::nodes);
};

template <>
struct glz::meta<yr::prefab::PrefabInstanceDesc> {
    using T = yr::prefab::PrefabInstanceDesc;
    static constexpr auto value = glz::object(
        "$schema", &T::schema,
        "kind", &T::kind,
        "version", &T::version,
        "instance_guid", &T::instance_guid,
        "source_prefab_guid", &T::source_prefab_guid,
        "entity_id", &T::entity_id,
        "parent_entity_id", &T::parent_entity_id,
        "overrides", &T::overrides,
        "added_nodes", &T::added_nodes,
        "removed_node_paths", &T::removed_node_paths);
};

template <>
struct glz::meta<yr::prefab::PrefabLibraryBundle> {
    using T = yr::prefab::PrefabLibraryBundle;
    static constexpr auto value = glz::object(
        "$schema", &T::schema,
        "kind", &T::kind,
        "version", &T::version,
        "prefabs", &T::prefabs,
        "instances", &T::instances);
};

template <>
struct glz::meta<yr::prefab::EditCommand> {
    using T = yr::prefab::EditCommand;
    static constexpr auto value = glz::object(
        "$schema", &T::schema,
        "schema_version", &T::schema_version,
        "id", &T::id,
        "label", &T::label,
        "source", &T::source,
        "timestamp_ms", &T::timestamp_ms,
        "merge_key", &T::merge_key,
        "merge_count", &T::merge_count,
        "ops", &T::ops);
};

template <>
struct glz::meta<yr::prefab::EditHistoryDocument> {
    using T = yr::prefab::EditHistoryDocument;
    static constexpr auto value = glz::object(
        "$schema", &T::schema,
        "schema_version", &T::schema_version,
        "kind", &T::kind,
        "next_id", &T::next_id,
        "merge_window_ms", &T::merge_window_ms,
        "max_depth", &T::max_depth,
        "undo_stack", &T::undo_stack,
        "redo_stack", &T::redo_stack);
};
