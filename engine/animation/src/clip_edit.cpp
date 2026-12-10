#include "yunreal/animation/clip_edit.hpp"

#include <algorithm>
#include <cmath>
#include <vector>

namespace yr::animation {

namespace {

constexpr f32 kTimeEps = 1e-5f;

[[nodiscard]] f32 smoothstep01(f32 x) noexcept {
    const f32 s = std::clamp(x, 0.0f, 1.0f);
    return s * s * (3.0f - 2.0f * s);
}

[[nodiscard]] bool finite3(const std::array<f32, 3>& v) noexcept {
    return std::isfinite(v[0]) && std::isfinite(v[1]) && std::isfinite(v[2]);
}

[[nodiscard]] Quat align(const Quat& q, const Quat& ref) noexcept { return glm::dot(q, ref) < 0.0f ? -q : q; }

/// Sorted by time, clamped to [0, duration], duplicates dropped (the order build_clip uses).
template <class K>
void normalize_keys(std::vector<K>& keys, f32 duration) {
    for (auto& k : keys) k.time = std::clamp(k.time, 0.0f, duration);
    std::stable_sort(keys.begin(), keys.end(), [](const K& a, const K& b) { return a.time < b.time; });
    keys.erase(std::unique(keys.begin(), keys.end(), [](const K& a, const K& b) { return a.time == b.time; }), keys.end());
}

/// Window grid: t0, every 1/fps step inside, t1. Grid points closer than a quarter step to an
/// end are dropped (window ends rounded off the grid would otherwise leave a near-duplicate key).
[[nodiscard]] std::vector<f32> grid(f32 t0, f32 t1, f32 fps) {
    std::vector<f32> out{t0};
    const f32 step = 1.0f / fps;
    const f32 gap = (std::max)(kTimeEps, 0.25f * step);
    // Index-based (k / fps), not accumulated, so long windows keep exact frame times.
    for (f64 k = std::floor(static_cast<f64>(t0) * fps) + 1.0;; k += 1.0) {
        const f32 t = static_cast<f32>(k / static_cast<f64>(fps));
        if (!(t < t1 - gap)) break;
        if (t > t0 + gap) out.push_back(t);
    }
    if (t1 > t0 + kTimeEps) out.push_back(t1);
    return out;
}

/// Replaces the keys inside [t0, t1] with samples of the original curve on `times` (keys outside
/// stay), so the curve outside the window is unchanged and the window has dense keys.
template <class K, class Sampler>
void densify(std::vector<K>& keys, const std::vector<f32>& times, Sampler sample) {
    std::vector<K> out;
    out.reserve(keys.size() + times.size());
    const f32 t0 = times.front();
    const f32 t1 = times.back();
    for (const K& k : keys) {
        if (k.time < t0 - kTimeEps) out.push_back(k);
    }
    for (const f32 t : times) out.push_back({t, sample(t)});
    for (const K& k : keys) {
        if (k.time > t1 + kTimeEps) out.push_back(k);
    }
    keys = std::move(out);
}

/// Rejects an edit whose densified windows would push the clip past kMaxEditClipKeys. densify()
/// replaces the keys inside [times.front(), times.back()] of each edited channel with `times`, so
/// those keys are subtracted before the grid is added (exact count, not a conservative bound).
/// Factors are bounded (grid <= 144002 for a 600 s window at 240 fps, <= 1024 joints).
[[nodiscard]] Result<void> key_budget(const ClipDesc& clip, std::span<const usize> joints, const std::vector<f32>& times,
                                      bool translations, bool rotations) {
    const f32 t0 = times.front() - kTimeEps;
    const f32 t1 = times.back() + kTimeEps;
    const auto inside = [&](const auto& keys) {
        return static_cast<usize>(std::ranges::count_if(keys, [&](const auto& k) { return k.time >= t0 && k.time <= t1; }));
    };
    usize total = clip_key_count(clip);
    for (const usize j : joints) {
        const JointTrack& tr = clip.tracks[j];
        if (translations) total = total - inside(tr.translations) + times.size();
        if (rotations) total = total - inside(tr.rotations) + times.size();
    }
    if (total > kMaxEditClipKeys) {
        return make_error(ErrorCode::InvalidArgument, "Clip edit would exceed 4194304 keys; narrow the window or joint.");
    }
    return {};
}

struct Window {
    f32 t0;
    f32 t1;
};

[[nodiscard]] Result<Window> edit_window(const ClipEditOp& op, f32 duration) {
    if (!std::isfinite(op.t0) || !std::isfinite(op.t1) || !(op.t1 > op.t0)) {
        return make_error(ErrorCode::InvalidArgument, "Clip edit needs finite t0 < t1.", op.op);
    }
    const f32 t0 = std::clamp(op.t0, 0.0f, duration);
    const f32 t1 = std::clamp(op.t1, 0.0f, duration);
    if (!(t1 > t0)) return make_error(ErrorCode::InvalidArgument, "Clip edit window is outside the clip.", op.op);
    return Window{t0, t1};
}

[[nodiscard]] Result<std::vector<usize>> target_joints(std::span<const JointDesc> skeleton, const ClipEditOp& op,
                                                       bool allow_all) {
    std::vector<usize> out;
    if (op.joint.empty()) {
        if (!allow_all) return make_error(ErrorCode::InvalidArgument, "Clip edit needs a joint.", op.op);
        for (usize j = 0; j < skeleton.size(); ++j) out.push_back(j);
        return out;
    }
    for (usize j = 0; j < skeleton.size(); ++j) {
        if (skeleton[j].name == op.joint) return std::vector<usize>{j};
    }
    return make_error(ErrorCode::NotFound, "Unknown joint in clip edit: " + op.joint, op.op);
}

[[nodiscard]] Vec3 log_quat(Quat q) noexcept {
    if (q.w < 0.0f) q = -q;
    const Vec3 v(q.x, q.y, q.z);
    const f32 s = glm::length(v);
    if (s < 1e-9f) return v * 2.0f;
    return v * (2.0f * std::atan2(s, q.w) / s);
}

[[nodiscard]] Quat exp_quat(const Vec3& r) noexcept {
    const f32 angle = glm::length(r);
    if (angle < 1e-9f) return glm::normalize(Quat(1.0f, 0.5f * r.x, 0.5f * r.y, 0.5f * r.z));
    const Vec3 axis = r / angle;
    const f32 s = std::sin(0.5f * angle);
    return Quat(std::cos(0.5f * angle), axis.x * s, axis.y * s, axis.z * s);
}

/// Bridges one channel over the window grid `times`, sampling the original curve one step
/// outside each end for the slopes.
template <class K, class V, class Sampler>
void bridge_keys(std::vector<K>& keys, const std::vector<f32>& times, f32 step, f32 duration, Sampler sample) {
    std::vector<V> vals;
    const bool has_prev = times.front() - step >= -kTimeEps;
    const bool has_next = times.back() + step <= duration + kTimeEps;
    if (has_prev) vals.push_back(sample(times.front() - step));
    for (const f32 t : times) vals.push_back(sample(t));
    if (has_next) vals.push_back(sample(times.back() + step));
    const usize a = has_prev ? 1u : 0u;
    bridge_sequence(std::span<V>(vals), a, a + times.size() - 1u);
    usize i = a;
    densify(keys, times, [&](f32) { return vals[i++]; });
}

void smooth_track(JointTrack& tr, const JointDesc& bind, const std::vector<f32>& times, u32 passes) {
    const auto bind_t = bind.translation;
    const auto bind_r = bind.rotation;
    densify(tr.translations, times, [&, copy = tr.translations](f32 t) { return sample_vec3_keys(copy, t, bind_t); });
    densify(tr.rotations, times, [&, copy = tr.rotations](f32 t) { return sample_quat_keys(copy, t, bind_r); });
    const auto window_range = [&](auto& keys) {
        usize first = 0;
        while (first < keys.size() && keys[first].time < times.front() - kTimeEps) ++first;
        return std::pair<usize, usize>{first, first + times.size()}; // [first, last) = the grid keys
    };
    const auto [tf, tl] = window_range(tr.translations);
    const auto [rf, rl] = window_range(tr.rotations);
    for (u32 p = 0; p < passes; ++p) {
        std::vector<KeyframeVec3> t_prev(tr.translations.begin() + static_cast<std::ptrdiff_t>(tf),
                                         tr.translations.begin() + static_cast<std::ptrdiff_t>(tl));
        for (usize i = 1; i + 1 < t_prev.size(); ++i) {
            tr.translations[tf + i].value = (t_prev[i - 1].value + 2.0f * t_prev[i].value + t_prev[i + 1].value) * 0.25f;
        }
        std::vector<KeyframeQuat> r_prev(tr.rotations.begin() + static_cast<std::ptrdiff_t>(rf),
                                         tr.rotations.begin() + static_cast<std::ptrdiff_t>(rl));
        for (usize i = 1; i + 1 < r_prev.size(); ++i) {
            const Quat c = r_prev[i].value;
            const Quat sum = align(r_prev[i - 1].value, c) + 2.0f * c + align(r_prev[i + 1].value, c);
            tr.rotations[rf + i].value = glm::normalize(sum);
        }
    }
}

[[nodiscard]] f32 remap_time(f32 t, f32 t0, f32 t1, f32 speed) noexcept {
    if (t <= t0) return t;
    if (t <= t1) return t0 + (t - t0) / speed;
    return t + (t1 - t0) * (1.0f / speed - 1.0f);
}

} // namespace

Vec3 sample_vec3_keys(std::span<const KeyframeVec3> keys, f32 t, const Vec3& bind) noexcept {
    if (keys.empty()) return bind;
    if (t <= keys.front().time) return keys.front().value;
    if (t >= keys.back().time) return keys.back().value;
    const auto it = std::upper_bound(keys.begin(), keys.end(), t, [](f32 v, const KeyframeVec3& k) { return v < k.time; });
    const auto& b = *it;
    const auto& a = *(it - 1);
    const f32 s = (t - a.time) / (b.time - a.time);
    return a.value + (b.value - a.value) * s;
}

Quat sample_quat_keys(std::span<const KeyframeQuat> keys, f32 t, const Quat& bind) noexcept {
    if (keys.empty()) return bind;
    if (t <= keys.front().time) return glm::normalize(keys.front().value);
    if (t >= keys.back().time) return glm::normalize(keys.back().value);
    const auto it = std::upper_bound(keys.begin(), keys.end(), t, [](f32 v, const KeyframeQuat& k) { return v < k.time; });
    const Quat b = it->value;
    const Quat a = (it - 1)->value;
    const f32 s = (t - (it - 1)->time) / (it->time - (it - 1)->time);
    const Quat bb = align(b, a);
    return glm::normalize(a * (1.0f - s) + bb * s);
}

namespace {

template <class V, class ToVec, class FromVec>
void bridge_impl(std::span<V> values, usize a, usize b, ToVec to_vec, FromVec from_vec) noexcept {
    if (b >= values.size() || b <= a + 1u) return;
    const Vec3 pa = to_vec(values[a]);
    const Vec3 pb = to_vec(values[b]);
    const Vec3 prev = a > 0 ? to_vec(values[a - 1u]) : pa;
    const Vec3 next = b + 1u < values.size() ? to_vec(values[b + 1u]) : pb;
    const f32 n = static_cast<f32>(b - a);
    const Vec3 m0 = (pa - prev) * n;
    const Vec3 m1 = (next - pb) * n;
    for (usize i = a + 1u; i < b; ++i) {
        const f32 s = static_cast<f32>(i - a) / n;
        const f32 s2 = s * s;
        const f32 s3 = s2 * s;
        values[i] = from_vec((2.0f * s3 - 3.0f * s2 + 1.0f) * pa + (s3 - 2.0f * s2 + s) * m0 +
                             (-2.0f * s3 + 3.0f * s2) * pb + (s3 - s2) * m1);
    }
}

} // namespace

void bridge_sequence(std::span<Vec3> values, usize a, usize b) noexcept {
    bridge_impl(values, a, b, [](const Vec3& v) { return v; }, [](const Vec3& v) { return v; });
}

void bridge_sequence(std::span<Quat> values, usize a, usize b) noexcept {
    if (b >= values.size() || b <= a + 1u) return;
    const Quat base = glm::normalize(values[a]);
    const Quat inv = glm::conjugate(base);
    bridge_impl(values, a, b, [&](const Quat& q) { return log_quat(inv * glm::normalize(q)); },
                [&](const Vec3& r) { return glm::normalize(base * exp_quat(r)); });
}

usize clip_key_count(const ClipDesc& clip) noexcept {
    usize n = 0;
    for (const auto& tr : clip.tracks) n += tr.translations.size() + tr.rotations.size() + tr.scales.size();
    return n;
}

f32 clip_edit_weight(const ClipEditOp& op, f32 t) noexcept {
    if (op.blend == "ramp_hold") {
        if (t <= op.t0) return 0.0f;
        return smoothstep01((t - op.t0) / (op.t1 - op.t0));
    }
    if (t < op.t0 - kTimeEps || t > op.t1 + kTimeEps) return 0.0f;
    if (op.blend == "step") return 1.0f;
    const f32 b = std::clamp(op.blend_sec, 0.0f, 0.5f * (op.t1 - op.t0));
    if (b <= kTimeEps) return 1.0f;
    return (std::min)(smoothstep01((t - op.t0) / b), smoothstep01((op.t1 - t) / b));
}

Result<ClipDesc> apply_clip_edit(std::span<const JointDesc> skeleton, const ClipDesc& clip_in, const ClipEditOp& op) {
    if (!(clip_in.duration_sec > 0.0f) || !(clip_in.duration_sec <= kMaxEditClipDurationSec)) {
        return make_error(ErrorCode::InvalidArgument, "Clip duration must be in (0, 600] s for editing.");
    }
    if (clip_key_count(clip_in) > kMaxEditClipKeys) {
        return make_error(ErrorCode::InvalidArgument, "Clip has more than 4194304 keys.");
    }
    if (skeleton.empty() || skeleton.size() > 1024) {
        return make_error(ErrorCode::InvalidArgument, "Clip edit skeleton must have 1..1024 joints.");
    }
    if (clip_in.tracks.size() > skeleton.size()) {
        return make_error(ErrorCode::InvalidArgument, "Clip has more tracks than skeleton joints.");
    }
    ClipDesc clip = clip_in;
    clip.tracks.resize(skeleton.size());
    for (auto& tr : clip.tracks) {
        normalize_keys(tr.translations, clip.duration_sec);
        normalize_keys(tr.rotations, clip.duration_sec);
        normalize_keys(tr.scales, clip.duration_sec);
    }
    if (!(op.fps > 0.0f && op.fps <= 240.0f)) {
        return make_error(ErrorCode::InvalidArgument, "Clip edit fps must be in (0, 240].", op.op);
    }
    auto win = edit_window(op, clip.duration_sec);
    if (!win) return std::unexpected(win.error());

    if (op.op == "retime") {
        if (!(op.speed >= 0.05f && op.speed <= 20.0f)) {
            return make_error(ErrorCode::InvalidArgument, "retime speed must be in [0.05, 20].");
        }
        const std::vector<f32> bounds{win->t0, win->t1};
        for (usize j = 0; j < clip.tracks.size(); ++j) {
            JointTrack& tr = clip.tracks[j];
            const JointDesc& bind = skeleton[j];
            // Exact keys at the segment ends keep the curve outside the segment unchanged.
            for (const f32 t : bounds) {
                const auto insert = [t](auto& keys, auto value) {
                    const auto it = std::lower_bound(keys.begin(), keys.end(), t, [](const auto& k, f32 v) { return k.time < v; });
                    if (it == keys.end() || std::abs(it->time - t) > kTimeEps) keys.insert(it, {t, value});
                };
                if (!tr.translations.empty()) insert(tr.translations, sample_vec3_keys(tr.translations, t, bind.translation));
                if (!tr.rotations.empty()) insert(tr.rotations, sample_quat_keys(tr.rotations, t, bind.rotation));
                if (!tr.scales.empty()) insert(tr.scales, sample_vec3_keys(tr.scales, t, bind.scale));
            }
            for (auto& k : tr.translations) k.time = remap_time(k.time, win->t0, win->t1, op.speed);
            for (auto& k : tr.rotations) k.time = remap_time(k.time, win->t0, win->t1, op.speed);
            for (auto& k : tr.scales) k.time = remap_time(k.time, win->t0, win->t1, op.speed);
        }
        clip.duration_sec = remap_time(clip.duration_sec, win->t0, win->t1, op.speed);
        if (!(clip.duration_sec <= kMaxEditClipDurationSec)) {
            return make_error(ErrorCode::InvalidArgument, "retime would make the clip longer than 600 s.");
        }
        return clip;
    }

    const bool is_smooth = op.op == "smooth";
    const bool is_bridge = op.op == "bridge";
    const bool is_rotate = op.op == "rotate_delta";
    const bool is_translate = op.op == "translate_delta";
    if (!is_smooth && !is_bridge && !is_rotate && !is_translate) {
        return make_error(ErrorCode::InvalidArgument,
                          "Unknown clip edit op (smooth, bridge, rotate_delta, translate_delta, retime): " + op.op);
    }
    auto joints = target_joints(skeleton, op, is_smooth || is_bridge);
    if (!joints) return std::unexpected(joints.error());
    if (is_bridge) {
        const auto times = grid(win->t0, win->t1, op.fps);
        if (auto b = key_budget(clip, *joints, times, true, true); !b) return std::unexpected(b.error());
        if (times.size() < 3u) return make_error(ErrorCode::InvalidArgument, "bridge window needs a key inside t0..t1.");
        const f32 step = 1.0f / op.fps;
        for (const usize j : *joints) {
            auto& tr = clip.tracks[j];
            const auto copy_t = tr.translations;
            const auto copy_r = tr.rotations;
            const Vec3 bind_t = skeleton[j].translation;
            const Quat bind_r = skeleton[j].rotation;
            bridge_keys<KeyframeVec3, Vec3>(tr.translations, times, step, clip.duration_sec,
                                            [&](f32 t) { return sample_vec3_keys(copy_t, t, bind_t); });
            bridge_keys<KeyframeQuat, Quat>(tr.rotations, times, step, clip.duration_sec,
                                            [&](f32 t) { return sample_quat_keys(copy_r, t, bind_r); });
        }
        return clip;
    }
    if (is_smooth) {
        if (op.passes == 0 || op.passes > 64) return make_error(ErrorCode::InvalidArgument, "smooth passes must be 1..64.");
        const auto times = grid(win->t0, win->t1, op.fps);
        if (auto b = key_budget(clip, *joints, times, true, true); !b) return std::unexpected(b.error());
        for (const usize j : *joints) smooth_track(clip.tracks[j], skeleton[j], times, op.passes);
        return clip;
    }
    if (op.blend != "bump" && op.blend != "ramp_hold" && op.blend != "step") {
        return make_error(ErrorCode::InvalidArgument, "blend must be bump, ramp_hold or step.");
    }
    if (!std::isfinite(op.blend_sec) || op.blend_sec < 0.0f) {
        return make_error(ErrorCode::InvalidArgument, "blend_sec must be finite and >= 0.");
    }
    ClipEditOp eff = op;
    eff.t0 = win->t0;
    eff.t1 = win->t1;
    // ramp_hold keeps the offset to the end of the clip: resample through the end.
    const f32 dense_end = op.blend == "ramp_hold" ? clip.duration_sec : win->t1;
    const auto times = grid(win->t0, dense_end, op.fps);
    if (auto b = key_budget(clip, std::span<const usize>(&joints->front(), 1), times, is_translate, is_rotate); !b) {
        return std::unexpected(b.error());
    }
    const usize j = joints->front();
    JointTrack& tr = clip.tracks[j];
    if (is_rotate) {
        const Vec3 axis(op.axis[0], op.axis[1], op.axis[2]);
        const f32 len = finite3(op.axis) ? glm::length(axis) : 0.0f;
        if (!(len > 1e-6f) || !std::isfinite(op.angle_deg) || std::abs(op.angle_deg) > 360.0f) {
            return make_error(ErrorCode::InvalidArgument, "rotate_delta needs a non-zero axis and |angle_deg| <= 360.");
        }
        const Vec3 n = axis / len;
        const Quat bind = skeleton[j].rotation;
        densify(tr.rotations, times, [&, copy = tr.rotations](f32 t) { return sample_quat_keys(copy, t, bind); });
        for (auto& k : tr.rotations) {
            const f32 w = clip_edit_weight(eff, k.time);
            if (w != 0.0f) k.value = glm::normalize(glm::angleAxis(glm::radians(op.angle_deg * w), n) * k.value);
        }
        return clip;
    }
    if (!finite3(op.offset) || glm::length(Vec3(op.offset[0], op.offset[1], op.offset[2])) > 100.0f) {
        return make_error(ErrorCode::InvalidArgument, "translate_delta offset must be finite and at most 100 m.");
    }
    const Vec3 offset(op.offset[0], op.offset[1], op.offset[2]);
    const Vec3 bind = skeleton[j].translation;
    densify(tr.translations, times, [&, copy = tr.translations](f32 t) { return sample_vec3_keys(copy, t, bind); });
    for (auto& k : tr.translations) k.value += offset * clip_edit_weight(eff, k.time);
    return clip;
}

Result<ClipDesc> apply_clip_edits(std::span<const JointDesc> skeleton, ClipDesc clip, std::span<const ClipEditOp> ops) {
    for (const ClipEditOp& op : ops) {
        auto next = apply_clip_edit(skeleton, clip, op);
        if (!next) return std::unexpected(next.error());
        clip = std::move(*next);
    }
    return clip;
}

} // namespace yr::animation
