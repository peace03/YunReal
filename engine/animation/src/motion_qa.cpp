#include "motion_qa_internal.hpp"

#include <algorithm>
#include <cmath>
#include <optional>
#include <span>

namespace yr::animation {

namespace motion_detail {

std::vector<std::pair<u32, u32>> runs(const std::vector<u8>& flag, u32 gap) {
    std::vector<std::pair<u32, u32>> out;
    for (u32 f = 0; f < flag.size(); ++f) {
        if (!flag[f]) continue;
        if (!out.empty() && f <= out.back().second + gap + 1u) {
            out.back().second = f;
        } else {
            out.emplace_back(f, f);
        }
    }
    return out;
}

bool impact_exempt(const MotionQaOptions& o, f32 t0, f32 t1, std::string& label) {
    for (const auto& im : o.impacts) {
        if (t1 >= im.time_sec - im.radius_sec && t0 <= im.time_sec + im.radius_sec) {
            label = "impact" + (im.label.empty() ? std::string() : ":" + im.label);
            return true;
        }
    }
    return false;
}

namespace {

/// Rotation vector (axis * angle, radians) of a unit quaternion, shortest arc.
[[nodiscard]] Vec3 rotation_vector(Quat q) {
    if (q.w < 0.0f) q = -q;
    const Vec3 v(q.x, q.y, q.z);
    const f32 s = glm::length(v);
    if (s < 1e-9f) return v * 2.0f;
    return v * (2.0f * std::atan2(s, q.w) / s);
}

[[nodiscard]] bool ignored(const MotionQaOptions& o, const std::string& name) {
    return std::ranges::find(o.ignore_joints, name) != o.ignore_joints.end();
}

[[nodiscard]] bool is_ancestor(const MotionSamples& s, i32 ancestor, i32 joint) {
    for (i32 p = joint; p >= 0; p = s.parents[static_cast<usize>(p)]) {
        if (p == ancestor) return true;
    }
    return false;
}

/// Adds a span (exempt when it overlaps an impact window) and returns whether it is a failure.
bool add_span(const Ctx& c, MotionQaReport& r, MotionSpan span) {
    span.t0 = c.time(span.frame_begin);
    span.t1 = c.time(span.frame_end);
    std::string label;
    if (impact_exempt(c.o, span.t0, span.t1, label)) {
        span.exempt = true;
        span.exempt_reason = label;
    }
    const bool failure = !span.exempt;
    r.spans.push_back(std::move(span));
    return failure;
}

/// Frames [lo, hi] of the contact phase holding [fb, fe]: a patch that crosses a touchdown or
/// lift-off moves a planted foot and trades the defect for a slide or a balance error.
[[nodiscard]] std::pair<u32, u32> phase_bounds(const Ctx& c, u32 fb, u32 fe) {
    const auto changed = [&](u32 f) {
        return std::ranges::any_of(c.contact, [f](const std::vector<u8>& pc) { return pc[f] != pc[f - 1u]; });
    };
    u32 lo = 0;
    for (u32 f = fb; f > 0; --f) {
        if (changed(f)) {
            lo = f;
            break;
        }
    }
    u32 hi = c.frames - 1u;
    for (u32 f = fe + 1u; f < c.frames; ++f) {
        if (changed(f)) {
            hi = f - 1u;
            break;
        }
    }
    return {lo, (std::max)(hi, fe)};
}

/// Smoothing strong enough for a spike `ratio` times over the limit: binomial passes give a
/// Gaussian of variance passes/2 frames^2, and the spike's second difference falls with sigma^3.
[[nodiscard]] ClipEditOp smooth_patch(const Ctx& c, const std::string& joint, u32 fb, u32 fe, f64 ratio) {
    const f32 sigma = std::clamp(static_cast<f32>(std::cbrt((std::max)(ratio, 1.0))) * 1.5f, 1.5f, 8.0f);
    const u32 passes = static_cast<u32>(std::ceil(2.0f * sigma * sigma));
    const u32 pad = static_cast<u32>(std::ceil(3.0f * sigma)) + 1u;
    const auto [lo, hi] = phase_bounds(c, fb, fe);
    const u32 b = (std::max)(fb > pad ? fb - pad : 0u, lo);
    const u32 e = (std::min)(fe + pad, hi);
    return {.op = "smooth", .joint = joint, .t0 = c.time(b), .t1 = c.time(e), .passes = passes, .fps = c.s.fps};
}

/// |d omega / dt| per frame (0 at the clip ends) of one joint's local rotation sequence.
[[nodiscard]] std::vector<f64> angular_accel(const std::vector<Quat>& seq, f32 fps) {
    const usize n = seq.size();
    std::vector<f64> accel(n, 0.0);
    if (n < 3u) return accel;
    std::vector<Vec3> omega(n - 1u);
    for (usize f = 0; f + 1 < n; ++f) omega[f] = rotation_vector(seq[f + 1] * glm::conjugate(seq[f])) * fps;
    for (usize f = 1; f + 1 < n; ++f) accel[f] = glm::length(omega[f] - omega[f - 1]) * fps;
    return accel;
}

/// Shortest "bridge" over the popping span [fb, fe] that, replayed on the sampled rotations,
/// keeps the angular acceleration under 90 % of the limit; grows inside the contact phase.
[[nodiscard]] std::optional<ClipEditOp> bridge_patch(const Ctx& c, const std::vector<Quat>& seq, usize j, u32 fb, u32 fe) {
    const auto [lo, hi] = phase_bounds(c, fb, fe);
    const f64 target = 0.9 * c.o.popping_accel_limit;
    for (u32 grow = 1; grow <= 15u; ++grow) {
        const u32 a = (std::max)(fb > grow ? fb - grow : 0u, lo);
        const u32 b = (std::min)(fe + grow, hi);
        if (b <= a + 1u) continue;
        std::vector<Quat> trial = seq;
        bridge_sequence(std::span<Quat>(trial), a, b);
        const auto accel = angular_accel(trial, c.s.fps);
        f64 peak = 0.0;
        for (u32 f = a > 0 ? a - 1u : 0u; f <= (std::min)(b + 1u, c.frames - 1u); ++f) {
            if (!c.near_transition[f]) peak = (std::max)(peak, accel[f]);
        }
        if (peak <= target) return ClipEditOp{.op = "bridge", .joint = c.s.joint_names[j], .t0 = c.time(a), .t1 = c.time(b), .fps = c.s.fps};
        if (a == lo && b == hi) break;
    }
    return std::nullopt;
}

void check_popping(const Ctx& c, MotionQaReport& r, std::vector<MotionSpan>& pops) {
    for (usize j = 0; j < c.joints; ++j) {
        if (ignored(c.o, c.s.joint_names[j])) continue;
        std::vector<Quat> seq(c.frames);
        for (u32 f = 0; f < c.frames; ++f) seq[f] = c.s.local_rotations[f * c.joints + j];
        const std::vector<f64> accel = angular_accel(seq, c.s.fps);
        std::vector<u8> flag(c.frames, 0);
        for (u32 f = 1; f + 1 < c.frames; ++f) {
            if (c.near_transition[f]) continue;
            r.max_angular_accel = (std::max)(r.max_angular_accel, accel[f]);
            flag[f] = accel[f] > c.o.popping_accel_limit ? 1u : 0u;
        }
        for (const auto& [b, e] : runs(flag, 2)) {
            f64 peak = 0.0;
            for (u32 f = b; f <= e; ++f) peak = (std::max)(peak, accel[f]);
            MotionSpan span{.kind = "popping", .target = c.s.joint_names[j], .frame_begin = b, .frame_end = e,
                            .peak = peak, .limit = c.o.popping_accel_limit};
            if (add_span(c, r, span)) {
                pops.push_back(r.spans.back());
                auto patch = bridge_patch(c, seq, j, b, e);
                r.suggested_edits.push_back(patch ? std::move(*patch)
                                                  : smooth_patch(c, c.s.joint_names[j], b, e, peak / c.o.popping_accel_limit));
            }
        }
    }
}

void check_jerk(const Ctx& c, MotionQaReport& r, const std::vector<MotionSpan>& pops) {
    const f64 inv_dt3 = static_cast<f64>(c.s.fps) * c.s.fps * c.s.fps;
    for (usize j = 0; j < c.joints; ++j) {
        if (ignored(c.o, c.s.joint_names[j])) continue;
        std::vector<u8> flag(c.frames, 0);
        std::vector<f64> jerk(c.frames, 0.0);
        for (u32 f = 1; f + 2 < c.frames; ++f) {
            const Vec3 d = c.pos(f + 2, j) - 3.0f * c.pos(f + 1, j) + 3.0f * c.pos(f, j) - c.pos(f - 1, j);
            const u32 at = f + 1u; // centred between f and f + 1; credited to the later frame
            jerk[at] = static_cast<f64>(glm::length(d)) * inv_dt3;
            if (c.near_transition[at] || c.near_transition[f]) continue;
            r.max_jerk = (std::max)(r.max_jerk, jerk[at]);
            flag[at] = jerk[at] > c.o.jerk_limit ? 1u : 0u;
        }
        for (const auto& [b, e] : runs(flag, 2)) {
            // A rotation pop of an ancestor already explains this jerk.
            const bool explained = std::ranges::any_of(pops, [&](const MotionSpan& p) {
                const auto pj = std::ranges::find(c.s.joint_names, p.target) - c.s.joint_names.begin();
                return is_ancestor(c.s, static_cast<i32>(pj), static_cast<i32>(j)) && b <= p.frame_end + 3u &&
                       p.frame_begin <= e + 3u;
            });
            if (explained) continue;
            f64 peak = 0.0;
            for (u32 f = b; f <= e; ++f) peak = (std::max)(peak, jerk[f]);
            MotionSpan span{.kind = "jerk", .target = c.s.joint_names[j], .frame_begin = b, .frame_end = e,
                            .peak = peak, .limit = c.o.jerk_limit};
            if (add_span(c, r, span)) {
                // Position jerk comes from any ancestor channel: smooth the whole window.
                r.suggested_edits.push_back(smooth_patch(c, "", b, e, std::sqrt(peak / c.o.jerk_limit)));
            }
        }
    }
}

[[nodiscard]] Result<void> validate(const MotionSamples& s, const MotionQaOptions& o) {
    const usize j = s.joint_names.size();
    // Bound both factors before multiplying: j <= 1024 and frames <= 144001 cannot overflow usize.
    if (j == 0 || j > kMaxMotionJoints || s.frame_count > kMaxMotionFrames ||
        static_cast<usize>(s.frame_count) * j > kMaxMotionJointFrames) {
        return make_error(ErrorCode::InvalidArgument, "Motion samples exceed the joint / frame limits (1024 joints, "
                                                      "144001 frames, 4194304 joint-frames).");
    }
    const usize n = static_cast<usize>(s.frame_count) * j;
    if (s.parents.size() != j || s.local_rotations.size() != n || s.model_positions.size() != n ||
        s.model_rotations.size() != n) {
        return make_error(ErrorCode::InvalidArgument, "Motion samples are inconsistent (joints x frames).");
    }
    if (s.frame_count < 4 || !(s.fps >= 1.0f && s.fps <= 240.0f)) {
        return make_error(ErrorCode::InvalidArgument, "Motion QA needs at least 4 frames and fps in [1, 240].");
    }
    if (std::ranges::find(s.parents, -1) == s.parents.end()) {
        return make_error(ErrorCode::InvalidArgument, "Motion samples have no root joint.");
    }
    for (usize i = 0; i < j; ++i) {
        if (s.parents[i] < -1 || s.parents[i] >= static_cast<i32>(j) || s.parents[i] == static_cast<i32>(i)) {
            return make_error(ErrorCode::InvalidArgument, "Motion samples have an invalid parent index.");
        }
    }
    const auto positive = [](f32 v) { return std::isfinite(v) && v > 0.0f; };
    if (!positive(o.popping_accel_limit) || !positive(o.jerk_limit) || !positive(o.slide_speed_mps) ||
        !positive(o.contact_height_m) || !std::isfinite(o.slide_min_dist_m) || o.slide_min_dist_m < 0.0f ||
        !std::isfinite(o.support_margin_m) || o.support_margin_m < 0.0f || !std::isfinite(o.foot_half_width_m) ||
        o.foot_half_width_m < 0.0f || !std::isfinite(o.drift_min_sec) || o.drift_min_sec < 0.0f ||
        !std::isfinite(o.contact_guard_sec) || o.contact_guard_sec < 0.0f ||
        (o.ground_height && !std::isfinite(*o.ground_height))) {
        return make_error(ErrorCode::InvalidArgument, "Motion QA limits must be finite (and positive where required).");
    }
    if (o.feet.size() > kMaxMotionOptionList || o.impacts.size() > kMaxMotionOptionList ||
        o.ignore_joints.size() > kMaxMotionOptionList) {
        return make_error(ErrorCode::InvalidArgument, "feet, impacts and ignore_joints hold at most 256 entries each.");
    }
    for (const auto& foot : o.feet) {
        if (foot.joints.size() > kMaxMotionJoints) {
            return make_error(ErrorCode::InvalidArgument, "A foot lists more than 1024 joints.");
        }
    }
    for (const auto& im : o.impacts) {
        if (!std::isfinite(im.time_sec) || !std::isfinite(im.radius_sec) || im.radius_sec < 0.0f) {
            return make_error(ErrorCode::InvalidArgument, "Impact windows need finite time and radius >= 0.");
        }
    }
    for (const auto& p : s.model_positions) {
        if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z)) {
            return make_error(ErrorCode::InvalidArgument, "Motion samples contain non-finite positions.");
        }
    }
    return {};
}

} // namespace

} // namespace motion_detail

Result<MotionQaReport> analyze_motion(const MotionSamples& samples, const MotionQaOptions& options) {
    using namespace motion_detail;
    if (auto v = validate(samples, options); !v) return std::unexpected(v.error());
    Ctx c{.s = samples, .o = options};
    c.joints = samples.joint_names.size();
    c.frames = samples.frame_count;
    c.dt = 1.0f / samples.fps;
    c.root = static_cast<i32>(std::ranges::find(samples.parents, -1) - samples.parents.begin());
    MotionQaReport r{.frame_count = c.frames, .fps = samples.fps};
    if (auto b = build_contacts(c, r.notes); !b) return std::unexpected(b.error());
    r.ground_height = c.ground;
    for (usize f = 0; f < c.foot_names.size(); ++f) {
        MotionFootStats st{.name = c.foot_names[f]};
        std::vector<u8> any(c.frames, 0);
        for (usize p = 0; p < c.point_joint.size(); ++p) {
            if (c.foot_of_point[p] != static_cast<i32>(f)) continue;
            for (u32 k = 0; k < c.frames; ++k) any[k] = any[k] || c.contact[p][k];
        }
        st.contact_ratio = static_cast<f32>(std::ranges::count(any, u8{1})) / static_cast<f32>(c.frames);
        st.contact_spans = static_cast<u32>(runs(any, 0).size());
        r.feet.push_back(std::move(st));
    }

    std::vector<MotionSpan> pops;
    if (options.check_popping) check_popping(c, r, pops);
    if (options.check_jerk) check_jerk(c, r, pops);
    if (options.check_slide && !c.point_joint.empty()) check_slide(c, r);
    if (options.check_drift && !c.point_joint.empty()) check_drift(c, r);

    std::ranges::stable_sort(r.spans, [](const MotionSpan& a, const MotionSpan& b) {
        if (a.exempt != b.exempt) return !a.exempt;
        return a.frame_begin < b.frame_begin;
    });
    r.exempt_count = static_cast<u32>(std::ranges::count_if(r.spans, [](const MotionSpan& s) { return s.exempt; }));
    r.passed = r.exempt_count == r.spans.size();
    return r;
}

} // namespace yr::animation
