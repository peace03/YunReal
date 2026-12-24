// Item 205 (Phase D1-c): runtime glue of the forensics module (yr_forensics). Per rendered frame:
// the ForensicTimeline records a keyframe (character palettes via update_characters, dynamic rigid
// bodies here, debris shards in runtime_forensics_debris.cpp) or, while scrubbing, poses those from
// the keyframe cache for this render only (restored by end_forensics_frame; the simulation steps as
// paused, see step_simulation). After the PostFX registration the scan / hologram / overlay passes
// are added on final_ldr. A scene without forensic components never creates the state object, a
// pass or a GPU resource.

#include "runtime_character_state.hpp"
#include "runtime_forensics_state.hpp"

#include "yunreal/ecs/transform_math.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <fstream>

namespace yr::runtime {

#ifdef YR_RUNTIME_HAS_PHASE3

namespace {

using Clock = std::chrono::steady_clock;

[[nodiscard]] f64 us_since(Clock::time_point t0) {
    return std::chrono::duration<f64, std::micro>(Clock::now() - t0).count();
}

[[nodiscard]] std::array<f32, 16> to_arr(const Mat4& m) {
    std::array<f32, 16> a{};
    std::memcpy(a.data(), &m, sizeof(a));
    return a;
}

[[nodiscard]] std::array<f32, 3> category_color(const ecs::ForensicScannable& s) {
    if (s.color[0] + s.color[1] + s.color[2] > 0.0f) return s.color;
    if (s.category == "evidence") return {1.0f, 0.78f, 0.25f};
    if (s.category == "hazard") return {1.0f, 0.32f, 0.22f};
    if (s.category == "person") return {0.6f, 1.0f, 0.45f};
    return {0.35f, 0.9f, 1.0f};
}

} // namespace

void EngineRuntime::Impl::ForensicsRuntimeDeleter::operator()(ForensicsRuntime* p) const noexcept { delete p; }

void EngineRuntime::Impl::release_forensics() {
    if (!forensics) return;
    // Shard bodies belong to the physics world: destroy them while it is alive (a re-created world
    // already dropped them, handles of a dead world are ignored by destroy_body).
    if (physics_initialized) {
        for (auto& [id, d] : forensics->destructs) {
            for (auto& s : d.shards) physics_world.destroy_body(s.body);
        }
    }
    forensics.reset();
}

void EngineRuntime::Impl::release_level_forensics() {
    if (!forensics) return;
    std::unique_ptr<ForensicsRuntime, ForensicsRuntimeDeleter> next(new ForensicsRuntime());
    next->device = forensics->device;
    // Compiled shaders, pipelines and the font atlas do not depend on the level (0.5 s to rebuild).
    std::swap(next->renderer, forensics->renderer);
    next->renderer_failed = forensics->renderer_failed;
    next->error = forensics->error;
    next->atlas_ms = forensics->atlas_ms;
    next->init_ms = forensics->init_ms;
    release_forensics();
    forensics = std::move(next); // begin_forensics_frame drops it when the new level has nothing forensic
}

bool EngineRuntime::Impl::forensic_draws_possible() const {
    const flecs::world& w = world.raw();
    return w.count<ecs::ForensicScan>() + w.count<ecs::ForensicScannable>() + w.count<ecs::ForensicOverlay>() +
               w.count<ecs::ForensicHologram>() > 0;
}

/// Font atlas + shader compile + 6 pipelines: seconds of work. The loading paths (prewarm_frames,
/// step_world_stream_swap) call it ahead of time; the first drawing frame is only the fallback.
bool EngineRuntime::Impl::ensure_forensic_renderer() {
    if (!device) return false;
    if (!forensics) {
        forensics.reset(new ForensicsRuntime());
        forensics->device = device.get();
    }
    ForensicsRuntime& fr = *forensics;
    if (fr.renderer_failed) return false;
    if (fr.renderer->initialized()) return true;
    const auto t0 = Clock::now();
    if (auto atlas = detail::terminal_font_atlas({})) fr.atlas = **atlas; // system font, as diegetic screens
    if (fr.atlas.width == 0) spdlog::warn("Forensic overlay: no monospace font, labels without text.");
    fr.atlas_ms = std::chrono::duration<f64, std::milli>(Clock::now() - t0).count();
    if (auto r = fr.renderer->initialize(*device, fr.atlas); !r) {
        fr.renderer_failed = true;
        fr.error = describe(r.error());
        spdlog::warn("Forensic passes disabled for this scene: {}", fr.error);
        return false;
    }
    fr.init_ms = std::chrono::duration<f64, std::milli>(Clock::now() - t0).count();
    spdlog::info("Forensic renderer ready: {:.0f} ms (font atlas {:.0f} ms)", fr.init_ms, fr.atlas_ms);
    return true;
}

bool EngineRuntime::Impl::forensic_scrubbing() const noexcept { return forensics && forensics->scrubbing; }

void EngineRuntime::Impl::begin_forensics_frame() {
    flecs::world& w = world.raw();
    const bool any = w.count<ecs::ForensicScan>() + w.count<ecs::ForensicScannable>() + w.count<ecs::ForensicOverlay>() +
                         w.count<ecs::ForensicHologram>() + w.count<ecs::ForensicTimeline>() + w.count<ecs::Destructible>() >
                     0;
    if (!any) {
        if (forensics) release_forensics(); // scene changed: nothing forensic left
        return;
    }
    if (!device) return;
    if (!forensics) {
        forensics.reset(new ForensicsRuntime());
        forensics->device = device.get();
    }
    ForensicsRuntime& fr = *forensics;
    ++fr.frame;
    fr.key_open = false;
    fr.scrubbing = false;
    fr.scrub_us = 0.0;
    fr.record_us = 0.0;
    fr.overrides.clear();
    // Scan wave clock: the unscaled clock (advances on every step, paused or scrubbing too).
    const f32 adapt_dt = fr.last_adapt_time < 0.0f ? 0.0f : (std::max)(0.0f, adapt_time_seconds - fr.last_adapt_time);
    fr.last_adapt_time = adapt_time_seconds;
    if (adapt_dt > 0.0f) {
        w.each([&](ecs::ForensicScan& s) {
            if (s.active) s.wave_time_s += adapt_dt;
        });
    }
    std::optional<ecs::ForensicTimeline> tl;
    w.each([&](const ecs::ForensicTimeline& t) {
        if (!tl && t.enabled) tl = t;
    });
    fr.has_timeline = tl.has_value();
    if (!tl) return;
    if (tl->record_hz != fr.cfg_hz || tl->duration_s != fr.cfg_duration) {
        fr.cache.reset({.record_hz = tl->record_hz, .duration_s = tl->duration_s});
        fr.cfg_hz = tl->record_hz;
        fr.cfg_duration = tl->duration_s;
    }
    const auto t0 = Clock::now();
    if (tl->mode == "scrub" && !fr.cache.empty()) {
        fr.scrubbing = true;
        const forensics::PoseCacheStats st = fr.cache.stats();
        fr.sample_time = std::clamp(st.first_time + (std::max)(tl->time_s, 0.0f), st.first_time, st.last_time);
        // Dynamic rigid bodies: posed from the cache for this render, restored by end_forensics_frame.
        for (u32 t = 0; t < fr.cache.track_count(); ++t) {
            const u64 id = fr.cache.track_id(t);
            if ((id & 0x8000000000000000ull) != 0u || fr.cache.track_joints(t) != 0u) continue;
            const flecs::entity e(w, id);
            if (!e.is_alive() || !e.has<ecs::Transform>() || e.has<ecs::SkinnedCharacter>()) continue;
            Mat4 m(1.0f);
            if (!fr.cache.sample(t, fr.sample_time, m, {})) continue;
            const ecs::Transform live = e.get<ecs::Transform>();
            const forensics::PoseKey k = forensics::pose_key_from_matrix(m);
            ecs::Transform posed = live;
            posed.position = {k.translation.x, k.translation.y, k.translation.z};
            posed.rotation_euler_deg = ecs::quat_to_euler_yxz_deg(k.rotation);
            e.set<ecs::Transform>(posed);
            fr.overrides.push_back({.entity = id, .live = live});
        }
        fr.scrub_us += us_since(t0);
        ++fr.scrub_frames;
        return;
    }
    fr.key_open = fr.cache.begin_key(sim_time_seconds);
    if (fr.key_open) {
        // Root dynamic bodies (props knocked over during the incident); characters record their
        // palette in update_characters, shards in update_forensic_debris.
        w.each([&](flecs::entity e, const ecs::RigidBody& rb, const ecs::Transform& tr) {
            if (rb.motion_type != "dynamic" || e.parent().is_valid()) return;
            fr.cache.record(fr.cache.track(e.id(), 0u), ecs::world_matrix(e, tr));
        });
    }
    fr.record_us += us_since(t0);
}

void EngineRuntime::Impl::end_forensics_frame() {
    if (!forensics) return;
    if (forensics->scrubbing) forensics->scrub_us_max = (std::max)(forensics->scrub_us_max, forensics->scrub_us);
    if (forensics->overrides.empty()) return;
    flecs::world& w = world.raw();
    for (const auto& o : forensics->overrides) {
        const flecs::entity e(w, o.entity);
        if (e.is_alive() && e.has<ecs::Transform>()) e.set<ecs::Transform>(o.live);
    }
    forensics->overrides.clear();
}

bool EngineRuntime::Impl::forensic_character_pose(u64 entity, u32 joints, Mat4& model, std::vector<Mat4>& palette) {
    if (!forensics || !forensics->scrubbing) return false;
    ForensicsRuntime& fr = *forensics;
    const i32 t = fr.cache.find_track(entity);
    if (t < 0 || fr.cache.track_joints(static_cast<u32>(t)) != joints) return false;
    const auto t0 = Clock::now();
    palette.resize(joints);
    const bool ok = fr.cache.sample(static_cast<u32>(t), fr.sample_time, model, palette);
    fr.scrub_us += us_since(t0);
    return ok;
}

void EngineRuntime::Impl::forensic_record_character(u64 entity, const Mat4& model, std::span<const Mat4> palette) {
    if (!forensics || !forensics->key_open) return;
    const auto t0 = Clock::now();
    ForensicsRuntime& fr = *forensics;
    fr.cache.record(fr.cache.track(entity, static_cast<u32>(palette.size())), model, palette);
    fr.record_us += us_since(t0);
}

Result<void> EngineRuntime::Impl::register_forensic_passes(render::RenderGraph& graph, const render::PbrCameraData& camera) {
    if (!forensics || !device) return {};
    ForensicsRuntime& fr = *forensics;
    fr.pass_stats = {};
    flecs::world& w = world.raw();
    forensics::ForensicFrame frame{.camera = camera, .time_s = adapt_time_seconds};
    frame.camera.width = render_width;
    frame.camera.height = render_height;

    // Scan: first enabled ForensicScan; targets are revealed once the wave passed their centre.
    std::optional<ecs::ForensicScan> scan;
    w.each([&](const ecs::ForensicScan& s) {
        if (!scan && s.active) scan = s;
    });
    const auto mesh_ranges = [&](const std::string& key, const Mat4& world_m, const auto& sink) {
        auto model = get_or_upload_model(key);
        if (!model) return;
        for (const CachedModelInstance& inst : (*model)->instances) {
            const CachedGpuMesh& m = (*model)->meshes[inst.mesh_index];
            if (!m.vb.is_valid() || !m.ib.is_valid()) continue;
            Mat4 node(1.0f);
            std::memcpy(&node, inst.world.data(), sizeof(node));
            sink(forensics::ForensicMesh{.vertex_buffer = m.vb, .index_buffer = m.ib, .first_index = 0,
                                         .index_count = static_cast<u32>(m.cpu_mesh.indices.size()),
                                         .model = to_arr(world_m * node)});
        }
    };
    if (scan) {
        frame.scan_active = true;
        auto& sf = frame.scan;
        const Vec3 origin = scan->origin_camera ? Vec3(camera.position[0], camera.position[1], camera.position[2])
                                                : Vec3(scan->origin[0], scan->origin[1], scan->origin[2]);
        sf.origin = {origin.x, origin.y, origin.z};
        sf.wave_radius_m = scan->wave_speed_mps > 0.0f ? scan->wave_time_s * scan->wave_speed_mps : -1.0f;
        sf.range_m = scan->range_m;
        sf.outline_px = std::clamp(scan->outline_px, 1.0f, 8.0f);
        sf.xray = scan->xray;
        sf.jittered_mask = scan->mask == "jittered";
        sf.time_s = scan->wave_time_s;
        if (sf.wave_radius_m > scan->range_m + sf.wave_width_m * 6.0f) sf.wave_radius_m = -1.0f; // ring left the range
        u32 next_id = 1;
        w.each([&](flecs::entity e, ecs::ForensicScannable& s, const ecs::Transform& tr) {
            if (!s.enabled || next_id > 255u) return;
            const Mat4 m = ecs::world_matrix(e, tr);
            const f32 dist = glm::length(Vec3(m[3]) - origin);
            // Item 208: only inside the scan range (the wave keeps growing; narrative clues fire on reveal).
            if (!s.revealed && dist <= scan->range_m &&
                (scan->wave_speed_mps <= 0.0f || dist <= scan->wave_time_s * scan->wave_speed_mps)) {
                s.revealed = true;
            }
            if (!s.revealed || dist > scan->range_m) return;
            const u32 id = next_id++;
            sf.styles[id] = {.color = category_color(s), .revealed = 1.0f};
            const auto add = [&](const forensics::ForensicMesh& mesh) { sf.targets.push_back({.mesh = mesh, .id = id}); };
            if (const auto* mr = e.try_get<ecs::MeshRenderer>(); mr != nullptr && mr->visible) {
                mesh_ranges(mr->mesh, m, add);
            } else if (characters && e.has<ecs::SkinnedCharacter>()) { // persons: their skinned vertices
                const auto it = characters->instances.find(e.id());
                if (it != characters->instances.end() && it->second.has_prev) {
                    const render::CharacterSkinView v = characters->skinning.view(it->second.skin);
                    const auto as = characters->assets.find(it->second.key);
                    add({.vertex_buffer = v.vertex_buffer, .index_buffer = v.index_buffer, .first_index = 0,
                         .index_count = as != characters->assets.end() ? as->second.lod[0][1] : v.index_count,
                         .model = it->second.prev_model});
                }
            }
        });
    }
    w.each([&](flecs::entity e, const ecs::ForensicHologram& h, const ecs::Transform& tr) {
        if (!h.enabled || h.mesh.empty()) return;
        frame.holo_prepass = frame.holo_prepass && h.prepass;
        mesh_ranges(h.mesh, ecs::world_matrix(e, tr), [&](const forensics::ForensicMesh& mesh) {
            frame.holograms.push_back({.mesh = mesh, .color = h.color, .intensity = h.intensity,
                                       .fresnel_power = h.fresnel_power, .scanline_density = h.scanline_density,
                                       .flicker = h.flicker});
        });
    });
    w.each([&](flecs::entity e, const ecs::ForensicOverlay& o, const ecs::Transform& tr) {
        if (!o.enabled) return;
        const Vec3 p = Vec3(ecs::world_matrix(e, tr)[3]) + Vec3(o.anchor_offset[0], o.anchor_offset[1], o.anchor_offset[2]);
        if (!o.text.empty() || !o.detail.empty()) {
            frame.labels.push_back({.anchor = {p.x, p.y, p.z}, .text = o.text, .detail = o.detail, .color = o.color});
        }
        if (o.trajectory.size() >= 2u) frame.lines.push_back({.points = o.trajectory, .color = o.color, .width_px = o.line_width_px});
    });
    if (!(frame.scan_active && !frame.scan.targets.empty()) && frame.holograms.empty() && frame.lines.empty() &&
        frame.labels.empty()) {
        return {};
    }
    if (!ensure_forensic_renderer()) return {};
    auto st = fr.renderer->register_with_rdg(graph, frame);
    if (!st) return std::unexpected(st.error());
    fr.pass_stats = *st;
    return {};
}

#else

void EngineRuntime::Impl::ForensicsRuntimeDeleter::operator()(ForensicsRuntime*) const noexcept {}
struct EngineRuntime::Impl::ForensicsRuntime {};
void EngineRuntime::Impl::release_forensics() {}
void EngineRuntime::Impl::release_level_forensics() {}
bool EngineRuntime::Impl::forensic_draws_possible() const { return false; }
bool EngineRuntime::Impl::ensure_forensic_renderer() { return false; }
bool EngineRuntime::Impl::forensic_scrubbing() const noexcept { return false; }
void EngineRuntime::Impl::begin_forensics_frame() {}
void EngineRuntime::Impl::end_forensics_frame() {}
bool EngineRuntime::Impl::forensic_character_pose(u64, u32, Mat4&, std::vector<Mat4>&) { return false; }
void EngineRuntime::Impl::forensic_record_character(u64, const Mat4&, std::span<const Mat4>) {}
Result<void> EngineRuntime::Impl::register_forensic_passes(render::RenderGraph&, const render::PbrCameraData&) { return {}; }
Result<void> EngineRuntime::Impl::update_forensic_debris(std::vector<render::PbrDrawItem>&) { return {}; }
Result<void> EngineRuntime::Impl::forensic_fracture(flecs::entity, const ecs::Destructible&, const ecs::Transform&) { return {}; }
Result<f64> EngineRuntime::Impl::forensic_shatter(flecs::entity, ecs::Destructible&, const ecs::Transform&, std::optional<Vec3>,
                                                  std::optional<Vec3>) {
    return 0.0;
}

#endif

} // namespace yr::runtime
