#include "yunreal/physics_interact/interaction_world.hpp"

#include "yunreal/ecs/components.hpp"
#include "yunreal/ecs/transform_math.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace yr::physics_interact {

namespace {

constexpr usize kMaxEvents = 128;

struct View {
    Vec3 eye{0.0f};
    Vec3 forward{0.0f, 0.0f, -1.0f};
    Vec3 right{1.0f, 0.0f, 0.0f};
    Vec3 up{0.0f, 1.0f, 0.0f};
};

[[nodiscard]] Vec3 v3(const std::array<f32, 3>& a) { return Vec3(a[0], a[1], a[2]); }

[[nodiscard]] Vec3 safe_normalize(const Vec3& v, const Vec3& fallback) {
    const f32 l = glm::length(v);
    return (std::isfinite(l) && l > 1e-6f) ? v / l : fallback;
}

/// Closest point to `hand` that the grab point (at `grab` when grabbed) can reach: the circle about a
/// door / valve hinge, the line of a drawer. Other kinds (and a grab almost on the hinge axis) keep it.
[[nodiscard]] Vec3 project_on_path(const MechanismDesc& d, const Vec3& grab, const Vec3& hand) {
    const Vec3 a = safe_normalize(d.axis, Vec3(0, 1, 0));
    if (d.kind == MechanismKind::Drawer) {
        return grab + a * glm::dot(hand - grab, a);
    }
    if (d.kind != MechanismKind::Door && d.kind != MechanismKind::Valve) {
        return hand;
    }
    const Vec3 g = grab - d.pivot;
    const f32 axial = glm::dot(g, a);
    const f32 radius = glm::length(g - a * axial);
    const Vec3 r = hand - d.pivot;
    const Vec3 radial = r - a * glm::dot(r, a);
    const f32 len = glm::length(radial);
    if (!(radius > 0.05f) || !(len > 1e-4f)) {
        return hand;
    }
    return d.pivot + a * axial + radial * (radius / len);
}

[[nodiscard]] View view_of(flecs::entity e, const ecs::Transform& t) {
    const Mat4 m = ecs::world_matrix(e, t);
    return {Vec3(m[3]), safe_normalize(-Vec3(m[2]), Vec3(0, 0, -1)), safe_normalize(Vec3(m[0]), Vec3(1, 0, 0)),
            safe_normalize(Vec3(m[1]), Vec3(0, 1, 0))};
}

[[nodiscard]] std::string signature_of(const ecs::Interactable& it, physics::BodyHandle body, const Vec3& socket) {
    std::string sig = it.kind + '\n' + it.socket + '\n';
    const auto put = [&sig](f32 v) { sig.append(reinterpret_cast<const char*>(&v), sizeof v); };
    for (f32 v : {it.pivot[0], it.pivot[1], it.pivot[2], it.axis[0], it.axis[1], it.axis[2], it.limit_min, it.limit_max,
                  it.friction, it.target_turns, it.snap_radius_m, it.cable_length_m, it.cable_anchor[0],
                  it.cable_anchor[1], it.cable_anchor[2], socket.x, socket.y, socket.z}) {
        put(v);
    }
    put(static_cast<f32>(body.index));
    put(static_cast<f32>(body.generation));
    return sig;
}

} // namespace

const char* to_string(InteractionEventKind kind) noexcept {
    switch (kind) {
    case InteractionEventKind::GrabBegin: return "grab_begin";
    case InteractionEventKind::GrabEnd: return "grab_end";
    case InteractionEventKind::Thrown: return "thrown";
    case InteractionEventKind::GrabBroke: return "grab_broke";
    case InteractionEventKind::Opened: return "opened";
    case InteractionEventKind::Closed: return "closed";
    case InteractionEventKind::ValveDone: return "valve_done";
    case InteractionEventKind::Plugged: return "plugged";
    case InteractionEventKind::Unplugged: return "unplugged";
    }
    return "unknown";
}

void InteractionWorld::emit(InteractionEventKind kind, u64 entity, f32 value) {
    if (events_.size() < kMaxEvents) {
        events_.push_back({kind, entity, value});
    }
}

Result<u32> InteractionWorld::sync_from_ecs(ecs::World& world, physics::PhysicsWorld& physics) {
    // Drop mechanisms whose entity, component or body went away.
    for (auto it = mechanisms_.begin(); it != mechanisms_.end();) {
        flecs::entity e(world.raw(), it->first);
        const auto body = e.is_alive() ? physics.body_of_entity(it->first) : std::nullopt;
        const bool keep = e.is_alive() && e.has<ecs::Interactable>() && e.get<ecs::Interactable>().enabled && body &&
                          *body == it->second.body;
        if (keep) {
            ++it;
            continue;
        }
        if (grabbed_entity_ == it->first) end_grab(physics, InteractionEventKind::GrabEnd);
        if (body) it->second.mechanism.destroy(physics); // joints of a destroyed body are already gone
        it = mechanisms_.erase(it);
    }
    u32 built = 0;
    std::optional<Error> failure;
    world.raw().each([&](flecs::entity e, const ecs::Interactable& it, const ecs::Transform& t) {
        if (!it.enabled) return;
        const auto kind = parse_mechanism_kind(it.kind);
        const auto body = physics.body_of_entity(e.id());
        if (!kind || !body) return; // unknown kind / not a physics body (yet)
        MechanismDesc d{.kind = *kind, .body = *body, .limit_min = it.limit_min, .limit_max = it.limit_max,
                        .friction = it.friction, .target_turns = it.target_turns, .cable_anchor = v3(it.cable_anchor),
                        .cable_length_m = it.cable_length_m, .snap_radius_m = it.snap_radius_m,
                        .initial_value = it.value, .initial_done = it.done};
        const Mat4 m = ecs::world_matrix(e, t);
        d.pivot = Vec3(m * glm::vec4(v3(it.pivot), 1.0f));
        d.axis = safe_normalize(Mat3(m) * v3(it.axis), Vec3(0, 1, 0));
        Vec3 socket_pos(0.0f);
        if (!it.socket.empty()) {
            if (const flecs::entity s = world.raw().lookup(it.socket.c_str()); s.is_valid() && s.has<ecs::Transform>()) {
                const ecs::Transform st = ecs::decompose_matrix(ecs::world_matrix(s, s.get<ecs::Transform>()));
                socket_pos = v3(st.position);
                d.socket = socket_pos;
                d.socket_rotation = ecs::euler_yxz_deg_to_quat(st.rotation_euler_deg);
            }
        }
        std::string sig = signature_of(it, *body, socket_pos);
        Entry& entry = mechanisms_[e.id()];
        if (entry.mechanism.created() && entry.signature == sig) return;
        if (grabbed_entity_ == e.id()) end_grab(physics, InteractionEventKind::GrabEnd);
        if (auto r = entry.mechanism.create(physics, d); !r) {
            mechanisms_.erase(e.id());
            if (!failure) failure = r.error();
            return;
        }
        entry.body = *body;
        entry.signature = std::move(sig);
        ++built;
    });
    if (failure) return std::unexpected(*failure);
    return built;
}

void InteractionWorld::set_frame_input(const InteractionFrameInput& input, u32 steps) noexcept {
    input_ = input;
    steps_in_frame_ = (std::max)(steps, 1u);
    step_index_ = 0;
}

void InteractionWorld::end_grab(physics::PhysicsWorld& physics, InteractionEventKind kind, std::optional<Vec3> velocity) {
    if (grab_.active() && !carry_ && kind == InteractionEventKind::GrabEnd) {
        // Letting go of a door / drawer / valve: the hand was touching it, so the grab point leaves
        // with at most the hand's speed (+0.05 m/s). Spring lag must not fling a heavy door shut.
        if (const auto it = mechanisms_.find(grabbed_entity_); it != mechanisms_.end()) {
            const auto s = physics.body_state(it->second.body);
            const auto m = physics.body_mass(it->second.body);
            if (s && m) {
                const Vec3 p = grab_.grab_point(physics);
                const f32 v_point =
                    glm::length(s->linear_velocity + glm::cross(s->angular_velocity, p - m->center_of_mass));
                const f32 limit = glm::length(grab_.hand_velocity(last_dt_)) + 0.05f;
                if (v_point > limit && std::isfinite(v_point)) {
                    const f32 k = limit / v_point;
                    (void)physics.set_body_velocity(it->second.body, s->linear_velocity * k, s->angular_velocity * k);
                }
            }
        }
    }
    if (grab_.active()) grab_.end(physics, velocity);
    if (grabbed_entity_ != 0) emit(kind, grabbed_entity_, 0.0f);
    grabbed_entity_ = 0;
    status_.grabbed = 0;
    status_.captures_mouse = false;
}

Result<void> InteractionWorld::pre_step(ecs::World& world, physics::PhysicsWorld& physics, f32 dt) {
    if (dt > 0.0f) last_dt_ = dt;
    flecs::entity actor;
    ecs::Interactor cfg;
    world.raw().each([&](flecs::entity e, const ecs::Interactor& in, const ecs::Transform&) {
        if (!actor.is_valid() && in.enabled) {
            actor = e;
            cfg = in;
        }
    });
    status_.interactor = actor.is_valid() ? actor.id() : 0;
    if (!actor.is_valid()) {
        if (grabbed_entity_ != 0) end_grab(physics, InteractionEventKind::GrabEnd);
        return {};
    }
    if (step_index_ >= steps_in_frame_) {
        // The frame's steps are used up (no new input yet): an implicit one-step frame keeps only
        // the held button, so carried props keep following the view without repeating edges.
        input_ = InteractionFrameInput{.grab_held = input_.grab_held};
        steps_in_frame_ = 1;
        step_index_ = 0;
    }
    const u32 index = step_index_++;
    if (index == 0) {
        const View v = view_of(actor, actor.get<ecs::Transform>());
        // A camera child of the character: the ray must not hit the character's own body.
        const flecs::entity parent = actor.parent();
        const bool own_body = actor.has<ecs::RigidBody>() || actor.has<ecs::CharacterController>();
        const u64 ignore_id = (!own_body && parent.is_valid()) ? parent.id() : actor.id();
        const auto hit = physics.raycast(v.eye, v.forward, (std::max)(cfg.reach_m, 0.01f),
                                         physics::QueryFilter{.ignore_user_data = ignore_id});
        status_.hovered = 0;
        if (hit) {
            const auto found = mechanisms_.find(hit->user_data);
            if (found != mechanisms_.end()) status_.hovered = hit->user_data;
        }
        // Release / throw first, then a new grab on a fresh press.
        if (grabbed_entity_ != 0 && carry_ && input_.throw_pressed) {
            end_grab(physics, InteractionEventKind::Thrown, v.forward * cfg.throw_speed_mps);
        } else if (grabbed_entity_ != 0 && !input_.grab_held) {
            end_grab(physics, InteractionEventKind::GrabEnd);
        }
        if (grabbed_entity_ == 0 && input_.grab_pressed && input_.grab_held && status_.hovered != 0) {
            Entry& entry = mechanisms_.at(status_.hovered);
            flecs::entity target(world.raw(), status_.hovered);
            const ecs::Interactable& it = target.get<ecs::Interactable>();
            GrabSettings gs{.mode = cfg.grab_mode == "pd" ? GrabMode::Pd : GrabMode::Spring,
                            .frequency_hz = cfg.spring_hz > 0.0f ? cfg.spring_hz : 6.0f,
                            .max_force_n = it.max_grab_force_n > 0.0f ? it.max_grab_force_n
                                                                      : (cfg.max_force_n > 0.0f ? cfg.max_force_n : 500.0f),
                            .break_distance_m = cfg.break_distance_m > 0.0f ? cfg.break_distance_m : 0.9f};
            if (auto r = grab_.begin(physics, entry.body, hit->point, gs); !r) {
                return r;
            }
            grabbed_entity_ = status_.hovered;
            carry_ = !entry.mechanism.is_mechanism();
            carry_distance_ = hit->distance;
            grab_origin_ = hit->point;
            eye_origin_ = v.eye;
            drag_offset_ = Vec3(0.0f);
            throw_speed_ = cfg.throw_speed_mps;
            if (entry.mechanism.desc().kind == MechanismKind::CablePlug && entry.mechanism.state().connected) {
                carry_ = true; // pulled out by carrying the hand away
            }
            emit(InteractionEventKind::GrabBegin, grabbed_entity_, 0.0f);
        }
        if (grabbed_entity_ != 0) {
            Vec3 hand;
            if (carry_) {
                hand = v.eye + v.forward * carry_distance_;
            } else {
                const Mechanism& mech = mechanisms_.at(grabbed_entity_).mechanism;
                const f32 k = cfg.drag_m_per_px;
                const Vec3 flat_forward = safe_normalize(Vec3(v.forward.x, 0.0f, v.forward.z), v.forward);
                const Vec3 second = mech.desc().kind == MechanismKind::Valve ? v.up : flat_forward;
                drag_offset_ += v.right * (input_.drag_dx * k) + second * (-input_.drag_dy * k);
                hand = grab_origin_ + drag_offset_ + (v.eye - eye_origin_);
                // The hand target stays on the path the grab point can take (hinge circle / slider
                // line). Off-path targets only pull against the joint: the spring saturates at its
                // force limit, its damping no longer works and the mechanism rings (a door released
                // mid-swing kept ~1 rad/s). Drag beyond kDragSlack is dropped so reversing is immediate.
                const Vec3 on_path = project_on_path(mech.desc(), grab_origin_, hand);
                const Vec3 residual = hand - on_path;
                constexpr f32 kDragSlack = 0.1f;
                if (const f32 r = glm::length(residual); r > kDragSlack) {
                    drag_offset_ -= residual * (1.0f - kDragSlack / r);
                }
                hand = on_path;
                if (glm::length(hand - v.eye) > cfg.reach_m + (cfg.break_distance_m > 0.0f ? cfg.break_distance_m : 0.9f)) {
                    end_grab(physics, InteractionEventKind::GrabBroke); // walked away from it
                    status_.grabbed = 0;
                    return {};
                }
            }
            grab_.set_hand_target(hand);
            status_.captures_mouse = !carry_;
        }
    }
    status_.grabbed = grabbed_entity_;
    if (grab_.active()) {
        auto r = grab_.pre_step(physics, index, steps_in_frame_, dt);
        if (!r) {
            end_grab(physics, InteractionEventKind::GrabBroke);
            return r;
        }
        status_.hand = grab_.hand();
    }
    return {};
}

void InteractionWorld::post_step(ecs::World& world, physics::PhysicsWorld& physics, f32 dt) {
    if (grab_.active() && !grab_.post_step(physics, dt)) {
        status_.grab = grab_.stats();
        emit(InteractionEventKind::GrabBroke, grabbed_entity_, grab_.stats().max_separation_m);
        grabbed_entity_ = 0;
        status_.grabbed = 0;
        status_.captures_mouse = false;
    }
    if (grab_.active()) status_.grab = grab_.stats();
    for (auto& [id, entry] : mechanisms_) {
        const bool grabbed = id == grabbed_entity_;
        const MechanismEvent ev =
            entry.mechanism.update(physics, dt, grabbed, grabbed ? grab_.stats().separation_m : 0.0f);
        const MechanismState& st = entry.mechanism.state();
        switch (ev) {
        case MechanismEvent::None: break;
        case MechanismEvent::Opened: emit(InteractionEventKind::Opened, id, st.value); break;
        case MechanismEvent::Closed: emit(InteractionEventKind::Closed, id, st.value); break;
        case MechanismEvent::ValveDone: emit(InteractionEventKind::ValveDone, id, st.value); break;
        case MechanismEvent::Plugged:
            emit(InteractionEventKind::Plugged, id, 0.0f);
            if (grabbed) end_grab(physics, InteractionEventKind::GrabEnd); // the socket holds it now
            break;
        case MechanismEvent::Unplugged: emit(InteractionEventKind::Unplugged, id, 0.0f); break;
        }
        flecs::entity e(world.raw(), id);
        if (e.is_alive() && e.has<ecs::Interactable>()) {
            const ecs::Interactable& cur = e.get<ecs::Interactable>();
            if (cur.value != st.value || cur.done != st.done) {
                ecs::Interactable next = cur;
                next.value = st.value;
                next.done = st.done;
                e.set<ecs::Interactable>(next);
            }
        }
    }
}

void InteractionWorld::clear(physics::PhysicsWorld& physics) {
    if (grab_.active()) grab_.end(physics);
    for (auto& [id, entry] : mechanisms_) entry.mechanism.destroy(physics);
    reset();
}

void InteractionWorld::reset() noexcept {
    mechanisms_.clear();
    grab_ = GrabConstraint{};
    status_ = {};
    grabbed_entity_ = 0;
    events_.clear();
}

const Mechanism* InteractionWorld::mechanism(u64 entity) const {
    const auto it = mechanisms_.find(entity);
    return it == mechanisms_.end() ? nullptr : &it->second.mechanism;
}

} // namespace yr::physics_interact
