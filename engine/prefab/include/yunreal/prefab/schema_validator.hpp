#pragma once

// Phase G2-a: Structural & schema validator for sparse-override prefabs
// (schemas/yun.prefab.sparse.schema.json) and edit commands / history documents
// (schemas/yun.edit_command.schema.json).

#include "yunreal/core/result.hpp"
#include "yunreal/prefab/prefab_types.hpp"

#include <string>
#include <string_view>

namespace yr::prefab {

/// Validates RFC 6901 JSON Pointer syntax (non-empty, starts with '/', valid '~0'/'~1' escapes).
[[nodiscard]] bool is_valid_json_pointer(std::string_view pointer) noexcept;

/// Validates a canonical GUID / stable ID string (`[A-Za-z0-9_.:-]+`, 1..128 chars).
[[nodiscard]] bool is_valid_guid_string(std::string_view guid) noexcept;

/// Validates a PrefabAsset in memory.
[[nodiscard]] ValidationReport validate_prefab_asset(const PrefabAsset& asset);

/// Validates a PrefabInstanceDesc in memory.
[[nodiscard]] ValidationReport validate_prefab_instance(const PrefabInstanceDesc& instance);

/// Validates an EditCommand in memory.
[[nodiscard]] ValidationReport validate_edit_command(const EditCommand& cmd);

/// Validates an EditHistoryDocument in memory.
[[nodiscard]] ValidationReport validate_edit_history(const EditHistoryDocument& history);

/// Parses and validates raw JSON against yun.prefab.sparse.schema.json
/// (accepts kind = "prefab_asset" | "prefab_instance" | "prefab_library").
[[nodiscard]] ValidationReport validate_prefab_json(std::string_view json_text);

/// Parses and validates raw JSON against yun.edit_command.schema.json
/// (accepts EditCommand or EditHistoryDocument).
[[nodiscard]] ValidationReport validate_edit_command_json(std::string_view json_text);

/// Serializes / parses individual documents with schema validation.
[[nodiscard]] Result<std::string> to_json(const PrefabAsset& asset);
[[nodiscard]] Result<std::string> to_json(const PrefabInstanceDesc& instance);
[[nodiscard]] Result<std::string> to_json(const EditCommand& cmd);
[[nodiscard]] Result<PrefabAsset> parse_prefab_asset_json(std::string_view json_text);
[[nodiscard]] Result<PrefabInstanceDesc> parse_prefab_instance_json(std::string_view json_text);
[[nodiscard]] Result<EditCommand> parse_edit_command_json(std::string_view json_text);

} // namespace yr::prefab
