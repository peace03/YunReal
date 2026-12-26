// Item 208 (Phase D1-d): runtime glue of the narrative graph. Per rendered frame, before the camera
// is collected: (1) the first enabled NarrativeDirector loads its graph (replaying the saved `fired`
// list), (2) NarrativeClue entities whose ForensicScannable was revealed by the scan wave fire their
// node, (3) the hint blackboard advances by the simulated time, and at level >= 2 the target node's
// clue entity gets a Highlight, (4) camera directors and telemetry run (runtime_narrative_camera.cpp).
// A scene without narrative / camera / telemetry components never creates the state object.

#include "runtime_narrative_state.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <chrono>

namespace yr::runtime {

void EngineRuntime::Impl::NarrativeRuntimeDeleter::operator()(NarrativeRuntime* p) const noexcept { delete p; }

void EngineRuntime::Impl::release_narrative() {
    if (!narrative) return;
    if (narrative->highlight_entity != 0) {
        const flecs::entity e(world.raw(), narrative->highlight_entity);
        if (e.is_alive()) e.remove<ecs::Highlight>();
    }
    narrative.reset();
}

namespace {

[[nodiscard]] bool any_narrative_component(flecs::world& w) {
    return w.count<ecs::NarrativeDirector>() + w.count<ecs::NarrativeClue>() + w.count<ecs::CameraDirector>() +
               w.count<ecs::CameraShot>() + w.count<ecs::GreyboxTelemetry>() >
           0;
}

} // namespace

// Fires `node` on the live state and records it on the director component (saved with the scene).
bool EngineRuntime::Impl::narrative_fire_node(u32 node) {
    if (!narrative) return false;
    NarrativeRuntime& nr = *narrative;
    if (!nr.graph || !narrative::fire(*nr.graph, nr.state, node).has_value()) return false;
    const std::string& id = nr.graph->def.nodes[node].id;
    nr.events.push_back("fired:" + id);
    if (nr.events.size() > 512) nr.events.erase(nr.events.begin());
    narrative::hint_on_progress(*nr.graph, nr.state, nr.hints);
    // The clue's evidence label appears once the clue is found (saved with the scene).
    world.raw().each([&](const ecs::NarrativeClue& c, ecs::ForensicOverlay& ov) {
        if (c.enabled && c.node == id) ov.enabled = true;
    });
    const flecs::entity d(world.raw(), nr.director_entity);
    if (d.is_alive()) {
        if (auto* nd = d.try_get_mut<ecs::NarrativeDirector>(); nd != nullptr) nd->fired.push_back(id);
    }
    return true;
}

void EngineRuntime::Impl::narrative_load_graph(const ecs::NarrativeDirector& nd) {
    NarrativeRuntime& nr = *narrative;
    const std::string key = detail::path_to_utf8(active_scene_dir / nd.graph);
    if (key == nr.graph_key) return;
    nr.graph_key = key;
    nr.graph.reset();
    nr.load_error.clear();
    nr.hints = {};
    auto g = narrative::load_graph_file(active_scene_dir / nd.graph);
    if (!g) {
        nr.load_error = describe(g.error());
        spdlog::warn("NarrativeDirector: {} ({})", nr.load_error, nd.graph);
        return;
    }
    nr.graph = std::move(*g);
    nr.state = narrative::initial_state(*nr.graph);
    // Saved progress: replay the fired list (unknown / no longer enabled ids are dropped).
    for (const std::string& id : nd.fired) {
        const u32 n = narrative::find_node(*nr.graph, id);
        if (n == narrative::kNoNode || !narrative::fire(*nr.graph, nr.state, n)) {
            spdlog::warn("NarrativeDirector: saved node '{}' could not be replayed", id);
        }
    }
    narrative::hint_on_progress(*nr.graph, nr.state, nr.hints);
    nr.hints.progress = 0;
}

void EngineRuntime::Impl::narrative_update_highlight(bool enabled) {
    NarrativeRuntime& nr = *narrative;
    flecs::world& w = world.raw();
    u64 want = 0;
    if (enabled && nr.graph && nr.hints.level >= 2 && nr.hints.target != narrative::kNoNode) {
        const std::string& id = nr.graph->def.nodes[nr.hints.target].id;
        w.each([&](flecs::entity e, const ecs::NarrativeClue& c) {
            // Authored highlights are left alone; ours is the one set on the previous frame.
            if (want == 0 && c.enabled && c.node == id && (e.id() == nr.highlight_entity || !e.has<ecs::Highlight>())) {
                want = e.id();
            }
        });
    }
    if (want == nr.highlight_entity) return;
    if (nr.highlight_entity != 0) {
        const flecs::entity old(w, nr.highlight_entity);
        if (old.is_alive()) old.remove<ecs::Highlight>();
    }
    nr.highlight_entity = want;
    if (want != 0) flecs::entity(w, want).set<ecs::Highlight>({.color = {0.35f, 0.85f, 1.0f}, .intensity = 2.5f});
}

void EngineRuntime::Impl::update_narrative() {
    flecs::world& w = world.raw();
    if (!any_narrative_component(w)) {
        if (narrative) release_narrative();
        return;
    }
    const auto t0 = std::chrono::steady_clock::now();
    if (!narrative) narrative.reset(new NarrativeRuntime());
    NarrativeRuntime& nr = *narrative;
    ++nr.frame;
    const f32 sim_dt = nr.last_sim_time < 0.0f ? 0.0f : std::max(0.0f, sim_time_seconds - nr.last_sim_time);
    nr.last_sim_time = sim_time_seconds;
    // Render-side clock: simulated time when it advances, else one 60 Hz frame (MCP renders without
    // stepping still let camera blends settle).
    // A windowed host passes its real frame time instead (frames between two steps are shorter than 1/60 s).
    const f32 frame_dt = camera_clock.host ? camera_clock.game_dt : sim_dt > 0.0f ? std::min(sim_dt, 0.25f) : 1.0f / 60.0f;

    // 1. Graph of the first enabled director.
    flecs::entity director;
    w.each([&](flecs::entity e, const ecs::NarrativeDirector& nd) {
        if (!director.is_valid() && nd.enabled && !nd.graph.empty()) director = e;
    });
    bool highlight = false;
    if (director.is_valid()) {
        const ecs::NarrativeDirector& nd = director.get<ecs::NarrativeDirector>();
        nr.director_entity = director.id();
        highlight = nd.hint_highlight;
        nr.hint_cfg = {.thresholds_s = nd.hint_thresholds_s, .failure_scale = nd.hint_failure_scale,
                       .min_scale = nd.hint_min_scale, .scans_per_level = nd.hint_scans_per_level};
        if (!narrative::valid_hint_config(nr.hint_cfg)) nr.hint_cfg = {};
        narrative_load_graph(nd);
    } else if (nr.graph) {
        nr.graph.reset();
        nr.graph_key.clear();
    }
    if (nr.graph) {
        // 2. Scan-revealed clues.
        std::vector<u32> reveal;
        w.each([&](const ecs::NarrativeClue& c, const ecs::ForensicScannable& s) {
            if (!c.enabled || !c.on_scan || !s.enabled || !s.revealed) return;
            const u32 n = narrative::find_node(*nr.graph, c.node);
            if (n != narrative::kNoNode && narrative::is_enabled(*nr.graph, nr.state, n)) reveal.push_back(n);
        });
        std::ranges::sort(reveal);
        for (u32 n : reveal) (void)narrative_fire_node(n);
        // 3. Hints (gameplay time only).
        narrative::hint_tick(*nr.graph, nr.state, nr.hints, nr.hint_cfg, sim_dt);
        if (nr.hints.level != nr.last_hint_level || nr.hints.target != nr.last_hint_target) {
            if (nr.hints.level > 0 && nr.hints.target != narrative::kNoNode) {
                nr.events.push_back("hint:" + std::to_string(nr.hints.level) + ":" +
                                    nr.graph->def.nodes[nr.hints.target].id);
            }
            nr.last_hint_level = nr.hints.level;
            nr.last_hint_target = nr.hints.target;
        }
    }
    narrative_update_highlight(highlight);
    // 4. Camera directors and telemetry.
    update_camera_directors(frame_dt);
    sample_telemetry(frame_dt);
    nr.cpu_ms_last = std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now() - t0).count();
    nr.cpu_ms_max = std::max(nr.cpu_ms_max, nr.cpu_ms_last);
}

} // namespace yr::runtime
