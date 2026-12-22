// Item 229 (Phase F3-A): runtime MCP tools for the Subsystem Inspector (`inspector.status`,
// `inspector.list`, `inspector.snapshot`, `inspector.set`).
// Default off: InspectorRuntime is null until enabled/queried, and holds zero per-frame hooks.

#include "runtime_internal.hpp"
#include "runtime_inspector_state.hpp"

#include <glaze/glaze.hpp>

#include <optional>
#include <string>
#include <vector>

namespace yr::runtime {

void EngineRuntime::Impl::InspectorRuntimeDeleter::operator()(InspectorRuntime* p) const noexcept {
    delete p;
}

namespace inspector_json {

constexpr glz::opts kLenient{.error_on_unknown_keys = false};

struct StatusParams {
    std::optional<bool> enable;
};

struct ListParams {
    std::string category;
};

struct ListResponse {
    bool enabled = false;
    u32 count = 0;
    std::vector<inspector::SubsystemInfo> subsystems;
};

struct SnapshotParams {
    std::string subsystem;
    std::string category;
    std::string search;
    bool only_active = false;
    bool only_writable = false;
};

struct SetParams {
    std::string subsystem;
    std::string key;
    std::string value;
    std::vector<inspector::ModifyRequest> edits;
    bool return_snapshot = true;
};

struct SetResponse {
    bool ok = false;
    u32 applied = 0;
    u32 failed = 0;
    std::vector<inspector::PropertyChange> changes;
    std::optional<inspector::InspectorSnapshot> snapshot;
};

template <typename T>
[[nodiscard]] Result<T> parse_params(std::string_view json, const char* tool) {
    T out{};
    if (!json.empty() && glz::read<kLenient>(out, json)) {
        return make_error(ErrorCode::ParseError, std::string("Failed to parse ") + tool + " parameters.");
    }
    return out;
}

template <typename T>
[[nodiscard]] Result<std::string> write_json(const T& v, const char* tool) {
    std::string out;
    if (glz::write_json(v, out)) {
        return make_error(ErrorCode::ParseError, std::string("Failed to serialize ") + tool + " response.");
    }
    return out;
}

} // namespace inspector_json

void EngineRuntime::Impl::register_inspector_tools(ai_bridge::IMcpToolRegistry& registry,
                                                   EngineRuntime& /*runtime*/) {
    using namespace inspector_json;
    const auto ensure_inspector = [this]() -> inspector::SubsystemInspector& {
        if (!inspector_rt) {
            inspector_rt.reset(new InspectorRuntime());
            install_inspector_adapters();
            inspector_rt->registry.set_enabled(true);
        } else if (!inspector_rt->registry.is_enabled()) {
            inspector_rt->registry.set_enabled(true);
        }
        return inspector_rt->registry;
    };

    registry.register_tool(
        {.name = "inspector.status",
         .description =
             "Item 229 (Phase F3-A) subsystem inspector status and enable/disable toggle. Off by default (0 cost); "
             "pass {\"enable\": false} to release the inspector registry immediately.",
         .input_schema_json =
             R"({"type":"object","properties":{"enable":{"type":"boolean"}}})"},
        [this, ensure_inspector](std::string_view params) -> Result<std::string> {
            auto p = parse_params<StatusParams>(params, "inspector.status");
            if (!p) return std::unexpected(p.error());
            if (p->enable.has_value()) {
                if (*p->enable) {
                    (void)ensure_inspector();
                } else {
                    inspector_rt.reset();
                }
            }
            const inspector::InspectorStats st =
                inspector_rt ? inspector_rt->registry.stats() : inspector::InspectorStats{};
            return inspector::stats_to_json(st);
        });

    registry.register_tool(
        {.name = "inspector.list",
         .description =
             "Item 229 (Phase F3-A) lists all registered engine subsystems (physics, audio, ai, weather, narrative, "
             "coro, renderer, scene) with active state and property counts. Lazily enables the inspector on demand.",
         .input_schema_json =
             R"({"type":"object","properties":{"category":{"type":"string"}}})"},
        [ensure_inspector](std::string_view params) -> Result<std::string> {
            auto p = parse_params<ListParams>(params, "inspector.list");
            if (!p) return std::unexpected(p.error());
            auto& reg = ensure_inspector();
            ListResponse resp{};
            resp.enabled = reg.is_enabled();
            resp.subsystems = reg.list_subsystems(p->category);
            resp.count = static_cast<u32>(resp.subsystems.size());
            return write_json(resp, "inspector.list");
        });

    registry.register_tool(
        {.name = "inspector.snapshot",
         .description =
             "Item 229 (Phase F3-A) captures a point-in-time snapshot of live engine subsystems (physics, audio, ai, "
             "weather, narrative, coro, renderer, scene). Zero per-frame cost; evaluates only when called.",
         .input_schema_json =
             R"({"type":"object","properties":{"subsystem":{"type":"string"},"category":{"type":"string"},"search":{"type":"string"},"only_active":{"type":"boolean","default":false},"only_writable":{"type":"boolean","default":false}}})"},
        [ensure_inspector](std::string_view params) -> Result<std::string> {
            auto p = parse_params<SnapshotParams>(params, "inspector.snapshot");
            if (!p) return std::unexpected(p.error());
            auto& reg = ensure_inspector();
            const inspector::InspectorSnapshot snap = reg.take_snapshot({
                .subsystem = p->subsystem,
                .category = p->category,
                .search = p->search,
                .only_active = p->only_active,
                .only_writable = p->only_writable,
            });
            return inspector::snapshot_to_json(snap);
        });

    registry.register_tool(
        {.name = "inspector.set",
         .description =
             "Item 229 (Phase F3-A) modifies one or more writable subsystem properties live (validates type, range, "
             "and enum constraints) and returns old/new values plus an updated snapshot.",
         .input_schema_json =
             R"({"type":"object","properties":{"subsystem":{"type":"string"},"key":{"type":"string"},"value":{"type":"string"},"edits":{"type":"array","items":{"type":"object","properties":{"subsystem":{"type":"string"},"key":{"type":"string"},"value":{"type":"string"}},"required":["subsystem","key","value"]}},"return_snapshot":{"type":"boolean","default":true}}})"},
        [ensure_inspector](std::string_view params) -> Result<std::string> {
            auto p = parse_params<SetParams>(params, "inspector.set");
            if (!p) return std::unexpected(p.error());
            std::vector<inspector::ModifyRequest> reqs = std::move(p->edits);
            if (!p->subsystem.empty() || !p->key.empty()) {
                reqs.push_back(inspector::ModifyRequest{
                    .subsystem = p->subsystem,
                    .key = p->key,
                    .value = p->value,
                });
            }
            if (reqs.empty()) {
                return make_error(ErrorCode::InvalidArgument,
                                  "inspector.set: specify (subsystem, key, value) or a non-empty edits array.");
            }
            auto& reg = ensure_inspector();
            const inspector::BatchModifyResult batch = reg.set_properties(reqs);
            SetResponse resp{};
            resp.ok = batch.ok;
            resp.applied = batch.applied;
            resp.failed = batch.failed;
            resp.changes = batch.changes;
            if (p->return_snapshot) {
                inspector::SnapshotFilter filter{};
                if (reqs.size() == 1) filter.subsystem = reqs[0].subsystem;
                resp.snapshot = reg.take_snapshot(filter);
            }
            return write_json(resp, "inspector.set");
        });
}

} // namespace yr::runtime
