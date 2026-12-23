#include "yunreal/anim/anim_graph.hpp"
#include "anim_internal.hpp"

#include <ozz/animation/runtime/blending_job.h>
#include <ozz/animation/runtime/sampling_job.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <unordered_map>

namespace yr::anim {

namespace oa = ozz::animation;
namespace om = ozz::math;

namespace {

constexpr u32 kMaxSamplingSlots = 6; ///< up to 3 base blendspace clips + up to 3 overlay layers

[[nodiscard]] f32 quat_angle_deg(const Quat& a, const Quat& b) noexcept {
    const f32 d = (std::min)(1.0f, std::abs(glm::dot(detail::normalize_quat_safe(a), detail::normalize_quat_safe(b))));
    return glm::degrees(2.0f * std::acos(d));
}

[[nodiscard]] f32 wrap_positive(f32 x, f32 period) noexcept {
    if (!(period > 1e-6f)) return 0.0f;
    f32 r = std::fmod(x, period);
    if (r < 0.0f) r += period;
    return r;
}

} // namespace

struct AnimGraphInstance::Impl {
    std::shared_ptr<const AnimLibrary> library;
    const animation::CharacterRig* twist_rig = nullptr;
    AnimGraphDesc desc;

    struct CompiledState {
        std::string name;
        AnimStateKind kind = AnimStateKind::Clip;
        i32 clip_index = -1;
        i32 bs1d_index = -1;
        i32 bs2d_index = -1;
        bool loop = true;
        f32 rate = 1.0f;
    };

    struct CompiledLayer {
        OverlayLayerDesc desc;
        i32 clip_index = -1;
        i32 mask_index = -1;
        f32 time_sec = 0.0f;
        f32 prev_ratio = 0.0f;
    };

    struct CompiledMask {
        BoneMask mask;
        std::vector<om::SimdFloat4> ozz_weights;
    };

    std::vector<CompiledState> states;
    std::unordered_map<std::string, u32> state_lookup;
    std::vector<BlendSpace1D> bs1d;
    std::vector<BlendSpace2D> bs2d;
    std::vector<CompiledMask> masks;
    std::unordered_map<std::string, u32> mask_lookup;
    std::vector<CompiledLayer> layers;
    std::vector<TwoBoneIkRequest> two_bone_iks;
    std::vector<AimIkRequest> aim_iks;
    std::unordered_map<std::string, f32> float_params;

    u32 active_state = 0;
    f32 state_time_sec = 0.0f;
    f32 state_ratio = 0.0f;
    bool root_motion_enabled = false;
    bool has_prev_pose = false;
    f32 last_dt = 1.0f / 60.0f;

    // Pending transition trigger evaluated on the next evaluate() call once the incoming target is sampled.
    bool pending_transition = false;
    f32 pending_trans_dur = 0.25f;
    TransitionMode pending_trans_mode = TransitionMode::InertializeQuintic;

    Inertializer inertializer;

    // Pre-allocated evaluation buffers (zero steady-state heap allocations in evaluate()).
    std::array<std::unique_ptr<oa::SamplingJob::Context>, kMaxSamplingSlots> contexts;
    std::array<std::vector<om::SoaTransform>, kMaxSamplingSlots> sampled;
    std::vector<om::SoaTransform> blended_soa;
    std::vector<om::SimdFloat4> base_complement_weights;
    std::vector<om::Float4x4> ozz_models;

    std::vector<animation::JointPose> raw_local;
    std::vector<animation::JointPose> local;
    std::vector<animation::JointPose> prev_local;
    std::vector<animation::JointPose> prev_prev_local;
    std::vector<Mat4> model;
    std::vector<Mat4> palette;

    u64 notify_serial = 0;
    std::vector<AnimNotifyEvent> last_notifies;
    std::vector<AnimNotifyEvent> notify_history;
    AnimGraphStats stats;

    void fill_mask_simd(const BoneMask& mask, std::vector<om::SimdFloat4>& out) const {
        const auto& lib = library->impl();
        const usize n = lib.from_ozz.size();
        out.resize(library->soa_count());
        for (usize s = 0; s < out.size(); ++s) {
            std::array<f32, 4> v{};
            for (usize k = 0; k < 4; ++k) {
                const usize oz = s * 4u + k;
                const usize rj = oz < n ? static_cast<usize>(lib.from_ozz[oz]) : 0u;
                v[k] = (oz < n && rj < mask.weights.size()) ? mask.weights[rj] : 0.0f;
            }
            out[s] = om::simd_float4::Load(v[0], v[1], v[2], v[3]);
        }
    }

    [[nodiscard]] BlendSpaceEval resolve_active_clips(f32& out_rate) const noexcept {
        BlendSpaceEval ev{};
        const CompiledState& st = states[active_state];
        out_rate = st.rate;
        if (st.kind == AnimStateKind::Clip) {
            if (st.clip_index >= 0) {
                ev.count = 1;
                ev.weights[0] = {static_cast<u32>(st.clip_index), 1.0f, 1.0f};
                ev.effective_duration_sec = library->clip_infos()[static_cast<usize>(st.clip_index)].duration_sec;
            }
            return ev;
        }
        if (st.kind == AnimStateKind::BlendSpace1D && st.bs1d_index >= 0) {
            const auto& d = desc.blend_spaces_1d[static_cast<usize>(st.bs1d_index)];
            const auto it = float_params.find(d.param);
            const f32 p = it == float_params.end() ? 0.0f : it->second;
            return bs1d[static_cast<usize>(st.bs1d_index)].evaluate(p);
        }
        if (st.kind == AnimStateKind::BlendSpace2D && st.bs2d_index >= 0) {
            const auto& d = desc.blend_spaces_2d[static_cast<usize>(st.bs2d_index)];
            const auto ix = float_params.find(d.param_x);
            const auto iy = float_params.find(d.param_y);
            const Vec2 p(ix == float_params.end() ? 0.0f : ix->second,
                         iy == float_params.end() ? 0.0f : iy->second);
            return bs2d[static_cast<usize>(st.bs2d_index)].evaluate(p);
        }
        return ev;
    }

    [[nodiscard]] Result<void> sample_and_blend(const BlendSpaceEval& ev,
                                                f32 base_ratio,
                                                f32 dt,
                                                bool advance_layers,
                                                bool emit_notifies,
                                                std::array<RootMotionLayerInput, 4>& rm_inputs,
                                                u32& rm_count) {
        const auto& lib = library->impl();
        std::array<oa::BlendingJob::Layer, kMaxSamplingSlots> blend_layers{};
        std::array<oa::BlendingJob::Layer, 3> additive_layers{};
        u32 slot = 0;
        u32 blend_count = 0;
        u32 add_count = 0;

        // Check whether any non-additive masked overlay layer is active to compute lower-body complement.
        f32 max_upper_w = 0.0f;
        f32 max_any_layer_w = 0.0f;
        const CompiledMask* dominant_mask = nullptr;
        for (const CompiledLayer& ly : layers) {
            if (ly.clip_index < 0) continue;
            const auto it = float_params.find(ly.desc.weight_param);
            const f32 w = std::clamp(it == float_params.end() ? 0.0f : it->second, 0.0f, 1.0f);
            max_any_layer_w = (std::max)(max_any_layer_w, w);
            if (ly.desc.additive) continue;
            if (w > max_upper_w) {
                max_upper_w = w;
                if (ly.mask_index >= 0) dominant_mask = &masks[static_cast<usize>(ly.mask_index)];
            }
        }
        stats.upper_layer_weight = max_any_layer_w;

        bool use_base_complement = false;
        if (max_upper_w > 0.0f && dominant_mask != nullptr) {
            const usize n = lib.from_ozz.size();
            for (usize s = 0; s < base_complement_weights.size(); ++s) {
                std::array<f32, 4> v{};
                for (usize k = 0; k < 4; ++k) {
                    const usize oz = s * 4u + k;
                    const usize rj = oz < n ? static_cast<usize>(lib.from_ozz[oz]) : 0u;
                    const f32 mw = (oz < n && rj < dominant_mask->mask.weights.size())
                                       ? dominant_mask->mask.weights[rj]
                                       : 0.0f;
                    v[k] = std::clamp(1.0f - max_upper_w * mw, 0.0f, 1.0f);
                }
                base_complement_weights[s] = om::simd_float4::Load(v[0], v[1], v[2], v[3]);
            }
            use_base_complement = true;
        }

        // Sample base state (single clip or 1D/2D blend space).
        const f32 clamped_base = std::clamp(base_ratio - std::floor(base_ratio), 0.0f, 1.0f);
        for (u32 i = 0; i < ev.count && slot < kMaxSamplingSlots; ++i) {
            const BlendWeight& bw = ev.weights[i];
            if (bw.clip_index >= lib.clips.size()) continue;
            const oa::Animation& anim = *lib.clips[bw.clip_index].animation;

            oa::SamplingJob sjob;
            sjob.animation = &anim;
            sjob.context = contexts[slot].get();
            sjob.ratio = clamped_base;
            sjob.output = ozz::make_span(sampled[slot]);
            if (!sjob.Run()) {
                return make_error(ErrorCode::InvalidArgument, "AnimGraph: ozz SamplingJob failed.");
            }
            blend_layers[blend_count].transform = ozz::make_span(sampled[slot]);
            blend_layers[blend_count].weight = bw.weight;
            if (use_base_complement) {
                blend_layers[blend_count].joint_weights = ozz::make_span(base_complement_weights);
            }
            ++blend_count;
            ++slot;
        }

        // Sample upper-body masked / additive overlay layers.
        for (CompiledLayer& ly : layers) {
            if (ly.clip_index < 0 || slot >= kMaxSamplingSlots) continue;
            const auto it = float_params.find(ly.desc.weight_param);
            const f32 w = std::clamp(it == float_params.end() ? 0.0f : it->second, 0.0f, 1.0f);
            const BuiltClip& bc = lib.clips[static_cast<usize>(ly.clip_index)];
            const f32 dur = bc.info.duration_sec;

            if (w <= 0.0f) {
                ly.time_sec = 0.0f;
                ly.prev_ratio = 0.0f;
                continue;
            }
            const f32 prev_unnorm = ly.prev_ratio;
            f32 next_unnorm = prev_unnorm;
            if (advance_layers && dt > 0.0f && dur > 1e-6f) {
                const f32 delta_r = (dt * ly.desc.rate) / dur;
                next_unnorm = prev_unnorm + delta_r;
                if (!ly.desc.loop) next_unnorm = std::clamp(next_unnorm, 0.0f, 1.0f);
                ly.prev_ratio = ly.desc.loop ? (next_unnorm - std::floor(next_unnorm)) : next_unnorm;
                ly.time_sec = ly.prev_ratio * dur;
                if (emit_notifies && next_unnorm != prev_unnorm) {
                    collect_notify_edges(*library, static_cast<u32>(ly.clip_index), prev_unnorm, next_unnorm,
                                         notify_serial, last_notifies);
                }
            }

            const oa::Animation* anim =
                (ly.desc.additive && bc.additive_animation) ? bc.additive_animation.get() : bc.animation.get();
            oa::SamplingJob sjob;
            sjob.animation = anim;
            sjob.context = contexts[slot].get();
            sjob.ratio = std::clamp(ly.prev_ratio, 0.0f, 1.0f);
            sjob.output = ozz::make_span(sampled[slot]);
            if (!sjob.Run()) {
                return make_error(ErrorCode::InvalidArgument, "AnimGraph: overlay SamplingJob failed.");
            }

            if (ly.desc.additive && add_count < additive_layers.size()) {
                additive_layers[add_count].transform = ozz::make_span(sampled[slot]);
                additive_layers[add_count].weight = w;
                if (ly.mask_index >= 0) {
                    additive_layers[add_count].joint_weights =
                        ozz::make_span(masks[static_cast<usize>(ly.mask_index)].ozz_weights);
                }
                ++add_count;
            } else {
                blend_layers[blend_count].transform = ozz::make_span(sampled[slot]);
                blend_layers[blend_count].weight = w;
                if (ly.mask_index >= 0) {
                    blend_layers[blend_count].joint_weights =
                        ozz::make_span(masks[static_cast<usize>(ly.mask_index)].ozz_weights);
                }
                ++blend_count;
            }
            ++slot;
        }

        oa::BlendingJob bjob;
        bjob.threshold = 1e-4f;
        bjob.layers = {blend_layers.data(), blend_count};
        bjob.additive_layers = {additive_layers.data(), add_count};
        bjob.rest_pose = lib.skeleton->joint_rest_poses();
        bjob.output = ozz::make_span(blended_soa);
        if (!bjob.Run()) {
            return make_error(ErrorCode::InvalidArgument, "AnimGraph: ozz BlendingJob failed.");
        }

        detail::soa_to_poses(lib, blended_soa, raw_local);
        stats.active_clips = slot;
        (void)rm_inputs;
        (void)rm_count;
        return {};
    }

    [[nodiscard]] Result<void> finalize_pose_and_ik() {
        const auto& lib = library->impl();
        detail::poses_to_soa(lib, local, blended_soa);
        if (auto r = detail::run_local_to_model(lib, blended_soa, ozz_models, model); !r) {
            return r;
        }

        // Model-space Aim IK (spine/neck/head) runs BEFORE Two-Bone IK (limbs) so torso aim
        // rotation does not pull hand/foot end effectors away from their model-space targets.
        stats.ik_status.clear();
        for (const AimIkRequest& req : aim_iks) {
            if (!req.enabled) continue;
            auto r = detail::solve_aim_ik_scratch(*library, req, local, model, blended_soa, ozz_models);
            if (!r) return std::unexpected(r.error());
            stats.ik_status.push_back(std::move(*r));
        }
        for (const TwoBoneIkRequest& req : two_bone_iks) {
            if (!req.enabled) continue;
            auto r = detail::solve_two_bone_ik_scratch(*library, req, local, model, blended_soa, ozz_models);
            if (!r) return std::unexpected(r.error());
            stats.ik_status.push_back(std::move(*r));
        }

        // Apply optional CharacterRig twist deform layer so skyline_android renders identically cleanly.
        if (twist_rig && twist_rig->joint_count() == library->joint_count()) {
            twist_rig->apply_twist(model);
        }

        // Skinning palette: model[j] * inverse_bind[j].
        const auto inv_bind = library->inverse_bind_matrices();
        for (usize j = 0; j < palette.size(); ++j) {
            palette[j] = model[j] * inv_bind[j];
        }
        return {};
    }
};

AnimGraphInstance::AnimGraphInstance(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}
AnimGraphInstance::~AnimGraphInstance() = default;
AnimGraphInstance::AnimGraphInstance(AnimGraphInstance&&) noexcept = default;
AnimGraphInstance& AnimGraphInstance::operator=(AnimGraphInstance&&) noexcept = default;

Result<std::unique_ptr<AnimGraphInstance>> AnimGraphInstance::create(
    std::shared_ptr<const AnimLibrary> library,
    const AnimGraphDesc& desc,
    const animation::CharacterRig* twist_rig) {
    if (!library || library->joint_count() == 0u || library->clip_count() == 0u) {
        return make_error(ErrorCode::InvalidArgument, "AnimGraph: valid AnimLibrary with clips is required.");
    }
    if (desc.states.empty()) {
        return make_error(ErrorCode::InvalidArgument, "AnimGraph: at least one state is required.");
    }

    auto impl = std::make_unique<Impl>();
    impl->library = std::move(library);
    impl->twist_rig = twist_rig;
    impl->desc = desc;
    impl->root_motion_enabled = desc.root_motion_enabled;

    const u32 joints = impl->library->joint_count();
    const u32 soa = impl->library->soa_count();

    // Compile 1D blend spaces.
    std::unordered_map<std::string, u32> bs1d_lookup;
    for (const BlendSpace1DDesc& b : desc.blend_spaces_1d) {
        std::vector<BlendSpace1D::Entry> entries;
        for (const BlendSample1D& s : b.samples) {
            const i32 ci = impl->library->find_clip(s.clip);
            if (ci < 0) return make_error(ErrorCode::NotFound, "AnimGraph: BlendSpace1D clip not found.", s.clip);
            entries.push_back({static_cast<u32>(ci), s.coord, s.rate_scale,
                               impl->library->clip_infos()[static_cast<usize>(ci)].duration_sec});
        }
        auto built = BlendSpace1D::create(entries, b.sync_phase);
        if (!built) return std::unexpected(built.error());
        bs1d_lookup[b.name] = static_cast<u32>(impl->bs1d.size());
        impl->bs1d.push_back(std::move(*built));
    }

    // Compile 2D blend spaces.
    std::unordered_map<std::string, u32> bs2d_lookup;
    for (const BlendSpace2DDesc& b : desc.blend_spaces_2d) {
        std::vector<BlendSpace2D::Entry> entries;
        for (const BlendSample2D& s : b.samples) {
            const i32 ci = impl->library->find_clip(s.clip);
            if (ci < 0) return make_error(ErrorCode::NotFound, "AnimGraph: BlendSpace2D clip not found.", s.clip);
            entries.push_back({static_cast<u32>(ci), Vec2(s.x, s.y), s.rate_scale,
                               impl->library->clip_infos()[static_cast<usize>(ci)].duration_sec});
        }
        auto built = BlendSpace2D::create(entries, b.sync_phase);
        if (!built) return std::unexpected(built.error());
        bs2d_lookup[b.name] = static_cast<u32>(impl->bs2d.size());
        impl->bs2d.push_back(std::move(*built));
    }

    // Compile states.
    for (const AnimStateDesc& st : desc.states) {
        Impl::CompiledState cs;
        cs.name = st.name;
        cs.kind = st.kind;
        cs.loop = st.loop;
        cs.rate = st.rate;
        if (st.kind == AnimStateKind::Clip) {
            cs.clip_index = impl->library->find_clip(st.source);
            if (cs.clip_index < 0) {
                return make_error(ErrorCode::NotFound, "AnimGraph: state clip not found.", st.source);
            }
        } else if (st.kind == AnimStateKind::BlendSpace1D) {
            const auto it = bs1d_lookup.find(st.source);
            if (it == bs1d_lookup.end()) {
                return make_error(ErrorCode::NotFound, "AnimGraph: BlendSpace1D not found.", st.source);
            }
            cs.bs1d_index = static_cast<i32>(it->second);
        } else if (st.kind == AnimStateKind::BlendSpace2D) {
            const auto it = bs2d_lookup.find(st.source);
            if (it == bs2d_lookup.end()) {
                return make_error(ErrorCode::NotFound, "AnimGraph: BlendSpace2D not found.", st.source);
            }
            cs.bs2d_index = static_cast<i32>(it->second);
        }
        impl->state_lookup[cs.name] = static_cast<u32>(impl->states.size());
        impl->states.push_back(std::move(cs));
    }
    if (auto it = impl->state_lookup.find(desc.initial_state); it != impl->state_lookup.end()) {
        impl->active_state = it->second;
    }

    // Compile bone masks.
    for (const LayerMaskDesc& md : desc.masks) {
        Impl::CompiledMask cm;
        cm.mask = build_bone_mask(*impl->library, md);
        impl->fill_mask_simd(cm.mask, cm.ozz_weights);
        impl->mask_lookup[md.name] = static_cast<u32>(impl->masks.size());
        impl->masks.push_back(std::move(cm));
    }

    // Compile overlay layers.
    for (const OverlayLayerDesc& ld : desc.layers) {
        Impl::CompiledLayer cl;
        cl.desc = ld;
        cl.clip_index = impl->library->find_clip(ld.clip);
        if (auto it = impl->mask_lookup.find(ld.mask_name); it != impl->mask_lookup.end()) {
            cl.mask_index = static_cast<i32>(it->second);
        }
        impl->layers.push_back(std::move(cl));
    }

    // Compile Two-Bone & Aim IK descriptors.
    for (const TwoBoneIkDesc& d : desc.two_bone_iks) {
        TwoBoneIkRequest req;
        req.name = d.name;
        req.start_joint = impl->library->find_joint(d.start_joint);
        req.mid_joint = impl->library->find_joint(d.mid_joint);
        req.end_joint = impl->library->find_joint(d.end_joint);
        req.mid_axis_local = Vec3(d.mid_axis_local[0], d.mid_axis_local[1], d.mid_axis_local[2]);
        req.pole_vector_model = Vec3(d.pole_vector_model[0], d.pole_vector_model[1], d.pole_vector_model[2]);
        req.soften = d.soften;
        req.twist_angle = d.twist_angle;
        req.weight = d.weight;
        req.enabled = d.enabled;
        impl->two_bone_iks.push_back(std::move(req));
    }
    for (const AimIkDesc& d : desc.aim_iks) {
        AimIkRequest req;
        req.name = d.name;
        for (const AimIkJointDesc& jd : d.chain) {
            const i32 ji = impl->library->find_joint(jd.joint);
            if (ji >= 0) req.chain.push_back({ji, jd.weight});
        }
        req.forward_local = Vec3(d.forward_local[0], d.forward_local[1], d.forward_local[2]);
        req.up_local = Vec3(d.up_local[0], d.up_local[1], d.up_local[2]);
        req.offset_local = Vec3(d.offset_local[0], d.offset_local[1], d.offset_local[2]);
        req.pole_vector_model = Vec3(d.pole_vector_model[0], d.pole_vector_model[1], d.pole_vector_model[2]);
        req.twist_angle = d.twist_angle;
        req.weight = d.weight;
        req.enabled = d.enabled;
        impl->aim_iks.push_back(std::move(req));
    }

    // Pre-allocate all scratch buffers so evaluate() does zero steady-state allocations.
    impl->inertializer.resize(joints);
    for (u32 s = 0; s < kMaxSamplingSlots; ++s) {
        impl->contexts[s] = std::make_unique<oa::SamplingJob::Context>(static_cast<int>(joints));
        impl->sampled[s].resize(soa);
    }
    impl->blended_soa.resize(soa);
    impl->base_complement_weights.resize(soa);
    impl->ozz_models.resize(joints);
    impl->raw_local.resize(joints);
    impl->local.resize(joints);
    impl->prev_local.resize(joints);
    impl->prev_prev_local.resize(joints);
    impl->model.resize(joints, Mat4(1.0f));
    impl->palette.resize(joints, Mat4(1.0f));
    impl->last_notifies.reserve(32);
    impl->notify_history.reserve(256);
    impl->stats.ik_status.reserve(impl->two_bone_iks.size() + impl->aim_iks.size());
    impl->stats.active_state = impl->states[impl->active_state].name;

    auto inst = std::unique_ptr<AnimGraphInstance>(new AnimGraphInstance(std::move(impl)));
    if (auto r = inst->evaluate(0.0f); !r) return std::unexpected(r.error());
    return inst;
}

void AnimGraphInstance::set_float(std::string_view name, f32 value) {
    if (!std::isfinite(value)) return;
    impl_->float_params[std::string(name)] = value;
}

f32 AnimGraphInstance::get_float(std::string_view name, f32 fallback) const noexcept {
    const auto it = impl_->float_params.find(std::string(name));
    return it == impl_->float_params.end() ? fallback : it->second;
}

Result<void> AnimGraphInstance::transition_to(std::string_view state_name,
                                              f32 duration_sec,
                                              TransitionMode mode,
                                              bool override_mode) {
    const auto it = impl_->state_lookup.find(std::string(state_name));
    if (it == impl_->state_lookup.end()) {
        return make_error(ErrorCode::NotFound, "AnimGraph: state not found.", std::string(state_name));
    }
    const f32 dur = duration_sec >= 0.0f ? duration_sec : impl_->desc.default_transition_sec;
    const TransitionMode chosen = override_mode ? mode : impl_->desc.transition_mode;

    impl_->active_state = it->second;
    impl_->state_time_sec = 0.0f;
    impl_->state_ratio = 0.0f;
    impl_->stats.active_state = impl_->states[impl_->active_state].name;

    if (impl_->has_prev_pose && dur > 1e-4f) {
        impl_->pending_transition = true;
        impl_->pending_trans_dur = dur;
        impl_->pending_trans_mode = chosen;
    } else {
        impl_->pending_transition = false;
        impl_->inertializer.reset();
    }
    return {};
}

Result<void> AnimGraphInstance::seek(f32 time_sec, bool emit_notifies) {
    if (!std::isfinite(time_sec)) {
        return make_error(ErrorCode::InvalidArgument, "AnimGraph::seek time must be finite.");
    }
    impl_->last_notifies.clear();
    f32 rate = 1.0f;
    const BlendSpaceEval ev = impl_->resolve_active_clips(rate);
    const f32 dur = (std::max)(ev.effective_duration_sec, 1e-4f);
    const Impl::CompiledState& st = impl_->states[impl_->active_state];
    const f32 prev_ratio = impl_->state_ratio;
    const f32 target_time = st.loop ? wrap_positive(time_sec, dur) : std::clamp(time_sec, 0.0f, dur);
    const f32 target_ratio = std::clamp(target_time / dur, 0.0f, 1.0f);

    impl_->state_time_sec = target_time;
    impl_->state_ratio = target_ratio;
    impl_->pending_transition = false;
    impl_->inertializer.reset();

    if (emit_notifies && target_ratio != prev_ratio && ev.count > 0u) {
        // Emit notifies on the dominant clip of the active state.
        u32 dom = 0;
        for (u32 i = 1; i < ev.count; ++i) {
            if (ev.weights[i].weight > ev.weights[dom].weight) dom = i;
        }
        collect_notify_edges(*impl_->library, ev.weights[dom].clip_index, prev_ratio, target_ratio,
                             impl_->notify_serial, impl_->last_notifies);
        impl_->notify_history.insert(impl_->notify_history.end(), impl_->last_notifies.begin(),
                                     impl_->last_notifies.end());
        impl_->stats.notifies_fired_total += impl_->last_notifies.size();
    }

    std::array<RootMotionLayerInput, 4> rm_dummy{};
    u32 rm_count = 0;
    if (auto r = impl_->sample_and_blend(ev, target_ratio, 0.0f, false, false, rm_dummy, rm_count); !r) {
        return r;
    }
    impl_->local = impl_->raw_local;
    impl_->prev_local = impl_->local;
    impl_->prev_prev_local = impl_->local;
    impl_->has_prev_pose = true;

    impl_->stats.state_time_sec = target_time;
    impl_->stats.state_ratio = target_ratio;
    impl_->stats.inertializing = false;
    impl_->stats.notifies_fired_last = static_cast<u32>(impl_->last_notifies.size());
    impl_->stats.root_motion = {};
    return impl_->finalize_pose_and_ik();
}

bool AnimGraphInstance::set_two_bone_ik(std::string_view name, bool enabled, Vec3 target_model,
                                        Vec3 pole_vector_model, f32 weight, f32 soften) {
    for (TwoBoneIkRequest& req : impl_->two_bone_iks) {
        if (req.name == name) {
            req.enabled = enabled;
            req.target_model = target_model;
            req.pole_vector_model = pole_vector_model;
            req.weight = std::clamp(weight, 0.0f, 1.0f);
            if (soften >= 0.0f) req.soften = std::clamp(soften, 0.0f, 1.0f);
            return true;
        }
    }
    return false;
}

bool AnimGraphInstance::set_aim_ik(std::string_view name, bool enabled, Vec3 target_model, f32 weight) {
    for (AimIkRequest& req : impl_->aim_iks) {
        if (req.name == name) {
            req.enabled = enabled;
            req.target_model = target_model;
            req.weight = std::clamp(weight, 0.0f, 1.0f);
            return true;
        }
    }
    return false;
}

void AnimGraphInstance::set_root_motion_enabled(bool enabled) noexcept { impl_->root_motion_enabled = enabled; }
bool AnimGraphInstance::root_motion_enabled() const noexcept { return impl_->root_motion_enabled; }

Result<void> AnimGraphInstance::evaluate(f32 dt) {
    if (!std::isfinite(dt)) {
        return make_error(ErrorCode::InvalidArgument, "AnimGraph::evaluate dt must be finite.");
    }
    const auto t0 = std::chrono::steady_clock::now();
    impl_->last_notifies.clear();

    f32 state_rate = 1.0f;
    const BlendSpaceEval ev = impl_->resolve_active_clips(state_rate);
    const Impl::CompiledState& st = impl_->states[impl_->active_state];
    const f32 dur = (std::max)(ev.effective_duration_sec, 1e-4f);

    f32 blended_rate = 0.0f;
    for (u32 i = 0; i < ev.count; ++i) blended_rate += ev.weights[i].weight * ev.weights[i].rate_scale;
    if (blended_rate <= 0.0f) blended_rate = 1.0f;

    const f32 prev_ratio = impl_->state_ratio;
    const f32 delta_ratio = (dt * state_rate * blended_rate) / dur;
    f32 unnorm_next = prev_ratio + delta_ratio;
    if (!st.loop) {
        unnorm_next = std::clamp(unnorm_next, 0.0f, 1.0f);
    }
    const f32 wrapped_next = st.loop ? (unnorm_next - std::floor(unnorm_next)) : unnorm_next;
    impl_->state_ratio = wrapped_next;
    impl_->state_time_sec = wrapped_next * dur;

    // 1. Collect rising/falling edge notifies on active base clips via TrackTriggeringJob + TrackSamplingJob.
    if (dt != 0.0f && unnorm_next != prev_ratio && ev.count > 0u) {
        u32 dominant = 0;
        for (u32 i = 1; i < ev.count; ++i) {
            if (ev.weights[i].weight > ev.weights[dominant].weight) dominant = i;
        }
        collect_notify_edges(*impl_->library, ev.weights[dominant].clip_index, prev_ratio, unnorm_next,
                             impl_->notify_serial, impl_->last_notifies);
    }

    // 2. Compute blended root motion via MotionBlendingJob when enabled.
    RootMotionDelta rm_delta{};
    if (impl_->root_motion_enabled && dt != 0.0f && unnorm_next != prev_ratio && ev.count > 0u) {
        std::array<RootMotionLayerInput, 3> rm_layers{};
        for (u32 i = 0; i < ev.count; ++i) {
            rm_layers[i] = {ev.weights[i].clip_index, prev_ratio, unnorm_next, ev.weights[i].weight};
        }
        rm_delta = blend_root_motion(*impl_->library, {rm_layers.data(), ev.count});
    }

    // 3. Sample & blend base clips + upper/lower-body masked / additive layers.
    std::array<RootMotionLayerInput, 4> rm_unused{};
    u32 rm_count = 0;
    if (auto r = impl_->sample_and_blend(ev, wrapped_next, dt, true, true, rm_unused, rm_count); !r) {
        return r;
    }

    // 4. Inertialization (or reference crossfade) transition.
    if (impl_->pending_transition && impl_->has_prev_pose) {
        impl_->inertializer.begin_transition(impl_->prev_local, impl_->prev_prev_local, impl_->last_dt,
                                             impl_->raw_local, impl_->pending_trans_dur, impl_->pending_trans_mode);
        impl_->pending_transition = false;
    }
    impl_->inertializer.apply(dt, impl_->raw_local, impl_->local);

    // Measure worst single-frame joint angular step for transition continuity diagnostics.
    f32 max_step_deg = 0.0f;
    if (impl_->has_prev_pose) {
        for (usize j = 0; j < impl_->local.size(); ++j) {
            max_step_deg = (std::max)(max_step_deg, quat_angle_deg(impl_->prev_local[j].rotation, impl_->local[j].rotation));
        }
    }

    // Shift pose history for velocity estimation on any future re-interruption.
    if (impl_->has_prev_pose) {
        impl_->prev_prev_local = impl_->prev_local;
    } else {
        impl_->prev_prev_local = impl_->local;
    }
    impl_->prev_local = impl_->local;
    impl_->has_prev_pose = true;
    if (dt > 1e-5f) impl_->last_dt = dt;

    // 5. Local -> Model + Model-space Two-Bone / Aim IK + twist + skinning palette.
    if (auto r = impl_->finalize_pose_and_ik(); !r) return r;

    // 6. Query instantaneous hit-window state via FloatTrackSamplingJob.
    bool hit_active = false;
    if (ev.count > 0u) {
        for (u32 i = 0; i < ev.count; ++i) {
            if (ev.weights[i].weight >= 0.25f &&
                is_notify_category_active(*impl_->library, ev.weights[i].clip_index, NotifyCategory::HitWindow,
                                          wrapped_next)) {
                hit_active = true;
                break;
            }
        }
    }
    for (const auto& ly : impl_->layers) {
        if (ly.clip_index < 0) continue;
        if (get_float(ly.desc.weight_param, 0.0f) >= 0.25f &&
            is_notify_category_active(*impl_->library, static_cast<u32>(ly.clip_index), NotifyCategory::HitWindow,
                                      ly.prev_ratio)) {
            hit_active = true;
        }
    }

    // Append fired notifies to bounded history.
    for (const AnimNotifyEvent& ev_n : impl_->last_notifies) {
        if (impl_->notify_history.size() < 2048u) impl_->notify_history.push_back(ev_n);
    }

    impl_->stats.active_state = st.name;
    impl_->stats.state_time_sec = impl_->state_time_sec;
    impl_->stats.state_ratio = impl_->state_ratio;
    impl_->stats.inertializing = impl_->inertializer.active();
    impl_->stats.inertialize_elapsed_sec = impl_->inertializer.elapsed_sec();
    impl_->stats.inertialize_duration_sec = impl_->inertializer.duration_sec();
    impl_->stats.max_joint_step_deg = max_step_deg;
    impl_->stats.notifies_fired_last = static_cast<u32>(impl_->last_notifies.size());
    impl_->stats.notifies_fired_total += impl_->last_notifies.size();
    impl_->stats.hit_window_active = hit_active;
    impl_->stats.root_motion = rm_delta;
    impl_->stats.evaluate_us =
        std::chrono::duration<f64, std::micro>(std::chrono::steady_clock::now() - t0).count();
    return {};
}

std::span<const animation::JointPose> AnimGraphInstance::local_poses() const noexcept { return impl_->local; }
std::span<const Mat4> AnimGraphInstance::model_matrices() const noexcept { return impl_->model; }
std::span<const Mat4> AnimGraphInstance::skinning_palette() const noexcept { return impl_->palette; }
const AnimGraphStats& AnimGraphInstance::stats() const noexcept { return impl_->stats; }
std::span<const AnimNotifyEvent> AnimGraphInstance::last_notifies() const noexcept { return impl_->last_notifies; }
std::span<const AnimNotifyEvent> AnimGraphInstance::notify_history() const noexcept { return impl_->notify_history; }
void AnimGraphInstance::clear_notify_history() noexcept { impl_->notify_history.clear(); }
const AnimLibrary& AnimGraphInstance::library() const noexcept { return *impl_->library; }
const AnimGraphDesc& AnimGraphInstance::desc() const noexcept { return impl_->desc; }

} // namespace yr::anim
