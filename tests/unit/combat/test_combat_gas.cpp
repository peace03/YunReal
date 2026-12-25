// Phase I-2 (2): hierarchical tags, attributes (base vs modifiers), effects and abilities, and the
// JSON balancing tables.
#include "combat_test_util.hpp"

using namespace yr;
using namespace yr::combat;
using namespace yr::combat::test;
using Catch::Matchers::ContainsSubstring;

TEST_CASE("hierarchical tags answer for their parents", "[combat][gas]") {
    Duel d(3.0f);
    const u16 stun = d.world->tables().effect("HitStun");
    REQUIRE(d.world->apply_effect(d.grunt, stun));
    CHECK(d.tag(d.grunt, "State.Stunned.Hit"));
    CHECK(d.tag(d.grunt, "State.Stunned"));
    CHECK(d.tag(d.grunt, "State"));
    CHECK_FALSE(d.tag(d.grunt, "State.Invulnerable"));
    d.world->remove_effect(d.grunt, stun);
    CHECK_FALSE(d.tag(d.grunt, "State.Stunned"));
    CHECK_FALSE(d.tag(d.grunt, "State"));
}

TEST_CASE("modifiers layer on the base value and never change it", "[combat][gas]") {
    Duel d(3.0f);
    const u16 rally = d.world->tables().effect("Rally");
    REQUIRE(d.world->apply_effect(d.hero, rally));
    REQUIRE(d.world->apply_effect(d.hero, rally)); // refresh, not stack
    CHECK(d.world->attribute(d.hero, kAttackPower) == 1.5f);
    CHECK(d.world->base_attribute(d.hero, kAttackPower) == 1.0f);
    d.steps(6 * 60);
    CHECK(d.world->attribute(d.hero, kAttackPower) == 1.0f);
    CHECK_FALSE(d.tag(d.hero, "State.Buff.Rally"));
}

TEST_CASE("instant, duration and periodic effects", "[combat][gas]") {
    Duel d(3.0f);
    const Tables& t = d.world->tables();
    REQUIRE(d.world->apply_effect(d.grunt, t.effect("Burn")));
    d.steps(29);
    CHECK(d.health(d.grunt) == 80.0f);
    d.steps(1);
    CHECK(d.health(d.grunt) == 77.0f); // first period after 0.5 s
    d.steps(90);
    CHECK(d.health(d.grunt) == 68.0f); // 4 periods, then expired
    CHECK_FALSE(d.tag(d.grunt, "State.Debuff"));
    d.steps(60);
    CHECK(d.health(d.grunt) == 68.0f);
    REQUIRE(d.world->apply_effect(d.grunt, t.effect("Heal")));
    CHECK(d.health(d.grunt) == 80.0f); // clamped to MaxHealth
}

TEST_CASE("abilities: cooldown, cost, cancel window and stun cancel", "[combat][gas]") {
    Duel d(6.0f);
    CHECK(d.use(d.hero, "LightSlash") == ActivateResult::Activated);
    CHECK(d.world->attribute(d.hero, kStamina) == 90.0f);
    CHECK(d.use(d.hero, "HeavySlash") == ActivateResult::Busy); // before cancel_after_s = 0.25
    d.steps(15);
    CHECK(d.use(d.hero, "HeavySlash") == ActivateResult::Activated); // cancels the light attack
    CHECK(d.count(EventType::Cancelled) == 1u);
    d.steps(45); // the swing is over (41 ticks), its 60-tick cooldown is not
    CHECK(d.use(d.hero, "HeavySlash") == ActivateResult::Cooldown);
    d.steps(30);
    CHECK(d.use(d.hero, "HeavySlash") == ActivateResult::Activated);
    d.steps(60);
    CHECK(d.world->attribute(d.hero, kStamina) == 40.0f);
    d.steps(10);
    CHECK(d.use(d.hero, "Fireball") == ActivateResult::Activated);
    d.steps(60);
    CHECK(d.use(d.hero, "HeavySlash") == ActivateResult::Cost); // 10 stamina left

    CHECK(d.use(d.hero, "LightSlash") == ActivateResult::Activated);
    REQUIRE(d.world->apply_effect(d.hero, d.world->tables().effect("HitStun")));
    d.steps(1);
    CHECK(d.world->actor(d.hero)->active_slot == kNone);
    CHECK(d.use(d.hero, "LightSlash") != ActivateResult::Activated);
    CHECK(d.use(d.grunt, "Dodge") == ActivateResult::NotOwned);
}

TEST_CASE("combat tables reject typos, unknown references and out-of-range values", "[combat][tables]") {
    const auto error_of = [](const char* json) {
        const auto r = parse_tables(json);
        REQUIRE_FALSE(r.has_value());
        return describe(r.error());
    };
    CHECK_THAT(error_of(R"({"tik_rate": 60})"), ContainsSubstring("unknown_key"));
    CHECK_THAT(error_of(R"({"effects": [{"name": "A", "grants": ["State.Nope"]}]})"), ContainsSubstring("unknown tag"));
    CHECK_THAT(error_of(R"({"abilities": [{"name": "A", "projectile": "x"}]})"), ContainsSubstring("unknown projectile"));
    CHECK_THAT(error_of(R"({"projectiles": [{"name": "p", "speed": 1e9}]})"), ContainsSubstring("out of range"));
    CHECK_THAT(error_of(R"({"effects": [{"name": "p", "type": "periodic"}]})"), ContainsSubstring("period_s"));
    CHECK_THAT(error_of("{"), ContainsSubstring("not valid"));
}
