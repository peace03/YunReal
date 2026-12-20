// Item 204 (Phase D1-b): soft tissue regions -> embedded tetrahedral lattice (own tetrahedralizer).
// See soft_tissue.hpp. The body is voxelized once per call at a fine resolution (rig_voxel); the
// region lattice is a coarser grid anchored at the spheroid box whose cell size is bisected until
// 6 x cells lands in [min_tets, max_tets]. A coarse cell is kept when its centre is inside the body
// and the spheroid, or when it holds an embedded surface vertex (every embedded vertex then has a
// containing tetrahedron).

#include "yunreal/animation/soft_tissue.hpp"

#include "rig_voxel.hpp"

#include <algorithm>
#include <functional>
#include <cmath>
#include <limits>
#include <map>

namespace yr::animation {

namespace {

constexpr u32 kFineResolution = 160;
// Freudenthal / Kuhn split of a cube: corner bits (x = 1, y = 2, z = 4), one tet per axis order
// walking 000 -> 111. Neighbouring cubes share the same face diagonals (conforming lattice).
constexpr std::array<std::array<u32, 3>, 6> kAxisOrders{{{1, 2, 4}, {1, 4, 2}, {2, 1, 4}, {2, 4, 1}, {4, 1, 2}, {4, 2, 1}}};

[[nodiscard]] f32 spheroid_q(const SoftTissueRegionDesc& d, const Vec3& p) noexcept {
    const Vec3 r = p - d.center;
    const f32 t = glm::dot(r, d.axis);
    const Vec3 perp = r - t * d.axis;
    return (t * t) / (d.radius_axis * d.radius_axis) + glm::dot(perp, perp) / (d.radius_perp * d.radius_perp);
}

[[nodiscard]] f32 segment_distance(const Vec3& p, const Vec3& a, const Vec3& b) noexcept {
    const Vec3 ab = b - a;
    const f32 len2 = glm::dot(ab, ab);
    const f32 t = len2 > 0.0f ? std::clamp(glm::dot(p - a, ab) / len2, 0.0f, 1.0f) : 0.0f;
    return glm::length(p - (a + t * ab));
}

[[nodiscard]] f32 signed_volume(const Vec3& a, const Vec3& b, const Vec3& c, const Vec3& d) noexcept {
    return glm::dot(b - a, glm::cross(c - a, d - a)) / 6.0f;
}

struct Lattice {
    Vec3 origin{0.0f};
    f32 h = 0.0f;
    std::array<i32, 3> dims{0, 0, 0};
    std::vector<std::array<i32, 3>> cells;
};

[[nodiscard]] Lattice make_lattice(const SoftTissueRegionDesc& d, const rig_detail::VoxelGrid& body,
                                   std::span<const Vec3> region_vertices, f32 h) {
    const f32 ext = (std::max)(d.radius_axis, d.radius_perp);
    Lattice l;
    l.h = h;
    l.origin = d.center - Vec3(ext);
    for (int a = 0; a < 3; ++a) l.dims[a] = (std::max)(1, static_cast<i32>(std::ceil(2.0f * ext / h)));
    std::vector<u8> keep(static_cast<usize>(l.dims[0]) * l.dims[1] * l.dims[2], 0);
    const auto idx = [&](i32 x, i32 y, i32 z) { return (static_cast<usize>(z) * l.dims[1] + y) * l.dims[0] + x; };
    for (i32 z = 0; z < l.dims[2]; ++z) {
        for (i32 y = 0; y < l.dims[1]; ++y) {
            for (i32 x = 0; x < l.dims[0]; ++x) {
                const Vec3 c = l.origin + (Vec3(x, y, z) + 0.5f) * h;
                if (spheroid_q(d, c) <= 1.0f && body.solid_at(c) >= 0) keep[idx(x, y, z)] = 1;
            }
        }
    }
    for (const Vec3& p : region_vertices) {
        const Vec3 f = (p - l.origin) / h;
        const i32 x = static_cast<i32>(std::floor(f.x)), y = static_cast<i32>(std::floor(f.y)), z = static_cast<i32>(std::floor(f.z));
        if (x >= 0 && y >= 0 && z >= 0 && x < l.dims[0] && y < l.dims[1] && z < l.dims[2]) keep[idx(x, y, z)] = 1;
    }
    for (i32 z = 0; z < l.dims[2]; ++z) {
        for (i32 y = 0; y < l.dims[1]; ++y) {
            for (i32 x = 0; x < l.dims[0]; ++x) {
                if (keep[idx(x, y, z)]) l.cells.push_back({x, y, z});
            }
        }
    }
    return l;
}

} // namespace

Vec3 skin_point(std::span<const Mat4> palette, const std::array<u32, 4>& joints, const Vec4& weights, const Vec3& p) noexcept {
    Vec3 out(0.0f);
    const Vec4 hp(p, 1.0f);
    for (int k = 0; k < 4; ++k) {
        const f32 w = weights[k];
        if (w == 0.0f || joints[static_cast<usize>(k)] >= palette.size()) continue;
        out += w * Vec3(palette[joints[static_cast<usize>(k)]] * hp);
    }
    return out;
}

Result<std::vector<SoftTissueRegionDesc>> default_soft_tissue_regions(const CharacterRig& rig) {
    const auto head = [&](std::string_view n) -> Result<Vec3> {
        const i32 j = rig.find(n);
        if (j < 0) return make_error(ErrorCode::NotFound, "Soft tissue preset joint missing.", std::string(n));
        return Vec3(rig.rest_model()[static_cast<usize>(j)][3]);
    };
    const f32 s = rig.desc().height_m > 0.0f ? rig.desc().height_m / 1.78f : 1.0f;
    std::vector<SoftTissueRegionDesc> out;
    auto h = head("head");
    if (!h) return std::unexpected(h.error());
    out.push_back({.name = "face", .bone = "head", .end_offset = Vec3(0.0f, 0.16f * s, 0.0f),
                   .center = *h + Vec3(0.0f, 0.0f, 0.09f * s), .axis = Vec3(0.0f, 1.0f, 0.0f),
                   .radius_axis = 0.085f * s, .radius_perp = 0.085f * s, .contraction = 0.12f});
    for (const char* side : {"l", "r"}) {
        const std::string up = std::string("upperarm_") + side, lo = std::string("lowerarm_") + side;
        auto a = head(up);
        auto b = head(lo);
        if (!a || !b) return std::unexpected(!a ? a.error() : b.error());
        const Vec3 axis = glm::normalize(*b - *a);
        out.push_back({.name = std::string("biceps_") + side, .bone = up, .bone_end = lo,
                       .center = glm::mix(*a, *b, 0.55f), .axis = axis,
                       .radius_axis = 0.42f * glm::length(*b - *a), .radius_perp = 0.07f * s,
                       .flex_joints = {up, lo, std::string("hand_") + side}, .contraction = 0.2f});
    }
    auto s1 = head("spine_01");
    auto s2 = head("spine_02");
    if (!s1 || !s2) return std::unexpected(!s1 ? s1.error() : s2.error());
    out.push_back({.name = "belly", .bone = "spine_01", .bone_end = "spine_03",
                   .center = glm::mix(*s1, *s2, 0.5f) + Vec3(0.0f, 0.0f, 0.085f * s), .axis = Vec3(0.0f, 1.0f, 0.0f),
                   .radius_axis = 0.1f * s, .radius_perp = 0.12f * s, .contraction = 0.1f});
    return out;
}

std::vector<std::string> parse_soft_tissue_list(std::string_view list) {
    std::vector<std::string> out;
    if (list == "all") return {"face", "biceps_l", "biceps_r", "belly"};
    usize start = 0;
    while (start <= list.size()) {
        const usize comma = list.find(',', start);
        std::string_view part = list.substr(start, comma == std::string_view::npos ? std::string_view::npos : comma - start);
        while (!part.empty() && part.front() == ' ') part.remove_prefix(1);
        while (!part.empty() && part.back() == ' ') part.remove_suffix(1);
        if (!part.empty() && std::ranges::find(out, part) == out.end()) out.emplace_back(part);
        if (comma == std::string_view::npos) break;
        start = comma + 1;
    }
    return out;
}

namespace {

Result<SoftTissueMesh> build_region(const CharacterRig& rig, const SkinnedMeshData& mesh, const SoftTissueRegionDesc& d,
                                    const rig_detail::VoxelGrid& voxels) {
    const rig_detail::VoxelGrid* body = &voxels;
    if (!(d.radius_axis > 0.0f) || !(d.radius_perp > 0.0f) || d.min_tets < 6 || d.max_tets < d.min_tets) {
        return make_error(ErrorCode::InvalidArgument, "Soft tissue region needs positive radii and a tet range.", d.name);
    }
    const i32 bone = rig.find(d.bone);
    if (bone < 0) return make_error(ErrorCode::NotFound, "Soft tissue bone not in the rig.", d.bone);
    const i32 bone_end = d.bone_end.empty() ? bone : rig.find(d.bone_end);
    if (bone_end < 0) return make_error(ErrorCode::NotFound, "Soft tissue bone_end not in the rig.", d.bone_end);
    SoftTissueRegionDesc desc = d;
    desc.axis = glm::length(d.axis) > 0.0f ? glm::normalize(d.axis) : Vec3(0.0f, 1.0f, 0.0f);

    std::vector<u32> region;
    std::vector<Vec3> region_pos;
    for (u32 i = 0; i < mesh.positions.size(); ++i) {
        if (spheroid_q(desc, mesh.positions[i]) < 1.0f) {
            region.push_back(i);
            region_pos.push_back(mesh.positions[i]);
        }
    }
    if (region.empty()) return make_error(ErrorCode::InvalidArgument, "Soft tissue region holds no surface vertex.", d.name);

    // Bisect the cell size so 6 x cells lands in the tet range (count falls as h grows).
    const f32 target = 0.5f * static_cast<f32>(d.min_tets + d.max_tets);
    f32 lo = 0.004f, hi = 2.0f * (std::max)(desc.radius_axis, desc.radius_perp);
    Lattice best;
    f32 best_err = std::numeric_limits<f32>::max();
    for (int it = 0; it < 24; ++it) {
        const f32 h = std::sqrt(lo * hi);
        Lattice l = make_lattice(desc, *body, region_pos, h);
        const f32 tets = 6.0f * static_cast<f32>(l.cells.size());
        const bool in_range = tets >= static_cast<f32>(d.min_tets) && tets <= static_cast<f32>(d.max_tets);
        const f32 err = std::abs(tets - target) + (in_range ? 0.0f : 1e6f);
        if (err < best_err) {
            best_err = err;
            best = std::move(l);
        }
        (tets > target ? lo : hi) = h;
    }
    if (best_err >= 1e6f) return make_error(ErrorCode::InvalidArgument, "Soft tissue lattice cannot reach the tet range.", d.name);

    SoftTissueMesh out;
    out.name = d.name;
    out.cell_m = best.h;
    std::map<std::array<i32, 3>, u32> node_of;
    const auto node = [&](std::array<i32, 3> c) {
        auto [it, inserted] = node_of.try_emplace(c, static_cast<u32>(out.rest.size()));
        if (inserted) out.rest.push_back(best.origin + Vec3(c[0], c[1], c[2]) * best.h);
        return it->second;
    };
    std::map<std::array<i32, 3>, u32> cell_index;
    for (const auto& c : best.cells) {
        cell_index[c] = static_cast<u32>(out.tets.size());
        std::array<u32, 8> corner{};
        for (u32 b = 0; b < 8; ++b) corner[b] = node({c[0] + static_cast<i32>(b & 1u), c[1] + static_cast<i32>((b >> 1) & 1u), c[2] + static_cast<i32>((b >> 2) & 1u)});
        for (const auto& order : kAxisOrders) {
            std::array<u32, 4> t{corner[0], corner[order[0]], corner[order[0] | order[1]], corner[7]};
            f32 v = signed_volume(out.rest[t[0]], out.rest[t[1]], out.rest[t[2]], out.rest[t[3]]);
            if (v < 0.0f) {
                std::swap(t[2], t[3]);
                v = -v;
            }
            out.tets.push_back(t);
            out.tet_volume.push_back(v);
        }
    }
    const usize n = out.rest.size();
    out.mass.assign(n, 0.0f);
    for (usize t = 0; t < out.tets.size(); ++t) {
        for (u32 k : out.tets[t]) out.mass[k] += out.tet_volume[t] * 1000.0f / 4.0f;
    }
    {
        std::vector<std::array<u32, 2>> e;
        for (const auto& t : out.tets) {
            for (int a = 0; a < 4; ++a) {
                for (int b = a + 1; b < 4; ++b) e.push_back({(std::min)(t[a], t[b]), (std::max)(t[a], t[b])});
            }
        }
        std::ranges::sort(e);
        e.erase(std::unique(e.begin(), e.end()), e.end());
        out.edges = std::move(e);
    }

    // Node skin weights: inverse-distance blend of the 8 nearest surface vertices, top 4.
    out.node_joints.resize(n);
    out.node_weights.resize(n);
    const u32 joints = rig.joint_count();
    std::vector<f32> acc(joints, 0.0f);
    std::vector<std::pair<f32, u32>> near;
    for (usize i = 0; i < n; ++i) {
        near.clear();
        for (u32 v = 0; v < mesh.positions.size(); ++v) {
            const Vec3 dv = mesh.positions[v] - out.rest[i];
            near.emplace_back(glm::dot(dv, dv), v);
        }
        std::partial_sort(near.begin(), near.begin() + (std::min)(near.size(), usize{8}), near.end());
        std::ranges::fill(acc, 0.0f);
        for (usize k = 0; k < (std::min)(near.size(), usize{8}); ++k) {
            const f32 w = 1.0f / (near[k].first + 1e-6f);
            const u32 v = near[k].second;
            for (int c = 0; c < 4; ++c) {
                if (mesh.weights[v][c] > 0.0f && mesh.joints[v][static_cast<usize>(c)] < joints) acc[mesh.joints[v][static_cast<usize>(c)]] += w * mesh.weights[v][c];
            }
        }
        std::array<u32, 4> best_j{0, 0, 0, 0};
        Vec4 best_w(0.0f);
        for (u32 j = 0; j < joints; ++j) {
            for (int k = 0; k < 4; ++k) {
                if (acc[j] > best_w[k]) {
                    for (int m = 3; m > k; --m) {
                        best_w[m] = best_w[m - 1];
                        best_j[static_cast<usize>(m)] = best_j[static_cast<usize>(m - 1)];
                    }
                    best_w[k] = acc[j];
                    best_j[static_cast<usize>(k)] = j;
                    break;
                }
            }
        }
        const f32 sum = best_w.x + best_w.y + best_w.z + best_w.w;
        out.node_joints[i] = best_j;
        out.node_weights[i] = sum > 0.0f ? best_w / sum : Vec4(1.0f, 0.0f, 0.0f, 0.0f);
        if (sum <= 0.0f) out.node_joints[i] = {static_cast<u32>(bone), 0, 0, 0};
    }

    // Core capsule, pinning and embedding.
    out.core_joint = static_cast<u32>(bone);
    out.core_end_joint = static_cast<u32>(bone_end);
    out.core_a = Vec3(rig.rest_model()[static_cast<usize>(bone)][3]);
    out.core_b = d.bone_end.empty() ? out.core_a + d.end_offset : Vec3(rig.rest_model()[static_cast<usize>(bone_end)][3]);
    f32 nearest = std::numeric_limits<f32>::max();
    for (const Vec3& p : region_pos) nearest = (std::min)(nearest, segment_distance(p, out.core_a, out.core_b));
    out.core_radius = d.core_ratio * nearest;
    out.pinned.assign(n, 0);
    for (usize i = 0; i < n; ++i) {
        const bool outside = spheroid_q(desc, out.rest[i]) > 1.44f; // free ring past the embedding falloff
        const bool core = segment_distance(out.rest[i], out.core_a, out.core_b) < out.core_radius;
        out.pinned[i] = (outside || core) ? 1 : 0;
        if (!out.pinned[i]) ++out.free_nodes;
    }
    if (out.free_nodes == 0) return make_error(ErrorCode::InvalidArgument, "Soft tissue region has no free node.", d.name);
    for (usize r = 0; r < region.size(); ++r) {
        const Vec3& p = region_pos[r];
        const f32 q = std::sqrt(spheroid_q(desc, p));
        const f32 s = std::clamp((q - 0.55f) / 0.45f, 0.0f, 1.0f);
        const f32 falloff = 1.0f - s * s * (3.0f - 2.0f * s);
        if (falloff <= 0.0f) continue;
        const Vec3 f = (p - best.origin) / best.h;
        const auto it = cell_index.find({static_cast<i32>(std::floor(f.x)), static_cast<i32>(std::floor(f.y)), static_cast<i32>(std::floor(f.z))});
        if (it == cell_index.end()) continue;
        // Wendland C2 psi(r) = (1 - r/R)^4 (4 r/R + 1), R = 1.75 h covers the 8 corners of the cell;
        // nodes past the kept 16 sit at r > 0.88 R where psi < 8e-4.
        const f32 support = 1.75f * best.h;
        std::vector<std::pair<f32, u32>> cand;
        for (u32 i = 0; i < n; ++i) {
            const f32 x = glm::length(out.rest[i] - p) / support;
            if (x < 1.0f) cand.emplace_back((1.0f - x) * (1.0f - x) * (1.0f - x) * (1.0f - x) * (4.0f * x + 1.0f), i);
        }
        std::ranges::sort(cand, std::greater{});
        if (cand.size() > kSoftEmbedNodes) cand.resize(kSoftEmbedNodes);
        f32 total = 0.0f;
        for (const auto& [w, i] : cand) total += w;
        if (total <= 0.0f) continue;
        std::array<u32, kSoftEmbedNodes> nodes{};
        std::array<f32, kSoftEmbedNodes> weights{};
        for (usize k = 0; k < cand.size(); ++k) {
            nodes[k] = cand[k].second;
            weights[k] = cand[k].first / total * falloff;
        }
        out.embed_vertex.push_back(region[r]);
        out.embed_nodes.push_back(nodes);
        out.embed_weights.push_back(weights);
    }
    if (out.embed_vertex.empty()) return make_error(ErrorCode::InvalidArgument, "Soft tissue region embeds no vertex.", d.name);
    for (usize k = 0; k < 3; ++k) out.flex[k] = d.flex_joints[k].empty() ? -1 : rig.find(d.flex_joints[k]);
    if (out.flex[0] < 0 || out.flex[1] < 0 || out.flex[2] < 0) {
        out.flex = {-1, -1, -1};
    } else {
        for (usize k = 0; k < 3; ++k) out.flex_bind[k] = Vec3(rig.rest_model()[static_cast<usize>(out.flex[k])][3]);
        out.flex_rest_deg = glm::degrees(std::acos(std::clamp(
            glm::dot(glm::normalize(out.flex_bind[1] - out.flex_bind[0]), glm::normalize(out.flex_bind[2] - out.flex_bind[1])), -1.0f, 1.0f)));
    }
    out.fibre = desc.axis;
    out.contraction = std::clamp(d.contraction, 0.0f, 0.5f);
    return out;
}

} // namespace

Result<SoftTissueMesh> build_soft_tissue(const CharacterRig& rig, const SkinnedMeshData& mesh, const SoftTissueRegionDesc& d) {
    auto body = rig_detail::voxelize(mesh.positions, mesh.indices, kFineResolution);
    if (!body) return std::unexpected(body.error());
    return build_region(rig, mesh, d, *body);
}

Result<std::vector<SoftTissueMesh>> build_soft_tissue_regions(const CharacterRig& rig, const SkinnedMeshData& mesh,
                                                              std::span<const SoftTissueRegionDesc> descs) {
    auto body = rig_detail::voxelize(mesh.positions, mesh.indices, kFineResolution);
    if (!body) return std::unexpected(body.error());
    std::vector<SoftTissueMesh> out;
    for (const auto& d : descs) {
        auto m = build_region(rig, mesh, d, *body);
        if (!m) return std::unexpected(m.error());
        out.push_back(std::move(*m));
    }
    return out;
}

} // namespace yr::animation
