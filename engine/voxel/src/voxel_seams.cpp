// Item 213: open / non-manifold / mis-oriented edge count over welded chunk meshes.
#include "yunreal/voxel/voxel_seams.hpp"

#include <bit>
#include <cmath>
#include <unordered_map>

namespace yr::voxel {

namespace {

struct PosKey {
    u32 x, y, z;
    [[nodiscard]] bool operator==(const PosKey&) const noexcept = default;
};
struct PosHash {
    [[nodiscard]] usize operator()(const PosKey& k) const noexcept {
        return static_cast<usize>((static_cast<u64>(k.x) * 73856093u) ^ (static_cast<u64>(k.y) * 19349663u) ^
                                  (static_cast<u64>(k.z) * 83492791u));
    }
};

struct EdgeUse {
    u32 forward = 0;  ///< a -> b with a < b
    u32 backward = 0;
};

} // namespace

SeamReport check_seams(std::span<const VoxelMesh* const> meshes, const std::array<f32, 6>* region) {
    SeamReport r;
    std::unordered_map<PosKey, u32, PosHash> weld;
    std::vector<std::array<f32, 3>> positions;
    std::unordered_map<u64, EdgeUse> edges;
    std::vector<u32> remap;
    for (const VoxelMesh* m : meshes) {
        if (m == nullptr) continue;
        remap.resize(m->vertices.size());
        for (usize i = 0; i < m->vertices.size(); ++i) {
            const auto& p = m->vertices[i].position;
            const PosKey key{std::bit_cast<u32>(p[0]), std::bit_cast<u32>(p[1]), std::bit_cast<u32>(p[2])};
            const auto [it, inserted] = weld.try_emplace(key, static_cast<u32>(positions.size()));
            if (inserted) positions.push_back(p);
            remap[i] = it->second;
        }
        for (usize t = 0; t + 2 < m->indices.size(); t += 3) {
            const std::array<u32, 3> v{remap[m->indices[t]], remap[m->indices[t + 1]], remap[m->indices[t + 2]]};
            ++r.triangles;
            if (v[0] == v[1] || v[1] == v[2] || v[0] == v[2]) {
                ++r.degenerate_triangles;
                continue;
            }
            for (int e = 0; e < 3; ++e) {
                const u32 a = v[e];
                const u32 b = v[(e + 1) % 3];
                const u64 key = a < b ? (static_cast<u64>(a) << 32u) | b : (static_cast<u64>(b) << 32u) | a;
                EdgeUse& use = edges[key];
                if (a < b) ++use.forward;
                else ++use.backward;
            }
        }
    }
    r.vertices = positions.size();
    const auto on_region_face = [&](const std::array<f32, 3>& a, const std::array<f32, 3>& b) {
        if (region == nullptr) return false;
        for (int ax = 0; ax < 3; ++ax) {
            for (const f32 plane : {(*region)[ax], (*region)[ax + 3]}) {
                const f32 eps = 1e-4f * std::max(1.0f, std::abs(plane));
                if (std::abs(a[ax] - plane) <= eps && std::abs(b[ax] - plane) <= eps) return true;
            }
        }
        return false;
    };
    for (const auto& [key, use] : edges) {
        const u32 total = use.forward + use.backward;
        if (total == 2 && use.forward == 1) continue;
        if (on_region_face(positions[key >> 32u], positions[key & 0xFFFFFFFFu])) {
            ++r.region_boundary_edges;
            continue;
        }
        if (total == 1) ++r.open_edges;
        else if (total > 2) ++r.nonmanifold_edges;
        else ++r.orientation_mismatches;
    }
    return r;
}

} // namespace yr::voxel
