// camera.frame_qa core: defect detection, no false alarms on a good shot, fixes that re-check
// clean, and the CPU time budget.
#include <catch2/catch_test_macros.hpp>

#include "yunreal/scene/camera_frame_qa.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>

using namespace yr;
using namespace yr::scene;

namespace {

constexpr f32 kPi = 3.14159265f;

/// Statue 1x2x1 on a floor, a stone wall 6 m east of it, flat terrain at y = 0.
FrameQaScene make_scene() {
    FrameQaScene s;
    s.targets.push_back({"Statue", {-0.5f, 0.0f, -0.5f}, {0.5f, 2.0f, 0.5f}});
    s.obstacles = s.targets;
    s.obstacles.push_back({"Wall", {5.0f, 0.0f, -4.0f}, {5.4f, 3.0f, 4.0f}});
    s.obstacles.push_back({"Crate", {-3.0f, 0.0f, 2.0f}, {-2.0f, 1.0f, 3.0f}});
    s.terrain_height = [](f32, f32) -> std::optional<f32> { return 0.0f; };
    return s;
}

/// Camera at `from` looking at `to` with zero roll.
FrameQaPose look(std::array<f32, 3> from, std::array<f32, 3> to, f32 fov = 50.0f) {
    const f32 dx = to[0] - from[0];
    const f32 dy = to[1] - from[1];
    const f32 dz = to[2] - from[2];
    const f32 len = std::sqrt(dx * dx + dy * dy + dz * dz);
    FrameQaPose p;
    p.position = from;
    p.fov_deg = fov;
    p.rotation_euler_deg = {std::asin(dy / len) * 180.0f / kPi, std::atan2(-dx, -dz) * 180.0f / kPi, 0.0f};
    return p;
}

FrameQaPose good_shot() { return look({0.0f, 1.4f, 5.0f}, {0.0f, 1.0f, 0.0f}); }

std::vector<std::string> codes(const FrameQaReport& r) {
    std::vector<std::string> out;
    for (const auto& f : r.failures) {
        out.push_back(f.code);
    }
    return out;
}

bool has(const FrameQaReport& r, std::string_view code) {
    return std::ranges::any_of(r.failures, [&](const FrameQaFailure& f) { return f.code == code; });
}

} // namespace

TEST_CASE("A well framed shot passes with sane metrics", "[scene][frame_qa]") {
    const auto report = run_frame_qa(make_scene(), {good_shot()});
    REQUIRE(report.has_value());
    CHECK(report->passed);
    CHECK(report->failures.empty());
    REQUIRE(report->shots.size() == 1);
    const auto& s = report->shots[0];
    CHECK(s.screen_coverage > 0.04f);
    CHECK(s.screen_coverage < 0.75f);
    CHECK(s.headroom > 0.0f);
    CHECK(std::abs(s.horizon_roll_deg) < 0.01f);
    CHECK(s.camera_clearance_m > 0.3f);
    CHECK(report->fixes.empty());
}

TEST_CASE("Frame QA detects each intended defect", "[scene][frame_qa]") {
    const auto scene = make_scene();
    SECTION("camera under the terrain") {
        auto shot = good_shot();
        shot.position[1] = -0.2f;
        const auto r = run_frame_qa(scene, {shot});
        REQUIRE(r.has_value());
        CHECK(has(*r, "near_penetration_terrain"));
        REQUIRE_FALSE(r->near_penetration_spans.empty());
    }
    SECTION("camera inside a wall") {
        auto shot = look({5.2f, 1.5f, 0.0f}, {0.0f, 1.0f, 0.0f});
        const auto r = run_frame_qa(scene, {shot});
        REQUIRE(r.has_value());
        CHECK(has(*r, "near_penetration_entity"));
        CHECK(r->failures.front().target == "Wall");
    }
    SECTION("camera against a wall within the near clearance") {
        auto shot = look({4.85f, 1.5f, 0.0f}, {0.0f, 1.0f, 0.0f});
        const auto r = run_frame_qa(scene, {shot});
        REQUIRE(r.has_value());
        CHECK(has(*r, "near_penetration_entity"));
    }
    SECTION("subject out of frame") {
        auto shot = good_shot();
        shot.rotation_euler_deg[1] += 70.0f;
        const auto r = run_frame_qa(scene, {shot});
        REQUIRE(r.has_value());
        CHECK(has(*r, "target_out_of_frame"));
        REQUIRE_FALSE(r->out_of_frame_spans.empty());
        CHECK(r->out_of_frame_spans[0].target == "Statue");
    }
    SECTION("subject behind the camera") {
        const auto r = run_frame_qa(scene, {look({0.0f, 1.4f, 5.0f}, {0.0f, 1.4f, 20.0f})});
        REQUIRE(r.has_value());
        CHECK(has(*r, "target_out_of_frame"));
    }
    SECTION("subject cut by the frame edge") {
        auto shot = good_shot();
        shot.rotation_euler_deg[1] += 36.0f;
        const auto r = run_frame_qa(scene, {shot});
        REQUIRE(r.has_value());
        CHECK((has(*r, "framing_margin") || has(*r, "target_out_of_frame")));
    }
    SECTION("subject too small") {
        const auto r = run_frame_qa(scene, {look({0.0f, 1.4f, 40.0f}, {0.0f, 1.0f, 0.0f})});
        REQUIRE(r.has_value());
        CHECK(has(*r, "coverage_low"));
    }
    SECTION("subject too big") {
        const auto r = run_frame_qa(scene, {look({0.0f, 1.2f, 2.6f}, {0.0f, 1.0f, 0.0f}, 40.0f)});
        REQUIRE(r.has_value());
        CHECK((has(*r, "coverage_high") || has(*r, "framing_margin")));
    }
    SECTION("tilted horizon") {
        auto shot = good_shot();
        shot.rotation_euler_deg[2] = 12.0f;
        const auto r = run_frame_qa(scene, {shot});
        REQUIRE(r.has_value());
        CHECK(has(*r, "horizon_roll"));
        CHECK(r->failures[0].value > 11.0);
    }
}

TEST_CASE("Applying the suggested poses makes the shots pass", "[scene][frame_qa][fix]") {
    const auto scene = make_scene();
    std::vector<FrameQaPose> bad;
    bad.push_back(good_shot());                                       // 0: clean
    {
        auto p = good_shot();
        p.position[1] = -0.5f;
        bad.push_back(p);                                             // 1: under the terrain
    }
    bad.push_back(look({5.2f, 1.5f, 0.0f}, {0.0f, 1.0f, 0.0f}));      // 2: inside the wall
    {
        auto p = good_shot();
        p.rotation_euler_deg[1] += 70.0f;
        bad.push_back(p);                                             // 3: subject out of frame
    }
    bad.push_back(look({0.0f, 1.4f, 40.0f}, {0.0f, 1.0f, 0.0f}));     // 4: too small
    bad.push_back(look({0.0f, 1.2f, 2.6f}, {0.0f, 1.0f, 0.0f}, 40.0f)); // 5: too big
    {
        auto p = good_shot();
        p.rotation_euler_deg[2] = 9.0f;
        bad.push_back(p);                                             // 6: tilted
    }
    const auto first = run_frame_qa(scene, bad);
    REQUIRE(first.has_value());
    CHECK_FALSE(first->passed);
    CHECK(first->shots[0].passed);
    for (usize i = 1; i < bad.size(); ++i) {
        CHECK_FALSE(first->shots[i].passed); // every defect found, the clean one stays clean
    }
    REQUIRE(first->fixes.size() == bad.size() - 1);

    std::vector<FrameQaPose> fixed = bad;
    for (const auto& fix : first->fixes) {
        CHECK(fix.resolved);
        fixed[fix.shot] = fix.pose;
    }
    const auto second = run_frame_qa(scene, fixed);
    REQUIRE(second.has_value());
    INFO("remaining failures: " << (codes(*second).empty() ? "none" : codes(*second).front()));
    CHECK(second->passed);
}

TEST_CASE("Frame QA stays inside the CPU time budget", "[scene][frame_qa][perf]") {
    auto scene = make_scene();
    for (int i = 0; i < 40; ++i) { // a busy set: 40 extra props
        const f32 x = -20.0f + static_cast<f32>(i) * 1.0f;
        scene.obstacles.push_back({"Prop" + std::to_string(i), {x, 0.0f, 12.0f}, {x + 0.6f, 1.2f, 12.6f}});
    }
    const auto single = run_frame_qa(scene, {good_shot()});
    REQUIRE(single.has_value());
    CHECK(single->passed);

    std::vector<FrameQaPose> walk; // a slow orbit at radius 6, eye height 1.5
    for (int i = 0; i < 30; ++i) {
        const f32 a = static_cast<f32>(i) * 0.04f - 0.6f;
        walk.push_back(look({6.0f * std::sin(a), 1.5f, 6.0f * std::cos(a)}, {0.0f, 1.0f, 0.0f}));
    }
    // Median of several runs: the first one pays for cold caches.
    std::vector<f64> single_ms;
    std::vector<f64> walk_ms;
    for (int run = 0; run < 7; ++run) {
        const auto a = run_frame_qa(scene, {good_shot()});
        const auto b = run_frame_qa(scene, walk);
        REQUIRE(a.has_value());
        REQUIRE(b.has_value());
        CHECK(b->passed);
        single_ms.push_back(a->eval_ms);
        walk_ms.push_back(b->eval_ms);
    }
    std::ranges::sort(single_ms);
    std::ranges::sort(walk_ms);
    WARN("frame_qa single shot median " << single_ms[3] << " ms, 30-key walkthrough median " << walk_ms[3] << " ms");
    CHECK(single_ms[3] < 5.0);
    CHECK(walk_ms[3] < 5.0);
}

TEST_CASE("Frame QA rejects invalid input", "[scene][frame_qa]") {
    auto scene = make_scene();
    CHECK_FALSE(run_frame_qa(scene, {}).has_value());
    auto bad = good_shot();
    bad.fov_deg = 0.0f;
    CHECK_FALSE(run_frame_qa(scene, {bad}).has_value());
    bad = good_shot();
    bad.position[0] = std::nanf("");
    CHECK_FALSE(run_frame_qa(scene, {bad}).has_value());
    FrameQaOptions o;
    o.framing_margin = 0.9f;
    CHECK_FALSE(run_frame_qa(scene, {good_shot()}, o).has_value());
    scene.targets.clear();
    CHECK_FALSE(run_frame_qa(scene, {good_shot()}).has_value());
}
