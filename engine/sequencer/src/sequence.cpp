// Item 239 (Phase G2-c): evaluation of a sequence at a time (see sequence.hpp). Pure functions only.
#include "yunreal/sequencer/sequence.hpp"

#include "yunreal/camera/lens.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstddef>

namespace yr::sequencer {

namespace {

[[nodiscard]] Vec3 vec(const Vec3Array& a) { return {a[0], a[1], a[2]}; }

[[nodiscard]] f32 ease(const std::string& mode, f32 u) {
    if (mode == "linear") return u;
    if (mode == "step") return u >= 1.0f ? 1.0f : 0.0f;
    if (mode == "in") return u * u;
    if (mode == "out") return u * (2.0f - u);
    return u * u * (3.0f - 2.0f * u);
}

/// a -> b along the short way round.
[[nodiscard]] f32 lerp_angle(f32 a, f32 b, f32 w) { return a + std::remainder(b - a, 360.0f) * w; }

/// Focus moves evenly in dioptres, like a lens barrel. 0 = no focus.
[[nodiscard]] f32 lerp_focus(f32 a, f32 b, f32 w) {
    if (!(a > 0.0f) || !(b > 0.0f)) return w < 0.5f ? a : b;
    return 1.0f / (1.0f / a + (1.0f / b - 1.0f / a) * w);
}

/// 0 = no depth of field: the change happens in the middle.
[[nodiscard]] f32 lerp_set(f32 a, f32 b, f32 w) { return a > 0.0f && b > 0.0f ? a + (b - a) * w : w < 0.5f ? a : b; }

struct Segment {
    usize a = 0;
    usize b = 0;
    f32 w = 0.0f;                          ///< eased weight of b
};

template <typename Keys>
[[nodiscard]] Segment find_segment(const Keys& keys, f64 t) {
    if (t <= keys.front().t) return {};
    if (t >= keys.back().t) return {keys.size() - 1, keys.size() - 1, 0.0f};
    usize b = 1;
    while (static_cast<f64>(keys[b].t) <= t) ++b;
    const f64 span = static_cast<f64>(keys[b].t) - keys[b - 1].t;
    return {b - 1, b, ease(keys[b - 1].ease, static_cast<f32>((t - keys[b - 1].t) / span))};
}

template <typename Keys>
[[nodiscard]] Vec3 position_at(const Keys& keys, const Segment& s, bool spline) {
    const Vec3 p1 = vec(keys[s.a].position);
    const Vec3 p2 = vec(keys[s.b].position);
    if (!spline || s.a == s.b) return p1 + (p2 - p1) * s.w;
    // Catmull-Rom; the end tangents mirror the neighbouring key.
    const Vec3 p0 = s.a > 0 ? vec(keys[s.a - 1].position) : p1 * 2.0f - p2;
    const Vec3 p3 = s.b + 1 < keys.size() ? vec(keys[s.b + 1].position) : p2 * 2.0f - p1;
    const f32 u = s.w;
    return 0.5f * (2.0f * p1 + (p2 - p0) * u + (2.0f * p0 - 5.0f * p1 + 4.0f * p2 - p3) * (u * u) +
                   (3.0f * p1 - p0 - 3.0f * p2 + p3) * (u * u * u));
}

[[nodiscard]] ShotState eval_shot(const Sequence& s, u32 index, f64 t) {
    const CameraShot& shot = s.camera[index];
    const Segment seg = find_segment(shot.keys, std::clamp(t, static_cast<f64>(shot.start_s), static_cast<f64>(shot.end_s)) - shot.start_s);
    const CameraKey& a = shot.keys[seg.a];
    const CameraKey& b = shot.keys[seg.b];
    return {.index = index,
            .pose = {.position = position_at(shot.keys, seg, shot.path == "spline"),
                     .yaw_deg = lerp_angle(a.yaw_deg, b.yaw_deg, seg.w),
                     .pitch_deg = a.pitch_deg + (b.pitch_deg - a.pitch_deg) * seg.w,
                     .fov_deg = a.fov_deg + (b.fov_deg - a.fov_deg) * seg.w,
                     .roll_deg = lerp_angle(a.roll_deg, b.roll_deg, seg.w),
                     .focal_mm = lerp_set(a.focal_mm, b.focal_mm, seg.w),
                     .f_stop = lerp_set(a.f_stop, b.f_stop, seg.w),
                     .focus_m = lerp_focus(a.focus_m, b.focus_m, seg.w)}};
}

[[nodiscard]] CameraState eval_camera(const Sequence& s, f64 t) {
    CameraState out;
    for (u32 i = 0; i < s.camera.size() && static_cast<f64>(s.camera[i].start_s) <= t; ++i) {
        out.active = true;
        out.shot.index = i;
    }
    if (!out.active) return out;
    const u32 i = out.shot.index;
    out.shot = eval_shot(s, i, t);
    const f64 into = t - s.camera[i].start_s;
    if (into < s.camera[i].blend_in_s) {
        out.blend = ease("smooth", static_cast<f32>(into / s.camera[i].blend_in_s));
        if (i > 0) out.from = eval_shot(s, i - 1, t);
    }
    return out;
}

[[nodiscard]] f32 clip_time(const AnimationClip& a, f64 t) {
    return a.clip_start_s + static_cast<f32>((std::min(t, static_cast<f64>(a.end_s)) - a.start_s) * a.speed);
}

void eval_animation(const Sequence& s, f64 t, std::vector<AnimationState>& out) {
    for (usize i = 0; i < s.animation.size(); ++i) {
        const AnimationClip& a = s.animation[i];
        if (a.start_s > t || (t >= a.end_s && !a.hold && !(a.end_s >= s.duration_s && t <= a.end_s))) continue;
        // Sorted by start: a later clip of the entity that has started replaces this one.
        const auto replaced = std::ranges::any_of(s.animation.begin() + static_cast<std::ptrdiff_t>(i) + 1, s.animation.end(),
                                                  [&](const AnimationClip& n) { return n.entity == a.entity && n.start_s <= t; });
        if (replaced) continue;
        AnimationState st{.entity = a.entity, .clip = a.clip, .time_s = clip_time(a, t), .loop = a.loop};
        const f64 into = t - a.start_s;
        if (into < a.blend_in_s) {
            for (usize j = i; j-- > 0;) {
                const AnimationClip& p = s.animation[j];
                if (p.entity != a.entity) continue;
                if (p.hold || p.end_s >= a.start_s - 1.0e-4f) {
                    st.from_clip = p.clip;
                    st.from_time_s = clip_time(p, t);
                    st.from_loop = p.loop;
                    st.blend = ease("smooth", static_cast<f32>(into / a.blend_in_s));
                }
                break;
            }
        }
        out.push_back(std::move(st));
    }
}

template <typename T, typename Get, typename Mix>
[[nodiscard]] std::optional<T> eval_channel(const std::vector<LightKey>& keys, f64 t, Get get, Mix mix) {
    const LightKey* a = nullptr;
    const LightKey* b = nullptr;
    for (const LightKey& k : keys) {
        if (!get(k)) continue;
        if (k.t <= t) {
            a = &k;
        } else {
            b = &k;
            break;
        }
    }
    if (a == nullptr) return std::nullopt; // before the first key: the scene value
    if (b == nullptr) return *get(*a);
    const f32 u = static_cast<f32>((t - a->t) / (static_cast<f64>(b->t) - a->t));
    return mix(*get(*a), *get(*b), ease(a->ease, u));
}

/// The end of the sequence still shows / plays what runs up to it.
[[nodiscard]] bool in_span(f32 start, f32 end, f32 duration, f64 t) {
    return t >= start && (t < end || (end >= duration && t <= end));
}

class Hasher {
public:
    void add(f64 v) { bits(std::bit_cast<u64>(v == 0.0 ? 0.0 : v)); }
    void add(const Vec3& v) { add(v.x); add(v.y); add(v.z); }
    void add(const CameraPose& p) {
        add(p.position); add(p.yaw_deg); add(p.pitch_deg); add(p.fov_deg);
        // Only when used: the hashes of sequences without lens keys stay what they were.
        for (const f32 v : {p.roll_deg, p.focal_mm, p.f_stop, p.focus_m}) {
            if (v != 0.0f) add(v);
        }
    }
    void add(const std::string& s) {
        bits(s.size());
        for (const char c : s) byte(static_cast<u8>(c));
    }
    void bits(u64 v) {
        for (int i = 0; i < 8; ++i) byte(static_cast<u8>(v >> (8 * i)));
    }
    [[nodiscard]] u64 value() const { return h_; }

private:
    void byte(u8 b) { h_ = (h_ ^ b) * 1099511628211ull; }
    u64 h_ = 14695981039346656037ull;
};

} // namespace

f64 quantize_time(const Sequence& s, f64 t) noexcept {
    if (!std::isfinite(t)) return 0.0;
    return std::round(std::clamp(t, 0.0, static_cast<f64>(s.duration_s)) * 1.0e6) / 1.0e6;
}

SequenceState evaluate(const Sequence& s, f64 time) {
    SequenceState out;
    out.t = quantize_time(s, time);
    const f64 t = out.t;
    out.camera = eval_camera(s, t);
    eval_animation(s, t, out.animation);
    for (const TransformTrack& tr : s.transforms) {
        if (tr.keys.empty() || t < tr.keys.front().t) continue;
        const Segment seg = find_segment(tr.keys, t);
        const Vec3Array& a = tr.keys[seg.a].rotation_euler_deg;
        const Vec3Array& b = tr.keys[seg.b].rotation_euler_deg;
        out.transforms.push_back({.entity = tr.entity,
                                  .position = position_at(tr.keys, seg, tr.path == "spline"),
                                  .rotation_euler_deg = {lerp_angle(a[0], b[0], seg.w), lerp_angle(a[1], b[1], seg.w),
                                                         lerp_angle(a[2], b[2], seg.w)}});
    }
    for (u32 i = 0; i < s.dialogue.size(); ++i) {
        const DialogueCue& d = s.dialogue[i];
        if (!in_span(d.start_s, d.end_s, s.duration_s, t)) continue;
        const f32 into = static_cast<f32>(t - d.start_s);
        out.dialogue.push_back({.index = i, .time_s = into});
        if (!d.voice.empty()) {
            out.audio.push_back({.key = 0x10000u + i, .clip = d.voice, .entity = d.speaker, .time_s = into, .volume = d.volume});
        }
    }
    for (u32 i = 0; i < s.audio.size(); ++i) {
        const AudioCue& a = s.audio[i];
        if (!in_span(a.start_s, a.end_s, s.duration_s, t)) continue;
        const f32 into = static_cast<f32>(t - a.start_s);
        const f32 left = static_cast<f32>(a.end_s - t);
        f32 gain = a.volume;
        if (into < a.fade_in_s) gain *= into / a.fade_in_s;
        if (left < a.fade_out_s) gain *= std::max(left, 0.0f) / a.fade_out_s;
        out.audio.push_back({.key = i, .clip = a.clip, .entity = a.entity, .time_s = a.clip_start_s + into,
                             .volume = gain, .loop = a.loop});
    }
    for (const LightTrack& l : s.lights) {
        LightState st{.entity = l.entity,
                      .intensity = eval_channel<f32>(l.keys, t, [](const LightKey& k) -> const std::optional<f32>& { return k.intensity; },
                                                     [](f32 a, f32 b, f32 w) { return a + (b - a) * w; }),
                      .color = eval_channel<Vec3Array>(
                          l.keys, t, [](const LightKey& k) -> const std::optional<Vec3Array>& { return k.color; },
                          [](const Vec3Array& a, const Vec3Array& b, f32 w) {
                              return Vec3Array{a[0] + (b[0] - a[0]) * w, a[1] + (b[1] - a[1]) * w, a[2] + (b[2] - a[2]) * w};
                          })};
        if (st.intensity || st.color) out.lights.push_back(std::move(st));
    }
    return out;
}

u64 state_hash(const SequenceState& s) noexcept {
    Hasher h;
    h.add(s.t);
    h.bits(s.camera.active ? 1u : 0u);
    if (s.camera.active) {
        h.bits(s.camera.shot.index);
        h.add(s.camera.shot.pose);
        h.add(s.camera.blend);
        h.bits(s.camera.from ? 1u + s.camera.from->index : 0u);
        if (s.camera.from) h.add(s.camera.from->pose);
    }
    h.bits(s.animation.size());
    for (const AnimationState& a : s.animation) {
        h.add(a.entity);
        h.add(a.clip);
        h.add(a.time_s);
        h.add(a.from_clip);
        h.add(a.from_time_s);
        h.add(a.blend);
    }
    h.bits(s.transforms.size());
    for (const TransformState& t : s.transforms) {
        h.add(t.entity);
        h.add(t.position);
        h.add(t.rotation_euler_deg);
    }
    h.bits(s.dialogue.size());
    for (const DialogueState& d : s.dialogue) {
        h.bits(d.index);
        h.add(d.time_s);
    }
    h.bits(s.audio.size());
    for (const AudioState& a : s.audio) {
        h.bits(a.key);
        h.add(a.time_s);
        h.add(a.volume);
    }
    h.bits(s.lights.size());
    for (const LightState& l : s.lights) {
        h.add(l.entity);
        h.add(l.intensity.value_or(-1.0f));
        const Vec3Array c = l.color.value_or(Vec3Array{-1.0f, -1.0f, -1.0f});
        h.add(vec(c));
    }
    return h.value();
}

CameraPose blend_pose(const CameraPose& a, const CameraPose& b, f32 w) noexcept {
    return {.position = a.position + (b.position - a.position) * w,
            .yaw_deg = lerp_angle(a.yaw_deg, b.yaw_deg, w),
            .pitch_deg = a.pitch_deg + (b.pitch_deg - a.pitch_deg) * w,
            .fov_deg = a.fov_deg + (b.fov_deg - a.fov_deg) * w,
            .roll_deg = lerp_angle(a.roll_deg, b.roll_deg, w),
            .focal_mm = 0.0f,
            .f_stop = lerp_set(a.f_stop, b.f_stop, w),
            .focus_m = lerp_focus(a.focus_m, b.focus_m, w)};
}

CameraPose resolve_camera(const Sequence& seq, const SequenceState& s, const CameraPose& base,
                          const PositionLookup& lookup, f32 aspect) {
    if (!s.camera.active) return base;
    const auto aim = [&](const ShotState& st) {
        CameraPose pose = st.pose;
        if (pose.focal_mm > 0.0f) pose.fov_deg = camera::vertical_fov_deg(pose.focal_mm, aspect);
        const CameraShot& shot = seq.camera[st.index];
        if (shot.look_at.empty()) return pose;
        std::optional<Vec3> at;
        for (const TransformState& t : s.transforms) {
            if (t.entity == shot.look_at) at = t.position;
        }
        if (!at && lookup) at = lookup(shot.look_at);
        if (!at) return pose;
        const Vec3 d = *at + vec(shot.look_offset) - pose.position;
        const f32 flat = std::sqrt(d.x * d.x + d.z * d.z);
        if (flat < 1.0e-4f && std::abs(d.y) < 1.0e-4f) return pose;
        if (flat >= 1.0e-4f) pose.yaw_deg = glm::degrees(std::atan2(-d.x, -d.z));
        pose.pitch_deg = glm::degrees(std::atan2(d.y, flat));
        return pose;
    };
    const CameraPose to = aim(s.camera.shot);
    if (s.camera.blend >= 1.0f) return to;
    return blend_pose(s.camera.from ? aim(*s.camera.from) : base, to, s.camera.blend);
}

std::string subtitle_text(const DialogueCue& cue, std::string_view locale) {
    if (cue.text.empty()) return {};
    for (const std::string& want : {std::string(locale), std::string(locale.substr(0, locale.find_first_of("-_"))), std::string("en")}) {
        if (const auto it = cue.text.find(want); it != cue.text.end()) return it->second;
    }
    return cue.text.begin()->second;
}

} // namespace yr::sequencer
