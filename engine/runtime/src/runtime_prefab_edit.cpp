// Phase G2-a: Lazy runtime integration & MCP tools for sparse-override nested prefabs
// (`prefab.*`) and the reversible Undo/Redo command stack (`edit.*`).
// Default off: PrefabEditRuntime is null until first accessed, with zero per-frame hooks.

#include "runtime_internal.hpp"
#include "runtime_inspector_state.hpp"

#include "yunreal/prefab/command_stack.hpp"
#include "yunreal/prefab/prefab_registry.hpp"
#include "yunreal/prefab/schema_validator.hpp"

#include <chrono>
#include <glaze/glaze.hpp>
#include <optional>
#include <string>
#include <vector>

namespace yr::runtime {

struct EngineRuntime::Impl::PrefabEditRuntime {
    prefab::PrefabRegistry prefabs;
    prefab::CommandStack commands;
};

void EngineRuntime::Impl::PrefabEditRuntimeDeleter::operator()(PrefabEditRuntime* p) const noexcept {
    delete p;
}

EngineRuntime::Impl::PrefabEditRuntime& EngineRuntime::Impl::ensure_prefab_edit() {
    if (!prefab_edit_rt) {
        prefab_edit_rt.reset(new PrefabEditRuntime());
        prefab_edit_rt->commands.set_executor(prefab::make_world_edit_executor(
            &world, &prefab_edit_rt->prefabs,
            [this](std::string_view subsystem, std::string_view key, std::string_view value) -> Result<void> {
                if (!inspector_rt) {
                    inspector_rt.reset(new InspectorRuntime());
                    install_inspector_adapters();
                    inspector_rt->registry.set_enabled(true);
                }
                auto r = inspector_rt->registry.set_property(subsystem, key, value);
                if (!r) return std::unexpected(r.error());
                return {};
            }));
    }
    return *prefab_edit_rt;
}

prefab::PrefabRegistry& EngineRuntime::prefab_registry() {
    return impl_->ensure_prefab_edit().prefabs;
}

prefab::CommandStack& EngineRuntime::edit_commands() {
    return impl_->ensure_prefab_edit().commands;
}

inspector::SubsystemInspector* EngineRuntime::ensure_subsystem_inspector() {
    if (!impl_) return nullptr;
    if (!impl_->inspector_rt) {
        impl_->inspector_rt.reset(new Impl::InspectorRuntime());
        impl_->install_inspector_adapters();
        impl_->inspector_rt->registry.set_enabled(true);
    } else if (!impl_->inspector_rt->registry.is_enabled()) {
        impl_->inspector_rt->registry.set_enabled(true);
    }
    return &impl_->inspector_rt->registry;
}

namespace prefab_edit_json {

constexpr glz::opts kLenient{.error_on_unknown_keys = false};

[[nodiscard]] u64 now_ms() noexcept {
    return static_cast<u64>(std::chrono::duration_cast<std::chrono::milliseconds>(
                                std::chrono::steady_clock::now().time_since_epoch())
                                .count());
}

struct PrefabOverrideParams {
    std::string instance_guid;
    std::string target_node_path;
    std::string property_path;
    std::string value_json = "null";
    std::string op = "replace";
    bool revert = false;
    bool apply_to_source = false;
    bool record_undo = true;
    std::string merge_key;
};

struct PrefabSourceEditParams {
    std::string prefab_guid;
    std::string node_guid;
    std::string property_path;
    std::string value_json = "null";
    bool record_undo = true;
};

struct PrefabInspectParams {
    std::string instance_guid;
    std::string prefab_guid;
};

struct EditApplyParams {
    std::string command_json;
    bool allow_merge = true;
};

struct EditHistoryParams {
    std::string import_json;
    bool replay = false;
};

struct EditUndoRedoParams {
    u32 count = 1;
};

struct PrefabInspectResponse {
    u32 prefab_count = 0;
    u32 instance_count = 0;
    std::vector<prefab::PrefabAsset> prefabs;
    std::vector<prefab::PrefabInstanceDesc> instances;
    std::vector<prefab::ResolvedPrefabEntity> resolved;
};

struct EditResultResponse {
    bool ok = true;
    u64 command_id = 0;
    prefab::CommandStackStats stats{};
    std::vector<std::string> labels;
};

template <typename T>
[[nodiscard]] Result<T> parse_p(std::string_view json, const char* tool) {
    T out{};
    if (!json.empty() && glz::read<kLenient>(out, json)) {
        return make_error(ErrorCode::ParseError, std::string("Failed to parse ") + tool + " parameters.");
    }
    return out;
}

template <typename T>
[[nodiscard]] Result<std::string> write_r(const T& v, const char* tool) {
    std::string out;
    if (glz::write_json(v, out)) {
        return make_error(ErrorCode::ParseError, std::string("Failed to serialize ") + tool + " response.");
    }
    return out;
}

} // namespace prefab_edit_json

void EngineRuntime::Impl::register_prefab_edit_tools(ai_bridge::IMcpToolRegistry& registry,
                                                     EngineRuntime& /*runtime*/) {
    using namespace prefab_edit_json;
    registry.register_tool(
        {.name = "prefab.register",
         .description =
             "Phase G2-a: Register or update a sparse-override PrefabAsset (schema yun.prefab.sparse.schema.json v2.0). "
             "Updating an existing prefab propagates non-overridden fields to all live instances.",
         .input_schema_json =
             R"({"type":"object","required":["kind","version","guid","name","nodes"]})"},
        [this](std::string_view params) -> Result<std::string> {
            auto asset = prefab::parse_prefab_asset_json(params);
            if (!asset) return std::unexpected(asset.error());
            auto& pe = ensure_prefab_edit();
            const std::string guid = asset->guid;
            const bool existed = pe.prefabs.find_prefab(guid) != nullptr;
            if (auto r = pe.prefabs.register_prefab(std::move(*asset)); !r) {
                return std::unexpected(r.error());
            }
            prefab::PropagationReport rep{.source_prefab_guid = guid};
            if (existed) {
                auto prop = pe.prefabs.propagate_source_edit(guid, &world);
                if (!prop) return std::unexpected(prop.error());
                rep = std::move(*prop);
            }
            return write_r(rep, "prefab.register");
        });

    registry.register_tool(
        {.name = "prefab.instantiate",
         .description =
             "Phase G2-a: Instantiate a sparse PrefabInstanceDesc (source GUID + changed property paths only) "
             "into the live ECS world with stable entity IDs.",
         .input_schema_json =
             R"({"type":"object","required":["kind","version","instance_guid","source_prefab_guid","entity_id"]})"},
        [this](std::string_view params) -> Result<std::string> {
            auto inst = prefab::parse_prefab_instance_json(params);
            if (!inst) return std::unexpected(inst.error());
            auto& pe = ensure_prefab_edit();
            auto spawned = pe.prefabs.instantiate_into_world(std::move(*inst), world);
            if (!spawned) return std::unexpected(spawned.error());
            return write_r(*spawned, "prefab.instantiate");
        });

    registry.register_tool(
        {.name = "prefab.override",
         .description =
             "Phase G2-a: Set, revert, or apply-to-source a sparse property-path override on a live prefab instance "
             "(recorded on the Undo/Redo stack by default).",
         .input_schema_json =
             R"({"type":"object","required":["instance_guid","property_path"]})"},
        [this](std::string_view params) -> Result<std::string> {
            auto p = parse_p<PrefabOverrideParams>(params, "prefab.override");
            if (!p) return std::unexpected(p.error());
            auto& pe = ensure_prefab_edit();
            if (p->apply_to_source) {
                auto rep = pe.prefabs.apply_override_to_source(
                    p->instance_guid, p->target_node_path, p->property_path, &world);
                if (!rep) return std::unexpected(rep.error());
                return write_r(*rep, "prefab.override");
            }
            if (p->revert) {
                auto prev = pe.prefabs.revert_instance_override(
                    p->instance_guid, p->target_node_path, p->property_path, &world);
                if (!prev) return std::unexpected(prev.error());
                if (p->record_undo) {
                    prefab::EditCommand cmd{};
                    cmd.label = "Revert " + p->property_path;
                    cmd.source = "ai_mcp";
                    cmd.timestamp_ms = now_ms();
                    cmd.ops.push_back(prefab::EditOp{
                        .kind = "revert_prefab_override",
                        .target_id = p->instance_guid,
                        .node_path = p->target_node_path,
                        .property_path = p->property_path,
                        .before_json = *prev,
                        .after_json = "null",
                    });
                    (void)pe.commands.record_applied(std::move(cmd), false);
                }
                return write_r(pe.commands.stats(), "prefab.override");
            }
            auto prev = pe.prefabs.set_instance_override(
                p->instance_guid, p->target_node_path, p->property_path, p->value_json, &world, p->op);
            if (!prev) return std::unexpected(prev.error());
            u64 cmd_id = 0;
            if (p->record_undo) {
                prefab::EditCommand cmd{};
                cmd.label = "Override " + p->instance_guid + " " + p->property_path;
                cmd.source = "ai_mcp";
                cmd.timestamp_ms = now_ms();
                cmd.merge_key = p->merge_key;
                cmd.ops.push_back(prefab::EditOp{
                    .kind = "set_prefab_override",
                    .target_id = p->instance_guid,
                    .node_path = p->target_node_path,
                    .property_path = p->property_path,
                    .before_json = *prev,
                    .after_json = p->value_json,
                });
                if (auto r = pe.commands.record_applied(std::move(cmd), !p->merge_key.empty())) {
                    cmd_id = *r;
                }
            }
            return write_r(EditResultResponse{.ok = true, .command_id = cmd_id, .stats = pe.commands.stats()},
                           "prefab.override");
        });

    registry.register_tool(
        {.name = "prefab.source_edit",
         .description =
             "Phase G2-a: Edit a source PrefabAsset property and propagate to all non-overriding live instances "
             "(including nested prefabs), while preserving instance sparse overrides.",
         .input_schema_json =
             R"({"type":"object","required":["prefab_guid","property_path","value_json"]})"},
        [this](std::string_view params) -> Result<std::string> {
            auto p = parse_p<PrefabSourceEditParams>(params, "prefab.source_edit");
            if (!p) return std::unexpected(p.error());
            auto& pe = ensure_prefab_edit();
            std::string before_json = "null";
            auto rep = pe.prefabs.edit_source_property(
                p->prefab_guid, p->node_guid, p->property_path, p->value_json, &world, &before_json);
            if (!rep) return std::unexpected(rep.error());
            if (p->record_undo) {
                prefab::EditCommand cmd{};
                cmd.label = "Edit source " + p->prefab_guid + " " + p->property_path;
                cmd.source = "ai_mcp";
                cmd.timestamp_ms = now_ms();
                cmd.ops.push_back(prefab::EditOp{
                    .kind = "edit_prefab_source",
                    .target_id = p->prefab_guid,
                    .node_path = p->node_guid,
                    .property_path = p->property_path,
                    .before_json = before_json,
                    .after_json = p->value_json,
                });
                (void)pe.commands.record_applied(std::move(cmd), false);
            }
            return write_r(*rep, "prefab.source_edit");
        });

    registry.register_tool(
        {.name = "prefab.inspect",
         .description =
             "Phase G2-a: Inspect registered sparse prefabs, live instances, and optionally resolve one instance.",
         .input_schema_json =
             R"({"type":"object","properties":{"instance_guid":{"type":"string"},"prefab_guid":{"type":"string"}}})"},
        [this](std::string_view params) -> Result<std::string> {
            auto p = parse_p<PrefabInspectParams>(params, "prefab.inspect");
            if (!p) return std::unexpected(p.error());
            auto& pe = ensure_prefab_edit();
            PrefabInspectResponse resp{};
            for (const auto* pf : pe.prefabs.list_prefabs()) {
                if (p->prefab_guid.empty() || pf->guid == p->prefab_guid) {
                    resp.prefabs.push_back(*pf);
                }
            }
            for (const auto* inst : pe.prefabs.list_instances()) {
                if (p->instance_guid.empty() || inst->instance_guid == p->instance_guid) {
                    resp.instances.push_back(*inst);
                }
            }
            if (!p->instance_guid.empty()) {
                auto resolved = pe.prefabs.resolve_instance_by_guid(p->instance_guid);
                if (!resolved) return std::unexpected(resolved.error());
                resp.resolved = std::move(*resolved);
            }
            resp.prefab_count = static_cast<u32>(resp.prefabs.size());
            resp.instance_count = static_cast<u32>(resp.instances.size());
            return write_r(resp, "prefab.inspect");
        });

    registry.register_tool(
        {.name = "edit.apply",
         .description =
             "Phase G2-a: Validate an EditCommand JSON against yun.edit_command.schema.json, apply it live, "
             "and push onto the Undo/Redo stack (supporting merge_key).",
         .input_schema_json =
             R"({"type":"object","properties":{"command_json":{"type":"string"},"allow_merge":{"type":"boolean"}}})"},
        [this](std::string_view params) -> Result<std::string> {
            auto& pe = ensure_prefab_edit();
            // Accept either raw EditCommand JSON directly or wrapped {"command_json": "...", "allow_merge": true}.
            bool allow_merge = true;
            std::string_view cmd_text = params;
            EditApplyParams wrap{};
            if (!glz::read<kLenient>(wrap, params) && !wrap.command_json.empty()) {
                cmd_text = wrap.command_json;
                allow_merge = wrap.allow_merge;
            }
            auto cmd = prefab::parse_edit_command_json(cmd_text);
            if (!cmd) return std::unexpected(cmd.error());
            if (cmd->timestamp_ms == 0u) cmd->timestamp_ms = now_ms();
            auto id = pe.commands.execute(std::move(*cmd), allow_merge);
            if (!id) return std::unexpected(id.error());
            return write_r(EditResultResponse{.ok = true, .command_id = *id, .stats = pe.commands.stats()},
                           "edit.apply");
        });

    registry.register_tool(
        {.name = "edit.undo",
         .description = "Phase G2-a: Undo the top command(s) on the reversible edit stack.",
         .input_schema_json = R"({"type":"object","properties":{"count":{"type":"integer","minimum":1}}})"},
        [this](std::string_view params) -> Result<std::string> {
            auto p = parse_p<EditUndoRedoParams>(params, "edit.undo");
            if (!p) return std::unexpected(p.error());
            auto& pe = ensure_prefab_edit();
            EditResultResponse resp{};
            for (u32 i = 0; i < (std::max)(1u, p->count); ++i) {
                auto cmd = pe.commands.undo();
                if (!cmd) return std::unexpected(cmd.error());
                resp.command_id = cmd->id;
                resp.labels.push_back(cmd->label);
            }
            resp.stats = pe.commands.stats();
            return write_r(resp, "edit.undo");
        });

    registry.register_tool(
        {.name = "edit.redo",
         .description = "Phase G2-a: Redo the most recently undone command(s).",
         .input_schema_json = R"({"type":"object","properties":{"count":{"type":"integer","minimum":1}}})"},
        [this](std::string_view params) -> Result<std::string> {
            auto p = parse_p<EditUndoRedoParams>(params, "edit.redo");
            if (!p) return std::unexpected(p.error());
            auto& pe = ensure_prefab_edit();
            EditResultResponse resp{};
            for (u32 i = 0; i < (std::max)(1u, p->count); ++i) {
                auto cmd = pe.commands.redo();
                if (!cmd) return std::unexpected(cmd.error());
                resp.command_id = cmd->id;
                resp.labels.push_back(cmd->label);
            }
            resp.stats = pe.commands.stats();
            return write_r(resp, "edit.redo");
        });

    registry.register_tool(
        {.name = "edit.history",
         .description =
             "Phase G2-a: Export or import/replay the Undo/Redo history as validatable JSON "
             "(schemas/yun.edit_command.schema.json) for AI/MCP round-tripping.",
         .input_schema_json =
             R"({"type":"object","properties":{"import_json":{"type":"string"},"replay":{"type":"boolean"}}})"},
        [this](std::string_view params) -> Result<std::string> {
            auto p = parse_p<EditHistoryParams>(params, "edit.history");
            if (!p) return std::unexpected(p.error());
            auto& pe = ensure_prefab_edit();
            if (!p->import_json.empty()) {
                if (auto r = pe.commands.import_history_json(p->import_json, p->replay); !r) {
                    return std::unexpected(r.error());
                }
            }
            return pe.commands.export_history_json();
        });
}

} // namespace yr::runtime
