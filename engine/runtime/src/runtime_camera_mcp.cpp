// Item 208 (Phase D1-d): MCP camera.status / .director / .telemetry.

#include "runtime_narrative_json.hpp"

#include <fstream>

namespace yr::runtime {

using namespace narrative_mcp;

Result<std::string> EngineRuntime::Impl::camera_status_json(std::string_view) {
    narrative_json::CameraStatus st;
    if (!narrative) return write(st);
    std::vector<u64> ids;
    for (const auto& [id, c] : narrative->cameras) ids.push_back(id);
    std::ranges::sort(ids);
    for (u64 id : ids) {
        const NarrativeRuntime::Camera& c = narrative->cameras.at(id);
        const narrative::DirectorState& ds = c.mode == "fsm" ? c.fsm.helper : c.stack;
        narrative_json::Camera out;
        const flecs::entity e(world.raw(), id);
        out.entity = e.is_alive() ? e.name().c_str() : std::to_string(id);
        out.mode = c.mode;
        if (c.mode == "fsm") {
            out.active = std::string(narrative::shot_kind_name(c.fsm.state));
        } else {
            const auto* top = narrative::director_top(c.stack);
            out.active = std::string(narrative::shot_kind_name(top != nullptr ? top->kind : narrative::ShotKind::Explore));
        }
        for (const auto& r : c.stack.stack) {
            out.stack.push_back({.id = r.id, .kind = std::string(narrative::shot_kind_name(r.kind)), .priority = r.priority});
        }
        out.position = {c.pose.position.x, c.pose.position.y, c.pose.position.z};
        out.yaw_deg = c.pose.yaw_deg;
        out.pitch_deg = c.pose.pitch_deg;
        out.fov_deg = c.pose.fov_deg;
        out.arm = ds.arm;
        const narrative::DirectorStats& s = ds.stats;
        out.stats = {.frames = s.frames, .penetration_frames = s.penetration_frames, .arm_hits = s.arm_hits,
                     .occluded_frames = s.occluded_frames, .transitions = s.transitions, .cuts = s.cuts,
                     .pops = s.pops, .max_step_m = s.max_step_m, .max_step_deg = s.max_step_deg,
                     .cpu_ms_last = s.cpu_ms_last, .cpu_ms_max = s.cpu_ms_max};
        st.cameras.push_back(std::move(out));
    }
    st.active = !st.cameras.empty();
    return write(st);
}

Result<std::string> EngineRuntime::Impl::camera_director_json(std::string_view params) {
    auto p = parse<narrative_json::DirectorParams>(params, "camera.director");
    if (!p) return std::unexpected(p.error());
    if (!finite_or_empty(p->position) || !finite_or_empty(p->look_at) || !std::isfinite(p->fov_deg) ||
        (p->probe_radius && !std::isfinite(*p->probe_radius)) || (p->blend_s && !std::isfinite(*p->blend_s))) {
        return make_error(ErrorCode::InvalidArgument, "camera.director: non-finite number");
    }
    std::optional<narrative::ShotKind> push_kind;
    if (!p->push.empty()) {
        push_kind = narrative::parse_shot_kind(p->push);
        if (!push_kind) return make_error(ErrorCode::InvalidArgument, "camera.director: unknown shot", p->push);
    }
    flecs::world& w = world.raw();
    u32 pushed = 0;
    bool any = false;
    w.each([&](flecs::entity e, ecs::CameraDirector& cd) {
        if (!p->entity.empty() && p->entity != e.name().c_str()) return;
        any = true;
        if (p->enabled) cd.enabled = *p->enabled;
        if (!p->mode.empty()) cd.mode = p->mode == "fsm" ? "fsm" : "stack";
        if (p->target) cd.target = *p->target;
        if (p->partner) cd.partner = *p->partner;
        if (p->focus) cd.focus = *p->focus;
        if (p->probe_radius) cd.probe_radius = std::clamp(*p->probe_radius, 0.0f, 2.0f);
        if (p->blend_s) cd.blend_s = std::clamp(*p->blend_s, 0.0f, 10.0f);
        if (!narrative) narrative.reset(new NarrativeRuntime());
        auto& c = narrative->cameras[e.id()];
        c.seen = narrative->frame;
        if (p->reset_stats) {
            c.stack.stats = {};
            c.fsm.helper.stats = {};
        }
        if (p->clear) {
            c.stack.stack.clear();
            c.base_request = 0;
            c.base_kind = "explore";
            c.shot_requests.clear();
        }
        if (p->pop != 0) (void)narrative::director_pop(c.stack, p->pop);
        if (!p->pop_kind.empty()) {
            if (const auto k = narrative::parse_shot_kind(p->pop_kind)) {
                std::erase_if(c.stack.stack, [&](const narrative::CameraRequest& r) { return r.kind == *k; });
            }
        }
        if (push_kind) {
            narrative::CameraPose authored{.fov_deg = std::clamp(p->fov_deg, 5.0f, 150.0f)};
            if (const flecs::entity se = p->shot_entity.empty() ? flecs::entity{} : w.lookup(p->shot_entity.c_str());
                se.is_valid() && se.has<ecs::Transform>()) {
                const ecs::Transform& tr = se.get<ecs::Transform>();
                authored.position = Vec3(tr.position[0], tr.position[1], tr.position[2]);
                authored.yaw_deg = tr.rotation_euler_deg[1];
                authored.pitch_deg = tr.rotation_euler_deg[0];
                if (const auto* cs = se.try_get<ecs::CameraShot>(); cs != nullptr) {
                    authored.fov_deg = cs->fov_deg;
                    if (const flecs::entity look = cs->look_at.empty() ? flecs::entity{} : w.lookup(cs->look_at.c_str());
                        look.is_valid() && look.has<ecs::Transform>()) {
                        const ecs::Transform& lt = look.get<ecs::Transform>();
                        Vec3 at(lt.position[0], lt.position[1], lt.position[2]);
                        if (look.has<ecs::SkinnedCharacter>()) at.y += 1.45f; // characters: aim at the head
                        authored = narrative::look_from_to(authored.position, at, cs->fov_deg);
                    }
                }
            } else if (p->position) {
                const Vec3 pos((*p->position)[0], (*p->position)[1], (*p->position)[2]);
                authored = p->look_at ? narrative::look_from_to(pos, Vec3((*p->look_at)[0], (*p->look_at)[1], (*p->look_at)[2]),
                                                                authored.fov_deg)
                                      : narrative::CameraPose{.position = pos, .fov_deg = authored.fov_deg};
            }
            pushed = narrative::director_push(c.stack, *push_kind, p->priority.value_or(narrative::default_priority(*push_kind)),
                                              authored);
        }
    });
    if (!any) return make_error(ErrorCode::NotFound, "camera.director: no CameraDirector", p->entity);
    auto out = camera_status_json({});
    if (!out) return out;
    narrative_json::CameraStatus st;
    if (glz::read<narrative_json::kLenient>(st, *out)) return out;
    st.pushed = pushed;
    return write(st);
}

Result<std::string> EngineRuntime::Impl::camera_look_json(std::string_view params) {
    auto p = parse<narrative_json::LookParams>(params, "camera.look");
    if (!p) return std::unexpected(p.error());
    if (!std::isfinite(p->yaw_delta_deg) || !std::isfinite(p->pitch_delta_deg)) {
        return make_error(ErrorCode::InvalidArgument, "camera.look: non-finite number");
    }
    narrative_json::LookResult out;
    if (!narrative) return write(out); // no frame rendered yet
    for (auto& [id, c] : narrative->cameras) {
        const flecs::entity e(world.raw(), id);
        if (!e.is_alive() || (!p->entity.empty() && p->entity != e.name().c_str()) || c.mode == "fsm") continue;
        if (p->recenter) {
            narrative::director_recenter(c.stack);
            out.accepted = true;
        } else if (!forensic_scrubbing() && !sequence_blocks_input()) { // item 239 cutscenes; the replay keeps its framing while the time bar moves
            out.accepted = narrative::director_look(c.stack, {}, p->yaw_delta_deg, p->pitch_delta_deg);
        }
        out.free_look = c.stack.free_look;
        out.yaw_deg = c.pose.yaw_deg;
        out.pitch_deg = c.pose.pitch_deg;
        break;
    }
    return write(out);
}

Result<std::string> EngineRuntime::Impl::camera_telemetry_json(std::string_view params) {
    auto p = parse<narrative_json::TelemetryParams>(params, "camera.telemetry");
    if (!p) return std::unexpected(p.error());
    if (!narrative || !narrative->telemetry_ready) {
        return make_error(ErrorCode::NotFound, "camera.telemetry: no enabled GreyboxTelemetry (render a frame first)",
                          narrative ? narrative->telemetry_error : std::string{});
    }
    if (!p->path.empty() && !has_extension(p->path, ".json")) {
        return make_error(ErrorCode::InvalidArgument, "camera.telemetry: path must name a .json file", p->path);
    }
    narrative::TelemetryReport r = narrative->telemetry.report;
    if (p->reset) {
        narrative->telemetry_ready = false; // re-initialised (empty) on the next frame
    }
    if (!p->route) r.route.clear();
    auto json = narrative::telemetry_json(r);
    if (!json) return std::unexpected(json.error());
    if (!p->path.empty()) {
        std::ofstream f(detail::path_from_utf8(p->path), std::ios::binary);
        if (!f || !(f << *json)) return make_error(ErrorCode::IoError, "camera.telemetry: write failed", p->path);
    }
    return json;
}

} // namespace yr::runtime
