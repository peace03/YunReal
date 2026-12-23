#include "yunreal/prefab/schema_validator.hpp"

#include <cctype>
#include <exception>
#include <glaze/glaze.hpp>
#include <string>
#include <unordered_set>

namespace yr::prefab {

namespace {

using Json = glz::generic_json<glz::num_mode::u64>;

void add_issue(ValidationReport& report, std::string path, std::string msg) {
    report.valid = false;
    report.errors.push_back(ValidationIssue{.path = std::move(path), .message = std::move(msg)});
}

[[nodiscard]] bool is_valid_json_value(std::string_view text) {
    if (text.empty()) {
        return false;
    }
    Json parsed;
    return !glz::read_json(parsed, text);
}

[[nodiscard]] bool is_valid_json_object(std::string_view text) {
    if (text.empty()) {
        return false;
    }
    Json parsed;
    if (glz::read_json(parsed, text)) {
        return false;
    }
    return parsed.is_object();
}

void validate_override_list(const std::vector<PropertyOverride>& overrides,
                            const std::string& base_path,
                            ValidationReport& report) {
    for (usize i = 0; i < overrides.size(); ++i) {
        const auto& ov = overrides[i];
        const std::string p = base_path + "/" + std::to_string(i);
        if (!is_valid_json_pointer(ov.property_path)) {
            add_issue(report, p + "/property_path",
                      "Invalid RFC 6901 JSON Pointer: '" + ov.property_path + "'");
        }
        if (ov.op != "replace" && ov.op != "add" && ov.op != "remove") {
            add_issue(report, p + "/op",
                      "Override op must be 'replace', 'add', or 'remove', got '" + ov.op + "'");
        }
        if (ov.op != "remove" && !is_valid_json_value(ov.value_json)) {
            add_issue(report, p + "/value_json", "Override value_json must be valid JSON");
        }
    }
}

void validate_nodes(const std::vector<PrefabNode>& nodes,
                    const std::string& base_path,
                    bool require_non_empty,
                    ValidationReport& report) {
    if (require_non_empty && nodes.empty()) {
        add_issue(report, base_path, "PrefabAsset must declare at least one node");
        return;
    }
    std::unordered_set<std::string_view> seen_guids;
    for (usize i = 0; i < nodes.size(); ++i) {
        const auto& node = nodes[i];
        const std::string p = base_path + "/" + std::to_string(i);
        if (!is_valid_guid_string(node.node_guid)) {
            add_issue(report, p + "/node_guid", "Invalid node_guid: '" + node.node_guid + "'");
        } else if (!seen_guids.insert(node.node_guid).second) {
            add_issue(report, p + "/node_guid", "Duplicate node_guid: '" + node.node_guid + "'");
        }
        if (node.name.empty()) {
            add_issue(report, p + "/name", "PrefabNode name must not be empty");
        }
        if (!node.nested_prefab_guid.empty() && !is_valid_guid_string(node.nested_prefab_guid)) {
            add_issue(report, p + "/nested_prefab_guid",
                      "Invalid nested_prefab_guid: '" + node.nested_prefab_guid + "'");
        }
        if (!is_valid_json_object(node.components_json)) {
            add_issue(report, p + "/components_json",
                      "PrefabNode components_json must be a valid JSON object");
        }
        validate_override_list(node.nested_overrides, p + "/nested_overrides", report);
    }
}

[[nodiscard]] bool is_valid_op_kind(std::string_view kind) noexcept {
    return kind == "set_property" || kind == "set_prefab_override" ||
           kind == "revert_prefab_override" || kind == "edit_prefab_source" ||
           kind == "spawn_prefab_instance" || kind == "remove_prefab_instance" ||
           kind == "set_subsystem_property";
}

[[nodiscard]] bool is_valid_source(std::string_view src) noexcept {
    return src == "human" || src == "ai_mcp" || src == "gizmo" || src == "inspector" ||
           src == "prefab";
}

void validate_command_into(const EditCommand& cmd,
                           const std::string& base_path,
                           ValidationReport& report) {
    if (cmd.schema_version != kEditSchemaVersion) {
        add_issue(report, base_path + "/schema_version",
                  "Expected schema_version '1.0', got '" + cmd.schema_version + "'");
    }
    if (cmd.label.empty()) {
        add_issue(report, base_path + "/label", "EditCommand label must not be empty");
    }
    if (!is_valid_source(cmd.source)) {
        add_issue(report, base_path + "/source", "Invalid EditCommand source: '" + cmd.source + "'");
    }
    if (cmd.ops.empty()) {
        add_issue(report, base_path + "/ops", "EditCommand must contain at least one EditOp");
    }
    for (usize i = 0; i < cmd.ops.size(); ++i) {
        const auto& op = cmd.ops[i];
        const std::string p = base_path + "/ops/" + std::to_string(i);
        if (!is_valid_op_kind(op.kind)) {
            add_issue(report, p + "/kind", "Invalid EditOp kind: '" + op.kind + "'");
        }
        if (op.target_id.empty()) {
            add_issue(report, p + "/target_id", "EditOp target_id must not be empty");
        }
        const bool needs_pointer =
            op.kind == "set_property" || op.kind == "set_prefab_override" ||
            op.kind == "revert_prefab_override" || op.kind == "edit_prefab_source";
        if (needs_pointer && !is_valid_json_pointer(op.property_path)) {
            add_issue(report, p + "/property_path",
                      "EditOp property_path must be a valid RFC 6901 JSON Pointer: '" +
                          op.property_path + "'");
        }
        if (op.kind == "set_subsystem_property" && op.property_path.empty()) {
            add_issue(report, p + "/property_path",
                      "set_subsystem_property requires a non-empty property key");
        }
        if (!is_valid_json_value(op.before_json)) {
            add_issue(report, p + "/before_json", "EditOp before_json must be valid JSON");
        }
        if (!is_valid_json_value(op.after_json)) {
            add_issue(report, p + "/after_json", "EditOp after_json must be valid JSON");
        }
    }
}

} // namespace

bool is_valid_json_pointer(std::string_view pointer) noexcept {
    if (pointer.empty() || pointer.front() != '/') {
        return false;
    }
    for (usize i = 0; i < pointer.size(); ++i) {
        if (pointer[i] == '~') {
            if (i + 1u >= pointer.size()) {
                return false;
            }
            const char next = pointer[i + 1u];
            if (next != '0' && next != '1') {
                return false;
            }
            ++i;
        }
    }
    return true;
}

bool is_valid_guid_string(std::string_view guid) noexcept {
    if (guid.empty() || guid.size() > 128u) {
        return false;
    }
    for (const char ch : guid) {
        const unsigned char uch = static_cast<unsigned char>(ch);
        const bool ok = std::isalnum(uch) != 0 || ch == '_' || ch == '-' || ch == '.' || ch == ':';
        if (!ok) {
            return false;
        }
    }
    return true;
}

ValidationReport validate_prefab_asset(const PrefabAsset& asset) {
    ValidationReport report{.valid = true, .document_kind = "prefab_asset"};
    if (asset.kind != "prefab_asset") {
        add_issue(report, "/kind", "Expected kind 'prefab_asset'");
    }
    if (asset.version != kPrefabSchemaVersion) {
        add_issue(report, "/version", "Expected version '2.0', got '" + asset.version + "'");
    }
    if (!is_valid_guid_string(asset.guid)) {
        add_issue(report, "/guid", "Invalid prefab guid: '" + asset.guid + "'");
    }
    if (asset.name.empty()) {
        add_issue(report, "/name", "PrefabAsset name must not be empty");
    }
    if (!asset.base_prefab_guid.empty() && !is_valid_guid_string(asset.base_prefab_guid)) {
        add_issue(report, "/base_prefab_guid",
                  "Invalid base_prefab_guid: '" + asset.base_prefab_guid + "'");
    }
    validate_nodes(asset.nodes, "/nodes", true, report);
    return report;
}

ValidationReport validate_prefab_instance(const PrefabInstanceDesc& instance) {
    ValidationReport report{.valid = true, .document_kind = "prefab_instance"};
    if (instance.kind != "prefab_instance") {
        add_issue(report, "/kind", "Expected kind 'prefab_instance'");
    }
    if (instance.version != kPrefabSchemaVersion) {
        add_issue(report, "/version", "Expected version '2.0', got '" + instance.version + "'");
    }
    if (!is_valid_guid_string(instance.instance_guid)) {
        add_issue(report, "/instance_guid", "Invalid instance_guid: '" + instance.instance_guid + "'");
    }
    if (!is_valid_guid_string(instance.source_prefab_guid)) {
        add_issue(report, "/source_prefab_guid",
                  "Invalid source_prefab_guid: '" + instance.source_prefab_guid + "'");
    }
    if (!is_valid_guid_string(instance.entity_id)) {
        add_issue(report, "/entity_id", "Invalid entity_id: '" + instance.entity_id + "'");
    }
    validate_override_list(instance.overrides, "/overrides", report);
    validate_nodes(instance.added_nodes, "/added_nodes", false, report);
    return report;
}

ValidationReport validate_edit_command(const EditCommand& cmd) {
    ValidationReport report{.valid = true, .document_kind = "edit_command"};
    validate_command_into(cmd, "", report);
    return report;
}

ValidationReport validate_edit_history(const EditHistoryDocument& history) {
    ValidationReport report{.valid = true, .document_kind = "edit_history"};
    if (history.schema_version != kEditSchemaVersion) {
        add_issue(report, "/schema_version",
                  "Expected schema_version '1.0', got '" + history.schema_version + "'");
    }
    if (history.kind != "edit_history") {
        add_issue(report, "/kind", "Expected kind 'edit_history'");
    }
    if (history.max_depth == 0u) {
        add_issue(report, "/max_depth", "max_depth must be >= 1");
    }
    for (usize i = 0; i < history.undo_stack.size(); ++i) {
        validate_command_into(history.undo_stack[i], "/undo_stack/" + std::to_string(i), report);
    }
    for (usize i = 0; i < history.redo_stack.size(); ++i) {
        validate_command_into(history.redo_stack[i], "/redo_stack/" + std::to_string(i), report);
    }
    return report;
}

ValidationReport validate_prefab_json(std::string_view json_text) {
    ValidationReport report{.valid = true};
    try {
        Json root;
        if (auto ec = glz::read_json(root, json_text); ec) {
            add_issue(report, "", "JSON parse error: " + glz::format_error(ec, json_text));
            return report;
        }
        if (!root.is_object()) {
            add_issue(report, "", "Root must be a JSON object");
            return report;
        }
        const auto& obj = root.get_object();
        const auto kind_it = obj.find("kind");
        if (kind_it == obj.end() || !kind_it->second.is_string()) {
            add_issue(report, "/kind", "Missing string field 'kind'");
            return report;
        }
        const std::string& kind = kind_it->second.get_string();
        if (kind == "prefab_asset") {
            PrefabAsset asset{};
            if (auto ec = glz::read_json(asset, json_text); ec) {
                add_issue(report, "", "Schema mismatch for PrefabAsset: " + glz::format_error(ec, json_text));
                return report;
            }
            return validate_prefab_asset(asset);
        }
        if (kind == "prefab_instance") {
            PrefabInstanceDesc inst{};
            if (auto ec = glz::read_json(inst, json_text); ec) {
                add_issue(report, "", "Schema mismatch for PrefabInstanceDesc: " + glz::format_error(ec, json_text));
                return report;
            }
            return validate_prefab_instance(inst);
        }
        if (kind == "prefab_library") {
            PrefabLibraryBundle bundle{};
            if (auto ec = glz::read_json(bundle, json_text); ec) {
                add_issue(report, "", "Schema mismatch for PrefabLibraryBundle: " + glz::format_error(ec, json_text));
                return report;
            }
            report.document_kind = "prefab_library";
            if (bundle.version != kPrefabSchemaVersion) {
                add_issue(report, "/version", "Expected version '2.0'");
            }
            for (usize i = 0; i < bundle.prefabs.size(); ++i) {
                const auto sub = validate_prefab_asset(bundle.prefabs[i]);
                for (const auto& e : sub.errors) {
                    add_issue(report, "/prefabs/" + std::to_string(i) + e.path, e.message);
                }
            }
            for (usize i = 0; i < bundle.instances.size(); ++i) {
                const auto sub = validate_prefab_instance(bundle.instances[i]);
                for (const auto& e : sub.errors) {
                    add_issue(report, "/instances/" + std::to_string(i) + e.path, e.message);
                }
            }
            return report;
        }
        add_issue(report, "/kind", "Unsupported prefab document kind: '" + kind + "'");
    } catch (const std::exception& e) {
        add_issue(report, "", std::string("Unexpected validation exception: ") + e.what());
    }
    return report;
}

ValidationReport validate_edit_command_json(std::string_view json_text) {
    ValidationReport report{.valid = true};
    try {
        Json root;
        if (auto ec = glz::read_json(root, json_text); ec) {
            add_issue(report, "", "JSON parse error: " + glz::format_error(ec, json_text));
            return report;
        }
        if (!root.is_object()) {
            add_issue(report, "", "Root must be a JSON object");
            return report;
        }
        const auto& obj = root.get_object();
        const auto kind_it = obj.find("kind");
        if (kind_it != obj.end() && kind_it->second.is_string() &&
            kind_it->second.get_string() == "edit_history") {
            EditHistoryDocument hist{};
            if (auto ec = glz::read_json(hist, json_text); ec) {
                add_issue(report, "", "Schema mismatch for EditHistoryDocument: " + glz::format_error(ec, json_text));
                return report;
            }
            return validate_edit_history(hist);
        }
        EditCommand cmd{};
        if (auto ec = glz::read_json(cmd, json_text); ec) {
            add_issue(report, "", "Schema mismatch for EditCommand: " + glz::format_error(ec, json_text));
            return report;
        }
        return validate_edit_command(cmd);
    } catch (const std::exception& e) {
        add_issue(report, "", std::string("Unexpected validation exception: ") + e.what());
    }
    return report;
}

Result<std::string> to_json(const PrefabAsset& asset) {
    const auto rep = validate_prefab_asset(asset);
    if (!rep.valid) {
        return make_error(ErrorCode::SchemaValidationError, rep.errors.front().path + ": " + rep.errors.front().message);
    }
    std::string out;
    if (auto ec = glz::write_json(asset, out); ec) {
        return make_error(ErrorCode::ParseError, "Failed to serialize PrefabAsset.");
    }
    return out;
}

Result<std::string> to_json(const PrefabInstanceDesc& instance) {
    const auto rep = validate_prefab_instance(instance);
    if (!rep.valid) {
        return make_error(ErrorCode::SchemaValidationError, rep.errors.front().path + ": " + rep.errors.front().message);
    }
    std::string out;
    if (auto ec = glz::write_json(instance, out); ec) {
        return make_error(ErrorCode::ParseError, "Failed to serialize PrefabInstanceDesc.");
    }
    return out;
}

Result<std::string> to_json(const EditCommand& cmd) {
    const auto rep = validate_edit_command(cmd);
    if (!rep.valid) {
        return make_error(ErrorCode::SchemaValidationError, rep.errors.front().path + ": " + rep.errors.front().message);
    }
    std::string out;
    if (auto ec = glz::write_json(cmd, out); ec) {
        return make_error(ErrorCode::ParseError, "Failed to serialize EditCommand.");
    }
    return out;
}

Result<PrefabAsset> parse_prefab_asset_json(std::string_view json_text) {
    PrefabAsset asset{};
    if (auto ec = glz::read_json(asset, json_text); ec) {
        return make_error(ErrorCode::ParseError, "Failed to parse PrefabAsset JSON.",
                          glz::format_error(ec, json_text));
    }
    const auto rep = validate_prefab_asset(asset);
    if (!rep.valid) {
        return make_error(ErrorCode::SchemaValidationError, rep.errors.front().path + ": " + rep.errors.front().message);
    }
    return asset;
}

Result<PrefabInstanceDesc> parse_prefab_instance_json(std::string_view json_text) {
    PrefabInstanceDesc inst{};
    if (auto ec = glz::read_json(inst, json_text); ec) {
        return make_error(ErrorCode::ParseError, "Failed to parse PrefabInstanceDesc JSON.",
                          glz::format_error(ec, json_text));
    }
    const auto rep = validate_prefab_instance(inst);
    if (!rep.valid) {
        return make_error(ErrorCode::SchemaValidationError, rep.errors.front().path + ": " + rep.errors.front().message);
    }
    return inst;
}

Result<EditCommand> parse_edit_command_json(std::string_view json_text) {
    EditCommand cmd{};
    if (auto ec = glz::read_json(cmd, json_text); ec) {
        return make_error(ErrorCode::ParseError, "Failed to parse EditCommand JSON.",
                          glz::format_error(ec, json_text));
    }
    const auto rep = validate_edit_command(cmd);
    if (!rep.valid) {
        return make_error(ErrorCode::SchemaValidationError, rep.errors.front().path + ": " + rep.errors.front().message);
    }
    return cmd;
}

} // namespace yr::prefab
