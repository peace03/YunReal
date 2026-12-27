// Phase J-4: nose, lips and the final smoothing of the face sculptor.

#include "face_sculptor.hpp"

#include <map>

namespace yr::facial::detail {

void Sculptor::nose() {
    const FaceNoseRecipe& w = r.nose;
    const Vec3 t = p[tip], b = p[nose_base], root = p[nose_root];
    std::array<f32, 48> crest; // depth of the middle line from under the tip to over the root
    crest.fill(-1e9f);
    const f32 y0 = b.y, y1 = root.y + 14.0f * mm;
    const auto row = [&](f32 y) { return (y - y0) / (y1 - y0) * 47.0f; };
    for (usize i = 0; w.dorsum_mm > 0.0f && i < m.local.size(); ++i) {
        const f32 k = row(p[i].y);
        if (inner(i) || !m.in_head[i] || std::abs(p[i].x) > 4.0f * mm || k < 0.0f || k > 47.0f) continue;
        f32& z = crest[static_cast<usize>(k + 0.5f)];
        z = (std::max)(z, p[i].z);
    }
    for (usize k = 1; k < crest.size(); ++k) crest[k] = (std::max)(crest[k], crest[k - 1] > -1e8f && crest[k] < -1e8f ? crest[k - 1] : crest[k]);
    for (u32 pass = 0; pass < 6u; ++pass) {
        for (usize k = 1; k + 1 < crest.size(); ++k) crest[k] = 0.25f * crest[k - 1] + 0.5f * crest[k] + 0.25f * crest[k + 1];
    }
    const f32 wing = wing_height(), long_ = (std::max)(root.y - t.y, 1e-4f);
    move([&](const Vec3& q, usize i) {
        const f32 ax = std::abs(q.x), up = (q.y - t.y) / long_;
        const f32 wings = bell(q.y - wing, 11.0f * mm) * ramp(1.0f * mm, 8.0f * mm, ax) * (1.0f - ramp(17.0f * mm, 31.0f * mm, ax)) * ramp(b.z - 30.0f * mm, b.z - 14.0f * mm, q.z);
        const f32 end = blob(q - t, Vec3(10.0f, 9.0f, 12.0f) * mm), lift = blob(q - t, Vec3(13.0f, 11.0f, 16.0f) * mm);
        const f32 bridge = ramp(-0.05f, 0.4f, up) * (1.0f - ramp(0.95f, 1.6f, up)) * ramp(root.z - 30.0f * mm, root.z - 10.0f * mm, q.z);
        Vec3 d(0.0f);
        d.x = q.x * ((w.wing_width - 1.0f) * wings + (w.tip_width - 1.0f) * end + (w.bridge_width - 1.0f) * bridge * (1.0f - ramp(11.0f * mm, 23.0f * mm, ax)));
        d.y = w.tip_up_mm * mm * lift;
        if (const f32 k = row(q.y); w.dorsum_mm > 0.0f && k >= 0.0f && k < 47.0f && ax < 20.0f * mm && !(i < m.interior.size() && inner(i))) {
            const usize c = static_cast<usize>(k);
            const f32 round_ = ax / (w.dorsum_mm * mm), at = glm::mix(crest[c], crest[c + 1], k - static_cast<f32>(c)) - 3.0f * mm * round_ * round_;
            const f32 lack = at - q.z, soft = 0.8f * mm; // soft maximum of the skin and the rounded back
            const f32 fill = lack > -4.0f * soft ? soft * std::log(1.0f + std::exp((std::min)(lack / soft, 30.0f))) : 0.0f;
            d.z += fill * ramp(0.12f, 0.45f, up) * (1.0f - ramp(0.95f, 1.35f, up)) * ramp(root.z - 30.0f * mm, root.z - 12.0f * mm, q.z);
        }
        d.z += mm * (w.tip_mm * lift + w.bridge_mm * bridge * bell(q.x, glm::mix(8.0f, 13.0f, ramp(0.2f, 1.1f, up)) * mm));
        return d;
    });
}

void Sculptor::lips() {
    const FaceMouthRecipe& w = r.mouth;
    const Vec3 c = p[mouth], b = p[nose_base];
    const f32 half = 0.5f * std::abs(p[corner[0]].x - p[corner[1]].x), rest_y = m.mouth.center.y;
    const std::array<Vec3, 2> ends{p[corner[0]], p[corner[1]]};
    move([&](const Vec3& q, usize) {
        const f32 u = (q.x - c.x) / half, au = std::abs(u);
        if (au > 2.4f || q.z < c.z - 40.0f * mm) return Vec3(0.0f);
        const f32 slit = c.y + 0.5f * (slit_curve[0].at(q.x) + slit_curve[1].at(q.x)) - rest_y, v = q.y - slit;
        const f32 rho = std::sqrt(u * u / 1.7f + v * v / (18.0f * mm * 18.0f * mm)), near_ = 1.0f - ramp(0.8f, 1.9f, rho);
        const f32 in = std::sqrt((std::max)(0.0f, 1.0f - u * u)), front = ramp(c.z - 22.0f * mm, c.z - 8.0f * mm, q.z);
        Vec3 d(0.0f);
        d.x = (w.width - 1.0f) * (q.x - c.x) * near_;
        d.y = v * (v > 0.0f ? (w.upper_height - 1.0f) * (1.0f - ramp(7.0f * mm, 17.0f * mm, v)) : (w.lower_height - 1.0f) * (1.0f - ramp(10.0f * mm, 21.0f * mm, -v))) * in * front;
        d.z = mm * front * in * (w.upper_mm * bell(v - 4.0f * mm, 4.2f * mm) + w.lower_mm * bell(v + 5.5f * mm, 5.2f * mm));
        for (const Vec3& k : ends) d.y += w.corner_up_mm * mm * blob(q - k, Vec3(10.0f, 9.0f, 16.0f) * mm);
        const f32 groove = ramp(c.y + 7.0f * mm, c.y + 11.0f * mm, q.y) * (1.0f - ramp(b.y - 3.0f * mm, b.y + 2.0f * mm, q.y)) * front;
        d.z += w.philtrum_mm * mm * groove * (0.6f * bell(std::abs(q.x) - 5.2f * mm, 2.2f * mm) - bell(q.x, 3.0f * mm));
        return d;
    });
}

void Sculptor::smooth(u32 passes) {
    const usize n = m.local.size();
    const std::vector<u32> same = joined(); // vertices at one place move as one
    const std::array<Eye, 2> e{eye(0), eye(1)};
    const Vec3 t = p[tip], c = p[mouth], b = p[nose_base];
    const f32 lip_half = 0.5f * std::abs(p[corner[0]].x - p[corner[1]].x);
    std::vector<f32> w(n, 0.0f);
    for (usize i = 0; i < n; ++i) {
        if (same[i] != i || inner(i) || !m.in_head[i]) continue;
        const Vec3 q = p[i];
        f32 k = ramp(0.25f * t.z, 0.5f * t.z, q.z) * ramp(-0.1f, 0.25f, m.local_normal[i].z);
        for (const Eye& o : e) {
            const f32 u = std::clamp(o.u(q.x), -1.0f, 1.0f);
            const f32 out = (std::max)(q.y - o.upper.at(u).y, o.lower.at(u).y - q.y), beside = (std::abs(o.u(q.x)) - 1.0f) * o.half;
            k *= ramp(0.3f * mm, 3.0f * mm, (std::max)(out, beside));
        }
        const Vec2 lip((q.x - c.x) / (1.05f * lip_half), (q.y - c.y) / (7.0f * mm));
        k *= ramp(0.7f, 1.7f, glm::length(lip));
        k *= 1.0f - bell(q.y - b.y - 2.0f * mm, 5.5f * mm) * (1.0f - ramp(13.0f * mm, 20.0f * mm, std::abs(q.x))); // nostrils
        w[i] = k;
    }
    std::vector<std::vector<u32>> next(n);
    for (usize k = 0; k + 2 < tris.size(); k += 3) {
        for (u32 j = 0; j < 3; ++j) {
            const u32 a = same[tris[k + j]], d = same[tris[k + (j + 1) % 3]];
            if (a == d || (w[a] <= 0.0f && w[d] <= 0.0f)) continue;
            next[a].push_back(d);
            next[d].push_back(a);
        }
    }
    std::vector<Vec3> to(n);
    for (u32 pass = 0; pass < 2u * passes; ++pass) {
        const f32 step = pass % 2u == 0 ? 0.55f : -0.57f;
        for (usize i = 0; i < n; ++i) {
            to[i] = p[i];
            if (w[i] <= 0.0f || next[i].empty()) continue;
            Vec3 sum(0.0f);
            f32 total = 0.0f;
            for (const u32 j : next[i]) { // near neighbours count for more: edges of 1 and 6 mm meet here
                const f32 g = 1.0f / (std::max)(glm::length(p[j] - p[i]), 0.1f * mm);
                sum += g * p[j];
                total += g;
            }
            to[i] += w[i] * step * (sum / total - p[i]);
        }
        std::copy(to.begin(), to.end(), p.begin());
    }
    for (usize i = 0; i < n; ++i) p[i] = p[same[i]];
}

std::vector<u32> Sculptor::joined() const {
    std::vector<u32> same(m.local.size());
    std::map<std::array<f32, 3>, u32> first;
    for (u32 i = 0; i < same.size(); ++i) same[i] = first.try_emplace({p[i].x, p[i].y, p[i].z}, i).first->second;
    return same;
}

void Sculptor::fair(f32 amount) {
    const usize n = m.local.size();
    const std::vector<u32> same = joined();
    const std::array<Eye, 2> e{eye(0), eye(1)};
    const Vec3 t = p[tip], c = p[mouth], b = p[nose_base], root = p[nose_root], ch = p[chin];
    const f32 lip_half = 0.5f * std::abs(p[corner[0]].x - p[corner[1]].x), eye_y = 0.5f * (e[0].centre.y + e[1].centre.y);
    const f32 ear_x = 0.5f * cheek_width(eye_y) - 2.0f * mm;
    std::vector<f32> length(n, 0.0f);
    for (usize i = 0; i < n; ++i) {
        if (same[i] != i || inner(i) || !m.in_head[i]) continue;
        const Vec3 q = p[i];
        const f32 ax = std::abs(q.x);
        f32 l = glm::mix(8.0f, 13.0f, ramp(eye_y + 22.0f * mm, eye_y + 45.0f * mm, q.y)); // cheeks, then the forehead and the skull
        l = glm::mix(l, 9.0f, blob(q - Vec3(0.0f, eye_y + 14.0f * mm, root.z), Vec3(16.0f, 14.0f, 20.0f) * mm)); // between the brows
        const f32 up = ramp(t.y + 4.0f * mm, root.y, q.y);
        const f32 nose = (1.0f - ramp(13.0f * mm, 24.0f * mm, ax)) * ramp(b.y - 6.0f * mm, b.y + 1.0f * mm, q.y) * (1.0f - ramp(root.y - 4.0f * mm, root.y + 10.0f * mm, q.y)) *
                         ramp(root.z - 26.0f * mm, root.z - 16.0f * mm, q.z);
        l = glm::mix(l, glm::mix(2.4f, 6.0f, up), nose);
        const f32 wing = bell(q.y - b.y - 2.0f * mm, 7.0f * mm) * (1.0f - ramp(15.0f * mm, 21.0f * mm, ax)) * ramp(b.z - 26.0f * mm, b.z - 14.0f * mm, q.z);
        l = glm::mix(l, 0.8f, wing); // nostrils
        const f32 groove = (1.0f - ramp(9.0f * mm, 16.0f * mm, ax)) * ramp(c.y + 6.0f * mm, c.y + 9.0f * mm, q.y) * (1.0f - ramp(b.y - 5.0f * mm, b.y - 1.0f * mm, q.y));
        l = glm::mix(l, 5.0f, groove);
        for (const Eye& o : e) {
            const f32 u = std::clamp(o.u(q.x), -1.0f, 1.0f);
            const f32 out = (std::max)(q.y - o.upper.at(u).y, o.lower.at(u).y - q.y), beside = (std::abs(o.u(q.x)) - 1.0f) * o.half;
            if (q.z > o.centre.z - 24.0f * mm) l *= ramp(0.4f * mm, 8.0f * mm, (std::max)(out, beside));
        }
        const f32 along = (std::min)(std::abs(q.x - c.x) / lip_half, 1.0f), high = 2.0f * mm * std::sqrt(1.0f - along * along);
        const f32 lip = glm::length(Vec2((std::max)(std::abs(q.x - c.x) - lip_half, 0.0f), (std::max)(std::abs(q.y - c.y) - high, 0.0f)));
        if (q.z > c.z - 22.0f * mm) l *= 0.22f * ramp(0.3f * mm, 3.0f * mm, lip) + 0.78f * ramp(4.0f * mm, 13.0f * mm, lip); // the lips keep their volume, their borders turn soft
        const f32 ear = ramp(ear_x, ear_x + 2.0f * mm, ax) * ramp(eye_y - 62.0f * mm, eye_y - 52.0f * mm, q.y) * (1.0f - ramp(eye_y + 4.0f * mm, eye_y + 14.0f * mm, q.y));
        l = glm::mix(l, 1.2f, ear);
        l *= ramp(ch.y - 62.0f * mm, ch.y - 35.0f * mm, q.y); // the neck runs out into the body as it is
        length[i] = l < 0.3f ? 0.0f : l * amount * mm;
    }
    (void)fair_mesh(std::span(p.data(), n), tris, length, same);
}

} // namespace yr::facial::detail
