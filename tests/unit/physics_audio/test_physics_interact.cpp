// Item 194 (Phase C1): joints, impact events, island sleep, CCD and the tactile mechanisms.
#include "yunreal/physics/physics_world.hpp"
#include "yunreal/physics_interact/grab.hpp"
#include "yunreal/physics_interact/mechanism.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <numbers>

using namespace yr;
using namespace yr::physics;
using namespace yr::physics_interact;
using Catch::Approx;

namespace {

constexpr f32 kDt = 1.0f / 60.0f;
constexpr f32 kPi = std::numbers::pi_v<f32>;

BodyHandle box(PhysicsWorld& w, Vec3 c, Vec3 half, const char* motion = "static", f32 mass = 1.0f) {
    BodyDesc d;
    d.body.motion_type = motion;
    d.body.mass = mass;
    d.collider.shape = "box";
    d.collider.half_extents = {half.x, half.y, half.z};
    d.position = c;
    auto h = w.create_body(d);
    REQUIRE(h.has_value());
    return *h;
}

void floor_of(PhysicsWorld& w) { box(w, Vec3(0, -0.5f, 0), Vec3(30, 0.5f, 30)); }

void steps(PhysicsWorld& w, int n) {
    for (int i = 0; i < n; ++i) REQUIRE(w.step(kDt).has_value());
}

/// Drives a grab for `frames` frames toward hand(t) (t = seconds).
template <class F>
void drive(PhysicsWorld& w, GrabConstraint& g, int frames, F hand) {
    for (int i = 0; i < frames && g.active(); ++i) {
        g.set_hand_target(hand(static_cast<f32>(i + 1) * kDt));
        REQUIRE(g.pre_step(w, 0, 1, kDt).has_value());
        REQUIRE(w.step(kDt).has_value());
        g.post_step(w, kDt);
    }
}

} // namespace

TEST_CASE("Hinge door opens within its limits and friction holds it", "[physics][interact][door]") {
    PhysicsWorld w;
    REQUIRE(w.initialize().has_value());
    floor_of(w);
    // 1 m x 2 m door panel centered at (0.5, 1.05, 0), hinge line x = 0 (vertical).
    const BodyHandle door = box(w, Vec3(0.5f, 1.05f, 0.0f), Vec3(0.5f, 1.0f, 0.025f), "dynamic", 25.0f);
    Mechanism m;
    REQUIRE(m.create(w, {.kind = MechanismKind::Door, .body = door, .pivot = Vec3(0, 1.05f, 0), .axis = Vec3(0, 1, 0),
                         .limit_min = 0.0f, .limit_max = 1.75f, .friction = 4.0f})
                .has_value());
    GrabConstraint g;
    REQUIRE(g.begin(w, door, Vec3(0.9f, 1.0f, 0.0f), {}).has_value());
    // Pull the handle around the hinge toward +z, then far beyond the open limit.
    drive(w, g, 120, [](f32 t) {
        const f32 a = (std::min)(t * 1.5f, 2.6f);
        return Vec3(0.9f * std::cos(a), 1.0f, -0.9f * std::sin(a));
    });
    for (int i = 0; i < 5; ++i) (void)m.update(w, kDt, true, 0.0f);
    CHECK(m.state().value <= 1.75f + 0.05f);
    CHECK(m.state().value > 1.3f);
    CHECK(m.state().done);
    g.end(w);
    steps(w, 10);
    (void)m.update(w, kDt, false, 0.0f);
    const f32 rest = m.state().value;
    steps(w, 120); // friction torque 4 N*m holds the released door
    (void)m.update(w, kDt, false, 0.0f);
    CHECK(std::abs(m.state().value - rest) < 0.05f);
}

TEST_CASE("Slider drawer stops at its limit", "[physics][interact][drawer]") {
    PhysicsWorld w;
    REQUIRE(w.initialize().has_value());
    floor_of(w);
    const BodyHandle drawer = box(w, Vec3(0, 0.8f, 0), Vec3(0.25f, 0.1f, 0.25f), "dynamic", 6.0f);
    Mechanism m;
    REQUIRE(m.create(w, {.kind = MechanismKind::Drawer, .body = drawer, .pivot = Vec3(0, 0.8f, 0), .axis = Vec3(0, 0, 1),
                         .limit_min = 0.0f, .limit_max = 0.4f, .friction = 5.0f})
                .has_value());
    GrabConstraint g;
    REQUIRE(g.begin(w, drawer, Vec3(0, 0.8f, 0.25f), {}).has_value());
    drive(w, g, 90, [](f32 t) { return Vec3(0.05f * t, 0.8f, 0.25f + 1.2f * t); });
    (void)m.update(w, kDt, true, 0.0f);
    CHECK(m.state().value == Approx(0.4f).margin(0.02f));
    const auto s = w.body_state(drawer);
    REQUIRE(s.has_value());
    CHECK(std::abs(s->position.x) < 0.01f); // the slider keeps it on its axis
    CHECK(m.state().done);
}

TEST_CASE("Valve turn counting: angle unwrapping vs angular velocity integration", "[physics][interact][valve]") {
    PhysicsWorld w;
    REQUIRE(w.initialize().has_value());
    const BodyHandle wheel = box(w, Vec3(0, 1.2f, 0), Vec3(0.2f, 0.2f, 0.03f), "dynamic", 3.0f);
    Mechanism m;
    REQUIRE(m.create(w, {.kind = MechanismKind::Valve, .body = wheel, .pivot = Vec3(0, 1.2f, 0), .axis = Vec3(0, 0, 1),
                         .friction = 0.0f, .target_turns = 2.5f})
                .has_value());
    // 3 turns at 1 turn/s (velocity re-applied every step: no friction / damping drift).
    bool done_event = false;
    for (int i = 0; i < 180; ++i) {
        REQUIRE(w.set_body_velocity(wheel, Vec3(0), Vec3(0, 0, 2.0f * kPi)).has_value());
        REQUIRE(w.step(kDt).has_value());
        const MechanismEvent ev = m.update(w, kDt, false, 0.0f);
        done_event = done_event || ev == MechanismEvent::ValveDone;
    }
    INFO("unwrapped " << m.state().value << " integrated " << m.valve_turns_integrated());
    CHECK(m.state().value == Approx(3.0f).margin(0.01f));
    CHECK(m.valve_turns_integrated() == Approx(3.0f).margin(0.05f));
    CHECK(done_event);
    CHECK(m.state().done);
}

TEST_CASE("Cable plug snaps into its socket and is pulled out again", "[physics][interact][cable]") {
    PhysicsWorld w;
    REQUIRE(w.initialize().has_value());
    floor_of(w);
    const BodyHandle plug = box(w, Vec3(0, 1.0f, 0), Vec3(0.03f, 0.03f, 0.06f), "dynamic", 0.3f);
    Mechanism m;
    const Vec3 socket(0.8f, 1.3f, -0.4f);
    REQUIRE(m.create(w, {.kind = MechanismKind::CablePlug, .body = plug, .cable_anchor = Vec3(0, 1.0f, 0.5f),
                         .cable_length_m = 1.6f, .socket = socket, .snap_radius_m = 0.08f})
                .has_value());
    GrabConstraint g;
    REQUIRE(g.begin(w, plug, Vec3(0, 1.0f, 0), {}).has_value());
    bool plugged = false;
    for (int i = 0; i < 120 && !plugged; ++i) {
        const f32 t = (std::min)(1.0f, static_cast<f32>(i) / 60.0f);
        g.set_hand_target(glm::mix(Vec3(0, 1.0f, 0), socket, t));
        REQUIRE(g.pre_step(w, 0, 1, kDt).has_value());
        REQUIRE(w.step(kDt).has_value());
        g.post_step(w, kDt);
        plugged = m.update(w, kDt, true, g.stats().separation_m) == MechanismEvent::Plugged;
    }
    REQUIRE(plugged);
    g.end(w);
    steps(w, 60);
    (void)m.update(w, kDt, false, 0.0f);
    CHECK(m.state().connected);
    CHECK(glm::length(w.body_state(plug)->position - socket) < 0.01f); // welded, no sag
    // Pull it out: the weld resists until the hand is 0.25 m away, then unplugs.
    REQUIRE(g.begin(w, plug, socket, {}).has_value());
    MechanismEvent ev = MechanismEvent::None;
    for (int i = 0; i < 60 && ev != MechanismEvent::Unplugged; ++i) {
        g.set_hand_target(socket + Vec3(0, 0, 0.02f * static_cast<f32>(i)));
        REQUIRE(g.pre_step(w, 0, 1, kDt).has_value());
        REQUIRE(w.step(kDt).has_value());
        g.post_step(w, kDt);
        ev = m.update(w, kDt, true, g.stats().separation_m);
    }
    CHECK(ev == MechanismEvent::Unplugged);
    CHECK_FALSE(m.state().connected);
}

TEST_CASE("Impact events are off by default and scale with the impact", "[physics][interact][impact]") {
    for (const f32 drop : {0.5f, 2.0f}) {
        PhysicsWorld w;
        REQUIRE(w.initialize().has_value());
        floor_of(w);
        box(w, Vec3(0, 0.25f + drop, 0), Vec3(0.25f), "dynamic", 4.0f);
        u32 off_events = 0;
        for (int i = 0; i < 10; ++i) {
            REQUIRE(w.step(kDt).has_value());
            off_events += static_cast<u32>(w.impacts().size());
        }
        CHECK(off_events == 0);
        w.set_impact_events({.enabled = true, .min_impulse = 0.5f});
        f32 first = 0.0f;
        f32 speed = 0.0f;
        for (int i = 0; i < 90 && first == 0.0f; ++i) {
            REQUIRE(w.step(kDt).has_value());
            if (!w.impacts().empty()) {
                first = w.impacts()[0].impulse;
                speed = w.impacts()[0].normal_speed;
            }
        }
        // j = m v (restitution 0) with v = sqrt(2 g h) at contact (predictive contacts fire a bit early).
        const f32 v = std::sqrt(2.0f * 9.81f * drop);
        INFO("drop " << drop << " impulse " << first << " speed " << speed);
        CHECK(first == Approx(4.0f * v).epsilon(0.2));
    }
}

TEST_CASE("Resting piles fall asleep (island sleep)", "[physics][interact][sleep]") {
    PhysicsWorld w;
    REQUIRE(w.initialize().has_value());
    floor_of(w);
    for (int i = 0; i < 20; ++i) {
        box(w, Vec3(0.3f * static_cast<f32>(i % 4), 0.25f + 0.55f * static_cast<f32>(i / 4), 0.0f), Vec3(0.12f),
            "dynamic", 2.0f);
    }
    steps(w, 30);
    CHECK(w.stats().active_bodies > 0);
    steps(w, 600);
    const PhysicsStats s = w.stats();
    INFO("active " << s.active_bodies << " of " << s.dynamic_bodies);
    CHECK(s.active_bodies == 0);
}

TEST_CASE("CCD props do not tunnel through a thin wall", "[physics][interact][ccd]") {
    for (const bool ccd : {false, true}) {
        PhysicsWorld w;
        REQUIRE(w.initialize().has_value());
        box(w, Vec3(0, 1, 0), Vec3(0.02f, 1.0f, 1.0f)); // 4 cm wall at x = 0
        BodyDesc d;
        d.body.gravity_factor = 0.0f;
        d.collider.shape = "sphere";
        d.collider.radius = 0.04f;
        d.position = Vec3(-2, 1, 0);
        d.motion.ccd = ccd;
        auto ball = w.create_body(d);
        REQUIRE(ball.has_value());
        REQUIRE(w.set_body_velocity(*ball, Vec3(40, 0, 0), Vec3(0)).has_value());
        steps(w, 30);
        const f32 x = w.body_state(*ball)->position.x;
        INFO("ccd " << ccd << " x " << x);
        if (ccd) CHECK(x < 0.0f);
    }
}

TEST_CASE("Destroying a jointed body removes its joints", "[physics][interact][lifetime]") {
    PhysicsWorld w;
    REQUIRE(w.initialize().has_value());
    const BodyHandle a = box(w, Vec3(0, 2, 0), Vec3(0.2f), "dynamic");
    auto j = w.create_constraint({.kind = ConstraintKind::Point, .body_b = a, .point_a = Vec3(0, 2.5f, 0)});
    REQUIRE(j.has_value());
    CHECK(w.stats().constraints == 1);
    w.destroy_body(a);
    CHECK(w.stats().constraints == 0);
    CHECK_FALSE(w.constraint_state(*j).has_value());
    steps(w, 2);
}

TEST_CASE("A mechanism rebuilt on a loaded pose keeps its value and limits", "[physics][interact][save]") {
    PhysicsWorld w;
    REQUIRE(w.initialize().has_value());
    // Drawer saved 0.3 m open (limits 0..0.4): the body is already at z = 0.3.
    const BodyHandle drawer = box(w, Vec3(0, 0.8f, 0.3f), Vec3(0.25f, 0.1f, 0.25f), "dynamic", 6.0f);
    Mechanism m;
    REQUIRE(m.create(w, {.kind = MechanismKind::Drawer, .body = drawer, .pivot = Vec3(0, 0.8f, 0.3f), .axis = Vec3(0, 0, 1),
                         .limit_min = 0.0f, .limit_max = 0.4f, .friction = 0.0f, .initial_value = 0.3f, .initial_done = true})
                .has_value());
    CHECK(m.state().done);
    const auto push = [&](f32 v) {
        for (int i = 0; i < 90; ++i) {
            REQUIRE(w.set_body_velocity(drawer, Vec3(0, 0, v), Vec3(0)).has_value());
            REQUIRE(w.step(kDt).has_value());
            (void)m.update(w, kDt, false, 0.0f);
        }
    };
    push(0.0f);
    CHECK(m.state().value == Approx(0.3f).margin(0.02f));
    push(1.0f); // the open limit is still 0.4 m, not 0.3 + 0.4
    CHECK(m.state().value == Approx(0.4f).margin(0.03f));
    push(-1.0f); // and it still closes to 0
    CHECK(m.state().value == Approx(0.0f).margin(0.03f));
    CHECK_FALSE(m.state().done);
}
