// Phase J-4: working state of face_sculpt.cpp, shared by its parts (eyes in face_sculpt_eyes.cpp, nose, lips and
// smoothing in face_sculpt_front.cpp). Head-local coordinates: x character's left, y up, z forward.
#pragma once

#include "face_internal.hpp"
#include "yunreal/facial/face_sculpt.hpp"

#include <algorithm>
#include <cmath>

namespace yr::facial::detail {

[[nodiscard]] inline f32 ramp(f32 a, f32 b, f32 x) {
    const f32 t = std::clamp((x - a) / (b - a), 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}
[[nodiscard]] inline f32 bell(f32 x, f32 w) { return std::exp(-(x * x) / (w * w)); }
[[nodiscard]] inline f32 blob(const Vec3& d, const Vec3& r) {
    const Vec3 q = d / r;
    return std::exp(-glm::dot(q, q));
}
/// Smooth curve through (x, value) keys sorted by x, flat outside.
struct Key {
    f32 x, v;
};
[[nodiscard]] inline f32 along(std::span<const Key> k, f32 x) {
    if (x <= k.front().x) return k.front().v;
    for (usize i = 1; i < k.size(); ++i) {
        if (x <= k[i].x) return glm::mix(k[i - 1].v, k[i].v, ramp(k[i - 1].x, k[i].x, x));
    }
    return k.back().v;
}
/// Half-eye outline: 1 at `peak`, 0 at the corners (-1, 1).
[[nodiscard]] inline f32 lid_shape(f32 u, f32 peak, f32 power) {
    const f32 c = std::clamp(u, -1.0f, 1.0f);
    return 1.0f - std::pow(std::abs(c - peak * (1.0f - c * c)), power);
}

inline constexpr u32 kSamples = 33; ///< of a lid margin, corner to corner

struct Margin {
    std::array<Vec3, kSamples> p; ///< by u = -1 (nose side) .. 1 (temple side)
    [[nodiscard]] Vec3 at(f32 u) const {
        const f32 x = (std::clamp(u, -1.0f, 1.0f) + 1.0f) * 0.5f * static_cast<f32>(kSamples - 1u);
        const u32 i = (std::min)(static_cast<u32>(x), kSamples - 2u);
        return glm::mix(p[i], p[i + 1u], x - static_cast<f32>(i));
    }
};
struct Eye {
    f32 side = 1.0f, half = 0.0f; ///< +1 = +x eye
    Vec3 centre{0.0f};
    Margin upper, lower;
    [[nodiscard]] f32 u(f32 x) const { return (x - centre.x) * side / half; }
};

class Sculptor {
public:
    Sculptor(FaceModel& model, const FaceSculptRecipe& recipe, std::span<const u32> indices)
        : m(model), r(recipe), tris(indices), p(model.local), s(model.scale) {
        mm = 0.001f * s;
        tip = add(m.nose_tip);
        chin = add(m.chin);
        mouth = add(m.mouth.center);
        corner[0] = add(m.mouth.corner_left);
        corner[1] = add(m.mouth.corner_right);
        // Middle line: the deepest point under the nose tip and the root of the nose.
        const f32 eye_y = 0.5f * (m.eye[0].center.y + m.eye[1].center.y);
        Vec3 base(0.0f, 0.6f * m.nose_tip.y + 0.4f * m.mouth.center.y, 1e9f), root(0.0f, eye_y, 1e9f);
        for (usize i = 0; i < m.local.size(); ++i) {
            const Vec3 q = m.local[i];
            if (!m.in_head[i] || m.interior[i] || std::abs(q.x) > 3.0f * mm || q.z < m.nose_tip.z - 30.0f * mm) continue;
            if (q.y < m.nose_tip.y - 5.0f * mm && q.y > m.mouth.center.y + 10.0f * mm && q.z < base.z) base = q;
            if (q.y > m.nose_tip.y + 22.0f * mm && q.y < eye_y + 14.0f * mm && q.z < root.z) root = q;
        }
        if (base.z > 1e8f) base.z = m.nose_tip.z - 12.0f * mm;
        if (root.z > 1e8f) root.z = m.nose_tip.z - 18.0f * mm;
        nose_base = add({0.0f, base.y, base.z});
        nose_root = add({0.0f, root.y, root.z});
        brow = add({0.0f, eye_y + r.proportions.brow_height_mm * mm, root.z});
        slit_curve = {m.mouth.upper, m.mouth.lower};
    }

    void run() {
        const FaceProportionRecipe& f = r.proportions;
        if (f.length_mm > 0.0f) thirds();
        widths();
        volumes();
        if (r.eyes.width_mm > 0.0f) {
            place_eyes();
            for (u32 e = 0; e < 2u; ++e) lay_lids(e);
        }
        nose();
        lips();
        if (r.mesh.smooth_passes > 0) smooth(r.mesh.smooth_passes);
        if (r.mesh.fairing > 0.0f) fair(r.mesh.fairing);
        if (r.eyes.width_mm > 0.0f || r.lids.crease_mm > 0.0f || r.lids.pretarsal_mm > 0.0f) {
            const bool clear = r.mesh.fairing > 0.0f && r.eyes.width_mm > 0.0f;
            for (u32 e = 0; e < 2u; ++e) {
                if (clear) clear_ball(e, 1.3f * mm);
                lid_folds(e);
                if (clear) clear_ball(e, 0.5f * mm);
            }
        }
        for (usize i = 0; i < m.local.size(); ++i) m.local[i] = p[i];
    }

    [[nodiscard]] FaceMeasures measure() const {
        FaceMeasures q;
        const Vec3 b = p[nose_base], c = p[chin], w = p[brow];
        const f32 unit = 1000.0f;
        q.middle_third = (w.y - b.y) * unit;
        q.lower_third = (b.y - c.y) * unit;
        const auto world_y = [&](const Vec3& v) { return (m.frame.origin + m.frame.dir_to_world(v)).y; };
        q.brow_y = world_y(w);
        q.nose_base_y = world_y(b);
        q.chin_y = world_y(c);
        if (r.proportions.length_mm > 0.0f) q.hairline_y = world_y(c) + r.proportions.length_mm * mm;
        const Eye l = eye(0), o = eye(1);
        q.eye_width = (l.half + o.half) * unit;
        q.eye_height = 0.5f * (l.upper.at(0.0f).y - l.lower.at(0.0f).y + o.upper.at(0.0f).y - o.lower.at(0.0f).y) * unit;
        q.eye_gap = (std::abs(l.centre.x - o.centre.x) - l.half - o.half) * unit;
        q.eye_tilt_deg = glm::degrees(std::atan2(l.upper.at(1.0f).y - l.upper.at(-1.0f).y, 2.0f * l.half));
        q.mouth_width = glm::length(p[corner[0]] - p[corner[1]]) * unit;
        const f32 eye_y = l.centre.y;
        for (usize i = 0; i < m.local.size(); ++i) {
            if (m.interior[i] || p[i].z < 0.33f * p[tip].z) continue;
            const f32 x = 2.0f * std::abs(p[i].x) * unit;
            if (std::abs(p[i].y - eye_y) < 5.0f * mm) q.cheek_width = (std::max)(q.cheek_width, x);
            if (std::abs(p[i].y - p[mouth].y) < 5.0f * mm) q.jaw_width = (std::max)(q.jaw_width, x);
        }
        return q;
    }

private:
    u32 add(const Vec3& v) {
        p.push_back(v);
        return static_cast<u32>(p.size() - 1);
    }
    /// p += field(p), every vertex and landmark from the same state.
    template <typename Fn> void move(Fn&& field) {
        for (usize i = 0; i < p.size(); ++i) p[i] += field(p[i], i);
    }
    [[nodiscard]] bool inner(usize i) const { return i < m.interior.size() && m.interior[i] != 0; }
    [[nodiscard]] f32 wing_height() const { return 0.55f * p[nose_base].y + 0.45f * p[tip].y + 1.5f * mm; }

    void thirds() {
        const auto& f = r.proportions;
        const f32 unit = f.length_mm * mm / (f.thirds[0] + f.thirds[1] + f.thirds[2]);
        const f32 chin1 = p[chin].y + f.chin_raise_mm * mm, base1 = chin1 + f.thirds[2] * unit, brow1 = base1 + f.thirds[1] * unit;
        const f32 lips1 = base1 - f.mouth_at * f.thirds[2] * unit;
        const f32 tip1 = p[tip].y + (base1 - p[nose_base].y); // the nose tip keeps its height over the base
        const std::array<Key, 7> k{{{p[chin].y - 75.0f * mm, 0.0f}, {p[chin].y, chin1 - p[chin].y}, {p[mouth].y, lips1 - p[mouth].y},
                                    {p[nose_base].y, base1 - p[nose_base].y}, {p[tip].y, tip1 - p[tip].y},
                                    {p[brow].y, brow1 - p[brow].y}, {0.98f * top(), 0.0f}}};
        move([&](const Vec3& q, usize) { return Vec3(0.0f, along(k, q.y), 0.0f); });
    }
    [[nodiscard]] f32 top() const {
        f32 y = -1e9f;
        for (usize i = 0; i < m.in_head.size(); ++i) {
            if (m.in_head[i]) y = (std::max)(y, p[i].y);
        }
        return y;
    }

    void widths() {
        const auto& f = r.proportions;
        const f32 eye_y = 0.5f * (rim_centre(0).y + rim_centre(1).y), low = p[chin].y;
        const std::array<Key, 6> k{{{low - 32.0f * mm, 0.0f}, {low + 4.0f * mm, f.chin_width - 1.0f}, {p[mouth].y - 4.0f * mm, f.jaw_width - 1.0f},
                                    {p[nose_base].y + 8.0f * mm, 0.6f * (f.cheek_width - 1.0f) + 0.4f * (f.jaw_width - 1.0f)}, {eye_y, f.cheek_width - 1.0f},
                                    {eye_y + 62.0f * mm, 0.0f}}};
        const f32 ear_x = 0.5f * cheek_width(eye_y);
        const std::array<Key, 3> neck{{{low - 85.0f * mm, 0.0f}, {low - 30.0f * mm, f.neck_width - 1.0f}, {low + 22.0f * mm, 0.0f}}};
        const f32 front = p[tip].z;
        const Vec3 c = p[chin];
        move([&](const Vec3& q, usize) {
            Vec3 d(q.x * along(k, q.y) * ramp(0.08f * front, 0.42f * front, q.z), 0.0f, 0.0f);
            d.z += f.chin_forward_mm * mm * blob(q - c - Vec3(0.0f, 8.0f, 0.0f) * mm, Vec3(20.0f, 16.0f, 24.0f) * mm);
            if (f.ear_out != 1.0f && std::abs(q.x) > ear_x) {
                const f32 ear = ramp(eye_y - 62.0f * mm, eye_y - 46.0f * mm, q.y) * (1.0f - ramp(eye_y + 26.0f * mm, eye_y + 42.0f * mm, q.y));
                d.x -= std::copysign((std::abs(q.x) - ear_x) * (1.0f - f.ear_out) * ear, q.x);
            }
            if (std::abs(q.x) < 75.0f * mm) { // about the axis of the neck
                const f32 n = along(neck, q.y) * (1.0f - ramp(0.45f * front, 0.7f * front, q.z));
                d.x += q.x * n;
                d.z += (q.z - 0.05f * front) * n * 0.7f;
            }
            return d;
        });
    }

    /// Width of the head in front of the ears.
    [[nodiscard]] f32 cheek_width(f32 y) const {
        f32 half = 0.0f;
        for (usize i = 0; i < m.local.size(); ++i) {
            if (!m.interior[i] && m.in_head[i] && p[i].z > 0.33f * p[tip].z && std::abs(p[i].y - y) < 5.0f * mm) half = (std::max)(half, std::abs(p[i].x));
        }
        return 2.0f * half;
    }

    void volumes() {
        const auto& f = r.proportions;
        const Vec3 e0 = rim_centre(0), e1 = rim_centre(1);
        const f32 eye_y = 0.5f * (e0.y + e1.y), eye_x = 0.5f * std::abs(e0.x - e1.x), eye_z = 0.5f * (e0.z + e1.z);
        move([&](const Vec3& q, usize) {
            const Vec3 a(std::abs(q.x), q.y, q.z);
            const f32 apple = blob(a - Vec3(eye_x + 5.0f * mm, eye_y - 28.0f * mm, eye_z), Vec3(19.0f, 15.0f, 34.0f) * mm);
            const f32 over_eye = blob(a - Vec3(eye_x * 0.95f, eye_y + 15.0f * mm, eye_z + 6.0f * mm), Vec3(22.0f, 9.0f, 26.0f) * mm);
            const f32 between = 0.8f * blob(a - Vec3(0.0f, eye_y + 18.0f * mm, eye_z + 12.0f * mm), Vec3(14.0f, 10.0f, 26.0f) * mm);
            const f32 ridge = over_eye + between - over_eye * between; // no crease where the two meet
            const f32 dome = blob(a - Vec3(0.0f, eye_y + 52.0f * mm, eye_z), Vec3(42.0f, 24.0f, 50.0f) * mm);
            const f32 inner_x = r.eyes.width_mm > 0.0f ? 0.5f * r.eyes.spacing * r.eyes.width_mm * mm : 0.55f * eye_x;
            const f32 hollow = blob(a - Vec3(inner_x - 2.0f * mm, eye_y + 5.0f * mm, eye_z - 2.0f * mm), Vec3(8.0f, 14.0f, 22.0f) * mm);
            const f32 side = q.x >= 0.0f ? 0.35f : -0.35f;
            return Vec3(side * f.cheek_mm * mm * apple, 0.0f, (f.cheek_mm * apple + f.brow_ridge_mm * ridge + f.forehead_mm * dome + r.eyes.inner_mm * hollow) * mm);
        });
    }

    [[nodiscard]] Vec3 rim_centre(u32 e) const {
        f32 x0 = 1e9f, x1 = -1e9f;
        Vec3 c(0.0f);
        for (const u32 v : m.eye[e].rim) {
            x0 = (std::min)(x0, p[v].x);
            x1 = (std::max)(x1, p[v].x);
            c += p[v] / static_cast<f32>(m.eye[e].rim.size());
        }
        return {0.5f * (x0 + x1), c.y, c.z};
    }

    /// The margins as they are now: rim vertices averaged over a small window along the lid.
    [[nodiscard]] Eye eye(u32 e) const;
    void place_eyes();
    /// Slides the lids over an eyeball until their margins have the wanted outline.
    void lay_lids(u32 which);
    /// Crease of the upper lid and the soft roll under the lower one.
    void lid_folds(u32 which);
    /// Phase J-4b: skin round the opening stands at least `gap` in front of the eyeball.
    void clear_ball(u32 which, f32 gap);
    void nose();
    void lips();
    /// Taubin smoothing (no shrinking) of the front of the face; margins, nostrils and ears keep their shape.
    void smooth(u32 passes);
    /// Phase J-4b: thin-plate fairing, each part of the face with its own length.
    void fair(f32 amount);
    [[nodiscard]] std::vector<u32> joined() const; ///< per vertex the first one at its place
    [[nodiscard]] std::vector<Vec3> normals() const {
        const std::span<const Vec3> skin(p.data(), m.local.size());
        return smooth_mesh_normals(skin, tris, m.local_normal);
    }

    FaceModel& m;
    const FaceSculptRecipe& r;
    std::span<const u32> tris;
    std::vector<Vec3> p; ///< vertices, then the landmarks below
    f32 s = 1.0f, mm = 0.001f;
    u32 tip = 0, chin = 0, mouth = 0, nose_base = 0, nose_root = 0, brow = 0;
    std::array<u32, 2> corner{};
    std::array<detail::Polyline, 2> slit_curve; ///< heights of the analysed mouth
};

} // namespace yr::facial::detail
