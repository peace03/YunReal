#include "anim_internal.hpp"

#include <ozz/animation/offline/additive_animation_builder.h>
#include <ozz/animation/offline/animation_builder.h>
#include <ozz/animation/offline/animation_optimizer.h>
#include <ozz/animation/offline/motion_extractor.h>
#include <ozz/animation/offline/raw_animation.h>
#include <ozz/animation/offline/raw_skeleton.h>
#include <ozz/animation/offline/raw_track.h>
#include <ozz/animation/offline/skeleton_builder.h>
#include <ozz/animation/offline/track_builder.h>
#include <ozz/animation/runtime/skeleton_utils.h>

#include <algorithm>
#include <cmath>

namespace yr::anim {

namespace oa = ozz::animation;
namespace oao = ozz::animation::offline;

namespace {

void fill_raw_joint(std::span<const animation::JointDesc> joints,
                    const std::vector<std::vector<i32>>& children,
                    i32 index,
                    oao::RawSkeleton::Joint& out,
                    std::vector<i32>& to_ozz,
                    i32& counter) {
    const animation::JointDesc& j = joints[static_cast<usize>(index)];
    out.name = j.name.c_str();
    out.transform = detail::to_ozz_transform({j.translation, j.rotation, j.scale});
    to_ozz[static_cast<usize>(index)] = counter++;
    const auto& kids = children[static_cast<usize>(index)];
    out.children.resize(kids.size());
    for (usize c = 0; c < kids.size(); ++c) {
        fill_raw_joint(joints, children, kids[c], out.children[c], to_ozz, counter);
    }
}

template <class K>
[[nodiscard]] std::vector<K> clean_keys(std::vector<K> keys, f32 duration) {
    for (auto& k : keys) k.time = std::clamp(k.time, 0.0f, duration);
    std::stable_sort(keys.begin(), keys.end(), [](const K& a, const K& b) { return a.time < b.time; });
    keys.erase(std::unique(keys.begin(), keys.end(), [](const K& a, const K& b) { return a.time == b.time; }),
               keys.end());
    return keys;
}

[[nodiscard]] Result<BuiltNotifyTrack> build_notify_track(const NotifyWindowDesc& desc, f32 duration_sec) {
    if (!(duration_sec > 0.0f) || !std::isfinite(duration_sec)) {
        return make_error(ErrorCode::InvalidArgument, "Notify clip duration must be positive.");
    }
    oao::RawFloatTrack raw;
    raw.name = desc.name.c_str();
    constexpr f32 kMinEdge = 1e-4f;
    constexpr f32 kMaxEdge = 1.0f - 1e-4f;
    constexpr f32 kDefaultPulse = 0.01f;

    const f32 r_start = std::clamp(desc.start_sec / duration_sec, kMinEdge, 1.0f - 2.0f * kMinEdge);
    const f32 raw_end = desc.end_sec > desc.start_sec ? (desc.end_sec / duration_sec) : (r_start + kDefaultPulse);
    const f32 r_end = std::clamp(raw_end, r_start + kMinEdge, kMaxEdge);

    raw.keyframes.push_back({oao::RawTrackInterpolation::kStep, 0.0f, 0.0f});
    raw.keyframes.push_back({oao::RawTrackInterpolation::kStep, r_start, 1.0f});
    raw.keyframes.push_back({oao::RawTrackInterpolation::kStep, r_end, 0.0f});

    oao::TrackBuilder builder;
    auto built = builder(raw);
    if (!built) {
        return make_error(ErrorCode::InvalidArgument, "ozz TrackBuilder rejected notify track.", desc.name);
    }
    BuiltNotifyTrack out;
    out.desc = desc;
    out.bytes = static_cast<u64>(built->size());
    out.track = std::move(built);
    return out;
}

} // namespace

AnimLibrary::AnimLibrary() : impl_(std::make_unique<Impl>()) {}
AnimLibrary::~AnimLibrary() = default;

Result<std::shared_ptr<const AnimLibrary>> AnimLibrary::build_impl(
    std::span<const animation::JointDesc> joints,
    std::span<const Mat4> inverse_bind,
    std::span<const animation::ClipDesc> clips,
    std::span<const NotifyWindowDesc> notifies,
    const AnimBuildOptions& options) {
    const usize n = joints.size();
    if (n == 0 || n > static_cast<usize>(oa::Skeleton::kMaxJoints)) {
        return make_error(ErrorCode::InvalidArgument, "AnimLibrary: joint count must be in [1, 1024].");
    }
    if (!inverse_bind.empty() && inverse_bind.size() != n) {
        return make_error(ErrorCode::InvalidArgument, "AnimLibrary: inverse_bind size mismatch.");
    }

    std::vector<std::vector<i32>> children(n);
    std::vector<i32> roots;
    for (usize j = 0; j < n; ++j) {
        const i32 p = joints[j].parent;
        if (p < -1 || p >= static_cast<i32>(n) || p == static_cast<i32>(j)) {
            return make_error(ErrorCode::InvalidArgument, "AnimLibrary: invalid joint parent.", joints[j].name);
        }
        (p < 0 ? roots : children[static_cast<usize>(p)]).push_back(static_cast<i32>(j));
    }

    auto lib = std::shared_ptr<AnimLibrary>(new AnimLibrary());
    auto& d = *lib->impl_;
    d.options = options;
    d.to_ozz.assign(n, -1);
    d.parents.resize(n);
    d.joint_names.resize(n);
    for (usize j = 0; j < n; ++j) {
        d.parents[j] = joints[j].parent;
        d.joint_names[j] = joints[j].name;
        d.joint_lookup[joints[j].name] = static_cast<i32>(j);
    }

    oao::RawSkeleton raw_skel;
    raw_skel.roots.resize(roots.size());
    i32 counter = 0;
    for (usize r = 0; r < roots.size(); ++r) {
        fill_raw_joint(joints, children, roots[r], raw_skel.roots[r], d.to_ozz, counter);
    }
    if (static_cast<usize>(counter) != n) {
        return make_error(ErrorCode::InvalidArgument, "AnimLibrary: joint hierarchy has a cycle.");
    }

    oao::SkeletonBuilder skel_builder;
    d.skeleton = skel_builder(raw_skel);
    if (!d.skeleton) {
        return make_error(ErrorCode::InvalidArgument, "AnimLibrary: ozz SkeletonBuilder rejected skeleton.");
    }
    d.from_ozz.assign(n, -1);
    for (usize j = 0; j < n; ++j) {
        d.from_ozz[static_cast<usize>(d.to_ozz[j])] = static_cast<i32>(j);
    }
    d.skeleton_bytes = d.skeleton->joint_rest_poses().size_bytes() + d.skeleton->joint_parents().size_bytes();

    // ozz-animation v0.17.0 utility: model-space rest pose directly from skeleton.
    const auto ozz_rest_models = oa::GetRestPoseModelSpace(*d.skeleton);
    d.rest_model.resize(n, Mat4(1.0f));
    for (usize j = 0; j < n; ++j) {
        d.rest_model[j] = detail::to_glm_mat4(ozz_rest_models[static_cast<usize>(d.to_ozz[j])]);
    }
    if (inverse_bind.empty()) {
        d.inverse_bind.assign(n, Mat4(1.0f));
    } else {
        d.inverse_bind.assign(inverse_bind.begin(), inverse_bind.end());
    }

    // Resolve root-motion joint in ozz order.
    i32 rm_ozz_joint = -1;
    if (options.extract_root_motion) {
        if (auto it = d.joint_lookup.find(options.root_motion_joint); it != d.joint_lookup.end()) {
            rm_ozz_joint = d.to_ozz[static_cast<usize>(it->second)];
        } else if (!roots.empty()) {
            rm_ozz_joint = d.to_ozz[static_cast<usize>(roots.front())];
        }
    }

    oao::TrackBuilder track_builder;
    for (const animation::ClipDesc& clip : clips) {
        if (!(clip.duration_sec > 0.0f) || !std::isfinite(clip.duration_sec)) {
            return make_error(ErrorCode::InvalidArgument, "AnimLibrary: clip duration must be positive.", clip.name);
        }

        oao::RawAnimation raw;
        raw.duration = clip.duration_sec;
        raw.name = clip.name.c_str();
        raw.tracks.resize(n);
        for (usize j = 0; j < n; ++j) {
            const animation::JointDesc& b = joints[j];
            auto& track = raw.tracks[static_cast<usize>(d.to_ozz[j])];
            static const animation::JointTrack kEmpty{};
            const animation::JointTrack& src = j < clip.tracks.size() ? clip.tracks[j] : kEmpty;
            for (const auto& k : clean_keys(src.translations, clip.duration_sec)) {
                track.translations.push_back({k.time, {k.value.x, k.value.y, k.value.z}});
            }
            for (const auto& k : clean_keys(src.rotations, clip.duration_sec)) {
                const Quat q = detail::normalize_quat_safe(k.value);
                track.rotations.push_back({k.time, {q.x, q.y, q.z, q.w}});
            }
            for (const auto& k : clean_keys(src.scales, clip.duration_sec)) {
                track.scales.push_back({k.time, {k.value.x, k.value.y, k.value.z}});
            }
            const auto rest = detail::to_ozz_transform({b.translation, b.rotation, b.scale});
            if (track.translations.empty()) track.translations.push_back({0.0f, rest.translation});
            if (track.rotations.empty()) track.rotations.push_back({0.0f, rest.rotation});
            if (track.scales.empty()) track.scales.push_back({0.0f, rest.scale});
        }

        BuiltClip bc;
        bc.info.name = clip.name;
        bc.info.duration_sec = clip.duration_sec;
        bc.info.iframe_interval_sec = (std::max)(options.iframe_interval_sec, 0.0f);

        // Root motion extraction via ozz::animation::offline::MotionExtractor.
        if (options.extract_root_motion && rm_ozz_joint >= 0) {
            oao::MotionExtractor extractor;
            extractor.root_joint = rm_ozz_joint;
            extractor.position_settings = {
                options.extract_pos_xz,
                options.extract_pos_y,
                options.extract_pos_xz,
                oao::MotionExtractor::Reference::kAnimation,
                true,
                options.loop_root_motion,
            };
            extractor.rotation_settings = {
                false,
                options.extract_rot_y,
                false,
                oao::MotionExtractor::Reference::kAnimation,
                true,
                options.loop_root_motion,
            };
            oao::RawFloat3Track raw_pos;
            oao::RawQuaternionTrack raw_rot;
            oao::RawAnimation baked;
            if (extractor(raw, *d.skeleton, &raw_pos, &raw_rot, &baked)) {
                raw = std::move(baked);
                bc.motion_pos = track_builder(raw_pos);
                bc.motion_rot = track_builder(raw_rot);
                if (bc.motion_pos && bc.motion_rot) {
                    bc.info.has_root_motion = true;
                    bc.info.motion_track_bytes = static_cast<u64>(bc.motion_pos->size() + bc.motion_rot->size());
                }
            }
        }

        if (options.optimize) {
            oao::AnimationOptimizer optimizer;
            optimizer.setting = {options.tolerance_m, options.distance_m};
            oao::RawAnimation reduced;
            if (!optimizer(raw, *d.skeleton, &reduced)) {
                return make_error(ErrorCode::InvalidArgument, "AnimLibrary: AnimationOptimizer failed.", clip.name);
            }
            raw = std::move(reduced);
        }

        // Build runtime animation with iframe seek keys.
        oao::AnimationBuilder builder;
        builder.iframe_interval = (std::max)(options.iframe_interval_sec, 0.0f);
        bc.animation = builder(raw);
        if (!bc.animation) {
            return make_error(ErrorCode::InvalidArgument, "AnimLibrary: AnimationBuilder rejected clip.", clip.name);
        }
        bc.info.ozz_bytes = static_cast<u64>(bc.animation->size());

        // Optional additive clip build via AdditiveAnimationBuilder.
        const bool want_additive =
            std::ranges::find(options.additive_clips, clip.name) != options.additive_clips.end();
        if (want_additive) {
            oao::AdditiveAnimationBuilder add_builder;
            oao::RawAnimation raw_add;
            if (add_builder(raw, &raw_add)) {
                bc.additive_animation = builder(raw_add);
                if (bc.additive_animation) {
                    bc.info.has_additive = true;
                    bc.info.ozz_bytes += static_cast<u64>(bc.additive_animation->size());
                }
            }
        }

        // Build ozz FloatTrack notify tracks attached to this clip.
        for (const NotifyWindowDesc& nw : notifies) {
            if (nw.clip != clip.name) continue;
            auto built_n = build_notify_track(nw, clip.duration_sec);
            if (!built_n) return std::unexpected(built_n.error());
            bc.info.notify_track_bytes += built_n->bytes;
            bc.notifies.push_back(std::move(*built_n));
        }

        d.clip_lookup[clip.name] = static_cast<i32>(d.clips.size());
        d.clip_infos.push_back(bc.info);
        d.clips.push_back(std::move(bc));
    }

    return std::shared_ptr<const AnimLibrary>(std::move(lib));
}

Result<std::shared_ptr<const AnimLibrary>> AnimLibrary::create(const animation::CharacterRig& rig,
                                                               std::span<const animation::ClipDesc> clips,
                                                               std::span<const NotifyWindowDesc> notifies,
                                                               const AnimBuildOptions& options) {
    return build_impl(rig.joints(), rig.inverse_bind(), clips, notifies, options);
}

Result<std::shared_ptr<const AnimLibrary>> AnimLibrary::create(const animation::SkeletonDesc& skeleton,
                                                               std::span<const animation::ClipDesc> clips,
                                                               std::span<const NotifyWindowDesc> notifies,
                                                               const AnimBuildOptions& options) {
    return build_impl(skeleton.joints, skeleton.inverse_bind, clips, notifies, options);
}

u32 AnimLibrary::joint_count() const noexcept { return static_cast<u32>(impl_->skeleton->num_joints()); }
u32 AnimLibrary::soa_count() const noexcept { return static_cast<u32>(impl_->skeleton->num_soa_joints()); }
u32 AnimLibrary::clip_count() const noexcept { return static_cast<u32>(impl_->clips.size()); }

i32 AnimLibrary::find_joint(std::string_view name) const noexcept {
    const auto it = impl_->joint_lookup.find(std::string(name));
    return it == impl_->joint_lookup.end() ? -1 : it->second;
}

i32 AnimLibrary::find_clip(std::string_view name) const noexcept {
    const auto it = impl_->clip_lookup.find(std::string(name));
    return it == impl_->clip_lookup.end() ? -1 : it->second;
}

std::span<const AnimClipInfo> AnimLibrary::clip_infos() const noexcept { return impl_->clip_infos; }
std::span<const Mat4> AnimLibrary::rest_model_matrices() const noexcept { return impl_->rest_model; }
std::span<const Mat4> AnimLibrary::inverse_bind_matrices() const noexcept { return impl_->inverse_bind; }
std::span<const i32> AnimLibrary::parent_indices() const noexcept { return impl_->parents; }
const AnimBuildOptions& AnimLibrary::options() const noexcept { return impl_->options; }

u64 AnimLibrary::total_bytes() const noexcept {
    u64 sum = impl_->skeleton_bytes;
    for (const AnimClipInfo& ci : impl_->clip_infos) {
        sum += ci.ozz_bytes + ci.motion_track_bytes + ci.notify_track_bytes;
    }
    return sum;
}

u32 AnimLibrary::notify_track_count(u32 clip_index) const noexcept {
    return clip_index < impl_->clips.size() ? static_cast<u32>(impl_->clips[clip_index].notifies.size()) : 0u;
}

} // namespace yr::anim
