// Phase J-4: eyes of the face sculptor - reads the lid margins, places and widens the eyes, lays the lids over an
// eyeball in the wanted outline, folds the upper lid.

#include "face_sculptor.hpp"

namespace yr::facial::detail {

Eye Sculptor::eye(u32 e) const {
    const Opening& o = m.eye[e];
    Eye out;
    out.centre = rim_centre(e);
    out.side = out.centre.x >= 0.0f ? 1.0f : -1.0f;
    for (const u32 v : o.rim) out.half = (std::max)(out.half, std::abs(p[v].x - out.centre.x));
    const Vec3 *in = nullptr, *ex = nullptr; // the corners belong to both margins
    for (const u32 v : o.rim) {
        if (!in || out.u(p[v].x) < out.u(in->x)) in = &p[v];
        if (!ex || out.u(p[v].x) > out.u(ex->x)) ex = &p[v];
    }
    for (const bool upper : {true, false}) {
        std::vector<Vec3> line;
        for (const u32 v : upper ? o.rim_upper : o.rim_lower) line.push_back(p[v]);
        line.push_back(*in);
        line.push_back(*ex);
        Margin& to = upper ? out.upper : out.lower;
        for (u32 k = 0; k < kSamples; ++k) {
            const f32 u = 2.0f * static_cast<f32>(k) / static_cast<f32>(kSamples - 1u) - 1.0f;
            // Local line fit: exact for a straight run of vertices whatever their spacing.
            f64 w0 = 0, wx = 0, wxx = 0;
            glm::dvec2 wy(0.0), wxy(0.0);
            for (const Vec3& q : line) {
                const f64 x = static_cast<f64>(out.u(q.x) - u), w = std::exp(-x * x / (0.09 * 0.09)) + 1e-9 / (x * x + 1e-3);
                const glm::dvec2 y(q.y, q.z);
                w0 += w;
                wx += w * x;
                wxx += w * x * x;
                wy += w * y;
                wxy += w * x * y;
            }
            const f64 det = w0 * wxx - wx * wx;
            const glm::dvec2 at = det > 1e-12 * w0 * w0 ? (wxx * wy - wx * wxy) / det : wy / w0;
            to.p[k] = {out.centre.x + out.side * u * out.half, static_cast<f32>(at.x), static_cast<f32>(at.y)};
        }
    }
    out.upper.p.front() = out.lower.p.front() = *in;
    out.upper.p.back() = out.lower.p.back() = *ex;
    out.centre.y = 0.25f * (in->y + ex->y) + 0.25f * (out.upper.at(0.0f).y + out.lower.at(0.0f).y);
    return out;
}

void Sculptor::place_eyes() {
    const FaceEyeRecipe& w = r.eyes;
    const std::array<Eye, 2> e{eye(0), eye(1)};
    const f32 half = 0.5f * w.width_mm * mm, at_x = 0.5f * (1.0f + w.spacing) * w.width_mm * mm, y = 0.5f * (e[0].centre.y + e[1].centre.y);
    move([&](const Vec3& q, usize) {
        Vec3 d(0.0f);
        for (const Eye& k : e) {
            const Vec3 a = q - k.centre;
            // Between the eyes the bridge narrows evenly down to the middle line; squeezed beside the eye only, it would fold.
            const f32 in = std::abs(k.centre.x) - k.half, from_mid = q.x * k.side, dx = from_mid < in ? -k.half : a.x;
            if (from_mid < 0.0f) continue;
            const f32 rho = std::sqrt(dx * dx / (1.44f * half * half) + a.y * a.y / (0.85f * half * half));
            const f32 g = (1.0f - ramp(1.0f, 2.35f, rho)) * ramp(-48.0f * mm, -26.0f * mm, a.z);
            if (g <= 0.0f) continue;
            const f32 grow = half / k.half - 1.0f;
            const f32 inwards = from_mid < in ? q.x * ((at_x - half) / in - 1.0f) : k.side * at_x - k.centre.x + grow * a.x;
            d += g * Vec3(inwards, (y - k.centre.y + 0.6f * grow * a.y) * (std::min)(1.0f, from_mid / in), w.depth_mm * mm); // the middle line keeps its height
        }
        return d;
    });
}

void Sculptor::lay_lids(u32 which) {
    const FaceEyeRecipe& w = r.eyes;
    const Eye e = eye(which);
    const f32 ball = w.ball_mm * mm, tilt = std::tan(glm::radians(w.tilt_deg));
    const auto bulge = [&](f32 dx, f32 dy) { return std::sqrt((std::max)(ball * ball - dx * dx - dy * dy, 0.16f * ball * ball)); };
    std::array<Vec3, kSamples> up{}, low{};
    f32 z = 0.0f;
    for (u32 k = 0; k < kSamples; ++k) {
        const f32 u = 2.0f * static_cast<f32>(k) / static_cast<f32>(kSamples - 1u) - 1.0f, x = u * e.half;
        const f32 line = e.centre.y + tilt * x;
        const f32 yu = line + w.upper_mm * mm * lid_shape(u, w.upper_peak, w.almond), yl = line - w.lower_mm * mm * lid_shape(u, w.lower_peak, w.almond * 1.1f);
        up[k] = {0.0f, yu, bulge(x, yu - e.centre.y)};
        low[k] = {0.0f, yl, bulge(x, yl - e.centre.y)};
        z += 0.5f * (e.upper.p[k].z - up[k].z + e.lower.p[k].z - low[k].z) / static_cast<f32>(kSamples);
    }
    for (u32 k = 0; k < kSamples; ++k) { // now offsets
        up[k] = {0.0f, up[k].y - e.upper.p[k].y, up[k].z + z - e.upper.p[k].z};
        low[k] = {0.0f, low[k].y - e.lower.p[k].y, low[k].z + z - e.lower.p[k].z};
    }
    const Margin du{up}, dl{low};
    move([&](const Vec3& q, usize) {
        const f32 u = e.u(q.x), depth = q.z - e.centre.z;
        const f32 lat = (1.0f - ramp(1.0f, 1.75f, std::abs(u))) * ramp(-34.0f * mm, -16.0f * mm, depth);
        if (lat <= 0.0f) return Vec3(0.0f);
        const f32 yu = e.upper.at(u).y, yl = e.lower.at(u).y;
        if (q.y >= yu) return du.at(u) * (lat * bell(q.y - yu, 9.5f * mm));
        if (q.y <= yl) return dl.at(u) * (lat * bell(yl - q.y, 9.0f * mm));
        return glm::mix(dl.at(u), du.at(u), (q.y - yl) / (std::max)(yu - yl, 1e-6f)) * lat;
    });
}

void Sculptor::clear_ball(u32 which, f32 gap) {
    const Eye e = eye(which);
    const f32 ball = r.eyes.ball_mm * mm;
    f32 z = 0.0f; // of the ball centre: the margins lie on it
    for (u32 k = 0; k < kSamples; ++k) {
        for (const Margin* g : {&e.upper, &e.lower}) {
            const Vec3 a = g->p[k] - e.centre;
            z += (g->p[k].z - std::sqrt((std::max)(ball * ball - a.x * a.x - a.y * a.y, 0.16f * ball * ball))) / static_cast<f32>(2u * kSamples);
        }
    }
    const Vec3 c(e.centre.x, e.centre.y, z);
    move([&](const Vec3& q, usize i) {
        if (i >= m.local.size() || inner(i) || q.z < c.z) return Vec3(0.0f);
        const f32 u = std::clamp(e.u(q.x), -1.0f, 1.0f);
        const f32 off = (std::max)({q.y - e.upper.at(u).y, e.lower.at(u).y - q.y, (std::abs(e.u(q.x)) - 1.0f) * e.half});
        const Vec3 a = q - c;
        const f32 far_ = glm::length(a), lack = ball + gap - far_, soft = 0.25f * mm;
        if (off <= 0.0f || lack < -6.0f * soft) return Vec3(0.0f);
        return a / far_ * (ramp(0.0f, 1.6f * mm, off) * (1.0f - ramp(0.98f, 1.2f, std::abs(e.u(q.x)))) * soft * std::log(1.0f + std::exp((std::min)(lack / soft, 30.0f))));
    });
}

void Sculptor::lid_folds(u32 which) {
    const FaceLidRecipe& w = r.lids;
    const Eye e = eye(which);
    const std::vector<Vec3> n = normals();
    const std::array<Key, 3> height{{{-1.0f, w.crease_inner * w.crease_mm * mm}, {0.0f, w.crease_mm * mm}, {1.0f, w.crease_outer * w.crease_mm * mm}}};
    move([&](const Vec3& q, usize i) {
        if (i >= n.size() || inner(i) || q.z < e.centre.z - 22.0f * mm) return Vec3(0.0f);
        const f32 u = e.u(q.x);
        f32 d = 0.0f;
        if (const f32 h = q.y - e.upper.at(u).y; w.crease_mm > 0.0f && h > 0.0f) {
            const f32 window = ramp(-1.12f, -0.8f, u) * (1.0f - ramp(1.0f, 1.32f, u));
            const f32 at = h - along(height, u);
            const f32 over = at > 0.0f ? ramp(0.0f, 0.9f * mm, at) * bell((std::max)(at - 0.9f * mm, 0.0f), 3.2f * mm) : 0.0f;
            d += window * mm * (w.fold_mm * over - w.crease_depth_mm * bell(at, 0.55f * mm));
        }
        if (const f32 h = e.lower.at(u).y - q.y; w.pretarsal_mm > 0.0f && h > 0.0f) {
            const f32 window = ramp(-1.0f, -0.45f, u) * (1.0f - ramp(0.55f, 1.05f, u)), wide = w.pretarsal_width_mm * mm;
            d += window * mm * w.pretarsal_mm * (bell(h - 0.5f * wide, 0.42f * wide) - 0.35f * bell(h - 1.25f * wide, 0.3f * wide)) * ramp(0.0f, 1.2f * mm, h);
        }
        return n[i] * d;
    });
}

} // namespace yr::facial::detail
