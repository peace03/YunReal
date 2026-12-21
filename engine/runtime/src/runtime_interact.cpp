// Item 194 (Phase C1): runtime glue of the tactile interaction layer (physics_interact), collision
// impact audio (PhysicsWorld::impacts -> proc:impact one-shots) and render interpolation between the
// last two fixed steps. Scenes without Interactable / Interactor / ImpactAudio skip all of it, and
// interpolation is off by default, so existing scenes step and render bit-identically.

#include "runtime_internal.hpp"

#include "yunreal/ecs/transform_math.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <format>

namespace yr::runtime {

namespace {

[[nodiscard]] std::string label_of(const flecs::world& w, u64 id) {
    if (id == 0) return {};
    const flecs::entity e(w, id);
    if (!e.is_alive()) return {};
    if (const char* name = e.name().c_str(); name != nullptr && name[0] != '\0') return std::string(name);
    return "#" + std::to_string(id);
}

[[nodiscard]] f64 ms_since(std::chrono::steady_clock::time_point t0) {
    return std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now() - t0).count();
}

[[nodiscard]] bool same_transform(const ecs::Transform& a, const ecs::Transform& b) noexcept {
    return a.position == b.position && a.rotation_euler_deg == b.rotation_euler_deg && a.scale == b.scale;
}

} // namespace

void EngineRuntime::set_interaction_input(const InteractionInput& input, u32 steps) {
    if (!impl_) return;
    impl_->interaction_input = input;
    impl_->interaction_input_steps = steps;
    impl_->interaction_input_pending = true;
}

InteractionInfo EngineRuntime::interaction_info(bool take_events) {
    InteractionInfo info;
    if (!impl_) return info;
    Impl& m = *impl_;
    info.impacts_played = m.impacts_played;
    info.impacts_limited = m.impacts_limited;
    info.interact_ms = m.interact_ms;
    info.impact_audio_ms = m.impact_audio_ms;
    info.impact_audio_ms_max = m.impact_audio_ms_max;
    info.render_interpolation = m.render_interpolation;
    info.render_alpha = m.render_alpha;
    info.events = m.interaction_events;
    if (take_events) m.interaction_events.clear();
#ifdef YR_RUNTIME_HAS_PHASE3
    const auto& s = m.interaction.status();
    const flecs::world& w = m.world.raw();
    info.active = m.interaction_in_scene;
    info.interactor = label_of(w, s.interactor);
    info.hovered = label_of(w, s.hovered);
    if (s.hovered != 0) {
        if (const auto* it = flecs::entity(w, s.hovered).try_get<ecs::Interactable>()) info.hovered_kind = it->kind;
    }
    info.grabbed = label_of(w, s.grabbed);
    info.captures_mouse = s.captures_mouse;
    info.mechanisms = static_cast<u32>(m.interaction.mechanism_count());
    info.hand = {s.hand.x, s.hand.y, s.hand.z};
    info.grab_separation_m = s.grab.separation_m;
    info.grab_force_n = s.grab.force_n;
    m.world.raw().each([&](flecs::entity e, const ecs::Interactable& it) {
        info.interactables.push_back({.entity = label_of(w, e.id()), .kind = it.kind, .value = it.value, .done = it.done});
    });
    if (m.machines_in_scene) {
        const auto& ms = m.machines.stats();
        info.machines = {.doors = ms.doors, .pistons = ms.pistons, .cables = ms.cables,
                         .cable_particles = ms.cable_particles, .cable_contacts = ms.cable_contacts,
                         .cable_max_stretch = ms.cable_max_stretch, .cable_non_finite = ms.cable_non_finite,
                         .cables_sleeping = ms.cables_sleeping, .cable_candidates = ms.cable_candidates,
                         .cable_rms_speed = ms.cable_rms_speed, .machines_ms = ms.machines_ms, .cables_ms = ms.cables_ms};
        m.world.raw().each([&](flecs::entity e, const ecs::PressureDoor& pd) {
            info.machines.pressure_doors.push_back(
                {.entity = label_of(w, e.id()), .state = pd.state, .open_fraction = pd.open_fraction});
        });
    }
#endif
    return info;
}

bool EngineRuntime::interaction_captures_mouse() const noexcept {
#ifdef YR_RUNTIME_HAS_PHASE3
    return impl_ && impl_->interaction_in_scene && impl_->interaction.status().captures_mouse;
#else
    return false;
#endif
}

void EngineRuntime::set_render_interpolation(bool enabled) noexcept {
    if (!impl_) return;
    impl_->render_interpolation = enabled;
#ifdef YR_RUNTIME_HAS_PHASE3
    if (!enabled) impl_->interp_samples.clear();
#endif
}

void EngineRuntime::set_render_alpha(f32 alpha) noexcept {
    if (!impl_) return;
    impl_->render_alpha = std::isfinite(alpha) ? std::clamp(alpha, 0.0f, 1.0f) : 1.0f;
}

#ifdef YR_RUNTIME_HAS_PHASE3

void EngineRuntime::Impl::reset_interaction() {
    interaction.reset();
    machines.reset();
    machines_in_scene = false;
    ai.reset(); // item 196
    ai_in_scene = false;
    ai_failed = false;
    impact_events_on = false;
    impact_cfg.reset();
    impact_tokens = -1.0f;
    interp_samples.clear();
}

void EngineRuntime::Impl::interaction_begin_call() {
    interact_ms = 0.0;
    impact_audio_ms = 0.0;
    if (!physics_initialized) {
        interaction_in_scene = false;
        machines_in_scene = false;
        ai_in_scene = false;
        impact_cfg.reset();
        return;
    }
    machines_begin_call(); // item 195
    ai_begin_call();       // item 196
    const flecs::world& w = world.raw();
    const bool had = interaction_in_scene;
    interaction_in_scene = w.count<ecs::Interactable>() > 0 || w.count<ecs::Interactor>() > 0;
    if (had && !interaction_in_scene) interaction.clear(physics_world);
    if (interaction_input_pending) {
        interaction.set_frame_input({.grab_held = interaction_input.grab_held,
                                     .grab_pressed = interaction_input.grab_pressed,
                                     .throw_pressed = interaction_input.throw_pressed,
                                     .drag_dx = interaction_input.drag_dx,
                                     .drag_dy = interaction_input.drag_dy},
                                    interaction_input_steps);
        interaction_input_pending = false;
    }

    impact_cfg.reset();
    if (audio_initialized && w.count<ecs::ImpactAudio>() > 0) {
        w.each([&](const ecs::ImpactAudio& ia) {
            if (!impact_cfg && ia.enabled && std::isfinite(ia.min_impulse) && std::isfinite(ia.full_impulse)) impact_cfg = ia;
        });
    }
    if (impact_cfg && !impact_events_on && impact_cfg->clip.starts_with("proc:")) {
        // Warm-up when impacts turn on (scene load): one silent voice takes the first-voice setup
        // cost (~0.1 ms) here instead of on the first hit's frame.
        audio::VoiceDesc silent;
        silent.volume = 0.0f;
        (void)audio_engine.play_clip(impact_cfg->clip, silent);
    }
    if (impact_cfg || impact_events_on) {
        physics_world.set_impact_events({.enabled = impact_cfg.has_value(),
                                         .min_impulse = impact_cfg ? (std::max)(impact_cfg->min_impulse, 0.0f) : 0.5f,
                                         .max_per_step = 64});
        impact_events_on = impact_cfg.has_value();
    }
}

Result<void> EngineRuntime::Impl::interaction_pre_physics(f32 dt) {
    if (render_interpolation) {
        interp_samples.clear();
        world.raw().each([&](flecs::entity e, const ecs::Transform& t, const ecs::RigidBody& rb) {
            if (rb.motion_type == "dynamic") interp_samples.push_back({.entity = e.id(), .rotation = true, .prev = t, .cur = t});
        });
        world.raw().each([&](flecs::entity e, const ecs::Transform& t, const ecs::CharacterController&) {
            interp_samples.push_back({.entity = e.id(), .rotation = false, .prev = t, .cur = t});
        });
    }
    if (auto r = machines_pre_physics(); !r) return r; // item 195: no-op without machines
    if (!interaction_in_scene) return {};
    const auto t0 = std::chrono::steady_clock::now();
    if (auto r = interaction.sync_from_ecs(world, physics_world); !r) return std::unexpected(r.error());
    auto r = interaction.pre_step(world, physics_world, dt);
    interact_ms += ms_since(t0);
    return r;
}

void EngineRuntime::Impl::interaction_post_physics(f32 dt) {
    flecs::world& w = world.raw();
    if (render_interpolation) {
        for (auto& s : interp_samples) {
            const flecs::entity e(w, s.entity);
            if (e.is_alive()) {
                if (const auto* t = e.try_get<ecs::Transform>()) s.cur = *t;
            }
        }
    }
    if (interaction_in_scene) {
        const auto t0 = std::chrono::steady_clock::now();
        interaction.post_step(world, physics_world, dt);
        constexpr usize kMaxEvents = 64;
        for (const auto& ev : interaction.events()) {
            if (interaction_events.size() >= kMaxEvents) interaction_events.erase(interaction_events.begin());
            interaction_events.push_back({.kind = physics_interact::to_string(ev.kind),
                                          .entity = label_of(w, ev.entity),
                                          .value = ev.value});
        }
        interaction.clear_events();
        interact_ms += ms_since(t0);
    }
    machines_post_physics(dt); // item 195: no-op without machines
    ai_post_physics(dt);       // item 196: no-op without AI components
    if (!impact_cfg || !audio_initialized) return;

    const auto t0 = std::chrono::steady_clock::now();
    const ecs::ImpactAudio& ia = *impact_cfg;
    const f32 now = sim_time_seconds + dt;
    // Token bucket: max_per_second sustained, a quarter second of burst.
    const f32 rate = static_cast<f32>((std::max)(ia.max_per_second, 1u));
    const f32 burst = (std::max)(1.0f, rate * 0.25f);
    impact_tokens = impact_tokens < 0.0f ? burst : (std::min)(burst, impact_tokens + (now - impact_token_time) * rate);
    impact_token_time = now;
    // At most three voices per step (~0.025 ms of main-thread voice setup each, warm): the loudest hits
    // of a pile-up carry it, the rest count as limited.
    constexpr u32 kMaxImpactsPerStep = 3;
    u32 played_this_step = 0;
    for (const physics::ContactImpact& im : physics_world.impacts()) { // strongest first
        if (!(im.impulse >= ia.min_impulse)) continue;
        if (impact_tokens < 1.0f || played_this_step >= kMaxImpactsPerStep) {
            ++impacts_limited;
            continue;
        }
        impact_tokens -= 1.0f;
        const f32 span = (std::max)(ia.full_impulse - ia.min_impulse, 1e-3f);
        const f32 strength = std::clamp((im.impulse - ia.min_impulse) / span, 0.0f, 1.0f);
        audio::VoiceDesc d;
        d.position = im.point;
        d.volume = ia.volume;
        d.max_distance = 40.0f;
        std::string clip = ia.clip;
        if (clip.starts_with("proc:impact")) {
            // Quantized so equal hits reuse equal ids; size follows the heavier body (1 kg ~ 0.15).
            f32 mass = 0.0f;
            for (const physics::BodyHandle h : {im.body_a, im.body_b}) {
                if (h.is_valid()) mass = (std::max)(mass, physics_world.body_mass(h).value_or(physics::BodyMassInfo{}).mass);
            }
            const f32 size = std::clamp(std::log10(1.0f + mass) * 0.5f, 0.0f, 1.0f);
            char sep = clip.find('?') == std::string::npos ? '?' : '&';
            if (clip.find("strength=") == std::string::npos) {
                clip += std::format("{}strength={:.2f}", sep, std::round(strength * 12.0f) / 12.0f);
                sep = '&';
            }
            if (clip.find("size=") == std::string::npos) {
                clip += std::format("{}size={:.2f}", sep, std::round(size * 8.0f) / 8.0f);
                sep = '&';
            }
            if (clip.find("seed=") == std::string::npos) clip += std::format("{}seed={}", sep, impacts_played % 8u);
        } else if (clip.starts_with("modal:")) {
            // Item 219: modal synthesis takes the contact as continuous values (no quantisation):
            // impulse (N*s), approach speed (m/s), the heavier body's mass (kg) and its collider size (m).
            f32 mass = 0.0f, size = 0.0f;
            for (const auto& [h, user] : {std::pair{im.body_a, im.user_a}, std::pair{im.body_b, im.user_b}}) {
                if (!h.is_valid()) continue;
                const f32 mb = physics_world.body_mass(h).value_or(physics::BodyMassInfo{}).mass;
                if (mb <= mass) continue;
                mass = mb;
                const flecs::entity e(w, user);
                if (user != 0 && e.is_alive()) {
                    if (const auto* c = e.try_get<ecs::Collider>()) {
                        size = c->shape == "sphere" ? 2.0f * c->radius
                               : c->shape == "capsule" ? c->height + 2.0f * c->radius
                                                       : 2.0f * (std::max)({c->half_extents[0], c->half_extents[1], c->half_extents[2]});
                    }
                }
            }
            char sep = clip.find('?') == std::string::npos ? '?' : '&';
            const auto add = [&](std::string_view key, std::string value) {
                if (clip.find(std::string(key) + "=") != std::string::npos) return;
                clip += std::format("{}{}={}", sep, key, value);
                sep = '&';
            };
            add("impulse", std::format("{:.4g}", im.impulse));
            add("speed", std::format("{:.4g}", im.normal_speed));
            if (mass > 0.0f) add("mass", std::format("{:.4g}", mass));
            if (size > 0.0f) add("size", std::format("{:.4g}", size));
            add("seed", std::to_string(impacts_played + 1));
            d.volume *= 0.35f + 0.65f * strength; // the synthesis already scales with the impulse
        } else {
            d.volume *= 0.15f + 0.85f * strength; // file / tone clips: impulse sets the gain
        }
        if (auto r = audio_engine.play_clip(clip, d); r) {
            ++impacts_played;
            ++played_this_step;
        }
    }
    impact_audio_ms += ms_since(t0);
    impact_audio_ms_max = (std::max)(impact_audio_ms_max, impact_audio_ms);
}

#endif

void EngineRuntime::Impl::apply_render_interpolation() {
    interp_applied = false;
#ifdef YR_RUNTIME_HAS_PHASE3
    if (!render_interpolation || interp_samples.empty() || render_alpha >= 1.0f) return;
    const f32 a = render_alpha;
    flecs::world& w = world.raw();
    for (auto& s : interp_samples) {
        s.applied = false;
        const flecs::entity e(w, s.entity);
        if (!e.is_alive()) continue;
        const auto* now = e.try_get<ecs::Transform>();
        if (now == nullptr || !same_transform(*now, s.cur)) continue; // moved since the step: leave it
        ecs::Transform t = s.cur;
        for (int i = 0; i < 3; ++i) t.position[i] = s.prev.position[i] + (s.cur.position[i] - s.prev.position[i]) * a;
        if (s.rotation && s.prev.rotation_euler_deg != s.cur.rotation_euler_deg) {
            const Quat q = glm::slerp(ecs::euler_yxz_deg_to_quat(s.prev.rotation_euler_deg),
                                      ecs::euler_yxz_deg_to_quat(s.cur.rotation_euler_deg), a);
            t.rotation_euler_deg = ecs::quat_to_euler_yxz_deg(q);
        }
        e.set<ecs::Transform>(t);
        s.applied = true;
        interp_applied = true;
    }
#endif
}

void EngineRuntime::Impl::restore_render_interpolation() {
#ifdef YR_RUNTIME_HAS_PHASE3
    if (!interp_applied) return;
    flecs::world& w = world.raw();
    for (auto& s : interp_samples) {
        const flecs::entity e(w, s.entity);
        if (s.applied && e.is_alive() && e.has<ecs::Transform>()) e.set<ecs::Transform>(s.cur);
        s.applied = false;
    }
    interp_applied = false;
#endif
}

} // namespace yr::runtime
