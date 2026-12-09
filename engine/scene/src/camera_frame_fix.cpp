// Suggested camera poses for failing shots: re-aim at the subjects, move along the current view
// direction until the margin and coverage limits hold, then lift the camera out of terrain / boxes.

#include "camera_frame_math.hpp"

#include <algorithm>
#include <functional>

namespace yr::scene::frameqa {

namespace {

struct Subject {
    FrameQaBox box; ///< union of the targets
    V3 center{};
    f64 radius = 1.0;
};

[[nodiscard]] Subject subject_of(const std::vector<FrameQaBox>& targets) {
    Subject s;
    s.box.min = {1e30f, 1e30f, 1e30f};
    s.box.max = {-1e30f, -1e30f, -1e30f};
    for (const FrameQaBox& t : targets) {
        for (usize i = 0; i < 3; ++i) {
            s.box.min[i] = (std::min)(s.box.min[i], t.min[i]);
            s.box.max[i] = (std::max)(s.box.max[i], t.max[i]);
        }
    }
    f64 sq = 0.0;
    for (usize i = 0; i < 3; ++i) {
        s.center[i] = 0.5 * (static_cast<f64>(s.box.min[i]) + s.box.max[i]);
        const f64 half = 0.5 * (static_cast<f64>(s.box.max[i]) - s.box.min[i]);
        sq += half * half;
    }
    s.radius = (std::max)(std::sqrt(sq), 0.05);
    return s;
}

[[nodiscard]] V3 normalized(V3 v) {
    const f64 len = std::sqrt(dot(v, v));
    if (!(len > 1e-9) || !std::isfinite(len)) {
        return {0.0, 0.3, 0.954};
    }
    return {v[0] / len, v[1] / len, v[2] / len};
}

/// Pose at `center + dir * d`, looking at the center with zero roll.
[[nodiscard]] FrameQaPose pose_at(const V3& center, const V3& dir, f64 d, const FrameQaPose& like) {
    FrameQaPose p = like;
    p.position = {static_cast<f32>(center[0] + dir[0] * d), static_cast<f32>(center[1] + dir[1] * d),
                  static_cast<f32>(center[2] + dir[2] * d)};
    p.rotation_euler_deg = {static_cast<f32>(std::asin(std::clamp(-dir[1], -1.0, 1.0)) / kDeg),
                            static_cast<f32>(std::atan2(dir[0], dir[2]) / kDeg), 0.0f};
    return p;
}

/// Smallest d in [lo, hi] with ok(d), `ok` being monotone (false .. true). nullopt if ok(hi) fails.
[[nodiscard]] std::optional<f64> smallest_true(f64 lo, f64 hi, const std::function<bool(f64)>& ok) {
    if (!ok(hi)) {
        return std::nullopt;
    }
    if (ok(lo)) {
        return lo;
    }
    for (int i = 0; i < 32; ++i) {
        const f64 mid = 0.5 * (lo + hi);
        (ok(mid) ? hi : lo) = mid;
    }
    return hi;
}

[[nodiscard]] V3 depenetrate(const FrameQaScene& scene, const FrameQaPose& like, const FrameQaOptions& o, V3 p) {
    const f64 clearance = (std::max)(static_cast<f64>(o.near_clearance), static_cast<f64>(like.near_plane)) * 1.25 + 0.02;
    for (int pass = 0; pass < 3; ++pass) {
        if (scene.terrain_height) {
            if (const auto h = scene.terrain_height(static_cast<f32>(p[0]), static_cast<f32>(p[2]))) {
                p[1] = (std::max)(p[1], static_cast<f64>(*h) + clearance);
            }
        }
        for (const FrameQaBox& box : scene.obstacles) {
            p = push_out_of_box(p, box, clearance);
        }
    }
    return p;
}

} // namespace

FrameQaFix suggest_fix(const FrameQaScene& scene,
                       const FrameQaOptions& o,
                       const FrameQaPose& pose,
                       u32 index) {
    FrameQaFix fix{.shot = index, .pose = pose, .resolved = false};
    const Subject subject = subject_of(scene.targets);
    const f64 aspect = o.aspect;
    const f64 limit_ndc = 1.0 - 2.0 * o.framing_margin;

    const auto metrics_at = [&](const V3& dir, f64 d) {
        const FrameQaPose p = pose_at(subject.center, dir, d, pose);
        return project_box(p, basis_of(p.rotation_euler_deg), aspect, subject.box);
    };
    const auto margin_ok = [&](const V3& dir, f64 d) {
        const auto r = metrics_at(dir, d);
        return r && r->x0 >= -limit_ndc && r->x1 <= limit_ndc && r->y0 >= -limit_ndc && r->y1 <= limit_ndc;
    };
    const auto coverage = [&](const V3& dir, f64 d) {
        const auto r = metrics_at(dir, d);
        return r ? clipped_area_fraction(*r) : 0.0;
    };

    V3 dir = normalized(sub(to_v3(pose.position), subject.center));
    const f64 cmax = o.max_coverage * 0.95;
    const f64 cmin = o.min_coverage * 1.3;
    FrameQaPose best = pose;
    bool have_candidate = false;
    for (int iter = 0; iter < 6; ++iter) {
        const f64 far = subject.radius * 4096.0;
        const auto d_fit = smallest_true(subject.radius * 0.05, far, [&](f64 d) { return margin_ok(dir, d); });
        if (!d_fit) {
            break;
        }
        f64 d = *d_fit * 1.08;
        if (const auto d_cap = smallest_true(*d_fit, far, [&](f64 x) { return coverage(dir, x) <= cmax; })) {
            d = (std::max)(d, *d_cap);
        }
        if (coverage(dir, d) < cmin) {
            d = (std::max)(*d_fit, d / 1.08); // too small a subject for the 8% slack: take the tight fit
        }
        const V3 aim_pos{subject.center[0] + dir[0] * d, subject.center[1] + dir[1] * d,
                         subject.center[2] + dir[2] * d};
        const V3 moved = depenetrate(scene, pose, o, aim_pos);
        best = pose_at(subject.center, dir, d, pose);
        have_candidate = true;
        const f64 shift = std::abs(moved[0] - aim_pos[0]) + std::abs(moved[1] - aim_pos[1]) +
                          std::abs(moved[2] - aim_pos[2]);
        if (shift < 1e-6) {
            break;
        }
        dir = normalized(sub(moved, subject.center));
    }
    if (have_candidate) {
        fix.pose = best;
        fix.resolved = diagnose_shot(scene, o, best, index).failures.empty();
    }
    return fix;
}

} // namespace yr::scene::frameqa
