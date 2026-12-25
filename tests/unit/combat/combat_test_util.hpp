#pragma once

#include "yunreal/combat/world.hpp"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <memory>
#include <string>

namespace yr::combat::test {

inline const Tables& sample_tables() {
    static const Tables tables = [] {
        auto t = load_tables(std::string(YR_SAMPLES_DIR) + "/combat/combat_tables.json");
        if (!t) FAIL(describe(t.error()));
        return std::move(*t);
    }();
    return tables;
}

/// A hero at the origin facing +Z and a grunt `distance` m in front of it.
struct Duel {
    std::unique_ptr<CombatWorld> world = std::make_unique<CombatWorld>(sample_tables());
    ActorHandle hero;
    ActorHandle grunt;

    explicit Duel(f32 distance = 1.3f) {
        hero = world->add_actor(world->tables().actor("Hero"), Vec3(0.0f), 0.0f);
        grunt = world->add_actor(world->tables().actor("Grunt"), Vec3(0.0f, 0.0f, distance), 180.0f);
        REQUIRE(hero);
        REQUIRE(grunt);
    }
    ActivateResult use(ActorHandle who, const char* ability) {
        return world->activate(who, world->tables().ability(ability));
    }
    void steps(u32 n) {
        for (u32 i = 0; i < n; ++i) world->step();
    }
    u32 count(EventType type) const {
        u32 n = 0;
        for (u64 i = 0; i < world->event_count(); ++i) n += world->event(i).type == type ? 1u : 0u;
        return n;
    }
    f32 health(ActorHandle a) const { return world->attribute(a, kHealth); }
    bool tag(ActorHandle a, const char* name) const { return world->has_tag(a, world->tables().tag(name)); }
};

} // namespace yr::combat::test
