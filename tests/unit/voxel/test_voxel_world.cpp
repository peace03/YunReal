// Item 213 (Phase E3): VoxelWorld streaming, all-or-nothing commits and sphere edits.
#include <catch2/catch_test_macros.hpp>

#include "yunreal/voxel/voxel_seams.hpp"
#include "yunreal/voxel/voxel_world.hpp"

#include <atomic>
#include <cmath>
#include <vector>

using namespace yr;
using namespace yr::voxel;

namespace {

VoxelWorldDesc terrain_world(u32 workers = 2) {
    VoxelWorldDesc d;
    d.gen = VoxelGenDesc{.height_amplitude_m = 12.0f, .height_frequency = 0.01f, .cave_threshold = 0.5f, .cave_depth_m = 20.0f};
    d.lod = LodSettings{.lod_count = 3, .view_distance_m = 160.0f, .split_factor = 1.5f, .min_y_m = -64.0f, .max_y_m = 64.0f};
    d.workers = workers;
    return d;
}

SeamReport seams(const VoxelWorld& w) {
    std::vector<std::shared_ptr<const VoxelMesh>> keep;
    std::vector<const VoxelMesh*> ptrs;
    for (const ShownChunk& c : w.shown()) {
        keep.push_back(w.mesh(c.mesh_id));
        REQUIRE(keep.back() != nullptr);
        ptrs.push_back(keep.back().get());
    }
    return check_seams(ptrs, &w.region());
}

/// Ground height under (x, z): first solid sample going down along the shown meshes' vertices.
f32 surface_height_near(const VoxelWorld& w, f32 x, f32 z) {
    f32 best = -1e9f;
    for (const ShownChunk& c : w.shown()) {
        const auto m = w.mesh(c.mesh_id);
        for (const auto& v : m->vertices) {
            if (std::abs(v.position[0] - x) < 0.6f && std::abs(v.position[2] - z) < 0.6f) best = std::max(best, v.position[1]);
        }
    }
    return best;
}

} // namespace

TEST_CASE("VoxelWorld: streams a three-LOD set and swaps it in whole", "[voxel]") {
    VoxelWorld w(terrain_world());
    const std::array<f32, 3> cam{3.0f, 20.0f, -5.0f};
    w.update(cam);
    CHECK(w.shown().empty()); // nothing until every chunk of the set is meshed
    REQUIRE(w.settle(cam));
    const VoxelStats s = w.stats();
    CHECK(s.set_swaps == 1u);
    CHECK(s.shown_per_lod[0] > 0u);
    CHECK(s.shown_per_lod[1] > 0u);
    CHECK(s.shown_per_lod[2] > 0u);
    CHECK(s.triangles > 10000u);
    const auto ready = w.take_ready();
    CHECK(ready.size() >= w.shown().size());
    const SeamReport r = seams(w);
    CHECK(r.open_edges == 0u);
    CHECK(r.nonmanifold_edges == 0u);
    CHECK(r.orientation_mismatches == 0u);
    WARN("streamed " << s.shown_chunks << " chunks (" << s.shown_per_lod[0] << "/" << s.shown_per_lod[1] << "/"
                     << s.shown_per_lod[2] << "), " << s.triangles << " triangles, generate p50 "
                     << s.generate_ms.percentile(0.5) << " ms, mesh p50 " << s.mesh_ms.percentile(0.5) << " ms, max "
                     << s.mesh_ms.max_ms << " ms, update max " << s.update_ms.max_ms << " ms");

    // Moving far enough re-selects; the old set stays shown until the new one is complete.
    const std::array<f32, 3> cam2{70.0f, 20.0f, 40.0f};
    const usize before = w.shown().size();
    w.update(cam2);
    CHECK(w.shown().size() == before);
    REQUIRE(w.settle(cam2));
    CHECK(w.stats().set_swaps == 2u);
    CHECK(seams(w).open_edges == 0u);
}

TEST_CASE("VoxelWorld: a sphere edit remeshes the touched chunks together and keeps seams closed",
          "[voxel]") {
    std::atomic<u32> colliders{0};
    VoxelWorldDesc d = terrain_world();
    d.on_lod0_mesh = [&](u64, const VoxelMesh&) {
        ++colliders;
        return 0.01;
    };
    VoxelWorld w(std::move(d));
    const std::array<f32, 3> cam{0.0f, 20.0f, 0.0f};
    REQUIRE(w.settle(cam));
    CHECK(colliders.load() > 0u);
    (void)w.take_ready();
    const f32 ground = surface_height_near(w, 1.0f, 1.0f);
    REQUIRE(ground > -100.0f);
    const auto shown_before = w.shown();

    // Dig at a chunk corner (x = z = 0 m is a chunk boundary) so several chunks change.
    w.edit({.op = EditOp::Remove, .center = {0.0f, ground, 0.0f}, .radius_m = 2.0f});
    REQUIRE(w.settle(cam));
    VoxelStats s = w.stats();
    CHECK(s.edits_committed == 1u);
    CHECK(s.last_edit_chunks >= 2u);
    CHECK(surface_height_near(w, 0.0f, 0.0f) < ground - 1.0f);
    CHECK(seams(w).open_edges == 0u);
    CHECK(seams(w).orientation_mismatches == 0u);
    usize changed = 0;
    for (const ShownChunk& c : w.shown()) {
        bool same = false;
        for (const ShownChunk& o : shown_before) same |= o.mesh_id == c.mesh_id;
        changed += same ? 0u : 1u;
    }
    CHECK(changed >= 2u);
    CHECK(changed <= s.last_edit_chunks);
    WARN("edit r=2 m: " << s.last_edit_chunks << " chunks, worker " << s.last_edit_worker_ms << " ms, per chunk max "
                        << s.edit_chunk_ms.max_ms << " ms, committed after " << s.edit_total_ms.last_ms << " ms");

    // Add material back; an edit high in the air changes no mesh.
    w.edit({.op = EditOp::Add, .center = {0.0f, ground, 0.0f}, .radius_m = 2.5f});
    REQUIRE(w.settle(cam));
    CHECK(surface_height_near(w, 0.0f, 0.0f) > ground - 0.5f);
    const auto shown_mid = w.shown();
    w.edit({.op = EditOp::Remove, .center = {5.0f, 60.0f, 5.0f}, .radius_m = 2.0f});
    REQUIRE(w.settle(cam));
    CHECK(w.stats().edits_committed == 3u);
    CHECK(w.stats().last_edit_chunks == 0u);
    CHECK(w.shown().size() == shown_mid.size());
    CHECK(seams(w).open_edges == 0u);
}

TEST_CASE("VoxelWorld: edits replay on chunks streamed in later", "[voxel]") {
    VoxelWorld w(terrain_world());
    const std::array<f32, 3> near{0.0f, 20.0f, 0.0f};
    REQUIRE(w.settle(near));
    const f32 ground = surface_height_near(w, 2.0f, 2.0f);
    w.edit({.op = EditOp::Remove, .center = {2.0f, ground, 2.0f}, .radius_m = 3.0f});
    REQUIRE(w.settle(near));
    const f32 dug = surface_height_near(w, 2.0f, 2.0f);
    CHECK(dug < ground - 1.0f);
    // Leave (the LOD0 chunks are dropped) and come back: the chunks regenerate with the edit replayed.
    REQUIRE(w.settle({400.0f, 20.0f, 400.0f}));
    REQUIRE(w.settle(near));
    CHECK(surface_height_near(w, 2.0f, 2.0f) == dug);
    CHECK(seams(w).open_edges == 0u);
}
