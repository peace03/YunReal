// Phase J-3b: what the expression needs on top of skin_look.cpp: moving lid margins, eyelashes rooted on them and the
// places where the face folds.
#include "yunreal/animation/skin_look.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace yr::animation {

namespace {

[[nodiscard]] f32 unit(u32 x) { // hash -> [0, 1)
    x ^= x >> 16u;
    x *= 0x7feb352du;
    x ^= x >> 15u;
    x *= 0x846ca68bu;
    x ^= x >> 16u;
    return static_cast<f32>(x >> 8u) / 16777216.0f;
}

/// y = c0 + c1 dx + c2 dx^2 through the points (least squares).
[[nodiscard]] bool fit_parabola(std::span<const Vec3> pts, f32 cx, std::array<f32, 3>& out) {
    if (pts.size() < 3) return false;
    glm::dmat3 m(0.0);
    glm::dvec3 b(0.0);
    for (const Vec3& p : pts) {
        const f64 x = static_cast<f64>(p.x - cx) * 1000.0;
        const glm::dvec3 a(1.0, x, x * x);
        m += glm::outerProduct(a, a);
        b += a * static_cast<f64>(p.y);
    }
    if (std::abs(glm::determinant(m)) < 1e-9) return false;
    const glm::dvec3 c = glm::inverse(m) * b;
    out = {static_cast<f32>(c.x), static_cast<f32>(c.y * 1e3), static_cast<f32>(c.z * 1e6)};
    return true;
}

[[nodiscard]] f32 blob(const Vec3& d, const Vec3& r) {
    const Vec3 q = d / r;
    return std::exp(-glm::dot(q, q));
}

[[nodiscard]] f32 ramp(f32 a, f32 b, f32 x) {
    const f32 t = std::clamp((x - a) / (b - a), 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

} // namespace

bool morph_lids(const EyeOpening& rest, std::span<const Vec3> positions, const std::function<Vec3(u32)>& delta, std::array<f32, 3>& upper,
                std::array<f32, 3>& lower) {
    // The change of a fit through the chain, added to the finer rest fit: nothing jumps when an expression starts.
    const auto moved = [&](const std::vector<u32>& rim, const std::array<f32, 3>& from, std::array<f32, 3>& to) {
        std::vector<Vec3> a, b;
        for (const u32 v : rim) {
            a.push_back(positions[v]);
            b.push_back(positions[v] + delta(v));
        }
        std::array<f32, 3> before{}, after{};
        if (!fit_parabola(a, rest.centre.x, before) || !fit_parabola(b, rest.centre.x, after)) return false;
        for (usize i = 0; i < 3; ++i) to[i] = from[i] + (after[i] - before[i]);
        return true;
    };
    return moved(rest.upper_rim, rest.upper, upper) && moved(rest.lower_rim, rest.lower, lower);
}

LashSet make_lashes(std::span<const Vec3> positions, std::span<const EyeOpening> eyes, const LashRecipe& recipe) {
    constexpr u32 kColumns = 17;
    LashSet out;
    const f32 curl = recipe.curl_deg * std::numbers::pi_v<f32> / 180.0f;
    for (u32 k = 0; k < eyes.size(); ++k) {
        for (const bool upper : {true, false}) {
            const std::vector<u32>& rim = upper ? eyes[k].upper_rim : eyes[k].lower_rim;
            if (rim.size() < 3) continue;
            std::vector<f32> arc(rim.size(), 0.0f);
            for (usize i = 1; i < rim.size(); ++i) arc[i] = arc[i - 1] + glm::length(positions[rim[i]] - positions[rim[i - 1]]);
            const f32 outer = positions[rim.front()].x + positions[rim.back()].x >= 0.0f ? 1.0f : -1.0f; // temple side
            const f32 length = (upper ? recipe.length_mm : recipe.lower_length_mm) * 0.001f;
            // `jitter` 0 for the smooth card columns.
            const auto lash = [&](f32 u, f32 jitter, u32 key) {
                const f32 at = u * arc.back();
                usize i = 0;
                while (i + 2 < rim.size() && arc[i + 1] < at) ++i;
                const auto r = [&](u32 n) { return jitter * (2.0f * unit(key * 8u + n) - 1.0f); };
                const f32 side = (2.0f * u - 1.0f) * outer; // -1 nose .. 1 temple
                LashStrand s{.a = rim[i], .b = rim[i + 1]};
                s.t = std::clamp((at - arc[i]) / (std::max)(arc[i + 1] - arc[i], 1e-6f), 0.0f, 1.0f);
                s.length_m = length * (0.62f + 0.38f * ramp(-1.0f, 0.35f, side)) * (1.0f - 0.35f * ramp(0.75f, 1.0f, std::abs(side))) * (1.0f + 0.22f * r(0));
                // Neighbouring lashes lean together at the tips.
                const f32 group = jitter * 0.35f * std::sin(u * (upper ? 95.0f : 60.0f) + 3.0f * unit(key / 3u + 77u));
                s.fan = outer * (side < 0.0f ? 0.45f * side : 0.75f * side) + 0.12f * r(1) + 0.4f * group;
                s.start = (upper ? -0.35f : -0.45f) + 0.12f * r(2);
                s.curl = curl * (upper ? 1.0f : 0.95f) * (1.0f + 0.2f * r(3));
                s.along = u;
                return s;
            };
            LashSet::Lid lid{.eye = k, .upper = upper, .first = static_cast<u32>(out.strands.size()), .count = upper ? recipe.count : recipe.count / 2u,
                             .first_card = static_cast<u32>(out.cards.size()), .card_columns = kColumns};
            for (u32 i = 0; i < lid.count; ++i) {
                const u32 key = recipe.seed * 7919u + k * 1031u + (upper ? 0u : 509u) + i;
                const f32 u = (static_cast<f32>(i) + 0.5f + 0.7f * (unit(key * 8u + 7u) - 0.5f)) / static_cast<f32>(lid.count);
                out.strands.push_back(lash(0.05f + 0.92f * u, 1.0f, key)); // the corners stay free
            }
            for (u32 c = 0; c < kColumns; ++c) out.cards.push_back(lash(0.05f + 0.92f * static_cast<f32>(c) / static_cast<f32>(kColumns - 1u), 0.0f, 0u));
            out.lids.push_back(lid);
        }
    }
    return out;
}

LidCurve lid_curve(const EyeOpening& rest, std::span<const Vec3> positions, const std::function<Vec3(u32)>& delta, bool upper) {
    const std::vector<u32>& rim = upper ? rest.upper_rim : rest.lower_rim;
    LidCurve out{};
    out.fill(rest.centre.y);
    if (rim.size() < 2 || !(rest.half_width > 0.0f)) return out;
    std::vector<Vec2> at; // the chain, by increasing x
    for (const u32 v : rim) {
        const Vec3 p = positions[v] + delta(v);
        if (at.empty() || p.x > at.back().x + 1e-6f) at.emplace_back(p.x, p.y);
    }
    usize i = 0;
    for (usize k = 0; k < out.size(); ++k) {
        const f32 x = rest.centre.x + rest.half_width * (2.0f * static_cast<f32>(k) / static_cast<f32>(out.size() - 1u) - 1.0f);
        while (i + 2 < at.size() && at[i + 1].x < x) ++i;
        if (at.size() < 2) break;
        const f32 t = std::clamp((x - at[i].x) / (at[i + 1].x - at[i].x), 0.0f, 1.0f);
        out[k] = glm::mix(at[i].y, at[i + 1].y, t);
    }
    LidCurve soft = out; // the chain has the steps of the mesh
    for (usize k = 1; k + 1 < out.size(); ++k) soft[k] = 0.25f * out[k - 1] + 0.5f * out[k] + 0.25f * out[k + 1];
    return soft;
}

std::vector<LashStrand> make_brows(std::span<const Vec3> positions, std::span<const Vec3> normals, std::span<const u32> indices,
                                   std::span<const EyeOpening> eyes, f32 head_height, const BrowStrandRecipe& r) {
    std::vector<LashStrand> out;
    if (normals.size() != positions.size() || !(head_height > 0.0f)) return out;
    const f32 mm = 0.001f * head_height / 0.25f;
    for (u32 k = 0; k < eyes.size(); ++k) {
        const EyeOpening& e = eyes[k];
        if (!(e.half_width > 0.0f)) continue;
        const f32 side = e.centre.x >= 0.0f ? 1.0f : -1.0f; // temple direction
        const f32 x0 = e.centre.x + side * r.inner * e.half_width, span = (r.outer - r.inner) * e.half_width;
        const auto line = [&](f32 t) { // middle line, metres over the eye centre
            return (r.height_mm + r.tilt_mm * t + r.arch_mm * std::sin(std::numbers::pi_v<f32> * std::clamp(t / 1.3f, 0.0f, 1.0f)) - r.tail_drop_mm * ramp(0.6f, 1.05f, t) * 1.2f) * mm;
        };
        struct Edge {
            u32 a, b;
        };
        std::vector<Edge> near_;
        for (usize i = 0; i + 2 < indices.size(); i += 3) {
            for (u32 j = 0; j < 3; ++j) {
                const u32 a = indices[i + j], b = indices[i + (j + 1u) % 3u];
                if (normals[a].z < 0.1f || normals[b].z < 0.1f || std::abs(positions[a].z - e.centre.z) > 40.0f * mm) continue;
                const Vec3 c = 0.5f * (positions[a] + positions[b]);
                const f32 t = (c.x - x0) * side / span;
                if (t < -0.2f || t > 1.2f || std::abs(c.y - e.centre.y - r.height_mm * mm) > (r.thickness_mm + 6.0f) * mm) continue;
                near_.push_back({a, b});
            }
        }
        if (near_.empty()) continue;
        for (u32 i = 0; i < r.count; ++i) {
            const u32 key = r.seed * 9973u + k * 4001u + i * 11u;
            const auto h = [&](u32 n) { return unit(key * 16u + n); };
            const f32 t = std::clamp((static_cast<f32>(i) + 0.5f + 1.5f * (h(0) - 0.5f)) / static_cast<f32>(r.count), 0.0f, 1.0f);
            const f32 half = 0.5f * r.thickness_mm * mm * (0.62f + 0.38f * ramp(0.0f, 0.25f, t)) * (1.0f - 0.8f * ramp(0.5f, 1.0f, t));
            const f32 v = (h(1) + h(2) - 1.0f) * 1.15f; // denser towards the middle line
            const Vec2 want(x0 + side * t * span, e.centre.y + line(t) + v * half);
            f32 best = 1e9f, s = 0.0f;
            Edge at{};
            for (const Edge& q : near_) {
                const Vec2 a(positions[q.a]), d = Vec2(positions[q.b]) - a;
                const f32 u = std::clamp(glm::dot(want - a, d) / (std::max)(glm::dot(d, d), 1e-12f), 0.02f, 0.98f), far_ = glm::length(want - a - u * d);
                if (far_ < best) best = far_, s = u, at = q;
            }
            if (best > 3.0f * mm) continue;
            // Direction on the skin, seen from the front: up at the nose, along the brow after a third, down at the tail;
            // upper hairs lean down and lower ones up, so both meet on the middle line.
            const f32 slope = (line(t + 0.05f) - line(t - 0.05f)) / (0.1f * span);
            f32 up = glm::mix(1.25f, 0.42f, ramp(0.0f, 0.3f, t)) - 0.3f * ramp(0.45f, 1.0f, t);
            up += std::atan(slope) - 0.42f * v * ramp(0.08f, 0.35f, t) + 0.22f * (h(3) - 0.5f) + 0.12f * std::sin(23.0f * t + 5.0f * h(8));
            const Vec3 n = glm::normalize(normals[at.a] + normals[at.b]);
            Vec3 way(side * std::cos(up), std::sin(up), 0.0f);
            way = glm::normalize(way - glm::dot(way, n) * n);
            Vec3 along = positions[at.b] - positions[at.a];
            along = glm::normalize(along - glm::dot(along, n) * n);
            LashStrand hair{.a = at.a, .b = at.b, .t = s};
            hair.length_m = r.length_mm * mm * (0.62f + 0.38f * ramp(0.0f, 0.25f, t)) * (1.0f - 0.35f * ramp(0.7f, 1.0f, t)) * (0.72f + 0.45f * h(4));
            hair.fan = std::atan2(glm::dot(glm::cross(n, along), way), glm::dot(along, way));
            hair.start = 0.30f + 0.18f * h(5);
            hair.curl = -(0.42f + 0.2f * h(6));
            hair.along = h(7); // shade
            out.push_back(hair);
            out.back().a |= k << 31u;
        }
    }
    return out;
}

std::vector<u32> wrinkle_mask(std::span<const Vec3> positions, std::span<const Vec3> normals, const SkinFaceInput& f) {
    std::vector<u32> out(positions.size(), 0u);
    if (!(f.head_height > 0.0f) || normals.size() != positions.size()) return out;
    const f32 s = f.head_height / 0.25f, mm = 0.001f * s;
    const f32 eye_y = 0.5f * (f.eye[0].y + f.eye[1].y), eye_x = 0.5f * std::abs(f.eye[0].x - f.eye[1].x);
    const f32 mouth_half = 0.5f * std::abs(f.mouth_left.x - f.mouth_right.x);
    for (usize v = 0; v < positions.size(); ++v) {
        const Vec3 p = positions[v];
        const f32 front = ramp(0.0f, 0.4f, normals[v].z), ax = std::abs(p.x), y = p.y - eye_y;
        if (front <= 0.0f || p.y < f.chin.y || y > 80.0f * mm) continue;
        std::array<f32, 4> m{};
        m[0] = ramp(21.0f * mm, 29.0f * mm, y) * (1.0f - ramp(56.0f * mm, 70.0f * mm, y)) * (1.0f - ramp(44.0f * mm, 60.0f * mm, ax));
        m[1] = blob({p.x, y - 17.0f * mm, 0.0f}, Vec3(15.0f, 14.0f, 1.0f) * mm);
        m[2] = blob({ax - eye_x - f.eye_half_width - 13.0f * mm, y + 1.0f * mm, 0.0f}, Vec3(12.0f, 15.0f, 1.0f) * mm);
        // Nose wing -> just outside the mouth corner.
        const Vec2 a(16.0f * mm, f.nose_tip.y - 1.0f * mm), b(mouth_half + 9.0f * mm, f.mouth_centre.y - 3.0f * mm);
        const Vec2 q(ax, p.y), ab = b - a;
        const f32 t = std::clamp(glm::dot(q - a, ab) / (std::max)(glm::dot(ab, ab), 1e-9f), 0.0f, 1.0f);
        const f32 d = glm::length(q - a - t * ab) / (9.0f * mm);
        m[3] = std::exp(-d * d * d * d);
        for (u32 k = 0; k < 4u; ++k) out[v] |= static_cast<u32>(std::clamp(m[k] * front, 0.0f, 1.0f) * 255.0f + 0.5f) << (8u * k);
    }
    return out;
}

} // namespace yr::animation
