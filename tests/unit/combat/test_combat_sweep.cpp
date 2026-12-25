// Phase I-2 (1): movement capsule vs hurtbox layers and swept tests that do not tunnel.
#include "combat_test_util.hpp"

#include "yunreal/core/rng.hpp"

#include <algorithm>
#include <cmath>
#include <glm/glm.hpp>

using namespace yr;
using namespace yr::combat;
using namespace yr::combat::test;

TEST_CASE("fast projectiles: swept test matches the analytic answer, discrete test tunnels", "[combat][sweep]") {
    Rng rng(7);
    u32 expected_hits = 0;
    u32 swept_hits = 0;
    u32 discrete_hits = 0;
    const Capsule target{{0.0f, 0.8f, 0.0f}, {0.0f, 1.3f, 0.0f}, 0.2f};
    for (u32 i = 0; i < 4000; ++i) {
        const f32 radius = 0.05f;
        // 500 m/s at 60 Hz: 8.3 m per tick, far larger than the 0.4 m target.
        const Vec3 from(rng.range_f32(-0.6f, 0.6f), rng.range_f32(0.2f, 1.9f), -rng.range_f32(2.0f, 6.0f));
        const Vec3 to = from + Vec3(rng.range_f32(-0.3f, 0.3f), 0.0f, 8.33f);
        const f32 gap = segment_distance(from, to, target.a, target.b) - (radius + target.radius);
        if (std::abs(gap) <= kSweepTolerance) continue; // grazing: either answer is allowed
        const bool truth = gap < 0.0f;
        const auto hit = sweep_capsules({from, from, radius}, {to, to, radius}, target, target);
        CHECK(hit.has_value() == truth);
        expected_hits += truth ? 1u : 0u;
        swept_hits += hit ? 1u : 0u;
        discrete_hits += overlaps({from, from, radius}, target) || overlaps({to, to, radius}, target) ? 1u : 0u;
    }
    INFO("expected " << expected_hits << " swept " << swept_hits << " discrete " << discrete_hits);
    CHECK(swept_hits == expected_hits);
    CHECK(expected_hits > 500);
    CHECK(discrete_hits < expected_hits / 10);
    WARN("projectile tunneling: true hits " << expected_hits << ", swept " << swept_hits << ", discrete-only "
                                            << discrete_hits);
}

TEST_CASE("the contact point lies on the surface of the second shape", "[combat][sweep]") {
    const auto hit = sweep_capsules({{-2.0f, 1.0f, 0.0f}, {-2.0f, 1.0f, 0.0f}, 0.1f},
                                    {{2.0f, 1.0f, 0.0f}, {2.0f, 1.0f, 0.0f}, 0.1f},
                                    {{0.0f, 0.5f, 0.0f}, {0.0f, 1.5f, 0.0f}, 0.3f},
                                    {{0.0f, 0.5f, 0.0f}, {0.0f, 1.5f, 0.0f}, 0.3f});
    REQUIRE(hit);
    CHECK(std::abs(hit->t - 0.4f) < 0.005f);
    CHECK(glm::length(hit->point - Vec3(-0.3f, 1.0f, 0.0f)) < 0.01f);
}

TEST_CASE("fast melee: a one-tick 180 degree swing hits everything inside the arc", "[combat][sweep]") {
    // HeavySlash geometry squeezed into one tick (14400 deg/s) against targets all around the arc.
    Tables tables = sample_tables();
    AbilityDef& swing = tables.abilities[tables.ability("HeavySlash")];
    swing.startup_ticks = 0;
    swing.active_ticks = 1;
    u32 hits = 0;
    u32 total = 0;
    u32 discrete = 0;
    for (f32 angle = -100.0f; angle <= 100.0f; angle += 5.0f) {
        for (const f32 distance : {0.9f, 1.3f, 1.8f, 2.1f}) {
            auto world = std::make_unique<CombatWorld>(tables);
            const ActorHandle hero = world->add_actor(tables.actor("Hero"), Vec3(0.0f), 0.0f);
            const f32 r = glm::radians(angle);
            const ActorHandle grunt = world->add_actor(
                tables.actor("Grunt"), Vec3(std::sin(r), 0.0f, std::cos(r)) * distance, angle + 180.0f);
            REQUIRE(world->activate(hero, tables.ability("HeavySlash")) == ActivateResult::Activated);
            world->step();
            ++total;
            hits += world->attribute(grunt, kHealth) < 80.0f ? 1u : 0u;
            // What a test of only the start and end poses would have found.
            const Actor* a = world->actor(grunt);
            bool d = false;
            for (const f32 yaw : {-120.0f, 120.0f}) {
                const f32 y = glm::radians(yaw);
                const Vec3 dir(std::sin(y), 0.0f, std::cos(y));
                const Capsule blade{Vec3(0.0f, 1.1f, 0.0f) + dir * 0.35f, Vec3(0.0f, 1.1f, 0.0f) + dir * 2.0f, 0.1f};
                for (u32 b = 0; b < 3; ++b) d = d || overlaps(blade, world->hurtbox(*a, b));
            }
            discrete += d ? 1u : 0u;
        }
    }
    WARN("melee tunneling: targets " << total << ", swept hits " << hits << ", end-pose-only hits " << discrete);
    CHECK(hits == total);
    CHECK(discrete < total / 4);
}

TEST_CASE("thin walls stop projectiles and knocked-back movement capsules", "[combat][sweep]") {
    Duel d(1.3f);
    CombatWorld& w = *d.world;
    REQUIRE(w.add_wall({{-3.0f, 0.0f, 2.2f}, {3.0f, 3.0f, 2.25f}})); // 5 cm wall
    REQUIRE(d.use(d.hero, "HeavySlash") == ActivateResult::Activated);
    d.steps(90);
    const Actor* grunt = w.actor(d.grunt);
    CHECK(grunt->position.z <= 2.2f - 0.4f + 0.01f);
    CHECK(d.health(d.grunt) < 80.0f);

    // 500 m/s arrow straight at the wall from 3 m: no target behind it may be touched.
    const ActorHandle behind = w.add_actor(w.tables().actor("Grunt"), Vec3(2.0f, 0.0f, 3.0f), 180.0f);
    REQUIRE(w.spawn_projectile(w.tables().projectile("Arrow"), {2.0f, 1.0f, -1.0f}, {0.0f, 0.0f, 1.0f}, d.hero));
    d.steps(2);
    CHECK(w.attribute(behind, kHealth) == 80.0f);
    CHECK(d.count(EventType::WallImpact) == 1u);
}

TEST_CASE("neither a swing nor a muzzle reaches through a thin wall", "[combat][sweep]") {
    Duel d(1.2f);
    REQUIRE(d.world->add_wall({{-3.0f, 0.0f, 0.55f}, {3.0f, 3.0f, 0.6f}}));
    REQUIRE(d.use(d.hero, "LightSlash") == ActivateResult::Activated);
    d.steps(40);
    CHECK(d.health(d.grunt) == 80.0f);
    CHECK(d.count(EventType::Hit) == 0u);
    d.steps(60);
    Duel e(1.6f);
    REQUIRE(e.world->add_wall({{-3.0f, 0.0f, 0.4f}, {3.0f, 3.0f, 0.45f}})); // muzzle would be at z = 0.58
    REQUIRE(e.use(e.hero, "Fireball") == ActivateResult::Activated);
    e.steps(40);
    CHECK(e.health(e.grunt) == 80.0f);
    CHECK(e.count(EventType::WallImpact) == 1u);
}

TEST_CASE("movement capsule and hurtboxes are separate layers", "[combat][layers]") {
    Duel d(0.2f); // overlapping movement capsules get separated
    d.steps(5);
    const f32 gap = d.world->actor(d.grunt)->position.z - d.world->actor(d.hero)->position.z;
    CHECK(gap >= 0.75f - 1e-3f); // capsule radii 0.35 + 0.4

    // A hitbox whose layer mask excludes every hurtbox layer passes through, although the movement
    // capsules are still there.
    Tables tables = sample_tables();
    tables.abilities[tables.ability("LightSlash")].melee.layer_mask = 2;
    auto world = std::make_unique<CombatWorld>(tables);
    const ActorHandle hero = world->add_actor(tables.actor("Hero"), Vec3(0.0f), 0.0f);
    const ActorHandle grunt = world->add_actor(tables.actor("Grunt"), Vec3(0.0f, 0.0f, 1.2f), 180.0f);
    REQUIRE(world->activate(hero, tables.ability("LightSlash")) == ActivateResult::Activated);
    for (u32 i = 0; i < 30; ++i) world->step();
    CHECK(world->attribute(grunt, kHealth) == 80.0f);
}
