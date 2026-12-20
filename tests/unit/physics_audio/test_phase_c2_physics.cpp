// Item 195 (Phase C2): object layers, CCD tiers, enhanced internal edges, XPBD cables (micro
// vibration, broad phase reuse), pressure doors (slider motors) and the rig math. Lines starting
// with "C2METRIC" are measurements copied into docs/experiments/phase_c2/LOG.md.
#include "yunreal/physics/physics_world.hpp"
#include "yunreal/physics_interact/machine_world.hpp"
#include "yunreal/physics_interact/rig_math.hpp"
#include "yunreal/physics_interact/xpbd_cable.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <glm/gtc/matrix_transform.hpp>

#include <chrono>
#include <cmath>
#include <cstdio>

using namespace yr;
using namespace yr::physics;
using namespace yr::physics_interact;
using Catch::Approx;

namespace {

constexpr f32 kDt = 1.0f / 60.0f;

BodyHandle box(PhysicsWorld& w, Vec3 c, Vec3 half, const char* motion = "static", std::string group = {}) {
    BodyDesc d;
    d.body.motion_type = motion;
    d.collider.shape = "box";
    d.collider.half_extents = {half.x, half.y, half.z};
    d.collider.group = std::move(group);
    d.position = c;
    auto h = w.create_body(d);
    REQUIRE(h.has_value());
    return *h;
}

void steps(PhysicsWorld& w, int n) {
    for (int i = 0; i < n; ++i) REQUIRE(w.step(kDt).has_value());
}

[[nodiscard]] f64 ms_since(std::chrono::steady_clock::time_point t0) {
    return std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now() - t0).count();
}

/// Floor of `n` x `n` separate 1 m tile boxes (top at y = 0), one instance each: a static compound
/// whose sub-shape seams are where ghost contacts snag sliding bodies.
MeshProvider tile_provider(int n) {
    return [n](std::string_view key) -> std::shared_ptr<const MeshColliderSource> {
        if (key != "tiles") return nullptr;
        auto src = std::make_shared<MeshColliderSource>();
        MeshColliderMesh m;
        for (int i = 0; i < 8; ++i) m.positions.emplace_back((i & 1) ? 0.5f : -0.5f, (i & 2) ? 0.0f : -0.2f, (i & 4) ? 0.5f : -0.5f);
        const u32 quads[6][4] = {{0, 2, 3, 1}, {4, 5, 7, 6}, {0, 1, 5, 4}, {2, 6, 7, 3}, {0, 4, 6, 2}, {1, 3, 7, 5}};
        for (const auto& q : quads) m.indices.insert(m.indices.end(), {q[0], q[1], q[2], q[0], q[2], q[3]});
        src->meshes.push_back(std::move(m));
        const f32 o = -0.5f * static_cast<f32>(n - 1);
        for (int z = 0; z < n; ++z) {
            for (int x = 0; x < n; ++x) {
                src->instances.push_back({.mesh_index = 0,
                                          .transform = glm::translate(Mat4(1.0f), Vec3(o + static_cast<f32>(x), 0.0f, o + static_cast<f32>(z)))});
            }
        }
        return src;
    };
}

} // namespace

TEST_CASE("Object layers follow the collision matrix", "[physics][c2][layers]") {
    PhysicsWorld w;
    REQUIRE(w.initialize().has_value());
    box(w, Vec3(0, -0.5f, 0), Vec3(10, 0.5f, 10)); // STATIC floor
    box(w, Vec3(0, 0.5f, 0), Vec3(0.5f), "dynamic"); // DYNAMIC_PROP crate resting on the floor
    // DEBRIS collides with STATIC only: it falls through the crate and lands on the floor.
    const BodyHandle debris = box(w, Vec3(0, 3, 0), Vec3(0.1f), "dynamic", "debris");
    // INTERACTABLE behaves like a prop: it lands on the crate.
    const BodyHandle inter = box(w, Vec3(0.2f, 3, 0.2f), Vec3(0.1f), "dynamic", "interactable");
    steps(w, 180);
    CHECK(w.body_state(debris)->position.y == Approx(0.1f).margin(0.03f));
    CHECK(w.body_state(inter)->position.y == Approx(1.1f).margin(0.05f));
    BodyDesc bad;
    bad.collider.group = "nonsense";
    CHECK_FALSE(w.create_body(bad).has_value());
}

TEST_CASE("CCD tiers: discrete tunnels at projectile speed, LinearCast does not", "[physics][c2][ccd]") {
    for (const bool ccd : {false, true}) {
        u32 tunneled = 0;
        constexpr u32 kThrows = 20;
        for (u32 i = 0; i < kThrows; ++i) {
            PhysicsWorld w;
            REQUIRE(w.initialize().has_value());
            box(w, Vec3(0, 1, 0), Vec3(0.02f, 1.0f, 1.0f)); // 4 cm bulkhead plate at x = 0
            BodyDesc d;
            d.body.gravity_factor = 0.0f;
            d.collider.shape = "sphere";
            d.collider.radius = 0.03f;
            d.position = Vec3(-2.0f - 0.013f * static_cast<f32>(i), 1, 0);
            d.motion.ccd = ccd;
            auto ball = w.create_body(d);
            REQUIRE(ball.has_value());
            REQUIRE(w.set_body_velocity(*ball, Vec3(20.0f + 6.0f * static_cast<f32>(i), 0, 0), Vec3(0)).has_value());
            steps(w, 40);
            if (w.body_state(*ball)->position.x > 0.0f) ++tunneled;
        }
        std::printf("C2METRIC ccd=%d tunneled=%u/%u (20-134 m/s, r 3 cm, 4 cm plate)\n", ccd ? 1 : 0, tunneled, kThrows);
        if (ccd) CHECK(tunneled == 0);
        else CHECK(tunneled > 0);
    }
}

TEST_CASE("Enhanced internal edge removal on a static tiled floor", "[physics][c2][edges]") {
    f32 enhanced_kept[2] = {0.0f, 0.0f};
    for (const char* shape : {"box", "sphere"})
    for (const bool enhanced : {false, true}) {
        PhysicsWorld w;
        REQUIRE(w.initialize().has_value());
        w.set_mesh_provider(tile_provider(40));
        BodyDesc floor;
        floor.body.motion_type = "static";
        floor.collider.shape = "mesh";
        floor.collider.friction = 0.0f;
        floor.collider.enhanced_edges = enhanced;
        floor.mesh_key = "tiles";
        REQUIRE(w.create_body(floor).has_value());
        // A box sliding diagonally across many triangle seams (friction 0: speed should hold).
        BodyDesc d;
        d.collider.shape = shape;
        d.collider.half_extents = {0.25f, 0.25f, 0.25f};
        d.collider.radius = 0.2f;
        d.collider.friction = shape == std::string("sphere") ? 0.6f : 0.0f;
        d.body.linear_damping = 0.0f;
        d.body.angular_damping = 0.0f;
        d.body.allow_sleeping = false;
        d.position = Vec3(-15, shape == std::string("sphere") ? 0.2f : 0.25f, -15);
        auto b = w.create_body(d);
        REQUIRE(b.has_value());
        const Vec3 v0(7.0f, 0.0f, 3.0f);
        REQUIRE(w.set_body_velocity(*b, v0, Vec3(0)).has_value());
        f32 max_up = 0.0f;
        f32 max_ang = 0.0f;
        const auto t0 = std::chrono::steady_clock::now();
        for (int i = 0; i < 240; ++i) {
            REQUIRE(w.step(kDt).has_value());
            const auto s = w.body_state(*b);
            max_up = (std::max)(max_up, s->linear_velocity.y);
            max_ang = (std::max)(max_ang, glm::length(s->angular_velocity));
        }
        const f64 ms = ms_since(t0) / 240.0;
        const auto s = w.body_state(*b);
        const f32 kept = glm::length(Vec3(s->linear_velocity.x, 0, s->linear_velocity.z)) / glm::length(v0);
        std::printf("C2METRIC tiles %s enhanced_edges=%d max_up_mps=%.4f max_ang_rps=%.4f speed_kept=%.4f step_ms=%.4f\n",
                    shape, enhanced ? 1 : 0, max_up, max_ang, kept, ms);
        if (enhanced) CHECK(max_up < 0.05f);
        if (shape == std::string("box")) enhanced_kept[enhanced ? 1 : 0] = kept;
    }
    CHECK(enhanced_kept[1] >= enhanced_kept[0] - 0.01f);
}

TEST_CASE("XPBD cable hangs without stretch or vibration, then sleeps", "[physics][c2][cable]") {
    for (const u32 sleep_steps : {0u, 30u}) {
        XpbdCable c;
        c.reset({.segments = 24, .length_m = 2.0f, .substeps = 6, .sleep_steps = sleep_steps}, Vec3(0, 2, 0),
                Vec3(1.6f, 2, 0));
        XpbdCableStats st{};
        f32 worst_stretch = 0.0f;
        for (int i = 0; i < 600; ++i) {
            st = c.step(kDt, Vec3(0, 2, 0), Vec3(1.6f, 2, 0));
            REQUIRE_FALSE(st.non_finite);
            worst_stretch = (std::max)(worst_stretch, st.max_stretch);
        }
        f32 rms = 0.0f;
        for (int i = 0; i < 60; ++i) rms = (std::max)(rms, c.step(kDt, Vec3(0, 2, 0), Vec3(1.6f, 2, 0)).rms_speed);
        std::printf("C2METRIC cable sleep_steps=%u worst_stretch=%.5f rest_rms_mps=%.6f sleeping=%d\n", sleep_steps,
                    worst_stretch, rms, c.sleeping() ? 1 : 0);
        CHECK(worst_stretch < 0.08f); // fall transient from the parabolic layout to the catenary
        CHECK(c.step(kDt, Vec3(0, 2, 0), Vec3(1.6f, 2, 0)).max_stretch < 0.02f);
        CHECK(rms < 0.02f);
        if (sleep_steps > 0) CHECK(c.sleeping());
        // Moving an anchor wakes it and the chain follows.
        st = c.step(kDt, Vec3(0, 2, 0), Vec3(1.2f, 2.2f, 0));
        CHECK_FALSE(st.sleeping);
    }
}

TEST_CASE("XPBD cable drapes on a box and never tunnels; one broad phase per step", "[physics][c2][cable]") {
    for (const bool once : {false, true}) {
        ecs::World ecs_world;
        auto a = ecs_world.create_entity("A");
        a.set<ecs::Transform>({.position = {-1.0f, 2.0f, 0.0f}});
        auto b = ecs_world.create_entity("B");
        b.set<ecs::Transform>({.position = {1.0f, 2.0f, 0.0f}});
        auto blk = ecs_world.create_entity("Block");
        blk.set<ecs::Transform>({.position = {0.0f, 0.8f, 0.0f}});
        blk.set<ecs::RigidBody>({.motion_type = "static"});
        blk.set<ecs::Collider>({.shape = "box", .half_extents = {0.3f, 0.8f, 0.5f}});
        for (int k = 0; k < 40; ++k) { // clutter outside the cable bounds (broad phase rejects it)
            auto f = ecs_world.create_entity("Clutter" + std::to_string(k));
            f.set<ecs::Transform>({.position = {6.0f + static_cast<f32>(k % 8), 0.5f, static_cast<f32>(k / 8) * 2.0f}});
            f.set<ecs::RigidBody>({.motion_type = "static"});
            f.set<ecs::Collider>({.shape = "box"});
        }
        auto cable = ecs_world.create_entity("Cable");
        cable.set<ecs::Cable>({.start = "A", .end = "B", .length_m = 3.2f, .segments = 32, .radius_m = 0.015f});
        PhysicsWorld w;
        REQUIRE(w.initialize().has_value());
        REQUIRE(w.sync_from_ecs(ecs_world).has_value());
        MachineWorld m;
        m.set_cable_broadphase_once(once);
        REQUIRE(m.sync_from_ecs(ecs_world, w).has_value());
        f64 cable_ms = 0.0;
        f32 lowest_inside = 1e9f;
        for (int i = 0; i < 300; ++i) {
            REQUIRE(w.step(kDt).has_value());
            m.post_step(ecs_world, w, kDt);
            cable_ms += m.stats().cables_ms;
            for (const auto& cr : m.cables()) {
                for (const Vec3& p : cr.points) {
                    if (std::abs(p.x) < 0.28f && std::abs(p.z) < 0.48f) lowest_inside = (std::min)(lowest_inside, p.y);
                }
            }
        }
        const MachineStats& s = m.stats();
        std::printf("C2METRIC cable_bp_once=%d cables_ms_avg=%.4f candidates=%u contacts=%u stretch=%.4f lowest_on_block=%.4f\n",
                    once ? 1 : 0, cable_ms / 300.0, s.cable_candidates, s.cable_contacts, s.cable_max_stretch,
                    lowest_inside);
        CHECK_FALSE(s.cable_non_finite);
        CHECK(lowest_inside > 1.6f - 0.03f); // rests on the block top (y 1.6), not inside it
        CHECK(s.cable_max_stretch < 0.05f);
        if (once) CHECK(s.cable_candidates <= 1);
    }
}

TEST_CASE("XPBD cable slack lying on the floor settles and sleeps", "[physics][c2][cable]") {
    // A plug cable: low anchor near the floor, the other end on a shelf, 1.4 m of slack on the ground.
    ecs::World ecs_world;
    auto a = ecs_world.create_entity("A");
    a.set<ecs::Transform>({.position = {-1.0f, 0.2f, 0.0f}});
    auto b = ecs_world.create_entity("B");
    b.set<ecs::Transform>({.position = {0.6f, 0.75f, 0.4f}});
    auto floor = ecs_world.create_entity("Floor");
    floor.set<ecs::Transform>({.position = {0.0f, -0.1f, 0.0f}});
    floor.set<ecs::RigidBody>({.motion_type = "static"});
    floor.set<ecs::Collider>({.shape = "box", .half_extents = {5.0f, 0.1f, 5.0f}});
    auto shelf = ecs_world.create_entity("Shelf"); // the plug end rests on it: the cable runs over its edge
    shelf.set<ecs::Transform>({.position = {0.6f, 0.35f, 0.4f}});
    shelf.set<ecs::RigidBody>({.motion_type = "static"});
    shelf.set<ecs::Collider>({.shape = "box", .half_extents = {0.3f, 0.35f, 0.3f}});
    auto cable = ecs_world.create_entity("Cable");
    cable.set<ecs::Cable>({.start = "A", .end = "B", .length_m = 3.2f, .segments = 28, .radius_m = 0.016f});
    PhysicsWorld w;
    REQUIRE(w.initialize().has_value());
    REQUIRE(w.sync_from_ecs(ecs_world).has_value());
    MachineWorld m;
    REQUIRE(m.sync_from_ecs(ecs_world, w).has_value());
    f32 lowest = 1e9f;
    f32 rms_late = 0.0f;
    int slept_at = -1;
    for (int i = 0; i < 900; ++i) {
        REQUIRE(w.step(kDt).has_value());
        m.post_step(ecs_world, w, kDt);
        for (const auto& cr : m.cables()) {
            for (const Vec3& p : cr.points) lowest = (std::min)(lowest, p.y);
        }
        if (i >= 600) rms_late = (std::max)(rms_late, m.stats().cable_rms_speed);
        if (slept_at < 0 && m.stats().cables_sleeping == 1) slept_at = i;
    }
    std::printf("C2METRIC cable_floor lowest=%.4f rms_after_10s=%.5f slept_at_step=%d stretch=%.4f\n", lowest, rms_late,
                slept_at, m.stats().cable_max_stretch);
    CHECK_FALSE(m.stats().cable_non_finite);
    CHECK(lowest > 0.016f - 0.006f); // rests on the floor (radius 1.6 cm), never sinks through it
    CHECK(rms_late < 0.02f);
    CHECK(slept_at >= 0);
}

TEST_CASE("Pressure door runs its sequence on slider motors", "[physics][c2][door]") {
    ecs::World ecs_world;
    auto floor = ecs_world.create_entity("Floor");
    floor.set<ecs::Transform>({.position = {0.0f, -0.5f, 0.0f}});
    floor.set<ecs::RigidBody>({.motion_type = "static"});
    floor.set<ecs::Collider>({.shape = "box", .half_extents = {10.0f, 0.5f, 10.0f}});
    for (const char* name : {"LeafA", "LeafB"}) {
        auto leaf = ecs_world.create_entity(name);
        const f32 x = name[4] == 'A' ? 0.4f : -0.4f;
        leaf.set<ecs::Transform>({.position = {x, 1.05f, 0.0f}});
        leaf.set<ecs::RigidBody>({.motion_type = "dynamic", .mass = 120.0f, .ccd = true});
        leaf.set<ecs::Collider>({.shape = "box", .half_extents = {0.4f, 1.0f, 0.05f}, .friction = 0.2f});
    }
    auto door = ecs_world.create_entity("Door");
    door.set<ecs::PressureDoor>({.leaf_a = "LeafA", .leaf_b = "LeafB", .travel_m = 0.7f, .command = "open"});
    PhysicsWorld w;
    REQUIRE(w.initialize().has_value());
    REQUIRE(w.sync_from_ecs(ecs_world).has_value());
    MachineWorld m;
    REQUIRE(m.sync_from_ecs(ecs_world, w).has_value());
    std::vector<std::string> states;
    for (int i = 0; i < 60 * 9; ++i) {
        REQUIRE(w.step(kDt).has_value());
        REQUIRE(w.sync_to_ecs(ecs_world).has_value());
        m.post_step(ecs_world, w, kDt);
        for (const auto& ev : m.events()) states.push_back(ev.state);
        m.clear_events();
    }
    const auto& pd = door.get<ecs::PressureDoor>();
    INFO("state " << pd.state << " fraction " << pd.open_fraction);
    CHECK(pd.state == "open");
    CHECK(pd.open_fraction > 0.95f);
    CHECK(states == std::vector<std::string>{"equalizing", "unlocking", "opening", "open"});
    const f32 xa = ecs_world.raw().lookup("LeafA").get<ecs::Transform>().position[0];
    CHECK(xa == Approx(1.1f).margin(0.05f));
    CHECK_FALSE(w.stats().non_finite);
}

TEST_CASE("Rig math: piston aim and two-bone IK", "[physics][c2][rig]") {
    const PistonPose p = solve_piston(Vec3(0, 0, 0), Vec3(0, 0, 2), Quat(1, 0, 0, 0));
    CHECK(p.length == Approx(2.0f));
    const Vec3 y = p.rotation * Vec3(0, 1, 0);
    CHECK(y.z == Approx(1.0f).margin(1e-4f));
    const auto ik = solve_two_bone_ik(Vec3(0), 0.32f, 0.30f, Vec3(0.4f, -0.2f, 0.1f), Vec3(0, 0, -1));
    CHECK(ik.reached);
    CHECK(glm::length(ik.elbow) == Approx(0.32f).margin(1e-4f));
    CHECK(glm::length(ik.hand - ik.elbow) == Approx(0.30f).margin(1e-4f));
    CHECK(glm::length(ik.hand - Vec3(0.4f, -0.2f, 0.1f)) < 1e-4f);
    const auto far = solve_two_bone_ik(Vec3(0), 0.32f, 0.30f, Vec3(2, 0, 0), Vec3(0, 0, -1));
    CHECK_FALSE(far.reached);
    CHECK(glm::length(far.hand) == Approx(0.62f).margin(1e-4f));
}
