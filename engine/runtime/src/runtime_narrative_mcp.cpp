// Item 208 (Phase D1-d): MCP narrative.status / .act / .hint / .export_ink.

#include "runtime_narrative_json.hpp"

#include "yunreal/narrative/ink_export.hpp"

#include <fstream>

namespace yr::runtime {

using namespace narrative_mcp;

Result<std::string> EngineRuntime::Impl::narrative_status_json(std::string_view params) {
    auto p = parse<narrative_json::StatusParams>(params, "narrative.status");
    if (!p) return std::unexpected(p.error());
    narrative_json::Status st;
    if (narrative && narrative->graph) {
        NarrativeRuntime& nr = *narrative;
        const narrative::Graph& g = *nr.graph;
        st.active = true;
        st.graph = g.def.id;
        st.nodes = static_cast<u32>(g.nodes.size());
        st.facts = static_cast<u32>(g.fact_names.size());
        for (u32 n : nr.state.fired) st.fired.push_back(g.def.nodes[n].id);
        for (u32 n : narrative::enabled_nodes(g, nr.state)) st.enabled.push_back(g.def.nodes[n].id);
        for (usize i = 0; i < g.def.meters.size(); ++i) st.meters[g.def.meters[i].id] = nr.state.meters[i];
        if (nr.state.ending != narrative::kNoNode) st.ending = g.def.nodes[nr.state.ending].id;
        st.state_hash = std::format("{:016x}", narrative::state_hash(nr.state));
        st.hint = {.level = nr.hints.level,
                   .target = nr.hints.target != narrative::kNoNode ? g.def.nodes[nr.hints.target].id : std::string{},
                   .location = nr.hints.location,
                   .text = narrative::hint_text(g, nr.hints),
                   .idle_s = nr.hints.idle_s,
                   .idle_scans = nr.hints.idle_scans,
                   .failures = nr.hints.failures,
                   .escalations = nr.hints.escalations};
        if (nr.highlight_entity != 0) {
            const flecs::entity e(world.raw(), nr.highlight_entity);
            if (e.is_alive()) st.highlight = e.name().c_str();
        }
        st.events = nr.events;
        if (p->take_events) nr.events.clear();
        st.cpu_ms_last = nr.cpu_ms_last;
        st.cpu_ms_max = nr.cpu_ms_max;
    } else if (narrative) {
        st.error = narrative->load_error;
    }
    return write(st);
}

Result<std::string> EngineRuntime::Impl::narrative_act_json(std::string_view params) {
    auto p = parse<narrative_json::ActParams>(params, "narrative.act");
    if (!p) return std::unexpected(p.error());
    if (!narrative || !narrative->graph) {
        return make_error(ErrorCode::NotFound, "narrative.act: no active NarrativeDirector graph (render a frame first)");
    }
    NarrativeRuntime& nr = *narrative;
    const narrative::Graph& g = *nr.graph;
    bool accepted = true;
    if (p->reset) {
        nr.state = narrative::initial_state(g);
        nr.hints = {};
        narrative::hint_on_progress(g, nr.state, nr.hints);
        nr.hints.progress = 0;
        const flecs::entity d(world.raw(), nr.director_entity);
        if (d.is_alive()) {
            if (auto* nd = d.try_get_mut<ecs::NarrativeDirector>(); nd != nullptr) nd->fired.clear();
        }
    }
    if (!p->node.empty()) {
        const u32 n = narrative::find_node(g, p->node);
        if (n == narrative::kNoNode) return make_error(ErrorCode::InvalidArgument, "narrative.act: unknown node", p->node);
        accepted = narrative_fire_node(n);
        if (!accepted) {
            nr.events.push_back("rejected:" + p->node);
            if (!p->quiet) narrative::hint_on_failure(g, nr.state, nr.hints, nr.hint_cfg);
        }
    }
    if (p->fail) narrative::hint_on_failure(g, nr.state, nr.hints, nr.hint_cfg);
    if (p->idle_scan) narrative::hint_on_idle_scan(g, nr.state, nr.hints, nr.hint_cfg);
    auto out = narrative_status_json(R"({"take_events":false})");
    if (!out || accepted) return out;
    narrative_json::Status st{};
    if (glz::read<narrative_json::kLenient>(st, *out)) return out;
    st.accepted = false;
    return write(st);
}

Result<std::string> EngineRuntime::Impl::narrative_hint_json(std::string_view params) {
    auto p = parse<narrative_json::HintParams>(params, "narrative.hint");
    if (!p) return std::unexpected(p.error());
    if (!narrative || !narrative->graph) return make_error(ErrorCode::NotFound, "narrative.hint: no active graph");
    if (!std::isfinite(p->seconds) || p->seconds < 0.0f || p->seconds > 1.0e5f) {
        return make_error(ErrorCode::InvalidArgument, "narrative.hint: seconds must be finite in [0, 1e5]");
    }
    narrative::hint_tick(*narrative->graph, narrative->state, narrative->hints, narrative->hint_cfg, p->seconds);
    return narrative_status_json(R"({"take_events":false})");
}

Result<std::string> EngineRuntime::Impl::narrative_export_ink_json(std::string_view params) {
    auto p = parse<narrative_json::InkParams>(params, "narrative.export_ink");
    if (!p) return std::unexpected(p.error());
    std::optional<narrative::Graph> loaded;
    const narrative::Graph* g = nullptr;
    if (!p->graph.empty() && !scene_relative(p->graph)) {
        return make_error(ErrorCode::InvalidArgument, "narrative.export_ink: graph must be relative to the scene folder",
                          p->graph);
    }
    if (!p->path.empty() && !has_extension(p->path, ".ink")) {
        return make_error(ErrorCode::InvalidArgument, "narrative.export_ink: path must name a .ink file", p->path);
    }
    if (!p->graph.empty()) {
        auto r = narrative::load_graph_file(active_scene_dir / p->graph);
        if (!r) return std::unexpected(r.error());
        loaded = std::move(*r);
        g = &*loaded;
    } else if (narrative && narrative->graph) {
        g = &*narrative->graph;
    } else {
        return make_error(ErrorCode::NotFound, "narrative.export_ink: no graph (pass `graph` or load a scene)");
    }
    narrative::InkExportStats stats;
    narrative_json::InkResult out{.graph = g->def.id, .ink = narrative::export_ink(*g, &stats)};
    out.vars = stats.vars;
    out.knots = stats.knots;
    out.choices = stats.choices;
    out.bytes = stats.bytes;
    if (!p->path.empty()) {
        std::ofstream f(detail::path_from_utf8(p->path), std::ios::binary);
        if (!f || !(f << out.ink)) return make_error(ErrorCode::IoError, "narrative.export_ink: write failed", p->path);
        out.path = p->path;
    }
    return write(out);
}

void EngineRuntime::Impl::bind_narrative_hooks(ai_bridge::McpEngineHooks& hooks) {
    hooks.narrative_status = [this](std::string_view params) { return narrative_status_json(params); };
    hooks.narrative_act = [this](std::string_view params) { return narrative_act_json(params); };
    hooks.narrative_hint = [this](std::string_view params) { return narrative_hint_json(params); };
    hooks.narrative_export_ink = [this](std::string_view params) { return narrative_export_ink_json(params); };
    hooks.camera_status = [this](std::string_view params) { return camera_status_json(params); };
    hooks.camera_director = [this](std::string_view params) { return camera_director_json(params); };
    hooks.camera_look = [this](std::string_view params) { return camera_look_json(params); };
    hooks.camera_telemetry = [this](std::string_view params) { return camera_telemetry_json(params); };
}

} // namespace yr::runtime
