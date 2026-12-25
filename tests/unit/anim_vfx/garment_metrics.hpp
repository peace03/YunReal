#pragma once
// Phase I-1b: garment quality against the skinned body mesh, measured per frame. Independent of the
// solver's own collision code, so the I-1 capsule pipeline and the I-1b mesh pipeline are read with
// the same ruler (docs/experiments/phase_i1b/LOG.md).
//  - cloth_in: cloth vertices whose signed distance to the skin is negative;
//  - poke[region]: of the skin vertices with cloth within 5 cm along their normal, those with cloth
//    only underneath, i.e. skin showing through;
//  - crease: skin facing other skin within 3 cm (armpit, groin, between the thighs; the walk clip even
//    lets the arm sink into the chest there). Nothing is visible in it, so it is counted apart.

#include "yunreal/animation/character_rig.hpp"
#include "yunreal/core/types.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <map>
#include <span>
#include <vector>

namespace i1b {

using namespace yr;

struct Nearest {
    f32 dist = 1e9f;    ///< unsigned
    f32 side = 1.0f;    ///< sign along the pseudo-normal at the nearest point
    bool border = false; ///< nearest point lies on an open edge
    u32 tri = 0;
};

/// Triangle soup with nearest-point queries (hash grid) and angle-weighted pseudo-normals.
class MeshRuler {
public:
    /// Topology is welded by rest position, so UV / normal splits do not look like open edges.
    MeshRuler(std::span<const Vec3> rest, std::span<const u32> indices) {
        std::map<std::array<i32, 3>, u32> ids;
        weld_.resize(rest.size());
        for (usize i = 0; i < rest.size(); ++i) {
            const std::array<i32, 3> k{static_cast<i32>(std::lround(rest[i].x * 1e5f)), static_cast<i32>(std::lround(rest[i].y * 1e5f)),
                                       static_cast<i32>(std::lround(rest[i].z * 1e5f))};
            weld_[i] = ids.emplace(k, static_cast<u32>(i)).first->second;
        }
        for (usize t = 0; t + 2 < indices.size(); t += 3) {
            const std::array<u32, 3> f{weld_[indices[t]], weld_[indices[t + 1]], weld_[indices[t + 2]]};
            if (f[0] != f[1] && f[1] != f[2] && f[0] != f[2]) tris_.push_back(f);
        }
        std::map<std::pair<u32, u32>, std::array<i32, 2>> edges;
        for (u32 t = 0; t < tris_.size(); ++t) {
            for (u32 e = 0; e < 3; ++e) {
                const auto k = std::minmax(tris_[t][e], tris_[t][(e + 1) % 3]);
                auto& s = edges.try_emplace({k.first, k.second}, std::array<i32, 2>{-1, -1}).first->second;
                (s[0] < 0 ? s[0] : s[1]) = static_cast<i32>(t);
            }
        }
        across_.resize(tris_.size());
        for (u32 t = 0; t < tris_.size(); ++t) {
            for (u32 e = 0; e < 3; ++e) {
                const auto k = std::minmax(tris_[t][e], tris_[t][(e + 1) % 3]);
                const auto& s = edges.at({k.first, k.second});
                across_[t][e] = s[0] == static_cast<i32>(t) ? s[1] : s[0];
            }
        }
    }

    void pose(std::span<const Vec3> x) {
        x_.assign(x.begin(), x.end());
        vn_.assign(x.size(), Vec3(0.0f));
        fn_.resize(tris_.size());
        for (u32 t = 0; t < tris_.size(); ++t) {
            const auto& f = tris_[t];
            const Vec3 n = glm::cross(x_[f[1]] - x_[f[0]], x_[f[2]] - x_[f[0]]);
            const f32 l = glm::length(n);
            fn_[t] = l > 1e-14f ? n / l : Vec3(0.0f);
            for (u32 k = 0; k < 3; ++k) {
                const Vec3 a = x_[f[(k + 1) % 3]] - x_[f[k]], b = x_[f[(k + 2) % 3]] - x_[f[k]];
                const f32 ab = glm::length(a) * glm::length(b);
                if (ab > 1e-14f) vn_[f[k]] += fn_[t] * std::acos(std::clamp(glm::dot(a, b) / ab, -1.0f, 1.0f));
            }
        }
        grid();
    }

    /// Searches growing boxes: most queries end in the first one.
    [[nodiscard]] Nearest nearest(const Vec3& p, f32 max_dist) const {
        Nearest out;
        f32 best = max_dist * max_dist;
        for (f32 r = kCell * 0.5f; best > 0.0f; r *= 2.0f) {
            r = (std::min)(r, max_dist);
            const auto lo = cell(p - Vec3(r)), hi = cell(p + Vec3(r));
            for (i32 k = lo[2]; k <= hi[2]; ++k)
                for (i32 j = lo[1]; j <= hi[1]; ++j)
                    for (i32 i = lo[0]; i <= hi[0]; ++i) {
                        const usize c = slot(i, j, k);
                        for (u32 s = start_[c]; s < start_[c + 1]; ++s) {
                            const f32 before = best;
                            test(p, items_[s], best, out);
                            if (best < before) out.tri = items_[s];
                        }
                    }
            if (r >= max_dist || best <= r * r) break;
        }
        return out;
    }

    /// True when the segment p -> p + d crosses a triangle.
    [[nodiscard]] bool crosses(const Vec3& p, const Vec3& d) const {
        const auto lo = cell(glm::min(p, p + d)), hi = cell(glm::max(p, p + d));
        for (i32 k = lo[2]; k <= hi[2]; ++k)
            for (i32 j = lo[1]; j <= hi[1]; ++j)
                for (i32 i = lo[0]; i <= hi[0]; ++i) {
                    const usize c = slot(i, j, k);
                    for (u32 s = start_[c]; s < start_[c + 1]; ++s) {
                        const auto& f = tris_[items_[s]];
                        const Vec3 e1 = x_[f[1]] - x_[f[0]], e2 = x_[f[2]] - x_[f[0]], h = glm::cross(d, e2), r = p - x_[f[0]];
                        const f32 a = glm::dot(e1, h);
                        if (std::abs(a) < 1e-14f) continue;
                        const f32 u = glm::dot(r, h) / a;
                        const Vec3 q = glm::cross(r, e1);
                        const f32 v = glm::dot(d, q) / a, t = glm::dot(e2, q) / a;
                        if (u >= 0.0f && v >= 0.0f && u + v <= 1.0f && t >= 0.0f && t <= 1.0f) return true;
                    }
                }
        return false;
    }
    [[nodiscard]] const Vec3& normal(usize v) const { return vn_[weld_[v]]; } ///< not normalized
    [[nodiscard]] const std::array<u32, 3>& triangle(u32 t) const { return tris_[t]; }
    [[nodiscard]] u32 welded(usize v) const { return weld_[v]; }

private:
    static constexpr f32 kCell = 0.025f;
    [[nodiscard]] std::array<i32, 3> cell(const Vec3& p) const { // clamped to the grid
        std::array<i32, 3> c{};
        for (int k = 0; k < 3; ++k) c[static_cast<usize>(k)] = std::clamp(static_cast<i32>(std::floor((p[k] - lo_[k]) / kCell)), 0, dim_[static_cast<usize>(k)] - 1);
        return c;
    }
    [[nodiscard]] usize slot(i32 i, i32 j, i32 k) const {
        return (static_cast<usize>(k) * static_cast<usize>(dim_[1]) + static_cast<usize>(j)) * static_cast<usize>(dim_[0]) + static_cast<usize>(i);
    }
    void grid() {
        Vec3 hi(-1e30f);
        lo_ = Vec3(1e30f);
        for (const auto& f : tris_) {
            for (const u32 v : f) lo_ = glm::min(lo_, x_[v]), hi = glm::max(hi, x_[v]);
        }
        for (int k = 0; k < 3; ++k) dim_[static_cast<usize>(k)] = std::clamp(static_cast<i32>((hi[k] - lo_[k]) / kCell) + 1, 1, 256);
        start_.assign(slot(0, 0, dim_[2]) + 1u, 0u);
        const auto each = [&](auto&& fn) {
            for (u32 t = 0; t < tris_.size(); ++t) {
                const auto& f = tris_[t];
                const auto a = cell(glm::min(glm::min(x_[f[0]], x_[f[1]]), x_[f[2]])), b = cell(glm::max(glm::max(x_[f[0]], x_[f[1]]), x_[f[2]]));
                for (i32 k = a[2]; k <= b[2]; ++k)
                    for (i32 j = a[1]; j <= b[1]; ++j)
                        for (i32 i = a[0]; i <= b[0]; ++i) fn(slot(i, j, k), t);
            }
        };
        each([&](usize c, u32) { ++start_[c + 1u]; });
        for (usize c = 1; c < start_.size(); ++c) start_[c] += start_[c - 1];
        items_.resize(start_.back());
        std::vector<u32> fill(start_.begin(), start_.end() - 1);
        each([&](usize c, u32 t) { items_[fill[c]++] = t; });
    }
    void test(const Vec3& p, u32 t, f32& best, Nearest& out) const {
        const auto& f = tris_[t];
        const Vec3 a = x_[f[0]], ab = x_[f[1]] - a, ac = x_[f[2]] - a, n = fn_[t];
        if (n == Vec3(0.0f)) return;
        const auto accept = [&](const Vec3& q, const Vec3& normal, bool border) {
            const Vec3 d = p - q;
            const f32 d2 = glm::dot(d, d);
            if (d2 >= best) return;
            best = d2;
            out = {std::sqrt(d2), glm::dot(d, normal) < 0.0f ? -1.0f : 1.0f, border};
        };
        const f32 h = glm::dot(p - a, n);
        const Vec3 q = p - n * h - a;
        const f32 d00 = glm::dot(ab, ab), d01 = glm::dot(ab, ac), d11 = glm::dot(ac, ac), d20 = glm::dot(q, ab), d21 = glm::dot(q, ac);
        const f32 den = d00 * d11 - d01 * d01;
        const f32 v = (d11 * d20 - d01 * d21) / den, w = (d00 * d21 - d01 * d20) / den;
        if (v > 0.0f && w > 0.0f && v + w < 1.0f) return accept(a + q, n, false);
        for (u32 e = 0; e < 3; ++e) {
            const Vec3 s = x_[f[e]], d = x_[f[(e + 1) % 3]] - s;
            const f32 u = std::clamp(glm::dot(p - s, d) / (std::max)(glm::dot(d, d), 1e-14f), 0.0f, 1.0f);
            const bool open = across_[t][e] < 0;
            const Vec3 en = u <= 0.0f   ? vn_[f[e]]
                            : u >= 1.0f ? vn_[f[(e + 1) % 3]]
                                        : n + (open ? Vec3(0.0f) : fn_[static_cast<usize>(across_[t][e])]);
            accept(s + d * u, en, open);
        }
    }

    std::vector<u32> weld_;
    std::vector<std::array<u32, 3>> tris_;
    std::vector<std::array<i32, 3>> across_;
    std::vector<Vec3> x_, vn_, fn_;
    std::vector<u32> start_, items_;
    Vec3 lo_{0.0f};
    std::array<i32, 3> dim_{1, 1, 1};
};

enum Region : u32 { Chest, Thigh, Knee, Other, Crease, RegionCount };
inline constexpr std::array<const char*, RegionCount> kRegionNames{"chest", "thigh", "knee", "other", "crease"};

/// Worst frame and mean over every measured frame.
struct Penetration {
    u32 frames = 0;
    f64 cloth_mean = 0.0, cloth_max = 0.0; ///< ratio of cloth vertices inside the body, creases excluded
    f64 cloth_crease_mean = 0.0, cloth_crease_max = 0.0;
    f32 depth_max_m = 0.0f;
    std::array<f64, RegionCount> poke_mean{}, poke_max{}; ///< ratio of covered skin vertices outside the cloth
};

class BodyRuler {
public:
    BodyRuler(const animation::CharacterRig& rig, const animation::SkinnedMeshData& body) {
        const auto dominant = [&](usize v) {
            int best = 0;
            for (int k = 1; k < 4; ++k) best = body.weights[v][k] > body.weights[v][best] ? k : best;
            return std::string_view(rig.joints()[body.joints[v][static_cast<usize>(best)]].name);
        };
        const Vec3 knee_l(rig.rest_model()[static_cast<usize>(rig.find("calf_l"))][3]), knee_r(rig.rest_model()[static_cast<usize>(rig.find("calf_r"))][3]);
        std::vector<u8> skip(body.positions.size(), 0); // head, forearms, hands and feet never wear the garments
        region_.resize(body.positions.size());
        for (usize v = 0; v < body.positions.size(); ++v) {
            const std::string_view j = dominant(v);
            const Vec3 p = body.positions[v];
            for (const char* s : {"head", "neck", "lowerarm", "hand", "thumb", "index", "middle", "ring", "pinky", "foot", "ball"}) skip[v] |= j.starts_with(s) ? 1u : 0u;
            region_[v] = (std::min)(glm::length(p - knee_l), glm::length(p - knee_r)) < 0.1f ? Knee
                         : j.starts_with("thigh")                                            ? Thigh
                         : j.starts_with("spine_02") || j.starts_with("spine_03")            ? Chest
                                                                                             : Other;
            if (skip[v]) region_[v] = RegionCount;
        }
        std::vector<u32> idx;
        for (usize t = 0; t + 2 < body.indices.size(); t += 3) {
            const u32 a = body.indices[t], b = body.indices[t + 1], c = body.indices[t + 2];
            if (!skip[a] && !skip[b] && !skip[c]) idx.insert(idx.end(), {a, b, c});
        }
        ruler_.emplace_back(body.positions, idx);
    }

    void pose(std::span<const Vec3> skin) {
        skin_.assign(skin.begin(), skin.end());
        ruler_[0].pose(skin);
        crease_.assign(skin.size(), 0);
        normal_.assign(skin.size(), Vec3(0.0f));
        for (usize v = 0; v < skin.size(); ++v) {
            if (region_[v] == RegionCount) continue;
            const Vec3 n = ruler_[0].normal(v);
            const f32 l = glm::length(n);
            if (l < 1e-9f) continue;
            normal_[v] = n / l;
            crease_[v] = ruler_[0].crosses(skin[v] + normal_[v] * 1e-3f, normal_[v] * 0.03f) ? 1u : 0u;
            crease_[ruler_[0].welded(v)] |= crease_[v];
        }
    }

    void add(std::span<const Vec3> cloth, MeshRuler& cloth_ruler, Penetration& out) const {
        constexpr f32 kCover = 0.05f;
        u32 in = 0, in_crease = 0;
        for (const Vec3& p : cloth) {
            const Nearest n = ruler_[0].nearest(p, 0.06f);
            if (n.dist >= 0.06f || n.side > 0.0f || n.border) continue;
            const auto& f = ruler_[0].triangle(n.tri);
            if (crease_[f[0]] || crease_[f[1]] || crease_[f[2]]) {
                ++in_crease;
                continue;
            }
            ++in;
            out.depth_max_m = (std::max)(out.depth_max_m, n.dist);
        }
        cloth_ruler.pose(cloth);
        std::array<u32, RegionCount> covered{}, poke{};
        for (usize v = 0; v < skin_.size(); ++v) {
            if (region_[v] == RegionCount || normal_[v] == Vec3(0.0f)) continue;
            const bool over = cloth_ruler.crosses(skin_[v], normal_[v] * kCover);
            const bool under = !over && cloth_ruler.crosses(skin_[v], normal_[v] * -kCover);
            const u32 r = crease_[v] ? static_cast<u32>(Crease) : region_[v];
            covered[r] += over || under ? 1u : 0u;
            poke[r] += under ? 1u : 0u;
        }
        const auto acc = [&](f64& mean, f64& max, u32 a, u32 b) {
            const f64 r = b >= 30 ? static_cast<f64>(a) / b : 0.0; // a hem brushing a few vertices is no ratio
            mean = (mean * out.frames + r) / (out.frames + 1);
            max = (std::max)(max, r);
        };
        acc(out.cloth_mean, out.cloth_max, in, static_cast<u32>(cloth.size()));
        acc(out.cloth_crease_mean, out.cloth_crease_max, in_crease, static_cast<u32>(cloth.size()));
        for (usize r = 0; r < RegionCount; ++r) acc(out.poke_mean[r], out.poke_max[r], poke[r], covered[r]);
        ++out.frames;
    }

private:
    std::vector<u32> region_;
    std::vector<u8> crease_;
    std::vector<Vec3> normal_;
    std::vector<Vec3> skin_;
    std::vector<MeshRuler> ruler_;
};

} // namespace i1b
