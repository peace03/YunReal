#include "camera_frame_math.hpp"

#include <algorithm>
#include <chrono>

namespace yr::scene {

namespace frameqa {

namespace {

constexpr std::array<std::array<int, 2>, 12> kEdges{{{0, 1}, {1, 3}, {3, 2}, {2, 0}, {4, 5}, {5, 7},
                                                      {7, 6}, {6, 4}, {0, 4}, {1, 5}, {2, 6}, {3, 7}}};

[[nodiscard]] f64 clamp1(f64 v) { return std::clamp(v, -1.0, 1.0); }

} // namespace

std::optional<NdcRect> project_box(const FrameQaPose& pose,
                                   const Basis& basis,
                                   f64 aspect,
                                   const FrameQaBox& box) {
    const f64 near_z = (std::max)(static_cast<f64>(pose.near_plane), 1e-3);
    const f64 tan_half = std::tan(0.5 * pose.fov_deg * kDeg);
    const V3 origin = to_v3(pose.position);
    std::array<V3, 8> cam{};
    for (int i = 0; i < 8; ++i) {
        const V3 corner{(i & 1) ? box.max[0] : box.min[0], (i & 2) ? box.max[1] : box.min[1],
                        (i & 4) ? box.max[2] : box.min[2]};
        const V3 d = sub(corner, origin);
        cam[static_cast<usize>(i)] = {dot(d, basis.right), dot(d, basis.up), dot(d, basis.fwd)};
    }
    std::array<V3, 20> pts{};
    usize n = 0;
    for (const auto& c : cam) {
        if (c[2] >= near_z) {
            pts[n++] = c;
        }
    }
    for (const auto& e : kEdges) {
        const V3& a = cam[static_cast<usize>(e[0])];
        const V3& b = cam[static_cast<usize>(e[1])];
        if ((a[2] >= near_z) != (b[2] >= near_z)) {
            const f64 t = (near_z - a[2]) / (b[2] - a[2]);
            pts[n++] = {a[0] + t * (b[0] - a[0]), a[1] + t * (b[1] - a[1]), near_z};
        }
    }
    if (n == 0) {
        return std::nullopt;
    }
    NdcRect r{1e300, 1e300, -1e300, -1e300};
    for (usize i = 0; i < n; ++i) {
        const f64 nx = pts[i][0] / (pts[i][2] * tan_half * aspect);
        const f64 ny = pts[i][1] / (pts[i][2] * tan_half);
        r.x0 = (std::min)(r.x0, nx);
        r.x1 = (std::max)(r.x1, nx);
        r.y0 = (std::min)(r.y0, ny);
        r.y1 = (std::max)(r.y1, ny);
    }
    return r;
}

f64 clipped_area_fraction(const NdcRect& r) {
    const f64 w = clamp1(r.x1) - clamp1(r.x0);
    const f64 h = clamp1(r.y1) - clamp1(r.y0);
    return (std::max)(w, 0.0) * (std::max)(h, 0.0) / 4.0;
}

f64 distance_to_box(const V3& p, const FrameQaBox& box) {
    f64 sq = 0.0;
    for (usize i = 0; i < 3; ++i) {
        const f64 d = (std::max)({static_cast<f64>(box.min[i]) - p[i], 0.0, p[i] - box.max[i]});
        sq += d * d;
    }
    return std::sqrt(sq);
}

V3 push_out_of_box(const V3& p, const FrameQaBox& box, f64 clearance) {
    const f64 dist = distance_to_box(p, box);
    if (dist >= clearance) {
        return p;
    }
    V3 out = p;
    if (dist > 1e-9) {
        // Outside the box: move along the line from the nearest box point.
        V3 nearest = p;
        for (usize i = 0; i < 3; ++i) {
            nearest[i] = std::clamp(p[i], static_cast<f64>(box.min[i]), static_cast<f64>(box.max[i]));
        }
        for (usize i = 0; i < 3; ++i) {
            out[i] = nearest[i] + (p[i] - nearest[i]) / dist * clearance;
        }
        return out;
    }
    // Inside: leave through the nearest face.
    usize best_axis = 0;
    f64 best_move = 1e300;
    bool to_max = false;
    for (usize i = 0; i < 3; ++i) {
        const f64 to_hi = box.max[i] - p[i];
        const f64 to_lo = p[i] - box.min[i];
        if (to_hi < best_move) {
            best_move = to_hi;
            best_axis = i;
            to_max = true;
        }
        if (to_lo < best_move) {
            best_move = to_lo;
            best_axis = i;
            to_max = false;
        }
    }
    out[best_axis] = to_max ? box.max[best_axis] + clearance : box.min[best_axis] - clearance;
    return out;
}

ShotDiagnosis diagnose_shot(const FrameQaScene& scene,
                            const FrameQaOptions& options,
                            const FrameQaPose& pose,
                            u32 index) {
    ShotDiagnosis out;
    out.shot.index = index;
    const Basis basis = basis_of(pose.rotation_euler_deg);
    const f64 aspect = options.aspect;
    const f64 limit_ndc = 1.0 - 2.0 * options.framing_margin;
    const auto fail = [&](std::string code, std::string metric, f64 value, f64 limit, std::string target) {
        out.failures.push_back(FrameQaFailure{.shot = index,
                                              .code = std::move(code),
                                              .metric = std::move(metric),
                                              .value = value,
                                              .limit = limit,
                                              .target = std::move(target)});
    };

    // Framing of each target and the union of the visible ones.
    NdcRect uni{1e300, 1e300, -1e300, -1e300};
    bool any_visible = false;
    f64 worst_margin = 1e9;
    for (const FrameQaBox& target : scene.targets) {
        const auto rect = project_box(pose, basis, aspect, target);
        const bool inside_frame = rect && rect->x1 > -1.0 && rect->x0 < 1.0 && rect->y1 > -1.0 && rect->y0 < 1.0;
        if (!inside_frame) {
            fail("target_out_of_frame", "visible_area_fraction", 0.0, 0.0, target.id);
            worst_margin = (std::min)(worst_margin, -1.0);
            continue;
        }
        any_visible = true;
        uni.x0 = (std::min)(uni.x0, rect->x0);
        uni.x1 = (std::max)(uni.x1, rect->x1);
        uni.y0 = (std::min)(uni.y0, rect->y0);
        uni.y1 = (std::max)(uni.y1, rect->y1);
        const f64 margin = (std::min)({rect->x0 + 1.0, 1.0 - rect->x1, rect->y0 + 1.0, 1.0 - rect->y1}) / 2.0;
        worst_margin = (std::min)(worst_margin, margin);
        if (rect->x0 < -limit_ndc || rect->x1 > limit_ndc || rect->y0 < -limit_ndc || rect->y1 > limit_ndc) {
            fail("framing_margin", "edge_margin", margin, options.framing_margin, target.id);
        }
    }
    out.shot.min_edge_margin = static_cast<f32>(worst_margin > 1e8 ? 0.0 : worst_margin);
    if (any_visible) {
        const f64 coverage = clipped_area_fraction(uni);
        out.shot.screen_coverage = static_cast<f32>(coverage);
        out.shot.headroom = static_cast<f32>((1.0 - uni.y1) / 2.0);
        if (coverage < options.min_coverage) {
            fail("coverage_low", "screen_coverage", coverage, options.min_coverage, {});
        } else if (coverage > options.max_coverage) {
            fail("coverage_high", "screen_coverage", coverage, options.max_coverage, {});
        }
    }

    // Camera sphere against terrain and boxes.
    const f64 clearance = (std::max)(static_cast<f64>(options.near_clearance), static_cast<f64>(pose.near_plane));
    const V3 p = to_v3(pose.position);
    f64 nearest = 99.0;
    if (scene.terrain_height) {
        if (const auto h = scene.terrain_height(pose.position[0], pose.position[2])) {
            const f64 gap = p[1] - *h;
            nearest = (std::min)(nearest, gap);
            if (gap < clearance) {
                fail("near_penetration_terrain", "clearance_m", gap, clearance, {});
            }
        }
    }
    for (const FrameQaBox& box : scene.obstacles) {
        const f64 d = distance_to_box(p, box);
        nearest = (std::min)(nearest, d);
        if (d < clearance) {
            fail("near_penetration_entity", "clearance_m", d, clearance, box.id);
        }
    }
    out.shot.camera_clearance_m = static_cast<f32>(nearest);

    out.shot.horizon_roll_deg = static_cast<f32>(std::asin(std::clamp(basis.right[1], -1.0, 1.0)) / kDeg);
    if (std::abs(out.shot.horizon_roll_deg) > options.max_horizon_roll_deg) {
        fail("horizon_roll", "horizon_roll_deg", std::abs(out.shot.horizon_roll_deg),
             options.max_horizon_roll_deg, {});
    }
    out.shot.passed = out.failures.empty();
    return out;
}

} // namespace frameqa

namespace {

void add_spans(std::vector<FrameQaSpan>& spans,
               const std::vector<FrameQaFailure>& failures,
               bool near_codes) {
    const auto wanted = [&](const std::string& code) {
        return near_codes ? code.starts_with("near_penetration")
                          : (code == "target_out_of_frame" || code == "framing_margin");
    };
    for (const FrameQaFailure& f : failures) { // failures are in shot order
        if (!wanted(f.code)) {
            continue;
        }
        const auto open = std::ranges::find_if(spans, [&](const FrameQaSpan& s) {
            return s.code == f.code && s.target == f.target && s.last + 1 == f.shot;
        });
        if (open != spans.end()) {
            open->last = f.shot;
        } else if (const auto same = std::ranges::find_if(spans, [&](const FrameQaSpan& s) {
                       return s.code == f.code && s.target == f.target && s.last == f.shot;
                   });
                   same == spans.end()) {
            spans.push_back(FrameQaSpan{.first = f.shot, .last = f.shot, .code = f.code, .target = f.target});
        }
    }
}

[[nodiscard]] Result<void> validate(const FrameQaScene& scene,
                                    const std::vector<FrameQaPose>& poses,
                                    const FrameQaOptions& o) {
    const auto finite3 = [](const std::array<f32, 3>& a) {
        return std::isfinite(a[0]) && std::isfinite(a[1]) && std::isfinite(a[2]);
    };
    if (poses.empty() || poses.size() > kMaxFrameQaShots) {
        return make_error(ErrorCode::InvalidArgument, "Frame QA needs 1-256 camera poses.");
    }
    if (scene.targets.empty() || scene.targets.size() > kMaxFrameQaTargets ||
        scene.obstacles.size() > kMaxFrameQaObstacles) {
        return make_error(ErrorCode::InvalidArgument, "Frame QA needs 1-64 targets and at most 8192 obstacles.");
    }
    if (!(o.framing_margin >= 0.0f && o.framing_margin <= 0.5f) || !(o.near_clearance >= 0.0f) ||
        !std::isfinite(o.near_clearance) || !(o.aspect > 0.1f && o.aspect < 10.0f) ||
        !(o.min_coverage >= 0.0f && o.min_coverage < o.max_coverage && o.max_coverage <= 1.0f) ||
        !(o.max_horizon_roll_deg >= 0.0f)) {
        return make_error(ErrorCode::InvalidArgument,
                          "Frame QA options are out of range (framing_margin 0..0.5, near_clearance >= 0).");
    }
    for (const FrameQaPose& p : poses) {
        if (!finite3(p.position) || !finite3(p.rotation_euler_deg) || !(p.fov_deg > 1.0f && p.fov_deg < 170.0f) ||
            !(p.near_plane > 0.0f)) {
            return make_error(ErrorCode::InvalidArgument, "A camera pose is not finite or has a bad fov / near plane.");
        }
    }
    for (const auto* list : {&scene.targets, &scene.obstacles}) {
        for (const FrameQaBox& b : *list) {
            if (!finite3(b.min) || !finite3(b.max)) {
                return make_error(ErrorCode::InvalidArgument, "A box is not finite: " + b.id);
            }
        }
    }
    return {};
}

} // namespace

Result<FrameQaReport> run_frame_qa(const FrameQaScene& scene,
                                   const std::vector<FrameQaPose>& poses,
                                   const FrameQaOptions& options) {
    if (auto r = validate(scene, poses, options); !r) {
        return std::unexpected(r.error());
    }
    const auto start = std::chrono::steady_clock::now();
    FrameQaReport report;
    report.shots.reserve(poses.size());
    for (u32 i = 0; i < poses.size(); ++i) {
        auto diag = frameqa::diagnose_shot(scene, options, poses[i], i);
        const bool failed = !diag.shot.passed;
        report.shots.push_back(diag.shot);
        for (auto& f : diag.failures) {
            report.failures.push_back(std::move(f));
        }
        if (failed && options.suggest) {
            report.fixes.push_back(frameqa::suggest_fix(scene, options, poses[i], i));
        }
    }
    report.passed = report.failures.empty();
    add_spans(report.out_of_frame_spans, report.failures, false);
    add_spans(report.near_penetration_spans, report.failures, true);
    report.eval_ms = std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now() - start).count();
    return report;
}

} // namespace yr::scene
