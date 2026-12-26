// Phase K: combat events as camera impulses.
#include "combat_test_util.hpp"

#include "yunreal/combat/camera_feedback.hpp"

using namespace yr;
using namespace yr::combat;
using namespace yr::combat::test;

TEST_CASE("A landed and a received hit shake the camera, someone else's does not", "[combat][camera]") {
    Duel d;
    REQUIRE(d.use(d.hero, "LightSlash") == ActivateResult::Activated);
    for (u32 i = 0; i < 60 && d.count(EventType::Hit) == 0; ++i) d.steps(1);
    REQUIRE(d.count(EventType::Hit) == 1);
    Event hit;
    for (u64 i = 0; i < d.world->event_count(); ++i) {
        if (d.world->event(i).type == EventType::Hit) hit = d.world->event(i);
    }
    const Vec3 camera(0.0f, 1.6f, -3.0f);
    const auto dealt = camera_impulse(hit, hit.source, camera, 180.0f);
    const auto taken = camera_impulse(hit, hit.target, camera, 180.0f);
    REQUIRE(dealt.has_value());
    REQUIRE(taken.has_value());
    CHECK(dealt->trauma > 0.22f);
    CHECK(taken->trauma > dealt->trauma);
    CHECK(taken->trauma <= 0.6f);
    CHECK(taken->kick.rotation_deg.x > 0.0f); // from the front: the view tips up
    CHECK_FALSE(camera_impulse(hit, 63u, camera, 180.0f).has_value());

    Event wall{.type = EventType::WallImpact, .source = 40, .position = camera + Vec3(3.0f, 0.0f, 0.0f)};
    CHECK(camera_impulse(wall, 63u, camera, 0.0f)->trauma > 0.0f);
    wall.position.x += 20.0f;
    CHECK_FALSE(camera_impulse(wall, 63u, camera, 0.0f).has_value());
}
