// Phase G3-a: Comprehensive unit tests & quantitative metrics for engine/anim (ozz-animation v0.17).

#include "yunreal/anim/anim_graph.hpp"
#include "yunreal/animation/character_animator.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <random>
#include <vector>

using namespace yr;
using namespace yr::anim;

namespace {

std::shared_ptr<const animation::CharacterAsset> load_android() {
    static std::shared_ptr<const animation::CharacterAsset> cached = [] {
        auto r = animation::load_character_asset(std::string(YR_SAMPLES_DIR) +
                                                 "/skyline42/characters/skyline_android.character.json");
        REQUIRE(r.has_value());
        return *r;
    }();
    return cached;
}

f64 now_us() {
    return std::chrono::duration<f64, std::micro>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

f32 quat_angle_deg(const Quat& a, const Quat& b) {
    const f32 d = std::min(1.0f, std::abs(glm::dot(glm::normalize(a), glm::normalize(b))));
    return glm::degrees(2.0f * std::acos(d));
}

/// Synthetic 4-joint chain (Root -> Upper -> Lower -> End) for exact analytic IK & root-motion tests.
animation::SkeletonDesc make_chain_skeleton() {
    animation::SkeletonDesc sk;
    sk.joints = {
        {.name = "Root", .parent = -1, .translation = {0.0f, 0.0f, 0.0f}},
        {.name = "Upper", .parent = 0, .translation = {0.0f, 1.0f, 0.0f}},
        {.name = "Lower", .parent = 1, .translation = {0.0f, 0.5f, 0.0f}},
        {.name = "End", .parent = 2, .translation = {0.0f, 0.5f, 0.0f}},
    };
    return sk;
}

animation::ClipDesc make_root_motion_clip(const std::string& name, f32 duration, Vec3 end_pos, f32 end_yaw_rad,
                                          u32 samples = 31) {
    animation::ClipDesc clip;
    clip.name = name;
    clip.duration_sec = duration;
    clip.tracks.resize(4);
    for (u32 i = 0; i < samples; ++i) {
        const f32 u = static_cast<f32>(i) / static_cast<f32>(samples - 1u);
        const f32 t = u * duration;
        clip.tracks[0].translations.push_back({t, end_pos * u});
        clip.tracks[0].rotations.push_back({t, glm::angleAxis(end_yaw_rad * u, Vec3(0.0f, 1.0f, 0.0f))});
        // Add subtle upper joint oscillation so the baked clip is non-trivial.
        clip.tracks[1].rotations.push_back({t, glm::angleAxis(0.25f * std::sin(u * 6.283185f), Vec3(1.0f, 0.0f, 0.0f))});
    }
    return clip;
}

} // namespace

TEST_CASE("g3a: ozz v0.17 GetRestPoseModelSpace matches CharacterRig rest_model", "[g3a][ozz17]") {
    auto a = load_android();
    auto lib = AnimLibrary::create(a->crig, a->rig.clips);
    REQUIRE(lib.has_value());
    const auto rest_ozz = (*lib)->rest_model_matrices();
    const auto rest_rig = a->crig.rest_model();
    REQUIRE(rest_ozz.size() == rest_rig.size());
    f32 max_err = 0.0f;
    for (usize j = 0; j < rest_ozz.size(); ++j) {
        max_err = std::max(max_err, glm::length(Vec3(rest_ozz[j][3]) - Vec3(rest_rig[j][3])));
    }
    CHECK(max_err < 1e-4f);
}

TEST_CASE("g3a: 1D and 2D blend spaces (Delaunay barycentric, hull projection, phase sync)", "[g3a][blendspace]") {
    // 1D blend space
    const std::vector<BlendSpace1D::Entry> e1 = {
        {.clip_index = 0, .coord = 0.0f, .rate_scale = 1.0f, .duration_sec = 2.0f},
        {.clip_index = 1, .coord = 1.2f, .rate_scale = 1.0f, .duration_sec = 1.0f},
        {.clip_index = 2, .coord = 3.6f, .rate_scale = 1.2f, .duration_sec = 0.6f},
    };
    auto bs1 = BlendSpace1D::create(e1, true);
    REQUIRE(bs1.has_value());

    const auto lo = bs1->evaluate(-1.0f);
    REQUIRE(lo.count == 1u);
    CHECK(lo.weights[0].clip_index == 0u);
    CHECK(lo.weights[0].weight == Catch::Approx(1.0f));

    const auto mid = bs1->evaluate(0.6f);
    REQUIRE(mid.count == 2u);
    CHECK(mid.weights[0].weight == Catch::Approx(0.5f));
    CHECK(mid.weights[1].weight == Catch::Approx(0.5f));
    CHECK(mid.effective_duration_sec == Catch::Approx(1.5f));

    const auto hi = bs1->evaluate(5.0f);
    REQUIRE(hi.count == 1u);
    CHECK(hi.weights[0].clip_index == 2u);

    // 2D blend space (5-point directional cross)
    const std::vector<BlendSpace2D::Entry> e2 = {
        {.clip_index = 0, .coord = {0.0f, 0.0f}, .rate_scale = 1.0f, .duration_sec = 2.0f},
        {.clip_index = 1, .coord = {0.0f, 1.0f}, .rate_scale = 1.0f, .duration_sec = 1.0f},
        {.clip_index = 2, .coord = {0.0f, -1.0f}, .rate_scale = 1.0f, .duration_sec = 1.0f},
        {.clip_index = 3, .coord = {-1.0f, 0.0f}, .rate_scale = 1.0f, .duration_sec = 1.0f},
        {.clip_index = 4, .coord = {1.0f, 0.0f}, .rate_scale = 1.0f, .duration_sec = 1.0f},
    };
    auto bs2 = BlendSpace2D::create(e2, true);
    REQUIRE(bs2.has_value());
    REQUIRE(bs2->triangles().size() == 4u);

    // Exact center sample
    const auto c = bs2->evaluate({0.0f, 0.0f});
    REQUIRE(c.count == 1u);
    CHECK(c.weights[0].clip_index == 0u);
    CHECK(c.weights[0].weight == Catch::Approx(1.0f));

    // Interior diagonal (0.25, 0.25): triangle (0, 4, 1) -> weights (0.5, 0.25, 0.25)
    const auto d = bs2->evaluate({0.25f, 0.25f});
    REQUIRE(d.count == 3u);
    f32 wsum = 0.0f;
    for (u32 i = 0; i < d.count; ++i) wsum += d.weights[i].weight;
    CHECK(wsum == Catch::Approx(1.0f).margin(1e-4f));

    // Exterior point (2.0, 2.0) projects onto hull edge (1, 4) with equal 0.5/0.5 weights.
    const auto ext = bs2->evaluate({2.0f, 2.0f});
    REQUIRE(ext.count == 2u);
    CHECK(ext.weights[0].weight + ext.weights[1].weight == Catch::Approx(1.0f).margin(1e-4f));
    CHECK(ext.weights[0].weight == Catch::Approx(0.5f).margin(1e-3f));

    // Grid continuity check across all interior & exterior points
    for (int ix = -12; ix <= 12; ++ix) {
        for (int iy = -12; iy <= 12; ++iy) {
            const auto ev = bs2->evaluate({ix * 0.15f, iy * 0.15f});
            REQUIRE(ev.count >= 1u);
            REQUIRE(ev.count <= 3u);
            f32 s = 0.0f;
            for (u32 k = 0; k < ev.count; ++k) {
                CHECK(ev.weights[k].weight >= 0.0f);
                s += ev.weights[k].weight;
            }
            CHECK(s == Catch::Approx(1.0f).margin(1e-4f));
        }
    }
}

TEST_CASE("g3a: inertialization transitions (quintic, spring, re-interruption) vs snap/crossfade",
          "[g3a][inertialization]") {
    auto a = load_android();
    const AnimGraphDesc desc = make_default_humanoid_graph_desc(a->crig);
    auto lib = AnimLibrary::create(a->crig, a->rig.clips, desc.notifies);
    REQUIRE(lib.has_value());

    struct TransMetrics {
        f32 frame0_jump_deg = 0.0f;
        f32 window_max_deg = 0.0f;
        f64 mean_us = 0.0;
    };
    const auto run_transition = [&](const char* target_state, TransitionMode mode, f32 dur_sec) -> TransMetrics {
        auto g = AnimGraphInstance::create(*lib, desc, &a->crig);
        REQUIRE(g.has_value());
        REQUIRE((*g)->transition_to("walk", 0.0f));
        for (int f = 0; f < 22; ++f) REQUIRE((*g)->evaluate(1.0f / 60.0f));
        REQUIRE((*g)->transition_to(target_state, dur_sec, mode, true));
        TransMetrics m;
        f64 sum_us = 0.0;
        for (int f = 0; f < 16; ++f) {
            REQUIRE((*g)->evaluate(1.0f / 60.0f));
            const f32 step = (*g)->stats().max_joint_step_deg;
            if (f == 0) m.frame0_jump_deg = step;
            m.window_max_deg = std::max(m.window_max_deg, step);
            sum_us += (*g)->stats().evaluate_us;
        }
        m.mean_us = sum_us / 16.0;
        return m;
    };

    const auto snap = run_transition("idle", TransitionMode::InertializeQuintic, 0.0f);
    const auto quintic = run_transition("idle", TransitionMode::InertializeQuintic, 0.25f);
    const auto spring = run_transition("idle", TransitionMode::InertializeSpring, 0.25f);
    const auto xfade = run_transition("idle", TransitionMode::Crossfade, 0.25f);
    const auto reach_snap = run_transition("reach", TransitionMode::InertializeQuintic, 0.0f);
    const auto reach_quintic = run_transition("reach", TransitionMode::InertializeQuintic, 0.25f);

    std::printf("G3AMETRIC inertialization snap_jump_deg=%.3f quintic_jump_deg=%.3f spring_jump_deg=%.3f "
                "xfade_jump_deg=%.3f snap_win_deg=%.3f quintic_win_deg=%.3f spring_win_deg=%.3f "
                "xfade_win_deg=%.3f reach_snap_deg=%.3f reach_quintic_deg=%.3f quintic_us=%.2f xfade_us=%.2f\n",
                snap.frame0_jump_deg, quintic.frame0_jump_deg, spring.frame0_jump_deg, xfade.frame0_jump_deg,
                snap.window_max_deg, quintic.window_max_deg, spring.window_max_deg, xfade.window_max_deg,
                reach_snap.frame0_jump_deg, reach_quintic.frame0_jump_deg, quintic.mean_us, xfade.mean_us);

    CHECK(snap.frame0_jump_deg > 20.0f);
    CHECK(quintic.frame0_jump_deg < snap.frame0_jump_deg * 0.25f);
    CHECK(spring.frame0_jump_deg < snap.frame0_jump_deg * 0.25f);
    CHECK(xfade.frame0_jump_deg < snap.frame0_jump_deg * 0.25f);
    CHECK(quintic.window_max_deg < snap.window_max_deg * 0.35f);
    CHECK(spring.window_max_deg < snap.window_max_deg * 0.35f);
    CHECK(xfade.window_max_deg < snap.window_max_deg * 0.35f);
    CHECK(reach_quintic.frame0_jump_deg < reach_snap.frame0_jump_deg * 0.25f);

    // Rapid mid-transition re-interruption stability test: walk -> reach -> idle -> walk every 5 frames.
    auto g = AnimGraphInstance::create(*lib, desc, &a->crig);
    REQUIRE(g.has_value());
    REQUIRE((*g)->transition_to("walk", 0.0f));
    for (int f = 0; f < 10; ++f) REQUIRE((*g)->evaluate(1.0f / 60.0f));

    f32 max_reinterrupt_deg = 0.0f;
    const char* seq[] = {"reach", "idle", "walk", "stop", "reach"};
    for (const char* st : seq) {
        REQUIRE((*g)->transition_to(st, 0.25f, TransitionMode::InertializeQuintic, true));
        for (int f = 0; f < 5; ++f) {
            REQUIRE((*g)->evaluate(1.0f / 60.0f));
            max_reinterrupt_deg = std::max(max_reinterrupt_deg, (*g)->stats().max_joint_step_deg);
            for (const auto& jp : (*g)->local_poses()) {
                REQUIRE(std::isfinite(jp.translation.x));
                REQUIRE(std::isfinite(jp.rotation.w));
            }
        }
    }
    // Settle completely
    for (int f = 0; f < 30; ++f) REQUIRE((*g)->evaluate(1.0f / 60.0f));
    CHECK(!(*g)->stats().inertializing);
    std::printf("G3AMETRIC inertialization_reinterrupt max_step_deg=%.3f\n", max_reinterrupt_deg);
    CHECK(max_reinterrupt_deg < snap.frame0_jump_deg * 0.35f);
}

TEST_CASE("g3a: upper/lower-body bone mask isolation and additive layer", "[g3a][bonemask]") {
    auto a = load_android();
    AnimGraphDesc desc = make_default_humanoid_graph_desc(a->crig);
    AnimBuildOptions opt;
    opt.additive_clips = {"reach"};
    auto lib = AnimLibrary::create(a->crig, a->rig.clips, desc.notifies, opt);
    REQUIRE(lib.has_value());

    // Lower-body complement check
    const BoneMask upper = make_default_upper_body_mask(**lib);
    const BoneMask lower = invert_bone_mask(upper, "lower_body");
    for (usize j = 0; j < upper.weights.size(); ++j) {
        CHECK(upper.weights[j] + lower.weights[j] == Catch::Approx(1.0f));
    }

    auto g_walk = AnimGraphInstance::create(*lib, desc, &a->crig);
    auto g_mask = AnimGraphInstance::create(*lib, desc, &a->crig);
    REQUIRE(g_walk.has_value());
    REQUIRE(g_mask.has_value());

    REQUIRE((*g_walk)->transition_to("walk", 0.0f));
    REQUIRE((*g_mask)->transition_to("walk", 0.0f));
    (*g_mask)->set_float("upper_weight", 1.0f);

    const i32 foot_l = (*lib)->find_joint("foot_l");
    const i32 foot_r = (*lib)->find_joint("foot_r");
    const i32 hand_r = (*lib)->find_joint("hand_r");
    REQUIRE(foot_l >= 0);
    REQUIRE(foot_r >= 0);
    REQUIRE(hand_r >= 0);

    f32 max_foot_diff = 0.0f;
    f32 max_hand_diff = 0.0f;
    for (int f = 0; f < 60; ++f) {
        REQUIRE((*g_walk)->evaluate(1.0f / 60.0f));
        REQUIRE((*g_mask)->evaluate(1.0f / 60.0f));
        const auto mw = (*g_walk)->model_matrices();
        const auto mm = (*g_mask)->model_matrices();
        max_foot_diff = std::max(max_foot_diff, glm::length(Vec3(mw[foot_l][3]) - Vec3(mm[foot_l][3])));
        max_foot_diff = std::max(max_foot_diff, glm::length(Vec3(mw[foot_r][3]) - Vec3(mm[foot_r][3])));
        max_hand_diff = std::max(max_hand_diff, glm::length(Vec3(mw[hand_r][3]) - Vec3(mm[hand_r][3])));
    }
    std::printf("G3AMETRIC bone_mask max_foot_diff_m=%.6f max_hand_diff_m=%.4f\n", max_foot_diff, max_hand_diff);
    // Lower body stays locked to walk (< 0.1 mm), while upper body moves clearly with reach (> 15 cm).
    CHECK(max_foot_diff < 1e-4f);
    CHECK(max_hand_diff > 0.15f);

    // Additive layer check (AdditiveAnimationBuilder + BlendingJob::additive_layers).
    AnimGraphDesc add_desc = desc;
    add_desc.layers[0].additive = true;
    auto g_add = AnimGraphInstance::create(*lib, add_desc, &a->crig);
    REQUIRE(g_add.has_value());
    REQUIRE((*g_add)->transition_to("walk", 0.0f));
    (*g_add)->set_float("upper_weight", 0.5f);
    for (int f = 0; f < 30; ++f) REQUIRE((*g_add)->evaluate(1.0f / 60.0f));
    CHECK((*g_add)->stats().upper_layer_weight == Catch::Approx(0.5f));
}

TEST_CASE("g3a: model-space Two-Bone IK (v0.17 NaN-safe soften) and Aim IK", "[g3a][ik]") {
    // 1. Exact synthetic two-bone chain test + v0.17 NaN-safe softening edge cases
    const auto sk = make_chain_skeleton();
    const auto clip = make_root_motion_clip("idle", 1.0f, Vec3(0.0f), 0.0f);
    AnimBuildOptions opt;
    opt.extract_root_motion = false;
    auto lib = AnimLibrary::create(sk, std::span{&clip, 1}, {}, opt);
    REQUIRE(lib.has_value());

    std::vector<animation::JointPose> local(4);
    for (usize j = 0; j < 4; ++j) {
        local[j] = {sk.joints[j].translation, sk.joints[j].rotation, sk.joints[j].scale};
    }
    std::vector<Mat4> model((*lib)->rest_model_matrices().begin(), (*lib)->rest_model_matrices().end());

    // Reachable target at distance 0.7 m from Upper(0, 1, 0): bone lengths 0.5 + 0.5 = 1.0 m.
    TwoBoneIkRequest req;
    req.name = "arm_test";
    req.start_joint = 1;
    req.mid_joint = 2;
    req.end_joint = 3;
    req.target_model = Vec3(0.0f, 1.55f, 0.45f);
    req.mid_axis_local = Vec3(1.0f, 0.0f, 0.0f);
    req.pole_vector_model = Vec3(0.0f, 0.0f, -1.0f);
    req.soften = 1.0f;
    req.weight = 1.0f;
    auto st = solve_ozz_two_bone_ik(**lib, req, local, model);
    REQUIRE(st.has_value());
    CHECK(st->reached);
    CHECK(st->error_m < 0.002f);

    // ozz v0.17.0 NaN-safe softening test across extreme soften values & unreachable targets.
    for (f32 soften : {0.0f, 0.25f, 0.85f, 0.99f, 1.0f}) {
        auto loc_s = local;
        auto mod_s = model;
        TwoBoneIkRequest ext = req;
        ext.target_model = Vec3(0.0f, 5.0f, 2.0f); // way beyond 1.0 m chain length
        ext.soften = soften;
        auto r = solve_ozz_two_bone_ik(**lib, ext, loc_s, mod_s);
        REQUIRE(r.has_value());
        CHECK(!r->reached);
        CHECK(std::isfinite(r->error_m));
        for (const auto& jp : loc_s) {
            CHECK(std::isfinite(jp.rotation.w));
            CHECK(std::isfinite(jp.rotation.x));
        }
    }

    // 2. Real skyline_android humanoid: Two-Bone hand/foot IK + Multi-joint Head/Spine Aim IK.
    auto a = load_android();
    const AnimGraphDesc desc = make_default_humanoid_graph_desc(a->crig);
    auto hlib = AnimLibrary::create(a->crig, a->rig.clips, desc.notifies);
    REQUIRE(hlib.has_value());
    auto g = AnimGraphInstance::create(*hlib, desc, &a->crig);
    REQUIRE(g.has_value());
    REQUIRE((*g)->transition_to("idle", 0.0f));
    REQUIRE((*g)->evaluate(1.0f / 60.0f));

    // Read current right foot & right hand model positions and offset targets cleanly inside reach.
    const i32 foot_r = (*hlib)->find_joint("foot_r");
    const i32 hand_r = (*hlib)->find_joint("hand_r");
    REQUIRE(foot_r >= 0);
    REQUIRE(hand_r >= 0);
    const Vec3 foot_rest(Vec3((*g)->model_matrices()[foot_r][3]));
    const Vec3 hand_rest(Vec3((*g)->model_matrices()[hand_r][3]));
    const Vec3 foot_target = foot_rest + Vec3(0.0f, 0.14f, 0.10f);
    // Keep hand target inside post-Aim arm reach even after spine_02/spine_03 rotate toward aim_target.
    const Vec3 hand_target = hand_rest + Vec3(0.06f, 0.16f, 0.22f);
    const Vec3 aim_target(0.65f, 1.75f, 1.60f);

    REQUIRE((*g)->set_two_bone_ik("foot_r", true, foot_target, Vec3(0.0f, 0.0f, 1.0f), 1.0f, 0.99f));
    REQUIRE((*g)->set_two_bone_ik("hand_r", true, hand_target, Vec3(0.0f, -0.3f, -1.0f), 1.0f, 0.99f));
    REQUIRE((*g)->set_aim_ik("head_aim", true, aim_target, 1.0f));
    REQUIRE((*g)->evaluate(1.0f / 60.0f));

    f32 foot_err = 999.0f, hand_err = 999.0f, aim_deg = 999.0f;
    for (const auto& ik : (*g)->stats().ik_status) {
        if (ik.name == "foot_r") foot_err = ik.error_m;
        if (ik.name == "hand_r") hand_err = ik.error_m;
        if (ik.name == "head_aim") aim_deg = ik.aim_angle_deg;
    }
    std::printf("G3AMETRIC ik_humanoid foot_r_err_m=%.5f hand_r_err_m=%.5f head_aim_deg=%.3f\n",
                foot_err, hand_err, aim_deg);
    CHECK(foot_err < 0.02f);
    CHECK(hand_err < 0.02f);
    CHECK(aim_deg < 1.0f);
}

TEST_CASE("g3a: root motion via MotionExtractor and MotionBlendingJob", "[g3a][rootmotion]") {
    const auto sk = make_chain_skeleton();
    const std::vector<animation::ClipDesc> clips = {
        make_root_motion_clip("idle", 1.0f, Vec3(0.0f), 0.0f),
        make_root_motion_clip("walk", 1.0f, Vec3(0.0f, 0.0f, 2.0f), glm::radians(45.0f)),
    };
    AnimBuildOptions opt;
    opt.extract_root_motion = true;
    opt.root_motion_joint = "Root";
    opt.extract_pos_xz = true;
    opt.extract_pos_y = false;
    opt.extract_rot_y = true;

    auto lib = AnimLibrary::create(sk, clips, {}, opt);
    REQUIRE(lib.has_value());
    REQUIRE((*lib)->clip_infos()[1].has_root_motion);

    // Single cycle [0 -> 1] reproduces exact +2.0 m Z and +45 deg yaw.
    const RootMotionDelta full = sample_clip_root_motion(**lib, 1u, 0.0f, 1.0f);
    const f32 full_yaw_deg = glm::degrees(2.0f * std::atan2(full.rotation.y, full.rotation.w));
    CHECK(full.translation.z == Catch::Approx(2.0f).margin(0.02f));
    CHECK(full_yaw_deg == Catch::Approx(45.0f).margin(0.5f));

    // Loop wrap-around [0.85 -> 1.15] (0.30 of a straight-walk cycle without yaw)
    const animation::ClipDesc straight = make_root_motion_clip("straight", 1.0f, Vec3(0.0f, 0.0f, 2.0f), 0.0f);
    auto lib_s = AnimLibrary::create(sk, std::span{&straight, 1}, {}, opt);
    REQUIRE(lib_s.has_value());
    const RootMotionDelta wrap = sample_clip_root_motion(**lib_s, 0u, 0.85f, 1.15f);
    CHECK(wrap.translation.z == Catch::Approx(0.6f).margin(0.02f));

    // Multi-loop [0.10 -> 2.35] (2.25 cycles = 4.5 m)
    const RootMotionDelta multi = sample_clip_root_motion(**lib_s, 0u, 0.10f, 2.35f);
    CHECK(multi.translation.z == Catch::Approx(4.5f).margin(0.05f));

    // MotionBlendingJob: 0.4 * idle(0) + 0.6 * straight(2.0 m) = 1.2 m
    const std::vector<animation::ClipDesc> pair = {clips[0], straight};
    auto lib_p = AnimLibrary::create(sk, pair, {}, opt);
    REQUIRE(lib_p.has_value());
    const RootMotionLayerInput layers[2] = {
        {.clip_index = 0u, .from_ratio = 0.0f, .to_ratio = 0.5f, .weight = 0.4f},
        {.clip_index = 1u, .from_ratio = 0.0f, .to_ratio = 0.5f, .weight = 0.6f},
    };
    const RootMotionDelta blended = blend_root_motion(**lib_p, layers);
    CHECK(blended.translation.z == Catch::Approx(0.6f).margin(0.02f));

    // Real skyline_android walk clip: MotionExtractor extracts ~1.17 m/s and bakes Root in-place.
    auto a = load_android();
    AnimGraphDesc desc = make_default_humanoid_graph_desc(a->crig);
    desc.root_motion_enabled = true;
    auto hlib = AnimLibrary::create(a->crig, a->rig.clips, desc.notifies, opt);
    REQUIRE(hlib.has_value());
    const i32 walk_idx = (*hlib)->find_clip("walk");
    REQUIRE(walk_idx >= 0);
    const RootMotionDelta android_walk = sample_clip_root_motion(**hlib, static_cast<u32>(walk_idx), 0.0f, 1.0f);
    std::printf("G3AMETRIC root_motion android_walk_cycle_m=%.4f blended_z=%.4f wrap_z=%.4f\n",
                glm::length(android_walk.translation), blended.translation.z, wrap.translation.z);
    CHECK(glm::length(android_walk.translation) > 0.8f);
}

TEST_CASE("g3a: random seek with iframe keys (exact pose match + latency speedup)", "[g3a][iframe]") {
    // 30-second clip at 30 Hz = 901 keys across 20 joints to exercise ozz iframe seeking.
    animation::SkeletonDesc sk;
    constexpr u32 kJoints = 20;
    for (u32 j = 0; j < kJoints; ++j) {
        sk.joints.push_back({.name = "j" + std::to_string(j), .parent = j == 0 ? -1 : static_cast<i32>(j - 1),
                             .translation = {0.0f, 0.1f, 0.0f}});
    }
    animation::ClipDesc long_clip;
    long_clip.name = "long_seq";
    long_clip.duration_sec = 30.0f;
    long_clip.tracks.resize(kJoints);
    for (u32 f = 0; f <= 900u; ++f) {
        const f32 t = static_cast<f32>(f) / 30.0f;
        for (u32 j = 0; j < kJoints; ++j) {
            const f32 ang = 0.4f * std::sin(t * (0.7f + 0.1f * static_cast<f32>(j)));
            long_clip.tracks[j].rotations.push_back({t, glm::angleAxis(ang, Vec3(0.0f, 0.0f, 1.0f))});
        }
    }

    AnimBuildOptions opt_no_if;
    opt_no_if.extract_root_motion = false;
    opt_no_if.iframe_interval_sec = 0.0f;
    AnimBuildOptions opt_if;
    opt_if.extract_root_motion = false;
    opt_if.iframe_interval_sec = 0.5f;

    auto lib_no_if = AnimLibrary::create(sk, std::span{&long_clip, 1}, {}, opt_no_if);
    auto lib_if = AnimLibrary::create(sk, std::span{&long_clip, 1}, {}, opt_if);
    REQUIRE(lib_no_if.has_value());
    REQUIRE(lib_if.has_value());

    AnimGraphDesc desc;
    desc.initial_state = "play";
    desc.states = {{.name = "play", .kind = AnimStateKind::Clip, .source = "long_seq", .loop = true}};
    auto g0 = AnimGraphInstance::create(*lib_no_if, desc);
    auto g1 = AnimGraphInstance::create(*lib_if, desc);
    REQUIRE(g0.has_value());
    REQUIRE(g1.has_value());

    // Deterministic random seek schedule (far jumps back and forth).
    std::mt19937 rng(42);
    std::uniform_real_distribution<f32> dist(0.0f, 29.9f);
    std::vector<f32> times(400);
    for (f32& t : times) t = dist(rng);

    f32 max_pos_diff = 0.0f;
    for (usize i = 0; i < 40; ++i) {
        REQUIRE((*g0)->seek(times[i]));
        REQUIRE((*g1)->seek(times[i]));
        for (u32 j = 0; j < kJoints; ++j) {
            max_pos_diff =
                std::max(max_pos_diff, glm::length(Vec3((*g0)->model_matrices()[j][3]) - Vec3((*g1)->model_matrices()[j][3])));
        }
    }
    CHECK(max_pos_diff < 1e-4f);

    const f64 t0 = now_us();
    for (f32 t : times) REQUIRE((*g0)->seek(t));
    const f64 us_no_if = (now_us() - t0) / static_cast<f64>(times.size());

    const f64 t1 = now_us();
    for (f32 t : times) REQUIRE((*g1)->seek(t));
    const f64 us_if = (now_us() - t1) / static_cast<f64>(times.size());

    std::printf("G3AMETRIC iframe_seek no_iframe_us=%.2f iframe_0_5s_us=%.2f speedup=%.2fx bytes_no_if=%llu bytes_if=%llu "
                "max_pos_diff_m=%.7f\n",
                us_no_if, us_if, us_no_if / (std::max)(us_if, 1e-3),
                static_cast<unsigned long long>((*lib_no_if)->total_bytes()),
                static_cast<unsigned long long>((*lib_if)->total_bytes()), max_pos_diff);
    CHECK(us_if < us_no_if);
}

TEST_CASE("g3a: rising/falling edge notifies via TrackSamplingJob/TrackTriggeringJob (zero missed)",
          "[g3a][notifies]") {
    const auto sk = make_chain_skeleton();
    const auto clip = make_root_motion_clip("combat", 1.0f, Vec3(0.0f), 0.0f);
    // 4 notify windows including footsteps, VFX, hit window, and an ultra-narrow 5 ms pulse.
    const std::vector<NotifyWindowDesc> notifies = {
        {.clip = "combat", .name = "foot_l", .category = NotifyCategory::Footstep, .start_sec = 0.05f, .end_sec = 0.12f},
        {.clip = "combat", .name = "foot_r", .category = NotifyCategory::Footstep, .start_sec = 0.55f, .end_sec = 0.62f},
        {.clip = "combat", .name = "slash_vfx", .category = NotifyCategory::Vfx, .start_sec = 0.30f, .end_sec = 0.305f},
        {.clip = "combat", .name = "hit_win", .category = NotifyCategory::HitWindow, .start_sec = 0.28f, .end_sec = 0.45f},
    };
    AnimBuildOptions opt;
    opt.extract_root_motion = false;
    auto lib = AnimLibrary::create(sk, std::span{&clip, 1}, notifies, opt);
    REQUIRE(lib.has_value());

    // 1. FloatTrackSamplingJob point queries
    CHECK(sample_notify_track_value(**lib, 0u, "hit_win", 0.10f) == Catch::Approx(0.0f));
    CHECK(sample_notify_track_value(**lib, 0u, "hit_win", 0.35f) == Catch::Approx(1.0f));
    CHECK(is_notify_category_active(**lib, 0u, NotifyCategory::HitWindow, 0.35f));
    CHECK(!is_notify_category_active(**lib, 0u, NotifyCategory::HitWindow, 0.50f));

    // 2. Sweep 3 full loops across 15 Hz, 30 Hz, 60 Hz, 120 Hz, huge 0.5s hitch, and random jittered dt:
    // Every regime MUST fire exactly 3 * 4 = 12 rising edges and 12 falling edges (ZERO missed!).
    const auto verify_schedule = [&](std::span<const f32> dts) {
        u64 serial = 0;
        std::vector<AnimNotifyEvent> events;
        f32 r = 0.0f;
        for (f32 dt : dts) {
            const f32 next_r = r + dt;
            collect_notify_edges(**lib, 0u, r, next_r, serial, events);
            r = next_r;
        }
        u32 rising = 0, falling = 0, foot = 0, vfx = 0, hit = 0;
        for (const auto& e : events) {
            if (e.edge == NotifyEdge::Rising) {
                ++rising;
                if (e.category == NotifyCategory::Footstep) ++foot;
                if (e.category == NotifyCategory::Vfx) ++vfx;
                if (e.category == NotifyCategory::HitWindow) ++hit;
            } else {
                ++falling;
            }
        }
        CHECK(rising == 12u);
        CHECK(falling == 12u);
        CHECK(foot == 6u);
        CHECK(vfx == 3u);
        CHECK(hit == 3u);
    };

    for (u32 hz : {15u, 30u, 60u, 120u}) {
        std::vector<f32> dts(hz * 3u, 1.0f / static_cast<f32>(hz));
        verify_schedule(dts);
    }
    // Huge hitch (0.5 s steps = 6 steps for 3 loops) & single multi-loop jump (dt = 3.0 s)
    verify_schedule(std::vector<f32>(6, 0.5f));
    verify_schedule(std::vector<f32>{3.0f});

    // Random jittered timesteps (5 ms .. 180 ms) summing to exactly 3.0 s
    std::mt19937 rng(12345);
    std::uniform_real_distribution<f32> jitter(0.005f, 0.180f);
    std::vector<f32> rand_dts;
    f32 acc = 0.0f;
    while (acc < 3.0f) {
        const f32 h = std::min(jitter(rng), 3.0f - acc);
        rand_dts.push_back(h);
        acc += h;
    }
    verify_schedule(rand_dts);

    // Reverse scrub [1.0 -> 0.0]: edges still detected cleanly (4 rising, 4 falling reversed)
    u64 rev_serial = 0;
    std::vector<AnimNotifyEvent> rev_events;
    collect_notify_edges(**lib, 0u, 1.0f, 0.0f, rev_serial, rev_events);
    CHECK(rev_events.size() == 8u);
}

TEST_CASE("g3a: AnimGraph JSON round-trip and multi-character throughput", "[g3a][perf]") {
    auto a = load_android();
    const AnimGraphDesc desc = make_default_humanoid_graph_desc(a->crig);
    auto json = write_anim_graph_desc(desc);
    REQUIRE(json.has_value());
    auto parsed = parse_anim_graph_desc(*json);
    REQUIRE(parsed.has_value());
    CHECK(parsed->states.size() == desc.states.size());
    CHECK(parsed->notifies.size() == desc.notifies.size());

    auto lib = AnimLibrary::create(a->crig, a->rig.clips, desc.notifies);
    REQUIRE(lib.has_value());

    // Measure 1 / 8 / 32 characters evaluating blend space + upper mask + notifies.
    for (u32 count : {1u, 8u, 32u}) {
        std::vector<std::unique_ptr<AnimGraphInstance>> chars;
        for (u32 i = 0; i < count; ++i) {
            auto g = AnimGraphInstance::create(*lib, desc, &a->crig);
            REQUIRE(g.has_value());
            (*g)->set_float("speed", 0.9f);
            (*g)->set_float("upper_weight", 0.5f);
            chars.push_back(std::move(*g));
        }
        std::vector<f64> times_us;
        for (u32 rep = 0; rep < 200; ++rep) {
            const f64 t0 = now_us();
            for (auto& c : chars) REQUIRE(c->evaluate(1.0f / 60.0f));
            const f64 dt_us = now_us() - t0;
            if (rep >= 40) times_us.push_back(dt_us);
        }
        std::sort(times_us.begin(), times_us.end());
        const f64 p50_ms = times_us[times_us.size() / 2u] / 1000.0;
        const f64 p95_ms = times_us[static_cast<usize>(times_us.size() * 0.95)] / 1000.0;
        std::printf("G3AMETRIC anim_graph_cost chars=%u p50_ms=%.4f p95_ms=%.4f\n", count, p50_ms, p95_ms);
    }
}
