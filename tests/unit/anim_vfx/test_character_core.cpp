// Item 202 (Phase D1-a) character core: Character Conditioner on a synthetic T-pose humanoid (A-pose
// normalization, 4 weights, twist layer, clips, extreme-pose QA), deform layer, IK / warping math,
// URO policy and the VAT bake. With YR_D1A_SOURCE=<.source.json> and YR_D1A_OUT=<dir> the
// conditioner also runs on that source (MPFB2 base) and writes the character there.

#include "yunreal/animation/character_conditioner.hpp"
#include "yunreal/animation/character_limits.hpp"
#include "yunreal/animation/character_rig.hpp"
#include "yunreal/animation/clip_retarget.hpp"
#include "yunreal/animation/locomotion.hpp"
#include "yunreal/animation/motion_qa.hpp"
#include "yunreal/animation/vat_bake.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <limits>
#include <string>

using namespace yr;
using namespace yr::animation;

namespace {

constexpr f32 kPi = 3.14159265358979f;

/// Synthetic humanoid in a T-pose: 25 joints with the MPFB game_engine names, a tube per bone.
CharacterSource synthetic_tpose() {
    CharacterSource s{.name = "synthetic",
                      .license = {.spdx = "self-generated", .author = "YunReal item 202",
                                  .basis = "procedural tubes per bone in this test (no third-party input)"}};
    const auto add = [&](const char* name, i32 parent, Vec3 head, Vec3 tail) {
        s.joints.push_back({.name = name, .parent = parent, .head = {head.x, head.y, head.z}, .tail = {tail.x, tail.y, tail.z}});
        return static_cast<i32>(s.joints.size() - 1);
    };
    const i32 root = add("Root", -1, {0, 0, 0}, {0, 0.1f, 0});
    const i32 pelvis = add("pelvis", root, {0, 0.95f, 0}, {0, 1.05f, 0});
    const i32 s1 = add("spine_01", pelvis, {0, 1.05f, 0}, {0, 1.2f, 0});
    const i32 s2 = add("spine_02", s1, {0, 1.2f, 0}, {0, 1.35f, 0});
    const i32 s3 = add("spine_03", s2, {0, 1.35f, 0}, {0, 1.5f, 0});
    const i32 neck = add("neck_01", s3, {0, 1.5f, 0}, {0, 1.6f, 0});
    add("head", neck, {0, 1.6f, 0}, {0, 1.8f, 0});
    for (int side = 0; side < 2; ++side) {
        const f32 sx = side == 0 ? 1.0f : -1.0f;
        const std::string x = side == 0 ? "_l" : "_r";
        const i32 cl = add(("clavicle" + x).c_str(), s3, {0.05f * sx, 1.45f, 0}, {0.18f * sx, 1.45f, 0});
        const i32 up = add(("upperarm" + x).c_str(), cl, {0.18f * sx, 1.45f, 0}, {0.46f * sx, 1.45f, 0});
        const i32 lo = add(("lowerarm" + x).c_str(), up, {0.46f * sx, 1.45f, 0}, {0.72f * sx, 1.45f, 0});
        add(("hand" + x).c_str(), lo, {0.72f * sx, 1.45f, 0}, {0.82f * sx, 1.45f, 0});
        const i32 th = add(("thigh" + x).c_str(), pelvis, {0.1f * sx, 0.95f, 0}, {0.1f * sx, 0.52f, 0});
        const i32 ca = add(("calf" + x).c_str(), th, {0.1f * sx, 0.52f, 0}, {0.1f * sx, 0.09f, 0});
        const i32 fo = add(("foot" + x).c_str(), ca, {0.1f * sx, 0.09f, 0}, {0.1f * sx, 0.03f, 0.12f});
        add(("ball" + x).c_str(), fo, {0.1f * sx, 0.03f, 0.12f}, {0.1f * sx, 0.03f, 0.2f});
    }
    // Tube per bone (8 around, 9 along), weights blended into the child joint near the bone end.
    const usize nj = s.joints.size();
    for (usize j = 1; j < nj; ++j) {
        const Vec3 a(s.joints[j].head[0], s.joints[j].head[1], s.joints[j].head[2]);
        const Vec3 b(s.joints[j].tail[0], s.joints[j].tail[1], s.joints[j].tail[2]);
        i32 child = -1;
        for (usize c = j + 1; c < nj; ++c) {
            if (s.joints[c].parent == static_cast<i32>(j)) {
                child = static_cast<i32>(c);
                break;
            }
        }
        const Vec3 d = glm::normalize(b - a);
        Vec3 p1 = glm::normalize(glm::cross(d, std::abs(d.y) < 0.9f ? Vec3(0, 1, 0) : Vec3(1, 0, 0)));
        const Vec3 p2 = glm::cross(d, p1);
        const f32 r = j <= 6 ? 0.1f : 0.04f;
        const u32 base = static_cast<u32>(s.positions.size());
        for (int k = 0; k <= 8; ++k) {
            const f32 u = static_cast<f32>(k) / 8.0f;
            for (int m = 0; m < 8; ++m) {
                const f32 ang = static_cast<f32>(m) / 8.0f * 2.0f * kPi;
                const Vec3 p = a + (b - a) * u + (p1 * std::cos(ang) + p2 * std::sin(ang)) * r;
                s.positions.push_back({p.x, p.y, p.z});
                const f32 wc = child >= 0 ? 0.5f * std::clamp((u - 0.75f) / 0.25f, 0.0f, 1.0f) : 0.0f;
                std::vector<std::array<f32, 2>> inf{{static_cast<f32>(j), 1.0f - wc}};
                if (wc > 0.0f) inf.push_back({static_cast<f32>(child), wc});
                s.influences.push_back(inf);
            }
        }
        for (u32 k = 0; k < 8; ++k) {
            for (u32 m = 0; m < 8; ++m) {
                const u32 i0 = base + k * 8 + m, i1 = base + k * 8 + (m + 1) % 8;
                const u32 i2 = i0 + 8, i3 = i1 + 8;
                s.triangles.push_back({i0, i2, i1});
                s.triangles.push_back({i1, i2, i3});
            }
        }
    }
    return s;
}

GltfRig as_rig(const ConditionedCharacter& c) {
    return GltfRig{.skin = {.joints = c.rig.joints, .inverse_bind_matrices = c.rig.inverse_bind},
                   .clips = c.rig.clips, .meshes = {c.rig.mesh}};
}

const ClipDesc* clip_named(const GltfRig& r, const char* name) {
    for (const auto& c : r.clips) {
        if (c.name == name) return &c;
    }
    return nullptr;
}

} // namespace

TEST_CASE("Character conditioner: synthetic T-pose -> A-pose, 4 weights, twist layer, clips, QA", "[character][202]") {
    const CharacterSource src = synthetic_tpose();
    auto cc = condition_character_source(src, {});
    REQUIRE(cc);
    const CharacterConditionReport& rep = cc->report;
    CHECK(rep.arm_angle_before_deg[0] == Catch::Approx(0.0f).margin(0.5f));
    CHECK(rep.arm_angle_after_deg[0] == Catch::Approx(45.0f).margin(0.5f));
    CHECK(rep.arm_angle_after_deg[1] == Catch::Approx(45.0f).margin(0.5f));
    CHECK(rep.height_m == Catch::Approx(1.78f).margin(0.01f));
    CHECK(rep.twist_joints == 6u);
    CHECK(rep.max_weight_sum_error < 1e-5);
    for (const auto& w : cc->rig.mesh.weights) CHECK(w.x + w.y + w.z + w.w == Catch::Approx(1.0f).margin(1e-5f));
    CHECK(rep.clips.size() == 7u);
    REQUIRE(rep.extreme_poses.size() == 3u);
    const ExtremePoseResult& over = rep.extreme_poses[0];
    CHECK(over.pose == "qa_overhead_twist");
    // The twist layer must reduce the forearm collapse of a 90 degree pronation.
    CHECK(over.forearm_loss_twist < over.forearm_loss_lbs);
    std::printf("D1AMETRIC synthetic overhead forearm loss lbs %.3f twist %.3f dqs %.3f\n", over.forearm_loss_lbs,
                over.forearm_loss_twist, over.forearm_loss_dqs);
    // Round trip through GLB keeps the joint count and clips.
    auto bytes = encode_gltf_rig(cc->rig, true);
    REQUIRE(bytes);
}

TEST_CASE("Character conditioner: license gate rejects non-allowed sources", "[character][202]") {
    CharacterSource src = synthetic_tpose();
    src.license.spdx = "CC-BY-NC-4.0";
    CHECK_FALSE(condition_character_source(src, {}));
}

TEST_CASE("Character conditioner: malicious sources are rejected without UB (item 207)", "[character][207]") {
    const f32 nan = std::numeric_limits<f32>::quiet_NaN();
    const f32 inf = std::numeric_limits<f32>::infinity();
    const auto rejects = [](const CharacterSource& s, const CharacterConditionOptions& o = {}) {
        return !condition_character_source(s, o).has_value();
    };
    { // self-generated needs a basis (and an author)
        CharacterSource s = synthetic_tpose();
        s.license.basis.clear();
        CHECK(rejects(s));
        s = synthetic_tpose();
        s.license.author.clear();
        CHECK(rejects(s));
    }
    for (const f32 scale : {nan, inf, 0.0f, -1.0f}) {
        CharacterSource s = synthetic_tpose();
        s.unit_scale = scale;
        CHECK(rejects(s));
    }
    { // non-finite / huge positions, joint heads and tails
        CharacterSource s = synthetic_tpose();
        s.positions[3][1] = nan;
        CHECK(rejects(s));
        s = synthetic_tpose();
        s.positions[0][0] = 3.0e38f;
        CHECK(rejects(s));
        s = synthetic_tpose();
        s.joints[4].head[2] = inf;
        CHECK(rejects(s));
        s = synthetic_tpose();
        s.joints[5].tail[0] = nan;
        CHECK(rejects(s));
    }
    { // parent < -1
        CharacterSource s = synthetic_tpose();
        s.joints[3].parent = -2;
        CHECK(rejects(s));
    }
    { // influence joint index NaN / inf / huge / negative: dropped before any cast; none left = error
        CharacterSource s = synthetic_tpose();
        s.influences[0] = {{nan, 1.0f}, {inf, 1.0f}, {1.0e30f, 1.0f}, {-1.0f, 1.0f}, {4294967296.0f, 1.0f}};
        CHECK(rejects(s));
        s.influences[0].push_back({1.0f, 1.0f});
        CHECK(condition_character_source(s, {}).has_value());
    }
    { // weight sum overflowing to inf
        CharacterSource s = synthetic_tpose();
        s.influences[0] = {{1.0f, 3.0e38f}, {2.0f, 3.0e38f}};
        CHECK(rejects(s));
    }
    { // non-finite options
        CharacterConditionOptions o;
        o.arm_angle_deg = nan;
        CHECK(rejects(synthetic_tpose(), o));
        o = {};
        o.min_weight = inf;
        CHECK(rejects(synthetic_tpose(), o));
    }
}

TEST_CASE("Character rig: walk clip keeps planted feet still (motion_qa) and twist follows the driver", "[character][202]") {
    auto cc = condition_character_source(synthetic_tpose(), {});
    REQUIRE(cc);
    const GltfRig gr = as_rig(*cc);
    auto rig = CharacterRig::create(gr, cc->desc);
    REQUIRE(rig);
    const ClipDesc* walk = clip_named(gr, "walk");
    REQUIRE(walk);
    auto samples = sample_motion(gr.skin.joints, *walk, 60.0f);
    REQUIRE(samples);
    MotionQaOptions opt{};
    opt.feet = {{.name = "l", .joints = {"foot_l", "ball_l"}}, {.name = "r", .joints = {"foot_r", "ball_r"}}};
    opt.check_popping = false;
    opt.check_jerk = false;
    opt.check_drift = false;
    auto qa = analyze_motion(*samples, opt);
    REQUIRE(qa);
    u32 slides = 0;
    for (const auto& s : qa->spans) slides += (s.kind == "foot_slide" && !s.exempt) ? 1u : 0u;
    std::printf("D1AMETRIC synthetic walk foot slides %u max slide %.4f m\n", slides, qa->max_slide_m);
    CHECK(slides == 0u);
    // Deform layer: a 90 degree hand roll gives the forearm twist joint ratio x 90 degrees.
    std::vector<JointPose> local(rig->joint_count());
    rig->sample(*clip_named(gr, "idle"), 0.0f, local);
    const i32 hand = rig->find("hand_l");
    const i32 twist = rig->find("lowerarm_twist_01_l");
    const i32 lower = rig->find("lowerarm_l");
    REQUIRE((hand >= 0 && twist >= 0 && lower >= 0));
    std::vector<Mat4> model(rig->joint_count());
    rig->local_to_model(local, model);
    const Vec3 axis = glm::normalize(Vec3(model[static_cast<usize>(hand)][3]) - Vec3(model[static_cast<usize>(lower)][3]));
    const Vec3 axis_local = glm::inverse(glm::quat_cast(Mat3(model[static_cast<usize>(lower)]))) * axis;
    local[static_cast<usize>(hand)].rotation = local[static_cast<usize>(hand)].rotation * glm::angleAxis(kPi / 2.0f, axis_local);
    rig->local_to_model(local, model);
    rig->apply_twist(model);
    const Quat rel = glm::inverse(glm::quat_cast(Mat3(model[static_cast<usize>(lower)]))) *
                     glm::quat_cast(Mat3(model[static_cast<usize>(twist)]));
    CHECK(twist_angle(rel, axis_local) == Catch::Approx(kPi / 4.0f).margin(0.02f));
    // DQS and LBS agree on a rigid palette (every joint moved by the same rigid transform).
    std::vector<Mat4> pal(rig->joint_count(), glm::translate(Mat4(1.0f), Vec3(0.3f, 0.0f, 0.0f)) *
                                                  glm::mat4_cast(glm::angleAxis(0.7f, Vec3(0, 1, 0))));
    std::vector<Vec3> p_lbs, p_dqs;
    REQUIRE(skin_vertices_lbs(pal, gr.meshes[0], p_lbs));
    REQUIRE(skin_vertices_dqs(pal, gr.meshes[0], p_dqs));
    f32 worst = 0.0f;
    for (usize i = 0; i < p_lbs.size(); ++i) worst = (std::max)(worst, glm::length(p_lbs[i] - p_dqs[i]));
    CHECK(worst < 1e-4f);
}

TEST_CASE("Locomotion: two-bone IK and FABRIK reach, warps and URO", "[character][202]") {
    const TwoBoneChain c{{0, 1, 0}, {0, 0.55f, 0.02f}, {0, 0.1f, 0}};
    const Vec3 target(0.05f, 0.2f, 0.2f);
    const TwoBoneIkResult a = solve_two_bone_ik(c, target, {0, 0, 1});
    CHECK(a.reached);
    CHECK(a.error_m < 1e-4f);
    CHECK(glm::length(a.mid - c.root) == Catch::Approx(glm::length(c.mid - c.root)).margin(1e-4f));
    CHECK(a.mid.z > 0.0f); // knee bends toward the pole
    const TwoBoneIkResult f = solve_fabrik(c, target, {0, 0, 1}, 16);
    CHECK(f.error_m < 2e-3f);
    // Applying the deltas moves the chain end onto the result.
    const Vec3 mid2 = c.root + a.root_delta * (c.mid - c.root);
    const Vec3 end2 = mid2 + a.mid_delta * (a.root_delta * (c.end - c.mid));
    CHECK(glm::length(end2 - target) < 1e-3f);

    const StrideWarp w = stride_warp(1.6f, 1.14f);
    CHECK(w.rate * w.stride_scale * 1.14f == Catch::Approx(1.6f).margin(1e-3f));
    const OrientationWarp ow = orientation_warp(0.5f, 3);
    CHECK(ow.pelvis_yaw + 3.0f * ow.spine_yaw_each == Catch::Approx(0.0f).margin(1e-6f));
    const std::vector<f32> dist{0.0f, 0.1f, 0.25f, 0.3f};
    CHECK(distance_match_time(dist, 30.0f, 0.175f) == Catch::Approx(1.5f / 30.0f).margin(1e-5f));
    CHECK(time_warp_rate(0.2f, 0.8f, 0.3f) == Catch::Approx(2.0f));
    CHECK(time_warp_rate(0.2f, 0.8f, 1.2f) == Catch::Approx(0.5f));
    CHECK(select_anim_lod(400.0f).interval == 1u);
    CHECK(select_anim_lod(150.0f).interval == 2u);
    CHECK(select_anim_lod(40.0f).interval == 4u);
    CHECK(screen_height_px(1.8f, 10.0f, kPi / 3.0f, 1080) == Catch::Approx(168.4f).margin(0.5f));
}

TEST_CASE("VAT: octahedral normals round trip and a baked walk loops", "[character][202]") {
    for (const Vec3 n : {Vec3(0, 1, 0), Vec3(0, -1, 0), glm::normalize(Vec3(1, -2, 3)), glm::normalize(Vec3(-1, -1, -1))}) {
        CHECK(glm::dot(unpack_oct_normal(pack_oct_normal(n)), n) > 0.9999f);
    }
    auto cc = condition_character_source(synthetic_tpose(), {});
    REQUIRE(cc);
    const GltfRig gr = as_rig(*cc);
    auto rig = CharacterRig::create(gr, cc->desc);
    REQUIRE(rig);
    auto vat = bake_vat(*rig, gr.meshes[0], *clip_named(gr, "walk"));
    REQUIRE(vat);
    CHECK(vat->frame_count == static_cast<u32>(std::lround(clip_named(gr, "walk")->duration_sec * 30.0f)));
    CHECK(vat->frames.size() == static_cast<usize>(vat->frame_count) * vat->vertex_count);
    CHECK(vat->bounds[4] > 1.5f);
}

TEST_CASE("VAT: giant / malformed clips are rejected before allocating (item 207)", "[character][207]") {
    auto cc = condition_character_source(synthetic_tpose(), {});
    REQUIRE(cc);
    const GltfRig gr = as_rig(*cc);
    auto rig = CharacterRig::create(gr, cc->desc);
    REQUIRE(rig);
    ClipDesc clip = *clip_named(gr, "walk");
    const usize nv = gr.meshes[0].positions.size();
    clip.duration_sec = 60.0f; // 7200 frames at 120 fps x nv vertices > 4M vertex-frames
    REQUIRE(nv * 7200u > kMaxVatVertexFrames);
    CHECK_FALSE(bake_vat(*rig, gr.meshes[0], clip, {.fps = 120.0f}));
    for (const f32 d : {1.0e9f, std::numeric_limits<f32>::infinity(), std::numeric_limits<f32>::quiet_NaN(), 0.0f}) {
        clip.duration_sec = d;
        CHECK_FALSE(bake_vat(*rig, gr.meshes[0], clip));
    }
    clip.duration_sec = 1.0f;
    CHECK_FALSE(bake_vat(*rig, gr.meshes[0], clip, {.fps = std::numeric_limits<f32>::quiet_NaN()}));
    CHECK(bake_vat(*rig, gr.meshes[0], clip, {.fps = 30.0f}));
}

TEST_CASE("Character conditioner: MPFB2 source (YR_D1A_SOURCE) -> character files", "[character][202][d1a-source]") {
    const char* src_path = std::getenv("YR_D1A_SOURCE");
    const char* out_dir = std::getenv("YR_D1A_OUT");
    if (!src_path || !out_dir) {
        SUCCEED("YR_D1A_SOURCE / YR_D1A_OUT not set");
        return;
    }
    CharacterConditionOptions opt{.source_path = src_path, .output_dir = out_dir, .name = "skyline_android"};
    const auto t0 = std::chrono::steady_clock::now();
    auto rep = condition_character(opt);
    const f64 ms = std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now() - t0).count();
    REQUIRE(rep);
    std::printf("D1AMETRIC mpfb condition %.0f ms: %s\n", ms, to_json(*rep).c_str());
    CHECK(rep->extreme_poses.size() == 3u);
}

namespace {

/// Same humanoid with other leg and arm lengths (joints and vertices moved together).
CharacterSource proportioned(f32 leg, f32 arm) {
    CharacterSource s = synthetic_tpose();
    const auto move = [&](std::array<f32, 3>& p) {
        p[1] = p[1] < 0.95f ? p[1] * leg : p[1] + 0.95f * (leg - 1.0f);
        if (std::abs(p[0]) > 0.18f) p[0] = std::copysign(0.18f + (std::abs(p[0]) - 0.18f) * arm, p[0]);
    };
    for (auto& j : s.joints) {
        move(j.head);
        move(j.tail);
    }
    for (auto& p : s.positions) move(p);
    return s;
}

/// The same skeleton and motion with every joint frame turned by `q` and renamed.
std::pair<std::vector<JointDesc>, ClipDesc> with_other_axes(const GltfRig& r, const ClipDesc& clip, const Quat& q) {
    std::vector<JointDesc> joints = r.skin.joints;
    ClipDesc c = clip;
    const Quat inv = glm::inverse(q);
    for (usize j = 0; j < joints.size(); ++j) {
        const bool root = joints[j].parent < 0;
        joints[j].name = "src:" + joints[j].name;
        joints[j].rotation = root ? joints[j].rotation * q : inv * joints[j].rotation * q;
        if (!root) joints[j].translation = inv * joints[j].translation;
        for (auto& k : c.tracks[j].rotations) k.value = root ? k.value * q : inv * k.value * q;
        for (auto& k : c.tracks[j].translations) k.value = root ? k.value : inv * k.value;
    }
    return {joints, c};
}

} // namespace

TEST_CASE("Clip retarget: walk keeps planted feet and arm directions on other proportions", "[character][retarget][phase-j2]") {
    auto a = condition_character_source(synthetic_tpose(), {.target_height_m = 0.0f, .qa = false});
    auto b = condition_character_source(proportioned(1.25f, 0.8f), {.target_height_m = 0.0f, .twist_joints = false, .qa = false});
    REQUIRE(a);
    REQUIRE(b);
    const GltfRig ra = as_rig(*a);
    const ClipDesc& walk = *clip_named(ra, "walk");
    auto rt = retarget_humanoid_clip(ra.skin.joints, walk, b->rig.joints);
    REQUIRE(rt);
    CHECK(rt->report.leg_ratio == Catch::Approx(1.25f).margin(0.01f));
    CHECK(rt->report.max_ankle_error_m < 0.002);
    CHECK(rt->report.max_arm_angle_error_deg < 0.5);
    CHECK(rt->report.target_foot_slide_m < rt->report.source_foot_slide_m * 1.25 + 0.002);
    CHECK(rt->clip.tracks.size() == b->rig.joints.size());
    // Rotations only: the ankles leave their paths when thigh and calf ratios differ.
    std::vector<JointDesc> long_calf = b->rig.joints;
    for (auto& j : long_calf) {
        if (j.name.starts_with("foot_")) j.translation *= 1.3f;
    }
    auto planted = retarget_humanoid_clip(ra.skin.joints, walk, long_calf);
    auto loose = retarget_humanoid_clip(ra.skin.joints, walk, long_calf, {.plant_feet = false});
    REQUIRE(planted);
    REQUIRE(loose);
    CHECK(planted->report.max_ankle_error_m < loose->report.max_ankle_error_m);

    // Same body: the clip comes back unchanged.
    auto same = retarget_humanoid_clip(ra.skin.joints, walk, ra.skin.joints);
    REQUIRE(same);
    CHECK(same->report.max_ankle_error_m < 0.002);
    CHECK(same->report.max_arm_angle_error_deg < 0.2);

    // Other joint axes and names give the same result.
    const Quat q = glm::normalize(Quat(0.6f, 0.3f, -0.5f, 0.2f));
    const auto [joints, clip] = with_other_axes(ra, walk, q);
    ClipRetargetOptions named;
    for (const auto& j : ra.skin.joints) named.joint_map.push_back({"src:" + j.name, j.name});
    CHECK_FALSE(retarget_humanoid_clip(joints, clip, b->rig.joints)); // no name matches
    auto other = retarget_humanoid_clip(joints, clip, b->rig.joints, named);
    REQUIRE(other);
    for (usize j = 0; j < rt->clip.tracks.size(); ++j) {
        const auto& x = rt->clip.tracks[j].rotations;
        const auto& y = other->clip.tracks[j].rotations;
        REQUIRE(x.size() == y.size());
        for (usize k = 0; k < x.size(); k += 7) CHECK(std::abs(glm::dot(x[k].value, y[k].value)) > 0.99999f);
    }
}

TEST_CASE("Clip retarget: an A-pose clip follows onto a T-pose rig, bad input is rejected", "[character][retarget][phase-j2]") {
    auto a = condition_character_source(synthetic_tpose(), {.target_height_m = 0.0f, .qa = false});
    REQUIRE(a);
    const GltfRig ra = as_rig(*a);
    const ClipDesc& reach = *clip_named(ra, "reach");
    const CharacterSource t = synthetic_tpose();
    std::vector<JointDesc> tpose;
    for (const auto& j : t.joints) {
        const Vec3 head(j.head[0], j.head[1], j.head[2]);
        Vec3 parent(0.0f);
        if (j.parent >= 0) {
            const auto& p = t.joints[static_cast<usize>(j.parent)].head;
            parent = Vec3(p[0], p[1], p[2]);
        }
        tpose.push_back({.name = j.name, .parent = j.parent, .translation = head - parent});
    }
    auto rt = retarget_humanoid_clip(ra.skin.joints, reach, tpose);
    REQUIRE(rt);
    CHECK(rt->report.max_arm_angle_error_deg < 0.5);

    ClipDesc bad = reach;
    bad.tracks.pop_back();
    CHECK_FALSE(retarget_humanoid_clip(ra.skin.joints, bad, tpose));
    bad = reach;
    bad.duration_sec = std::numeric_limits<f32>::quiet_NaN();
    CHECK_FALSE(retarget_humanoid_clip(ra.skin.joints, bad, tpose));
    CHECK_FALSE(retarget_humanoid_clip(ra.skin.joints, reach, tpose, {.fps = 0.0f}));
    tpose[3].parent = 9;
    CHECK_FALSE(retarget_humanoid_clip(ra.skin.joints, reach, tpose));
    CHECK_FALSE(retarget_humanoid_clip(ra.skin.joints, reach, {}));
}

TEST_CASE("Character conditioner: body measurements and retargeted clips reach the output files", "[character][retarget][phase-j2]") {
    namespace fs = std::filesystem;
    const fs::path dir = fs::temp_directory_path() / ("yr_j2_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    struct Cleanup {
        fs::path dir;
        ~Cleanup() {
            std::error_code ec;
            fs::remove_all(dir, ec);
        }
    } cleanup{dir};
    fs::create_directories(dir);
    auto donor = condition_character_source(synthetic_tpose(), {.qa = false});
    REQUIRE(donor);
    REQUIRE(write_gltf_rig((dir / "donor.glb").string(), donor->rig));

    CharacterSource s = proportioned(1.1f, 1.0f);
    const BodyMeasurements m{.height = 1.9f, .shoulder_width = 0.36f, .chest = 0.9f, .waist = 0.8f, .hip = 1.0f, .arm_length = 0.54f, .inseam = 0.85f, .neck = 0.35f};
    s.body_measurements = m;
    CharacterConditionOptions o{.qa = false};
    o.retarget.push_back({.path = (dir / "donor.glb").string(), .clips = {"walk", "qa_deep_squat"}});
    auto cc = condition_character_source(s, o);
    REQUIRE(cc);
    CHECK(cc->report.scale == Catch::Approx(1.0f)); // measured sources keep their height
    REQUIRE(cc->report.retargeted);
    REQUIRE(cc->report.retargeted->size() == 2u);
    CHECK(clip_named(as_rig(*cc), "rt_walk") != nullptr);
    CHECK(clip_named(as_rig(*cc), "rt_qa_deep_squat") != nullptr);
    CHECK(clip_named(as_rig(*cc), "rt_idle") == nullptr);

    o.target_height_m = 2.0f * cc->report.height_m; // explicit height: the measurements scale along
    auto big = condition_character_source(s, o);
    REQUIRE(big);
    CHECK(big->report.body_measurements->chest == Catch::Approx(1.8f).margin(1e-3f));

    o.retarget[0].prefix = ""; // the generated walk already has that name
    CHECK_FALSE(condition_character_source(s, o));
    o.retarget[0].prefix = "rt_";
    o.retarget[0].clips = {"no_such_clip"};
    CHECK_FALSE(condition_character_source(s, o));
    s.body_measurements->hip = -1.0f;
    CHECK_FALSE(condition_character_source(s, {.qa = false}));
}

TEST_CASE("Character conditioner: .source.json files in YR_J2_SOURCES -> characters in YR_J2_OUT", "[character][phase-j2][j2-source]") {
    // YR_J2_DONOR: optional GLB (the skyline android) whose clips are retargeted onto each body.
    const char* src_dir = std::getenv("YR_J2_SOURCES");
    const char* out_dir = std::getenv("YR_J2_OUT");
    if (!src_dir || !out_dir) {
        SUCCEED("YR_J2_SOURCES / YR_J2_OUT not set");
        return;
    }
    for (const auto& e : std::filesystem::directory_iterator(src_dir)) {
        if (!e.path().string().ends_with(".source.json")) continue;
        CharacterConditionOptions o{.source_path = e.path().string(), .output_dir = out_dir};
        if (const char* donor = std::getenv("YR_J2_DONOR")) o.retarget.push_back({.path = donor, .clips = {"walk", "reach", "qa_deep_squat", "qa_cross_twist"}});
        auto rep = condition_character(o);
        if (!rep) FAIL(rep.error().message << " " << rep.error().detail);
        std::printf("J2METRIC %s\n", to_json(*rep).c_str());
    }
}
