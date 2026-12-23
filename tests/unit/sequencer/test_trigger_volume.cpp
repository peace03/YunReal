// Item 239 (Phase G2-c): Enter / Stay / Exit from the overlap set difference, filters, one-shot,
// cooldown and the forced Exits (teleport, destroy, disable).
#include "yunreal/sequencer/trigger_volume.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <limits>
#include <map>
#include <random>

using namespace yr;
using namespace yr::sequencer;

namespace {

constexpr f32 kDt = 1.0f / 60.0f;

struct Rig {
    TriggerWorld world;
    std::vector<TriggerVolumeDesc> volumes{{.id = 1, .center = {0.0f, 1.0f, 0.0f}, .half_extents = {1.0f, 1.0f, 1.0f}}};
    std::vector<TriggerActorDesc> actors{{.id = 10, .feet = {-3.0f, 0.0f, 0.0f}}};

    std::vector<TriggerEvent> step(f32 dt = kDt) {
        const auto e = world.update(volumes, actors, dt);
        return {e.begin(), e.end()};
    }
    /// Walks (small steps, so never a teleport) and returns what happened on the way.
    std::vector<TriggerEvent> walk(f32 to_x) {
        std::vector<TriggerEvent> all;
        while (std::abs(actors[0].feet.x - to_x) > 1.0e-3f) {
            actors[0].feet.x += std::clamp(to_x - actors[0].feet.x, -0.1f, 0.1f);
            const auto e = step();
            all.insert(all.end(), e.begin(), e.end());
        }
        return all;
    }
};

[[nodiscard]] usize count(const std::vector<TriggerEvent>& e, TriggerEventKind k) {
    return static_cast<usize>(std::ranges::count_if(e, [&](const TriggerEvent& x) { return x.kind == k; }));
}

} // namespace

TEST_CASE("Walking through a volume gives one Enter, Stays and one Exit", "[sequencer][trigger]") {
    Rig r;
    REQUIRE(r.step().empty());
    const auto e = r.walk(3.0f);
    REQUIRE(count(e, TriggerEventKind::Enter) == 1);
    REQUIRE(count(e, TriggerEventKind::Exit) == 1);
    REQUIRE(e.front().kind == TriggerEventKind::Enter);
    REQUIRE(e.back().kind == TriggerEventKind::Exit);
    REQUIRE(e.back().reason == ExitReason::Left);
    // 2.6 m of overlap at 0.1 m per step.
    REQUIRE(count(e, TriggerEventKind::Stay) >= 24);
    REQUIRE(count(e, TriggerEventKind::Stay) <= 27);
    REQUIRE(e.back().inside_s > 0.35f);
    REQUIRE_FALSE(r.world.inside(1, 10));
}

TEST_CASE("Capsule overlap is exact against rotated boxes and spheres", "[sequencer][trigger]") {
    TriggerVolumeDesc box{.center = {0.0f, 1.0f, 0.0f}, .half_extents = {2.0f, 1.0f, 0.1f}};
    TriggerActorDesc a{.feet = {1.3f, 0.0f, 1.3f}, .radius = 0.3f, .height = 1.8f};
    REQUIRE_FALSE(overlaps(box, a));
    box.rotation = glm::angleAxis(glm::radians(-45.0f), Vec3(0.0f, 1.0f, 0.0f)); // +x turns to +x+z
    REQUIRE(overlaps(box, a));
    box.rotation = glm::angleAxis(glm::radians(45.0f), Vec3(0.0f, 1.0f, 0.0f));
    REQUIRE_FALSE(overlaps(box, a));

    // A thin horizontal plate at waist height touches the capsule side, not its end points.
    const TriggerVolumeDesc plate{.center = {0.5f, 0.9f, 0.0f}, .half_extents = {0.25f, 0.01f, 0.25f}};
    REQUIRE(overlaps(plate, {.feet = {0.0f, 0.0f, 0.0f}, .radius = 0.3f}));
    REQUIRE_FALSE(overlaps(plate, {.feet = {0.0f, 0.0f, 0.0f}, .radius = 0.2f}));

    const TriggerVolumeDesc ball{.shape = TriggerShape::Sphere, .center = {0.0f, 3.0f, 0.0f}, .radius = 1.0f};
    REQUIRE_FALSE(overlaps(ball, {.feet = {0.0f, 0.0f, 0.0f}, .height = 1.9f}));
    REQUIRE(overlaps(ball, {.feet = {0.0f, 0.0f, 0.0f}, .height = 2.1f}));

    const f32 nan = std::numeric_limits<f32>::quiet_NaN();
    REQUIRE_FALSE(overlaps(ball, {.feet = {nan, 0.0f, 0.0f}}));
    REQUIRE_FALSE(overlaps({.half_extents = {nan, 1.0f, 1.0f}}, {}));
}

TEST_CASE("Tag and mask filters; losing a tag inside forces an Exit", "[sequencer][trigger]") {
    Rig r;
    r.volumes[0].require_tags = {"player", "ally"};
    r.volumes[0].exclude_tags = {"ghost"};
    r.volumes[0].mask = 0b0110u;
    r.actors[0].feet.x = 0.0f;
    REQUIRE(r.step().empty()); // no tag
    r.actors[0].tags = {"player"};
    REQUIRE(r.step().empty()); // layer 1 is not in the mask
    r.actors[0].layer = 0b0100u;
    REQUIRE(count(r.step(), TriggerEventKind::Enter) == 1);
    r.actors[0].tags.push_back("ghost");
    const auto e = r.step();
    REQUIRE(e.size() == 1);
    REQUIRE(e[0].kind == TriggerEventKind::Exit);
    REQUIRE(e[0].reason == ExitReason::Filter);
}

TEST_CASE("One-shot fires once and still closes its pair", "[sequencer][trigger]") {
    Rig r;
    r.volumes[0].one_shot = true;
    (void)r.step();
    auto e = r.walk(3.0f);
    REQUIRE(count(e, TriggerEventKind::Enter) == 1);
    REQUIRE(count(e, TriggerEventKind::Exit) == 1);
    REQUIRE(r.world.spent(1));
    REQUIRE(r.walk(-3.0f).empty());
    REQUIRE(r.world.stats().suppressed == 1);

    // A saved "spent" volume stays quiet in a new world.
    Rig loaded;
    loaded.volumes[0].one_shot = true;
    loaded.volumes[0].spent = true;
    REQUIRE(loaded.walk(3.0f).empty());
}

TEST_CASE("Cooldown ignores an overlap until its next edge", "[sequencer][trigger]") {
    Rig r;
    r.volumes[0].cooldown_s = 1.0f;
    (void)r.step();
    REQUIRE(count(r.walk(1.5f), TriggerEventKind::Enter) == 1); // Enter at x = -1.3, out again at 1.3
    REQUIRE(r.walk(0.0f).empty());                               // back inside too early
    for (int i = 0; i < 120; ++i) REQUIRE(r.step().empty());     // standing inside never becomes an Enter
    REQUIRE(r.walk(-1.5f).empty());                              // so leaving is not an Exit either
    REQUIRE(count(r.walk(0.0f), TriggerEventKind::Enter) == 1);
}

TEST_CASE("Teleport closes the pair before the destination opens", "[sequencer][trigger]") {
    Rig r;
    r.volumes.push_back({.id = 2, .center = {20.0f, 1.0f, 0.0f}});
    r.actors[0].feet.x = 0.0f;
    REQUIRE(count(r.step(), TriggerEventKind::Enter) == 1);

    SECTION("a long jump into another volume") {
        r.actors[0].feet.x = 20.0f;
        const auto e = r.step();
        REQUIRE(e.size() == 2);
        REQUIRE(e[0].volume == 1);
        REQUIRE(e[0].reason == ExitReason::Teleport);
        REQUIRE(e[1].volume == 2);
        REQUIRE(e[1].kind == TriggerEventKind::Enter);
    }
    SECTION("an explicit teleport inside the same volume") {
        r.actors[0].feet.x = 0.5f;
        r.actors[0].teleported = true;
        const auto e = r.step();
        REQUIRE(e.size() == 2);
        REQUIRE(e[0].kind == TriggerEventKind::Exit);
        REQUIRE(e[0].reason == ExitReason::Teleport);
        REQUIRE(e[1].kind == TriggerEventKind::Enter);
        r.actors[0].teleported = false;
        REQUIRE(count(r.step(), TriggerEventKind::Stay) == 1);
    }
}

TEST_CASE("Destroying or disabling either side forces the Exit", "[sequencer][trigger]") {
    Rig r;
    r.actors[0].feet.x = 0.0f;
    REQUIRE(count(r.step(), TriggerEventKind::Enter) == 1);
    ExitReason expected{};
    SECTION("actor destroyed") {
        r.actors.clear();
        expected = ExitReason::ActorDestroyed;
    }
    SECTION("volume destroyed") {
        r.volumes.clear();
        expected = ExitReason::VolumeDestroyed;
    }
    SECTION("volume disabled") {
        r.volumes[0].enabled = false;
        expected = ExitReason::VolumeDisabled;
    }
    const auto e = r.step();
    REQUIRE(e.size() == 1);
    REQUIRE(e[0].kind == TriggerEventKind::Exit);
    REQUIRE(e[0].reason == expected);
    REQUIRE(r.step().empty());
}

TEST_CASE("clear() closes everything", "[sequencer][trigger]") {
    Rig r;
    r.actors[0].feet.x = 0.0f;
    (void)r.step();
    const auto e = r.world.clear();
    REQUIRE(e.size() == 1);
    REQUIRE(e[0].reason == ExitReason::Cleared);
    REQUIRE(r.world.clear().empty());
}

TEST_CASE("Random motion: balanced events that do not depend on input order", "[sequencer][trigger]") {
    std::mt19937 rng(7);
    std::uniform_real_distribution<f32> pos(-6.0f, 6.0f);
    std::uniform_real_distribution<f32> move(-0.4f, 0.4f);
    std::vector<TriggerVolumeDesc> volumes;
    for (u64 i = 1; i <= 12; ++i) {
        volumes.push_back({.id = i, .shape = i % 3 == 0 ? TriggerShape::Sphere : TriggerShape::Box,
                           .center = {pos(rng), 1.0f, pos(rng)},
                           .rotation = glm::angleAxis(pos(rng), Vec3(0.0f, 1.0f, 0.0f)),
                           .half_extents = {1.0f, 1.0f, 2.0f}, .radius = 1.5f,
                           .one_shot = i == 5, .cooldown_s = i % 4 == 0 ? 0.5f : 0.0f});
    }
    std::vector<TriggerActorDesc> actors;
    for (u64 i = 100; i < 108; ++i) actors.push_back({.id = i, .feet = {pos(rng), 0.0f, pos(rng)}});
    TriggerWorld a;
    TriggerWorld b;
    std::map<std::pair<u64, u64>, int> open;
    for (int f = 0; f < 2000; ++f) {
        for (auto& x : actors) {
            x.feet += Vec3(move(rng), 0.0f, move(rng));
            x.feet = glm::clamp(x.feet, Vec3(-7.0f), Vec3(7.0f));
            x.teleported = rng() % 97u == 0u;
        }
        volumes[rng() % volumes.size()].enabled = rng() % 5u != 0u;
        auto shuffled_v = volumes;
        auto shuffled_a = actors;
        std::ranges::shuffle(shuffled_v, rng);
        std::ranges::shuffle(shuffled_a, rng);
        const auto ea = a.update(volumes, actors, kDt);
        const auto eb = b.update(shuffled_v, shuffled_a, kDt);
        REQUIRE(ea.size() == eb.size());
        for (usize i = 0; i < ea.size(); ++i) {
            REQUIRE((ea[i].kind == eb[i].kind && ea[i].volume == eb[i].volume && ea[i].actor == eb[i].actor));
            int& n = open[{ea[i].volume, ea[i].actor}];
            if (ea[i].kind == TriggerEventKind::Enter) REQUIRE(++n == 1);
            if (ea[i].kind == TriggerEventKind::Stay) REQUIRE(n == 1);
            if (ea[i].kind == TriggerEventKind::Exit) REQUIRE(--n == 0);
        }
    }
    REQUIRE(a.stats().enters > 200);
    (void)a.clear();
    REQUIRE(a.stats().enters == a.stats().exits);
}
