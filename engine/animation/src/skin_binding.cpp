#include "yunreal/animation/skin_binding.hpp"

#include "rig_common.hpp"
#include "skin_binding_internal.hpp"
#include "rig_voxel.hpp"

#include <algorithm>
#include <cstddef>
#include <array>
#include <cmath>
#include <limits>
#include <string>

namespace yr::animation {

namespace {

using rig_detail::DijkstraSeed;
using rig_detail::Nearest;
using rig_detail::VoxelGrid;

constexpr f32 kInf = std::numeric_limits<f32>::infinity();
constexpr i32 kNearestSearch = 2; ///< cells: vertex -> nearest solid cell when no corner is usable

[[nodiscard]] Vec3 segment_closest(const Vec3& p, const BindBone& b) noexcept {
    const Vec3 ab = b.tail - b.head;
    const f32 l2 = glm::dot(ab, ab);
    const f32 t = l2 > 0.0f ? std::clamp(glm::dot(p - b.head, ab) / l2, 0.0f, 1.0f) : 0.0f;
    return b.head + t * ab;
}

[[nodiscard]] f32 segment_distance(const Vec3& p, const BindBone& b) noexcept { return glm::length(p - segment_closest(p, b)); }

/// Trilinear sample of a per-cell field at p (cell centres; clamped to the grid).
[[nodiscard]] f32 sample_field(const VoxelGrid& g, std::span<const f32> field, const Vec3& p) noexcept {
    const Vec3 q = (p - g.origin) / g.h - 0.5f;
    const Vec3 base = glm::floor(q);
    const Vec3 fr = q - base;
    f32 sum = 0.0f;
    for (u32 c = 0; c < 8; ++c) {
        const i32 x = std::clamp(static_cast<i32>(base.x) + static_cast<i32>(c & 1u), 0, g.dims[0] - 1);
        const i32 y = std::clamp(static_cast<i32>(base.y) + static_cast<i32>((c >> 1) & 1u), 0, g.dims[1] - 1);
        const i32 z = std::clamp(static_cast<i32>(base.z) + static_cast<i32>((c >> 2) & 1u), 0, g.dims[2] - 1);
        const f32 w = ((c & 1u) ? fr.x : 1.0f - fr.x) * (((c >> 1) & 1u) ? fr.y : 1.0f - fr.y) * (((c >> 2) & 1u) ? fr.z : 1.0f - fr.z);
        sum += w * field[g.index(x, y, z)];
    }
    return sum;
}

/// True when the straight line from surface vertex p to q stays inside the solid voxels (the
/// first cell next to the surface may be empty). Then the interior distance is the straight one,
/// free of the 26-neighbour metrication error.
[[nodiscard]] bool line_of_sight(const VoxelGrid& g, const Vec3& p, const Vec3& q) noexcept {
    const f32 len = glm::length(q - p);
    const u32 steps = std::min<u32>(4096u, static_cast<u32>(std::ceil(len / (0.5f * g.h))));
    for (u32 k = 1; k <= steps; ++k) {
        const f32 t = static_cast<f32>(k) / static_cast<f32>(steps);
        if (t * len < g.h) continue;
        if (g.solid_at(glm::mix(p, q, t)) < 0) return false;
    }
    return true;
}


/// Solid cells a vertex reads the distance fields from: the trilinear corners on the inner side
/// of the surface (centre not more than half a cell along the normal, so cells of a neighbouring
/// limb across a thin gap are skipped), else the nearest solid cell within kNearestSearch cells.
struct Sampler {
    std::array<i32, 8> id{};
    std::array<f32, 8> w{};
    std::array<f32, 8> offset{}; ///< added distance (nearest-cell fallback: vertex to cell centre)
    u32 count = 0;
};

[[nodiscard]] Sampler make_sampler(const VoxelGrid& g, const Vec3& p, const Vec3& n) {
    Sampler s;
    const Vec3 q = (p - g.origin) / g.h - 0.5f;
    const Vec3 base = glm::floor(q);
    const Vec3 fr = q - base;
    f32 total = 0.0f;
    for (u32 c = 0; c < 8; ++c) {
        const i32 x = static_cast<i32>(base.x) + static_cast<i32>(c & 1u);
        const i32 y = static_cast<i32>(base.y) + static_cast<i32>((c >> 1) & 1u);
        const i32 z = static_cast<i32>(base.z) + static_cast<i32>((c >> 2) & 1u);
        if (!g.inside(x, y, z)) continue;
        const i32 id = g.solid_id[g.index(x, y, z)];
        if (id < 0) continue;
        const Vec3 center = g.center(g.index(x, y, z));
        if (glm::dot(center - p, n) > 0.5f * g.h) continue;
        const f32 w = ((c & 1u) ? fr.x : 1.0f - fr.x) * (((c >> 1) & 1u) ? fr.y : 1.0f - fr.y) * (((c >> 2) & 1u) ? fr.z : 1.0f - fr.z);
        s.id[s.count] = id;
        s.w[s.count] = w + 1e-6f;
        s.offset[s.count] = 0.0f;
        total += s.w[s.count];
        ++s.count;
    }
    if (s.count > 0) {
        for (u32 k = 0; k < s.count; ++k) s.w[k] /= total;
        return s;
    }
    const auto c = g.cell_of(p);
    f32 best = kInf;
    for (i32 dz = -kNearestSearch; dz <= kNearestSearch; ++dz)
        for (i32 dy = -kNearestSearch; dy <= kNearestSearch; ++dy)
            for (i32 dx = -kNearestSearch; dx <= kNearestSearch; ++dx) {
                const i32 x = c[0] + dx, y = c[1] + dy, z = c[2] + dz;
                if (!g.inside(x, y, z)) continue;
                const i32 id = g.solid_id[g.index(x, y, z)];
                if (id < 0) continue;
                const f32 d = glm::length(g.center(g.index(x, y, z)) - p);
                if (d < best) {
                    best = d;
                    s.id[0] = id;
                    s.offset[0] = d;
                }
            }
    if (std::isfinite(best)) {
        s.w[0] = 1.0f;
        s.count = 1;
    }
    return s;
}

[[nodiscard]] Result<void> validate(std::span<const Vec3> positions, std::span<const Vec3> normals, std::span<const BindBone> bones,
                                    const SkinBindOptions& o) {
    if (bones.empty() || bones.size() > kMaxRigJoints) {
        return make_error(ErrorCode::InvalidArgument, "Bone count out of range.", "1.." + std::to_string(kMaxRigJoints));
    }
    if (bones.size() > 65535) return make_error(ErrorCode::InvalidArgument, "JOINTS_0 is 16-bit.");
    if (o.method != "geodesic" && o.method != "euclidean") {
        return make_error(ErrorCode::InvalidArgument, "Unknown bind method: " + o.method, "geodesic | euclidean");
    }
    if (!std::isfinite(o.blend_ratio) || o.blend_ratio <= 0.0f || o.blend_ratio > 0.5f) {
        return make_error(ErrorCode::InvalidArgument, "blend_ratio must be in (0, 0.5].");
    }
    if (!normals.empty() && normals.size() != positions.size()) {
        return make_error(ErrorCode::InvalidArgument, "Normal count differs from the vertex count.");
    }
    for (usize i = 0; i < bones.size(); ++i) {
        const auto& b = bones[i];
        if (b.parent < -1 || b.parent >= static_cast<i32>(bones.size()) || b.parent == static_cast<i32>(i)) {
            return make_error(ErrorCode::InvalidArgument, "Bone parent out of range: bone " + std::to_string(i));
        }
        for (int a = 0; a < 3; ++a) {
            if (!std::isfinite(b.head[a]) || !std::isfinite(b.tail[a])) return make_error(ErrorCode::InvalidArgument, "Bone ends must be finite.");
        }
    }
    return {};
}


} // namespace

std::vector<BindBone> bind_bones(const AutoRigResult& rig) {
    std::vector<BindBone> out(rig.positions.size());
    for (usize i = 0; i < out.size(); ++i) {
        out[i].head = rig.positions[i];
        out[i].tail = i < rig.bone_tails.size() ? rig.bone_tails[i] : rig.positions[i];
        out[i].parent = i < rig.joints.size() ? rig.joints[i].parent : -1;
    }
    return out;
}

Result<SkinnedMeshData> bind_skin(std::span<const Vec3> positions, std::span<const Vec3> normals, std::span<const u32> indices,
                                  std::span<const BindBone> bones, const SkinBindOptions& options, SkinBindStats* stats) {
    if (auto v = validate(positions, normals, bones, options); !v) return std::unexpected(v.error());
    // The voxelizer validates the mesh (sizes, limits, finite positions, index range).
    auto grid = rig_detail::voxelize(positions, indices, options.voxel_resolution);
    if (!grid) return std::unexpected(grid.error());
    const VoxelGrid& g = *grid;
    const bool geodesic = options.method == "geodesic";
    if (bones.size() * positions.size() > kMaxBindDistanceEntries) {
        return make_error(ErrorCode::InvalidArgument, "Too many bones x vertices for skin binding.",
                          std::to_string(bones.size()) + " x " + std::to_string(positions.size()) + " > " +
                              std::to_string(kMaxBindDistanceEntries));
    }
    if (geodesic && bones.size() * g.cells.size() > kMaxBindDistanceEntries) {
        return make_error(ErrorCode::InvalidArgument, "Too many bones x solid voxels for geodesic binding.",
                          std::to_string(bones.size()) + " x " + std::to_string(g.cells.size()) + " > " +
                              std::to_string(kMaxBindDistanceEntries));
    }
    SkinnedMeshData out;
    out.positions.assign(positions.begin(), positions.end());
    out.indices.assign(indices.begin(), indices.end());
    out.normals.assign(normals.begin(), normals.end());
    if (out.normals.empty()) {
        out.normals.assign(positions.size(), Vec3(0.0f));
        for (usize t = 0; t + 2 < indices.size(); t += 3) {
            const Vec3& a = positions[indices[t]];
            const Vec3 f = glm::cross(positions[indices[t + 1]] - a, positions[indices[t + 2]] - a);
            for (usize k = 0; k < 3; ++k) out.normals[indices[t + k]] += f;
        }
        for (auto& n : out.normals) {
            const f32 l = glm::length(n);
            n = l > 1e-12f ? n / l : Vec3(0.0f, 1.0f, 0.0f);
        }
    }
    // Distances are taken from the body surface around each bone: d - r(q), r = interior distance
    // at the bone point q nearest to the vertex. A thick torso bone keeps its flanks against the
    // head of a thin limb bone whose joint sits inside the torso, and a bone ending at a thin neck
    // does not swallow the neck. Bone thickness (median r along the middle 60%) sizes the blends.
    const std::vector<f32> interior = rig_detail::interior_distance(g);
    const auto surface_offset = [&](const Vec3& q) { return sample_field(g, interior, q); };
    std::vector<f32> thickness(bones.size(), 0.0f);
    for (u32 b = 0; b < bones.size(); ++b) {
        std::vector<f32> samples;
        for (u32 k = 0; k <= 16; ++k) {
            const Vec3 p = glm::mix(bones[b].head, bones[b].tail, 0.2f + 0.6f * static_cast<f32>(k) / 16.0f);
            const i32 id = g.solid_at(p);
            if (id >= 0) samples.push_back(interior[g.cells[static_cast<usize>(id)]]);
        }
        if (samples.empty()) continue;
        std::nth_element(samples.begin(), samples.begin() + static_cast<std::ptrdiff_t>(samples.size() / 2), samples.end());
        thickness[b] = samples[samples.size() / 2];
    }
    const f32 height = g.bounds_max.y - g.bounds_min.y;
    const f32 radius = options.blend_ratio * std::max(height, 1e-6f);
    std::vector<Nearest> nearest(positions.size());
    u32 fallback = 0;
    if (geodesic) {
        std::vector<Sampler> samplers(positions.size());
        for (usize v = 0; v < positions.size(); ++v) {
            samplers[v] = make_sampler(g, positions[v], out.normals[v]);
            fallback += samplers[v].count == 0 ? 1u : 0u;
        }
        std::vector<f32> field;
        std::vector<DijkstraSeed> seeds;
        for (u32 b = 0; b < bones.size(); ++b) {
            // Seeds: solid cells along the bone (start distance = cell centre to segment).
            seeds.clear();
            const f32 len = glm::length(bones[b].tail - bones[b].head);
            const u32 steps = std::min<u32>(4096u, static_cast<u32>(std::ceil(len / (0.5f * g.h))) + 1u);
            for (u32 k = 0; k <= steps; ++k) {
                const Vec3 p = glm::mix(bones[b].head, bones[b].tail, static_cast<f32>(k) / static_cast<f32>(steps));
                const i32 id = g.solid_at(p);
                if (id >= 0) seeds.push_back({id, segment_distance(g.center(g.cells[static_cast<usize>(id)]), bones[b])});
            }
            if (seeds.empty()) { // bone outside the volume: the solid cells nearest to it
                f32 best = kInf;
                for (usize i = 0; i < g.cells.size(); ++i) best = std::min(best, segment_distance(g.center(g.cells[i]), bones[b]));
                for (usize i = 0; i < g.cells.size(); ++i) {
                    const f32 d = segment_distance(g.center(g.cells[i]), bones[b]);
                    if (d <= best + g.h) seeds.push_back({static_cast<i32>(i), d});
                }
            }
            rig_detail::shortest_paths(g, seeds, {}, field);
            for (usize v = 0; v < positions.size(); ++v) {
                const Sampler& s = samplers[v];
                f32 d = 0.0f;
                const Vec3 q = segment_closest(positions[v], bones[b]);
                if (s.count == 0 || line_of_sight(g, positions[v], q)) {
                    d = glm::length(positions[v] - q);
                } else {
                    for (u32 k = 0; k < s.count; ++k) d += s.w[k] * (field[static_cast<usize>(s.id[k])] + s.offset[k]);
                }
                nearest[v].offer(b, d - surface_offset(q));
            }
        }
    } else {
        for (usize v = 0; v < positions.size(); ++v) {
            for (u32 b = 0; b < bones.size(); ++b) {
                const Vec3 q = segment_closest(positions[v], bones[b]);
                nearest[v].offer(b, glm::length(positions[v] - q) - surface_offset(q));
            }
        }
    }
    rig_detail::assign_weights(positions, indices, bones, thickness, nearest, radius, g.h, out);
    if (stats) {
        stats->method = options.method;
        stats->voxel_size = g.h;
        stats->solid_voxels = static_cast<u32>(g.cells.size());
        stats->bones = static_cast<u32>(bones.size());
        stats->fallback_vertices = fallback;
        stats->blend_radius = radius;
    }
    return out;
}

} // namespace yr::animation
