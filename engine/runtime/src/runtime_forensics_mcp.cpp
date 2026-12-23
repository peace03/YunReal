// Item 205 (Phase D1-c): MCP forensics.status / forensics.scan / forensics.timeline / forensics.break.

#include "runtime_forensics_state.hpp"

#include <glaze/glaze.hpp>

#include <algorithm>
#include <format>

namespace yr::runtime {


namespace forensics_json {

constexpr glz::opts kLenient{.error_on_unknown_keys = false};

struct Destructible {
    std::string entity;
    std::string fracture;
    u32 pieces = 0;
    bool prefractured = false;
    bool broken = false;
    u32 shards_alive = 0;
    f64 fracture_ms = 0.0;
    f64 break_ms = 0.0;
    f32 source_volume = 0.0f;
    f32 pieces_volume = 0.0f;
    u32 plane_trims = 0;
    u32 triangles = 0;
};

struct Timeline {
    bool enabled = false;
    std::string mode;
    bool scrubbing = false;
    f32 sample_time = 0.0f;
    u32 keyframes = 0;
    u32 capacity = 0;
    u32 tracks = 0;
    u32 joints = 0;
    u64 bytes = 0;
    f32 first_time = 0.0f;
    f32 last_time = 0.0f;
    f64 scrub_us = 0.0;
    f64 scrub_us_max = 0.0;
    f64 record_us = 0.0;
    u64 scrub_frames = 0;
    std::string state_hash; ///< pose hash at sample_time (scrubbing) or last_time
    std::vector<std::string> hashes; ///< forensics.timeline hash_times
};

struct Status {
    bool active = false;
    bool renderer_ready = false;
    bool renderer_failed = false;
    std::string error;
    f64 atlas_ms = 0.0;
    f64 init_ms = 0.0;
    bool scan = false;
    u32 scan_targets = 0;
    u32 scannables_revealed = 0;
    u32 holograms = 0;
    u32 line_segments = 0;
    u32 glyphs = 0;
    u32 overlay_quads = 0;
    Timeline timeline;
    std::vector<Destructible> destructibles;
    u32 shards_drawn = 0;
    f64 debris_ms = 0.0;
    f64 debris_ms_max = 0.0;
    f64 last_break_ms = 0.0; ///< forensics.break only
};

struct ScanParams {
    std::optional<bool> active;
    std::optional<bool> restart;
    std::optional<bool> origin_camera;
    std::optional<std::array<f32, 3>> origin;
    std::optional<f32> wave_speed_mps;
    std::optional<f32> range_m;
    std::optional<f32> outline_px;
    std::optional<bool> xray;
    std::optional<std::string> mask;
};

struct TimelineParams {
    std::optional<bool> enabled;
    std::optional<std::string> mode;
    std::optional<f32> time_s;
    std::optional<f32> record_hz;
    std::optional<f32> duration_s;
    std::optional<std::vector<f32>> hash_times; ///< relative to the first keyframe
};

struct BreakParams {
    std::string entity;
    std::optional<std::array<f32, 3>> impact;    ///< world point (default: Destructible.impact_point)
    std::optional<std::array<f32, 3>> direction; ///< push direction (default: -Z of the entity)
    std::optional<std::string> fracture;         ///< prefracture | runtime
    std::optional<bool> reset;                   ///< true: whole again (shards removed)
    std::optional<bool> defer;                   ///< true: break inside the next frame (hitch measurement)
};

[[nodiscard]] std::string label(const flecs::world& w, u64 id) {
    const flecs::entity e(w, id);
    if (!e.is_alive()) return {};
    const char* n = e.name().c_str();
    return (n != nullptr && n[0] != '\0') ? std::string(n) : "#" + std::to_string(id);
}

} // namespace forensics_json

Result<std::string> EngineRuntime::Impl::forensics_status_with(const std::vector<f32>& hash_times, f64 last_break_ms) {
    auto& im = *this;
    forensics_json::Status st;
    st.last_break_ms = last_break_ms;
#ifdef YR_RUNTIME_HAS_PHASE3
    flecs::world& w = im.world.raw();
    w.each([&](const ecs::ForensicScannable& s) { st.scannables_revealed += s.revealed ? 1u : 0u; });
    w.each([&](const ecs::ForensicTimeline& t) {
        if (st.timeline.mode.empty() && t.enabled) {
            st.timeline.enabled = true;
            st.timeline.mode = t.mode;
        }
    });
    if (im.forensics) {
        const auto& fr = *im.forensics;
        st.active = true;
        st.renderer_ready = fr.renderer->initialized();
        st.renderer_failed = fr.renderer_failed;
        st.error = fr.error;
        st.atlas_ms = fr.atlas_ms;
        st.init_ms = fr.init_ms;
        st.scan = fr.pass_stats.scan;
        st.scan_targets = fr.pass_stats.scan_targets;
        st.holograms = fr.pass_stats.holograms;
        st.line_segments = fr.pass_stats.line_segments;
        st.glyphs = fr.pass_stats.glyphs;
        st.overlay_quads = fr.pass_stats.overlay_quads;
        auto& tl = st.timeline;
        const forensics::PoseCacheStats cs = fr.cache.stats();
        tl.scrubbing = fr.scrubbing;
        tl.sample_time = fr.sample_time;
        tl.keyframes = cs.keyframes;
        tl.capacity = cs.capacity;
        tl.tracks = cs.tracks;
        tl.joints = cs.joints;
        tl.bytes = cs.bytes;
        tl.first_time = cs.first_time;
        tl.last_time = cs.last_time;
        tl.scrub_us = fr.scrub_us;
        tl.scrub_us_max = fr.scrub_us_max;
        tl.record_us = fr.record_us;
        tl.scrub_frames = fr.scrub_frames;
        if (!fr.cache.empty()) {
            tl.state_hash = std::format("{:016x}", fr.cache.state_hash(fr.scrubbing ? fr.sample_time : cs.last_time));
            for (const f32 t : hash_times) {
                const f32 abs_t = std::clamp(cs.first_time + t, cs.first_time, cs.last_time);
                tl.hashes.push_back(std::format("{:016x}", fr.cache.state_hash(abs_t)));
            }
        }
        for (const auto& [id, d] : fr.destructs) {
            const flecs::entity e(w, id);
            const auto* dc = e.is_alive() ? e.try_get<ecs::Destructible>() : nullptr;
            forensics_json::Destructible o{.entity = forensics_json::label(w, id),
                                           .fracture = dc ? dc->fracture : std::string(),
                                           .prefractured = d.fracture.has_value(),
                                           .broken = d.broken,
                                           .shards_alive = static_cast<u32>(d.shards.size()),
                                           .fracture_ms = d.fracture_ms,
                                           .break_ms = d.break_ms};
            if (d.fracture) {
                o.pieces = static_cast<u32>(d.fracture->pieces.size());
                o.source_volume = d.fracture->source_volume;
                o.pieces_volume = d.fracture->pieces_volume;
                o.plane_trims = d.fracture->plane_trims;
                o.triangles = static_cast<u32>(d.fracture->indices.size() / 3u);
            }
            st.destructibles.push_back(std::move(o));
        }
        std::ranges::sort(st.destructibles, {}, &forensics_json::Destructible::entity);
        st.shards_drawn = fr.shards_drawn;
        st.debris_ms = fr.debris_ms;
        st.debris_ms_max = fr.debris_ms_max;
    }
#else
    (void)im;
    (void)hash_times;
#endif
    std::string out;
    if (glz::write_json(st, out)) return make_error(ErrorCode::ParseError, "Failed to serialize forensics.status.");
    return out;
}

Result<std::string> EngineRuntime::Impl::forensics_status_json(std::string_view) { return forensics_status_with({}, 0.0); }

Result<std::string> EngineRuntime::Impl::forensics_scan_json(std::string_view params) {
    forensics_json::ScanParams p;
    if (!params.empty() && glz::read<forensics_json::kLenient>(p, params)) {
        return make_error(ErrorCode::ParseError, "Failed to parse forensics.scan parameters.");
    }
    if (p.mask && *p.mask != "id" && *p.mask != "jittered") {
        return make_error(ErrorCode::InvalidArgument, "mask must be id | jittered.");
    }
    flecs::world& w = world.raw();
    u32 n = 0;
    w.each([&](ecs::ForensicScan& s) {
        const bool starting = p.active && *p.active && !s.active;
        if (p.active) s.active = *p.active;
        if (p.origin_camera) s.origin_camera = *p.origin_camera;
        if (p.origin) s.origin = *p.origin;
        if (p.wave_speed_mps) s.wave_speed_mps = (std::max)(*p.wave_speed_mps, 0.0f);
        if (p.range_m) s.range_m = (std::max)(*p.range_m, 0.0f);
        if (p.outline_px) s.outline_px = std::clamp(*p.outline_px, 1.0f, 8.0f);
        if (p.xray) s.xray = *p.xray;
        if (p.mask) s.mask = *p.mask;
        if (starting || (p.restart && *p.restart)) s.wave_time_s = 0.0f;
        ++n;
    });
    if (n == 0) return make_error(ErrorCode::NotFound, "No ForensicScan entity.");
    if ((p.restart && *p.restart) || (p.active && !*p.active)) {
        w.each([](ecs::ForensicScannable& s) { s.revealed = false; });
    }
    return forensics_status_json({});
}

Result<std::string> EngineRuntime::Impl::forensics_timeline_json(std::string_view params) {
    forensics_json::TimelineParams p;
    if (!params.empty() && glz::read<forensics_json::kLenient>(p, params)) {
        return make_error(ErrorCode::ParseError, "Failed to parse forensics.timeline parameters.");
    }
    if (p.mode && *p.mode != "record" && *p.mode != "scrub") {
        return make_error(ErrorCode::InvalidArgument, "mode must be record | scrub.");
    }
    u32 n = 0;
    world.raw().each([&](ecs::ForensicTimeline& t) {
        if (p.enabled) t.enabled = *p.enabled;
        if (p.mode) t.mode = *p.mode;
        if (p.time_s) t.time_s = (std::max)(*p.time_s, 0.0f);
        if (p.record_hz) t.record_hz = std::clamp(*p.record_hz, 1.0f, 240.0f);
        if (p.duration_s) t.duration_s = std::clamp(*p.duration_s, 0.5f, 600.0f);
        ++n;
    });
    if (n == 0) return make_error(ErrorCode::NotFound, "No ForensicTimeline entity.");
#ifdef YR_RUNTIME_HAS_PHASE3
    // Steps before the next render already hold (begin_forensics_frame re-evaluates every frame).
    if (forensics && p.mode) forensics->scrubbing = *p.mode == "scrub" && !forensics->cache.empty();
#endif
    return forensics_status_with(p.hash_times.value_or(std::vector<f32>{}), 0.0);
}

Result<std::string> EngineRuntime::Impl::forensics_break_json(std::string_view params) {
    forensics_json::BreakParams p;
    if (params.empty() || glz::read<forensics_json::kLenient>(p, params)) {
        return make_error(ErrorCode::ParseError, "Failed to parse forensics.break parameters.");
    }
    if (p.fracture && *p.fracture != "prefracture" && *p.fracture != "runtime") {
        return make_error(ErrorCode::InvalidArgument, "fracture must be prefracture | runtime.");
    }
#ifdef YR_RUNTIME_HAS_PHASE3
    flecs::world& w = world.raw();
    flecs::entity target;
    w.each([&](flecs::entity e, ecs::Destructible&) {
        if (!target.is_valid() && (p.entity.empty() || forensics_json::label(w, e.id()) == p.entity)) target = e;
    });
    if (!target.is_valid()) return make_error(ErrorCode::NotFound, "No Destructible entity.", p.entity);
    if (!forensics) return make_error(ErrorCode::InvalidArgument, "Forensics state not created yet (render a frame).");
    auto& dc = target.get_mut<ecs::Destructible>();
    const auto it = forensics->destructs.find(target.id());
    if (it == forensics->destructs.end() || it->second.signature.empty()) {
        return make_error(ErrorCode::InvalidArgument, "Destructible not prepared yet (render a frame).", p.entity);
    }
    ForensicsRuntime::Destruct& d = it->second;
    if (p.reset && *p.reset) {
        dc.broken = false; // update_forensic_debris removes the shards and shows the mesh
        return forensics_status_with({}, 0.0);
    }
    if (p.fracture && *p.fracture != dc.fracture) {
        dc.fracture = *p.fracture;
        if (!d.broken) {
            forensics->retire(d);
            d.fracture.reset(); // runtime: fractured inside the break; prefracture: next frame
        }
    }
    if (d.broken) return make_error(ErrorCode::InvalidArgument, "Destructible already broken (reset first).", p.entity);
    if (p.defer && *p.defer) {
        dc.broken = true; // update_forensic_debris breaks it in the next rendered frame
        return forensics_status_with({}, 0.0);
    }
    const auto to_v = [](const std::optional<std::array<f32, 3>>& a) -> std::optional<Vec3> {
        return a ? std::optional<Vec3>(Vec3((*a)[0], (*a)[1], (*a)[2])) : std::nullopt;
    };
    if (auto r = forensic_shatter(target, dc, target.get<ecs::Transform>(), to_v(p.impact),
                                           to_v(p.direction));
        !r) {
        return std::unexpected(r.error());
    }
    dc.broken = true;
    return forensics_status_with({}, d.break_ms);
#else
    return make_error(ErrorCode::InvalidArgument, "Forensics need the Phase 3 runtime.");
#endif
}

void EngineRuntime::Impl::bind_forensics_hooks(ai_bridge::McpEngineHooks& hooks) {
    hooks.forensics_status = [this](std::string_view params) { return forensics_status_json(params); };
    hooks.forensics_scan = [this](std::string_view params) { return forensics_scan_json(params); };
    hooks.forensics_timeline = [this](std::string_view params) { return forensics_timeline_json(params); };
    hooks.forensics_break = [this](std::string_view params) { return forensics_break_json(params); };
}

} // namespace yr::runtime
