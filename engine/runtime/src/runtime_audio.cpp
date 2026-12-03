// ECR-G10: per-step audio environment (doppler, occlusion, reverb zones, ambience).
// yr_audio stays below yr_physics: the occlusion raycast is injected here as a callback.
#include "runtime_internal.hpp"

#include "yunreal/core/log.hpp"
#include "yunreal/ecs/components.hpp"

namespace yr::runtime {

#ifdef YR_RUNTIME_HAS_PHASE3

namespace {

/// 1 when a non-trigger collider blocks listener -> source, else 0 (v1: one ray, no partial).
/// The source's own collider is ignored by the filter; hits on the listener's own collider are
/// stepped through (convex shapes are solid, so a ray starting inside one hits at distance 0).
f32 occlusion_ray(const physics::PhysicsWorld& physics, const Vec3& listener, const Vec3& source,
                  u64 source_entity, u64 listener_entity) {
    const Vec3 d = source - listener;
    f32 remaining = glm::length(d);
    if (!(remaining > 0.05f)) {
        return 0.0f;
    }
    const Vec3 dir = d / remaining;
    Vec3 from = listener;
    // ponytail: 0.25 m steps out of the listener's collider, 8 tries (2 m); bigger listener
    // bodies would need a two-entity ignore filter in PhysicsWorld.
    for (int i = 0; i < 8 && remaining > 0.0f; ++i) {
        const auto hit = physics.raycast(from, dir, remaining,
                                         {.include_triggers = false, .ignore_user_data = source_entity});
        if (!hit) {
            return 0.0f;
        }
        if (listener_entity == 0 || hit->user_data != listener_entity) {
            return 1.0f;
        }
        const f32 advance = hit->distance + 0.25f;
        from += dir * advance;
        remaining -= advance;
    }
    return 0.0f;
}

} // namespace

Result<void> EngineRuntime::Impl::update_audio(f32 dt) {
    if (!audio_occlusion_installed) {
        // Impl is heap-owned by EngineRuntime, so `this` outlives the engine's callback.
        audio_engine.set_occlusion_query([this](const Vec3& l, const Vec3& s, u64 entity) {
            return physics_initialized ? occlusion_ray(physics_world, l, s, entity, audio_listener_entity) : 0.0f;
        });
        audio_occlusion_installed = true;
    }
    audio_listener_entity = 0;
    // Same pick as AudioEngine::sync_from_ecs: first active listener with a Transform.
    world.raw().each([&](flecs::entity e, const ecs::AudioListener& l, const ecs::Transform&) {
        if (l.active && audio_listener_entity == 0) {
            audio_listener_entity = e.id();
        }
    });
    // Audio never stops the simulation/player: bad clips, decode failures and voice limits only
    // warn (failed voices are parked by the engine, so each warns once).
    // max_voices (OutOfMemory) retries every step, so it stays silent instead of spamming.
    if (auto r = audio_engine.update(world, dt); !r && r.error().code != ErrorCode::OutOfMemory) {
        log_warn("Audio update skipped: " + describe(r.error()));
    }
    return {};
}

#endif

} // namespace yr::runtime
