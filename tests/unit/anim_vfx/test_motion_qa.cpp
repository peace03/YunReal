// P2: clip edit operations (smooth, bridge, rotate_delta, translate_delta, retime) and the motion QA
// analyzer (popping, jerk, foot slide, COM drift) on the sample walker: normal clips pass,
// injected defects are found, and the suggested edits make the re-check pass.

#include "yunreal/animation/clip_edit.hpp"
#include "yunreal/animation/gltf_rig.hpp"
#include "yunreal/animation/motion_qa.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <limits>
#include <span>
#include <string>

using namespace yr;
using namespace yr::animation;

namespace {

struct Walker {
    std::vector<JointDesc> joints;
    ClipDesc walk;
    ClipDesc idle;
};

const Walker& walker() {
    static const Walker w = [] {
        auto rig = load_gltf_rig(std::string(YR_SAMPLES_DIR) + "/anim/walker.gltf", {.load_meshes = false});
        REQUIRE(rig.has_value());
        return Walker{rig->skin.joints, rig->clips[0], rig->clips[1]};
    }();
    return w;
}

usize jidx(const char* name) {
    const i32 i = find_joint(walker().joints, name);
    REQUIRE(i >= 0);
    return static_cast<usize>(i);
}

f32 angle_deg(const Quat& a, const Quat& b) {
    const f32 d = std::abs(glm::dot(glm::normalize(a), glm::normalize(b)));
    return glm::degrees(2.0f * std::acos(std::clamp(d, 0.0f, 1.0f)));
}

MotionQaReport qa(const ClipDesc& clip, const MotionQaOptions& o = {}) {
    auto s = sample_motion(walker().joints, clip, 30.0f);
    REQUIRE(s.has_value());
    auto r = analyze_motion(*s, o);
    REQUIRE(r.has_value());
    return *r;
}

ClipDesc edited(const ClipDesc& clip, std::initializer_list<ClipEditOp> ops) {
    auto r = apply_clip_edits(walker().joints, clip, std::vector<ClipEditOp>(ops));
    REQUIRE(r.has_value());
    return *r;
}

usize count_kind(const MotionQaReport& r, std::string_view kind, std::string_view target = {}) {
    return static_cast<usize>(std::ranges::count_if(r.spans, [&](const MotionSpan& s) {
        return !s.exempt && s.kind == kind && (target.empty() || s.target == target);
    }));
}

constexpr f32 kFrame = 1.0f / 30.0f;

} // namespace

TEST_CASE("P2 clip edits: rotate_delta, translate_delta, retime and smooth", "[animation][clip_edit][p2]") {
    const auto& w = walker();
    const usize shin = jidx("shin_l");
    const usize pelvis = jidx("pelvis");
    const auto& rot = [&](const ClipDesc& c, usize j, f32 t) { return sample_quat_keys(c.tracks[j].rotations, t, w.joints[j].rotation); };
    const auto& tra = [&](const ClipDesc& c, usize j, f32 t) { return sample_vec3_keys(c.tracks[j].translations, t, w.joints[j].translation); };

    SECTION("rotate_delta step applies the full angle inside and nothing outside") {
        const ClipDesc c = edited(w.walk, {{.op = "rotate_delta", .joint = "shin_l", .t0 = 0.8f, .t1 = 0.9f,
                                            .axis = {1, 0, 0}, .angle_deg = 30.0f, .blend = "step"}});
        CHECK(std::abs(angle_deg(rot(c, shin, 0.85f), rot(w.walk, shin, 0.85f)) - 30.0f) < 0.05f);
        CHECK(angle_deg(rot(c, shin, 0.5f), rot(w.walk, shin, 0.5f)) < 1e-3f);
        CHECK(angle_deg(rot(c, shin, 1.2f), rot(w.walk, shin, 1.2f)) < 1e-3f);
    }
    SECTION("translate_delta ramp_hold ramps then keeps the offset") {
        const ClipDesc c = edited(w.walk, {{.op = "translate_delta", .joint = "pelvis", .t0 = 0.5f, .t1 = 1.0f,
                                            .offset = {0.1f, 0.0f, 0.0f}, .blend = "ramp_hold"}});
        CHECK(glm::length(tra(c, pelvis, 0.4f) - tra(w.walk, pelvis, 0.4f)) < 1e-6f);
        CHECK(std::abs((tra(c, pelvis, 0.75f) - tra(w.walk, pelvis, 0.75f)).x - 0.05f) < 2e-3f);
        CHECK(glm::length(tra(c, pelvis, 1.6f) - tra(w.walk, pelvis, 1.6f) - Vec3(0.1f, 0, 0)) < 1e-5f);
        CHECK(clip_edit_weight({.t0 = 0, .t1 = 1, .blend = "bump", .blend_sec = 0.2f}, 0.5f) == 1.0f);
        CHECK(clip_edit_weight({.t0 = 0, .t1 = 1, .blend = "bump", .blend_sec = 0.2f}, 0.1f) == 0.5f);
        CHECK(clip_edit_weight({.t0 = 0, .t1 = 1, .blend = "bump", .blend_sec = 0.2f}, 1.5f) == 0.0f);
    }
    SECTION("retime plays a segment faster and shifts the rest") {
        const ClipDesc c = edited(w.walk, {{.op = "retime", .t0 = 0.5f, .t1 = 1.0f, .speed = 2.0f}});
        CHECK(std::abs(c.duration_sec - 1.75f) < 1e-5f);
        CHECK(glm::length(tra(c, pelvis, 0.3f) - tra(w.walk, pelvis, 0.3f)) < 1e-5f);
        CHECK(glm::length(tra(c, pelvis, 0.75f) - tra(w.walk, pelvis, 1.0f)) < 1e-4f);
        CHECK(glm::length(tra(c, pelvis, 1.25f) - tra(w.walk, pelvis, 1.5f)) < 1e-4f);
        CHECK(angle_deg(rot(c, shin, 0.6f), rot(w.walk, shin, 0.7f)) < 0.05f);
        const ClipDesc slow = edited(w.walk, {{.op = "retime", .t0 = 0.0f, .t1 = 2.0f, .speed = 0.5f}});
        CHECK(std::abs(slow.duration_sec - 4.0f) < 1e-5f);
        CHECK(angle_deg(rot(slow, shin, 2.0f), rot(w.walk, shin, 1.0f)) < 0.05f);
    }
    SECTION("smooth removes a one-frame spike and keeps the window ends") {
        const ClipDesc spiked = edited(w.walk, {{.op = "rotate_delta", .joint = "shin_l", .t0 = 24 * kFrame,
                                                 .t1 = 25 * kFrame, .axis = {1, 0, 0}, .angle_deg = 30.0f, .blend = "step"}});
        const ClipDesc c = edited(spiked, {{.op = "smooth", .joint = "shin_l", .t0 = 16 * kFrame, .t1 = 33 * kFrame, .passes = 9}});
        CHECK(angle_deg(rot(c, shin, 24.5f * kFrame), rot(w.walk, shin, 24.5f * kFrame)) < 8.0f);
        CHECK(angle_deg(rot(c, shin, 16 * kFrame), rot(w.walk, shin, 16 * kFrame)) < 1e-3f);
        CHECK(angle_deg(rot(c, shin, 33 * kFrame), rot(w.walk, shin, 33 * kFrame)) < 1e-3f);
        CHECK(angle_deg(rot(c, shin, 1.5f), rot(w.walk, shin, 1.5f)) < 1e-3f);
        // A whole-clip smooth of a clean clip barely changes it.
        const ClipDesc all = edited(w.walk, {{.op = "smooth", .t0 = 0.0f, .t1 = 2.0f, .passes = 2}});
        f32 worst = 0.0f;
        for (f32 t = 0.0f; t <= 2.0f; t += 0.05f) worst = (std::max)(worst, angle_deg(rot(all, shin, t), rot(w.walk, shin, t)));
        CHECK(worst < 6.0f); // knee kinks at touchdown / lift-off soften most
    }
    SECTION("bridge removes a two-frame spike and follows the motion around it") {
        const ClipDesc spiked = edited(w.walk, {{.op = "rotate_delta", .joint = "shin_l", .t0 = 24 * kFrame,
                                                 .t1 = 25 * kFrame, .axis = {1, 0, 0}, .angle_deg = 30.0f, .blend = "step"}});
        const ClipDesc c = edited(spiked, {{.op = "bridge", .joint = "shin_l", .t0 = 22 * kFrame, .t1 = 27 * kFrame}});
        f32 inside = 0.0f;
        for (int f = 22; f <= 27; ++f) inside = (std::max)(inside, angle_deg(rot(c, shin, f * kFrame), rot(w.walk, shin, f * kFrame)));
        CHECK(inside < 6.0f); // the spike was 30 degrees; the rest is the knee's own curvature
        // f32 acos resolves ~0.06 degrees near identity.
        CHECK(angle_deg(rot(c, shin, 21 * kFrame), rot(spiked, shin, 21 * kFrame)) < 0.1f);
        CHECK(angle_deg(rot(c, shin, 28 * kFrame), rot(spiked, shin, 28 * kFrame)) < 0.1f);
        // Window ends off the fps grid (as a 4-decimal gate value) still give an even key spacing.
        const ClipDesc off = edited(spiked, {{.op = "bridge", .joint = "shin_l", .t0 = 0.7333f, .t1 = 0.9f}});
        for (usize i = 1; i < off.tracks[shin].rotations.size(); ++i) {
            CHECK(off.tracks[shin].rotations[i].time - off.tracks[shin].rotations[i - 1].time > 0.5f * kFrame);
        }
        // Pure Hermite check on a straight line: the bridge reproduces it exactly.
        std::vector<Vec3> line;
        for (int i = 0; i < 8; ++i) line.emplace_back(static_cast<f32>(i), 2.0f * static_cast<f32>(i), 0.0f);
        line[3] = Vec3(50.0f);
        bridge_sequence(std::span<Vec3>(line), 1, 5);
        CHECK(glm::length(line[3] - Vec3(3.0f, 6.0f, 0.0f)) < 1e-4f);
        CHECK_FALSE(apply_clip_edit(w.joints, w.walk, {.op = "bridge", .joint = "shin_l", .t0 = 0.0f, .t1 = 0.5f * kFrame}).has_value());
    }
    SECTION("invalid edits are rejected and nothing is applied") {
        const auto fails = [&](ClipEditOp op) { return !apply_clip_edit(w.joints, w.walk, op).has_value(); };
        CHECK(fails({.op = "twist", .joint = "shin_l", .t0 = 0, .t1 = 1}));
        CHECK(fails({.op = "rotate_delta", .joint = "nope", .t0 = 0, .t1 = 1, .angle_deg = 5}));
        CHECK(fails({.op = "rotate_delta", .joint = "shin_l", .t0 = 1, .t1 = 1, .angle_deg = 5}));
        CHECK(fails({.op = "rotate_delta", .joint = "shin_l", .t0 = 0, .t1 = 1, .axis = {0, 0, 0}, .angle_deg = 5}));
        CHECK(fails({.op = "rotate_delta", .joint = "shin_l", .t0 = 0, .t1 = 1, .angle_deg = 5, .blend = "ease"}));
        CHECK(fails({.op = "translate_delta", .joint = "pelvis", .t0 = 0, .t1 = 1, .offset = {NAN, 0, 0}}));
        CHECK(fails({.op = "smooth", .t0 = 0, .t1 = 1, .passes = 0}));
        CHECK(fails({.op = "retime", .t0 = 0, .t1 = 1, .speed = 0.0f}));
        CHECK(fails({.op = "retime", .t0 = 5, .t1 = 6, .speed = 2.0f}));
        const std::vector<ClipEditOp> ops{{.op = "retime", .t0 = 0, .t1 = 1, .speed = 2.0f}, {.op = "bad"}};
        CHECK_FALSE(apply_clip_edits(w.joints, w.walk, ops).has_value());
    }
}

TEST_CASE("P2 motion QA: normal walk and idle pass", "[animation][motion_qa][p2]") {
    const MotionQaReport walk = qa(walker().walk);
    const MotionQaReport idle = qa(walker().idle);
    WARN("walk: max angular accel " << walk.max_angular_accel << " rad/s^2, max jerk " << walk.max_jerk
                                    << " m/s^3, max slide " << walk.max_slide_m << " m, max drift " << walk.max_drift_m
                                    << " m; idle: accel " << idle.max_angular_accel << ", jerk " << idle.max_jerk
                                    << ", drift " << idle.max_drift_m);
    for (const auto& s : walk.spans) UNSCOPED_INFO("walk span " << s.kind << " " << s.target << " " << s.t0 << "-" << s.t1 << " peak " << s.peak);
    CHECK(walk.passed);
    CHECK(walk.spans.empty());
    CHECK(walk.suggested_edits.empty());
    REQUIRE(walk.feet.size() == 2u);
    CHECK(walk.feet[0].contact_ratio > 0.5f);
    CHECK(walk.feet[0].contact_ratio < 0.7f);
    CHECK(walk.feet[0].contact_spans >= 2u);
    CHECK(idle.passed);
    CHECK(idle.spans.empty());
    CHECK(idle.feet[0].contact_ratio == 1.0f);
}

TEST_CASE("P2 motion QA: injected pops are found and the smoothing patch passes the re-check", "[animation][motion_qa][p2]") {
    struct Pop {
        const char* joint;
        int frame;
        std::array<f32, 3> axis;
    };
    // Frames away from touchdown / lift-off (0, 0.1, 0.5, 0.6, 1.0, 1.1, 1.5, 1.6 s).
    const Pop pops[] = {{"shin_l", 24, {1, 0, 0}}, {"thigh_r", 39, {1, 0, 0}}, {"upperarm_l", 9, {0, 0, 1}},
                        {"spine", 54, {0, 1, 0}}, {"forearm_r", 8, {1, 0, 0}}, {"head", 40, {1, 0, 0}}};
    usize detected = 0;
    for (const Pop& p : pops) {
        INFO("pop " << p.joint << " at frame " << p.frame);
        const ClipDesc bad = edited(walker().walk, {{.op = "rotate_delta", .joint = p.joint, .t0 = p.frame * kFrame,
                                                     .t1 = (p.frame + 1) * kFrame, .axis = p.axis, .angle_deg = 30.0f,
                                                     .blend = "step"}});
        const MotionQaReport r = qa(bad);
        CHECK_FALSE(r.passed);
        const bool found = count_kind(r, "popping", p.joint) >= 1u;
        CHECK(found);
        detected += found ? 1u : 0u;
        REQUIRE_FALSE(r.suggested_edits.empty());
        auto patched = apply_clip_edits(walker().joints, bad, r.suggested_edits);
        REQUIRE(patched.has_value());
        const MotionQaReport again = qa(*patched);
        for (const auto& s : again.spans) UNSCOPED_INFO("left " << s.kind << " " << s.target << " " << s.t0 << "-" << s.t1 << " peak " << s.peak);
        for (const auto& e : r.suggested_edits) UNSCOPED_INFO("edit " << e.op << " " << e.joint << " " << e.t0 << "-" << e.t1 << " passes " << e.passes);
        CHECK(again.passed);
    }
    CHECK(detected == std::size(pops));
}

TEST_CASE("P2 motion QA: intended impact frames are exempt", "[animation][motion_qa][p2]") {
    const ClipDesc bad = edited(walker().walk, {{.op = "rotate_delta", .joint = "forearm_r", .t0 = 40 * kFrame,
                                                 .t1 = 41 * kFrame, .axis = {1, 0, 0}, .angle_deg = 30.0f, .blend = "step"}});
    MotionQaOptions o;
    o.impacts.push_back({.time_sec = 40.5f * kFrame, .radius_sec = 0.1f, .label = "punch"});
    const MotionQaReport r = qa(bad, o);
    CHECK(r.passed);
    CHECK(r.exempt_count >= 1u);
    CHECK(r.suggested_edits.empty());
    REQUIRE_FALSE(r.spans.empty());
    CHECK(r.spans.front().exempt_reason == "impact:punch");
}

TEST_CASE("P2 motion QA: injected foot slides are found and the root patch passes the re-check", "[animation][motion_qa][p2]") {
    struct Slide {
        f32 t0, t1;
        std::array<f32, 3> offset;
        const char* foot;
    };
    // Root drifts during single support: the planted foot slides with it.
    const Slide slides[] = {{0.15f, 0.45f, {0.0f, 0.0f, 0.12f}, "left"},
                            {1.15f, 1.45f, {0.0f, 0.0f, -0.10f}, "left"},
                            {0.65f, 0.95f, {0.08f, 0.0f, 0.0f}, "right"}};
    usize detected = 0;
    for (const Slide& s : slides) {
        INFO("slide " << s.foot << " " << s.t0);
        const ClipDesc bad = edited(walker().walk, {{.op = "translate_delta", .joint = "pelvis", .t0 = s.t0, .t1 = s.t1,
                                                     .offset = s.offset, .blend = "ramp_hold"}});
        const MotionQaReport r = qa(bad);
        CHECK_FALSE(r.passed);
        const bool found = count_kind(r, "foot_slide", s.foot) >= 1u;
        CHECK(found);
        detected += found ? 1u : 0u;
        CHECK(r.max_slide_m > 0.05);
        auto patched = apply_clip_edits(walker().joints, bad, r.suggested_edits);
        REQUIRE(patched.has_value());
        const MotionQaReport again = qa(*patched);
        for (const auto& sp : again.spans) UNSCOPED_INFO("left " << sp.kind << " " << sp.target << " " << sp.t0 << " peak " << sp.peak);
        CHECK(again.passed);
    }
    CHECK(detected == std::size(slides));
}

TEST_CASE("P2 motion QA: torso shifted off the support polygon is COM drift", "[animation][motion_qa][p2]") {
    const ClipDesc bad = edited(walker().idle, {{.op = "translate_delta", .joint = "spine", .t0 = 0.5f, .t1 = 1.5f,
                                                 .offset = {0.6f, 0.0f, 0.0f}, .blend = "bump", .blend_sec = 0.3f}});
    const MotionQaReport r = qa(bad);
    CHECK_FALSE(r.passed);
    CHECK(count_kind(r, "com_drift") >= 1u);
    CHECK(r.max_drift_m > 0.08);
    REQUIRE_FALSE(r.suggested_edits.empty());
    CHECK(r.suggested_edits.front().op == "rotate_delta");
    CHECK(r.suggested_edits.front().joint == "spine");
    auto patched = apply_clip_edits(walker().joints, bad, r.suggested_edits);
    REQUIRE(patched.has_value());
    const MotionQaReport again = qa(*patched);
    for (const auto& sp : again.spans) UNSCOPED_INFO("left " << sp.kind << " " << sp.target << " " << sp.t0 << " peak " << sp.peak);
    CHECK(again.max_drift_m < r.max_drift_m);
    CHECK(again.passed);
}

TEST_CASE("P2 motion QA validates its input", "[animation][motion_qa][p2][validation]") {
    auto s = sample_motion(walker().joints, walker().walk, 30.0f);
    REQUIRE(s.has_value());
    CHECK(s->frame_count == 61u);
    MotionSamples broken = *s;
    broken.model_positions.pop_back();
    CHECK_FALSE(analyze_motion(broken, {}).has_value());
    MotionQaOptions o;
    o.popping_accel_limit = -1.0f;
    CHECK_FALSE(analyze_motion(*s, o).has_value());
    MotionQaOptions feet;
    feet.feet.push_back({.name = "left", .joints = {"missing_joint"}});
    CHECK_FALSE(analyze_motion(*s, feet).has_value());
    CHECK_FALSE(sample_motion(walker().joints, walker().walk, 0.0f).has_value());
}


TEST_CASE("P2 motion QA and clip edits enforce joint / frame / key limits before indexing", "[animation][motion_qa][clip_edit][p2][validation]") {
    // Sizes that only "match" through a huge or wrapped product are rejected by the caps first.
    MotionSamples tiny;
    tiny.fps = 30.0f;
    tiny.joint_names = {"root"};
    tiny.parents = {-1};
    for (const u32 frames : {kMaxMotionFrames + 1u, 0xFFFF'FFFFu}) {
        tiny.frame_count = frames;
        CHECK_FALSE(analyze_motion(tiny, {}).has_value());
    }
    MotionSamples wide;
    wide.fps = 30.0f;
    wide.frame_count = 4;
    wide.joint_names.assign(kMaxMotionJoints + 1u, "j");
    wide.parents.assign(kMaxMotionJoints + 1u, -1);
    const usize n = wide.joint_names.size() * 4u;
    wide.local_rotations.assign(n, Quat(1, 0, 0, 0));
    wide.model_positions.assign(n, Vec3(0.0f));
    wide.model_rotations.assign(n, Quat(1, 0, 0, 0));
    CHECK_FALSE(analyze_motion(wide, {}).has_value()); // consistent sizes, but over 1024 joints

    // A walker sample within the limits still passes validation; option lists are capped.
    auto s = sample_motion(walker().joints, walker().walk, 30.0f);
    REQUIRE(s.has_value());
    MotionQaOptions many;
    many.impacts.assign(kMaxMotionOptionList + 1u, MotionImpact{.time_sec = 0.5f});
    CHECK_FALSE(analyze_motion(*s, many).has_value());

    // 1024 joints x 600 s at 240 fps is over the joint-frame budget: refused before sampling.
    std::vector<JointDesc> chain(1024);
    for (usize i = 0; i < chain.size(); ++i) {
        chain[i].name = "j" + std::to_string(i);
        chain[i].parent = static_cast<i32>(i) - 1;
    }
    const ClipDesc long_clip{.name = "long", .duration_sec = 600.0f, .tracks = std::vector<JointTrack>(chain.size())};
    auto big = sample_motion(chain, long_clip, 240.0f);
    REQUIRE_FALSE(big.has_value());
    CHECK(big.error().message.find("size limits") != std::string::npos);

    // The limits are checked before ozz runs: each input below also carries something ozz would
    // reject with its own message (a NaN key, too many joints), so getting the size-limit error
    // proves no ozz skeleton or animation was built.
    const f32 nan = std::numeric_limits<f32>::quiet_NaN();
    ClipDesc poisoned = long_clip;
    poisoned.tracks[0].translations.push_back({0.0f, Vec3(nan)});
    auto pre_ozz = sample_motion(chain, poisoned, 240.0f); // joint-frames over the limit
    REQUIRE_FALSE(pre_ozz.has_value());
    CHECK(pre_ozz.error().message.find("size limits") != std::string::npos);
    std::vector<JointDesc> too_many = chain;
    too_many.push_back({.name = "extra", .parent = 0});
    const ClipDesc short_clip{.name = "short", .duration_sec = 1.0f, .tracks = {}};
    auto joints_over = sample_motion(too_many, short_clip, 30.0f); // build_skeleton says "joint count"
    REQUIRE_FALSE(joints_over.has_value());
    CHECK(joints_over.error().message.find("size limits") != std::string::npos);
    ClipDesc many_keys{.name = "keys", .duration_sec = 1.0f, .tracks = std::vector<JointTrack>(walker().joints.size())};
    many_keys.tracks[0].translations.assign(kMaxMotionClipKeys + 1u, {0.5f, Vec3(0.0f)});
    many_keys.tracks[0].translations.front().value = Vec3(nan);
    auto keys_over = sample_motion(walker().joints, many_keys, 30.0f);
    REQUIRE_FALSE(keys_over.has_value());
    CHECK(keys_over.error().message.find("size limits") != std::string::npos);

    // Clip edits: over-long input, retime chains past 600 s and windows past the key budget fail.
    const ClipDesc too_long{.name = "x", .duration_sec = 601.0f, .tracks = {}};
    CHECK_FALSE(apply_clip_edit(walker().joints, too_long, {.op = "smooth", .t0 = 0, .t1 = 1}).has_value());
    const std::vector<ClipEditOp> stretch{{.op = "retime", .t0 = 0.0f, .t1 = 2.0f, .speed = 0.05f},
                                          {.op = "retime", .t0 = 0.0f, .t1 = 40.0f, .speed = 0.05f}};
    auto stretched = apply_clip_edits(walker().joints, walker().walk, stretch); // 2 s -> 40 s -> 800 s
    REQUIRE_FALSE(stretched.has_value());
    CHECK(stretched.error().message.find("600") != std::string::npos);
    auto budget = apply_clip_edit(chain, long_clip, {.op = "smooth", .t0 = 0.0f, .t1 = 600.0f, .fps = 240.0f});
    REQUIRE_FALSE(budget.has_value()); // 144001 keys x 2048 channels
    CHECK(budget.error().message.find("keys") != std::string::npos);
    CHECK(apply_clip_edit(chain, long_clip, {.op = "smooth", .joint = "j3", .t0 = 0.0f, .t1 = 600.0f, .fps = 240.0f}).has_value());

    // The budget counts exactly: keys a window replaces are subtracted. 14 joints keyed on both
    // channels at 240 fps for 600 s hold 4032028 keys; re-smoothing one of them keeps the count,
    // so it is accepted although count + window (4320030) is over the limit.
    ClipDesc dense = long_clip;
    for (usize j = 0; j < 14; ++j) {
        for (u32 f = 0; f <= 144'000u; ++f) {
            const f32 t = static_cast<f32>(f) / 240.0f;
            dense.tracks[j].translations.push_back({t, Vec3(0.0f)});
            dense.tracks[j].rotations.push_back({t, Quat(1, 0, 0, 0)});
        }
    }
    REQUIRE(clip_key_count(dense) == 4'032'028u);
    auto resmoothed = apply_clip_edit(chain, dense, {.op = "smooth", .joint = "j0", .t0 = 0.0f, .t1 = 600.0f, .fps = 240.0f});
    REQUIRE(resmoothed.has_value());
    CHECK(clip_key_count(*resmoothed) == 4'032'028u);
    // A fresh joint adds a whole window on two channels and does not fit.
    CHECK_FALSE(apply_clip_edit(chain, dense, {.op = "smooth", .joint = "j20", .t0 = 0.0f, .t1 = 600.0f, .fps = 240.0f}).has_value());
}
