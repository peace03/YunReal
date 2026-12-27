// Phase J-1: signed distance field of the body, head landmarks and follicles (hair_internal.hpp).

#include "hair_internal.hpp"

#include <array>
#include <limits>

namespace yr::animation::hair_detail {

namespace {

/// Closest point on a triangle (Ericson, Real-Time Collision Detection 5.1.5), as barycentrics.
[[nodiscard]] Vec3 closest_barycentric(const Vec3& p, const Vec3& a, const Vec3& b, const Vec3& c) noexcept {
    const Vec3 ab = b - a, ac = c - a, ap = p - a;
    const f32 d1 = glm::dot(ab, ap), d2 = glm::dot(ac, ap);
    if (d1 <= 0.0f && d2 <= 0.0f) return {1.0f, 0.0f, 0.0f};
    const Vec3 bp = p - b;
    const f32 d3 = glm::dot(ab, bp), d4 = glm::dot(ac, bp);
    if (d3 >= 0.0f && d4 <= d3) return {0.0f, 1.0f, 0.0f};
    const f32 vc = d1 * d4 - d3 * d2;
    if (vc <= 0.0f && d1 >= 0.0f && d3 <= 0.0f) {
        const f32 v = d1 / (std::max)(d1 - d3, 1e-20f);
        return {1.0f - v, v, 0.0f};
    }
    const Vec3 cp = p - c;
    const f32 d5 = glm::dot(ab, cp), d6 = glm::dot(ac, cp);
    if (d6 >= 0.0f && d5 <= d6) return {0.0f, 0.0f, 1.0f};
    const f32 vb = d5 * d2 - d1 * d6;
    if (vb <= 0.0f && d2 >= 0.0f && d6 <= 0.0f) {
        const f32 w = d2 / (std::max)(d2 - d6, 1e-20f);
        return {1.0f - w, 0.0f, w};
    }
    const f32 va = d3 * d6 - d5 * d4;
    if (va <= 0.0f && (d4 - d3) >= 0.0f && (d5 - d6) >= 0.0f) {
        const f32 w = (d4 - d3) / (std::max)((d4 - d3) + (d5 - d6), 1e-20f);
        return {0.0f, 1.0f - w, w};
    }
    const f32 sum = va + vb + vc;
    if (!(std::abs(sum) > 1e-30f)) return {1.0f, 0.0f, 0.0f};
    return {va / sum, vb / sum, vc / sum};
}

/// Hairline height over the head joint (share of the head height) by azimuth from the face (deg).
struct HairlineKey {
    f32 azimuth;
    f32 height;
};
constexpr std::array<HairlineKey, 11> kHairline{{{0.0f, 0.69f}, {22.0f, 0.70f}, {40.0f, 0.72f}, {55.0f, 0.60f}, {68.0f, 0.44f},
                                                 {80.0f, 0.17f}, {92.0f, 0.22f}, {103.0f, 0.42f}, {120.0f, 0.12f}, {145.0f, -0.10f},
                                                 {180.0f, -0.17f}}};

[[nodiscard]] f32 hairline_height(f32 azimuth_deg) noexcept {
    for (usize i = 1; i < kHairline.size(); ++i) {
        if (azimuth_deg <= kHairline[i].azimuth) {
            const auto& a = kHairline[i - 1];
            const auto& b = kHairline[i];
            return glm::mix(a.height, b.height, smooth((azimuth_deg - a.azimuth) / (b.azimuth - a.azimuth)));
        }
    }
    return kHairline.back().height;
}

} // namespace

void BodySdf::build(const SkinnedMeshData& mesh, const Vec3& box_min, const Vec3& box_max, f32 cell) {
    origin_ = box_min;
    cell_ = cell;
    n_ = UVec3(glm::ceil((box_max - box_min) / cell)) + 1u;
    const usize count = static_cast<usize>(n_.x) * n_.y * n_.z;
    d_.assign(count, kBand);
    std::vector<i8> side(count, 0); // sign of the nearest surface point's normal inside the band

    struct Tri {
        std::array<Vec3, 3> p, n;
        IVec2 z;
    };
    std::vector<Tri> tris;
    for (usize t = 0; t + 2 < mesh.indices.size(); t += 3) {
        Tri tr;
        for (usize k = 0; k < 3; ++k) {
            tr.p[k] = mesh.positions[mesh.indices[t + k]];
            tr.n[k] = mesh.normals[mesh.indices[t + k]];
        }
        const Vec3 lo = glm::min(glm::min(tr.p[0], tr.p[1]), tr.p[2]) - kBand;
        const Vec3 hi = glm::max(glm::max(tr.p[0], tr.p[1]), tr.p[2]) + kBand;
        if (glm::any(glm::greaterThan(lo, box_max)) || glm::any(glm::lessThan(hi, box_min))) continue;
        tr.z = {static_cast<i32>(std::floor((lo.z - origin_.z) / cell)), static_cast<i32>(std::ceil((hi.z - origin_.z) / cell))};
        tris.push_back(tr);
    }
    // One z slice per task: no two tasks write the same voxel.
    parallel_for(n_.z, 1, [&](usize zi) {
        const i32 z = static_cast<i32>(zi);
        for (const Tri& t : tris) {
            if (z < t.z.x || z > t.z.y) continue;
            const Vec3 lo = glm::min(glm::min(t.p[0], t.p[1]), t.p[2]) - kBand;
            const Vec3 hi = glm::max(glm::max(t.p[0], t.p[1]), t.p[2]) + kBand;
            const auto first = [&](f32 v, f32 o) { return static_cast<u32>((std::max)(0.0f, std::floor((v - o) / cell_))); };
            const u32 x1 = (std::min)(n_.x - 1u, first(hi.x, origin_.x) + 1u), y1 = (std::min)(n_.y - 1u, first(hi.y, origin_.y) + 1u);
            for (u32 y = first(lo.y, origin_.y); y <= y1; ++y) {
                for (u32 x = first(lo.x, origin_.x); x <= x1; ++x) {
                    const Vec3 p = origin_ + Vec3(x, y, z) * cell_;
                    const Vec3 b = closest_barycentric(p, t.p[0], t.p[1], t.p[2]);
                    const Vec3 v = p - (t.p[0] * b.x + t.p[1] * b.y + t.p[2] * b.z);
                    const f32 d = glm::length(v);
                    const usize i = at(x, y, static_cast<u32>(zi));
                    if (d < d_[i]) {
                        d_[i] = d;
                        side[i] = glm::dot(v, t.n[0] * b.x + t.n[1] * b.y + t.n[2] * b.z) >= 0.0f ? i8{1} : i8{-1};
                    }
                }
            }
        }
    });
    // Outside = what a flood from the box corner reaches without crossing the skin.
    std::vector<u8> open(count, 0);
    std::vector<UVec3> stack{UVec3(0u, n_.y - 1u, 0u)};
    open[at(0u, n_.y - 1u, 0u)] = 1;
    const f32 wall = 0.87f * cell_;
    while (!stack.empty()) {
        const UVec3 c = stack.back();
        stack.pop_back();
        for (int k = 0; k < 6; ++k) {
            glm::ivec3 q(c);
            q[k / 2] += (k & 1) != 0 ? 1 : -1;
            if (glm::any(glm::lessThan(q, glm::ivec3(0))) || glm::any(glm::greaterThanEqual(q, glm::ivec3(n_)))) continue;
            const usize i = at(static_cast<u32>(q.x), static_cast<u32>(q.y), static_cast<u32>(q.z));
            if (open[i] || d_[i] < wall) continue;
            open[i] = 1;
            stack.push_back(UVec3(q));
        }
    }
    for (usize i = 0; i < count; ++i) {
        const bool outside = d_[i] < wall ? side[i] > 0 : open[i] != 0;
        if (!outside) d_[i] = -d_[i];
    }
}

void BodySdf::add_mound(const Vec3& centre, const Vec3& radius, f32 blend) {
    for (u32 z = 0; z < n_.z; ++z) {
        for (u32 y = 0; y < n_.y; ++y) {
            for (u32 x = 0; x < n_.x; ++x) {
                const Vec3 q = origin_ + Vec3(x, y, z) * cell_ - centre;
                const f32 a = glm::length(q / radius), b = glm::length(q / (radius * radius));
                const f32 e = b > 1e-6f ? a * (a - 1.0f) / b : -(std::min)({radius.x, radius.y, radius.z});
                if (e > kBand) continue;
                f32& d = d_[at(x, y, z)];
                const f32 h = std::clamp(0.5f + 0.5f * (d - e) / blend, 0.0f, 1.0f);
                d = glm::mix(d, e, h) - blend * h * (1.0f - h);
            }
        }
    }
}

f32 BodySdf::distance(const Vec3& p) const noexcept {
    const Vec3 g = (p - origin_) / cell_;
    if (!(g.x >= 0.0f && g.y >= 0.0f && g.z >= 0.0f) || g.x >= static_cast<f32>(n_.x - 1u) || g.y >= static_cast<f32>(n_.y - 1u) ||
        g.z >= static_cast<f32>(n_.z - 1u)) {
        return kBand;
    }
    const u32 x = static_cast<u32>(g.x), y = static_cast<u32>(g.y), z = static_cast<u32>(g.z);
    const Vec3 f = g - Vec3(x, y, z);
    const auto row = [&](u32 yy, u32 zz) { return glm::mix(d_[at(x, yy, zz)], d_[at(x + 1u, yy, zz)], f.x); };
    return glm::mix(glm::mix(row(y, z), row(y + 1u, z), f.y), glm::mix(row(y, z + 1u), row(y + 1u, z + 1u), f.y), f.z);
}

Vec3 BodySdf::gradient(const Vec3& p) const noexcept {
    const f32 e = cell_;
    return unit(Vec3(distance(p + Vec3(e, 0, 0)) - distance(p - Vec3(e, 0, 0)), distance(p + Vec3(0, e, 0)) - distance(p - Vec3(0, e, 0)),
                     distance(p + Vec3(0, 0, e)) - distance(p - Vec3(0, 0, e))),
                Vec3(0.0f, 1.0f, 0.0f));
}

namespace {
[[nodiscard]] f32 joint_weight(const SkinnedMeshData& mesh, u32 v, u32 joint) noexcept {
    f32 w = 0.0f;
    for (usize k = 0; k < 4; ++k) w += mesh.joints[v][k] == joint ? mesh.weights[v][static_cast<int>(k)] : 0.0f;
    return w;
}
} // namespace

Result<HeadFrame> find_head(const SkinnedMeshData& mesh, u32 joint, const Vec3& joint_pos) {
    HeadFrame h{.joint = joint_pos};
    f32 top = -std::numeric_limits<f32>::max();
    for (u32 v = 0; v < mesh.positions.size(); ++v) {
        if (joint_weight(mesh, v, joint) > 0.5f) top = (std::max)(top, mesh.positions[v].y);
    }
    h.height = top - joint_pos.y;
    if (!(h.height > 0.03f && h.height < 0.6f)) {
        return make_error(ErrorCode::InvalidArgument, "Hair: no head surface found above the head joint.");
    }
    f32 front = -1e9f, back = 1e9f, half = 0.0f, mid = 0.0f;
    u32 n = 0;
    for (u32 v = 0; v < mesh.positions.size(); ++v) {
        const Vec3& p = mesh.positions[v];
        const f32 r = (p.y - joint_pos.y) / h.height;
        if (r < 0.48f || r > 0.68f || joint_weight(mesh, v, joint) <= 0.5f) continue;
        front = (std::max)(front, p.z);
        back = (std::min)(back, p.z);
        half = (std::max)(half, std::abs(p.x - joint_pos.x));
        mid += p.x;
        ++n;
    }
    if (n < 8 || !(front > back)) return make_error(ErrorCode::InvalidArgument, "Hair: the skull above the ears has too few vertices.");
    h.middle = Vec3(mid / static_cast<f32>(n), joint_pos.y + 0.58f * h.height, 0.5f * (front + back));
    h.half_width = half;
    return h;
}

bool cover_ears(BodySdf& body, const SkinnedMeshData& mesh, u32 joint, const HeadFrame& head) {
    bool any = false;
    for (const f32 side : {-1.0f, 1.0f}) {
        Vec3 lo(1e9f), hi(-1e9f);
        u32 n = 0;
        for (u32 v = 0; v < mesh.positions.size(); ++v) {
            const Vec3& p = mesh.positions[v];
            const f32 rel = (p.y - head.joint.y) / head.height;
            if ((p.x - head.middle.x) * side < head.half_width + head.ear_side || rel > head.ear_top || rel < -0.3f || joint_weight(mesh, v, joint) < 0.5f) continue;
            lo = glm::min(lo, p);
            hi = glm::max(hi, p);
            ++n;
        }
        if (n < 8) continue;
        const f32 inner = head.half_width - 0.02f, out = (side > 0.0f ? hi.x - head.middle.x : head.middle.x - lo.x) - inner + 0.004f;
        const Vec3 c = 0.5f * (lo + hi), r = 0.5f * (hi - lo);
        body.add_mound({head.middle.x + side * inner, c.y, c.z}, {out, 1.7f * r.y + 0.006f, 2.0f * r.z + 0.008f}, 0.012f);
        any = true;
    }
    return any;
}

std::vector<Follicle> place_follicles(const SkinnedMeshData& mesh, u32 joint, const HeadFrame& head, const HairScalpRecipe& r, u32 seed,
                                      f32& area) {
    std::vector<std::array<u32, 3>> tris;
    std::vector<f64> cdf;
    f64 total = 0.0;
    const f32 lowest = head.joint.y - 0.25f * head.height;
    for (usize t = 0; t + 2 < mesh.indices.size(); t += 3) {
        const std::array<u32, 3> v{mesh.indices[t], mesh.indices[t + 1], mesh.indices[t + 2]};
        const Vec3 &a = mesh.positions[v[0]], &b = mesh.positions[v[1]], &c = mesh.positions[v[2]];
        if ((std::max)({a.y, b.y, c.y}) < lowest || joint_weight(mesh, v[0], joint) < 0.3f) continue;
        const f64 s = 0.5 * static_cast<f64>(glm::length(glm::cross(b - a, c - a)));
        if (!(s > 0.0)) continue;
        total += s;
        tris.push_back(v);
        cdf.push_back(total);
    }
    std::vector<Follicle> out;
    area = 0.0f;
    if (tris.empty()) return out;
    // Density over the hairline band and off the ears; candidates walk a low-discrepancy sequence, so the
    // accepted ones are even, and any prefix of them too.
    const auto candidate = [&](u32 j, Follicle& f) {
        const f64 jd = static_cast<f64>(j) + 0.5;
        const f64 pick = std::fmod(jd * 0.6180339887498949 + curl_unit(seed, 0x51CA1Fu), 1.0) * total;
        const usize t = (std::min)(static_cast<usize>(std::ranges::upper_bound(cdf, pick) - cdf.begin()), tris.size() - 1);
        f32 u = curl_unit(curl_hash(seed ^ j), 0xA1u), v = curl_unit(curl_hash(seed ^ j), 0xA2u);
        if (u + v > 1.0f) {
            u = 1.0f - u;
            v = 1.0f - v;
        }
        const auto& id = tris[t];
        const f32 w = 1.0f - u - v;
        f.p = mesh.positions[id[0]] * w + mesh.positions[id[1]] * u + mesh.positions[id[2]] * v;
        f.n = unit(mesh.normals[id[0]] * w + mesh.normals[id[1]] * u + mesh.normals[id[2]] * v, Vec3(0.0f, 1.0f, 0.0f));
        const Vec3 d = f.p - head.middle;
        const f32 azimuth = std::abs(std::atan2(d.x, d.z)) * 57.29578f;
        const f32 rel = (f.p.y - head.joint.y) / head.height;
        // Waviness of a natural hairline.
        const f32 wobble = 0.012f * std::sin(azimuth * 0.55f + 3.0f * std::sin(azimuth * 0.17f));
        const f32 shift = r.hairline_shift * smooth(1.0f - azimuth / 110.0f);
        const f32 inside = (rel - hairline_height(azimuth) - wobble - shift) * head.height; // m above the hairline
        const bool ear = std::abs(d.x) > head.half_width + head.ear_side && rel < head.ear_top && d.z < head.ear_front && d.z > -head.ear_back;
        const bool inner = glm::dot(f.n, unit(Vec3(d.x, (std::max)(d.y, 0.0f), d.z), f.n)) < 0.15f; // folds, ear backs
        if (ear || inner || inside <= -0.5f * r.hairline_soft_m) return false;
        const f32 density = r.hairline_soft_m > 0.0f ? smooth((inside + 0.5f * r.hairline_soft_m) / r.hairline_soft_m) : 1.0f;
        f.edge = smooth(inside / 0.016f);
        return curl_unit(curl_hash(seed ^ j), 0xA3u) < density;
    };
    const u32 batch = (std::max)(r.strands * 2u, 4096u);
    std::vector<Follicle> found(batch);
    std::vector<u8> ok(batch);
    u64 tried = 0;
    for (u32 round = 0; round < 16u && out.size() < r.strands; ++round) {
        parallel_for(batch, 512, [&](usize i) { ok[i] = candidate(round * batch + static_cast<u32>(i), found[i]) ? 1 : 0; });
        for (usize i = 0; i < batch && out.size() < r.strands; ++i) {
            ++tried;
            if (ok[i]) out.push_back(found[i]);
        }
    }
    area = static_cast<f32>(total * static_cast<f64>(out.size()) / static_cast<f64>((std::max)(tried, u64{1})));
    return out;
}

} // namespace yr::animation::hair_detail
