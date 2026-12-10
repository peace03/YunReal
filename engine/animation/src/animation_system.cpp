#include "yunreal/animation/animation_system.hpp"

#include <ozz/animation/offline/animation_builder.h>
#include <ozz/animation/offline/raw_animation.h>
#include <ozz/animation/offline/raw_skeleton.h>
#include <ozz/animation/offline/skeleton_builder.h>
#include <ozz/animation/runtime/animation.h>
#include <ozz/animation/runtime/blending_job.h>
#include <ozz/animation/runtime/local_to_model_job.h>
#include <ozz/animation/runtime/sampling_job.h>
#include <ozz/animation/runtime/skeleton.h>
#include <ozz/base/containers/vector.h>
#include <ozz/base/maths/simd_math.h>
#include <ozz/base/maths/soa_transform.h>
#include <ozz/base/memory/unique_ptr.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <charconv>
#include <functional>

namespace yr::animation {

namespace {

constexpr u32 kHandleGeneration = 1;

struct SkeletonData {
    ozz::unique_ptr<ozz::animation::Skeleton> skeleton;
    std::vector<i32> ozz_index; // desc joint index -> ozz (depth-first) joint index
    std::vector<JointDesc> joints;
    std::vector<Mat4> inverse_bind;
};

struct ClipData {
    u32 skeleton_index = 0;
    std::string name;
    ozz::unique_ptr<ozz::animation::Animation> animation;
};

[[nodiscard]] bool finite3(const Vec3& v) noexcept {
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

[[nodiscard]] Mat4 to_glm(const ozz::math::Float4x4& m) noexcept {
    Mat4 out(1.0f);
    for (int c = 0; c < 4; ++c) {
        ozz::math::StorePtrU(m.cols[c], &out[c][0]);
    }
    return out;
}

[[nodiscard]] Quat normalized_or_identity(const Quat& q) noexcept {
    const f32 len = std::sqrt(q.w * q.w + q.x * q.x + q.y * q.y + q.z * q.z);
    if (!std::isfinite(len) || len < 1e-6f) {
        return Quat{1.0f, 0.0f, 0.0f, 0.0f};
    }
    return Quat{q.w / len, q.x / len, q.y / len, q.z / len};
}

[[nodiscard]] ozz::math::Transform to_ozz(const JointDesc& j) noexcept {
    const Quat q = normalized_or_identity(j.rotation);
    ozz::math::Transform t;
    t.translation = {j.translation.x, j.translation.y, j.translation.z};
    t.rotation = {q.x, q.y, q.z, q.w};
    t.scale = {j.scale.x, j.scale.y, j.scale.z};
    return t;
}

void fill_joint(const std::vector<JointDesc>& joints,
                const std::vector<std::vector<i32>>& children,
                i32 index,
                ozz::animation::offline::RawSkeleton::Joint& out,
                std::vector<i32>& order,
                i32& counter) {
    out.name = joints[static_cast<usize>(index)].name.c_str();
    out.transform = to_ozz(joints[static_cast<usize>(index)]);
    order[static_cast<usize>(index)] = counter++;
    out.children.resize(children[static_cast<usize>(index)].size());
    for (usize c = 0; c < out.children.size(); ++c) {
        fill_joint(joints, children, children[static_cast<usize>(index)][c], out.children[c], order, counter);
    }
}

} // namespace

struct AnimationSystem::Impl {
    std::vector<SkeletonData> skeletons;
    std::vector<ClipData> clips;

    [[nodiscard]] Result<SkeletonHandle> build(const std::vector<JointDesc>& joints,
                                               const std::vector<Mat4>& inverse_bind) {
        const usize n = joints.size();
        if (n == 0 || n > static_cast<usize>(ozz::animation::Skeleton::kMaxJoints)) {
            return make_error(ErrorCode::InvalidArgument, "Skeleton joint count must be in [1, 1024].");
        }
        if (!inverse_bind.empty() && inverse_bind.size() != n) {
            return make_error(ErrorCode::InvalidArgument,
                              "inverse_bind must be empty or have one matrix per joint.");
        }
        std::vector<std::vector<i32>> children(n);
        std::vector<i32> roots;
        for (usize i = 0; i < n; ++i) {
            const i32 p = joints[i].parent;
            if (p < -1 || p >= static_cast<i32>(n) || p == static_cast<i32>(i)) {
                return make_error(ErrorCode::InvalidArgument, "Invalid joint parent index.", joints[i].name);
            }
            if (!finite3(joints[i].translation) || !finite3(joints[i].scale)) {
                return make_error(ErrorCode::InvalidArgument, "Joint transform is not finite.", joints[i].name);
            }
            (p < 0 ? roots : children[static_cast<usize>(p)]).push_back(static_cast<i32>(i));
        }

        ozz::animation::offline::RawSkeleton raw;
        raw.roots.resize(roots.size());
        std::vector<i32> order(n, -1);
        i32 counter = 0;
        for (usize r = 0; r < roots.size(); ++r) {
            fill_joint(joints, children, roots[r], raw.roots[r], order, counter);
        }
        if (static_cast<usize>(counter) != n) { // unreachable joints form a parent cycle
            return make_error(ErrorCode::InvalidArgument, "Skeleton hierarchy contains a cycle.");
        }

        ozz::animation::offline::SkeletonBuilder builder;
        auto skeleton = builder(raw);
        if (!skeleton) {
            return make_error(ErrorCode::InvalidArgument, "ozz SkeletonBuilder rejected the skeleton.");
        }
        SkeletonData data{std::move(skeleton), std::move(order), joints, inverse_bind};
        if (data.inverse_bind.empty()) {
            data.inverse_bind.assign(n, Mat4(1.0f));
        }
        skeletons.push_back(std::move(data));
        return SkeletonHandle{static_cast<u32>(skeletons.size() - 1), kHandleGeneration};
    }

    [[nodiscard]] const SkeletonData* find(SkeletonHandle h) const noexcept {
        return (h.is_valid() && h.generation == kHandleGeneration && h.index < skeletons.size())
                   ? &skeletons[h.index]
                   : nullptr;
    }
    [[nodiscard]] const ClipData* find(ClipHandle h) const noexcept {
        return (h.is_valid() && h.generation == kHandleGeneration && h.index < clips.size()) ? &clips[h.index]
                                                                                              : nullptr;
    }
};

AnimationSystem::AnimationSystem() : impl_(std::make_unique<Impl>()) {}
AnimationSystem::~AnimationSystem() = default;
AnimationSystem::AnimationSystem(AnimationSystem&&) noexcept = default;
AnimationSystem& AnimationSystem::operator=(AnimationSystem&&) noexcept = default;

Result<SkeletonHandle> AnimationSystem::build_skeleton(const SkeletonDesc& desc) {
    return impl_->build(desc.joints, desc.inverse_bind);
}

Result<SkeletonHandle> AnimationSystem::build_skeleton_from_gltf(const GltfSkinDesc& skin) {
    return impl_->build(skin.joints, skin.inverse_bind_matrices);
}

Result<ClipHandle> AnimationSystem::build_clip(SkeletonHandle skeleton, const ClipDesc& desc) {
    const SkeletonData* sk = impl_->find(skeleton);
    if (!sk) {
        return make_error(ErrorCode::InvalidArgument, "Invalid skeleton handle.");
    }
    if (!(desc.duration_sec > 0.0f) || !std::isfinite(desc.duration_sec)) {
        return make_error(ErrorCode::InvalidArgument, "Clip duration must be positive and finite.");
    }
    if (desc.tracks.size() > sk->joints.size()) {
        return make_error(ErrorCode::InvalidArgument, "Clip has more tracks than skeleton joints.");
    }

    // stable_sort 비교자 UB 방지: 모든 키프레임의 time/값을 정렬 이전에 검증한다.
    const auto valid_time = [](f32 t) { return std::isfinite(t); };
    for (const JointTrack& tr : desc.tracks) {
        for (const auto& k : tr.translations) {
            if (!valid_time(k.time) || !finite3(k.value)) {
                return make_error(ErrorCode::InvalidArgument, "Non-finite translation keyframe.");
            }
        }
        for (const auto& k : tr.scales) {
            if (!valid_time(k.time) || !finite3(k.value)) {
                return make_error(ErrorCode::InvalidArgument, "Non-finite scale keyframe.");
            }
        }
        for (const auto& k : tr.rotations) {
            const f32 l2 = k.value.w * k.value.w + k.value.x * k.value.x + k.value.y * k.value.y +
                           k.value.z * k.value.z;
            if (!valid_time(k.time) || !std::isfinite(l2) || !(l2 > 1e-12f)) {
                return make_error(ErrorCode::InvalidArgument, "Non-finite or zero-length rotation keyframe.");
            }
        }
    }

    const f32 duration = desc.duration_sec;
    const auto clamp_time = [duration](f32 t) { return std::clamp(t, 0.0f, duration); };
    // Sorts by time and drops keys whose (clamped) time is not strictly increasing.
    const auto prepare = [&](auto keys) {
        for (auto& k : keys) {
            k.time = clamp_time(k.time);
        }
        std::stable_sort(keys.begin(), keys.end(), [](const auto& a, const auto& b) { return a.time < b.time; });
        keys.erase(std::unique(keys.begin(), keys.end(),
                               [](const auto& a, const auto& b) { return a.time == b.time; }),
                   keys.end());
        return keys;
    };

    ozz::animation::offline::RawAnimation raw;
    raw.duration = duration;
    raw.name = desc.name.c_str();
    raw.tracks.resize(sk->joints.size());
    for (usize j = 0; j < sk->joints.size(); ++j) {
        const JointDesc& joint = sk->joints[j];
        auto& out = raw.tracks[static_cast<usize>(sk->ozz_index[j])];
        JointTrack empty;
        const JointTrack& src = j < desc.tracks.size() ? desc.tracks[j] : empty;

        for (const auto& k : prepare(src.translations)) {
            if (!finite3(k.value)) {
                return make_error(ErrorCode::InvalidArgument, "Non-finite translation keyframe.");
            }
            out.translations.push_back({k.time, {k.value.x, k.value.y, k.value.z}});
        }
        for (const auto& k : prepare(src.rotations)) {
            const Quat q = normalized_or_identity(k.value);
            out.rotations.push_back({k.time, {q.x, q.y, q.z, q.w}});
        }
        for (const auto& k : prepare(src.scales)) {
            if (!finite3(k.value)) {
                return make_error(ErrorCode::InvalidArgument, "Non-finite scale keyframe.");
            }
            out.scales.push_back({k.time, {k.value.x, k.value.y, k.value.z}});
        }
        // Empty channels fall back to the bind pose.
        const auto bind = to_ozz(joint);
        if (out.translations.empty()) out.translations.push_back({0.0f, bind.translation});
        if (out.rotations.empty()) out.rotations.push_back({0.0f, bind.rotation});
        if (out.scales.empty()) out.scales.push_back({0.0f, bind.scale});
    }

    ozz::animation::offline::AnimationBuilder builder;
    auto animation = builder(raw);
    if (!animation) {
        return make_error(ErrorCode::InvalidArgument, "ozz AnimationBuilder rejected the clip.", desc.name);
    }
    impl_->clips.push_back({skeleton.index, desc.name, std::move(animation)});
    return ClipHandle{static_cast<u32>(impl_->clips.size() - 1), kHandleGeneration};
}

Result<std::vector<Mat4>> AnimationSystem::evaluate(SkeletonHandle skeleton,
                                                    std::span<const BlendLayer> layers) const {
    const SkeletonData* sk = impl_->find(skeleton);
    if (!sk) {
        return make_error(ErrorCode::InvalidArgument, "Invalid skeleton handle.");
    }
    const ozz::animation::Skeleton& ozz_skel = *sk->skeleton;
    const int num_joints = ozz_skel.num_joints();
    const usize soa_count = static_cast<usize>(ozz_skel.num_soa_joints());

    std::vector<std::vector<ozz::math::SoaTransform>> sampled;
    std::vector<f32> weights;
    // 가중치가 0인 레이어도 포함해 모든 레이어의 클립 소속과 값 유한성을 먼저 검증한다.
    for (const BlendLayer& layer : layers) {
        if (!std::isfinite(layer.weight) || !std::isfinite(layer.time_sec)) {
            return make_error(ErrorCode::InvalidArgument, "Blend layer weight/time must be finite.");
        }
        const ClipData* clip = impl_->find(layer.clip);
        if (!clip || clip->skeleton_index != skeleton.index) {
            return make_error(ErrorCode::InvalidArgument, "Blend layer clip is invalid for this skeleton.");
        }
    }
    for (const BlendLayer& layer : layers) {
        if (!(layer.weight > 0.0f)) {
            continue;
        }
        const ClipData* clip = impl_->find(layer.clip);
        const f32 duration = clip->animation->duration();
        ozz::animation::SamplingJob::Context context(num_joints);
        sampled.emplace_back(soa_count);
        ozz::animation::SamplingJob job;
        job.animation = clip->animation.get();
        job.context = &context;
        job.ratio = std::clamp(layer.time_sec / duration, 0.0f, 1.0f);
        job.output = ozz::make_span(sampled.back());
        if (!job.Run()) {
            return make_error(ErrorCode::InvalidArgument, "ozz SamplingJob failed.");
        }
        weights.push_back(layer.weight);
    }

    std::vector<ozz::math::SoaTransform> local(soa_count);
    if (sampled.size() == 1) {
        local = std::move(sampled.front());
    } else {
        std::vector<ozz::animation::BlendingJob::Layer> blend_layers(sampled.size());
        for (usize i = 0; i < sampled.size(); ++i) {
            blend_layers[i].weight = weights[i];
            blend_layers[i].transform = ozz::make_span(sampled[i]);
        }
        ozz::animation::BlendingJob blend;
        blend.layers = ozz::make_span(blend_layers);
        blend.rest_pose = ozz_skel.joint_rest_poses();
        blend.output = ozz::make_span(local);
        if (!blend.Run()) { // also covers zero valid layers: output is the rest pose
            return make_error(ErrorCode::InvalidArgument, "ozz BlendingJob failed.");
        }
    }

    std::vector<ozz::math::Float4x4> models(static_cast<usize>(num_joints) + 3u);
    ozz::animation::LocalToModelJob l2m;
    l2m.skeleton = &ozz_skel;
    l2m.input = ozz::make_span(local);
    l2m.output = ozz::make_span(models);
    if (!l2m.Run()) {
        return make_error(ErrorCode::InvalidArgument, "ozz LocalToModelJob failed.");
    }

    std::vector<Mat4> palette(sk->joints.size());
    for (usize i = 0; i < palette.size(); ++i) {
        palette[i] = to_glm(models[static_cast<usize>(sk->ozz_index[i])]) * sk->inverse_bind[i];
    }
    return palette;
}

Result<PoseSample> AnimationSystem::sample_pose(SkeletonHandle skeleton, ClipHandle clip_handle,
                                               f32 time_sec) const {
    const SkeletonData* sk = impl_->find(skeleton);
    const ClipData* clip = impl_->find(clip_handle);
    if (!sk || !clip || clip->skeleton_index != skeleton.index) {
        return make_error(ErrorCode::InvalidArgument, "Invalid skeleton or clip handle for sample_pose.");
    }
    if (!std::isfinite(time_sec)) {
        return make_error(ErrorCode::InvalidArgument, "sample_pose time must be finite.");
    }
    const ozz::animation::Skeleton& ozz_skel = *sk->skeleton;
    const int num_joints = ozz_skel.num_joints();
    std::vector<ozz::math::SoaTransform> local(static_cast<usize>(ozz_skel.num_soa_joints()));
    ozz::animation::SamplingJob::Context context(num_joints);
    ozz::animation::SamplingJob job;
    job.animation = clip->animation.get();
    job.context = &context;
    job.ratio = std::clamp(time_sec / clip->animation->duration(), 0.0f, 1.0f);
    job.output = ozz::make_span(local);
    if (!job.Run()) {
        return make_error(ErrorCode::InvalidArgument, "ozz SamplingJob failed.");
    }
    std::vector<ozz::math::Float4x4> models(static_cast<usize>(num_joints) + 3u);
    ozz::animation::LocalToModelJob l2m;
    l2m.skeleton = &ozz_skel;
    l2m.input = ozz::make_span(local);
    l2m.output = ozz::make_span(models);
    if (!l2m.Run()) {
        return make_error(ErrorCode::InvalidArgument, "ozz LocalToModelJob failed.");
    }
    PoseSample out;
    out.local.resize(sk->joints.size());
    out.model.resize(sk->joints.size());
    for (usize i = 0; i < sk->joints.size(); ++i) {
        const usize oz = static_cast<usize>(sk->ozz_index[i]);
        const ozz::math::SoaTransform& soa = local[oz / 4u];
        const usize lane = oz % 4u;
        const ozz::math::SimdFloat4* parts[10] = {&soa.translation.x, &soa.translation.y, &soa.translation.z,
                                                   &soa.rotation.x,    &soa.rotation.y,    &soa.rotation.z,
                                                   &soa.rotation.w,    &soa.scale.x,       &soa.scale.y,
                                                   &soa.scale.z};
        f32 c[10];
        for (int k = 0; k < 10; ++k) {
            f32 lanes[4];
            ozz::math::StorePtrU(*parts[k], lanes); // the 4 joints of this SoA block
            c[k] = lanes[lane];
        }
        out.local[i] = {.translation = {c[0], c[1], c[2]},
                        .rotation = Quat{c[6], c[3], c[4], c[5]},
                        .scale = {c[7], c[8], c[9]}};
        out.model[i] = to_glm(models[oz]);
    }
    return out;
}

Result<void> AnimationSystem::sync_from_ecs(ecs::World& world, f32 dt) {
    if (!(dt >= 0.0f) || !std::isfinite(dt)) {
        return make_error(ErrorCode::InvalidArgument, "dt must be finite and non-negative.");
    }
    world.raw().each([&](ecs::AnimationPlayer& player) {
        if (!player.playing || !std::isfinite(player.speed) || !std::isfinite(player.time_sec)) {
            return;
        }
        f32 t = player.time_sec + dt * player.speed;
        if (!std::isfinite(t)) {
            return;
        }
        // player.skeleton이 비어 있지 않으면 스켈레톤 인덱스(십진 문자열)로 해석해 해당 소속 클립만 매칭한다.
        // (SkeletonDesc에 이름 필드가 없어 이름 매칭은 불가 — 비숫자 문자열은 전체 검색으로 폴백)
        i64 want_skeleton = -1;
        if (!player.skeleton.empty()) {
            const char* b = player.skeleton.data();
            const char* e = b + player.skeleton.size();
            u32 idx = 0;
            if (const auto r = std::from_chars(b, e, idx); r.ec == std::errc{} && r.ptr == e) {
                want_skeleton = idx;
            }
        }
        f32 duration = 0.0f;
        for (const ClipData& clip : impl_->clips) {
            if (clip.name == player.clip && (want_skeleton < 0 || clip.skeleton_index == want_skeleton)) {
                duration = clip.animation->duration();
                break;
            }
        }
        if (duration <= 0.0f) {
            return; // 클립을 찾지 못하면 시간을 무한 증가시키지 않고 그대로 둔다.
        }
        if (duration > 0.0f) {
            if (player.looping) {
                t = std::fmod(t, duration);
                if (t < 0.0f) t += duration;
            } else {
                t = std::clamp(t, 0.0f, duration);
            }
        } else if (!player.looping) {
            t = (std::max)(t, 0.0f);
        }
        player.time_sec = t;
    });
    return {};
}

} // namespace yr::animation
