#include "yunreal/animation/ozz_pose.hpp"

#include <ozz/animation/offline/animation_builder.h>
#include <ozz/animation/offline/animation_optimizer.h>
#include <ozz/animation/offline/raw_animation.h>
#include <ozz/animation/offline/raw_skeleton.h>
#include <ozz/animation/offline/skeleton_builder.h>
#include <ozz/animation/runtime/animation.h>
#include <ozz/animation/runtime/blending_job.h>
#include <ozz/animation/runtime/local_to_model_job.h>
#include <ozz/animation/runtime/sampling_job.h>
#include <ozz/animation/runtime/skeleton.h>
#include <ozz/base/maths/simd_math.h>
#include <ozz/base/maths/soa_transform.h>
#include <ozz/base/maths/transform.h>
#include <ozz/base/memory/unique_ptr.h>

#include <algorithm>
#include <array>
#include <cmath>

namespace yr::animation {

namespace om = ozz::math;
namespace oa = ozz::animation;

struct OzzCharacterAnimations::Impl {
    ozz::unique_ptr<oa::Skeleton> skeleton;
    std::vector<i32> to_ozz;   ///< rig joint -> ozz joint
    std::vector<i32> from_ozz; ///< ozz joint -> rig joint
    std::vector<ozz::unique_ptr<oa::Animation>> clips;
    std::vector<OzzClipStats> stats;
    OzzPoseOptions options;
};

namespace {

[[nodiscard]] om::Transform to_ozz(const JointPose& p) noexcept {
    om::Transform t;
    t.translation = {p.translation.x, p.translation.y, p.translation.z};
    const Quat q = glm::normalize(p.rotation);
    t.rotation = {q.x, q.y, q.z, q.w};
    t.scale = {p.scale.x, p.scale.y, p.scale.z};
    return t;
}

void fill_joint(std::span<const JointDesc> joints, const std::vector<std::vector<i32>>& children, i32 index,
                oa::offline::RawSkeleton::Joint& out, std::vector<i32>& order, i32& counter) {
    const JointDesc& j = joints[static_cast<usize>(index)];
    out.name = j.name.c_str();
    out.transform = to_ozz({j.translation, j.rotation, j.scale});
    order[static_cast<usize>(index)] = counter++;
    const auto& kids = children[static_cast<usize>(index)];
    out.children.resize(kids.size());
    for (usize c = 0; c < kids.size(); ++c) fill_joint(joints, children, kids[c], out.children[c], order, counter);
}

/// Clamps key times to the clip, sorts them and drops repeated times (the ozz builder rejects them).
template <class K>
[[nodiscard]] std::vector<K> prepare_keys(std::vector<K> keys, f32 duration) {
    for (auto& k : keys) k.time = std::clamp(k.time, 0.0f, duration);
    std::stable_sort(keys.begin(), keys.end(), [](const K& a, const K& b) { return a.time < b.time; });
    keys.erase(std::unique(keys.begin(), keys.end(), [](const K& a, const K& b) { return a.time == b.time; }), keys.end());
    return keys;
}

} // namespace

OzzMask make_subtree_mask(const CharacterRig& rig, std::string_view joint,
                          std::span<const std::pair<std::string, f32>> ramp) {
    OzzMask m;
    const u32 n = rig.joint_count();
    m.weights.assign(n, 0.0f);
    const i32 top = rig.find(joint);
    if (top >= 0) {
        const auto parents = rig.parents();
        for (u32 j = 0; j < n; ++j) {
            i32 p = static_cast<i32>(j);
            while (p >= 0 && p != top) p = parents[static_cast<usize>(p)];
            if (p == top) m.weights[j] = 1.0f;
        }
    }
    for (const auto& [name, w] : ramp) {
        const i32 j = rig.find(name);
        if (j >= 0) m.weights[static_cast<usize>(j)] = std::clamp(w, 0.0f, 1.0f);
    }
    return m;
}

OzzCharacterAnimations::OzzCharacterAnimations() : impl_(std::make_unique<Impl>()) {}
OzzCharacterAnimations::~OzzCharacterAnimations() = default;

Result<std::shared_ptr<const OzzCharacterAnimations>> OzzCharacterAnimations::create(
    const CharacterRig& rig, std::span<const ClipDesc> clips, const OzzPoseOptions& options) {
    const auto joints = rig.joints();
    const usize n = joints.size();
    if (n == 0 || n > static_cast<usize>(oa::Skeleton::kMaxJoints)) {
        return make_error(ErrorCode::InvalidArgument, "ozz pose: joint count must be in [1, 1024].");
    }
    std::shared_ptr<OzzCharacterAnimations> out(new OzzCharacterAnimations());
    Impl& d = *out->impl_;
    d.options = options;
    std::vector<std::vector<i32>> children(n);
    std::vector<i32> roots;
    for (usize j = 0; j < n; ++j) {
        const i32 p = joints[j].parent;
        (p < 0 ? roots : children[static_cast<usize>(p)]).push_back(static_cast<i32>(j));
    }
    oa::offline::RawSkeleton raw;
    raw.roots.resize(roots.size());
    d.to_ozz.assign(n, -1);
    i32 counter = 0;
    for (usize r = 0; r < roots.size(); ++r) fill_joint(joints, children, roots[r], raw.roots[r], d.to_ozz, counter);
    if (static_cast<usize>(counter) != n) return make_error(ErrorCode::InvalidArgument, "ozz pose: joint hierarchy has a cycle.");
    oa::offline::SkeletonBuilder skeleton_builder;
    d.skeleton = skeleton_builder(raw);
    if (!d.skeleton) return make_error(ErrorCode::InvalidArgument, "ozz pose: SkeletonBuilder rejected the rig.");
    d.from_ozz.assign(n, -1);
    for (usize j = 0; j < n; ++j) d.from_ozz[static_cast<usize>(d.to_ozz[j])] = static_cast<i32>(j);

    for (const ClipDesc& clip : clips) {
        if (!(clip.duration_sec > 0.0f) || !std::isfinite(clip.duration_sec)) {
            return make_error(ErrorCode::InvalidArgument, "ozz pose: clip duration must be positive.", clip.name);
        }
        OzzClipStats st;
        st.name = clip.name;
        oa::offline::RawAnimation anim;
        anim.duration = clip.duration_sec;
        anim.name = clip.name.c_str();
        anim.tracks.resize(n);
        for (usize j = 0; j < n; ++j) {
            const JointDesc& b = joints[j];
            auto& track = anim.tracks[static_cast<usize>(d.to_ozz[j])];
            static const JointTrack kEmpty{};
            const JointTrack& src = j < clip.tracks.size() ? clip.tracks[j] : kEmpty;
            st.source_keys += src.translations.size() + src.rotations.size() + src.scales.size();
            st.source_bytes += 16u * (src.translations.size() + src.scales.size()) + 20u * src.rotations.size();
            for (const auto& k : prepare_keys(src.translations, clip.duration_sec)) {
                track.translations.push_back({k.time, {k.value.x, k.value.y, k.value.z}});
            }
            for (const auto& k : prepare_keys(src.rotations, clip.duration_sec)) {
                const Quat q = glm::normalize(k.value);
                track.rotations.push_back({k.time, {q.x, q.y, q.z, q.w}});
            }
            for (const auto& k : prepare_keys(src.scales, clip.duration_sec)) {
                track.scales.push_back({k.time, {k.value.x, k.value.y, k.value.z}});
            }
            const om::Transform rest = to_ozz({b.translation, b.rotation, b.scale});
            if (track.translations.empty()) track.translations.push_back({0.0f, rest.translation});
            if (track.rotations.empty()) track.rotations.push_back({0.0f, rest.rotation});
            if (track.scales.empty()) track.scales.push_back({0.0f, rest.scale});
        }
        if (options.optimize) {
            oa::offline::AnimationOptimizer optimizer;
            optimizer.setting = {options.tolerance_m, options.distance_m};
            oa::offline::RawAnimation reduced;
            if (!optimizer(anim, *d.skeleton, &reduced)) {
                return make_error(ErrorCode::InvalidArgument, "ozz pose: AnimationOptimizer failed.", clip.name);
            }
            anim = std::move(reduced);
        }
        for (const auto& t : anim.tracks) st.built_keys += t.translations.size() + t.rotations.size() + t.scales.size();
        oa::offline::AnimationBuilder builder;
        auto built = builder(anim);
        if (!built) return make_error(ErrorCode::InvalidArgument, "ozz pose: AnimationBuilder rejected the clip.", clip.name);
        st.ozz_bytes = built->size();
        d.clips.push_back(std::move(built));
        d.stats.push_back(std::move(st));
    }
    return std::shared_ptr<const OzzCharacterAnimations>(std::move(out));
}

u32 OzzCharacterAnimations::joint_count() const noexcept { return static_cast<u32>(impl_->skeleton->num_joints()); }
u32 OzzCharacterAnimations::soa_count() const noexcept { return static_cast<u32>(impl_->skeleton->num_soa_joints()); }
u32 OzzCharacterAnimations::clip_count() const noexcept { return static_cast<u32>(impl_->clips.size()); }
f32 OzzCharacterAnimations::clip_duration(u32 clip) const noexcept {
    return clip < impl_->clips.size() ? impl_->clips[clip]->duration() : 0.0f;
}
std::span<const OzzClipStats> OzzCharacterAnimations::clip_stats() const noexcept { return impl_->stats; }
const OzzPoseOptions& OzzCharacterAnimations::options() const noexcept { return impl_->options; }
u64 OzzCharacterAnimations::data_bytes() const noexcept {
    u64 b = impl_->skeleton->joint_rest_poses().size_bytes() + impl_->skeleton->joint_parents().size_bytes();
    for (const auto& c : impl_->clips) b += c->size();
    return b;
}

struct OzzPoseEvaluator::State {
    std::shared_ptr<const OzzCharacterAnimations> data;
    std::array<std::unique_ptr<oa::SamplingJob::Context>, kMaxLayers> contexts;
    std::array<std::vector<om::SoaTransform>, kMaxLayers> sampled;
    std::array<std::vector<om::SimdFloat4>, kMaxLayers> weights;
    std::vector<om::SoaTransform> snapshot, blended;
    std::vector<om::Float4x4> models;

    void to_soa(std::span<const JointPose> local, std::vector<om::SoaTransform>& out) const {
        const auto& d = data->impl();
        const usize n = d.from_ozz.size();
        for (usize s = 0; s < out.size(); ++s) {
            std::array<om::Transform, 4> t{};
            for (usize l = 0; l < 4; ++l) {
                const usize oz = s * 4 + l;
                t[l] = oz < n && static_cast<usize>(d.from_ozz[oz]) < local.size()
                           ? to_ozz(local[static_cast<usize>(d.from_ozz[oz])])
                           : om::Transform::identity();
            }
            auto& o = out[s];
            o.translation = {om::simd_float4::Load(t[0].translation.x, t[1].translation.x, t[2].translation.x, t[3].translation.x),
                             om::simd_float4::Load(t[0].translation.y, t[1].translation.y, t[2].translation.y, t[3].translation.y),
                             om::simd_float4::Load(t[0].translation.z, t[1].translation.z, t[2].translation.z, t[3].translation.z)};
            o.rotation = {om::simd_float4::Load(t[0].rotation.x, t[1].rotation.x, t[2].rotation.x, t[3].rotation.x),
                          om::simd_float4::Load(t[0].rotation.y, t[1].rotation.y, t[2].rotation.y, t[3].rotation.y),
                          om::simd_float4::Load(t[0].rotation.z, t[1].rotation.z, t[2].rotation.z, t[3].rotation.z),
                          om::simd_float4::Load(t[0].rotation.w, t[1].rotation.w, t[2].rotation.w, t[3].rotation.w)};
            o.scale = {om::simd_float4::Load(t[0].scale.x, t[1].scale.x, t[2].scale.x, t[3].scale.x),
                       om::simd_float4::Load(t[0].scale.y, t[1].scale.y, t[2].scale.y, t[3].scale.y),
                       om::simd_float4::Load(t[0].scale.z, t[1].scale.z, t[2].scale.z, t[3].scale.z)};
        }
    }

    void to_aos(std::span<JointPose> out) const {
        const auto& d = data->impl();
        const usize n = d.from_ozz.size();
        for (usize s = 0; s < blended.size(); ++s) {
            const auto& b = blended[s];
            alignas(16) float tx[4], ty[4], tz[4], rx[4], ry[4], rz[4], rw[4], sx[4], sy[4], sz[4];
            om::StorePtr(b.translation.x, tx);
            om::StorePtr(b.translation.y, ty);
            om::StorePtr(b.translation.z, tz);
            om::StorePtr(b.rotation.x, rx);
            om::StorePtr(b.rotation.y, ry);
            om::StorePtr(b.rotation.z, rz);
            om::StorePtr(b.rotation.w, rw);
            om::StorePtr(b.scale.x, sx);
            om::StorePtr(b.scale.y, sy);
            om::StorePtr(b.scale.z, sz);
            for (usize l = 0; l < 4; ++l) {
                const usize oz = s * 4 + l;
                if (oz >= n) break;
                const usize j = static_cast<usize>(d.from_ozz[oz]);
                if (j >= out.size()) continue;
                out[j] = {Vec3(tx[l], ty[l], tz[l]), Quat(rw[l], rx[l], ry[l], rz[l]), Vec3(sx[l], sy[l], sz[l])};
            }
        }
    }

    [[nodiscard]] Result<void> l2m(std::span<Mat4> out_model) {
        const auto& d = data->impl();
        oa::LocalToModelJob job;
        job.skeleton = d.skeleton.get();
        job.input = ozz::make_span(blended);
        job.output = ozz::make_span(models);
        if (!job.Run()) return make_error(ErrorCode::InvalidArgument, "ozz pose: LocalToModelJob failed.");
        const usize n = (std::min)(out_model.size(), d.to_ozz.size());
        for (usize j = 0; j < n; ++j) {
            const om::Float4x4& m = models[static_cast<usize>(d.to_ozz[j])];
            for (int c = 0; c < 4; ++c) om::StorePtrU(m.cols[c], &out_model[j][c][0]);
        }
        return {};
    }
};

OzzPoseEvaluator::OzzPoseEvaluator(std::shared_ptr<const OzzCharacterAnimations> data) : s_(std::make_unique<State>()) {
    s_->data = std::move(data);
    const usize soa = s_->data->soa_count();
    const int joints = static_cast<int>(s_->data->joint_count());
    for (u32 l = 0; l < kMaxLayers; ++l) {
        s_->contexts[l] = std::make_unique<oa::SamplingJob::Context>(joints);
        s_->sampled[l].resize(soa);
        s_->weights[l].resize(soa);
    }
    s_->snapshot.resize(soa);
    s_->blended.resize(soa);
    s_->models.resize(static_cast<usize>(joints));
    const auto rest = s_->data->impl().skeleton->joint_rest_poses();
    std::copy(rest.begin(), rest.end(), s_->snapshot.begin());
}

OzzPoseEvaluator::~OzzPoseEvaluator() = default;
OzzPoseEvaluator::OzzPoseEvaluator(OzzPoseEvaluator&&) noexcept = default;
OzzPoseEvaluator& OzzPoseEvaluator::operator=(OzzPoseEvaluator&&) noexcept = default;

const OzzCharacterAnimations& OzzPoseEvaluator::data() const noexcept { return *s_->data; }

Result<void> OzzPoseEvaluator::evaluate(std::span<const OzzLayer> layers, std::span<JointPose> out_local,
                                        std::span<Mat4> out_model, i32 in_place_root) {
    if (layers.empty() || layers.size() > kMaxLayers) return make_error(ErrorCode::InvalidArgument, "ozz pose: 1..4 layers.");
    const auto& d = s_->data->impl();
    std::array<oa::BlendingJob::Layer, kMaxLayers> blend{};
    for (usize l = 0; l < layers.size(); ++l) {
        const OzzLayer& in = layers[l];
        if (in.clip == kOzzSnapshot) {
            blend[l].transform = ozz::make_span(s_->snapshot);
        } else {
            if (in.clip < 0 || static_cast<usize>(in.clip) >= d.clips.size()) {
                return make_error(ErrorCode::InvalidArgument, "ozz pose: clip index out of range.");
            }
            const oa::Animation& a = *d.clips[static_cast<usize>(in.clip)];
            oa::SamplingJob job;
            job.animation = &a;
            job.context = s_->contexts[l].get();
            job.ratio = std::clamp(in.time_sec / a.duration(), 0.0f, 1.0f);
            job.output = ozz::make_span(s_->sampled[l]);
            if (!job.Run()) return make_error(ErrorCode::InvalidArgument, "ozz pose: SamplingJob failed.");
            blend[l].transform = ozz::make_span(s_->sampled[l]);
        }
        blend[l].weight = in.weight;
        if (in.mask) {
            auto& w = s_->weights[l];
            const usize n = d.from_ozz.size();
            for (usize s = 0; s < w.size(); ++s) {
                std::array<f32, 4> v{};
                for (usize k = 0; k < 4; ++k) {
                    const usize oz = s * 4 + k;
                    const usize j = oz < n ? static_cast<usize>(d.from_ozz[oz]) : 0u;
                    v[k] = oz < n && j < in.mask->weights.size() ? in.mask->weights[j] : 0.0f;
                }
                w[s] = om::simd_float4::Load(v[0], v[1], v[2], v[3]);
            }
            blend[l].joint_weights = ozz::make_span(w);
        }
    }
    oa::BlendingJob job;
    job.threshold = 1e-4f;
    job.layers = {blend.data(), layers.size()};
    job.rest_pose = d.skeleton->joint_rest_poses();
    job.output = ozz::make_span(s_->blended);
    if (!job.Run()) return make_error(ErrorCode::InvalidArgument, "ozz pose: BlendingJob failed.");
    if (in_place_root >= 0 && static_cast<usize>(in_place_root) < d.to_ozz.size()) {
        const usize oz = static_cast<usize>(d.to_ozz[static_cast<usize>(in_place_root)]);
        auto& t = s_->blended[oz / 4].translation;
        alignas(16) float x[4], z[4];
        om::StorePtr(t.x, x);
        om::StorePtr(t.z, z);
        x[oz % 4] = 0.0f;
        z[oz % 4] = 0.0f;
        t.x = om::simd_float4::LoadPtr(x);
        t.z = om::simd_float4::LoadPtr(z);
    }
    s_->to_aos(out_local);
    if (!out_model.empty()) return s_->l2m(out_model);
    return {};
}

void OzzPoseEvaluator::set_snapshot(std::span<const JointPose> local) { s_->to_soa(local, s_->snapshot); }

Result<void> OzzPoseEvaluator::local_to_model(std::span<const JointPose> local, std::span<Mat4> out_model) {
    s_->to_soa(local, s_->blended);
    return s_->l2m(out_model);
}

u64 OzzPoseEvaluator::instance_bytes() const noexcept {
    const u64 soa = s_->data->soa_count();
    // SamplingJob::Context::Resize: 2 x InterpSoaFloat3 (128 B) + InterpSoaQuaternion (160 B) per
    // SoA track, 3 x u32 per track, outdated bits.
    const u64 context = soa * (128u + 160u + 128u) + soa * 4u * 12u + 3u * ((soa + 7u) / 8u);
    return kMaxLayers * (context + soa * (sizeof(om::SoaTransform) + sizeof(om::SimdFloat4))) +
           2u * soa * sizeof(om::SoaTransform) + s_->models.size() * sizeof(om::Float4x4);
}

} // namespace yr::animation
