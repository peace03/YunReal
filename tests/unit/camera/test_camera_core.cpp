// Phase K: yr_camera. Frame-rate independence at 30 / 60 / 120 / 240 Hz, continuity of the
// inertialized transition, zero drift of the post-offset layer, rail, zones and lens numbers.
#include "yunreal/camera/dolly.hpp"
#include "yunreal/camera/framing.hpp"
#include "yunreal/camera/inertialization.hpp"
#include "yunreal/camera/lens.hpp"
#include "yunreal/camera/post_offset.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <string>
#include <vector>

using namespace yr;
using namespace yr::camera;
using Catch::Approx;

namespace {

constexpr std::array<int, 5> kRates{30, 60, 90, 120, 240};

[[nodiscard]] bool is_zero(const PostOffset& o) {
    return o.position == Vec3(0.0f) && o.rotation_deg == Vec3(0.0f) && o.fov_deg == 0.0f;
}

} // namespace

TEST_CASE("Damping gives the same result at every frame rate", "[camera][damping]") {
    for (const int hz : kRates) {
        const f32 dt = 1.0f / static_cast<f32>(hz);
        f32 still = 0.0f, moving = 0.0f, angle = 170.0f;
        Spring<f32> spring, spring_moving;
        f32 naive = 0.0f;
        for (int i = 0; i < hz; ++i) { // one second
            const f32 a = 5.0f * static_cast<f32>(i) * dt;
            const f32 b = 5.0f * static_cast<f32>(i + 1) * dt;
            still = damp(still, 1.0f, 4.0f, dt);
            moving = damp_moving(moving, a, b, 4.0f, dt);
            angle = damp_angle(angle, -170.0f, 4.0f, dt);
            spring.step(1.0f, 6.0f, dt);
            spring_moving.step_moving(a, b, 6.0f, dt);
            naive += (1.0f - naive) * 0.1f;
        }
        INFO(hz << " Hz, naive lerp " << naive);
        CHECK(still == Approx(1.0 - std::exp(-4.0)).epsilon(1e-4));
        CHECK(moving == Approx(5.0 - 1.25 * (1.0 - std::exp(-4.0))).epsilon(1e-4));
        CHECK(angle == Approx(-170.0 - 20.0 * std::exp(-4.0)).epsilon(1e-4)); // 20 degrees, not 340
        CHECK(spring.value == Approx(1.0 - 7.0 * std::exp(-6.0)).epsilon(1e-4));
        const f64 lag = 5.0 * 2.0 / 6.0;
        CHECK(spring_moving.value == Approx(5.0 - lag + (lag + (lag * 6.0 - 5.0)) * std::exp(-6.0)).epsilon(1e-3));
    }
    CHECK(damp(2.0f, 3.0f, 4.0f, 0.0f) == 2.0f);  // paused
    CHECK(damp(2.0f, 3.0f, 0.0f, 0.01f) == 3.0f); // smoothing off
}

TEST_CASE("A critically damped spring never overshoots", "[camera][damping]") {
    Spring<f32> s;
    for (int i = 0; i < 600; ++i) {
        const f32 before = s.value;
        s.step(1.0f, 12.0f, 1.0f / 120.0f);
        REQUIRE(s.value >= before - 1e-6f);
        REQUIRE(s.value <= 1.0f + 1e-6f);
    }
    CHECK(s.value == Approx(1.0f));
}

TEST_CASE("The transition quintic meets its six boundary conditions", "[camera][inertialization]") {
    const Quintic q = Quintic::decay(2.0f, -3.0f, 4.0f, 0.8f);
    const auto vel = [&](f64 t) { return ((((5.0 * q.a) * t + 4.0 * q.b) * t + 3.0 * q.c) * t + 2.0 * q.d) * t + q.e; };
    const auto acc = [&](f64 t) { return (((20.0 * q.a) * t + 12.0 * q.b) * t + 6.0 * q.c) * t + 2.0 * q.d; };
    CHECK(q.at(0.0f) == Approx(2.0f));
    CHECK(vel(0.0) == Approx(-3.0));
    CHECK(acc(0.0) == Approx(4.0));
    CHECK(q.at(0.8f) == Approx(0.0f).margin(1e-4));
    CHECK(vel(0.8f) == Approx(0.0).margin(1e-3));
    CHECK(acc(0.8f) == Approx(0.0).margin(1e-2));
}

namespace {

/// Old camera: a fast pan and move. New camera: slow drift on the other side of the +-180 degree seam.
[[nodiscard]] Pose old_camera(f64 t) {
    const f32 s = static_cast<f32>(t);
    return {.position = Vec3(6.0f * s, 1.6f + 0.5f * s * s, 2.0f * std::sin(2.0f * s)),
            .yaw_deg = wrap_deg(150.0f + 60.0f * s), .pitch_deg = -10.0f + 8.0f * s, .roll_deg = 0.0f, .fov_deg = 60.0f};
}
[[nodiscard]] Pose new_camera(f64 t) {
    const f32 s = static_cast<f32>(t);
    return {.position = Vec3(4.0f + 0.5f * s, 2.0f, -3.0f), .yaw_deg = wrap_deg(-150.0f + 5.0f * s),
            .pitch_deg = -5.0f, .roll_deg = 0.0f, .fov_deg = 45.0f};
}

struct Transition {
    std::vector<f64> time;
    std::vector<Pose> pose;
};

[[nodiscard]] Transition run_transition(int hz, f64 switch_s, f32 duration, f64 end_s) {
    PoseHistory shown, target;
    Inertializer in;
    Transition out;
    const f64 dt = 1.0 / hz;
    bool switched = false;
    for (int i = 0; i <= static_cast<int>(std::lround(end_s * hz)); ++i) {
        const f64 t = i * dt;
        if (!switched && t > switch_s + 1e-9) {
            in.start(shown, target, duration);
            switched = true;
        }
        if (switched) in.advance(static_cast<f32>(dt));
        const Pose p = switched ? in.apply(new_camera(t)) : old_camera(t);
        shown.push(t, p);
        target.push(t, new_camera(t));
        out.time.push_back(t);
        out.pose.push_back(p);
    }
    return out;
}

} // namespace

TEST_CASE("An inertialized switch keeps position, velocity and acceleration", "[camera][inertialization]") {
    constexpr f64 kSwitch = 1.0;
    for (const int hz : {60, 120, 240}) {
        const Transition tr = run_transition(hz, kSwitch, 0.8f, 2.5);
        const f64 dt = 1.0 / hz;
        const auto vel = [&](usize i) { return (tr.pose[i].position - tr.pose[i - 1].position) / static_cast<f32>(dt); };
        const auto yaw_vel = [&](usize i) { return delta_deg(tr.pose[i - 1].yaw_deg, tr.pose[i].yaw_deg) / static_cast<f32>(dt); };
        const auto k = static_cast<usize>(std::lround(kSwitch * hz)); // last frame of the old camera
        INFO(hz << " Hz");
        // A cut would step 5 m here (300+ m/s). Velocity may change by acceleration * dt, not jump.
        CHECK(glm::length(vel(k + 1) - vel(k)) < 60.0f * static_cast<f32>(dt));
        CHECK(std::abs(yaw_vel(k + 1) - yaw_vel(k)) < 1500.0f * static_cast<f32>(dt));
        // Acceleration step across the switch shrinks with the frame time (C2 up to the jerk).
        const Vec3 acc_before = (vel(k) - vel(k - 1)) / static_cast<f32>(dt);
        const Vec3 acc_after = (vel(k + 1) - vel(k)) / static_cast<f32>(dt);
        CHECK(glm::length(acc_after - acc_before) < 900.0f * static_cast<f32>(dt));
        // The way round is the 60 degree one, never through 0, and it ends exactly on the new camera.
        f32 widest = 0.0f;
        for (usize i = k; i < tr.pose.size(); ++i) {
            widest = std::max(widest, std::abs(delta_deg(180.0f, tr.pose[i].yaw_deg)));
            CHECK(tr.pose[i].roll_deg == 0.0f);
        }
        CHECK(widest < 60.0f);
        const Pose end = new_camera(tr.time.back());
        CHECK(tr.pose.back().position == end.position);
        CHECK(tr.pose.back().yaw_deg == end.yaw_deg);
        CHECK(tr.pose.back().fov_deg == end.fov_deg);
    }
}

TEST_CASE("Inertialization follows the same path at 30, 60 and 120 fps", "[camera][inertialization]") {
    const Transition ref = run_transition(240, 1.0, 0.8f, 2.0);
    for (const int hz : {30, 60, 120}) {
        const Transition tr = run_transition(hz, 1.0, 0.8f, 2.0);
        f32 worst = 0.0f, worst_yaw = 0.0f;
        for (usize i = 0; i < tr.pose.size(); ++i) {
            const Pose& r = ref.pose[i * static_cast<usize>(240 / hz)];
            worst = std::max(worst, glm::length(tr.pose[i].position - r.position));
            worst_yaw = std::max(worst_yaw, std::abs(delta_deg(tr.pose[i].yaw_deg, r.yaw_deg)));
        }
        INFO(hz << " Hz: " << worst << " m, " << worst_yaw << " deg");
        CHECK(worst < 0.03f); // of a 5 m move
        CHECK(worst_yaw < 0.2f);
    }
}

TEST_CASE("A switch while closing in does not swing past the new camera", "[camera][inertialization]") {
    PoseHistory from, to;
    for (int i = 0; i < 3; ++i) { // 20 m/s toward the target, 1 m left
        from.push(i / 60.0, {.position = Vec3(static_cast<f32>(-1.0 - (2 - i) * 20.0 / 60.0), 0.0f, 0.0f)});
        to.push(i / 60.0, {});
    }
    Inertializer in;
    in.start(from, to, 1.0f);
    CHECK(in.duration() == Approx(0.125f).epsilon(0.02)); // 20 x / (8 v)
    while (in.active()) {
        in.advance(1.0f / 240.0f);
        CHECK(in.apply({}).position.x <= 1e-3f);
    }
    Inertializer cut;
    cut.start(from, to, 0.0f);
    CHECK_FALSE(cut.active());
}

TEST_CASE("Trauma decays linearly, shakes with its cube and stops at exactly zero", "[camera][shake]") {
    const ShakeConfig c{.decay = 1.0f, .frequency_hz = 12.0f};
    for (const int hz : kRates) {
        TraumaShake s;
        s.add(0.6f);
        s.add(0.9f);
        CHECK(s.trauma() == 1.0f); // clamped
        for (int i = 0; i < hz / 2; ++i) s.advance(1.0f / static_cast<f32>(hz), c);
        CHECK(s.trauma() == Approx(0.5f).margin(1e-4));
        // Same phase and trauma: the same picture at every rate.
        CHECK(s.sample(c).rotation_deg.x == Approx(4.0f * 0.125f * perlin1(6.0f, 0)).margin(2e-3));
        const PostOffset held = s.sample(c);
        s.advance(0.0f, c); // paused
        CHECK(s.sample(c).rotation_deg == held.rotation_deg);
        for (int i = 0; i < hz; ++i) s.advance(1.0f / static_cast<f32>(hz), c);
        CHECK(is_zero(s.sample(c)));
    }
    // Peak amplitude over many seeds of phase: cube law and the configured limits.
    f32 full = 0.0f, half = 0.0f;
    TraumaShake a, b;
    const ShakeConfig hold{.decay = 0.0f, .frequency_hz = 12.0f};
    a.add(1.0f);
    b.add(0.5f);
    for (int i = 0; i < 20000; ++i) {
        a.advance(0.007f, hold);
        b.advance(0.007f, hold);
        full = std::max(full, std::abs(a.sample(hold).rotation_deg.x));
        half = std::max(half, std::abs(b.sample(hold).rotation_deg.x));
    }
    CHECK(full <= 4.0f);
    CHECK(full > 2.0f);
    CHECK(half == Approx(full / 8.0f).epsilon(1e-3));
}

TEST_CASE("Noise is smooth and its channels are independent", "[camera][shake]") {
    f64 xy = 0.0, xx = 0.0, yy = 0.0;
    f32 step = 0.0f;
    for (int i = 0; i < 40000; ++i) {
        const f32 x = 0.05f * static_cast<f32>(i);
        const f32 a = perlin1(x, 0), b = perlin1(x + 0.37f, 1);
        xy += static_cast<f64>(a) * b;
        xx += static_cast<f64>(a) * a;
        yy += static_cast<f64>(b) * b;
        step = std::max(step, std::abs(perlin1(x + 0.001f, 0) - a));
        REQUIRE(std::abs(a) <= 1.0f);
    }
    CHECK(std::abs(xy / std::sqrt(xx * yy)) < 0.1);
    CHECK(step < 0.01f);
}

TEST_CASE("A kick peaks at the asked angle and returns without ringing", "[camera][shake]") {
    for (const int hz : kRates) {
        Kick k;
        k.add({.rotation_deg = Vec3(3.0f, -1.0f, 0.0f)}, 18.0f);
        f32 peak = 0.0f, low = 0.0f;
        for (int i = 0; i < 3 * hz; ++i) {
            k.advance(1.0f / static_cast<f32>(hz));
            peak = std::max(peak, k.sample().rotation_deg.x);
            low = std::min(low, k.sample().rotation_deg.x);
        }
        CHECK(peak <= 3.001f);
        CHECK(peak > 2.8f); // 30 Hz samples next to the peak
        CHECK(low >= -1e-4f);
        CHECK(is_zero(k.sample()));
    }
}

TEST_CASE("Head bob follows the distance walked", "[camera][shake]") {
    const HeadBobConfig c;
    for (const int hz : kRates) {
        HeadBob b;
        for (int i = 0; i < 3 * hz; ++i) b.advance(c.walk_speed, true, 1.0f / static_cast<f32>(hz), c);
        CHECK(b.phase() == Approx(std::fmod(3.0 * c.walk_speed / c.walk_stride_m, 1.0)).margin(2e-3));
        CHECK(std::abs(b.sample(c).position.y) <= c.walk_height_m * 1.001f);
        for (int i = 0; i < 3 * hz; ++i) b.advance(0.0f, true, 1.0f / static_cast<f32>(hz), c);
        CHECK(is_zero(b.sample(c)));
    }
}

TEST_CASE("The post-offset layer leaves no drift on the logical pose", "[camera][shake]") {
    // The aim turns by scripted input while everything shakes; the logical pose must equal the pure sum.
    for (const int hz : {30, 60, 120}) {
        const f32 dt = 1.0f / static_cast<f32>(hz);
        const ShakeConfig sc;
        TraumaShake shake;
        Kick kick;
        f32 yaw = 0.0f, shown_max = 0.0f;
        for (int i = 0; i < 60 * hz; ++i) {
            if (i % hz == 0) {
                shake.add(0.8f);
                kick.add({.rotation_deg = Vec3(2.0f, 0.5f, 0.0f)}, 18.0f);
            }
            shake.advance(dt, sc);
            kick.advance(dt);
            yaw = wrap_deg(yaw + (i % 2 == 0 ? 0.25f : -0.25f)); // representable: the exact sum is 0
            PostOffset o = shake.sample(sc);
            o += kick.sample();
            shown_max = std::max(shown_max, std::abs(wrap_deg(yaw + o.rotation_deg.y) - yaw));
        }
        CHECK(yaw == 0.0f);
        CHECK(shown_max > 0.5f);
    }
}

TEST_CASE("Carried-camera presets stay in their band", "[camera][shake]") {
    const auto crossings = [](Move m) {
        int n = 0;
        f32 last = move_offset(m, 0.0, 1.0f).rotation_deg.x;
        for (int i = 1; i < 200 * 60; ++i) {
            const f32 v = move_offset(m, i / 60.0, 1.0f).rotation_deg.x;
            n += v * last < 0.0f ? 1 : 0;
            last = v;
        }
        return n / 400.0; // two crossings per cycle, 200 s
    };
    CHECK(crossings(Move::Handheld) >= 0.7);
    CHECK(crossings(Move::Handheld) <= 3.0);
    CHECK(crossings(Move::Steadicam) < 0.6);
    CHECK(crossings(Move::Crane) < 0.3);
    CHECK(is_zero(move_offset(Move::Locked, 3.3, 1.0f)));
    CHECK(is_zero(move_offset(Move::Handheld, 3.3, 0.0f)));
    Move m = Move::Crane;
    CHECK(parse_move("steadicam", m));
    CHECK(m == Move::Steadicam);
    CHECK_FALSE(parse_move("drone", m));
    // An hour in, the noise still has its resolution.
    CHECK(std::abs(move_offset(Move::Handheld, 36000.001, 1.0f).rotation_deg.x - move_offset(Move::Handheld, 36000.0, 1.0f).rotation_deg.x) < 0.01f);
}

TEST_CASE("Dash field of view respects the player's cap, aiming does not", "[camera][comfort]") {
    DynamicFov f;
    for (int i = 0; i < 240; ++i) f.advance(25.0f, 8.0f, 12.0f, 1.0f / 120.0f);
    CHECK(f.value() == Approx(8.0f).epsilon(1e-3));
    for (int i = 0; i < 240; ++i) f.advance(-20.0f, 0.0f, 12.0f, 1.0f / 120.0f);
    CHECK(f.value() == Approx(-20.0f).epsilon(1e-3));
    for (int i = 0; i < 480; ++i) f.advance(0.0f, 0.0f, 12.0f, 1.0f / 120.0f);
    CHECK(f.value() == 0.0f);
    const Comfort c = sanitize({.shake = 4.0f, .head_bob = -1.0f, .speed_vignette = NAN, .fov_deg = 200.0f, .fov_kick_cap_deg = INFINITY});
    CHECK(c.shake == 1.0f);
    CHECK(c.head_bob == 0.0f);
    CHECK(c.speed_vignette == 0.0f);
    CHECK(c.fov_deg == 110.0f);
    CHECK(speed_vignette(2.0f, 10.0f, 1.0f) == 0.0f);
    CHECK(speed_vignette(14.0f, 0.0f, 0.5f) == Approx(0.35f));
    CHECK(speed_vignette(14.0f, 0.0f, 0.0f) == 0.0f);
}

TEST_CASE("The dolly runs by arc length and finds the closest point", "[camera][dolly]") {
    const std::vector<Vec3> pts{{0, 0, 0}, {4, 0, 0}, {8, 0, 4}, {8, 0, 10}};
    const DollyTrack t(pts);
    REQUIRE_FALSE(t.empty());
    CHECK(glm::length(t.position(0.0f) - pts.front()) < 1e-4f);
    CHECK(glm::length(t.position(t.length()) - pts.back()) < 1e-4f);
    f32 lo = 1e9f, hi = 0.0f;
    for (int i = 0; i < 100; ++i) {
        const f32 d = glm::length(t.position(t.length() * static_cast<f32>(i + 1) / 100.0f) - t.position(t.length() * static_cast<f32>(i) / 100.0f));
        lo = std::min(lo, d);
        hi = std::max(hi, d);
    }
    CHECK(hi / lo < 1.02f); // constant speed
    for (int i = 0; i <= 40; ++i) {
        const Vec3 target(static_cast<f32>(i) * 0.25f, 1.0f, 2.5f);
        const f32 s = t.closest(target);
        f32 brute = 1e9f;
        for (int k = 0; k <= 4000; ++k) brute = std::min(brute, glm::length(t.position(t.length() * static_cast<f32>(k) / 4000.0f) - target));
        CHECK(glm::length(t.position(s) - target) <= brute + 1e-3f);
    }
    // Hairpin: a target halfway between the legs keeps the leg the camera is on.
    const std::vector<Vec3> pin{{0, 0, 0}, {10, 0, 0}, {12, 0, 2}, {10, 0, 4}, {0, 0, 4}};
    const DollyTrack h(pin);
    const f32 near_leg = h.closest({3, 0, 0.5f});
    const f32 far_leg = h.closest({3, 0, 3.5f});
    CHECK(std::abs(h.closest({3, 0, 2.1f}, near_leg) - near_leg) < 0.5f);
    CHECK(std::abs(h.closest({3, 0, 1.9f}, far_leg) - far_leg) < 0.5f);
    CHECK(std::abs(h.closest({3, 0, 3.9f}, near_leg) - far_leg) < 0.5f); // clearly closer: switches
    const DollyTrack loop(pin, true);
    CHECK(loop.delta(0.5f, loop.length() - 0.5f) == Approx(-1.0f).margin(1e-3));
    CHECK(DollyTrack(std::vector<Vec3>{{1, 2, 3}}).empty());
}

TEST_CASE("Look-ahead builds up slowly and lets go fast", "[camera][framing]") {
    const LookaheadConfig c{.time_s = 0.5f, .max_m = 2.0f};
    for (const int hz : {30, 60, 120}) {
        Lookahead l;
        const f32 dt = 1.0f / static_cast<f32>(hz);
        Vec3 p(0.0f), o(0.0f);
        (void)l.update(p, c, dt);
        for (int i = 0; i < hz / 4; ++i) {
            p += Vec3(3.0f, 4.0f, 0.0f) * dt; // running and jumping
            o = l.update(p, c, dt);
        }
        const f32 quarter = o.x;
        CHECK(quarter == Approx(1.5 * (1.0 - std::exp(-3.0 * std::floor(hz / 4.0) / hz))).epsilon(0.01));
        CHECK(o.y == 0.0f);
        for (int i = 0; i < 4 * hz; ++i) {
            p += Vec3(3.0f, 0.0f, 0.0f) * dt;
            o = l.update(p, c, dt);
        }
        CHECK(o.x == Approx(1.5f).epsilon(0.01));
        for (int i = 0; i < hz / 4; ++i) o = l.update(p, c, dt);
        CHECK(o.x < 0.25f);
    }
    Lookahead off;
    CHECK(off.update({5, 0, 0}, {}, 0.1f) == Vec3(0.0f));
}

TEST_CASE("Dead and soft zones", "[camera][framing]") {
    const Vec3 right(1, 0, 0), up(0, 1, 0);
    const Vec2 half(4.0f, 2.0f);
    const ZoneConfig c{.dead = {0.1f, 0.5f}, .soft = {0.5f, 0.9f}, .lambda = 6.0f};
    ZoneFollow z;
    CHECK(z.update({0, 0, 0}, right, up, half, c, 0.01f) == Vec3(0.0f));
    // A 0.9 m jump stays inside the 1 m vertical dead zone: the camera does not move at all.
    for (int i = 0; i <= 60; ++i) {
        const f32 h = 0.9f * std::sin(3.14159f * static_cast<f32>(i) / 60.0f);
        CHECK(z.update({0, h, 0}, right, up, half, c, 1.0f / 60.0f).y == Approx(0.0f).margin(1e-5));
    }
    // A teleport out of the soft zone is caught at its border, then eases to the dead zone border.
    CHECK(z.update({10, 0, 0}, right, up, half, c, 1.0f / 60.0f).x >= 8.0f - 1e-4f);
    Vec3 f(0.0f);
    for (int i = 0; i < 300; ++i) f = z.update({10, 0, 0}, right, up, half, c, 1.0f / 60.0f);
    CHECK(f.x == Approx(9.6f).margin(1e-3));
    // Depth is followed rigidly.
    CHECK(z.update({10, 0, -7}, right, up, half, c, 1.0f / 60.0f).z == Approx(-7.0f));
    // Steady walk: the same place at every frame rate.
    std::vector<f32> end;
    for (const int hz : {30, 60, 120, 240}) {
        ZoneFollow w;
        Vec3 r(0.0f);
        for (int i = 0; i <= hz; ++i) r = w.update({3.0f * static_cast<f32>(i) / static_cast<f32>(hz), 0, 0}, right, up, half, c, 1.0f / static_cast<f32>(hz));
        end.push_back(r.x);
    }
    const auto [lo, hi] = std::ranges::minmax(end);
    INFO(lo << " .. " << hi);
    CHECK(hi - lo < 0.01f);
}

TEST_CASE("Near fade", "[camera][framing]") {
    CHECK(near_fade(1.0f, 0.0f, 0.0f) == 0.0f); // off
    CHECK(near_fade(1.0f, 0.8f, 0.3f) == 0.0f);
    CHECK(near_fade(0.55f, 0.8f, 0.3f) == Approx(0.5f));
    CHECK(near_fade(0.2f, 0.8f, 0.3f) == 1.0f);
}

TEST_CASE("Full-frame lens numbers", "[camera][lens]") {
    // Published full-frame angles: 24 mm 73.7 x 53.1, 50 mm 39.6 x 27.0, 85 mm 23.9 x 16.1 degrees.
    CHECK(horizontal_fov_deg(24.0f, 1.5f) == Approx(73.74f).margin(0.05));
    CHECK(vertical_fov_deg(24.0f, 1.5f) == Approx(53.13f).margin(0.05));
    CHECK(horizontal_fov_deg(50.0f, 1.5f) == Approx(39.60f).margin(0.05));
    CHECK(vertical_fov_deg(85.0f, 1.5f) == Approx(16.07f).margin(0.05));
    // 16:9 crops the height and keeps the width; portrait keeps the height.
    CHECK(sensor_height_mm(16.0f / 9.0f) == Approx(20.25f));
    CHECK(horizontal_fov_deg(35.0f, 16.0f / 9.0f) == Approx(horizontal_fov_deg(35.0f, 1.5f)));
    CHECK(sensor_height_mm(9.0f / 16.0f) == 24.0f);
    for (const f32 mm : kPrimeLensesMm) CHECK(focal_length_mm(vertical_fov_deg(mm, 1.78f), 1.78f) == Approx(mm));
    // 50 mm f/2, 0.03 mm: hyperfocal 41.7 m, focus 3 m sharp from 2.80 to 3.23 m.
    const DepthOfField d = depth_of_field(50.0f, 2.0f, 3.0f);
    CHECK(d.hyperfocal_m == Approx(41.72f).margin(0.05));
    CHECK(d.near_m == Approx(2.80f).margin(0.01));
    CHECK(d.far_m == Approx(3.23f).margin(0.01));
    CHECK(depth_of_field(24.0f, 11.0f, 5.0f).far_m > 1e8f);
    CHECK(exposure_time_s(180.0f, 24.0f) == Approx(1.0f / 48.0f));
}

TEST_CASE("Focus pull is even in dioptres and frame-rate independent", "[camera][lens]") {
    for (const int hz : kRates) {
        FocusPull f;
        f.set(1.0f);
        f.pull(9.0f, 2.0f);
        for (int i = 0; i < hz; ++i) f.advance(1.0f / static_cast<f32>(hz));
        CHECK(f.distance_m() == Approx(1.8f).epsilon(1e-3)); // half way between 1 and 1/9 dioptres
        CHECK(f.pulling());
        for (int i = 0; i <= hz; ++i) f.advance(1.0f / static_cast<f32>(hz));
        CHECK(f.distance_m() == Approx(9.0f));
        CHECK_FALSE(f.pulling());
    }
}

// Curves for the Phase K report: YR_CAMERA_CURVES=<dir> yr_camera_tests "[curves]"
TEST_CASE("Write trajectory curves", "[.][curves]") {
    char* dir = nullptr;
    usize len = 0;
    REQUIRE(_dupenv_s(&dir, &len, "YR_CAMERA_CURVES") == 0);
    REQUIRE(dir != nullptr);
    const std::string base = dir;
    std::free(dir);
    std::ofstream shake(base + "/shake.csv");
    shake << "t,trauma,cubed,pitch,yaw,roll\n";
    TraumaShake s;
    const ShakeConfig c;
    for (int i = 0; i <= 480; ++i) {
        if (i == 24) s.add(0.5f);
        if (i == 192) s.add(1.0f);
        const PostOffset o = s.sample(c);
        const f32 t = s.trauma();
        shake << i / 120.0 << ',' << t << ',' << t * t * t << ',' << o.rotation_deg.x << ',' << o.rotation_deg.y << ',' << o.rotation_deg.z << '\n';
        s.advance(1.0f / 120.0f, c);
    }
    for (const int hz : {30, 60, 120}) {
        std::ofstream f(base + "/inertial_" + std::to_string(hz) + ".csv");
        f << "t,x,y,z,yaw,cross_x,cross_yaw\n";
        const Transition tr = run_transition(hz, 1.0, 0.8f, 2.5);
        for (usize i = 0; i < tr.pose.size(); ++i) {
            // The usual cross-fade from the frozen last pose, for comparison.
            const f32 u = std::clamp(static_cast<f32>((tr.time[i] - 1.0) / 0.8), 0.0f, 1.0f);
            const f32 w = u * u * (3.0f - 2.0f * u);
            const Pose a = old_camera(std::min(tr.time[i], 1.0)), b = new_camera(tr.time[i]);
            f << tr.time[i] << ',' << tr.pose[i].position.x << ',' << tr.pose[i].position.y << ',' << tr.pose[i].position.z << ','
              << tr.pose[i].yaw_deg << ',' << a.position.x + (b.position.x - a.position.x) * w << ','
              << wrap_deg(a.yaw_deg + delta_deg(a.yaw_deg, b.yaw_deg) * w) << '\n';
        }
    }
}

TEST_CASE("A directional kick follows the side the hit came from", "[camera][shake]") {
    // Camera yaw 0 looks along -Z; a hit from the front pushes it towards +Z.
    const PostOffset front = directional_kick(Vec3(0.0f, 0.0f, 2.0f), 0.0f, 3.0f);
    CHECK(front.rotation_deg.x == Catch::Approx(3.0f));
    CHECK(std::abs(front.rotation_deg.y) < 1.0e-4f);
    const PostOffset right = directional_kick(Vec3(-1.0f, 0.0f, 0.0f), 0.0f, 3.0f); // from the right
    CHECK(right.rotation_deg.y == Catch::Approx(3.0f)); // + yaw = to the left
    // Turning camera and hit together changes nothing.
    const PostOffset turned = directional_kick(Vec3(2.0f, 0.0f, 0.0f), 90.0f, 3.0f);
    CHECK(turned.rotation_deg.x == Catch::Approx(3.0f));
    CHECK(directional_kick(Vec3(0.0f), 0.0f, 3.0f).rotation_deg == Vec3(0.0f));
}

TEST_CASE("A moving focus point keeps the running pull", "[camera][lens]") {
    FocusPull f;
    f.set(2.0f);
    f.pull(6.0f, 1.0f);
    for (int i = 0; i < 30; ++i) f.advance(1.0f / 60.0f);
    const f32 before = f.distance_m();
    f.retarget(6.05f);
    CHECK(std::abs(f.distance_m() - before) < 0.05f); // no jump
    CHECK(f.pulling());
    for (int i = 0; i < 40; ++i) f.advance(1.0f / 60.0f);
    CHECK(f.distance_m() == Catch::Approx(6.05f));
    f.retarget(9.0f); // no pull running: follow focus is direct
    CHECK(f.distance_m() == Catch::Approx(9.0f));
}
