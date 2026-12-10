#include "auto_rig_internal.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <string>

namespace yr::animation::rig_detail {

namespace {

constexpr f32 kInf = std::numeric_limits<f32>::infinity();

// Proportions of the role convention (kHumanoidRoles), as shares of the body height H.
constexpr f32 kHipAboveCrotch = 0.058f;  ///< hip joint height above the crotch
constexpr f32 kHipSampleBelow = 0.03f;   ///< leg centre line sample below the crotch for the hip x/z
constexpr f32 kAnkleExtentDrop = 0.55f;  ///< ankle: forward extent falls to this share of the sole's
constexpr f32 kToeAlong = 0.70f;         ///< ball of the foot: share from the ankle to the toe tip
constexpr f32 kToeHeight = 0.45f;        ///< ball height: share of the ankle height
constexpr f32 kElbowArc = 0.41f;         ///< elbow: share of the arm line from shoulder to finger tip
constexpr f32 kWristArc = 0.745f;
constexpr f32 kChestLayer = 0.70f;       ///< torso width layer (share of H) for the shoulder
constexpr f32 kShoulderOutside = 0.0125f; ///< shoulder joint outside the chest half width
constexpr f32 kNeckBelow = 0.3f;         ///< neck base: narrowest neck point minus this x its radius
constexpr f32 kHeadAbove = 1.0f;         ///< skull base: narrowest neck point plus this x its radius
constexpr f32 kCrotchDepth = 3.0f;       ///< cells
constexpr f32 kPelvisAboveHips = 0.017f;
constexpr f32 kSpineAt = 0.25f;
constexpr f32 kChestAt = 0.60f;

[[nodiscard]] i32 layer_of(const VoxelGrid& g, f32 y) noexcept {
    return std::clamp(static_cast<i32>(std::floor((y - g.origin.y) / g.h)), 0, g.dims[1] - 1);
}

template <class Fn>
void for_layer(const VoxelGrid& g, i32 row, Fn&& fn) {
    for (i32 z = 0; z < g.dims[2]; ++z)
        for (i32 x = 0; x < g.dims[0]; ++x) {
            const usize c = g.index(x, row, z);
            if (g.solid[c]) fn(g.center(c));
        }
}

/// Mean forward coordinate of the torso cells (|s| < half_width) in the layer at height y.
[[nodiscard]] f32 torso_forward(const BodyScan& scan, f32 y, f32 half_width) {
    f64 sum = 0;
    usize n = 0;
    for_layer(scan.grid, layer_of(scan.grid, y), [&](const Vec3& p) {
        if (std::abs(scan.frame.s(p)) < half_width) {
            sum += scan.frame.f(p);
            ++n;
        }
    });
    return n ? static_cast<f32>(sum / static_cast<f64>(n)) : scan.frame.f(scan.seed);
}

[[nodiscard]] Vec3 body_point(const BodyFrame& fr, f32 s, f32 y, f32 f) {
    Vec3 p = fr.lateral * (s + fr.offset) + fr.forward * f;
    p.y = y;
    return p;
}

/// Solid run from the plane outwards along +-lateral at (y, f): mean half width of both sides.
[[nodiscard]] f32 torso_half_width(const BodyScan& scan, f32 y, f32 f) {
    const f32 step = 0.5f * scan.grid.h;
    f32 sum = 0.0f;
    for (const f32 side : {1.0f, -1.0f}) {
        f32 s = 0.0f;
        while (s < scan.height && scan.grid.solid_at(body_point(scan.frame, side * (s + step), y, f)) >= 0) s += step;
        sum += s;
    }
    return 0.5f * sum;
}

/// Upper arm line: least squares line (in s) through the centre line points between 0.04 H and
/// 0.12 H outside the torso side `w`, evaluated at |s| = target. Falls back to the crossing of
/// the centre line itself.
[[nodiscard]] Vec3 upper_arm_point(const BodyFrame& fr, const CenterPath& arm, f32 w, f32 target, f32 H) {
    f64 n = 0, ss = 0, s2 = 0;
    Vec3 sum(0.0f), sp(0.0f);
    for (const Vec3& p : arm.points) {
        const f32 s = std::abs(fr.s(p));
        if (s < w + 0.04f * H || s > w + 0.12f * H) continue;
        n += 1.0;
        ss += s;
        s2 += static_cast<f64>(s) * s;
        sum += p;
        sp += p * s;
    }
    const f64 den = n * s2 - ss * ss;
    if (n >= 3.0 && std::abs(den) > 1e-12) {
        // p(s) = a + b s per coordinate.
        const Vec3 b = (sp * static_cast<f32>(n) - sum * static_cast<f32>(ss)) / static_cast<f32>(den);
        const Vec3 a = (sum - b * static_cast<f32>(ss)) / static_cast<f32>(n);
        return a + b * target;
    }
    for (usize i = 0; i + 1 < arm.points.size(); ++i) {
        const f32 x = std::abs(fr.s(arm.points[i])) - target, y = std::abs(fr.s(arm.points[i + 1])) - target;
        if (x > 0.0f && y <= 0.0f) return glm::mix(arm.points[i], arm.points[i + 1], x / (x - y));
    }
    return arm.points.back();
}

/// Ankle height: lowest layer above the sole whose forward extent near the shin falls under
/// kAnkleExtentDrop of the sole layer's.
[[nodiscard]] f32 ankle_height(const BodyScan& scan, const CenterPath& leg) {
    const VoxelGrid& g = scan.grid;
    const Vec3 shin = path_at_height(leg, scan.floor + 0.2f * scan.height);
    const f32 rs = scan.frame.s(shin), rf = scan.frame.f(shin);
    const f32 reach = 0.2f * scan.height;
    const auto extent = [&](i32 row) {
        f32 lo = kInf, hi = -kInf;
        for_layer(g, row, [&](const Vec3& p) {
            const f32 ds = scan.frame.s(p) - rs, df = scan.frame.f(p) - rf;
            if (ds * ds + df * df > reach * reach) return;
            lo = std::min(lo, scan.frame.f(p));
            hi = std::max(hi, scan.frame.f(p));
        });
        return hi >= lo ? hi - lo : 0.0f;
    };
    const i32 base = layer_of(g, scan.floor + 1.5f * g.h);
    const f32 sole = extent(base);
    const i32 top = layer_of(g, scan.floor + 0.3f * scan.height);
    for (i32 row = base + 1; row <= top; ++row) {
        if (extent(row) <= kAnkleExtentDrop * sole) return g.origin.y + (static_cast<f32>(row) + 0.5f) * g.h;
    }
    return scan.floor + 0.045f * scan.height;
}

} // namespace

Vec3 path_point(const CenterPath& path, f32 t) {
    if (path.points.empty()) return Vec3(0.0f);
    const f32 c = std::clamp(t, 0.0f, static_cast<f32>(path.points.size() - 1));
    const usize i = static_cast<usize>(std::floor(c));
    if (i + 1 >= path.points.size()) return path.points.back();
    return glm::mix(path.points[i], path.points[i + 1], c - static_cast<f32>(i));
}

Vec3 path_at_height(const CenterPath& path, f32 y) {
    const auto& p = path.points;
    for (usize i = 0; i + 1 < p.size(); ++i) {
        const f32 a = p[i].y - y, b = p[i + 1].y - y;
        if (a == 0.0f) return p[i];
        if ((a < 0.0f) != (b < 0.0f)) return glm::mix(p[i], p[i + 1], a / (a - b));
    }
    usize best = 0;
    for (usize i = 1; i < p.size(); ++i) {
        if (std::abs(p[i].y - y) < std::abs(p[best].y - y)) best = i;
    }
    return p.empty() ? Vec3(0.0f, y, 0.0f) : p[best];
}

f32 path_param_nearest(const CenterPath& path, const Vec3& q) {
    f32 best_t = 0.0f, best_d = kInf;
    for (usize i = 0; i + 1 < path.points.size(); ++i) {
        const Vec3 a = path.points[i], ab = path.points[i + 1] - a;
        const f32 l2 = glm::dot(ab, ab);
        const f32 u = l2 > 0.0f ? std::clamp(glm::dot(q - a, ab) / l2, 0.0f, 1.0f) : 0.0f;
        const f32 d = glm::length(q - (a + u * ab));
        if (d < best_d) {
            best_d = d;
            best_t = static_cast<f32>(i) + u;
        }
    }
    return best_t;
}

Vec3 path_arc_towards_tip(const CenterPath& path, f32 from, f32 share) {
    if (path.points.size() < 2) return path_point(path, 0.0f);
    // Arc from `from` down to index 0.
    f32 total = 0.0f;
    f32 t = from;
    while (t > 0.0f) {
        const f32 nt = std::max(0.0f, std::ceil(t) - 1.0f);
        total += glm::length(path_point(path, t) - path_point(path, nt));
        t = nt;
    }
    f32 want = share * total;
    t = from;
    while (t > 0.0f) {
        const f32 nt = std::max(0.0f, std::ceil(t) - 1.0f);
        const f32 len = glm::length(path_point(path, t) - path_point(path, nt));
        if (len >= want && len > 0.0f) return glm::mix(path_point(path, t), path_point(path, nt), want / len);
        want -= len;
        t = nt;
    }
    return path_point(path, 0.0f);
}

HumanoidJoints estimate_joints(BodyScan& scan) {
    const VoxelGrid& g = scan.grid;
    const BodyFrame& fr = scan.frame;
    const f32 H = scan.height;
    HumanoidJoints j;
    // Crotch: lowest torso surface on the plane. Only cells at least kCrotchDepth cells deep count
    // (touching thighs form a thin bridge below the real crotch); each estimates the surface
    // below it at y - depth.
    f32 crotch = kInf;
    for (usize i = 0; i < g.cells.size(); ++i) {
        const Vec3 p = g.center(g.cells[i]);
        if (std::abs(fr.s(p)) > g.h || p.y < scan.floor + 0.1f * H || scan.dbf[i] < kCrotchDepth * g.h) continue;
        crotch = std::min(crotch, p.y - scan.dbf[i]);
    }
    if (!std::isfinite(crotch)) {
        crotch = scan.floor + 0.47f * H;
        scan.notes.push_back("crotch not found on the plane: 0.47 H used");
    }
    const std::array<std::array<u32, 4>, 2> legs{{{kFootL, kThighL, kFootJL, kToeL}, {kFootR, kThighR, kFootJR, kToeR}}};
    for (const auto& [path_i, thigh, ankle, toe] : legs) {
        const CenterPath& leg = scan.paths[path_i];
        Vec3 hip = path_at_height(leg, crotch - kHipSampleBelow * H);
        hip.y = crotch + kHipAboveCrotch * H;
        j.pos[thigh] = hip;
        j.pos[ankle] = path_at_height(leg, ankle_height(scan, leg));
        j.tail[toe] = leg.points.front();
    }
    // Shoulders: the upper arm line (centre line just outside the torso, straight) extended to
    // kShoulderOutside beyond the torso side.
    const f32 chest_y = scan.floor + kChestLayer * H;
    const f32 w = torso_half_width(scan, chest_y, torso_forward(scan, chest_y, 0.08f * H));
    const f32 shoulder_s = w + kShoulderOutside * H;
    const std::array<std::array<u32, 3>, 2> arms{{{kHandL, kUpperArmL, kHandJL}, {kHandR, kUpperArmR, kHandJR}}};
    for (const auto& [path_i, shoulder, hand] : arms) {
        const CenterPath& arm = scan.paths[path_i];
        j.pos[shoulder] = upper_arm_point(fr, arm, w, shoulder_s, H);
        j.tail[hand] = arm.points.front();
    }
    // Neck and skull base: the neck is the narrowest part of the head line above the shoulders.
    const CenterPath& head = scan.paths[kHeadTip];
    j.tail[kHead] = head.points.front();
    const f32 shoulder_y = 0.5f * (j.pos[kUpperArmL].y + j.pos[kUpperArmR].y);
    const f32 top = head.points.front().y - 0.04f * H;
    i32 narrow = -1;
    for (usize i = 0; i < head.points.size(); ++i) {
        const f32 y = head.points[i].y;
        if (y <= shoulder_y || y >= top) continue;
        if (narrow < 0 || head.radius[i] < head.radius[static_cast<usize>(narrow)]) narrow = static_cast<i32>(i);
    }
    j.pos[kNeck] = path_at_height(head, scan.floor + 0.84f * H);
    j.pos[kHead] = path_at_height(head, scan.floor + 0.885f * H);
    if (narrow >= 0) {
        const Vec3 n = head.points[static_cast<usize>(narrow)];
        const f32 r = head.radius[static_cast<usize>(narrow)];
        j.pos[kNeck] = path_at_height(head, n.y - kNeckBelow * r);
        j.pos[kHead] = path_at_height(head, n.y + kHeadAbove * r);
    } else {
        scan.notes.push_back("neck narrowing not found: height proportions used");
    }
    return j;
}

void derive_joints(const BodyScan& scan, HumanoidJoints& j, const std::array<bool, kRoleCount>& fixed) {
    const BodyFrame& fr = scan.frame;
    const f32 H = scan.height;
    if (!fixed[kPelvis]) j.pos[kPelvis] = 0.5f * (j.pos[kThighL] + j.pos[kThighR]) + Vec3(0.0f, kPelvisAboveHips * H, 0.0f);
    const std::array<std::array<u32, 5>, 2> legs{{{kFootL, kThighL, kShinL, kFootJL, kToeL}, {kFootR, kThighR, kShinR, kFootJR, kToeR}}};
    for (const auto& [path_i, thigh, knee, ankle, toe] : legs) {
        if (!fixed[knee]) j.pos[knee] = path_at_height(scan.paths[path_i], 0.5f * (j.pos[thigh].y + j.pos[ankle].y));
        if (!fixed[toe]) {
            const Vec3 a = j.pos[ankle];
            Vec3 t = a + kToeAlong * (j.tail[toe] - a);
            t.y = scan.floor + kToeHeight * (a.y - scan.floor);
            j.pos[toe] = t;
        }
    }
    const std::array<std::array<u32, 4>, 2> arms{{{kHandL, kUpperArmL, kForeArmL, kHandJL}, {kHandR, kUpperArmR, kForeArmR, kHandJR}}};
    for (const auto& [path_i, shoulder, elbow, wrist] : arms) {
        const CenterPath& arm = scan.paths[path_i];
        const f32 t0 = path_param_nearest(arm, j.pos[shoulder]);
        if (!fixed[elbow]) j.pos[elbow] = path_arc_towards_tip(arm, t0, kElbowArc);
        if (!fixed[wrist]) j.pos[wrist] = path_arc_towards_tip(arm, t0, kWristArc);
    }
    for (const auto [role, at] : {std::pair{kSpine, kSpineAt}, std::pair{kChest, kChestAt}}) {
        if (fixed[role]) continue;
        const Vec3 p = j.pos[kPelvis] + at * (j.pos[kNeck] - j.pos[kPelvis]);
        j.pos[role] = body_point(fr, 0.0f, p.y, torso_forward(scan, p.y, 0.08f * H));
    }
}

} // namespace yr::animation::rig_detail
