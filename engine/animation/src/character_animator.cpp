#include "yunreal/animation/character_animator.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <fstream>
#include <sstream>

namespace yr::animation {

namespace {

constexpr Vec3 kUp{0.0f, 1.0f, 0.0f};
constexpr f32 kFadeSec = 0.2f;
constexpr f32 kPi = 3.14159265f;

[[nodiscard]] std::string generic(const std::filesystem::path& p) {
    const auto u = p.generic_u8string();
    return {reinterpret_cast<const char*>(u.data()), u.size()};
}

[[nodiscard]] Quat rot_of(const Mat4& m) { return glm::normalize(glm::quat_cast(Mat3(m))); }

[[nodiscard]] f32 wrap_pi(f32 a) {
    while (a > kPi) a -= 2.0f * kPi;
    while (a < -kPi) a += 2.0f * kPi;
    return a;
}

[[nodiscard]] Quat from_to(const Vec3& a, const Vec3& b) {
    const f32 d = glm::dot(a, b);
    if (d > 0.99999f) return Quat(1.0f, 0.0f, 0.0f, 0.0f);
    const Vec3 axis = glm::cross(a, b);
    const f32 len = glm::length(axis);
    if (len < 1e-6f) return Quat(1.0f, 0.0f, 0.0f, 0.0f);
    return glm::angleAxis(std::atan2(len, d), axis / len);
}

[[nodiscard]] f32 smooth_to(f32 cur, f32 target, f32 rate, f32 dt) {
    return cur + (target - cur) * (1.0f - std::exp(-rate * (std::max)(dt, 0.0f)));
}

[[nodiscard]] f32 clip_duration(const CharacterAsset& a, i32 clip) {
    return clip >= 0 ? a.rig.clips[static_cast<usize>(clip)].duration_sec : 1.0f;
}

} // namespace

Result<std::shared_ptr<const CharacterAsset>> load_character_asset(const std::filesystem::path& path) {
    std::ifstream f(path, std::ios::binary);
    if (!f) return make_error(ErrorCode::NotFound, "Character file not found.", generic(path));
    std::stringstream ss;
    ss << f.rdbuf();
    auto desc = parse_character_desc(ss.str());
    if (!desc) return std::unexpected(desc.error());
    auto asset = std::make_shared<CharacterAsset>();
    asset->path = generic(path);
    const auto glb = path.parent_path() / std::filesystem::path(std::u8string_view(
                                              reinterpret_cast<const char8_t*>(desc->rig.data()), desc->rig.size()));
    auto rig = load_gltf_rig(generic(glb));
    if (!rig) return std::unexpected(rig.error());
    if (rig->meshes.empty()) return make_error(ErrorCode::InvalidArgument, "Character GLB has no skinned mesh.", generic(glb));
    asset->rig = std::move(*rig);
    auto crig = CharacterRig::create(asset->rig, *desc);
    if (!crig) return std::unexpected(crig.error());
    asset->crig = std::move(*crig);
    for (usize i = 0; i < asset->rig.clips.size(); ++i) {
        const std::string& n = asset->rig.clips[i].name;
        i32* slot = n == "idle" ? &asset->clip_idle : n == "walk" ? &asset->clip_walk
                  : n == "stop" ? &asset->clip_stop : n == "reach" ? &asset->clip_reach : nullptr;
        if (slot) *slot = static_cast<i32>(i);
    }
    if (asset->clip_idle < 0) return make_error(ErrorCode::InvalidArgument, "Character has no idle clip.", asset->path);
    for (const ClipLocomotion& l : asset->crig.desc().locomotion) {
        if (l.clip == "walk") asset->walk = &l;
        if (l.clip == "stop") asset->stop = &l;
    }
    for (const ClipEvent& e : asset->crig.desc().events) {
        if (e.clip == "reach" && e.name == "contact") asset->reach_contact_sec = e.time_sec;
    }
    return std::shared_ptr<const CharacterAsset>(std::move(asset));
}

CharacterAnimator::CharacterAnimator(std::shared_ptr<const CharacterAsset> asset) : asset_(std::move(asset)) {
    const usize n = asset_->crig.joint_count();
    local_.resize(n);
    scratch_.resize(n);
    fade_from_.resize(n);
    model_.resize(n);
    palette_.resize(n);
}

void CharacterAnimator::sample_state(f32 dt, const AnimatorInput& in) {
    const CharacterAsset& a = *asset_;
    LocoState next = state_;
    const bool reach_running = state_ == LocoState::Reach && time_ < clip_duration(a, a.clip_reach);
    if ((in.reach && a.clip_reach >= 0 && state_ != LocoState::Reach) || reach_running) {
        next = LocoState::Reach;
    } else if (in.speed_mps > 0.05f && !in.stopping && a.clip_walk >= 0) {
        next = LocoState::Walk;
    } else if (in.stopping && a.clip_stop >= 0 && a.stop && (state_ == LocoState::Walk || state_ == LocoState::Stop)) {
        next = LocoState::Stop;
    } else {
        next = LocoState::Idle;
    }
    if (next != state_ || first_) {
        if (!first_) {
            fade_from_ = local_;
            if (ozz_) ozz_->set_snapshot(local_);
            fade_ = 0.0f;
        }
        time_ = 0.0f;
        if (next == LocoState::Stop) stop_start_ = 0.0f;
        state_ = next;
    }
    stats_.rate = 1.0f;
    stats_.stride_scale = 1.0f;
    i32 clip = a.clip_idle;
    switch (state_) {
    case LocoState::Walk: {
        clip = a.clip_walk;
        const f32 clip_speed = a.walk ? a.walk->speed_mps : 1.0f;
        if (in.lod.warping) {
            const StrideWarp sw = stride_warp(in.speed_mps, clip_speed);
            stats_.rate = sw.rate;
            stats_.stride_scale = sw.stride_scale;
        }
        time_ = std::fmod(time_ + dt * stats_.rate, clip_duration(a, clip));
        break;
    }
    case LocoState::Stop: {
        clip = a.clip_stop;
        const f32 total = a.stop->distance_m.empty() ? 0.0f : a.stop->distance_m.back();
        time_ = distance_match_time(a.stop->distance_m, a.stop->fps, std::clamp(total - in.stop_remaining_m, 0.0f, total));
        break;
    }
    case LocoState::Reach: {
        clip = a.clip_reach;
        if (in.lod.warping) stats_.rate = time_warp_rate(time_, a.reach_contact_sec, in.time_to_contact);
        time_ = (std::min)(time_ + dt * stats_.rate, clip_duration(a, clip));
        break;
    }
    case LocoState::Idle:
        time_ = std::fmod(time_ + dt, clip_duration(a, clip));
        break;
    }
    if (!ozz_ || !sample_ozz(clip, dt, in)) {
        a.crig.sample(a.rig.clips[static_cast<usize>(clip)], time_, local_);
        // In place: the entity carries the travel; the root keeps only its height.
        JointPose& root = local_[a.crig.root()];
        root.translation.x = 0.0f;
        root.translation.z = 0.0f;
        if (fade_ < 1.0f) {
            fade_ = (std::min)(1.0f, fade_ + dt / kFadeSec);
            CharacterRig::blend(fade_from_, local_, fade_ * fade_ * (3.0f - 2.0f * fade_), scratch_);
            std::swap(local_, scratch_);
        }
        a.crig.local_to_model(local_, model_);
    }
    stats_.state = state_;
    stats_.clip_time = time_;
}

void CharacterAnimator::attach_ozz(std::shared_ptr<const OzzCharacterAnimations> data) {
    if (!data || data->joint_count() != asset_->crig.joint_count() || data->clip_count() != asset_->rig.clips.size()) {
        ozz_.reset();
        return;
    }
    ozz_ = std::make_unique<OzzPoseEvaluator>(std::move(data));
    // Upper body = the first spine joint's subtree (arms, neck, head); the spine chain ramps in.
    const auto& spine = asset_->crig.desc().spine;
    std::vector<std::pair<std::string, f32>> ramp;
    for (usize i = 0; i < spine.size(); ++i) {
        ramp.emplace_back(spine[i], static_cast<f32>(i + 1) / static_cast<f32>(spine.size() + 1));
    }
    upper_mask_ = make_subtree_mask(asset_->crig, spine.empty() ? std::string_view{} : spine.front(), ramp);
    lower_mask_.weights.assign(upper_mask_.weights.size(), 1.0f);
}

bool CharacterAnimator::sample_ozz(i32 clip, f32 dt, const AnimatorInput& in) {
    const CharacterAsset& a = *asset_;
    std::array<OzzLayer, 3> layers{};
    usize n = 0;
    f32 w = 1.0f;
    if (fade_ < 1.0f) {
        fade_ = (std::min)(1.0f, fade_ + dt / kFadeSec);
        w = fade_ * fade_ * (3.0f - 2.0f * fade_);
    }
    const f32 up = a.clip_reach >= 0 && state_ != LocoState::Reach ? std::clamp(in.upper_reach, 0.0f, 1.0f) : 0.0f;
    const OzzMask* base_mask = nullptr;
    if (up > 0.0f) {
        upper_time_ = (std::min)(upper_time_ + dt, clip_duration(a, a.clip_reach));
        for (usize j = 0; j < lower_mask_.weights.size(); ++j) lower_mask_.weights[j] = 1.0f - up * upper_mask_.weights[j];
        base_mask = &lower_mask_;
    } else {
        upper_time_ = 0.0f;
    }
    if (w < 1.0f) layers[n++] = {kOzzSnapshot, 0.0f, 1.0f - w, base_mask};
    layers[n++] = {clip, time_, w, base_mask};
    if (up > 0.0f) layers[n++] = {a.clip_reach, upper_time_, up, &upper_mask_};
    return ozz_->evaluate({layers.data(), n}, local_, model_, static_cast<i32>(a.crig.root())).has_value();
}

void CharacterAnimator::rotate_model(u32 joint, const Quat& delta) {
    const i32 parent = asset_->crig.parents()[joint];
    const Quat parent_rot = parent >= 0 ? rot_of(model_[static_cast<usize>(parent)]) : Quat(1.0f, 0.0f, 0.0f, 0.0f);
    local_[joint].rotation = glm::normalize(glm::inverse(parent_rot) * delta * rot_of(model_[joint]));
    asset_->crig.local_to_model(local_, model_);
}

void CharacterAnimator::limit_joints(const AnimatorInput& in) {
    stats_.limited_joints = 0;
    if (!in.joint_limits) return;
    if (limits_.empty()) limits_ = default_joint_limits(asset_->crig);
    stats_.limited_joints = apply_joint_limits(asset_->crig, limits_, local_);
    if (stats_.limited_joints > 0) asset_->crig.local_to_model(local_, model_);
}

void CharacterAnimator::push_arms(const AnimatorInput& in, f32 dt) {
    if (!in.self_collision) {
        push_.started = false;
        return;
    }
    if (!self_collision_) self_collision_ = std::make_unique<SelfCollision>(SelfCollision::fit(asset_->crig, asset_->rig.meshes.front()));
    if (!self_collision_->active()) return;
    const auto t0 = std::chrono::steady_clock::now();
    stats_.self_collision = {};
    asset_->crig.palette(model_, palette_);
    for (u32 i = 0; i < self_collision_->arms().size() && i < 2; ++i) {
        asset_->crig.palette(model_, palette_); // the second arm meets the first where it ended up
        const Quat want = self_collision_->solve(i, palette_, stats_.self_collision.depth_m[i]);
        Quat& turn = push_.turn[i];
        // A held pose (dt = 0) or the first frame takes the solution as it is.
        const f32 rate = std::abs(want.w) < std::abs(turn.w) ? kSelfCollisionAttack : kSelfCollisionRelease;
        turn = push_.started && dt > 0.0f ? glm::slerp(turn, want, 1.0f - std::exp(-rate * dt)) : want;
        const f32 angle = 2.0f * std::acos(std::clamp(std::abs(turn.w), 0.0f, 1.0f));
        stats_.self_collision.turn_deg[i] = glm::degrees(angle);
        if (angle < 1e-4f) continue;
        stats_.self_collision.residual_m[i] = self_collision_->depth(i, palette_, turn);
        rotate_model(self_collision_->arms()[i].shoulder, turn);
    }
    push_.started = true;
    stats_.self_collision_ms = std::chrono::duration<f32, std::milli>(std::chrono::steady_clock::now() - t0).count();
}

void CharacterAnimator::solve_feet(const AnimatorInput& in, const Mat4& root_world, const GroundProbe& probe, f32 dt) {
    const CharacterRig& rig = asset_->crig;
    const auto feet = rig.feet();
    const Vec3 root_pos(root_world[3]);
    const Quat root_rot = rot_of(root_world);
    const Quat pelvis_rot = rot_of(model_[rig.pelvis()]);
    const Vec3 travel = glm::normalize(glm::angleAxis(stats_.lean_yaw, kUp) * Vec3(0.0f, 0.0f, 1.0f));
    std::array<Vec3, 2> target{};
    std::array<Vec3, 2> normal{kUp, kUp};
    f32 lowest = 0.0f;
    for (usize i = 0; i < feet.size() && i < 2; ++i) {
        const Vec3 ankle(model_[feet[i].foot][3]);
        Vec3 t = ankle;
        if (state_ == LocoState::Walk && stats_.stride_scale != 1.0f) {
            const Vec3 h(t.x, 0.0f, t.z);
            t += travel * ((stats_.stride_scale - 1.0f) * glm::dot(h, travel));
        }
        f32 off = 0.0f;
        if (in.lod.foot_ik && probe) {
            const Vec3 w = root_world * Vec4(t.x, 0.0f, t.z, 1.0f);
            if (auto hit = probe(w + kUp * 0.6f, 1.4f)) {
                off = std::clamp(hit->point.y - root_pos.y, -0.45f, 0.45f);
                normal[i] = glm::normalize(glm::inverse(root_rot) * hit->normal);
            }
        }
        ground_off_[i] = first_ ? off : smooth_to(ground_off_[i], off, 18.0f, dt);
        lowest = (std::min)(lowest, ground_off_[i]);
        target[i] = t;
    }
    pelvis_drop_ = first_ ? lowest : smooth_to(pelvis_drop_, lowest, 10.0f, dt);
    if (pelvis_drop_ != 0.0f) {
        const i32 parent = rig.parents()[rig.pelvis()];
        const Quat pr = parent >= 0 ? rot_of(model_[static_cast<usize>(parent)]) : Quat(1.0f, 0.0f, 0.0f, 0.0f);
        local_[rig.pelvis()].translation += glm::inverse(pr) * Vec3(0.0f, pelvis_drop_, 0.0f);
        rig.local_to_model(local_, model_);
    }
    stats_.pelvis_drop_m = pelvis_drop_;
    stats_.ik_error_m = 0.0f;
    const Vec3 pole = pelvis_rot * Vec3(0.0f, 0.0f, 1.0f);
    for (usize i = 0; i < feet.size() && i < 2; ++i) {
        const CharacterRig::Foot& f = feet[i];
        const Vec3 goal = target[i] + Vec3(0.0f, ground_off_[i], 0.0f);
        const TwoBoneChain chain{Vec3(model_[f.thigh][3]), Vec3(model_[f.calf][3]), Vec3(model_[f.foot][3])};
        const TwoBoneIkResult r = in.solver == FootIkSolver::Fabrik ? solve_fabrik(chain, goal, pole)
                                                                    : solve_two_bone_ik(chain, goal, pole, 0.995f);
        rotate_model(f.thigh, r.root_delta);
        rotate_model(f.calf, r.mid_delta);
        stats_.ik_error_m = (std::max)(stats_.ik_error_m, glm::length(Vec3(model_[f.foot][3]) - goal));
        if (in.lod.foot_ik && normal[i] != kUp) {
            // Planted feet (ankle near its bind height) take the ground slope.
            const f32 lift = Vec3(model_[f.foot][3]).y - ground_off_[i] - rig.desc().ankle_height_m;
            const f32 w = std::clamp(1.0f - lift / 0.08f, 0.0f, 1.0f);
            if (w > 0.0f) rotate_model(f.foot, glm::slerp(Quat(1.0f, 0.0f, 0.0f, 0.0f), from_to(kUp, normal[i]), w));
        }
    }
}

void CharacterAnimator::update(f32 dt, const AnimatorInput& in, const Mat4& root_world, const GroundProbe& probe) {
    const CharacterRig& rig = asset_->crig;
    if (in.pose_clip >= 0 && static_cast<usize>(in.pose_clip) < asset_->rig.clips.size()) {
        bool used_ozz = false;
        if (ozz_) {
            std::array<OzzLayer, 2> layers{};
            usize n = 0;
            const bool has_from = in.pose_from_clip >= 0 &&
                                  static_cast<usize>(in.pose_from_clip) < asset_->rig.clips.size() &&
                                  in.pose_blend < 1.0f;
            if (has_from) {
                const f32 b = std::clamp(in.pose_blend, 0.0f, 1.0f);
                layers[n++] = {in.pose_from_clip, in.pose_from_time, 1.0f - b, nullptr};
                layers[n++] = {in.pose_clip, in.pose_time, b, nullptr};
            } else {
                layers[n++] = {in.pose_clip, in.pose_time, 1.0f, nullptr};
            }
            used_ozz = ozz_->evaluate({layers.data(), n}, local_, model_, static_cast<i32>(rig.root())).has_value();
        }
        if (!used_ozz) {
            rig.sample(asset_->rig.clips[static_cast<usize>(in.pose_clip)], in.pose_time, local_);
            if (in.pose_from_clip >= 0 && static_cast<usize>(in.pose_from_clip) < asset_->rig.clips.size() && in.pose_blend < 1.0f) {
                rig.sample(asset_->rig.clips[static_cast<usize>(in.pose_from_clip)], in.pose_from_time, scratch_);
                CharacterRig::blend(scratch_, local_, in.pose_blend, local_); // per joint: aliasing is fine
            }
            local_[rig.root()].translation.x = 0.0f;
            local_[rig.root()].translation.z = 0.0f;
            rig.local_to_model(local_, model_);
        }
        limit_joints(in);
        push_arms(in, dt);
        if (in.rigid_twist) {
            rig.apply_rigid_twist(model_);
        } else {
            rig.apply_twist(model_);
        }
        rig.palette(model_, palette_);
        first_ = false;
        return;
    }
    sample_state(dt, in); // also builds model_ (scalar local_to_model or ozz LocalToModelJob)
    limit_joints(in);
    stats_.lean_yaw = 0.0f;
    if (in.lod.warping && state_ == LocoState::Walk) {
        const OrientationWarp ow = orientation_warp(wrap_pi(in.travel_yaw - in.facing_yaw),
                                                    static_cast<u32>(rig.spine().size()));
        if (ow.pelvis_yaw != 0.0f) {
            stats_.lean_yaw = ow.pelvis_yaw;
            rotate_model(rig.pelvis(), glm::angleAxis(ow.pelvis_yaw, kUp));
            for (const u32 s : rig.spine()) rotate_model(s, glm::angleAxis(ow.spine_yaw_each, kUp));
        }
    }
    if (in.lod.foot_ik || (state_ == LocoState::Walk && stats_.stride_scale != 1.0f)) {
        solve_feet(in, root_world, probe, dt);
    }
    push_arms(in, dt);
    if (in.rigid_twist || !in.lod.twist) {
        rig.apply_rigid_twist(model_);
    } else {
        rig.apply_twist(model_);
    }
    rig.palette(model_, palette_);
    first_ = false;
}

Vec3 CharacterAnimator::foot_world(u32 i, const Mat4& root_world) const noexcept {
    const auto feet = asset_->crig.feet();
    if (i >= feet.size()) return Vec3(root_world[3]);
    return Vec3(root_world * model_[feet[i].foot][3]);
}

} // namespace yr::animation
