// Phase I-2 (3): damage pipeline (i-frames, hitstop, knockback), fixed pools, zero heap, determinism.
#include "combat_test_util.hpp"

#include "yunreal/core/heap_stats.hpp"

#include <cmath>
#include <vector>

using namespace yr;
using namespace yr::combat;
using namespace yr::combat::test;

TEST_CASE("a swing hits once: damage, multiplier, defense, stun, i-frames", "[combat][damage]") {
    Duel d(1.3f);
    REQUIRE(d.use(d.hero, "LightSlash") == ActivateResult::Activated);
    d.steps(40);
    REQUIRE(d.count(EventType::Hit) == 1u);
    Event hit{};
    for (u64 i = 0; i < d.world->event_count(); ++i) {
        if (d.world->event(i).type == EventType::Hit) hit = d.world->event(i);
    }
    const HurtboxDef& box = d.world->tables().actors[d.world->tables().actor("Grunt")].hurtboxes.items[hit.hurtbox];
    CHECK(std::abs(hit.value - 12.0f * box.multiplier * 100.0f / 125.0f) < 1e-4f);
    CHECK(std::abs(d.health(d.grunt) - (80.0f - hit.value)) < 1e-4f);
}

TEST_CASE("hitstop freezes attacker and victim, then knockback plays out", "[combat][damage]") {
    Duel d(1.3f);
    REQUIRE(d.use(d.hero, "HeavySlash") == ActivateResult::Activated);
    u32 guard = 0;
    while (d.count(EventType::Hit) == 0 && ++guard < 60) d.world->step();
    REQUIRE(d.count(EventType::Hit) == 1u);
    const u32 stop = d.world->actor(d.grunt)->hitstop;
    CHECK(stop == 10u); // 0.16 s
    CHECK(d.world->actor(d.hero)->hitstop == stop);
    const Vec3 at_hit = d.world->actor(d.grunt)->position;
    const u32 elapsed = d.world->actor(d.hero)->active_elapsed;
    CHECK(d.use(d.hero, "LightSlash") == ActivateResult::Frozen);
    d.steps(stop);
    CHECK(d.world->actor(d.grunt)->position.z == at_hit.z);
    CHECK(d.world->actor(d.hero)->active_elapsed == elapsed);
    d.steps(60);
    const f32 push = d.world->actor(d.grunt)->position.z - at_hit.z;
    CHECK(push > 1.0f); // 14 m/s with drag 6 /s plus a 4 m/s pop-up
    CHECK(d.world->actor(d.grunt)->position.y == 0.0f);
}

TEST_CASE("i-frames: a dodge avoids the swing and hit reaction ignores a follow-up", "[combat][damage]") {
    Duel d(1.3f);
    REQUIRE(d.use(d.hero, "Dodge") == ActivateResult::Activated);
    d.world->set_yaw(d.hero, 0.0f);
    REQUIRE(d.use(d.grunt, "LightSlash") == ActivateResult::Activated);
    d.steps(40);
    CHECK(d.health(d.hero) == 100.0f);

    Duel e(1.3f);
    REQUIRE(e.world->apply_effect(e.grunt, e.world->tables().effect("HitIFrames")));
    REQUIRE(e.use(e.hero, "LightSlash") == ActivateResult::Activated);
    e.steps(40);
    CHECK(e.health(e.grunt) == 80.0f);
    CHECK(e.count(EventType::Evaded) == 1u);
    CHECK(e.count(EventType::Hit) == 0u);
}

TEST_CASE("a fireball hits, burns and can kill; the dead ignore further hits", "[combat][damage]") {
    Duel d(8.0f);
    REQUIRE(d.use(d.hero, "Fireball") == ActivateResult::Activated);
    d.steps(60);
    CHECK(d.count(EventType::Hit) == 1u);
    CHECK(d.health(d.grunt) < 80.0f - 15.0f);
    CHECK(d.tag(d.grunt, "State.Debuff.Burning"));
    for (u32 i = 0; i < 8; ++i) {
        REQUIRE(d.world->spawn_projectile(d.world->tables().projectile("Fireball"), {0.0f, 1.0f, 1.0f},
                                          {0.0f, 0.0f, 1.0f}, d.hero));
        d.steps(90);
    }
    CHECK(d.tag(d.grunt, "State.Dead"));
    CHECK(d.count(EventType::Died) == 1u);
    CHECK(d.health(d.grunt) == 0.0f);
    CHECK_FALSE(d.world->apply_effect(d.grunt, d.world->tables().effect("Heal")));
}

TEST_CASE("pools are fixed: cosmetics recycle, projectiles are refused", "[combat][pool]") {
    Pool<int, 4> pool;
    const auto first = pool.spawn(1);
    for (int i = 0; i < 3; ++i) REQUIRE(pool.spawn(i));
    CHECK_FALSE(pool.spawn(9));
    CHECK(pool.stats().rejected == 1u);
    REQUIRE(pool.spawn(10, true));
    CHECK(pool.stats().recycled == 1u);
    CHECK(pool.get(first) == nullptr); // stale handle after recycling
    CHECK(pool.stats().live == 4u);
}

namespace {

/// A crowded brawl that uses every system: 32 actors, abilities, projectiles, deaths, respawns.
u64 brawl(CombatWorld& w, const Tables& t, u32 ticks) {
    ActorHandle actors[32];
    for (u32 i = 0; i < 32; ++i) {
        const f32 x = static_cast<f32>(i % 8) * 1.2f - 4.2f;
        const f32 z = static_cast<f32>(i / 8) * 1.4f;
        actors[i] = w.add_actor(t.actor((i / 8) % 2 == 0 ? "Hero" : "Grunt"), {x, 0.0f, z}, (i / 8) % 2 == 0 ? 0.0f : 180.0f);
    }
    w.add_wall({{-6.0f, 0.0f, 6.0f}, {6.0f, 3.0f, 6.2f}});
    const u16 abilities[] = {t.ability("LightSlash"), t.ability("HeavySlash"), t.ability("Fireball"),
                             t.ability("Dodge"), t.ability("Rally")};
    const u16 regen = t.effect("StaminaRegen");
    const u16 heal = t.effect("Heal");
    const u16 arrow = t.projectile("Arrow");
    for (const ActorHandle a : actors) w.apply_effect(a, regen);
    for (u32 tick = 0; tick < ticks; ++tick) {
        const u32 i = tick % 32;
        w.activate(actors[i], abilities[(tick / 7) % 5]);
        w.apply_effect(actors[(i + 5) % 32], heal);
        w.set_move(actors[i], {0.0f, 0.0f, i % 2 == 0 ? 1.0f : -1.0f});
        w.spawn_projectile(arrow, {-5.0f, 1.0f, static_cast<f32>(tick % 5)}, {1.0f, 0.0f, 0.0f}, actors[0]);
        w.step();
    }
    return w.state_hash();
}

} // namespace

TEST_CASE("10,000 ticks of a 32-actor brawl perform zero heap allocations", "[combat][heap]") {
    REQUIRE(core::heap_tracking_installed());
    const Tables& t = sample_tables();
    auto world = std::make_unique<CombatWorld>(t);
    core::set_heap_tracking_enabled(true);
    const auto probe = core::heap_counters();
    { std::vector<int> v(100); CHECK(v.size() == 100u); }
    const bool counts = core::heap_counters().allocations > probe.allocations;
    const auto before = core::heap_counters();
    brawl(*world, t, 10'000);
    const auto after = core::heap_counters();
    core::set_heap_tracking_enabled(false);
    CHECK(counts); // the counter does see allocations
    CHECK(after.allocations - before.allocations == 0u);
    CHECK(after.bytes - before.bytes == 0u);
    const PoolStats& p = world->projectiles().stats();
    WARN("brawl: ticks 10000, events " << world->event_count() << ", projectiles spawned " << p.spawned << " peak "
                                       << p.peak << " rejected " << p.rejected << ", vfx spawned "
                                       << world->vfx().stats().spawned << " recycled " << world->vfx().stats().recycled
                                       << ", decals recycled " << world->decals().stats().recycled
                                       << ", heap allocations " << after.allocations - before.allocations);
    CHECK(world->event_count() > 500u);
}

TEST_CASE("the simulation is deterministic", "[combat][determinism]") {
    const Tables& t = sample_tables();
    auto a = std::make_unique<CombatWorld>(t);
    auto b = std::make_unique<CombatWorld>(t);
    CHECK(brawl(*a, t, 600) == brawl(*b, t, 600));
}
