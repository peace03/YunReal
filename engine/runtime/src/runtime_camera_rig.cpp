// Phase K: render-only side of the camera. The logical pose (Transform, written by the director, scripts
// or the sequencer) is read here and never written: shake, kicks, head bob, carried-camera texture,
// dutch angle, dynamic field of view, lens and comfort settings go into this frame's copies only.
#include "runtime_camera_rig.hpp"
#include "runtime_sequencer_state.hpp"

#include "yunreal/camera/framing.hpp"
#include "yunreal/ecs/transform_math.hpp"

#include <algorithm>
#include <cmath>

namespace yr::runtime {

namespace {

constexpr f32 kHeadM = 1.55f;               ///< eyes of a standing character above its origin

[[nodiscard]] f32 number(f32 v, f32 lo, f32 hi, f32 fallback) { return std::isfinite(v) ? std::clamp(v, lo, hi) : fallback; }

[[nodiscard]] flecs::entity find(ecs::World& world, const std::string& name) {
    return flecs::entity(world.raw(), name.empty() ? 0 : detail::find_scene_entity<ecs::Transform>(world, name));
}

[[nodiscard]] Vec3 position_of(flecs::entity e) { return Vec3(ecs::world_matrix(e, e.get<ecs::Transform>())[3]); }

[[nodiscard]] Vec3 vec(const std::array<f32, 3>& a) { return {a[0], a[1], a[2]}; }

/// Distance of a point to the upright segment a character stands on.
[[nodiscard]] f32 body_distance(const Vec3& p, const Vec3& feet, f32 height) {
    return glm::length(p - Vec3(feet.x, std::clamp(p.y, feet.y, feet.y + height), feet.z));
}

} // namespace

ecs::CameraLens sanitize_lens(ecs::CameraLens l) {
    const ecs::CameraLens d;
    l.focal_mm = number(l.focal_mm, 8.0f, 800.0f, d.focal_mm);
    l.f_stop = number(l.f_stop, 0.7f, 64.0f, d.f_stop);
    l.focus_m = number(l.focus_m, 0.05f, 1.0e4f, d.focus_m);
    l.focus_pull_s = number(l.focus_pull_s, 0.0f, 30.0f, d.focus_pull_s);
    l.shutter_angle_deg = number(l.shutter_angle_deg, 0.0f, 360.0f, d.shutter_angle_deg);
    return l;
}

ecs::CameraRig sanitize_rig(ecs::CameraRig r) {
    const ecs::CameraRig d;
    camera::Move move{};
    if (!camera::parse_move(r.move, move)) r.move = d.move;
    if (r.clock != "real") r.clock = "game";
    r.move_strength = number(r.move_strength, 0.0f, 4.0f, d.move_strength);
    r.dutch_deg = number(r.dutch_deg, -45.0f, 45.0f, 0.0f);
    r.head_bob = number(r.head_bob, 0.0f, 1.0f, 0.0f);
    r.vibration_deg = number(r.vibration_deg, 0.0f, 5.0f, 0.0f);
    r.vibration_hz = number(r.vibration_hz, 0.1f, 60.0f, d.vibration_hz);
    r.dash_fov_deg = number(r.dash_fov_deg, 0.0f, 40.0f, 0.0f);
    r.dash_speed_mps = number(r.dash_speed_mps, 0.1f, 200.0f, d.dash_speed_mps);
    r.aim_fov_deg = number(r.aim_fov_deg, -60.0f, 0.0f, d.aim_fov_deg);
    r.shake_decay = number(r.shake_decay, 0.05f, 20.0f, d.shake_decay);
    r.shake_hz = number(r.shake_hz, 0.1f, 60.0f, d.shake_hz);
    for (usize i = 0; i < 3; ++i) {
        r.shake_rotation_deg[i] = number(r.shake_rotation_deg[i], 0.0f, 30.0f, d.shake_rotation_deg[i]);
        r.shake_position_m[i] = number(r.shake_position_m[i], 0.0f, 1.0f, d.shake_position_m[i]);
    }
    r.lens = sanitize_lens(std::move(r.lens));
    return r;
}

void EngineRuntime::Impl::CameraRigRuntimeDeleter::operator()(CameraRigRuntime* p) const noexcept { delete p; }

EngineRuntime::Impl::CameraRigRuntime& EngineRuntime::Impl::ensure_camera_rig() {
    if (!camera_rig_rt) camera_rig_rt.reset(new CameraRigRuntime());
    return *camera_rig_rt;
}

flecs::entity EngineRuntime::Impl::live_camera() {
    flecs::entity out;
    world.raw().each([&](flecs::entity e, const ecs::Camera& cam, const ecs::Transform&) {
        if (!out.is_valid() || cam.primary) out = e;
    });
    return out;
}

void EngineRuntime::Impl::add_camera_impulse(const camera::Impulse& i) {
    const flecs::entity e = live_camera();
    if (!e.is_valid()) return;
    CameraRigRuntime::State& s = ensure_camera_rig().states[e.name().c_str()];
    s.shake.add(std::max(i.trauma, 0.0f));
    const camera::PostOffset& k = i.kick;
    if (std::isfinite(k.position.x + k.position.y + k.position.z + k.rotation_deg.x + k.rotation_deg.y + k.rotation_deg.z + k.fov_deg)) {
        s.kick.add({glm::clamp(k.position, Vec3(-1.0f), Vec3(1.0f)), glm::clamp(k.rotation_deg, Vec3(-45.0f), Vec3(45.0f)),
                    std::clamp(k.fov_deg, -40.0f, 40.0f)}, number(i.kick_omega, 1.0f, 200.0f, 18.0f));
    }
}

void EngineRuntime::Impl::update_camera_fade(flecs::entity camera, const ecs::Transform& tr) {
    const ecs::CameraDirector* cd = camera.is_valid() ? camera.try_get<ecs::CameraDirector>() : nullptr;
    f32 amount = 0.0f;
    std::string name;
    if (cd != nullptr && cd->enabled && cd->fade_start_m > 0.0f && std::isfinite(cd->fade_start_m) && !sequence_installed()) {
        if (const flecs::entity target = find(world, cd->target); target.is_valid()) {
            name = cd->target;
            const f32 d = body_distance(vec(tr.position), position_of(target), std::clamp(cd->pivot_height, 0.0f, 5.0f));
            amount = camera::near_fade(d, cd->fade_start_m, std::max(number(cd->fade_end_m, 0.0f, 10.0f, 0.3f), 0.0f));
            // First frame of a scene that uses the fade: draws the target through the fade pipelines with
            // nothing cut, so that they are not compiled in the middle of a fight.
            if (ensure_camera_rig().fade_warm.insert(name).second) amount = std::max(amount, 1.0e-6f);
        }
    }
    if (!camera_rig_rt) return;
    std::string& faded = camera_rig_rt->faded;
    if (!faded.empty() && (faded != name || amount <= 0.0f)) {
        if (const flecs::entity old = find(world, faded); old.is_valid()) old.remove<ecs::CameraFade>();
        faded.clear();
    }
    if (amount > 0.0f) {
        find(world, name).set<ecs::CameraFade>({amount});
        faded = name;
    }
}

void EngineRuntime::Impl::update_camera_rig(flecs::entity entity, ecs::Transform& tr, ecs::Camera& cam,
                                            ecs::CameraOffset& offset, render::PostFxSettings& post, f32 aspect) {
    if (!entity.is_valid()) return;
    update_camera_fade(entity, tr);
    const ecs::CameraRig* authored = entity.try_get<ecs::CameraRig>();
    if (authored != nullptr && !authored->enabled) authored = nullptr;
    const SequenceOptics seq = sequence_optics();
    const camera::Comfort comfort = camera::sanitize(camera_comfort);
    if (authored == nullptr && !camera_rig_rt && !seq.any && comfort == camera::Comfort{}) return;

    CameraRigRuntime& rt = ensure_camera_rig();
    const ecs::CameraRig rig = sanitize_rig(authored != nullptr ? *authored : ecs::CameraRig{});
    const std::string name = entity.name().c_str();
    const bool live = capture_camera == 0 || entity == live_camera();
    CameraRigRuntime::State& s = rt.states[name];
    // Game and real time of this frame. Without a host clock the simulation is the only clock there is.
    const f32 sim_dt = rt.last_sim_time < 0.0f ? 0.0f : std::clamp(sim_time_seconds - rt.last_sim_time, 0.0f, 0.25f);
    rt.last_sim_time = sim_time_seconds;
    const f32 game_dt = camera_clock.host ? camera_clock.game_dt : sim_dt;
    const f32 real_dt = !camera_clock.host ? sim_dt : camera_clock.game_dt > 0.0f ? camera_clock.real_dt : 0.0f; // paused = still
    const f32 dt = rig.clock == "real" ? real_dt : game_dt;
    s.clock += dt;
    // Share of the gameplay camera: 0 in a cutscene, back to 1 while it blends out.
    const f32 share = seq.gameplay;

    // Walker: ground speed for the bob and the dash.
    std::string walker = rig.walker;
    const ecs::CameraDirector* cd = entity.try_get<ecs::CameraDirector>();
    if (walker.empty() && cd != nullptr) walker = cd->target;
    bool grounded = true;
    if (const flecs::entity w = find(world, walker); w.is_valid() && (rig.head_bob > 0.0f || rig.dash_fov_deg > 0.0f)) {
        const Vec3 p = position_of(w);
        f32 speed = s.walker_speed;
        if (const auto* cs = w.try_get<ecs::CharacterState>()) {
            speed = glm::length(Vec2(cs->velocity[0], cs->velocity[2]));
            grounded = cs->grounded;
        } else if (s.walker_init && game_dt > 0.0f) {
            const Vec3 d = p - s.walker_position;
            const f32 v = glm::length(Vec2(d.x, d.z)) / game_dt;
            speed = v < 60.0f ? camera::damp(s.walker_speed, v, 12.0f, game_dt) : s.walker_speed; // not a teleport
        }
        s.walker_speed = speed;
        if (game_dt > 0.0f || !s.walker_init) s.walker_position = p;
        s.walker_init = true;
    } else {
        s.walker_speed = 0.0f;
        s.walker_init = false;
    }

    // Layer 1: what the player's shake setting scales.
    const camera::ShakeConfig shake{.decay = rig.shake_decay, .frequency_hz = rig.shake_hz,
                                    .max_rotation_deg = vec(rig.shake_rotation_deg), .max_position_m = vec(rig.shake_position_m)};
    s.shake.advance(dt, shake);
    s.kick.advance(dt);
    camera::Move move{};
    (void)camera::parse_move(seq.move.empty() ? rig.move : seq.move, move);
    camera::PostOffset sum = s.shake.sample(shake);
    sum += s.kick.sample();
    sum += camera::move_offset(move, s.clock, seq.move.empty() ? rig.move_strength * share : seq.move_strength);
    sum += camera::vibration_offset(s.clock, rig.vibration_hz, rig.vibration_deg * share);
    sum = sum.scaled(comfort.shake);
    // Layer 2: head bob.
    const camera::HeadBobConfig bob;
    s.bob.advance(rig.head_bob > 0.0f ? s.walker_speed : 0.0f, grounded, game_dt, bob);
    sum += s.bob.sample(bob).scaled(rig.head_bob * comfort.head_bob * share);
    // Layer 3: dash and aim.
    const f32 dash = std::clamp((s.walker_speed / rig.dash_speed_mps - 1.0f) * 4.0f, 0.0f, 1.0f);
    s.fov.advance(rig.dash_fov_deg * dash + (rig.aim ? rig.aim_fov_deg : 0.0f), comfort.fov_kick_cap_deg, 10.0f, game_dt);
    sum.fov_deg += s.fov.value() * share;
    sum.rotation_deg.z += rig.dutch_deg * share;

    // Lens.
    const bool perspective = cam.projection == "perspective";
    ecs::CameraLens lens = rig.lens;
    if (s.authored_fov <= 0.0f) s.authored_fov = cam.fov_deg;
    if (lens.enabled && perspective) {
        const f32 f = camera::vertical_fov_deg(lens.focal_mm, aspect);
        cam.fov_deg += (f - cam.fov_deg) * share;
    } else if (comfort.fov_deg > 0.0f && live && share >= 1.0f && (cd == nullptr || !cd->enabled) && perspective) {
        // No director: keep the ratio to the authored view, so that script zooms still work.
        const f32 k = std::tan(glm::radians(comfort.fov_deg) * 0.5f) / std::tan(glm::radians(std::clamp(s.authored_fov, 5.0f, 150.0f)) * 0.5f);
        cam.fov_deg = glm::degrees(2.0f * std::atan(k * std::tan(glm::radians(cam.fov_deg) * 0.5f)));
    }
    if (perspective && sum.fov_deg != 0.0f) cam.fov_deg = std::clamp(cam.fov_deg + sum.fov_deg, 5.0f, 150.0f);

    // Focus and shutter: the cutscene's own, else the rig's. A gameplay lens opens up as the cutscene ends.
    const Mat4 rot = ecs::euler_yxz_deg_to_mat4(tr.rotation_euler_deg);
    const Vec3 forward(rot * Vec4(0.0f, 0.0f, -1.0f, 0.0f));
    const auto depth_of = [&](const std::string& id) -> std::optional<f32> {
        const flecs::entity e = find(world, id);
        if (!e.is_valid()) return std::nullopt;
        const Vec3 p = position_of(e) + Vec3(0.0f, e.has<ecs::SkinnedCharacter>() ? kHeadM : 0.0f, 0.0f);
        return std::max(glm::dot(p - vec(tr.position), forward), 0.05f);
    };
    rt.lens_active = false;
    if (seq.f_stop > 0.0f || seq.shutter_angle_deg >= 0.0f) {
        lens = {.enabled = true, .f_stop = seq.f_stop, .focus_m = depth_of(seq.focus_entity).value_or(seq.focus_m),
                .shutter_angle_deg = seq.shutter_angle_deg, .depth_of_field = seq.f_stop > 0.0f};
        s.focus.set(lens.focus_m);
        s.focus_key.clear();
        rt.lens_active = true;
    } else if (lens.enabled && share > 0.0f) {
        const std::optional<f32> followed = depth_of(lens.focus_entity);
        const f32 want = followed.value_or(lens.focus_m);
        const std::string key = followed ? "@" + lens.focus_entity : std::to_string(lens.focus_m);
        if (s.focus_key.empty()) s.focus.set(want);
        else if (s.focus_key != key) s.focus.pull(want, lens.focus_pull_s);
        else s.focus.retarget(want);
        s.focus_key = key;
        s.focus.advance(game_dt);
        lens.f_stop /= std::max(share, 0.01f);
        rt.lens_active = true;
    } else {
        s.focus_key.clear();
    }
    if (rt.lens_active) {
        ecs::PostProcessVolume& v = post.volume;
        v.sensor_height_mm = camera::sensor_height_mm(aspect);
        if (lens.depth_of_field) {
            v.dof_enabled = true;
            v.aperture_f_stop = lens.f_stop;
            v.focus_distance_m = s.focus.distance_m();
        }
        if (lens.shutter_angle_deg >= 0.0f) {
            v.motion_blur_enabled = lens.shutter_angle_deg > 0.0f;
            v.shutter_angle_deg = lens.shutter_angle_deg;
        }
    }

    // Comfort: vignette while the camera moves or turns fast.
    if (const Vec3 p = vec(tr.position); game_dt > 0.0f) {
        const f32 step = glm::length(p - s.camera_position);
        if (s.camera_init && step < 5.0f) { // a cut is not a movement
            s.camera_speed = camera::damp(s.camera_speed, step / game_dt, 6.0f, game_dt);
            s.camera_turn = camera::damp(s.camera_turn, std::abs(camera::delta_deg(s.camera_yaw, tr.rotation_euler_deg[1])) / game_dt, 6.0f, game_dt);
        }
        s.camera_position = p;
        s.camera_yaw = tr.rotation_euler_deg[1];
        s.camera_init = true;
    }
    rt.vignette = live ? camera::speed_vignette(s.camera_speed, s.camera_turn, comfort.speed_vignette) * share : 0.0f;
    if (rt.vignette > 0.0f) post.vignette_intensity = std::min(post.vignette_intensity + rt.vignette, 1.0f);

    for (usize i = 0; i < 3; ++i) {
        const auto c = static_cast<glm::length_t>(i);
        offset.position[i] += sum.position[c];
        offset.rotation_deg[i] += sum.rotation_deg[c];
    }
    if (comfort.horizon_lock) {
        // Pitch and yaw join the pose angles: in camera space a yaw of a tilted camera would roll it.
        tr.rotation_euler_deg = {std::clamp(tr.rotation_euler_deg[0] + offset.rotation_deg[0], -89.9f, 89.9f),
                                 tr.rotation_euler_deg[1] + offset.rotation_deg[1], 0.0f};
        offset.rotation_deg = {0.0f, 0.0f, 0.0f};
    }
    if (live) {
        rt.live = name;
        rt.last = sum;
        rt.lens = lens;
        rt.fov_deg = cam.fov_deg;
        rt.aspect = aspect;
        rt.focus_m = s.focus.distance_m();
    }
}

// ---------------------------------------------------------------- public API

void EngineRuntime::set_camera_frame_time(f32 game_dt, f32 real_dt) noexcept {
    if (!impl_ || !std::isfinite(game_dt) || !std::isfinite(real_dt)) return;
    impl_->camera_clock = {.game_dt = std::clamp(game_dt, 0.0f, 0.25f), .real_dt = std::clamp(real_dt, 0.0f, 0.25f), .host = true};
}

void EngineRuntime::add_camera_impulse(const camera::Impulse& impulse) {
    if (impl_) impl_->add_camera_impulse(impulse);
}

void EngineRuntime::set_camera_comfort(const camera::Comfort& comfort) noexcept {
    if (impl_) impl_->camera_comfort = camera::sanitize(comfort);
}

camera::Comfort EngineRuntime::camera_comfort() const noexcept {
    return impl_ ? impl_->camera_comfort : camera::Comfort{};
}

} // namespace yr::runtime
