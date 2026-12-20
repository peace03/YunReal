#include "character_clips_internal.hpp"

#include "yunreal/animation/locomotion.hpp"

#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <cmath>

namespace yr::animation::character_detail {

namespace {

constexpr f32 kPi = 3.14159265358979f;
constexpr f32 kFps = 30.0f;

[[nodiscard]] f32 rad(f32 deg) noexcept { return deg * kPi / 180.0f; }
[[nodiscard]] f32 smooth(f32 x) noexcept {
    x = std::clamp(x, 0.0f, 1.0f);
    return x * x * (3.0f - 2.0f * x);
}
[[nodiscard]] Vec3 unit(const Vec3& v) noexcept {
    const f32 l = glm::length(v);
    return l > 1e-8f ? v / l : Vec3(0.0f, 1.0f, 0.0f);
}
/// Rotation by `angle` that turns direction d toward `toward` (about their common normal).
[[nodiscard]] Quat turn_toward(const Vec3& d, const Vec3& toward, f32 angle) noexcept {
    Vec3 axis = glm::cross(d, toward);
    if (glm::length(axis) < 1e-6f) axis = glm::cross(d, Vec3(0.0f, 0.0f, 1.0f));
    return glm::angleAxis(angle, unit(axis));
}

/// Model-space pose: one rotation per joint plus root / pelvis positions.
struct Pose {
    std::vector<Quat> rot;
    Vec3 root{0.0f};
    Vec3 pelvis{0.0f};
};

class Builder {
public:
    Builder(std::span<const JointDesc> joints, const Humanoid& h) : joints_(joints), h_(h) {
        const usize n = joints.size();
        rest_.resize(n);
        for (usize j = 0; j < n; ++j) {
            rest_[j] = joints[j].parent < 0 ? joints[j].translation
                                            : rest_[static_cast<usize>(joints[j].parent)] + joints[j].translation;
        }
    }
    [[nodiscard]] const std::vector<Vec3>& rest() const noexcept { return rest_; }
    [[nodiscard]] Pose rest_pose() const {
        return {std::vector<Quat>(joints_.size(), Quat(1.0f, 0.0f, 0.0f, 0.0f)), rest_[h_.root], rest_[h_.pelvis]};
    }
    /// Model position of every joint for `p`.
    [[nodiscard]] std::vector<Vec3> positions(const Pose& p) const {
        std::vector<Vec3> out(joints_.size());
        for (usize j = 0; j < joints_.size(); ++j) {
            const i32 parent = joints_[j].parent;
            if (j == h_.root) out[j] = p.root;
            else if (j == h_.pelvis) out[j] = p.pelvis;
            else if (parent < 0) out[j] = rest_[j];
            else out[j] = out[static_cast<usize>(parent)] + p.rot[static_cast<usize>(parent)] * (rest_[j] - rest_[static_cast<usize>(parent)]);
        }
        return out;
    }
    /// Children inherit the parent's rotation unless set: call after setting a chain's parent.
    void inherit(Pose& p, u32 child, u32 parent) const { p.rot[child] = p.rot[parent]; }

    /// Two-bone leg IK to put the ankle (foot joint) at `ankle`, foot oriented `foot_rot`.
    void leg_ik(Pose& p, int side, const Vec3& ankle, const Quat& foot_rot) const {
        const u32 th = h_.thigh[side], ca = h_.calf[side], fo = h_.foot[side], ba = h_.ball[side];
        p.rot[th] = p.rot[h_.pelvis];
        p.rot[ca] = p.rot[h_.pelvis];
        const auto pos = positions(p);
        const TwoBoneChain chain{pos[th], pos[ca], pos[fo]};
        const Vec3 pole = p.rot[h_.pelvis] * Vec3(0.0f, 0.0f, 1.0f);
        const TwoBoneIkResult r = solve_two_bone_ik(chain, ankle, pole, 0.995f);
        p.rot[th] = glm::normalize(r.root_delta * p.rot[th]);
        p.rot[ca] = glm::normalize(r.mid_delta * r.root_delta * p.rot[ca]);
        p.rot[fo] = foot_rot;
        p.rot[ba] = foot_rot;
    }
    /// Arm: down rotation from the A-pose, forward swing, elbow flex, wrist roll (rad).
    void arm(Pose& p, int side, f32 down, f32 swing, f32 elbow, f32 wrist_roll) const {
        const u32 cl = h_.clavicle[side], up = h_.upperarm[side], lo = h_.lowerarm[side], ha = h_.hand[side];
        p.rot[cl] = p.rot[h_.spine[2]];
        const Vec3 d_up = unit(rest_[lo] - rest_[up]);
        const Quat q_down = turn_toward(d_up, Vec3(0.0f, -1.0f, 0.0f), down);
        const Vec3 d_down = q_down * d_up;
        const Quat q_swing = turn_toward(d_down, Vec3(0.0f, 0.0f, 1.0f), swing);
        p.rot[up] = glm::normalize(p.rot[cl] * q_swing * q_down);
        const Vec3 d_lo = unit(rest_[ha] - rest_[lo]);
        const Quat q_flex = turn_toward(d_lo, Vec3(0.0f, 0.0f, 1.0f), elbow);
        p.rot[lo] = glm::normalize(p.rot[up] * q_flex);
        p.rot[ha] = glm::normalize(p.rot[lo] * glm::angleAxis(wrist_roll, d_lo));
        set_fingers(p, ha);
    }
    void set_fingers(Pose& p, u32 hand) const {
        // Every descendant of the hand follows it (fingers hold the rest curl).
        for (usize j = 0; j < joints_.size(); ++j) {
            for (i32 a = joints_[j].parent; a >= 0; a = joints_[static_cast<usize>(a)].parent) {
                if (static_cast<u32>(a) == hand) {
                    p.rot[j] = p.rot[static_cast<usize>(joints_[j].parent)];
                    break;
                }
            }
        }
    }
    void torso(Pose& p, const Quat& pelvis, f32 lean, f32 twist, f32 breathe) const {
        p.rot[h_.root] = Quat(1.0f, 0.0f, 0.0f, 0.0f);
        p.rot[h_.pelvis] = pelvis;
        Quat r = pelvis;
        for (int k = 0; k < 3; ++k) {
            r = glm::normalize(r * glm::angleAxis(twist / 3.0f, Vec3(0.0f, 1.0f, 0.0f)) *
                               glm::angleAxis((lean + breathe) / 3.0f, Vec3(1.0f, 0.0f, 0.0f)));
            p.rot[h_.spine[static_cast<usize>(k)]] = r;
        }
        // Head keeps looking ahead: undo the chest's yaw and pitch.
        p.rot[h_.neck] = r;
        p.rot[h_.head] = Quat(1.0f, 0.0f, 0.0f, 0.0f);
        for (usize j = 0; j < joints_.size(); ++j) {
            // Anything above the head (eyes, jaw) follows it.
            if (joints_[j].parent == static_cast<i32>(h_.head)) p.rot[j] = p.rot[h_.head];
        }
    }
    void add_key(ClipDesc& clip, f32 t, const Pose& p) const {
        for (usize j = 0; j < joints_.size(); ++j) {
            const i32 parent = joints_[j].parent;
            const Quat local = parent < 0 ? p.rot[j] : glm::normalize(glm::inverse(p.rot[static_cast<usize>(parent)]) * p.rot[j]);
            clip.tracks[j].rotations.push_back({t, local});
            if (j == h_.root) {
                clip.tracks[j].translations.push_back({t, p.root});
            } else if (j == h_.pelvis) {
                const Quat pr = p.rot[static_cast<usize>(parent)];
                clip.tracks[j].translations.push_back({t, glm::inverse(pr) * (p.pelvis - p.root)});
            }
        }
    }
    [[nodiscard]] ClipDesc new_clip(const std::string& name, f32 duration) const {
        return ClipDesc{.name = name, .duration_sec = duration, .tracks = std::vector<JointTrack>(joints_.size())};
    }
    [[nodiscard]] f32 leg_length(int side) const {
        return glm::length(rest_[h_.calf[side]] - rest_[h_.thigh[side]]) + glm::length(rest_[h_.foot[side]] - rest_[h_.calf[side]]);
    }
    /// Highest pelvis that keeps the ankle at `ankle` within 97 % of the leg length.
    [[nodiscard]] f32 max_pelvis_y(const Pose& p, int side, const Vec3& ankle) const {
        const Vec3 hip_off = p.rot[h_.pelvis] * (rest_[h_.thigh[side]] - rest_[h_.pelvis]);
        const Vec3 hip_xz = p.pelvis + hip_off;
        const f32 reach = 0.97f * leg_length(side);
        const f32 dx = hip_xz.x - ankle.x;
        const f32 dz = hip_xz.z - ankle.z;
        const f32 v = std::sqrt((std::max)(reach * reach - dx * dx - dz * dz, 0.01f));
        return ankle.y + v - hip_off.y;
    }

    const Humanoid& h() const noexcept { return h_; }

private:
    std::span<const JointDesc> joints_;
    const Humanoid& h_;
    std::vector<Vec3> rest_;
};

/// Gait of the procedural walk (meters, seconds), scaled with the character height.
struct Gait {
    f32 period = 1.05f;
    f32 stride = 1.2f;   ///< distance per cycle (two steps)
    f32 stance = 0.6f;   ///< stance share of the cycle
    f32 lift = 0.09f;
    f32 foot_x = 0.1f;
};

/// Foot ankle position of one foot at walk time t (side 0 phase 0 = heel strike, root at z = v t).
[[nodiscard]] Vec3 walk_ankle(const Gait& g, f32 t, f32 phase_offset, f32 ankle_y, f32 x) {
    const f32 v = g.stride / g.period;
    f32 ph = std::fmod(t / g.period + phase_offset, 1.0f);
    if (ph < 0.0f) ph += 1.0f;
    const f32 cycle_start = t - ph * g.period; // time of this cycle's heel strike
    const f32 strike_z = v * cycle_start + 0.3f * g.stride;
    if (ph < g.stance) return {x, ankle_y, strike_z};
    const f32 u = (ph - g.stance) / (1.0f - g.stance);
    const f32 s = u - std::sin(2.0f * kPi * u) / (2.0f * kPi); // zero speed at both ends
    return {x, ankle_y + g.lift * std::sin(kPi * u), strike_z + g.stride * s};
}

void walk_frame(const Builder& b, const Gait& g, f32 t, f32 root_z, f32 arm_amp, Pose& p) {
    const Humanoid& h = b.h();
    const auto& rest = b.rest();
    const f32 ph = t / g.period * 2.0f * kPi;
    const f32 yaw = -rad(4.0f) * std::cos(ph); // left hip forward at the left heel strike
    const Quat pelvis_rot = glm::angleAxis(yaw, Vec3(0.0f, 1.0f, 0.0f));
    b.torso(p, pelvis_rot, rad(3.0f), -yaw, 0.0f);
    p.root = Vec3(rest[h.root].x, 0.0f, root_z);
    const f32 ankle_y = rest[h.foot[0]].y;
    const Vec3 a0 = walk_ankle(g, t, 0.0f, ankle_y, rest[h.foot[0]].x);
    const Vec3 a1 = walk_ankle(g, t, 0.5f, ankle_y, rest[h.foot[1]].x);
    p.pelvis = Vec3(rest[h.pelvis].x + 0.02f * std::sin(ph), rest[h.pelvis].y, root_z + (rest[h.pelvis].z - rest[h.root].z));
    p.pelvis.y = (std::min)({rest[h.pelvis].y - 0.02f, b.max_pelvis_y(p, 0, a0), b.max_pelvis_y(p, 1, a1)});
    b.leg_ik(p, 0, a0, Quat(1.0f, 0.0f, 0.0f, 0.0f));
    b.leg_ik(p, 1, a1, Quat(1.0f, 0.0f, 0.0f, 0.0f));
    // Arms swing opposite to the legs (left arm forward while the right leg is forward).
    const f32 swing = arm_amp * std::cos(ph);
    b.arm(p, 0, rad(38.0f), -swing, rad(18.0f) + 0.5f * (std::max)(-swing, 0.0f), 0.0f);
    b.arm(p, 1, rad(38.0f), swing, rad(18.0f) + 0.5f * (std::max)(swing, 0.0f), 0.0f);
}

[[nodiscard]] ClipLocomotion locomotion_of(const ClipDesc& clip, u32 root, std::vector<std::vector<std::array<f32, 2>>> contacts) {
    ClipLocomotion loc{.clip = clip.name, .fps = kFps, .contacts = std::move(contacts)};
    const auto& keys = clip.tracks[root].translations;
    f32 acc = 0.0f;
    for (usize i = 0; i < keys.size(); ++i) {
        if (i > 0) {
            const Vec3 d = keys[i].value - keys[i - 1].value;
            acc += std::sqrt(d.x * d.x + d.z * d.z);
        }
        loc.distance_m.push_back(acc);
    }
    loc.speed_mps = clip.duration_sec > 0.0f ? acc / clip.duration_sec : 0.0f;
    return loc;
}

} // namespace

Result<Humanoid> find_humanoid(std::span<const JointDesc> joints) {
    Humanoid h{};
    const auto get = [&](const char* name, u32& out) -> bool {
        const i32 j = find_joint(joints, name);
        if (j < 0) return false;
        out = static_cast<u32>(j);
        return true;
    };
    bool ok = get("Root", h.root) && get("pelvis", h.pelvis) && get("spine_01", h.spine[0]) &&
              get("spine_02", h.spine[1]) && get("spine_03", h.spine[2]) && get("neck_01", h.neck) && get("head", h.head);
    const char* sides[2] = {"_l", "_r"};
    for (int s = 0; s < 2 && ok; ++s) {
        const std::string sx = sides[s];
        ok = get(("clavicle" + sx).c_str(), h.clavicle[s]) && get(("upperarm" + sx).c_str(), h.upperarm[s]) &&
             get(("lowerarm" + sx).c_str(), h.lowerarm[s]) && get(("hand" + sx).c_str(), h.hand[s]) &&
             get(("thigh" + sx).c_str(), h.thigh[s]) && get(("calf" + sx).c_str(), h.calf[s]) &&
             get(("foot" + sx).c_str(), h.foot[s]) && get(("ball" + sx).c_str(), h.ball[s]);
    }
    if (!ok) {
        return make_error(ErrorCode::InvalidArgument,
                          "Character source lacks the humanoid joints (Root, pelvis, spine_01..03, neck_01, head, "
                          "clavicle/upperarm/lowerarm/hand/thigh/calf/foot/ball _l/_r).");
    }
    return h;
}

Result<GeneratedClips> generate_clips(std::span<const JointDesc> joints, const Humanoid& h) {
    Builder b(joints, h);
    const auto& rest = b.rest();
    GeneratedClips out;
    const f32 height_scale = (std::max)(rest[h.head].y / 1.6f, 0.3f);
    Gait g{};
    g.stride *= height_scale;
    g.lift *= height_scale;

    // idle: 2 s loop, breathing and a slow weight shift, arms relaxed.
    {
        ClipDesc c = b.new_clip("idle", 2.0f);
        for (u32 f = 0; f <= 60; ++f) {
            const f32 t = static_cast<f32>(f) / kFps;
            const f32 ph = t / 2.0f * 2.0f * kPi;
            Pose p = b.rest_pose();
            b.torso(p, Quat(1.0f, 0.0f, 0.0f, 0.0f), rad(1.0f), 0.0f, rad(1.5f) * std::sin(ph));
            p.pelvis = rest[h.pelvis] + Vec3(0.012f * std::sin(ph * 0.5f), -0.015f, 0.0f);
            for (int s = 0; s < 2; ++s) b.leg_ik(p, s, rest[h.foot[s]], Quat(1.0f, 0.0f, 0.0f, 0.0f));
            b.arm(p, 0, rad(38.0f), rad(2.0f) * std::sin(ph), rad(12.0f), 0.0f);
            b.arm(p, 1, rad(38.0f), rad(2.0f) * std::sin(ph), rad(12.0f), 0.0f);
            b.add_key(c, t, p);
        }
        out.locomotion.push_back(locomotion_of(c, h.root, {{{0.0f, 2.0f}}, {{0.0f, 2.0f}}}));
        out.clips.push_back(std::move(c));
    }
    // walk: one cycle with root motion (the root advances by the stride).
    {
        const u32 frames = static_cast<u32>(std::lround(g.period * kFps));
        const f32 duration = static_cast<f32>(frames) / kFps;
        g.period = duration;
        const f32 v = g.stride / g.period;
        ClipDesc c = b.new_clip("walk", duration);
        for (u32 f = 0; f <= frames; ++f) {
            const f32 t = static_cast<f32>(f) / kFps;
            Pose p = b.rest_pose();
            walk_frame(b, g, t, rest[h.root].z + v * t, rad(16.0f), p);
            b.add_key(c, t, p);
        }
        out.locomotion.push_back(locomotion_of(
            c, h.root, {{{0.0f, g.stance * duration}}, {{0.0f, (g.stance - 0.5f) * duration}, {0.5f * duration, duration}}}));
        out.clips.push_back(std::move(c));
    }
    // stop: starts like walk at the left toe-off (phase 0.6), plants the left foot beside the right
    // one and settles; the root decelerates with zero speed at the end (distance matching).
    {
        const f32 v = g.stride / g.period;
        const f32 t0 = g.stance * g.period;
        Pose start = b.rest_pose();
        walk_frame(b, g, t0, v * t0, rad(16.0f), start);
        const auto start_pos = b.positions(start);
        const Vec3 left0 = start_pos[h.foot[0]];
        const Vec3 right = start_pos[h.foot[1]];
        const f32 z0 = v * t0;
        const f32 z1 = right.z - (rest[h.foot[1]].z - rest[h.root].z);
        const f32 settle = 0.55f;
        ClipDesc c = b.new_clip("stop", 1.0f);
        for (u32 f = 0; f <= 30; ++f) {
            const f32 t = static_cast<f32>(f) / kFps;
            const f32 u = (std::min)(t / settle, 1.0f);
            // Cubic Hermite: z0 (slope v * settle) -> z1 (slope 0).
            const f32 h00 = 2 * u * u * u - 3 * u * u + 1, h10 = u * u * u - 2 * u * u + u, h01 = -2 * u * u * u + 3 * u * u;
            const f32 rz = h00 * z0 + h10 * v * settle + h01 * z1;
            Pose p = b.rest_pose();
            const f32 fade = 1.0f - smooth(t / 0.7f);
            const f32 yaw = -rad(4.0f) * std::cos(t0 / g.period * 2.0f * kPi) * fade;
            b.torso(p, glm::angleAxis(yaw, Vec3(0.0f, 1.0f, 0.0f)), rad(3.0f) * fade + rad(1.0f) * (1.0f - fade), -yaw, 0.0f);
            p.root = Vec3(rest[h.root].x, 0.0f, rest[h.root].z + rz);
            p.pelvis = Vec3(rest[h.pelvis].x, rest[h.pelvis].y - 0.02f, p.root.z + (rest[h.pelvis].z - rest[h.root].z));
            const f32 su = smooth(std::clamp(t / 0.5f, 0.0f, 1.0f));
            const Vec3 left_target(left0.x, rest[h.foot[0]].y, rest[h.root].z + z1 + (rest[h.foot[0]].z - rest[h.root].z));
            Vec3 left = glm::mix(left0, left_target, su);
            left.y = rest[h.foot[0]].y + g.lift * 0.7f * std::sin(kPi * su);
            p.pelvis.y = (std::min)({p.pelvis.y, b.max_pelvis_y(p, 0, left), b.max_pelvis_y(p, 1, right)});
            b.leg_ik(p, 0, left, Quat(1.0f, 0.0f, 0.0f, 0.0f));
            b.leg_ik(p, 1, right, Quat(1.0f, 0.0f, 0.0f, 0.0f));
            const f32 swing = rad(16.0f) * std::cos(t0 / g.period * 2.0f * kPi) * fade;
            b.arm(p, 0, rad(38.0f), -swing, rad(18.0f) * fade + rad(12.0f) * (1.0f - fade), 0.0f);
            b.arm(p, 1, rad(38.0f), swing, rad(18.0f) * fade + rad(12.0f) * (1.0f - fade), 0.0f);
            b.add_key(c, t, p);
        }
        out.locomotion.push_back(locomotion_of(c, h.root, {{{0.5f, 1.0f}}, {{0.0f, 1.0f}}}));
        out.clips.push_back(std::move(c));
    }
    // reach: idle stance, the right hand reaches a panel 0.45 m ahead at chest height (contact
    // event at 0.8 s), holds, returns. Arm by two-bone IK on upperarm -> lowerarm -> hand.
    {
        ClipDesc c = b.new_clip("reach", 1.6f);
        const int s = 1; // right
        const Vec3 shoulder = rest[h.upperarm[s]];
        const Vec3 button(shoulder.x * 0.4f, rest[h.head].y * 0.66f, rest[h.root].z + 0.45f * height_scale);
        for (u32 f = 0; f <= 48; ++f) {
            const f32 t = static_cast<f32>(f) / kFps;
            Pose p = b.rest_pose();
            const f32 w = smooth((t - 0.2f) / 0.6f) * (1.0f - smooth((t - 1.0f) / 0.5f));
            b.torso(p, Quat(1.0f, 0.0f, 0.0f, 0.0f), rad(1.0f) + rad(6.0f) * w, rad(-8.0f) * w, 0.0f);
            p.pelvis = rest[h.pelvis] + Vec3(0.0f, -0.015f, 0.0f);
            for (int k = 0; k < 2; ++k) b.leg_ik(p, k, rest[h.foot[k]], Quat(1.0f, 0.0f, 0.0f, 0.0f));
            b.arm(p, 0, rad(38.0f), 0.0f, rad(12.0f), 0.0f);
            b.arm(p, 1, rad(38.0f), 0.0f, rad(12.0f), 0.0f);
            if (w > 0.0f) {
                const auto pos = b.positions(p);
                const Vec3 hand_rest = pos[h.hand[s]];
                const Vec3 target = glm::mix(hand_rest, button, w);
                const TwoBoneChain chain{pos[h.upperarm[s]], pos[h.lowerarm[s]], pos[h.hand[s]]};
                const TwoBoneIkResult r = solve_two_bone_ik(chain, target, Vec3(-1.0f, -0.5f, -0.2f), 0.99f);
                p.rot[h.upperarm[s]] = glm::normalize(r.root_delta * p.rot[h.upperarm[s]]);
                p.rot[h.lowerarm[s]] = glm::normalize(r.mid_delta * r.root_delta * p.rot[h.lowerarm[s]]);
                p.rot[h.hand[s]] = glm::normalize(r.mid_delta * r.root_delta * p.rot[h.hand[s]]);
                b.set_fingers(p, h.hand[s]);
            }
            b.add_key(c, t, p);
        }
        out.events.push_back({.clip = "reach", .name = "contact", .time_sec = 0.8f});
        out.locomotion.push_back(locomotion_of(c, h.root, {{{0.0f, 1.6f}}, {{0.0f, 1.6f}}}));
        out.clips.push_back(std::move(c));
    }
    // Extreme QA poses (static, 1 s): overhead + pronation, deep squat, torso twist + cross arm.
    const auto qa_clip = [&](const char* name, const Pose& p) {
        ClipDesc c = b.new_clip(name, 1.0f);
        b.add_key(c, 0.0f, p);
        b.add_key(c, 1.0f, p);
        out.clips.push_back(std::move(c));
    };
    {
        Pose p = b.rest_pose();
        b.torso(p, Quat(1.0f, 0.0f, 0.0f, 0.0f), 0.0f, 0.0f, 0.0f);
        b.arm(p, 0, rad(-115.0f), 0.0f, rad(10.0f), rad(90.0f));
        b.arm(p, 1, rad(-115.0f), 0.0f, rad(10.0f), rad(-90.0f));
        for (int s = 0; s < 2; ++s) b.leg_ik(p, s, rest[h.foot[s]], Quat(1.0f, 0.0f, 0.0f, 0.0f));
        qa_clip("qa_overhead_twist", p);
    }
    {
        Pose p = b.rest_pose();
        b.torso(p, glm::angleAxis(rad(25.0f), Vec3(1.0f, 0.0f, 0.0f)), rad(20.0f), 0.0f, 0.0f);
        p.pelvis = rest[h.pelvis] + Vec3(0.0f, -0.42f * height_scale, -0.18f * height_scale);
        for (int s = 0; s < 2; ++s) {
            Vec3 a = rest[h.foot[s]];
            a.x *= 1.6f;
            b.leg_ik(p, s, a, Quat(1.0f, 0.0f, 0.0f, 0.0f));
        }
        b.arm(p, 0, rad(-20.0f), rad(70.0f), rad(30.0f), 0.0f);
        b.arm(p, 1, rad(-20.0f), rad(70.0f), rad(30.0f), 0.0f);
        qa_clip("qa_deep_squat", p);
    }
    {
        Pose p = b.rest_pose();
        b.torso(p, Quat(1.0f, 0.0f, 0.0f, 0.0f), 0.0f, rad(45.0f), 0.0f);
        b.arm(p, 0, rad(20.0f), rad(10.0f), rad(20.0f), rad(150.0f));
        b.arm(p, 1, rad(-40.0f), rad(110.0f), rad(60.0f), 0.0f);
        for (int s = 0; s < 2; ++s) b.leg_ik(p, s, rest[h.foot[s]], Quat(1.0f, 0.0f, 0.0f, 0.0f));
        qa_clip("qa_cross_twist", p);
    }
    return out;
}

f64 limb_volume_loss(std::span<const Vec3> rest, std::span<const Vec3> posed, std::span<const f32> area,
                     std::span<const u8> in_limb, const Vec3& a0, const Vec3& b0, const Vec3& a1, const Vec3& b1) {
    const Vec3 ab0 = b0 - a0;
    const Vec3 ab1 = b1 - a1;
    const f32 l0 = (std::max)(glm::dot(ab0, ab0), 1e-12f);
    const f32 l1 = (std::max)(glm::dot(ab1, ab1), 1e-12f);
    std::array<f64, kLimbSlices> r0{}, r1{}, w{};
    for (usize i = 0; i < rest.size(); ++i) {
        if (!in_limb[i]) continue;
        const f32 t = glm::dot(rest[i] - a0, ab0) / l0; // slice by the rest position
        if (t < 0.0f || t > 1.0f) continue;
        const usize k = (std::min)(static_cast<usize>(t * kLimbSlices), kLimbSlices - 1);
        const Vec3 d0 = rest[i] - (a0 + ab0 * t);
        const f32 t1 = std::clamp(glm::dot(posed[i] - a1, ab1) / l1, 0.0f, 1.0f);
        const Vec3 d1 = posed[i] - (a1 + ab1 * t1);
        r0[k] += static_cast<f64>(area[i]) * glm::dot(d0, d0);
        r1[k] += static_cast<f64>(area[i]) * glm::dot(d1, d1);
        w[k] += area[i];
    }
    f64 loss = 0.0;
    for (usize k = 0; k < kLimbSlices; ++k) {
        if (w[k] > 0.0 && r0[k] > 0.0) loss = (std::max)(loss, 1.0 - r1[k] / r0[k]);
    }
    return (std::max)(loss, 0.0);
}

} // namespace yr::animation::character_detail
