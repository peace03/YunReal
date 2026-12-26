// Item 239 (Phase G2-c): parsing, checks and the purity of evaluate().
#include "yunreal/sequencer/sequence.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <map>
#include <random>

using namespace yr;
using namespace yr::sequencer;
using Catch::Approx;

namespace {

constexpr const char* kJson = R"({
 "name":"test","duration_s":10,
 "camera":[
  {"name":"close","start_s":6,"end_s":10,"blend_in_s":1,"look_at":"SN4","look_offset":[0,1.5,0],
   "keys":[{"t":0,"position":[2,1.5,0],"fov_deg":30}]},
  {"name":"wide","start_s":1,"end_s":6,"blend_in_s":0.5,"path":"spline",
   "keys":[{"t":0,"position":[0,2,5],"yaw_deg":170,"fov_deg":50,"ease":"linear"},
           {"t":2,"position":[4,2,5],"yaw_deg":-170,"fov_deg":40,"ease":"linear"},
           {"t":5,"position":[4,2,0],"yaw_deg":-90,"fov_deg":40}]}],
 "animation":[
  {"entity":"SN4","clip":"walk","start_s":1,"end_s":4,"loop":true,"speed":2},
  {"entity":"SN4","clip":"reach","start_s":4,"end_s":6,"blend_in_s":0.5,"hold":true}],
 "transforms":[{"entity":"SN4","keys":[{"t":1,"position":[0,0,0],"ease":"linear"},{"t":4,"position":[0,0,-3],"rotation_euler_deg":[0,90,0]}]}],
 "dialogue":[{"start_s":4.5,"end_s":7,"speaker":"SN4","text":{"en":"Wait.","ko":"기다려."},"voice":"a.wav","lipsync":"a.yfacial.json"}],
 "audio":[{"clip":"wind.wav","start_s":0,"end_s":10,"volume":0.5,"fade_in_s":2,"fade_out_s":2,"loop":true}],
 "lights":[{"entity":"Lamp","keys":[{"t":2,"intensity":0,"ease":"linear"},{"t":4,"intensity":100,"color":[1,0,0]},{"t":5,"intensity":50,"ease":"step"},{"t":6,"intensity":10}]}],
 "events":[{"name":"door","t":5,"mandatory":true,"steps":[{"wait_s":0.5,"tool":"scene.patch","params":{"a":[1,2]}}]}]
})";

[[nodiscard]] Sequence load() {
    auto s = load_sequence(kJson);
    if (!s) FAIL(describe(s.error()));
    return *s;
}

} // namespace

TEST_CASE("Sequences parse strictly and list every structural problem", "[sequencer][sequence]") {
    const Sequence s = load();
    REQUIRE(s.camera[0].name == "wide"); // sorted by start
    REQUIRE(s.events[0].steps[0].params == R"({"a":[1,2]})");
    REQUIRE_FALSE(parse_sequence(R"({"duration_s":1,"camra":[]})").has_value());

    auto bad = parse_sequence(R"({"duration_s":5,
        "camera":[{"start_s":0,"end_s":3,"keys":[{"t":1},{"t":1,"ease":"bouncy"}]},{"start_s":2,"end_s":9,"keys":[]}],
        "dialogue":[{"start_s":1,"end_s":2,"text":{"en":"x"},"lipsync":"x"}],
        "events":[{"name":"a","t":6,"steps":[]},{"name":"a","t":1,"steps":[{"tool":"x"}]}]})");
    REQUIRE(bad.has_value());
    std::vector<std::string> paths;
    for (const Issue& i : validate(*bad)) paths.push_back(i.path);
    for (const char* want : {"camera[0].keys[1].t", "camera[0].keys[1].ease", "camera[1].end_s", "camera[1].keys", "camera[1]",
                             "dialogue[0].speaker", "events[1].t", "events[1].steps", "events[1].name"}) {
        INFO(want);
        REQUIRE(std::ranges::find(paths, want) != paths.end());
    }
    REQUIRE_FALSE(load_sequence(R"({"duration_s":0})").has_value());
}

TEST_CASE("Tracks evaluate to the authored values", "[sequencer][sequence]") {
    const Sequence s = load();
    REQUIRE_FALSE(evaluate(s, 0.5).camera.active);

    // Yaw 170 -> -170 goes through 180, not through 0.
    REQUIRE(std::abs(evaluate(s, 2.0).camera.shot.pose.yaw_deg) == Approx(180.0f));
    // The spline passes through its keys.
    REQUIRE(evaluate(s, 3.0).camera.shot.pose.position.x == Approx(4.0f));

    const auto walk = evaluate(s, 3.0);
    REQUIRE(walk.animation.size() == 1);
    REQUIRE(walk.animation[0].clip == "walk");
    REQUIRE(walk.animation[0].time_s == Approx(4.0f));
    REQUIRE(walk.transforms[0].position.z == Approx(-2.0f));
    const auto cross = evaluate(s, 4.25).animation[0];
    REQUIRE((cross.clip == "reach" && cross.from_clip == "walk"));
    REQUIRE(cross.blend == Approx(0.5f));
    REQUIRE(evaluate(s, 9.0).animation[0].time_s == Approx(2.0f)); // hold

    REQUIRE(evaluate(s, 1.0).lights.empty()); // untouched before the first key
    REQUIRE(*evaluate(s, 3.0).lights[0].intensity == Approx(50.0f));
    REQUIRE_FALSE(evaluate(s, 3.0).lights[0].color.has_value());
    REQUIRE(*evaluate(s, 5.9).lights[0].intensity == Approx(50.0f));
    REQUIRE(*evaluate(s, 6.0).lights[0].intensity == Approx(10.0f));

    const auto talk = evaluate(s, 5.0);
    REQUIRE(talk.dialogue[0].time_s == Approx(0.5f));
    REQUIRE(talk.audio.size() == 2);
    REQUIRE(evaluate(s, 7.0).dialogue.empty());
    REQUIRE(evaluate(s, 1.0).audio[0].volume == Approx(0.25f));
    REQUIRE(evaluate(s, 9.0).audio[0].volume == Approx(0.25f));

    REQUIRE(subtitle_text(s.dialogue[0], "ko-KR") == "기다려.");
    REQUIRE(subtitle_text(s.dialogue[0], "fr") == "Wait.");
}

TEST_CASE("The camera aims at moving targets and blends from the gameplay camera", "[sequencer][sequence]") {
    const Sequence s = load();
    const CameraPose base{.position = {9.0f, 9.0f, 9.0f}, .fov_deg = 60.0f};
    REQUIRE(resolve_camera(s, evaluate(s, 0.0), base, {}).position == base.position);
    const CameraPose mid = resolve_camera(s, evaluate(s, 1.25), base, {});
    REQUIRE((mid.position.x > 0.0f && mid.position.x < 9.0f));
    // SN4 stands at (0,0,-3) at t = 8: from (2,1.5,0), aiming at (0,1.5,-3).
    const CameraPose close = resolve_camera(s, evaluate(s, 8.0), base, {});
    REQUIRE(close.yaw_deg == Approx(glm::degrees(std::atan2(2.0f, 3.0f))));
    REQUIRE(close.pitch_deg == Approx(0.0f).margin(1.0e-4));
}

TEST_CASE("evaluate() does not depend on how t was reached", "[sequencer][sequence]") {
    const Sequence s = load();
    std::map<u32, u64> forward;
    for (u32 f = 0; f <= 600; ++f) forward[f] = state_hash(evaluate(s, f / 60.0));
    std::mt19937 rng(3);
    for (int i = 0; i < 5000; ++i) {
        const u32 f = rng() % 601u;
        REQUIRE(state_hash(evaluate(s, f / 60.0)) == forward[f]);
    }
    // t from summing frame times equals t typed by hand (1 us grid).
    f64 t = 0.0;
    for (u32 f = 1; f <= 600; ++f) {
        t = quantize_time(s, t + 0.0125);
        REQUIRE(state_hash(evaluate(s, t)) == state_hash(evaluate(s, f * 0.0125)));
    }
    // Different times differ.
    REQUIRE(forward[100] != forward[101]);
}

TEST_CASE("Phase K shots carry a lens, focus pull and roll", "[sequencer][sequence][camera]") {
    const auto parsed = load_sequence(R"({"duration_s":4,"blend_out":"inertialize","camera":[
        {"name":"pull","start_s":0,"end_s":4,"move":"steadicam","shutter_angle_deg":180,"keys":[
          {"t":0,"position":[0,1,5],"focal_mm":35,"f_stop":2,"focus_m":1.5,"ease":"linear"},
          {"t":4,"position":[0,1,3],"focal_mm":85,"f_stop":2,"focus_m":6,"roll_deg":6}]}]})");
    if (!parsed) FAIL(describe(parsed.error()));
    const auto at = [&](f64 t) { return resolve_camera(*parsed, evaluate(*parsed, t), {}, {}, 16.0f / 9.0f); };
    REQUIRE(at(0.0).fov_deg == Approx(32.27f).margin(0.05f)); // 35 mm on 36 x 20.25
    REQUIRE(at(4.0).fov_deg < at(0.0).fov_deg);
    REQUIRE((at(2.0).focus_m > 1.5f && at(2.0).focus_m < 6.0f));
    REQUIRE(at(2.0).roll_deg == Approx(3.0f));
    REQUIRE(state_hash(evaluate(*parsed, 1.0)) != state_hash(evaluate(*parsed, 2.0)));

    const auto bad = parse_sequence(R"({"duration_s":4,"blend_out":"snap","camera":[{"start_s":0,"end_s":4,"move":"drone",
        "keys":[{"t":0,"focal_mm":35},{"t":2}]}]})");
    REQUIRE(bad.has_value());
    std::vector<std::string> paths;
    for (const Issue& i : validate(*bad)) paths.push_back(i.path);
    for (const char* want : {"blend_out", "camera[0].move", "camera[0].keys"}) {
        INFO(want);
        REQUIRE(std::ranges::find(paths, want) != paths.end());
    }
}
