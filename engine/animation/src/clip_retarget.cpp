#include "yunreal/animation/clip_retarget.hpp"

#include "character_clips_internal.hpp"
#include "yunreal/animation/clip_edit.hpp"
#include "yunreal/animation/gltf_rig.hpp"
#include "yunreal/animation/locomotion.hpp"
#include "yunreal/animation/motion_qa.hpp"

#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <cmath>

namespace yr::animation {

namespace {

constexpr Quat kIdentity{1.0f, 0.0f, 0.0f, 0.0f};

struct Pose {
    std::vector<Vec3> pos; ///< model space
    std::vector<Quat> rot;
};

[[nodiscard]] Pose forward(std::span<const JointDesc> joints, const ClipDesc* clip, f32 t) {
    Pose p{std::vector<Vec3>(joints.size()), std::vector<Quat>(joints.size(), kIdentity)};
    for (usize j = 0; j < joints.size(); ++j) {
        Vec3 lt = joints[j].translation;
        Quat lr = joints[j].rotation;
        if (clip != nullptr) {
            lt = sample_vec3_keys(clip->tracks[j].translations, t, lt);
            lr = sample_quat_keys(clip->tracks[j].rotations, t, lr);
        }
        lr = glm::normalize(lr);
        const i32 parent = joints[j].parent;
        const usize pi = static_cast<usize>((std::max)(parent, 0));
        p.rot[j] = parent < 0 ? lr : glm::normalize(p.rot[pi] * lr);
        p.pos[j] = parent < 0 ? lt : p.pos[pi] + p.rot[pi] * lt;
    }
    return p;
}

[[nodiscard]] Quat turn(const Vec3& from, const Vec3& to) {
    const f32 lf = glm::length(from), lt = glm::length(to);
    if (lf < 1e-6f || lt < 1e-6f) return kIdentity;
    const Vec3 a = from / lf, b = to / lt;
    const f32 d = glm::dot(a, b);
    if (d < -0.9999f) {
        const Vec3 axis = glm::cross(a, std::abs(a.x) < 0.9f ? Vec3(1.0f, 0.0f, 0.0f) : Vec3(0.0f, 1.0f, 0.0f));
        return glm::angleAxis(3.14159265358979f, glm::normalize(axis));
    }
    const Vec3 c = glm::cross(a, b);
    return glm::normalize(Quat(1.0f + d, c.x, c.y, c.z));
}

[[nodiscard]] f64 angle_deg(const Vec3& a, const Vec3& b) {
    const f32 l = glm::length(a) * glm::length(b);
    if (l < 1e-12f) return 0.0;
    return std::atan2(static_cast<f64>(glm::length(glm::cross(a, b))), static_cast<f64>(glm::dot(a, b))) * 57.29577951308232;
}

[[nodiscard]] Result<void> check_skeleton(std::span<const JointDesc> joints, const char* what) {
    if (joints.empty() || joints.size() > kMaxMotionJoints) {
        return make_error(ErrorCode::InvalidArgument, std::string("Retarget: joint count out of range: ") + what);
    }
    for (usize j = 0; j < joints.size(); ++j) {
        const JointDesc& d = joints[j];
        const f32 sum = glm::dot(d.translation, d.translation) + glm::dot(d.rotation, d.rotation);
        if (d.parent < -1 || d.parent >= static_cast<i32>(j) || !std::isfinite(sum) || glm::dot(d.rotation, d.rotation) < 1e-12f) {
            return make_error(ErrorCode::InvalidArgument, std::string("Retarget: bad joint in the ") + what + " skeleton.", d.name);
        }
    }
    return {};
}

} // namespace

Result<RetargetedClip> retarget_humanoid_clip(std::span<const JointDesc> source, const ClipDesc& clip,
                                              std::span<const JointDesc> target, const ClipRetargetOptions& o) {
    if (auto r = check_skeleton(source, "source"); !r) return std::unexpected(r.error());
    if (auto r = check_skeleton(target, "target"); !r) return std::unexpected(r.error());
    if (clip.tracks.size() != source.size()) {
        return make_error(ErrorCode::InvalidArgument, "Retarget: clip track count differs from the source skeleton.", clip.name);
    }
    if (!std::isfinite(clip.duration_sec) || clip.duration_sec <= 0.0f || clip.duration_sec > kMaxEditClipDurationSec ||
        !std::isfinite(o.fps) || o.fps < 1.0f || o.fps > 240.0f || clip_key_count(clip) > kMaxEditClipKeys) {
        return make_error(ErrorCode::InvalidArgument, "Retarget: clip duration, key count or fps out of range.", clip.name);
    }
    auto hum = character_detail::find_humanoid(target);
    if (!hum) return std::unexpected(hum.error());
    const character_detail::Humanoid& h = *hum;

    // Source joint of each target joint.
    std::vector<i32> map(target.size(), -1);
    RetargetedClip out;
    ClipRetargetReport& rep = out.report;
    for (usize j = 0; j < target.size(); ++j) {
        std::string name = target[j].name;
        for (const auto& m : o.joint_map) {
            if (m[1] == target[j].name) name = m[0];
        }
        map[j] = find_joint(source, name);
        if (map[j] >= 0) ++rep.mapped_joints;
    }
    const auto src = [&](u32 j) { return static_cast<usize>(map[j]); };
    for (const u32 j : {h.pelvis, h.thigh[0], h.thigh[1], h.calf[0], h.calf[1], h.foot[0], h.foot[1]}) {
        if (map[j] < 0) return make_error(ErrorCode::InvalidArgument, "Retarget: the source has no joint for " + target[j].name + ".", clip.name);
    }

    const Pose s0 = forward(source, nullptr, 0.0f);
    const Pose d0 = forward(target, nullptr, 0.0f);
    f32 src_leg = 0.0f, dst_leg = 0.0f;
    for (usize s = 0; s < 2; ++s) {
        src_leg += glm::length(s0.pos[src(h.calf[s])] - s0.pos[src(h.thigh[s])]) + glm::length(s0.pos[src(h.foot[s])] - s0.pos[src(h.calf[s])]);
        dst_leg += glm::length(d0.pos[h.calf[s]] - d0.pos[h.thigh[s]]) + glm::length(d0.pos[h.foot[s]] - d0.pos[h.calf[s]]);
    }
    if (!(src_leg > 1e-4f) || !(dst_leg > 1e-4f)) return make_error(ErrorCode::InvalidArgument, "Retarget: a skeleton has no leg length.", clip.name);
    const f32 ratio = dst_leg / src_leg;
    rep.leg_ratio = ratio;

    std::vector<Quat> align(target.size(), kIdentity);
    const auto align_bone = [&](u32 bone, u32 child) {
        if (map[bone] < 0 || map[child] < 0) return;
        align[bone] = turn(d0.pos[child] - d0.pos[bone], s0.pos[src(child)] - s0.pos[src(bone)]);
    };
    for (usize s = 0; s < 2; ++s) {
        align_bone(h.upperarm[s], h.lowerarm[s]);
        align_bone(h.lowerarm[s], h.hand[s]);
        align_bone(h.thigh[s], h.calf[s]);
        align_bone(h.calf[s], h.foot[s]);
    }

    const u32 frames = static_cast<u32>(std::ceil(clip.duration_sec * o.fps - 1e-3f)) + 1;
    if (static_cast<usize>(frames) * target.size() > kMaxEditClipKeys) {
        return make_error(ErrorCode::InvalidArgument, "Retarget: the result would have too many keys.", clip.name);
    }
    out.clip = {.name = clip.name, .duration_sec = clip.duration_sec, .tracks = std::vector<JointTrack>(target.size())};
    const auto time_of = [&](u32 f) { return (std::min)(static_cast<f32>(f) / o.fps, clip.duration_sec); };
    const auto ankle_goal = [&](const Pose& sp, usize s) {
        return d0.pos[h.foot[s]] + (sp.pos[src(h.foot[s])] - s0.pos[src(h.foot[s])]) * ratio;
    };
    Pose d = d0;
    const auto place = [&] { // positions from the rotations; root and pelvis are already placed
        for (usize j = 0; j < target.size(); ++j) {
            if (j == h.root || j == h.pelvis || target[j].parent < 0) continue;
            const usize p = static_cast<usize>(target[j].parent);
            d.pos[j] = d.pos[p] + d.rot[p] * target[j].translation;
        }
    };
    for (u32 f = 0; f < frames; ++f) {
        const f32 t = time_of(f);
        const Pose sp = forward(source, &clip, t);
        for (usize j = 0; j < target.size(); ++j) {
            const i32 parent = target[j].parent;
            if (map[j] >= 0) {
                const usize s = static_cast<usize>(map[j]);
                d.rot[j] = glm::normalize(sp.rot[s] * glm::inverse(s0.rot[s]) * align[j] * d0.rot[j]);
            } else {
                d.rot[j] = parent < 0 ? glm::normalize(target[j].rotation) : glm::normalize(d.rot[static_cast<usize>(parent)] * target[j].rotation);
            }
        }
        d.pos[h.root] = d0.pos[h.root];
        if (map[h.root] >= 0) d.pos[h.root] += (sp.pos[src(h.root)] - s0.pos[src(h.root)]) * ratio;
        d.pos[h.pelvis] = d0.pos[h.pelvis] + (sp.pos[src(h.pelvis)] - s0.pos[src(h.pelvis)]) * ratio;
        place();
        if (o.plant_feet) {
            for (usize s = 0; s < 2; ++s) {
                const u32 th = h.thigh[s], ca = h.calf[s], fo = h.foot[s];
                const Vec3 pole = d.rot[h.pelvis] * glm::inverse(d0.rot[h.pelvis]) * Vec3(0.0f, 0.0f, 1.0f);
                const TwoBoneIkResult ik = solve_two_bone_ik({d.pos[th], d.pos[ca], d.pos[fo]}, ankle_goal(sp, s), pole);
                d.rot[th] = glm::normalize(ik.root_delta * d.rot[th]);
                d.rot[ca] = glm::normalize(ik.mid_delta * ik.root_delta * d.rot[ca]);
            }
        }
        for (usize j = 0; j < target.size(); ++j) {
            const i32 parent = target[j].parent;
            const Quat pr = parent < 0 ? kIdentity : d.rot[static_cast<usize>(parent)];
            Quat local = glm::normalize(glm::inverse(pr) * d.rot[j]);
            auto& keys = out.clip.tracks[j].rotations;
            if (!keys.empty() && glm::dot(keys.back().value, local) < 0.0f) local = -local;
            if (map[j] >= 0) keys.push_back({t, local});
            if (j == h.root || j == h.pelvis) {
                const Vec3 origin = parent < 0 ? Vec3(0.0f) : d.pos[static_cast<usize>(parent)];
                out.clip.tracks[j].translations.push_back({t, glm::inverse(pr) * (d.pos[j] - origin)});
            }
        }
    }

    // Checked on what ozz plays back, not on the poses above.
    auto src_motion = sample_motion(source, clip, o.fps);
    if (!src_motion) return std::unexpected(src_motion.error());
    auto dst_motion = sample_motion(target, out.clip, o.fps);
    if (!dst_motion) return std::unexpected(dst_motion.error());
    const u32 n = (std::min)(src_motion->frame_count, dst_motion->frame_count);
    for (u32 f = 0; f < n; ++f) {
        const auto sp = [&](u32 j) { return src_motion->model_positions[f * source.size() + src(j)]; };
        const auto dp = [&](u32 j) { return dst_motion->model_positions[f * target.size() + j]; };
        for (usize s = 0; s < 2; ++s) {
            const Vec3 goal = d0.pos[h.foot[s]] + (sp(h.foot[s]) - s0.pos[src(h.foot[s])]) * ratio;
            rep.max_ankle_error_m = (std::max)(rep.max_ankle_error_m, static_cast<f64>(glm::length(dp(h.foot[s]) - goal)));
            if (map[h.upperarm[s]] < 0 || map[h.lowerarm[s]] < 0 || map[h.hand[s]] < 0) continue;
            rep.max_arm_angle_error_deg = (std::max)({rep.max_arm_angle_error_deg,
                angle_deg(sp(h.lowerarm[s]) - sp(h.upperarm[s]), dp(h.lowerarm[s]) - dp(h.upperarm[s])),
                angle_deg(sp(h.hand[s]) - sp(h.lowerarm[s]), dp(h.hand[s]) - dp(h.lowerarm[s]))});
        }
    }
    const auto slide = [&](const MotionSamples& m, const std::string& left, const std::string& right) -> Result<f64> {
        MotionQaOptions q{.feet = {{.name = "l", .joints = {left}}, {.name = "r", .joints = {right}}}};
        q.check_popping = q.check_jerk = q.check_drift = false;
        q.slide_min_dist_m = 0.0f;
        auto r = analyze_motion(m, q);
        if (!r) return std::unexpected(r.error());
        return r->max_slide_m;
    };
    auto s_slide = slide(*src_motion, source[src(h.foot[0])].name, source[src(h.foot[1])].name);
    if (!s_slide) return std::unexpected(s_slide.error());
    auto d_slide = slide(*dst_motion, target[h.foot[0]].name, target[h.foot[1]].name);
    if (!d_slide) return std::unexpected(d_slide.error());
    rep.clip = clip.name;
    rep.source_foot_slide_m = *s_slide;
    rep.target_foot_slide_m = *d_slide;
    return out;
}

} // namespace yr::animation
