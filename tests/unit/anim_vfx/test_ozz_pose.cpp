// Item 212 (Phase E2): ozz SoA pose evaluation of the D1-a android against the scalar CharacterRig
// path - error, cost (1 / 8 / 32 characters), memory, upper-body mask boundary jumps, keyframe
// compression (size, end-effector error, motion_qa foot slides) and the CharacterAnimator hookup.
// Metric lines start with E2METRIC (docs/experiments/phase_e2/LOG.md).

#include "yunreal/animation/character_animator.hpp"
#include "yunreal/animation/motion_qa.hpp"
#include "yunreal/animation/ozz_pose.hpp"

#include <catch2/catch_test_macros.hpp>
#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>

using namespace yr;
using namespace yr::animation;

namespace {

std::shared_ptr<const CharacterAsset> android() {
    static std::shared_ptr<const CharacterAsset> a = [] {
        auto r = load_character_asset(std::string(YR_SAMPLES_DIR) + "/skyline42/characters/skyline_android.character.json");
        REQUIRE(r.has_value());
        return *r;
    }();
    return a;
}

std::shared_ptr<const OzzCharacterAnimations> ozz_data(const OzzPoseOptions& o = {}) {
    auto a = android();
    auto d = OzzCharacterAnimations::create(a->crig, a->rig.clips, o);
    REQUIRE(d.has_value());
    return *d;
}

f32 quat_angle_deg(const Quat& a, const Quat& b) {
    const f32 d = std::min(1.0f, std::abs(glm::dot(glm::normalize(a), glm::normalize(b))));
    return glm::degrees(2.0f * std::acos(d));
}

f64 now_us() {
    return std::chrono::duration<f64, std::micro>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

/// Joints whose model position counts as an end effector (hands, feet, head).
std::vector<u32> effectors(const CharacterRig& rig) {
    std::vector<u32> out;
    for (const char* n : {"hand_l", "hand_r", "foot_l", "foot_r", "ball_l", "ball_r", "head"}) {
        const i32 j = rig.find(n);
        if (j >= 0) out.push_back(static_cast<u32>(j));
    }
    return out;
}

} // namespace

TEST_CASE("ozz pose: SoA sampling + L2M matches the scalar rig path", "[ozz][212]") {
    auto a = android();
    const CharacterRig& rig = a->crig;
    OzzPoseEvaluator ev(ozz_data());
    const usize n = rig.joint_count();
    std::vector<JointPose> ls(n), lo(n);
    std::vector<Mat4> ms(n), mo(n), mx(n);
    f32 worst = 0.0f, worst_math = 0.0f, worst_rot = 0.0f;
    for (u32 c = 0; c < a->rig.clips.size(); ++c) {
        const ClipDesc& clip = a->rig.clips[c];
        f32 clip_worst = 0.0f;
        const u32 frames = static_cast<u32>(std::ceil(clip.duration_sec * 30.0f)) + 1u;
        for (u32 f = 0; f < frames; ++f) {
            const f32 t = std::min(clip.duration_sec, static_cast<f32>(f) / 30.0f);
            rig.sample(clip, t, ls);
            rig.local_to_model(ls, ms);
            const OzzLayer layer{static_cast<i32>(c), t, 1.0f, nullptr};
            REQUIRE(ev.evaluate({&layer, 1}, lo, mo));
            rig.local_to_model(lo, mx); // same ozz locals through the scalar L2M: SoA math error only
            for (usize j = 0; j < n; ++j) {
                const f32 e = glm::length(Vec3(ms[j][3]) - Vec3(mo[j][3]));
                clip_worst = std::max(clip_worst, e);
                worst_math = std::max(worst_math, glm::length(Vec3(mx[j][3]) - Vec3(mo[j][3])));
                worst_rot = std::max(worst_rot, quat_angle_deg(ls[j].rotation, lo[j].rotation));
            }
        }
        worst = std::max(worst, clip_worst);
        std::printf("E2METRIC ozz_error clip=%s frames=%u max_pos_m=%.7f\n", clip.name.c_str(), frames, clip_worst);
    }
    std::printf("E2METRIC ozz_error_total max_pos_m=%.7f soa_l2m_vs_scalar_l2m_m=%.8f max_local_rot_deg=%.5f\n", worst,
                worst_math, worst_rot);
    // ozz stores translations as half floats and rotations as 3 x 15 bit: the quantization error
    // dominates (LOG / IMPOSSIBLE 1). The SoA blend + L2M math itself must agree to 1e-5 m.
    CHECK(worst_math <= 1e-5f);
    CHECK(worst < 2e-3f);
}

TEST_CASE("ozz pose: cost of sample + blend + L2M, 1 / 8 / 32 characters", "[ozz][212]") {
    auto a = android();
    const CharacterRig& rig = a->crig;
    auto data = ozz_data();
    const usize n = rig.joint_count();
    const ClipDesc& walk = a->rig.clips[static_cast<usize>(a->clip_walk)];
    const ClipDesc& idle = a->rig.clips[static_cast<usize>(a->clip_idle)];
    for (const u32 count : {1u, 8u, 32u}) {
        struct Scalar {
            std::vector<JointPose> a, b, out;
            std::vector<Mat4> model;
        };
        std::vector<Scalar> sc(count);
        std::vector<OzzPoseEvaluator> oz;
        std::vector<std::vector<JointPose>> ol(count);
        std::vector<std::vector<Mat4>> om(count);
        for (u32 i = 0; i < count; ++i) {
            sc[i] = {std::vector<JointPose>(n), std::vector<JointPose>(n), std::vector<JointPose>(n), std::vector<Mat4>(n)};
            oz.emplace_back(data);
            ol[i].resize(n);
            om[i].resize(n);
        }
        std::vector<f64> ts, to;
        for (u32 rep = 0; rep < 400; ++rep) {
            const f32 t = 0.013f * static_cast<f32>(rep);
            const f32 tw = std::fmod(t, walk.duration_sec), ti = std::fmod(t, idle.duration_sec);
            const f64 t0 = now_us();
            for (u32 i = 0; i < count; ++i) {
                rig.sample(walk, tw, sc[i].a);
                rig.sample(idle, ti, sc[i].b);
                CharacterRig::blend(sc[i].a, sc[i].b, 0.4f, sc[i].out);
                rig.local_to_model(sc[i].out, sc[i].model);
            }
            const f64 t1 = now_us();
            for (u32 i = 0; i < count; ++i) {
                const OzzLayer layers[2] = {{a->clip_walk, tw, 0.6f, nullptr}, {a->clip_idle, ti, 0.4f, nullptr}};
                REQUIRE(oz[i].evaluate(layers, ol[i], om[i]));
            }
            const f64 t2 = now_us();
            if (rep >= 50) {
                ts.push_back(t1 - t0);
                to.push_back(t2 - t1);
            }
        }
        std::sort(ts.begin(), ts.end());
        std::sort(to.begin(), to.end());
        const auto pct = [](const std::vector<f64>& v, f64 p) { return v[static_cast<usize>(p * static_cast<f64>(v.size() - 1))]; };
        std::printf("E2METRIC ozz_cost chars=%u joints=%zu scalar_ms_p50=%.4f ozz_ms_p50=%.4f scalar_ms_p95=%.4f ozz_ms_p95=%.4f\n",
                    count, n, pct(ts, 0.5) / 1000.0, pct(to, 0.5) / 1000.0, pct(ts, 0.95) / 1000.0, pct(to, 0.95) / 1000.0);
    }
    u64 clip_bytes = 0;
    for (const auto& s : data->clip_stats()) clip_bytes += s.source_bytes;
    const OzzPoseEvaluator ev(data);
    const u64 scalar_instance = 3u * n * sizeof(JointPose) + n * sizeof(Mat4);
    std::printf("E2METRIC ozz_memory source_clip_bytes=%llu ozz_data_bytes=%llu scalar_instance_bytes=%llu "
                "ozz_instance_bytes=%llu\n",
                static_cast<unsigned long long>(clip_bytes), static_cast<unsigned long long>(data->data_bytes()),
                static_cast<unsigned long long>(scalar_instance), static_cast<unsigned long long>(ev.instance_bytes()));
}

TEST_CASE("ozz pose: upper-body reach layer over the walk, boundary joint jumps", "[ozz][212]") {
    auto a = android();
    REQUIRE(a->clip_reach >= 0);
    CharacterAnimator scalar(a), layered(a);
    layered.attach_ozz(ozz_data());
    REQUIRE(layered.ozz() != nullptr);
    const CharacterRig& rig = a->crig;
    std::vector<u32> boundary{rig.pelvis()};
    for (const u32 s : rig.spine()) boundary.push_back(s);
    for (const auto& f : rig.feet()) boundary.push_back(f.thigh);
    constexpr f32 dt = 1.0f / 60.0f;
    std::vector<JointPose> prev_l, prev_s;
    f32 worst_excess = 0.0f, worst_layer = 0.0f, worst_base = 0.0f;
    f32 lower_dev = 0.0f;
    const auto local_of = [&](const CharacterAnimator& an) {
        std::vector<JointPose> out(rig.joint_count());
        for (const u32 j : boundary) out[j] = rig.model_to_local(an.model(), j);
        return out;
    };
    for (u32 f = 0; f < 300; ++f) {
        const f32 t = static_cast<f32>(f) * dt;
        // 0.2 s fade in at 1.5 s, hold, 0.2 s fade out at 3.2 s.
        const f32 w = std::clamp((t - 1.5f) / 0.2f, 0.0f, 1.0f) * std::clamp((3.4f - t) / 0.2f, 0.0f, 1.0f);
        AnimatorInput in{.speed_mps = 1.3f, .lod = {.foot_ik = false, .twist = true, .warping = true}};
        scalar.update(dt, in, Mat4(1.0f), {});
        in.upper_reach = w;
        layered.update(dt, in, Mat4(1.0f), {});
        const auto ll = local_of(layered), ls = local_of(scalar);
        if (f > 60 && !prev_l.empty()) {
            for (const u32 j : boundary) {
                const f32 dl = quat_angle_deg(prev_l[j].rotation, ll[j].rotation);
                const f32 ds = quat_angle_deg(prev_s[j].rotation, ls[j].rotation);
                worst_layer = std::max(worst_layer, dl);
                worst_base = std::max(worst_base, ds);
                worst_excess = std::max(worst_excess, dl - ds);
            }
            for (const auto& ft : rig.feet()) {
                lower_dev = std::max(lower_dev, glm::length(Vec3(layered.model()[ft.foot][3]) - Vec3(scalar.model()[ft.foot][3])));
            }
        }
        prev_l = ll;
        prev_s = ls;
    }
    std::printf("E2METRIC ozz_mask boundary_joints=%zu max_step_deg_layered=%.3f max_step_deg_walk=%.3f "
                "max_excess_deg_per_frame=%.3f foot_dev_m=%.5f\n",
                boundary.size(), worst_layer, worst_base, worst_excess, lower_dev);
    CHECK(worst_excess <= 2.0f);
}

TEST_CASE("ozz pose: keyframe compression size, end-effector error and foot slides", "[ozz][212]") {
    auto a = android();
    const CharacterRig& rig = a->crig;
    auto raw = ozz_data();
    const auto eff = effectors(rig);
    const usize n = rig.joint_count();
    for (const f32 tol : {0.001f, 0.0005f, 0.0002f}) {
        auto packed = ozz_data({.optimize = true, .tolerance_m = tol, .distance_m = 0.1f});
        OzzPoseEvaluator er(raw), ep(packed);
        std::vector<JointPose> lr(n), lp(n), ls(n);
        std::vector<Mat4> mr(n), mp(n), ms(n);
        u64 src = 0, ozz_raw = 0, ozz_packed = 0;
        f32 eff_vs_raw = 0.0f, eff_vs_src = 0.0f;
        u32 slides_src = 0, slides_packed = 0;
        for (u32 c = 0; c < a->rig.clips.size(); ++c) {
            const ClipDesc& clip = a->rig.clips[c];
            src += raw->clip_stats()[c].source_bytes;
            ozz_raw += raw->clip_stats()[c].ozz_bytes;
            ozz_packed += packed->clip_stats()[c].ozz_bytes;
            // Decompressed clip at 30 fps (keys per frame) for motion_qa.
            ClipDesc dec{clip.name, clip.duration_sec, std::vector<JointTrack>(n)};
            const u32 frames = static_cast<u32>(std::ceil(clip.duration_sec * 30.0f)) + 1u;
            for (u32 f = 0; f < frames; ++f) {
                const f32 t = std::min(clip.duration_sec, static_cast<f32>(f) / 30.0f);
                const OzzLayer lr1{static_cast<i32>(c), t, 1.0f, nullptr};
                REQUIRE(er.evaluate({&lr1, 1}, lr, mr));
                REQUIRE(ep.evaluate({&lr1, 1}, lp, mp));
                rig.sample(clip, t, ls);
                rig.local_to_model(ls, ms);
                for (const u32 j : eff) {
                    eff_vs_raw = std::max(eff_vs_raw, glm::length(Vec3(mr[j][3]) - Vec3(mp[j][3])));
                    eff_vs_src = std::max(eff_vs_src, glm::length(Vec3(ms[j][3]) - Vec3(mp[j][3])));
                }
                for (usize j = 0; j < n; ++j) {
                    dec.tracks[j].translations.push_back({t, lp[j].translation});
                    dec.tracks[j].rotations.push_back({t, lp[j].rotation});
                    dec.tracks[j].scales.push_back({t, lp[j].scale});
                }
            }
            if (clip.name == "walk" || clip.name == "stop") {
                auto s0 = sample_motion(rig.joints(), clip, 30.0f);
                auto s1 = sample_motion(rig.joints(), dec, 30.0f);
                REQUIRE(s0.has_value());
                REQUIRE(s1.has_value());
                MotionQaOptions qo;
                qo.check_popping = qo.check_jerk = qo.check_drift = false;
                auto q0 = analyze_motion(*s0, qo);
                auto q1 = analyze_motion(*s1, qo);
                REQUIRE(q0.has_value());
                REQUIRE(q1.has_value());
                for (const auto& sp : q0->spans) slides_src += sp.kind == "foot_slide" && !sp.exempt;
                for (const auto& sp : q1->spans) slides_packed += sp.kind == "foot_slide" && !sp.exempt;
            }
        }
        std::printf("E2METRIC ozz_compress tol_m=%.4f source_bytes=%llu ozz_bytes=%llu packed_bytes=%llu "
                    "ratio_vs_source=%.4f ratio_vs_ozz=%.4f eff_err_vs_ozz_m=%.6f eff_err_vs_source_m=%.6f "
                    "foot_slides_source=%u foot_slides_packed=%u\n",
                    tol, static_cast<unsigned long long>(src), static_cast<unsigned long long>(ozz_raw),
                    static_cast<unsigned long long>(ozz_packed), static_cast<f64>(ozz_packed) / static_cast<f64>(src),
                    static_cast<f64>(ozz_packed) / static_cast<f64>(ozz_raw), eff_vs_raw, eff_vs_src, slides_src, slides_packed);
        if (tol == 0.0005f) {
            CHECK(static_cast<f64>(ozz_packed) <= 0.30 * static_cast<f64>(src));
            CHECK(eff_vs_src <= 0.001f);
            CHECK(slides_packed == slides_src);
        }
    }
}

TEST_CASE("ozz pose: CharacterAnimator with ozz attached follows the scalar animator", "[ozz][212]") {
    auto a = android();
    auto data = ozz_data();
    constexpr f32 dt = 1.0f / 60.0f;
    const auto input = [](u32 f) {
        const f32 t = static_cast<f32>(f) * dt;
        AnimatorInput in{.speed_mps = t < 3.0f ? 1.4f : 0.0f, .stopping = t >= 3.0f,
                         .stop_remaining_m = std::max(0.0f, 4.5f - 1.4f * t)};
        return std::pair{in, glm::translate(Mat4(1.0f), Vec3(0.0f, 0.0f, 1.4f * std::min(t, 3.0f)))};
    };
    // Accuracy and determinism: same input, scalar vs ozz vs a second scalar animator.
    CharacterAnimator scalar(a), ozz(a), plain(a);
    ozz.attach_ozz(data);
    f32 worst = 0.0f;
    bool identical = true;
    for (u32 f = 0; f < 360; ++f) {
        const auto [in, root] = input(f);
        scalar.update(dt, in, root, {});
        ozz.update(dt, in, root, {});
        plain.update(dt, in, root, {});
        for (usize j = 0; j < scalar.palette().size(); ++j) {
            worst = std::max(worst, glm::length(Vec3(scalar.model()[j][3]) - Vec3(ozz.model()[j][3])));
            identical = identical && scalar.palette()[j] == plain.palette()[j];
        }
    }
    // Cost: each animator alone, 360 frames, 7 runs, median of the per-update means.
    std::vector<f64> us_s, us_o;
    for (u32 rep = 0; rep < 7; ++rep) {
        for (u32 k = 0; k < 2; ++k) {
            CharacterAnimator an(a);
            if (k == 1) an.attach_ozz(data);
            const f64 t0 = now_us();
            for (u32 f = 0; f < 360; ++f) {
                const auto [in, root] = input(f);
                an.update(dt, in, root, {});
            }
            (k == 0 ? us_s : us_o).push_back((now_us() - t0) / 360.0);
        }
    }
    std::sort(us_s.begin(), us_s.end());
    std::sort(us_o.begin(), us_o.end());
    std::printf("E2METRIC ozz_animator frames=360 max_model_dev_m=%.6f scalar_update_us=%.2f ozz_update_us=%.2f\n", worst,
                us_s[3], us_o[3]);
    CHECK(identical); // no ozz attached = the scalar path, deterministic
    CHECK(worst < 2e-3f);
}

TEST_CASE("ozz pose: CharacterAnimator pose_clip evaluates via ozz when attached", "[ozz][212]") {
    auto a = android();
    auto data = ozz_data();
    CharacterAnimator scalar(a), ozz(a);
    ozz.attach_ozz(data);
    REQUIRE(ozz.ozz() != nullptr);
    REQUIRE(a->clip_walk >= 0);
    REQUIRE(a->clip_idle >= 0);

    // Single pose_clip evaluation and cross-fade pose_from_clip -> pose_clip.
    f32 worst_single = 0.0f;
    f32 worst_blend = 0.0f;
    for (u32 f = 0; f < 20; ++f) {
        const f32 t = static_cast<f32>(f) / 30.0f;
        AnimatorInput in{.pose_clip = a->clip_walk, .pose_time = t};
        scalar.update(1.0f / 60.0f, in, Mat4(1.0f), {});
        ozz.update(1.0f / 60.0f, in, Mat4(1.0f), {});
        for (usize j = 0; j < scalar.model().size(); ++j) {
            worst_single = std::max(worst_single, glm::length(Vec3(scalar.model()[j][3]) - Vec3(ozz.model()[j][3])));
        }
        AnimatorInput in_b{.pose_clip = a->clip_walk, .pose_time = t, .pose_from_clip = a->clip_idle,
                           .pose_from_time = t, .pose_blend = 0.45f};
        scalar.update(1.0f / 60.0f, in_b, Mat4(1.0f), {});
        ozz.update(1.0f / 60.0f, in_b, Mat4(1.0f), {});
        for (usize j = 0; j < scalar.model().size(); ++j) {
            worst_blend = std::max(worst_blend, glm::length(Vec3(scalar.model()[j][3]) - Vec3(ozz.model()[j][3])));
        }
    }
    CHECK(worst_single < 2e-3f);
    CHECK(worst_blend < 2e-3f);
}
