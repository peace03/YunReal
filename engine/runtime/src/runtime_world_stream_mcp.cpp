// Item 236 (Phase G1-c): MCP world.transition / world.transition_status / world.persistent. With
// `wait` (default) world.transition drives fixed steps + rendered frames itself and reports the wall
// time of every frame per phase, so it doubles as the hitch / leak measurement tool.
#include "runtime_internal.hpp"

#include "yunreal/core/profile.hpp"

#include <algorithm>
#include <chrono>
#include <fstream>
#include <glaze/glaze.hpp>
#include <map>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
// psapi.h needs windows.h first.
#include <psapi.h>
#endif

namespace yr::runtime {

namespace world_stream_json { // glaze reflection needs external linkage

struct TransitionParams {
    std::string scene_path;
    std::string cover = "fade";
    f32 fade_s = 0.35f;
    bool cover_after_load = false;
    std::string door;
    std::string arrival_door;
    std::string anchor;
    std::vector<std::string> carry;
    f32 upload_budget_ms = 2.0f;
    u32 min_warm_frames = 3;
    bool wait = true;
    u32 max_frames = 7200;
    u32 settle_frames = 0; ///< extra frames rendered after completion (door opening, memory settling)
    std::string trace_path; ///< wait = true: Chrome trace of the CPU zones of every frame
};

struct PhaseFrames {
    u32 frames = 0;
    f64 max_ms = 0.0;
    f64 p50_ms = 0.0;
    f64 p99_ms = 0.0;
};

struct Memory {
    u64 process_private_bytes = 0; ///< committed: includes free space the heaps keep
    u64 heap_live_bytes = 0;       ///< allocated blocks of every process heap: what a leak grows
    u64 heap_committed_bytes = 0;  ///< pages behind those heaps; private - this = direct allocations (driver, layers)
    u64 vram_bytes = 0;
    u32 textures = 0;
    u32 buffers = 0;
    u32 pipelines = 0;
    u32 accel_structs = 0;
    u32 models_cached = 0;
    u32 textures_cached = 0;
};

struct Status {
    u64 id = 0;
    std::string phase;
    std::string from_scene;
    std::string to_scene;
    f32 progress = 0.0f;
    f32 cover = 0.0f;
    bool active = false;
    bool gameplay_blocked = false;
    u32 units_done = 0;
    u32 units_total = 0;
    std::string current;
    std::string error;
    f64 elapsed_ms = 0.0;
};

struct Event {
    u64 sequence = 0;
    u64 transition_id = 0;
    std::string kind;
    std::string scene;
    std::string error;
};

struct StatusParams {
    u64 after_sequence = 0;
    bool cancel = false;
};

struct Response {
    bool ok = true;
    Status status;
    std::vector<Event> events;
    std::map<std::string, PhaseFrames> frame_ms; ///< wait = true: by phase, "all" = every frame
    WorldStreamStats stats;
    Memory memory;
    u32 validation_errors = 0;
    bool validation_layer_active = false;
};

struct RefParam {
    std::string level;
    std::string entity;
};

struct PersistentParams {
    bool clear = false;
    std::string load_json;
    std::map<std::string, f64> progress;
    std::map<std::string, i64> add_items;
    std::map<std::string, f32> mixer;
    std::map<std::string, std::string> settings;
    std::map<std::string, RefParam> refs;
};

struct PersistentResponse {
    bool ok = true;
    std::string level;
    u64 revision = 0;
    glz::raw_json state;
    std::map<std::string, bool> refs_loaded; ///< reference resolves in the live level
};

constexpr glz::opts kLenient{.error_on_unknown_keys = false};

} // namespace world_stream_json

namespace {

using world_stream_json::Memory;
using world_stream_json::PhaseFrames;
using world_stream_json::Response;

[[nodiscard]] PhaseFrames summarize(std::vector<f64> ms) {
    if (ms.empty()) return {};
    std::ranges::sort(ms);
    const auto at = [&](f64 q) { return ms[(std::min)(ms.size() - 1, static_cast<usize>(q * static_cast<f64>(ms.size())))]; };
    return {.frames = static_cast<u32>(ms.size()), .max_ms = ms.back(), .p50_ms = at(0.5), .p99_ms = at(0.99)};
}

[[nodiscard]] Memory sample_memory(const EngineRuntime& runtime) {
    Memory m;
#ifdef _WIN32
    PROCESS_MEMORY_COUNTERS_EX pmc{};
    pmc.cb = sizeof(pmc);
    if (GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&pmc), sizeof(pmc))) {
        m.process_private_bytes = pmc.PrivateUsage;
    }
    std::vector<HANDLE> heaps(GetProcessHeaps(0, nullptr));
    heaps.resize((std::min)(heaps.size(), static_cast<usize>(GetProcessHeaps(static_cast<DWORD>(heaps.size()), heaps.data()))));
    for (HANDLE heap : heaps) {
        HEAP_SUMMARY summary{};
        summary.cb = sizeof(summary);
        if (!HeapSummary(heap, 0, &summary)) continue;
        m.heap_live_bytes += summary.cbAllocated;
        m.heap_committed_bytes += summary.cbCommitted;
    }
#endif
    if (const auto* dev = runtime.rhi_device()) {
        const rhi::RhiResourceStats s = dev->resource_stats();
        m.vram_bytes = s.vram_usage_bytes;
        m.textures = s.textures;
        m.buffers = s.buffers;
        m.pipelines = s.pipelines;
        m.accel_structs = s.accel_structs;
    }
    const StreamingStats cache = runtime.streaming_stats();
    m.models_cached = cache.resident_models;
    m.textures_cached = cache.resident_textures;
    return m;
}

[[nodiscard]] Result<std::string> respond(const EngineRuntime& runtime, u64 after_sequence,
                                          const std::map<std::string, std::vector<f64>>& frames) {
    const world_stream::TransitionStatus st = runtime.scene_transition();
    Response r;
    r.ok = st.phase != world_stream::TransitionPhase::Failed;
    r.status = {.id = st.id, .phase = std::string(to_string(st.phase)), .from_scene = st.from_scene,
                .to_scene = st.to_scene, .progress = st.progress, .cover = st.cover, .active = st.active,
                .gameplay_blocked = st.gameplay_blocked, .units_done = st.units_done, .units_total = st.units_total,
                .current = st.current, .error = st.error, .elapsed_ms = st.elapsed_ms};
    for (const auto& e : runtime.scene_transition_events(after_sequence)) {
        r.events.push_back({.sequence = e.sequence, .transition_id = e.transition_id,
                            .kind = std::string(to_string(e.kind)), .scene = e.scene, .error = e.error});
    }
    for (const auto& [phase, ms] : frames) r.frame_ms.emplace(phase, summarize(ms));
    r.stats = runtime.world_stream_stats();
    r.memory = sample_memory(runtime);
    if (const auto* dev = runtime.rhi_device()) {
        r.validation_errors = dev->validation_error_count();
        r.validation_layer_active = dev->validation_layer_active();
    }
    std::string out;
    if (glz::write_json(r, out)) return make_error(ErrorCode::ParseError, "Failed to serialize the transition response.");
    return out;
}

} // namespace

void EngineRuntime::Impl::register_world_stream_tools(ai_bridge::IMcpToolRegistry& registry, EngineRuntime& runtime) {
    using namespace world_stream_json;
    registry.register_tool(
        {.name = "world.transition",
         .description =
             "Item 236 replaces the active scene without stopping it: workers parse and decode the target, uploads are "
             "budgeted per frame, the swap happens behind a cover (fade = host loading screen, door = a PressureDoor "
             "shuts first, none = hard cut), and GPU objects of the old level are destroyed once the timeline semaphore "
             "passed their last use. anchor + carry keep entities (default: the primary camera) at the same pose "
             "relative to an entity both scenes contain (elevator car, airlock). wait = true runs steps and frames until "
             "it ends and reports frame times per phase and process / GPU memory (trace_path writes a Chrome trace); false returns at once.",
         .input_schema_json =
             R"({"type":"object","required":["scene_path"],"properties":{"scene_path":{"type":"string"},"cover":{"type":"string","enum":["fade","door","none"],"default":"fade"},"fade_s":{"type":"number","minimum":0,"default":0.35},"cover_after_load":{"type":"boolean","default":false},"door":{"type":"string"},"arrival_door":{"type":"string"},"anchor":{"type":"string"},"carry":{"type":"array","items":{"type":"string"}},"upload_budget_ms":{"type":"number","minimum":0,"default":2},"min_warm_frames":{"type":"integer","minimum":0,"default":3},"wait":{"type":"boolean","default":true},"max_frames":{"type":"integer","minimum":1,"maximum":36000,"default":7200},"settle_frames":{"type":"integer","minimum":0,"maximum":3600,"default":0},"trace_path":{"type":"string"}}})"},
        [this, &runtime](std::string_view params) -> Result<std::string> {
            TransitionParams p;
            if (glz::read<kLenient>(p, params)) {
                return make_error(ErrorCode::ParseError, "Failed to parse world.transition parameters.");
            }
            world_stream::TransitionDesc d{.scene_path = p.scene_path, .fade_s = p.fade_s,
                                           .cover_after_load = p.cover_after_load, .door = p.door,
                                           .arrival_door = p.arrival_door, .anchor = p.anchor, .carry = p.carry,
                                           .upload_budget_ms = p.upload_budget_ms, .min_warm_frames = p.min_warm_frames};
            if (p.cover == "door") d.cover = world_stream::CoverMode::Door;
            else if (p.cover == "none") d.cover = world_stream::CoverMode::None;
            else if (p.cover != "fade") return make_error(ErrorCode::InvalidArgument, "cover must be fade, door or none.", p.cover);
            const auto past = runtime.scene_transition_events();
            const u64 cursor = past.empty() ? 0u : past.back().sequence;
            if (auto id = runtime.begin_scene_transition(d); !id) return std::unexpected(id.error());
            std::map<std::string, std::vector<f64>> frames;
            if (p.wait) {
                struct Tracing { // an early error return must not leave the capture running
                    bool on;
                    explicit Tracing(bool enable) : on(enable) { if (on) profile::begin_capture(); }
                    ~Tracing() { if (on) (void)profile::end_capture(); }
                    [[nodiscard]] profile::Capture take() { on = false; return profile::end_capture(); }
                } tracing(!p.trace_path.empty());
                const u32 max_frames = std::clamp(p.max_frames, 1u, 36000u);
                const u32 settle = (std::min)(p.settle_frames, 3600u);
                u32 settled = 0;
                for (u32 i = 0; i < max_frames && settled <= settle; ++i) {
                    const auto t0 = std::chrono::steady_clock::now();
                    if (auto s = runtime.step_simulation(1, config.fixed_dt, active_settings.seed); !s) return std::unexpected(s.error());
                    if (auto f = runtime.render_frame(); !f) return std::unexpected(f.error());
                    const f64 ms = std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now() - t0).count();
                    const auto st = runtime.scene_transition();
                    // The frame belongs to the phase it worked on (the status after its update).
                    frames[settled == 0 ? std::string(to_string(st.phase)) : std::string("settle")].push_back(ms);
                    if (settled == 0) frames["all"].push_back(ms);
                    if (!st.active) ++settled;
                }
                if (tracing.on) {
                    std::ofstream file(detail::path_from_utf8(p.trace_path), std::ios::binary | std::ios::trunc);
                    file << profile::to_chrome_trace_json(tracing.take());
                    if (!file) return make_error(ErrorCode::IoError, "Cannot write the trace file.", p.trace_path);
                }
                if (runtime.scene_transition().active) {
                    return make_error(ErrorCode::Unknown, "world.transition did not finish within max_frames.");
                }
            }
            return respond(runtime, cursor, frames);
        });
    registry.register_tool(
        {.name = "world.transition_status",
         .description = "Item 236 progress, cover alpha, events (sequence > after_sequence), costs and process / GPU "
                        "memory of the current or last scene transition. cancel = true abandons it before the swap.",
         .input_schema_json =
             R"({"type":"object","properties":{"after_sequence":{"type":"integer","minimum":0,"default":0},"cancel":{"type":"boolean","default":false}}})"},
        [&runtime](std::string_view params) -> Result<std::string> {
            StatusParams p;
            if (!params.empty() && glz::read<kLenient>(p, params)) {
                return make_error(ErrorCode::ParseError, "Failed to parse world.transition_status parameters.");
            }
            if (p.cancel && !runtime.cancel_scene_transition()) {
                return make_error(ErrorCode::InvalidArgument, "No scene transition can be cancelled now.");
            }
            return respond(runtime, p.after_sequence, {});
        });
    registry.register_tool(
        {.name = "world.persistent",
         .description = "Item 236 reads and edits the persistent world, the data that survives scene transitions: "
                        "progress (numbers), add_items (inventory deltas), mixer (volumes 0..1, master drives the audio "
                        "engine), settings (strings), refs (entities of any level by GUID). load_json replaces the "
                        "state, clear empties it. Returns the state and which refs are live in the current level.",
         .input_schema_json =
             R"({"type":"object","properties":{"clear":{"type":"boolean","default":false},"load_json":{"type":"string"},"progress":{"type":"object","additionalProperties":{"type":"number"}},"add_items":{"type":"object","additionalProperties":{"type":"integer"}},"mixer":{"type":"object","additionalProperties":{"type":"number"}},"settings":{"type":"object","additionalProperties":{"type":"string"}},"refs":{"type":"object","additionalProperties":{"type":"object","required":["level","entity"],"properties":{"level":{"type":"string"},"entity":{"type":"string"}}}}}})"},
        [this, &runtime](std::string_view params) -> Result<std::string> {
            PersistentParams p;
            if (!params.empty() && glz::read<kLenient>(p, params)) {
                return make_error(ErrorCode::ParseError, "Failed to parse world.persistent parameters.");
            }
            // Edit a copy: a rejected value leaves the live state untouched.
            world_stream::PersistentWorld next = runtime.persistent_world();
            if (p.clear) next.clear();
            if (!p.load_json.empty()) {
                if (auto r = next.from_json(p.load_json); !r) return std::unexpected(r.error());
            }
            for (const auto& [k, v] : p.progress) if (auto r = next.set_progress(k, v); !r) return std::unexpected(r.error());
            for (const auto& [k, v] : p.add_items) if (auto r = next.add_item(k, v); !r) return std::unexpected(r.error());
            for (const auto& [k, v] : p.mixer) if (auto r = next.set_volume(k, v); !r) return std::unexpected(r.error());
            for (const auto& [k, v] : p.settings) if (auto r = next.set_setting(k, v); !r) return std::unexpected(r.error());
            for (const auto& [k, v] : p.refs) if (auto r = next.set_ref(k, v.level, v.entity); !r) return std::unexpected(r.error());
            runtime.persistent_world() = next;
            auto state = next.to_json();
            if (!state) return state;
            PersistentResponse r{.level = active_scene_path.empty() ? std::string() : level_id_of(active_scene_path),
                                 .revision = next.revision(), .state = std::move(*state), .refs_loaded = {}};
            for (const auto& [key, ref] : next.state().refs) {
                const auto guid = next.ref(key);
                r.refs_loaded[key] = guid && runtime.resolve_persistent_entity(*guid).has_value();
            }
            std::string out;
            if (glz::write_json(r, out)) return make_error(ErrorCode::ParseError, "Failed to serialize world.persistent.");
            return out;
        });
}

} // namespace yr::runtime
