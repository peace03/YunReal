// Item 195 (Phase C2): runtime glue of the machine layer (physics_interact::MachineWorld): pressure
// door sequences with their audio cues, hydraulic pistons, XPBD cables, and the render-only draws of
// the cables and the first-person arm (two-bone IK to the grab hand). Scenes without PressureDoor /
// HydraulicPiston / Cable / Interactor.show_hand never reach any of it.

#include "runtime_internal.hpp"

#include "yunreal/ecs/transform_math.hpp"
#include "yunreal/physics_interact/rig_math.hpp"

#include <cmath>
#include <format>

namespace yr::runtime {

namespace {

[[nodiscard]] std::array<f32, 16> to_arr(const Mat4& m) {
    std::array<f32, 16> a{};
    std::memcpy(a.data(), &m, sizeof(a));
    return a;
}

/// Unit cylinder (radius 0.5, height 1 along Y) stretched from a to b with radius r.
[[nodiscard]] Mat4 segment_matrix(const Vec3& a, const Vec3& b, f32 r, f32 extend) {
    const Vec3 d = b - a;
    const f32 len = glm::length(d);
    const Quat q = physics_interact::aim_y(d, Quat(1.0f, 0.0f, 0.0f, 0.0f));
    Mat4 m = glm::translate(Mat4(1.0f), (a + b) * 0.5f) * glm::mat4_cast(q);
    return glm::scale(m, Vec3(2.0f * r, len + extend, 2.0f * r));
}

[[nodiscard]] u64 extra_key(u64 entity, u64 part) {
    return (entity * 0x9E3779B97F4A7C15ull) ^ ((part + 0x5150ull) * 0xC2B2AE3D27D4EB4Full);
}

} // namespace

#ifdef YR_RUNTIME_HAS_PHASE3

void EngineRuntime::Impl::machines_begin_call() {
    const bool had = machines_in_scene;
    machines_in_scene = physics_initialized && physics_interact::MachineWorld::scene_uses(world);
    if (had && !machines_in_scene) machines.clear(physics_world);
}

Result<void> EngineRuntime::Impl::machines_pre_physics() {
    if (!machines_in_scene) return {};
    auto r = machines.sync_from_ecs(world, physics_world);
    if (!r) return std::unexpected(r.error());
    return {};
}

void EngineRuntime::Impl::machines_post_physics(f32 dt) {
    if (!machines_in_scene) return;
    machines.post_step(world, physics_world, dt);
    const flecs::world& w = world.raw();
    for (const physics_interact::MachineEvent& ev : machines.events()) {
        const flecs::entity e(w, ev.entity);
        const char* name = e.is_alive() ? e.name().c_str() : nullptr;
        if (interaction_events.size() >= 64) interaction_events.erase(interaction_events.begin());
        interaction_events.push_back({.kind = "door_" + ev.state, .entity = name ? std::string(name) : std::string(),
                                      .value = 0.0f});
        if (!audio_initialized) continue;
        // Audible cues of the sequence: pressure hiss, bolts clunk, leaves stop.
        std::string clip;
        if (ev.state == "equalizing") clip = "proc:steam?pressure=0.85";
        if (ev.state == "opening") clip = "proc:impact?strength=0.92&size=0.88&hardness=1.00";
        if (ev.state == "open" || ev.state == "locked") clip = "proc:impact?strength=0.58&size=1.00&hardness=0.90";
        if (clip.empty()) continue;
        audio::VoiceDesc d;
        d.position = ev.position;
        d.volume = 0.9f;
        d.max_distance = 30.0f;
        (void)audio_engine.play_clip(clip, d);
    }
    machines.clear_events();
}

#endif

void EngineRuntime::Impl::collect_extra_draws(std::vector<ExtraDraw>& out) {
#ifdef YR_RUNTIME_HAS_PHASE3
    if (!physics_initialized) return;
    const flecs::world& w = world.raw();
    if (machines_in_scene) {
        for (const physics_interact::CableRenderData& c : machines.cables()) {
            const flecs::entity e(w, c.entity);
            if (!e.is_alive() || !e.has<ecs::Cable>()) continue;
            const ecs::Cable& cable = e.get<ecs::Cable>();
            if (!cable.visible || c.points.size() < 2) continue;
            for (usize i = 0; i + 1 < c.points.size(); ++i) {
                // Each segment overlaps its neighbours by one radius, so bends show no gaps.
                out.push_back({.mesh = "procedural://cylinder", .material = cable.material,
                               .model = to_arr(segment_matrix(c.points[i], c.points[i + 1], c.radius, c.radius * 2.0f)),
                               .motion_key = extra_key(c.entity, i)});
            }
        }
    }
    if (!interaction_in_scene) return;
    const auto& st = interaction.status();
    if (st.grabbed == 0 || st.interactor == 0) return;
    const flecs::entity ie(w, st.interactor);
    if (!ie.is_alive() || !ie.has<ecs::Interactor>() || !ie.has<ecs::Transform>()) return;
    const ecs::Interactor& ia = ie.get<ecs::Interactor>();
    if (!ia.show_hand) return;
    const Mat4 eye = ecs::world_matrix(ie, ie.get<ecs::Transform>());
    const Vec3 pos(eye[3]);
    const Vec3 right = glm::normalize(Vec3(eye[0]));
    const Vec3 up = glm::normalize(Vec3(eye[1]));
    const Vec3 fwd = -glm::normalize(Vec3(eye[2]));
    const Vec3 shoulder = pos + right * 0.2f - up * 0.3f + fwd * 0.02f;
    // The hand stops short of the grab point (fingers wrap the handle).
    const Vec3 hand_goal = st.hand - glm::normalize(st.hand - shoulder) * 0.06f;
    const auto ik = physics_interact::solve_two_bone_ik(shoulder, 0.32f, 0.30f, hand_goal, -up * 0.7f + right * 0.7f);
    const std::array<f32, 4> sleeve{0.05f, 0.055f, 0.06f, 1.0f};
    const std::array<f32, 4> glove{0.09f, 0.08f, 0.07f, 1.0f};
    const u64 id = st.interactor;
    out.push_back({.mesh = "procedural://cylinder", .material = ia.hand_material,
                   .model = to_arr(segment_matrix(shoulder, ik.elbow, 0.05f, 0.04f)), .motion_key = extra_key(id, 900),
                   .tint = sleeve});
    out.push_back({.mesh = "procedural://cylinder", .material = ia.hand_material,
                   .model = to_arr(segment_matrix(ik.elbow, ik.hand, 0.042f, 0.03f)), .motion_key = extra_key(id, 901),
                   .tint = sleeve});
    const Vec3 dir = glm::normalize(ik.hand - ik.elbow);
    const Quat q = physics_interact::aim_y(dir, Quat(1.0f, 0.0f, 0.0f, 0.0f));
    Mat4 palm = glm::translate(Mat4(1.0f), ik.hand + dir * 0.05f) * glm::mat4_cast(q);
    palm = glm::scale(palm, Vec3(0.085f, 0.11f, 0.035f));
    out.push_back({.mesh = "procedural://cube", .material = ia.hand_material, .model = to_arr(palm),
                   .motion_key = extra_key(id, 902), .tint = glove});
#else
    (void)out;
#endif
}

} // namespace yr::runtime
