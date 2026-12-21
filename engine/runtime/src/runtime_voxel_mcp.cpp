// Item 213 (Phase E3): MCP voxel.status / voxel.edit.

#include "runtime_voxel_state.hpp"

#include "yunreal/voxel/voxel_seams.hpp"

#include <glaze/glaze.hpp>

#include <chrono>

namespace yr::runtime {

namespace voxel_json {

constexpr glz::opts kLenient{.error_on_unknown_keys = false};

struct Timing {
    f64 last = 0.0;
    f64 p50 = 0.0;
    f64 p95 = 0.0;
    f64 max = 0.0;
    u64 count = 0;
};

[[nodiscard]] Timing timing(const voxel::TimingStat& t) {
    return {.last = t.last_ms, .p50 = t.percentile(0.5), .p95 = t.percentile(0.95), .max = t.max_ms, .count = t.count};
}

struct SeamAudit {
    bool ran = false;
    u64 triangles = 0;
    u64 open_edges = 0;
    u64 nonmanifold_edges = 0;
    u64 orientation_mismatches = 0;
    u64 region_boundary_edges = 0;
    u64 degenerate_triangles = 0;
    f64 ms = 0.0;
};

struct Status {
    bool active = false;
    u64 entity = 0;
    bool busy = false;
    u32 shown_chunks = 0;
    std::array<u32, voxel::kMaxLods> shown_per_lod{};
    u32 drawn = 0;
    u32 entries = 0;
    u32 pending_chunks = 0;
    u32 jobs_queued = 0;
    u32 jobs_running = 0;
    u64 triangles = 0;
    u64 vertices = 0;
    u64 sample_bytes = 0;
    u64 mesh_bytes = 0;
    u64 gpu_bytes = 0;
    u64 upload_bytes = 0;
    u32 set_swaps = 0;
    u32 balance_splits = 0;
    u32 edits = 0;
    u32 edits_committed = 0;
    u32 last_edit_chunks = 0;
    f64 last_edit_worker_ms = 0.0;
    u32 bodies = 0;
    u32 body_failures = 0;
    u64 collider_triangles_in = 0;  ///< LOD0 render triangles cooked so far
    u64 collider_triangles_out = 0; ///< after simplification
    u64 gpu_reserved_bytes = 0;     ///< buffer pages
    u32 hitches = 0; ///< frames with > 0.5 ms main-thread voxel work
    f32 clamp_m = 0.0f;
    std::array<f32, 6> region{};
    Timing generate_ms, edit_ms, mesh_ms, collider_ms, edit_chunk_ms, edit_total_ms, update_ms;
    Timing main_ms, upload_ms, body_ms; ///< main thread (runtime)
    voxel_detail::MainBreakdown worst_frame; ///< slowest main-thread frame, by step
    f64 edit_wait_ms = 0.0;             ///< voxel.edit wait: wall time until committed
    std::array<f32, 3> edit_center{};   ///< voxel.edit: the center used (after snap_to_surface)
    SeamAudit seams;                    ///< voxel.status seam_audit
};

struct StatusParams {
    bool reset_timings = false; ///< clear every timing (worker and main thread) and the hitch count
    bool seam_audit = false;    ///< weld the shown chunk meshes and count open / non-manifold edges
};


struct EditParams {
    std::string op = "remove"; ///< remove | add
    std::array<f32, 3> center{0.0f, 0.0f, 0.0f};
    f32 radius_m = 2.0f;
    bool wait = false; ///< settle (meshing + commit) before returning
    bool snap_to_surface = false; ///< center.y = the voxel collider surface under center.xz (physics ray)
    f64 timeout_ms = 10000.0;
};

} // namespace voxel_json

Result<std::string> EngineRuntime::Impl::voxel_status_with(f64 edit_wait_ms, std::array<f32, 3> edit_center,
                                                         bool seam_audit) {
    const VoxelRuntime* vr = voxels.get();
    voxel_json::Status st;
    if (seam_audit && vr != nullptr && vr->world) {
        const auto t0 = std::chrono::steady_clock::now();
        std::vector<std::shared_ptr<const voxel::VoxelMesh>> keep;
        std::vector<const voxel::VoxelMesh*> meshes;
        for (const voxel::ShownChunk& c : vr->world->shown()) {
            if (auto m = vr->world->mesh(c.mesh_id)) {
                meshes.push_back(m.get());
                keep.push_back(std::move(m));
            }
        }
        const voxel::SeamReport r = voxel::check_seams(meshes, &vr->world->region());
        st.seams = {.ran = true,
                    .triangles = r.triangles,
                    .open_edges = r.open_edges,
                    .nonmanifold_edges = r.nonmanifold_edges,
                    .orientation_mismatches = r.orientation_mismatches,
                    .region_boundary_edges = r.region_boundary_edges,
                    .degenerate_triangles = r.degenerate_triangles,
                    .ms = std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now() - t0).count()};
    }
    st.edit_wait_ms = edit_wait_ms;
    st.edit_center = edit_center;
    if (vr != nullptr && vr->world) {
        const voxel::VoxelWorld& vw = *vr->world;
        const voxel::VoxelStats s = vw.stats();
        st.active = true;
        st.entity = vr->entity;
        st.busy = vw.busy();
        st.shown_chunks = s.shown_chunks;
        st.shown_per_lod = s.shown_per_lod;
        st.drawn = vr->drawn;
        st.entries = s.entries;
        st.pending_chunks = s.pending_chunks;
        st.jobs_queued = s.jobs_queued;
        st.jobs_running = s.jobs_running;
        st.triangles = s.triangles;
        st.vertices = s.vertices;
        st.sample_bytes = s.sample_bytes;
        st.mesh_bytes = s.mesh_bytes;
        st.gpu_bytes = vr->gpu_bytes;
        st.upload_bytes = vr->upload_bytes;
        st.set_swaps = s.set_swaps;
        st.balance_splits = s.balance_splits;
        st.edits = s.edits;
        st.edits_committed = s.edits_committed;
        st.last_edit_chunks = s.last_edit_chunks;
        st.last_edit_worker_ms = s.last_edit_worker_ms;
        st.bodies = vr->body_count;
        st.body_failures = vr->body_failures;
        st.collider_triangles_in = vr->collider_triangles_in.load();
        st.collider_triangles_out = vr->collider_triangles_out.load();
        st.gpu_reserved_bytes = vr->pages.size() * (VoxelRuntime::kPageVertices * sizeof(voxel::VoxelVertex) +
                                                     VoxelRuntime::kPageIndices * sizeof(u32));
        st.hitches = vr->hitches;
        st.clamp_m = vw.clamp_m();
        st.region = s.region;
        st.generate_ms = voxel_json::timing(s.generate_ms);
        st.edit_ms = voxel_json::timing(s.edit_ms);
        st.mesh_ms = voxel_json::timing(s.mesh_ms);
        st.collider_ms = voxel_json::timing(s.collider_ms);
        st.edit_chunk_ms = voxel_json::timing(s.edit_chunk_ms);
        st.edit_total_ms = voxel_json::timing(s.edit_total_ms);
        st.update_ms = voxel_json::timing(s.update_ms);
        st.main_ms = voxel_json::timing(vr->main_ms);
        st.upload_ms = voxel_json::timing(vr->upload_ms);
        st.body_ms = voxel_json::timing(vr->body_ms);
        st.worst_frame = vr->worst;
    }
    std::string out;
    if (glz::write_json(st, out)) return make_error(ErrorCode::ParseError, "Failed to serialize voxel.status.");
    return out;
}

Result<std::string> EngineRuntime::Impl::voxel_status_json(std::string_view params) {
    voxel_json::StatusParams p;
    if (!params.empty() && glz::read<voxel_json::kLenient>(p, params)) {
        return make_error(ErrorCode::ParseError, "Failed to parse voxel.status parameters.");
    }
    auto out = voxel_status_with(0.0, {}, p.seam_audit);
    if (p.reset_timings && voxels && voxels->world) {
        voxels->world->reset_timings();
        voxels->main_ms = {};
        voxels->upload_ms = {};
        voxels->body_ms = {};
        voxels->hitches = 0;
        voxels->worst = {};
    }
    return out;
}

Result<std::string> EngineRuntime::Impl::voxel_edit_json(std::string_view params) {
    voxel_json::EditParams p;
    if (!params.empty() && glz::read<voxel_json::kLenient>(p, params)) {
        return make_error(ErrorCode::ParseError, "Failed to parse voxel.edit parameters.");
    }
    if (p.op != "remove" && p.op != "add") return make_error(ErrorCode::InvalidArgument, "op must be remove | add.");
    if (!(p.radius_m > 0.0f) || p.radius_m > 64.0f || !std::isfinite(p.center[0]) || !std::isfinite(p.center[1]) ||
        !std::isfinite(p.center[2])) {
        return make_error(ErrorCode::InvalidArgument, "voxel.edit needs a finite center and 0 < radius_m <= 64.");
    }
    if (!voxels || !voxels->world) {
        return make_error(ErrorCode::InvalidArgument, "No active VoxelVolume (enable one and render a frame).");
    }
    if (p.snap_to_surface) {
#ifdef YR_RUNTIME_HAS_PHASE3
        const auto hit = physics_initialized
                             ? physics_world.raycast(Vec3(p.center[0], p.center[1] + 1000.0f, p.center[2]),
                                                     Vec3(0.0f, -1.0f, 0.0f), 4000.0f)
                             : std::nullopt;
        if (!hit || hit->user_data != voxels->entity) {
            return make_error(ErrorCode::NotFound, "snap_to_surface: no voxel collider under the center.");
        }
        p.center[1] = hit->point.y;
#else
        return make_error(ErrorCode::InvalidArgument, "snap_to_surface needs the Phase 3 runtime (physics).");
#endif
    }
    voxel::VoxelWorld& vw = *voxels->world;
    const auto t0 = std::chrono::steady_clock::now();
    (void)vw.edit({.op = p.op == "add" ? voxel::EditOp::Add : voxel::EditOp::Remove,
                   .center = p.center,
                   .radius_m = p.radius_m});
    f64 waited = 0.0;
    if (p.wait) {
        (void)vw.settle(voxels->last_camera, std::clamp(p.timeout_ms, 1.0, 60000.0));
        waited = std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now() - t0).count();
    }
    return voxel_status_with(waited, p.center, false);
}

void EngineRuntime::Impl::bind_voxel_hooks(ai_bridge::McpEngineHooks& hooks) {
    hooks.voxel_status = [this](std::string_view params) { return voxel_status_json(params); };
    hooks.voxel_edit = [this](std::string_view params) { return voxel_edit_json(params); };
}

} // namespace yr::runtime
