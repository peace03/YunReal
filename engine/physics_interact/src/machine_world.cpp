#include "yunreal/physics_interact/machine_world.hpp"

#include "machine_world_detail.hpp"

#include "yunreal/ecs/components.hpp"
#include "yunreal/ecs/transform_math.hpp"
#include "yunreal/physics_interact/rig_math.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>

namespace yr::physics_interact {

using machine_detail::put_sig;
using machine_detail::v3;
using machine_detail::world_point;

namespace {

[[nodiscard]] f64 ms_since(std::chrono::steady_clock::time_point t0) {
    return std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now() - t0).count();
}

constexpr std::array<f32, 3> kRed{1.0f, 0.08f, 0.05f};
constexpr std::array<f32, 3> kAmber{1.0f, 0.5f, 0.06f};
constexpr std::array<f32, 3> kGreen{0.15f, 1.0f, 0.35f};

} // namespace

flecs::entity find_scene_entity(const flecs::world& world, std::string_view id) {
    if (id.empty()) return {};
    const std::string key(id);
    if (const flecs::entity e = world.lookup(key.c_str()); e.is_valid()) return e;
    if (const auto sep = key.rfind("__"); sep != std::string::npos) { // "Parent__Leaf" child ids
        const std::string scoped = key.substr(0, sep) + "::" + key.substr(sep + 2);
        if (const flecs::entity e = world.lookup(scoped.c_str()); e.is_valid()) return e;
    }
    flecs::entity found;
    world.each([&](flecs::entity e, const ecs::Name& n) {
        if (!found.is_valid() && (n.value == key || std::string_view(e.name().c_str()) == key)) found = e;
    });
    return found;
}

bool MachineWorld::scene_uses(const ecs::World& world) {
    const flecs::world& w = world.raw();
    return w.count<ecs::PressureDoor>() > 0 || w.count<ecs::HydraulicPiston>() > 0 || w.count<ecs::Cable>() > 0;
}

Result<u32> MachineWorld::sync_from_ecs(ecs::World& world, physics::PhysicsWorld& physics) {
    flecs::world& w = world.raw();
    for (auto it = doors_.begin(); it != doors_.end();) {
        const flecs::entity e(w, it->first);
        if (e.is_alive() && e.has<ecs::PressureDoor>() && e.get<ecs::PressureDoor>().enabled) {
            ++it;
            continue;
        }
        for (auto j : {it->second.joint_a, it->second.joint_b}) {
            if (j.is_valid()) physics.destroy_constraint(j);
        }
        it = doors_.erase(it);
    }
    u32 built = 0;
    std::optional<Error> failure;
    w.each([&](flecs::entity e, const ecs::PressureDoor& pd) {
        if (!pd.enabled) return;
        const flecs::entity ea = find_scene_entity(w, pd.leaf_a);
        const flecs::entity eb = find_scene_entity(w, pd.leaf_b);
        const auto ba = ea.is_valid() ? physics.body_of_entity(ea.id()) : std::nullopt;
        const auto bb = eb.is_valid() ? physics.body_of_entity(eb.id()) : std::nullopt;
        if (!ba) return; // leaf has no body yet
        std::string sig;
        put_sig(sig, ba->index, ba->generation, pd.axis, pd.travel_m, pd.motor_force_n, pd.motor_hz);
        if (bb) put_sig(sig, bb->index, bb->generation);
        for (const auto* list : {&pd.bolts, &pd.status_lights, &pd.status_lamps, &pd.steam}) {
            for (const std::string& id : *list) sig += id + '\n';
            sig += '|';
        }
        sig += pd.trigger;
        DoorEntry& d = doors_[e.id()];
        if (d.signature == sig) return;
        for (auto j : {d.joint_a, d.joint_b}) {
            if (j.is_valid()) physics.destroy_constraint(j);
        }
        d = DoorEntry{};
        const Vec3 axis = glm::length(v3(pd.axis)) > 1e-6f ? glm::normalize(v3(pd.axis)) : Vec3(1, 0, 0);
        const f32 travel = (std::max)(pd.travel_m, 0.01f);
        const auto make = [&](physics::BodyHandle body, const Vec3& dir) -> Result<physics::ConstraintHandle> {
            const auto st = physics.body_state(body);
            if (!st) return std::unexpected(st.error());
            const Vec3 n = std::abs(dir.y) < 0.9f ? glm::cross(dir, Vec3(0, 1, 0)) : glm::cross(dir, Vec3(1, 0, 0));
            return physics.create_constraint({.kind = physics::ConstraintKind::Slider, .body_b = body,
                                              .point_a = st->position, .point_b = st->position, .axis = dir,
                                              .normal = n, .limits = true, .limit_min = 0.0f, .limit_max = travel,
                                              .max_friction = 0.0f,
                                              .motor_frequency_hz = (std::max)(pd.motor_hz, 0.5f),
                                              .motor_damping = 1.0f,
                                              .motor_max_force = (std::max)(pd.motor_force_n, 0.0f)});
        };
        auto ja = make(*ba, axis);
        if (!ja) {
            if (!failure) failure = ja.error();
            doors_.erase(e.id());
            return;
        }
        d.joint_a = *ja;
        d.body_a = *ba;
        if (bb) {
            if (auto jb = make(*bb, -axis); jb) {
                d.joint_b = *jb;
                d.body_b = *bb;
            }
        }
        for (const std::string& id : pd.bolts) {
            if (const flecs::entity b = find_scene_entity(w, id); b.is_valid() && b.has<ecs::Transform>()) {
                d.bolts.emplace_back(b.id(), b.get<ecs::Transform>());
            }
        }
        for (const std::string& id : pd.status_lights) {
            if (const flecs::entity l = find_scene_entity(w, id); l.is_valid() && l.has<ecs::PointLight>()) {
                d.lights.emplace_back(l.id(), l.get<ecs::PointLight>().intensity_lumens);
            }
        }
        for (const std::string& id : pd.status_lamps) {
            const flecs::entity l = find_scene_entity(w, id);
            d.lamps.push_back(l.is_valid() ? l.id() : 0);
        }
        for (const std::string& id : pd.steam) {
            if (const flecs::entity s = find_scene_entity(w, id); s.is_valid()) d.steam.push_back(s.id());
        }
        if (const flecs::entity t = find_scene_entity(w, pd.trigger); t.is_valid()) d.trigger = t.id();
        d.signature = std::move(sig);
        // Resume a saved state: an open door drives straight to the open target.
        d.target = (pd.state == "open" || pd.state == "opening") ? pd.open_fraction * travel : 0.0f;
        ++built;
    });
    if (failure) return std::unexpected(*failure);
    return built;
}

void MachineWorld::step_door(ecs::World& world, physics::PhysicsWorld& physics, flecs::entity e, DoorEntry& d, f32 dt) {
    flecs::world& w = world.raw();
    ecs::PressureDoor pd = e.get<ecs::PressureDoor>();
    const std::string before = pd.state;
    const f32 travel = (std::max)(pd.travel_m, 0.01f);
    pd.state_time_s += dt;
    bool trigger_done = false;
    if (d.trigger != 0) {
        if (const flecs::entity t(w, d.trigger); t.is_alive() && t.has<ecs::Interactable>()) {
            trigger_done = t.get<ecs::Interactable>().done;
        }
    }
    const auto enter = [&](const char* s) {
        pd.state = s;
        pd.state_time_s = 0.0f;
    };
    if (pd.state == "locked") {
        d.target = 0.0f;
        if (pd.command == "open" || trigger_done) enter("equalizing");
    } else if (pd.state == "equalizing") {
        if (pd.state_time_s >= pd.equalize_s) enter("unlocking");
    } else if (pd.state == "unlocking") {
        if (pd.state_time_s >= pd.unlock_s) enter("opening");
    } else if (pd.state == "opening") {
        d.target = (std::min)(travel, d.target + (std::max)(pd.open_speed_mps, 0.01f) * dt);
        if (pd.open_fraction >= 0.97f) enter("open");
    } else if (pd.state == "open") {
        d.target = travel;
        if (pd.command == "close") enter("closing");
    } else if (pd.state == "closing") {
        d.target = (std::max)(0.0f, d.target - (std::max)(pd.open_speed_mps, 0.01f) * dt);
        if (d.target <= 0.0f && pd.open_fraction <= 0.03f) {
            enter("locked");
            pd.command.clear();
        }
    } else {
        enter("locked");
    }
    for (auto j : {d.joint_a, d.joint_b}) {
        if (j.is_valid()) (void)physics.set_constraint_motor_target(j, d.target);
    }
    f32 sum = 0.0f;
    u32 count = 0;
    for (auto j : {d.joint_a, d.joint_b}) {
        if (!j.is_valid()) continue;
        if (const auto st = physics.constraint_state(j)) {
            sum += st->value;
            ++count;
        }
    }
    pd.open_fraction = count > 0 ? std::clamp(sum / static_cast<f32>(count) / travel, 0.0f, 1.0f) : 0.0f;

    // Bolts retract during unlocking (and stay out while the door is not locked).
    const f32 bolt_t = pd.state == "locked" || pd.state == "equalizing"
                           ? 0.0f
                           : (pd.state == "unlocking" ? std::clamp(pd.state_time_s / (std::max)(pd.unlock_s, 1e-3f), 0.0f, 1.0f)
                                                      : 1.0f);
    for (const auto& [id, rest] : d.bolts) {
        const flecs::entity b(w, id);
        if (!b.is_alive()) continue;
        ecs::Transform t = rest;
        const Quat q = ecs::euler_yxz_deg_to_quat(rest.rotation_euler_deg);
        const Vec3 off = q * Vec3(pd.bolt_travel_m * bolt_t, 0.0f, 0.0f);
        for (int i = 0; i < 3; ++i) t.position[i] += off[i];
        if (t.position != b.get<ecs::Transform>().position) b.set<ecs::Transform>(t);
    }
    // Status: red locked, amber blinking (2.5 Hz) while busy, green open.
    const bool busy = pd.state == "equalizing" || pd.state == "unlocking" || pd.state == "opening" || pd.state == "closing";
    const bool blink_on = std::fmod(time_ * 2.5f, 1.0f) < 0.6f;
    const auto& color = pd.state == "open" ? kGreen : (busy ? kAmber : kRed);
    for (const auto& [id, base] : d.lights) {
        const flecs::entity l(w, id);
        if (!l.is_alive() || !l.has<ecs::PointLight>()) continue;
        ecs::PointLight pl = l.get<ecs::PointLight>();
        const f32 lm = base * (busy && !blink_on ? 0.15f : 1.0f);
        if (pl.color != color || pl.intensity_lumens != lm) {
            pl.color = color;
            pl.intensity_lumens = lm;
            l.set<ecs::PointLight>(pl);
        }
    }
    const usize lamp_index = pd.state == "open" ? 2 : (busy ? 1 : 0);
    for (usize i = 0; i < d.lamps.size() && i < 3; ++i) {
        if (d.lamps[i] == 0) continue;
        const flecs::entity lamp(w, d.lamps[i]);
        if (!lamp.is_alive() || !lamp.has<ecs::MeshRenderer>()) continue;
        const bool vis = i == lamp_index && (i != 1 || blink_on);
        if (lamp.get<ecs::MeshRenderer>().visible != vis) {
            ecs::MeshRenderer mr = lamp.get<ecs::MeshRenderer>();
            mr.visible = vis;
            lamp.set<ecs::MeshRenderer>(mr);
        }
    }
    const bool steam_on = pd.state == "equalizing" || (pd.state == "unlocking" && pd.state_time_s < 0.3f);
    for (const u64 id : d.steam) {
        const flecs::entity s(w, id);
        if (!s.is_alive() || !s.has<ecs::ParticleEmitter>()) continue;
        if (s.get<ecs::ParticleEmitter>().enabled != steam_on) {
            ecs::ParticleEmitter pe = s.get<ecs::ParticleEmitter>();
            pe.enabled = steam_on;
            s.set<ecs::ParticleEmitter>(pe);
        }
    }
    if (pd.state != before) {
        events_.push_back({.entity = e.id(), .state = pd.state, .position = world_point(e, Vec3(0.0f))});
    }
    e.set<ecs::PressureDoor>(pd);
}

void MachineWorld::step_pistons(ecs::World& world) {
    flecs::world& w = world.raw();
    w.each([&](flecs::entity e, ecs::HydraulicPiston& hp, const ecs::Transform& t) {
        if (!hp.enabled) return;
        PistonEntry& pe = pistons_[e.id()];
        if (const std::string ids = hp.target + '\n' + hp.rod; ids != pe.ids || !flecs::entity(w, pe.target).is_alive()) {
            const flecs::entity te = find_scene_entity(w, hp.target);
            const flecs::entity re = find_scene_entity(w, hp.rod);
            pe.target = te.is_valid() ? te.id() : 0;
            pe.rod = re.is_valid() ? re.id() : 0;
            pe.ids = ids;
        }
        if (pe.target == 0) return;
        const flecs::entity target(w, pe.target);
        const Mat4 m = ecs::world_matrix(e, t);
        const Vec3 base(m[3]);
        const Vec3 goal = world_point(target, Vec3(0.0f));
        const flecs::entity parent = e.parent();
        const Quat parent_q = parent.is_valid() && parent.has<ecs::Transform>()
                                  ? ecs::euler_yxz_deg_to_quat(
                                        ecs::decompose_matrix(ecs::world_matrix(parent, parent.get<ecs::Transform>()))
                                            .rotation_euler_deg)
                                  : Quat(1.0f, 0.0f, 0.0f, 0.0f);
        if (!pe.have_rest) {
            pe.rest_world = parent_q * ecs::euler_yxz_deg_to_quat(t.rotation_euler_deg);
            pe.have_rest = true;
        }
        const PistonPose pose = solve_piston(base, goal, pe.rest_world);
        hp.extension = pose.length;
        ecs::Transform nt = t;
        nt.rotation_euler_deg = ecs::quat_to_euler_yxz_deg(glm::inverse(parent_q) * pose.rotation);
        bool changed = false;
        for (int i = 0; i < 3; ++i) changed |= std::abs(nt.rotation_euler_deg[i] - t.rotation_euler_deg[i]) > 1e-4f;
        if (changed) e.set<ecs::Transform>(nt);
        if (const flecs::entity rod(w, pe.rod); pe.rod != 0 && rod.is_alive() && rod.has<ecs::Transform>()) {
            ecs::Transform rt = rod.get<ecs::Transform>();
            const f32 y = pose.length - hp.rod_offset_m;
            if (std::abs(rt.position[1] - y) > 1e-5f) {
                rt.position[1] = y;
                rod.set<ecs::Transform>(rt);
            }
        }
    });
}

void MachineWorld::post_step(ecs::World& world, physics::PhysicsWorld& physics, f32 dt) {
    time_ += dt;
    const auto t0 = std::chrono::steady_clock::now();
    stats_ = {};
    flecs::world& w = world.raw();
    for (auto& [id, d] : doors_) {
        const flecs::entity e(w, id);
        if (e.is_alive() && e.has<ecs::PressureDoor>()) {
            step_door(world, physics, e, d, dt);
            ++stats_.doors;
        }
    }
    step_pistons(world);
    stats_.pistons = static_cast<u32>(w.count<ecs::HydraulicPiston>());
    stats_.machines_ms = ms_since(t0);
    const auto t1 = std::chrono::steady_clock::now();
    step_cables(world, physics, dt);
    stats_.cables_ms = ms_since(t1);
}

std::vector<CableRenderData> MachineWorld::cables() const {
    std::vector<CableRenderData> out;
    out.reserve(cables_.size());
    for (const auto& [id, c] : cables_) {
        if (c.sim.initialized()) out.push_back({.entity = id, .points = c.sim.positions(), .radius = c.radius});
    }
    return out;
}

void MachineWorld::clear(physics::PhysicsWorld& physics) {
    for (auto& [id, d] : doors_) {
        for (auto j : {d.joint_a, d.joint_b}) {
            if (j.is_valid()) physics.destroy_constraint(j);
        }
    }
    reset();
}

void MachineWorld::reset() noexcept {
    doors_.clear();
    pistons_.clear();
    cables_.clear();
    events_.clear();
    stats_ = {};
    time_ = 0.0f;
}

} // namespace yr::physics_interact
