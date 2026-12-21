// Item 213 (Phase E3): Transvoxel meshing - orientation, bit-identical shared samples and zero open
// edges across chunk and LOD seams (own edge count and mesh_lint / manifold).
#include <catch2/catch_test_macros.hpp>

#include "yunreal/asset/mesh_lint.hpp"
#include "yunreal/voxel/transvoxel_mesher.hpp"
#include "yunreal/voxel/voxel_collider.hpp"
#include "yunreal/voxel/voxel_lod.hpp"
#include "yunreal/voxel/voxel_sdf.hpp"
#include "yunreal/voxel/voxel_seams.hpp"

#include <algorithm>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstring>
#include <memory>
#include <vector>

using namespace yr;
using namespace yr::voxel;

namespace {

VoxelGenDesc blob(f32 radius, std::array<f32, 3> center = {0.0f, 0.0f, 0.0f}) {
    return VoxelGenDesc{.shape = VoxelShape::Blob, .voxel_size_m = 0.5f, .seed = 7, .blob_center = center,
                        .blob_radius_m = radius, .blob_noise_m = 3.0f};
}

struct Meshed {
    std::vector<std::unique_ptr<VoxelMesh>> meshes;
    std::vector<const VoxelMesh*> ptrs;
    f64 mesh_ms = 0.0;
};

std::vector<ChunkData> fill_leaves(const VoxelGenerator& gen, const std::vector<ChunkKey>& leaves) {
    std::vector<ChunkData> data(leaves.size());
    for (usize i = 0; i < leaves.size(); ++i) gen.fill(leaves[i], data[i]);
    return data;
}

Meshed mesh_filled(const std::vector<ChunkData>& data, const std::vector<ChunkKey>& leaves,
                   const std::vector<u8>& masks, f32 transition_width) {
    Meshed out;
    for (usize i = 0; i < leaves.size(); ++i) {
        const auto t0 = std::chrono::steady_clock::now();
        out.meshes.push_back(std::make_unique<VoxelMesh>(
            mesh_chunk(data[i], leaves[i], masks[i], {.voxel_size_m = 0.5f, .transition_width = transition_width})));
        out.mesh_ms += std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now() - t0).count();
        out.ptrs.push_back(out.meshes.back().get());
    }
    return out;
}

Meshed mesh_leaves(const VoxelGenerator& gen, const std::vector<ChunkKey>& leaves, const std::vector<u8>& masks,
                   f32 transition_width) {
    return mesh_filled(fill_leaves(gen, leaves), leaves, masks, transition_width);
}

/// Share of triangles whose winding normal agrees with the SDF gradient normals of their corners.
f64 outward_share(const std::vector<const VoxelMesh*>& meshes, bool transition_only = false) {
    u64 good = 0, total = 0;
    for (const VoxelMesh* m : meshes) {
        const usize first = transition_only ? static_cast<usize>(m->regular_triangles) * 3u : 0u;
        for (usize t = first; t + 2 < m->indices.size(); t += 3) {
            const auto& a = m->vertices[m->indices[t]];
            const auto& b = m->vertices[m->indices[t + 1]];
            const auto& c = m->vertices[m->indices[t + 2]];
            const std::array<f32, 3> e1{b.position[0] - a.position[0], b.position[1] - a.position[1], b.position[2] - a.position[2]};
            const std::array<f32, 3> e2{c.position[0] - a.position[0], c.position[1] - a.position[1], c.position[2] - a.position[2]};
            const std::array<f32, 3> n{e1[1] * e2[2] - e1[2] * e2[1], e1[2] * e2[0] - e1[0] * e2[2], e1[0] * e2[1] - e1[1] * e2[0]};
            const f32 len = std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
            if (len < 1e-6f) continue; // flat transition slivers / degenerate
            f32 d = 0.0f;
            for (int k = 0; k < 3; ++k) d += n[k] * (a.normal[k] + b.normal[k] + c.normal[k]);
            ++total;
            good += d > 0.0f ? 1u : 0u;
        }
    }
    return total == 0 ? 1.0 : static_cast<f64>(good) / static_cast<f64>(total);
}

u64 lint_non_manifold_edges(const std::vector<const VoxelMesh*>& meshes) {
    std::vector<std::array<f32, 3>> pos;
    std::vector<u32> idx;
    for (const VoxelMesh* m : meshes) {
        const u32 base = static_cast<u32>(pos.size());
        for (const auto& v : m->vertices) pos.push_back(v.position);
        for (const u32 i : m->indices) idx.push_back(base + i);
    }
    const asset::PartMesh part = asset::weld_part("voxel", pos, idx);
    asset::MeshLintOptions opt;
    opt.require_ground = false;
    opt.min_thickness = 0.0;
    auto report = asset::lint_parts(std::span<const asset::PartMesh>(&part, 1), opt);
    REQUIRE(report.has_value());
    u64 edges = 0;
    for (const auto& d : report->defects) {
        if (d.type == "non_manifold" || d.type == "empty_volume") edges += static_cast<u64>(std::max(d.value, 1.0));
    }
    return edges;
}

} // namespace

TEST_CASE("Voxel: shared grid points have the same SDF bits in every chunk and LOD", "[voxel]") {
    const VoxelGenerator gen(VoxelGenDesc{}, 4.0f);
    ChunkData a, b, coarse;
    gen.fill({0, 0, 0, 0}, a);
    gen.fill({1, 0, 0, 0}, b);
    gen.fill({0, 0, 0, 1}, coarse);
    for (i32 z = 0; z < kChunkSamples; ++z) {
        for (i32 y = 0; y < kChunkSamples; ++y) {
            // x = 32 of chunk 0 is x = 0 of chunk 1.
            CHECK(std::memcmp(&a.values[sample_index(32, y, z)], &b.values[sample_index(0, y, z)], sizeof(f32)) == 0);
        }
    }
    for (i32 z = 0; z < kChunkSamples; z += 2) {
        for (i32 y = 0; y < kChunkSamples; y += 2) {
            for (i32 x = 0; x < kChunkSamples; x += 2) {
                const f32 fine = a.values[sample_index(x, y, z)];
                const f32 c = coarse.values[sample_index(x / 2, y / 2, z / 2)];
                REQUIRE(std::memcmp(&fine, &c, sizeof(f32)) == 0);
            }
        }
    }
    CHECK(gen.value_at(10, 3, 7) == a.values[sample_index(10, 3, 7)]);
}

TEST_CASE("Voxel: a closed blob in one chunk is watertight and wound outward", "[voxel]") {
    const VoxelGenerator gen(blob(5.0f, {8.0f, 8.0f, 8.0f}), 4.0f);
    const Meshed m = mesh_leaves(gen, {{0, 0, 0, 0}}, {0}, 0.0f);
    REQUIRE(m.meshes[0]->indices.size() > 300u);
    const SeamReport r = check_seams(m.ptrs);
    CHECK(r.open_edges == 0u);
    CHECK(r.nonmanifold_edges == 0u);
    CHECK(r.orientation_mismatches == 0u);
    CHECK(outward_share(m.ptrs) > 0.99);
}

TEST_CASE("Voxel: Transvoxel seams across one-step LOD faces close the surface", "[voxel]") {
    // LOD1 chunks 32 m: blob across the eight around the origin; one of them split into LOD0.
    const VoxelGenerator gen(blob(18.0f), 4.0f);
    std::vector<ChunkKey> leaves;
    for (i32 z = -1; z <= 0; ++z)
        for (i32 y = -1; y <= 0; ++y)
            for (i32 x = -1; x <= 0; ++x) {
                if (x == 0 && y == 0 && z == 0) {
                    for (i32 c = 0; c < 8; ++c) leaves.push_back({c & 1, (c >> 1) & 1, (c >> 2) & 1, 0u});
                } else {
                    leaves.push_back({x, y, z, 1u});
                }
            }
    const std::vector<u8> masks = transition_masks(leaves);
    u32 transition_faces = 0;
    for (const u8 mk : masks) transition_faces += static_cast<u32>(std::popcount(mk));
    CHECK(transition_faces == 12u); // the three inner faces of the split chunk, four children each
    const Meshed m = mesh_leaves(gen, leaves, masks, 0.0f);
    u64 transition_tris = 0;
    for (const auto& mesh : m.meshes) transition_tris += mesh->transition_triangles;
    CHECK(transition_tris > 0u);
    const SeamReport r = check_seams(m.ptrs);
    CHECK(r.open_edges == 0u);
    CHECK(r.nonmanifold_edges == 0u);
    CHECK(r.orientation_mismatches == 0u);
    CHECK(outward_share(m.ptrs) > 0.99);
    CHECK(lint_non_manifold_edges(m.ptrs) == 0u);

    // Without transition cells the same layout cracks (the reason they exist).
    const Meshed plain = mesh_leaves(gen, leaves, std::vector<u8>(leaves.size(), 0), 0.0f);
    CHECK(check_seams(plain.ptrs).open_edges > 0u);
}

TEST_CASE("Voxel: three-LOD leaf sets around the camera mesh without open edges", "[voxel]") {
    const LodSettings lod{.lod_count = 3, .voxel_size_m = 0.5f, .view_distance_m = 160.0f, .split_factor = 1.5f,
                          .min_y_m = -64.0f, .max_y_m = 64.0f};
    const VoxelGenerator gen(blob(26.0f, {5.0f, -3.0f, 2.0f}), 4.0f);
    for (const std::array<f32, 3> cam : {std::array<f32, 3>{0.0f, 30.0f, 0.0f}, std::array<f32, 3>{-20.0f, 5.0f, 18.0f},
                                         std::array<f32, 3>{33.0f, -10.0f, -7.0f}}) {
        const LeafSet set = select_leaves(lod, cam);
        std::array<u32, 3> per_lod{};
        for (const auto& k : set.leaves) ++per_lod[k.lod];
        CHECK(per_lod[0] > 0u);
        CHECK(per_lod[1] > 0u);
        CHECK(per_lod[2] > 0u);
        const std::vector<ChunkData> data = fill_leaves(gen, set.leaves); // shared by both widths
        const Meshed m = mesh_filled(data, set.leaves, set.masks, 0.0f);
        const SeamReport r = check_seams(m.ptrs, &set.region);
        UNSCOPED_INFO("camera " << cam[0] << "," << cam[1] << "," << cam[2] << ": " << set.leaves.size() << " leaves, "
                                << r.triangles << " triangles, open " << r.open_edges);
        CHECK(r.open_edges == 0u);
        CHECK(r.nonmanifold_edges == 0u);
        CHECK(r.orientation_mismatches == 0u);
        // mesh_lint (the independent manifold check) runs in the one-step seam test above: on ~118k
        // triangles it takes ~15 s in Release and >10 min in Debug, so it is not repeated here.
        // The paper's shrunk transition layout, for the record (see transvoxel_mesher.hpp).
        const Meshed shrunk = mesh_filled(data, set.leaves, set.masks, 0.5f);
        const SeamReport rs = check_seams(shrunk.ptrs, &set.region);
        WARN("transition_width 0.5: open " << rs.open_edges << ", non-manifold " << rs.nonmanifold_edges
                                            << ", mismatched " << rs.orientation_mismatches << " of " << rs.triangles
                                            << " triangles");
    }
}

TEST_CASE("Voxel: terrain chunk mesh time", "[voxel][perf]") {
    const VoxelGenerator gen(VoxelGenDesc{}, 4.0f);
    ChunkData data;
    const auto t0 = std::chrono::steady_clock::now();
    gen.fill({0, 0, 0, 0}, data);
    const f64 fill_ms = std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now() - t0).count();
    REQUIRE(data.has_surface);
    f64 best = 1e9;
    VoxelMesh mesh;
    for (int i = 0; i < 5; ++i) {
        const auto t1 = std::chrono::steady_clock::now();
        mesh = mesh_chunk(data, {0, 0, 0, 0}, kFacePosX | kFacePosZ, {.voxel_size_m = 0.5f});
        best = std::min(best, std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now() - t1).count());
    }
    WARN("LOD0 terrain chunk: fill " << fill_ms << " ms, mesh " << best << " ms, " << mesh.indices.size() / 3
                                     << " triangles, " << mesh.vertices.size() << " vertices");
    CHECK(mesh.indices.size() / 3 > 1000u);
#ifdef NDEBUG
    CHECK(best < 2.0);
#endif
}

TEST_CASE("Voxel: collider meshes are simplified with the chunk border kept", "[voxel]") {
    const VoxelGenerator gen(VoxelGenDesc{}, 4.0f);
    ChunkData data;
    gen.fill({0, 0, 0, 0}, data);
    const VoxelMesh mesh = mesh_chunk(data, {0, 0, 0, 0}, 0u, {.voxel_size_m = 0.5f});
    REQUIRE(mesh.indices.size() > 300u);
    const ColliderMesh plain = collider_mesh(mesh, 0.0f);
    CHECK(plain.indices.size() == mesh.indices.size());
    const auto t0 = std::chrono::steady_clock::now();
    const ColliderMesh cm = collider_mesh(mesh, 0.5f / 6.0f);
    const f64 ms = std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now() - t0).count();
    const usize tris = cm.indices.size() / 3u;
    WARN("collider: " << mesh.indices.size() / 3u << " -> " << tris << " triangles in " << ms << " ms");
    CHECK(tris * 2u < mesh.indices.size() / 3u);
    // Every border vertex (on the chunk's x faces) survives, so neighbour colliders still meet.
    const f32 hi_x = chunk_size_m(0, 0.5f);
    usize border = 0, kept = 0;
    for (const auto& v : mesh.vertices) {
        if (v.position[0] != 0.0f && v.position[0] != hi_x) continue;
        ++border;
        kept += std::ranges::find(cm.positions, v.position) != cm.positions.end() ? 1u : 0u;
    }
    CHECK(border > 0u);
    CHECK(kept == border);
}
