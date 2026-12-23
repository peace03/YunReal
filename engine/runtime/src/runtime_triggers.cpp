// Item 239 (Phase G2-c): TriggerVolume / TriggerActor components -> yr_sequencer TriggerWorld, once per
// fixed step. A scene without TriggerVolume never creates the state object.
#include "runtime_sequencer_state.hpp"

#include "yunreal/core/log.hpp"
#include "yunreal/ecs/scene_codec.hpp"
#include "yunreal/ecs/transform_math.hpp"

#include <algorithm>

namespace yr::runtime {

namespace {

[[nodiscard]] std::string label_of(flecs::entity e) {
    const char* n = e.name().c_str();
    return n != nullptr && n[0] != '\0' ? std::string(n) : "#" + std::to_string(static_cast<u64>(e.id()));
}

/// Stable over scene.patch / hot reload, which re-create every entity: the pair stays open and a
/// one-shot does not fire again.
[[nodiscard]] u64 key_of(const std::string& label) {
    u64 h = 14695981039346656037ull;
    for (const char c : label) h = (h ^ static_cast<u8>(c)) * 1099511628211ull;
    return h;
}

} // namespace

u64 EngineRuntime::Impl::trigger_key(flecs::entity e) { return key_of(label_of(e)); }

void EngineRuntime::Impl::tick_triggers(f32 dt) {
    flecs::world& w = world.raw();
    if (!sequencer_rt) {
        if (w.count<ecs::TriggerVolume>() == 0) return;
        ensure_sequencer();
    }
    SequencerRuntime& rt = *sequencer_rt;
    rt.volume_scratch.clear();
    rt.actor_scratch.clear();
    w.each([&](flecs::entity e, ecs::TriggerVolume& v, const ecs::Transform& tr) {
        const std::string label = label_of(e);
        const u64 id = key_of(label);
        rt.labels[id] = label;
        const ecs::Transform wt = ecs::decompose_matrix(ecs::world_matrix(e, tr));
        const Mat4 rot = ecs::euler_yxz_deg_to_mat4(wt.rotation_euler_deg);
        const Vec3 scale(std::abs(wt.scale[0]), std::abs(wt.scale[1]), std::abs(wt.scale[2]));
        rt.volume_scratch.push_back({.id = id,
                                     .enabled = v.enabled,
                                     .shape = v.shape == "sphere" ? sequencer::TriggerShape::Sphere : sequencer::TriggerShape::Box,
                                     .center = {wt.position[0], wt.position[1], wt.position[2]},
                                     .rotation = glm::quat_cast(Mat3(rot)),
                                     .half_extents = Vec3(v.half_extents[0], v.half_extents[1], v.half_extents[2]) * scale,
                                     .radius = v.radius * (std::max)({scale.x, scale.y, scale.z}),
                                     .mask = v.mask,
                                     .require_tags = v.require_tags,
                                     .exclude_tags = v.exclude_tags,
                                     .one_shot = v.one_shot,
                                     .cooldown_s = v.cooldown_s,
                                     .spent = v.spent});
        if (!v.sequence.empty()) prepare_sequence(v.sequence); // parsed before the Enter, not during it
    });
    if (rt.volume_scratch.empty() && rt.triggers.stats().pairs_inside == 0) {
        rt.teleported.clear();
        return;
    }
    w.each([&](flecs::entity e, const ecs::TriggerActor& a, const ecs::Transform& tr) {
        if (!a.enabled) return;
        const std::string label = label_of(e);
        const u64 id = key_of(label);
        rt.labels[id] = label;
        const Mat4 m = ecs::world_matrix(e, tr);
        rt.actor_scratch.push_back({.id = id,
                                    .feet = Vec3(m[3]),
                                    .radius = a.radius,
                                    .height = a.height,
                                    .layer = a.layer,
                                    .tags = ecs::entity_tags(world, e),
                                    .teleported = rt.teleported.contains(id)});
    });
    rt.teleported.clear();

    std::vector<std::string> start;
    for (const sequencer::TriggerEvent& ev : rt.triggers.update(rt.volume_scratch, rt.actor_scratch, dt)) {
        if (ev.kind == sequencer::TriggerEventKind::Stay) continue; // polled through trigger.status
        rt.trigger_log.push_back({.serial = ++rt.trigger_serial, .time_s = ev.time_s,
                                  .kind = sequencer::trigger_event_name(ev.kind), .volume = rt.labels[ev.volume],
                                  .actor = rt.labels[ev.actor], .reason = sequencer::exit_reason_name(ev.reason),
                                  .inside_s = ev.inside_s});
        while (rt.trigger_log.size() > SequencerRuntime::kLogSize) rt.trigger_log.pop_front();
        if (ev.kind != sequencer::TriggerEventKind::Enter) continue;
        w.each([&](flecs::entity e, ecs::TriggerVolume& v) {
            if (trigger_key(e) != ev.volume) return;
            if (v.one_shot) v.spent = true; // state of the scene: saves keep it
            if (!v.sequence.empty()) start.push_back(v.sequence);
        });
    }
    for (const std::string& path : start) { // after the queries: starting writes components
        if (rt.installed) {
            if (path != rt.path && std::ranges::find(rt.queue, path) == rt.queue.end()) rt.queue.push_back(path);
        } else if (auto r = start_sequence(path, 0.0, false, false); !r) {
            log_warn("Trigger sequence '" + path + "': " + describe(r.error()));
        }
    }
}

} // namespace yr::runtime
