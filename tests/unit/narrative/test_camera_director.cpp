// Item 208: camera director on an analytic box world (corridor, doorway, room): no wall
// penetration with the sphere-cast spring arm, ray-cast comparison penetrates, priority stack vs
// FSM + blend tree on an interrupted transition sequence, telemetry accumulators.
#include "yunreal/narrative/camera_director.hpp"
#include "yunreal/narrative/telemetry.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>

using namespace yr;
using namespace yr::narrative;

namespace {

struct Box {
    Vec3 lo, hi;
};

// Rooms: corridor x in [-6, 0], z in [-1, 1]; doorway at x = 0 (z in [-0.5, 0.5]); room x in [0, 6],
// z in [-4, 4]; ceiling 2.8 m, floor 0.
std::vector<Box> world() {
    return {
        {{-7, -0.2f, -1.2f}, {0, 3, -1}},      // corridor wall north
        {{-7, -0.2f, 1}, {0, 3, 1.2f}},        // corridor wall south
        {{-7.2f, -0.2f, -1.2f}, {-7, 3, 1.2f}},// corridor end
        {{-0.1f, -0.2f, -4.2f}, {0.1f, 3, -0.5f}}, // partition with a doorway
        {{-0.1f, -0.2f, 0.5f}, {0.1f, 3, 4.2f}},
        {{0, -0.2f, -4.2f}, {6.2f, 3, -4}},    // room walls
        {{0, -0.2f, 4}, {6.2f, 3, 4.2f}},
        {{6, -0.2f, -4.2f}, {6.2f, 3, 4.2f}},
        {{-7.2f, -0.2f, -4.2f}, {6.2f, 0, 4.2f}}, // floor
        {{-7.2f, 2.8f, -4.2f}, {6.2f, 3.0f, 4.2f}}, // ceiling
        {{2.0f, 0, 1.5f}, {2.6f, 2.0f, 2.1f}}, // pillar in the room
    };
}

f32 dist_point_box(const Vec3& p, const Box& b) {
    const Vec3 q = glm::clamp(p, b.lo, b.hi);
    return glm::length(p - q);
}

bool overlap(const std::vector<Box>& w, const Vec3& c, f32 r) {
    return std::ranges::any_of(w, [&](const Box& b) { return dist_point_box(c, b) < r; });
}

// Sphere sweep by marching (exact enough for 2 mm steps); 0 radius = ray.
std::optional<f32> cast(const std::vector<Box>& w, const Vec3& o, const Vec3& d, f32 r, f32 max_d) {
    const f32 step = 0.002f;
    for (f32 t = 0.0f; t <= max_d; t += step) {
        if (overlap(w, o + d * t, std::max(r, 1e-4f))) return std::max(0.0f, t - step);
    }
    return std::nullopt;
}

CollisionQuery query(const std::vector<Box>& w) {
    return {.cast = [&w](const Vec3& o, const Vec3& d, f32 r, f32 m) { return cast(w, o, d, r, m); },
            .overlap = [&w](const Vec3& c, f32 r) { return overlap(w, c, r); }};
}

// Character path: down the corridor (heading +x), through the doorway, turn toward the pillar.
DirectorInputs walk(f32 t) {
    DirectorInputs in;
    in.dt = 1.0f / 60.0f;
    if (t < 6.0f) {
        in.target_feet = {-6.0f + t, 0.0f, 0.3f * std::sin(t * 2.0f)};
        in.target_yaw_deg = -90.0f; // facing +x
    } else {
        const f32 a = std::min((t - 6.0f) * 40.0f, 140.0f);
        in.target_feet = {(t - 6.0f) * 0.8f, 0.0f, 0.3f * std::sin(12.0f) * std::max(0.0f, 1.0f - (t - 6.0f))};
        in.target_yaw_deg = -90.0f - a; // turning around the room
    }
    return in;
}

struct RunStats {
    DirectorStats s;
};

DirectorStats run_corridor(DirectorConfig c) {
    const auto w = world();
    const auto q = query(w);
    DirectorState st;
    for (int f = 0; f < 600; ++f) (void)director_update(st, c, walk(f / 60.0f), q);
    return st.stats;
}

// Scripted shot sequence with an interruption mid-blend.
template <typename Push, typename Update>
void script(Push push, Update update) {
    for (int f = 0; f < 420; ++f) {
        if (f == 60) push(ShotKind::Scan, true);
        if (f == 150) push(ShotKind::Scan, false);
        if (f == 200) push(ShotKind::Dialogue, true);
        if (f == 215) push(ShotKind::Cutscene, true);   // interrupts the dialogue blend
        if (f == 300) push(ShotKind::Cutscene, false);
        if (f == 360) push(ShotKind::Dialogue, false);
        update(f);
    }
}

DirectorInputs room_inputs() {
    DirectorInputs in;
    in.target_feet = {3.0f, 0.0f, -1.0f};
    in.target_yaw_deg = 0.0f; // facing -z
    in.has_partner = true;
    in.partner_head = {3.0f, 1.6f, -3.0f};
    in.has_focus = true;
    in.focus = {3.6f, 0.4f, -2.2f};
    return in;
}

} // namespace

TEST_CASE("camera: sphere-cast spring arm never penetrates walls along corridor and doorway", "[camera][208]") {
    DirectorConfig c;
    const DirectorStats sphere = run_corridor(c);
    CHECK(sphere.frames == 600);
    CHECK(sphere.penetration_frames == 0);
    CHECK(sphere.arm_hits > 0);            // the corridor walls did pull the arm in
    DirectorConfig ray = c;
    ray.probe_radius = 0.0f;
    ray.overlap_fix = false;
    ray.soft_probe_radius = 0.0f;
    const DirectorStats r = run_corridor(ray);
    CHECK(r.penetration_frames > 0);       // ray cast puts the camera on the wall surface
    // Without anticipation (hard probe only, rigid yaw follow): same safety, more snaps.
    DirectorConfig hard = c;
    hard.soft_probe_radius = 0.0f;
    hard.follow_yaw_dps = 0.0f;
    const DirectorStats h = run_corridor(hard);
    CHECK(h.penetration_frames == 0);
    CHECK(sphere.pops <= h.pops);
    CHECK(sphere.max_step_m <= h.max_step_m + 1e-4f);
    std::printf("D1DMETRIC camera_corridor sphere_pen=%llu ray_pen=%llu arm_hits=%llu occluded=%llu "
                "max_step_m=%.3f pops=%llu cpu_max_ms=%.4f hard_only_pops=%llu hard_only_max_step_m=%.3f\n",
                static_cast<unsigned long long>(sphere.penetration_frames),
                static_cast<unsigned long long>(r.penetration_frames), static_cast<unsigned long long>(sphere.arm_hits),
                static_cast<unsigned long long>(sphere.occluded_frames), sphere.max_step_m,
                static_cast<unsigned long long>(sphere.pops), sphere.cpu_ms_max,
                static_cast<unsigned long long>(h.pops), h.max_step_m);
}

TEST_CASE("camera: priority stack keeps the top shot, blends from the current pose, no pops", "[camera][208]") {
    const auto w = world();
    const auto q = query(w);
    DirectorConfig c;
    const DirectorInputs in = room_inputs();
    const CameraPose cut_pose = look_from_to({5.5f, 2.2f, 3.5f}, {3.0f, 1.2f, -2.0f}, 50.0f);

    DirectorState st;
    std::vector<u32> ids(4, 0);
    script(
        [&](ShotKind k, bool on) {
            const u32 i = static_cast<u32>(k);
            if (on) {
                ids[i] = director_push(st, k, default_priority(k), cut_pose);
            } else {
                REQUIRE(director_pop(st, ids[i]));
            }
        },
        [&](int f) {
            (void)director_update(st, c, in, q);
            if (f == 230) CHECK(director_top(st)->kind == ShotKind::Cutscene);
        });
    // A low priority request while the cutscene is on does not take over.
    DirectorState st2;
    const u32 cs = director_push(st2, ShotKind::Cutscene, 30, cut_pose);
    (void)director_push(st2, ShotKind::Scan, 10);
    CHECK(director_top(st2)->kind == ShotKind::Cutscene);
    CHECK(director_pop(st2, cs));
    CHECK(director_top(st2)->kind == ShotKind::Scan);
    CHECK_FALSE(director_pop(st2, 999));

    CameraFsm fsm;
    script([&](ShotKind k, bool on) { fsm_request(fsm, on ? k : ShotKind::Explore, cut_pose); },
           [&](int) { (void)fsm_update(fsm, c, in, q); });

    CHECK(st.stats.penetration_frames == 0);
    CHECK(st.stats.pops == 0);
    CHECK(fsm.helper.stats.pops > 0);      // the interrupted crossfade restarts from the old destination
    CHECK(st.stats.max_step_m < fsm.helper.stats.max_step_m);
    std::printf("D1DMETRIC camera_transitions stack_pops=%llu stack_cuts=%llu stack_max_step_m=%.3f "
                "stack_max_step_deg=%.2f stack_pen=%llu fsm_pops=%llu fsm_max_step_m=%.3f fsm_max_step_deg=%.2f "
                "fsm_pen=%llu\n",
                static_cast<unsigned long long>(st.stats.pops), static_cast<unsigned long long>(st.stats.cuts),
                st.stats.max_step_m, st.stats.max_step_deg, static_cast<unsigned long long>(st.stats.penetration_frames),
                static_cast<unsigned long long>(fsm.helper.stats.pops), fsm.helper.stats.max_step_m,
                fsm.helper.stats.max_step_deg, static_cast<unsigned long long>(fsm.helper.stats.penetration_frames));
}

TEST_CASE("camera: blocked blend path becomes a cut, dialogue keeps its side", "[camera][208]") {
    const auto w = world();
    const auto q = query(w);
    DirectorConfig c;
    DirectorInputs in = room_inputs();
    in.target_feet = {-3.0f, 0.0f, 0.0f}; // in the corridor
    in.target_yaw_deg = -90.0f;
    DirectorState st;
    (void)director_update(st, c, in, q);
    // Cutscene camera inside the room: the straight path crosses the partition wall.
    const u32 id = director_push(st, ShotKind::Cutscene, 30, look_from_to({3.0f, 1.6f, 3.0f}, {3.0f, 1.0f, 0.0f}, 50.0f));
    (void)director_update(st, c, in, q);
    CHECK(st.stats.cuts == 1);
    CHECK(st.stats.pops == 0);
    CHECK(glm::length(st.current.position - Vec3(3.0f, 1.6f, 3.0f)) < 1e-4f);
    REQUIRE(director_pop(st, id));
    // Dialogue: the side of the 180 degree line is chosen once and kept while the dialogue lasts.
    DirectorState d;
    DirectorInputs r = room_inputs();
    (void)director_update(d, c, r, q);
    (void)director_push(d, ShotKind::Dialogue, 20);
    (void)director_update(d, c, r, q);
    const i32 side = d.dialogue_side;
    for (int f = 0; f < 120; ++f) {
        r.target_feet.x += 0.004f;
        (void)director_update(d, c, r, q);
        CHECK(d.dialogue_side == side);
    }
}

TEST_CASE("camera: non-finite inputs do not escape the solver", "[camera][208]") {
    const auto w = world();
    const auto q = query(w);
    DirectorConfig c;
    DirectorState st;
    DirectorInputs in = room_inputs();
    in.target_feet = {std::nanf(""), 0.0f, 0.0f};
    const CameraPose p = director_update(st, c, in, q);
    (void)p;
    const Vec3 desired{std::numeric_limits<f32>::infinity(), 0.0f, 0.0f};
    const Vec3 out = solve_spring_arm(st, c, q, Vec3(1.0f, 1.5f, 0.0f), desired, 1.0f / 60.0f, true);
    CHECK(std::isfinite(out.x));
    CHECK(parse_shot_kind("dialogue") == ShotKind::Dialogue);
    CHECK_FALSE(parse_shot_kind("orbit").has_value());
}

TEST_CASE("telemetry: dwell / gaze heatmaps, route length, entity gaze, caps", "[camera][telemetry][208]") {
    TelemetryAccumulator acc;
    REQUIRE(telemetry_reset(acc, {.origin = {-2.0f, -2.0f}, .cell_m = 1.0f, .cells_x = 4, .cells_z = 4}).has_value());
    for (int i = 0; i < 10; ++i) {
        TelemetrySample s;
        s.t = i * 0.1f;
        s.pos = {-1.5f + i * 0.1f, 0.0f, -1.5f};
        s.gaze_hit = i % 2 == 0;
        s.gaze = {1.5f, 1.0f, 1.5f};
        s.gaze_entity = "E02Phone";
        s.location = "living";
        telemetry_add(acc, s, 0.1f);
    }
    const TelemetryReport& r = acc.report;
    CHECK(r.samples == 10);
    CHECK(r.gaze_hits == 5);
    CHECK(std::abs(r.route_length_m - 0.9f) < 1e-4f);
    CHECK(std::abs(r.dwell_s[0] - 0.5f) < 1e-4f);   // x in [-2,-1): samples 0..4
    CHECK(std::abs(r.dwell_s[1] - 0.5f) < 1e-4f);
    CHECK(std::abs(r.gaze_s[3 * 4 + 3] - 0.5f) < 1e-4f);
    CHECK(std::abs(r.gaze_entity_s.at("E02Phone") - 0.5f) < 1e-4f);
    CHECK(std::abs(r.location_s.at("living") - 1.0f) < 1e-4f);
    auto json = telemetry_json(r);
    REQUIRE(json.has_value());
    CHECK(json->find("\"dwell_s\"") != std::string::npos);
    CHECK_FALSE(telemetry_reset(acc, {.cell_m = 0.0f}).has_value());
    CHECK_FALSE(telemetry_reset(acc, {.cells_x = 100000}).has_value());
    CHECK_FALSE(telemetry_reset(acc, {.origin = {std::nanf(""), 0.0f}}).has_value());
}

TEST_CASE("Player look orbits, clamps, recenters and is refused by dialogue and cutscene shots", "[narrative][g1_5]") {
    const auto w = world();
    const auto q = query(w);
    const DirectorConfig cfg;
    DirectorInputs in{.target_feet = {3.0f, 0.0f, 0.0f}, .target_yaw_deg = 0.0f};
    DirectorState st;
    DirectorState plain;
    for (int i = 0; i < 30; ++i) {
        const CameraPose a = director_update(st, cfg, in, q);
        const CameraPose b = director_update(plain, cfg, in, q);
        REQUIRE(a.pitch_deg == b.pitch_deg); // no look input: bit-identical to before
    }
    const auto settle = [&](int frames) {
        CameraPose p;
        for (int i = 0; i < frames; ++i) p = director_update(st, cfg, in, q);
        return p;
    };
    REQUIRE(director_look(st, cfg, 90.0f, 20.0f));
    CameraPose p = settle(60);
    CHECK(std::abs(p.yaw_deg - 90.0f) < 0.1f);
    CHECK(std::abs(p.pitch_deg - (cfg.explore_pitch_deg + 20.0f)) < 0.1f);
    CHECK(st.stats.penetration_frames == 0u);
    in.target_yaw_deg = 45.0f; // the character turns: the player's camera stays
    CHECK(std::abs(settle(60).yaw_deg - 90.0f) < 0.1f);

    REQUIRE(director_look(st, cfg, 0.0f, 500.0f));
    CHECK(std::abs(settle(60).pitch_deg - cfg.look_pitch_max_deg) < 0.1f);
    CHECK(st.stats.penetration_frames == 0u); // looking up lowers the arm onto the floor

    for (const ShotKind k : {ShotKind::Dialogue, ShotKind::Cutscene}) {
        const f32 yaw = st.look_yaw;
        const u32 id = director_push(st, k, default_priority(k));
        CHECK_FALSE(director_look(st, cfg, 30.0f, 0.0f));
        CHECK(st.look_yaw == yaw);
        CHECK(director_pop(st, id));
    }
    CHECK_FALSE(director_look(st, cfg, NAN, 0.0f));

    director_recenter(st);
    p = settle(240);
    CHECK(std::abs(p.yaw_deg - 45.0f) < 0.5f);
    CHECK(p.pitch_deg == cfg.explore_pitch_deg);
}

TEST_CASE("Inertialized shot changes keep the camera's motion, cross-fades stop it", "[narrative][camera][phase_k]") {
    const auto worst_speed_jump = [](bool inertialize) {
        DirectorConfig c;
        c.inertialize = inertialize;
        c.explore_arm = 2.0f;
        DirectorState st;
        const CollisionQuery none{.cast = [](const Vec3&, const Vec3&, f32, f32) { return std::optional<f32>{}; },
                                  .overlap = [](const Vec3&, f32) { return false; }};
        const f32 dt = 1.0f / 120.0f;
        std::vector<Vec3> p;
        const auto run = [&](int frames) {
            for (int i = 0; i < frames; ++i) {
                DirectorInputs in;
                in.dt = dt;
                in.target_feet = {static_cast<f32>(p.size()) * dt * 4.0f, 0.0f, 0.0f}; // 4 m/s
                p.push_back(director_update(st, c, in, none).position);
            }
        };
        run(240);
        (void)director_push(st, ShotKind::Cutscene, 30, {.position = {10.0f, 3.0f, 5.0f}, .yaw_deg = 40.0f});
        run(120);
        f32 worst = 0.0f;
        for (usize i = 238; i < 246; ++i) worst = std::max(worst, glm::length((p[i + 1] - p[i]) - (p[i] - p[i - 1])) / dt);
        CHECK(glm::length(p.back() - Vec3(10.0f, 3.0f, 5.0f)) < 1.0e-3f);
        return worst;
    };
    const f32 smooth = worst_speed_jump(true);
    const f32 fade = worst_speed_jump(false);
    INFO("largest velocity step m/s: inertialize " << smooth << ", blend " << fade);
    CHECK(smooth < 1.0f);
    CHECK(fade > 3.0f);
}
