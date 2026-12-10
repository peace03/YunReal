// Contacts, foot slide and centre-of-mass drift out of the support polygon (motion QA).

#include "motion_qa_internal.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <limits>
#include <numbers>

namespace yr::animation::motion_detail {

namespace {

constexpr f32 kMaxRestHeight = 0.15f; // a contact point lower than ground + this can touch the ground

[[nodiscard]] std::string lower(std::string s) {
    std::ranges::transform(s, s.begin(), [](char ch) { return static_cast<char>(std::tolower(static_cast<unsigned char>(ch))); });
    return s;
}

/// "left" / "right" / "" from common suffix / prefix conventions.
[[nodiscard]] std::string side_of(const std::string& n) {
    const auto has = [&](std::string_view a, std::string_view b) {
        return n.ends_with(a) || n.starts_with(b) || n.find(std::string(a) + "_") != std::string::npos;
    };
    if (n.find("left") != std::string::npos || has("_l", "l_") || n.ends_with(".l")) return "left";
    if (n.find("right") != std::string::npos || has("_r", "r_") || n.ends_with(".r")) return "right";
    return {};
}

[[nodiscard]] bool is_contact_name(const std::string& n) {
    return n.find("foot") != std::string::npos || n.find("ankle") != std::string::npos ||
           n.find("toe") != std::string::npos || n.find("ball") != std::string::npos;
}

[[nodiscard]] Vec2 xz(const Vec3& p) { return {p.x, p.z}; }
[[nodiscard]] f32 cross2(Vec2 o, Vec2 a, Vec2 b) { return (a.x - o.x) * (b.y - o.y) - (a.y - o.y) * (b.x - o.x); }

/// Andrew's monotone chain, counter-clockwise, no collinear points.
[[nodiscard]] std::vector<Vec2> convex_hull(std::vector<Vec2> p) {
    std::ranges::sort(p, [](Vec2 a, Vec2 b) { return a.x < b.x || (a.x == b.x && a.y < b.y); });
    if (p.size() < 3) return p;
    std::vector<Vec2> h(2 * p.size());
    usize k = 0;
    for (usize i = 0; i < p.size(); ++i) {
        while (k >= 2 && cross2(h[k - 2], h[k - 1], p[i]) <= 0.0f) --k;
        h[k++] = p[i];
    }
    for (usize i = p.size() - 1, t = k + 1; i > 0; --i) {
        while (k >= t && cross2(h[k - 2], h[k - 1], p[i - 1]) <= 0.0f) --k;
        h[k++] = p[i - 1];
    }
    h.resize(k - 1);
    return h;
}

[[nodiscard]] Vec2 closest_on_segment(Vec2 p, Vec2 a, Vec2 b) {
    const Vec2 ab = b - a;
    const f32 l2 = glm::dot(ab, ab);
    const f32 t = l2 > 1e-12f ? std::clamp(glm::dot(p - a, ab) / l2, 0.0f, 1.0f) : 0.0f;
    return a + ab * t;
}

/// Distance from p to the polygon (0 inside) and the nearest polygon point.
[[nodiscard]] std::pair<f32, Vec2> outside_distance(const std::vector<Vec2>& hull, Vec2 p) {
    if (hull.size() >= 3) {
        bool inside = true;
        for (usize i = 0; i < hull.size(); ++i) inside = inside && cross2(hull[i], hull[(i + 1) % hull.size()], p) >= 0.0f;
        if (inside) return {0.0f, p};
    }
    f32 best = std::numeric_limits<f32>::max();
    Vec2 nearest = hull.front();
    for (usize i = 0; i < hull.size(); ++i) {
        const Vec2 q = closest_on_segment(p, hull[i], hull[(i + 1) % hull.size()]);
        const f32 d = glm::length(p - q);
        if (d < best) {
            best = d;
            nearest = q;
        }
    }
    return {best, nearest};
}

struct Com {
    Vec3 all{0.0f};
    f32 mass = 0.0f;
};

/// Segment-length weighted midpoints of the bones (uniform density); `subtree` limits the bones.
[[nodiscard]] Com centre_of_mass(const Ctx& c, u32 f, const std::vector<u8>* subtree) {
    Com out;
    for (usize j = 0; j < c.joints; ++j) {
        const i32 p = c.s.parents[j];
        if (p < 0 || (subtree && !(*subtree)[j])) continue;
        const Vec3 a = c.pos(f, j);
        const Vec3 b = c.pos(f, static_cast<usize>(p));
        const f32 w = glm::length(a - b);
        out.all += (a + b) * (0.5f * w);
        out.mass += w;
    }
    if (out.mass > 0.0f) out.all /= out.mass;
    return out;
}

[[nodiscard]] std::vector<u8> subtree_of(const Ctx& c, i32 top, bool include_top) {
    std::vector<u8> in(c.joints, 0);
    for (usize j = 0; j < c.joints; ++j) {
        for (i32 p = static_cast<i32>(j); p >= 0; p = c.s.parents[static_cast<usize>(p)]) {
            if (p == top) {
                in[j] = (include_top || static_cast<i32>(j) != top) ? 1u : 0u;
                break;
            }
        }
    }
    return in;
}

[[nodiscard]] i32 balance_joint(const Ctx& c) {
    if (!c.o.balance_joint.empty()) {
        const auto it = std::ranges::find(c.s.joint_names, c.o.balance_joint);
        return it == c.s.joint_names.end() ? -1 : static_cast<i32>(it - c.s.joint_names.begin());
    }
    i32 best = -1;
    f32 best_mass = 0.0f;
    for (usize j = 0; j < c.joints; ++j) {
        if (c.s.parents[j] != c.root) continue;
        const auto sub = subtree_of(c, static_cast<i32>(j), true);
        if (std::ranges::any_of(c.point_joint, [&](i32 pj) { return sub[static_cast<usize>(pj)] != 0; })) continue;
        const f32 m = centre_of_mass(c, 0, &sub).mass;
        if (m > best_mass) {
            best_mass = m;
            best = static_cast<i32>(j);
        }
    }
    return best;
}

} // namespace

Result<void> build_contacts(Ctx& c, std::vector<std::string>& notes) {
    if (!c.o.feet.empty()) {
        for (const auto& foot : c.o.feet) {
            c.foot_names.push_back(foot.name);
            for (const auto& jn : foot.joints) {
                const auto it = std::ranges::find(c.s.joint_names, jn);
                if (it == c.s.joint_names.end()) return make_error(ErrorCode::NotFound, "Unknown foot joint: " + jn);
                c.point_joint.push_back(static_cast<i32>(it - c.s.joint_names.begin()));
                c.foot_of_point.push_back(static_cast<i32>(c.foot_names.size() - 1));
            }
        }
    } else {
        for (usize j = 0; j < c.joints; ++j) {
            const std::string n = lower(c.s.joint_names[j]);
            if (!is_contact_name(n)) continue;
            std::string side = side_of(n);
            if (side.empty()) side = "foot";
            auto it = std::ranges::find(c.foot_names, side);
            if (it == c.foot_names.end()) {
                c.foot_names.push_back(side);
                it = c.foot_names.end() - 1;
            }
            c.point_joint.push_back(static_cast<i32>(j));
            c.foot_of_point.push_back(static_cast<i32>(it - c.foot_names.begin()));
        }
    }
    c.near_transition.assign(c.frames, 0);
    if (c.point_joint.empty()) {
        notes.emplace_back("no foot joints found: foot_slide and com_drift skipped (set feet)");
        return {};
    }
    std::vector<f32> lowest(c.point_joint.size(), std::numeric_limits<f32>::max());
    for (usize p = 0; p < c.point_joint.size(); ++p) {
        for (u32 f = 0; f < c.frames; ++f) lowest[p] = (std::min)(lowest[p], c.pos(f, static_cast<usize>(c.point_joint[p])).y);
    }
    c.ground = c.o.ground_height.value_or(*std::ranges::min_element(lowest));
    const u32 guard = static_cast<u32>(std::ceil(c.o.contact_guard_sec * c.s.fps));
    c.contact.assign(c.point_joint.size(), std::vector<u8>(c.frames, 0));
    for (usize p = 0; p < c.point_joint.size(); ++p) {
        if (lowest[p] > c.ground + kMaxRestHeight) continue; // never reaches the ground
        const f32 limit = (std::max)(lowest[p], c.ground) + c.o.contact_height_m;
        for (u32 f = 0; f < c.frames; ++f) {
            c.contact[p][f] = c.pos(f, static_cast<usize>(c.point_joint[p])).y <= limit ? 1u : 0u;
        }
        for (u32 f = 1; f < c.frames; ++f) {
            if (c.contact[p][f] == c.contact[p][f - 1]) continue;
            const u32 b = f - 1 > guard ? f - 1 - guard : 0u;
            const u32 e = (std::min)(f + guard, c.frames - 1u);
            for (u32 k = b; k <= e; ++k) c.near_transition[k] = 1u;
        }
    }
    return {};
}

void check_slide(const Ctx& c, MotionQaReport& r) {
    struct Candidate {
        u32 b, e, ext_b, ext_e;
        f32 travel;
        Vec2 shift;
    };
    std::vector<std::vector<Candidate>> per_foot(c.foot_names.size());
    for (usize p = 0; p < c.point_joint.size(); ++p) {
        const usize j = static_cast<usize>(c.point_joint[p]);
        for (const auto& [cb, ce] : runs(c.contact[p], 0)) {
            if (ce == cb) continue;
            std::vector<f32> speed(ce - cb, 0.0f); // segment f -> f + 1, f in [cb, ce)
            std::vector<u8> moving(c.frames, 0);
            for (u32 f = cb; f < ce; ++f) {
                speed[f - cb] = glm::length(xz(c.pos(f + 1, j)) - xz(c.pos(f, j))) * c.s.fps;
                moving[f] = speed[f - cb] > c.o.slide_speed_mps ? 1u : 0u;
            }
            for (const auto& [mb, me] : runs(moving, 1)) {
                f32 path = 0.0f;
                for (u32 f = mb; f <= me; ++f) path += speed[f - cb] / c.s.fps;
                if (path < c.o.slide_min_dist_m) continue;
                u32 eb = mb, ee = me; // patch extents: while the point still creeps
                while (eb > cb && speed[eb - 1 - cb] > 0.25f * c.o.slide_speed_mps) --eb;
                while (ee + 1 < ce && speed[ee + 1 - cb] > 0.25f * c.o.slide_speed_mps) ++ee;
                const Vec2 shift = xz(c.pos(ee + 1, j)) - xz(c.pos(eb, j));
                per_foot[static_cast<usize>(c.foot_of_point[p])].push_back({mb, me + 1, eb, ee + 1, path, shift});
            }
        }
    }
    const i32 root = c.root;
    for (usize f = 0; f < per_foot.size(); ++f) {
        auto& list = per_foot[f];
        std::ranges::sort(list, [](const Candidate& a, const Candidate& b) { return a.b < b.b; });
        for (usize i = 0; i < list.size();) {
            Candidate best = list[i];
            u32 b = list[i].b, e = list[i].e;
            usize k = i + 1;
            for (; k < list.size() && list[k].b <= e; ++k) { // same slide seen by another contact point
                e = (std::max)(e, list[k].e);
                if (list[k].travel > best.travel) best = list[k];
            }
            i = k;
            r.max_slide_m = (std::max)(r.max_slide_m, static_cast<f64>(best.travel));
            MotionSpan span{.kind = "foot_slide", .target = c.foot_names[f], .frame_begin = b, .frame_end = e,
                            .t0 = c.time(b), .t1 = c.time(e), .peak = best.travel, .limit = c.o.slide_min_dist_m};
            std::string label;
            if (impact_exempt(c.o, span.t0, span.t1, label)) {
                span.exempt = true;
                span.exempt_reason = label;
            } else {
                // Cancel the planted point's drift with the opposite root translation, held after.
                r.suggested_edits.push_back({.op = "translate_delta", .joint = c.s.joint_names[static_cast<usize>(root)],
                                             .t0 = c.time(best.ext_b), .t1 = c.time(best.ext_e),
                                             .offset = {-best.shift.x, 0.0f, -best.shift.y}, .blend = "ramp_hold",
                                             .fps = c.s.fps});
            }
            r.spans.push_back(std::move(span));
        }
    }
}

void check_drift(const Ctx& c, MotionQaReport& r) {
    std::vector<u8> flag(c.frames, 0);
    std::vector<f32> dist(c.frames, 0.0f);
    std::vector<Vec2> toward(c.frames, Vec2(0.0f));
    const f32 w = c.o.foot_half_width_m;
    for (u32 f = 0; f < c.frames; ++f) {
        std::vector<Vec2> pts;
        for (usize p = 0; p < c.point_joint.size(); ++p) {
            if (!c.contact[p][f]) continue;
            const Vec2 q = xz(c.pos(f, static_cast<usize>(c.point_joint[p])));
            for (const Vec2 o : {Vec2(-w, -w), Vec2(w, -w), Vec2(w, w), Vec2(-w, w)}) pts.push_back(q + o);
        }
        if (pts.empty()) continue; // airborne: no support polygon
        const Vec2 com = xz(centre_of_mass(c, f, nullptr).all);
        const auto [d, nearest] = outside_distance(convex_hull(std::move(pts)), com);
        dist[f] = d;
        toward[f] = d > 1e-6f ? (nearest - com) / d : Vec2(0.0f);
        r.max_drift_m = (std::max)(r.max_drift_m, static_cast<f64>(d));
        flag[f] = d > c.o.support_margin_m ? 1u : 0u;
    }
    const u32 min_frames = (std::max)(1u, static_cast<u32>(std::ceil(c.o.drift_min_sec * c.s.fps)));
    const i32 bj = balance_joint(c);
    for (const auto& [b, e] : runs(flag, 1)) {
        if (e - b + 1u < min_frames) continue;
        u32 peak_f = b;
        for (u32 f = b; f <= e; ++f) peak_f = dist[f] > dist[peak_f] ? f : peak_f;
        MotionSpan span{.kind = "com_drift", .target = "com", .frame_begin = b, .frame_end = e, .t0 = c.time(b),
                        .t1 = c.time(e), .peak = dist[peak_f], .limit = c.o.support_margin_m};
        std::string label;
        if (impact_exempt(c.o, span.t0, span.t1, label)) {
            span.exempt = true;
            span.exempt_reason = label;
        } else if (bj >= 0 && c.s.parents[static_cast<usize>(bj)] >= 0) {
            // Lean the balance joint's subtree back toward the polygon (rotation about its origin).
            const auto sub = subtree_of(c, bj, false);
            const Com all = centre_of_mass(c, peak_f, nullptr);
            const Com upper = centre_of_mass(c, peak_f, &sub);
            const f32 share = all.mass > 0.0f ? upper.mass / all.mass : 0.0f;
            const Vec3 pivot = c.pos(peak_f, static_cast<usize>(bj));
            const Vec3 d3(toward[peak_f].x, 0.0f, toward[peak_f].y);
            const Vec3 rel = upper.all - pivot;
            const f32 h_up = rel.y;
            const f32 h_d = glm::dot(rel, d3);
            const f32 radius = std::sqrt(h_up * h_up + h_d * h_d);
            const f32 shift = share > 1e-3f ? (dist[peak_f] - 0.5f * c.o.support_margin_m) / share : 0.0f;
            if (radius > 1e-4f && shift > 0.0f) {
                const f32 phi = std::atan2(h_d, h_up);
                const f32 theta = (std::min)(std::asin((std::min)(1.0f, (h_d + shift) / radius)) - phi,
                                             80.0f * std::numbers::pi_v<f32> / 180.0f);
                const Vec3 axis_model = glm::normalize(glm::cross(Vec3(0.0f, 1.0f, 0.0f), d3));
                const Quat parent_rot = c.s.model_rotations[peak_f * c.joints + static_cast<usize>(c.s.parents[static_cast<usize>(bj)])];
                const Vec3 axis = glm::conjugate(parent_rot) * axis_model;
                // Smoothstep ramp: peak angular acceleration 6 * theta / blend^2, kept at half the limit.
                const f32 blend = (std::max)(0.15f, std::sqrt(12.0f * theta / c.o.popping_accel_limit));
                r.suggested_edits.push_back({.op = "rotate_delta", .joint = c.s.joint_names[static_cast<usize>(bj)],
                                             .t0 = (std::max)(0.0f, span.t0 - blend), .t1 = span.t1 + blend,
                                             .axis = {axis.x, axis.y, axis.z},
                                             .angle_deg = theta * 180.0f / std::numbers::pi_v<f32>, .blend = "bump",
                                             .blend_sec = blend, .fps = c.s.fps});
            }
        }
        r.spans.push_back(std::move(span));
    }
}

} // namespace yr::animation::motion_detail
