// Item 194 (Phase C1): constraint explosion stress test (many bodies, violent drags, jams) for both
// grab implementations. YR_PHASE_C1_RESULTS=<dir> appends one JSON line per mode to grab_stress.jsonl (LOG.md numbers).
#include "yunreal/physics/physics_world.hpp"
#include "yunreal/physics_interact/grab.hpp"
#include "yunreal/physics_interact/mechanism.hpp"

#include <catch2/catch_test_macros.hpp>

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <random>
#include <string>
#include <vector>

using namespace yr;
using namespace yr::physics;
using namespace yr::physics_interact;

namespace {

constexpr f32 kDt = 1.0f / 60.0f;

struct StressResult {
    u32 explosions = 0;      // steps with NaN, a body faster than 60 m/s or one below the floor
    f32 max_speed = 0.0f;
    f32 max_separation = 0.0f;
    f32 mean_track_error = 0.0f; // free (un-jammed) drag of a light crate
    u32 breaks = 0;
    u32 speed_clamps = 0;
    f32 step_ms_mean = 0.0f;
    f32 step_ms_max = 0.0f;
    u32 bodies = 0;
    u32 active_after_settle = 0;
};

BodyHandle box(PhysicsWorld& w, Vec3 c, Vec3 half, const char* motion, f32 mass) {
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

StressResult run_stress(GrabMode mode, bool clamped) {
    PhysicsWorld w;
    REQUIRE(w.initialize().has_value());
    w.set_impact_events({.enabled = true, .min_impulse = 0.5f});
    box(w, Vec3(0, -0.5f, 0), Vec3(30, 0.5f, 30), "static", 1.0f);
    box(w, Vec3(0, 1.5f, -3.0f), Vec3(5, 1.5f, 0.1f), "static", 1.0f); // wall for jams
    std::mt19937 rng(194);
    std::uniform_real_distribution<f32> u(0.0f, 1.0f);
    std::vector<BodyHandle> pile;
    for (int i = 0; i < 160; ++i) {
        const Vec3 half(0.06f + 0.2f * u(rng), 0.06f + 0.2f * u(rng), 0.06f + 0.2f * u(rng));
        const f32 mass = 0.2f + 20.0f * u(rng) * u(rng);
        pile.push_back(box(w, Vec3(2.0f + 0.6f * static_cast<f32>(i % 6), 0.3f + 0.55f * static_cast<f32>(i / 36),
                                   -1.5f + 0.6f * static_cast<f32>((i / 6) % 6)),
                           half, "dynamic", mass));
    }
    const BodyHandle door = box(w, Vec3(-2.5f, 1.05f, 0), Vec3(0.5f, 1.0f, 0.025f), "dynamic", 25.0f);
    const BodyHandle drawer = box(w, Vec3(-4.0f, 0.8f, 0), Vec3(0.25f, 0.1f, 0.25f), "dynamic", 6.0f);
    const BodyHandle valve = box(w, Vec3(-5.5f, 1.2f, 0), Vec3(0.2f, 0.2f, 0.03f), "dynamic", 3.0f);
    const BodyHandle crate = box(w, Vec3(0, 0.25f, 0), Vec3(0.25f), "dynamic", 2.0f);
    const BodyHandle feather = box(w, Vec3(0.8f, 0.05f, 0), Vec3(0.05f), "dynamic", 0.1f);
    Mechanism md, mr, mv;
    REQUIRE(md.create(w, {.kind = MechanismKind::Door, .body = door, .pivot = Vec3(-3.0f, 1.05f, 0), .limit_min = 0.0f,
                          .limit_max = 1.75f, .friction = 4.0f}).has_value());
    REQUIRE(mr.create(w, {.kind = MechanismKind::Drawer, .body = drawer, .pivot = Vec3(-4.0f, 0.8f, 0),
                          .axis = Vec3(0, 0, 1), .limit_min = 0.0f, .limit_max = 0.4f, .friction = 5.0f}).has_value());
    REQUIRE(mv.create(w, {.kind = MechanismKind::Valve, .body = valve, .pivot = Vec3(-5.5f, 1.2f, 0),
                          .axis = Vec3(0, 0, 1), .friction = 1.0f}).has_value());

    StressResult r;
    f32 step_ms_sum = 0.0f;
    u32 step_count = 0;
    GrabConstraint g;
    // Unclamped: no force limit, no speed clamp, no break (shows what the clamps prevent).
    const GrabSettings gs = clamped ? GrabSettings{.mode = mode, .frequency_hz = 6.0f, .max_force_n = 500.0f,
                                                   .break_distance_m = 0.9f}
                                    : GrabSettings{.mode = mode, .frequency_hz = 6.0f, .max_force_n = 1.0e7f,
                                                   .max_linear_speed = 1.0e4f, .max_angular_speed = 1.0e4f,
                                                   .break_distance_m = 1.0e4f};
    f32 track_sum = 0.0f;
    u32 track_n = 0;
    const auto run = [&](int frames, BodyHandle target, Vec3 grab_point, auto hand_of, bool track) {
        if (target.is_valid()) REQUIRE(g.begin(w, target, grab_point, gs).has_value());
        for (int f = 0; f < frames; ++f) {
            const auto t0 = std::chrono::steady_clock::now();
            if (g.active()) {
                g.set_hand_target(hand_of(f));
                REQUIRE(g.pre_step(w, 0, 1, kDt).has_value());
            }
            REQUIRE(w.step(kDt).has_value());
            const bool was = g.active();
            if (was && !g.post_step(w, kDt)) ++r.breaks;
            for (Mechanism* m : {&md, &mr, &mv}) (void)m->update(w, kDt, false, 0.0f);
            const f32 ms = std::chrono::duration<f32, std::milli>(std::chrono::steady_clock::now() - t0).count();
            step_ms_sum += ms;
            r.step_ms_max = (std::max)(r.step_ms_max, ms);
            ++step_count;
            const PhysicsStats s = w.stats();
            r.max_speed = (std::max)(r.max_speed, s.max_linear_speed);
            bool below = false;
            for (const BodyHandle b : pile) below = below || w.body_state(b)->position.y < -1.0f;
            if (s.non_finite || s.max_linear_speed > 60.0f || below) ++r.explosions;
            if (g.active()) {
                r.max_separation = (std::max)(r.max_separation, g.stats().separation_m);
                if (track && f > 30) {
                    track_sum += g.stats().separation_m;
                    ++track_n;
                }
            }
        }
        if (g.active()) {
            r.speed_clamps += g.stats().speed_clamps;
            g.end(w);
        }
    };
    // 1. settle the pile
    run(120, {}, Vec3(0), [](int) { return Vec3(0); }, false);
    // 2. smooth carry of the light crate in a circle (tracking error)
    run(240, crate, Vec3(0, 0.5f, 0), [](int f) {
        const f32 a = static_cast<f32>(f) * kDt * 2.0f;
        return Vec3(std::sin(a), 1.2f, 1.0f - std::cos(a));
    }, true);
    // 3. violent drag: the hand teleports up to 3 m every frame
    run(300, crate, w.body_state(crate)->position, [&](int) {
        return Vec3(-1.5f + 3.0f * u(rng), 0.3f + 2.0f * u(rng), -1.5f + 3.0f * u(rng));
    }, false);
    // 4. jam: push the crate through the wall to 2 m behind it and hold
    run(240, crate, w.body_state(crate)->position, [&](int f) {
        return Vec3(0, 1.0f, -3.0f - 2.0f * (std::min)(1.0f, static_cast<f32>(f) / 30.0f));
    }, false);
    // 5. feather (0.1 kg) at full force: the stiffest case for an explicit spring
    run(240, feather, w.body_state(feather)->position, [&](int f) {
        return Vec3(0.8f + 0.5f * std::sin(static_cast<f32>(f) * 0.3f), 1.0f, 0.5f * std::cos(static_cast<f32>(f) * 0.3f));
    }, false);
    // 6. wrench the door past its limits and slam it, yank the drawer, spin the valve hard
    run(180, door, Vec3(-2.1f, 1.0f, 0), [](int f) {
        const f32 a = static_cast<f32>(f) * 0.15f;
        return Vec3(-3.0f + 1.5f * std::cos(a), 1.0f, 1.5f * std::sin(a));
    }, false);
    run(120, drawer, Vec3(-4.0f, 0.8f, 0.25f), [](int f) {
        return Vec3(-4.0f, 0.8f, 0.25f + ((f / 10) % 2 == 0 ? 2.0f : -1.0f));
    }, false);
    run(240, valve, Vec3(-5.3f, 1.2f, 0), [](int f) {
        const f32 a = static_cast<f32>(f) * 0.4f;
        return Vec3(-5.5f + 0.2f * std::cos(a), 1.2f + 0.2f * std::sin(a), 0.0f);
    }, false);
    // 7. let everything rest
    run(600, {}, Vec3(0), [](int) { return Vec3(0); }, false);
    r.active_after_settle = w.stats().active_bodies;
    r.bodies = w.stats().bodies;
    r.step_ms_mean = step_ms_sum / static_cast<f32>((std::max)(step_count, 1u));
    r.mean_track_error = track_n > 0 ? track_sum / static_cast<f32>(track_n) : 0.0f;
    return r;
}

} // namespace

TEST_CASE("Grab stress: no explosions with many bodies, violent drags and jams", "[physics][interact][stress]") {
    for (const bool clamped : {true, false}) {
    for (const GrabMode mode : {GrabMode::Spring, GrabMode::Pd}) {
        const StressResult r = run_stress(mode, clamped);
        const std::string name = std::string(mode == GrabMode::Spring ? "spring" : "pd") + (clamped ? "" : "_unclamped");
        char line[512];
        std::snprintf(line, sizeof line,
                      "{\"mode\":\"%s\",\"bodies\":%u,\"explosions\":%u,\"max_speed_mps\":%.3f,\"max_separation_m\":%.3f,"
                      "\"mean_track_error_m\":%.4f,\"breaks\":%u,\"speed_clamps\":%u,\"step_ms_mean\":%.4f,"
                      "\"step_ms_max\":%.4f,\"active_after_settle\":%u}",
                      name.c_str(), r.bodies, r.explosions, r.max_speed, r.max_separation, r.mean_track_error, r.breaks,
                      r.speed_clamps, r.step_ms_mean, r.step_ms_max, r.active_after_settle);
        std::printf("%s\n", line);
        if (const char* out = std::getenv("YR_PHASE_C1_RESULTS")) {
            const std::string file = (std::filesystem::path(out) / "grab_stress.jsonl").string();
            if (std::FILE* f = std::fopen(file.c_str(), "ab")) {
                std::fprintf(f, "%s\n", line);
                std::fclose(f);
            }
        }
        INFO(line);
        if (clamped) { // the shipped configuration (both modes) never explodes
            CHECK(r.explosions == 0);
            CHECK(r.max_speed < 60.0f);
            CHECK(r.active_after_settle == 0);
        }
        if (clamped && mode == GrabMode::Spring) CHECK(r.mean_track_error < 0.05f);
    }
    }
}
