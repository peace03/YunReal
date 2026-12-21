#pragma once

// Item 213: streamed, editable voxel volume. The main thread calls update() once per frame: it selects
// the LOD leaves around the camera, queues generation / edit / meshing jobs on the worker threads and
// commits finished work. A new leaf set (camera moved across a LOD distance) is shown only once every
// one of its chunks is meshed with its final transition mask, and the chunks an edit touches change
// together, so no frame shows a half-updated seam. Workers own all SDF and mesh work; the main thread
// only moves results.

#include "yunreal/voxel/transvoxel_mesher.hpp"
#include "yunreal/voxel/voxel_lod.hpp"
#include "yunreal/voxel/voxel_sdf.hpp"

#include <functional>
#include <memory>
#include <vector>

namespace yr::voxel {

struct VoxelWorldDesc {
    VoxelGenDesc gen;
    LodSettings lod; ///< lod.voxel_size_m is taken from gen.voxel_size_m
    f32 transition_width = 0.0f;
    u32 workers = 2;
    /// Optional worker-thread hook for every non-empty LOD0 mesh (collider cooking). The returned
    /// milliseconds are reported as collider time.
    std::function<f64(u64 mesh_id, const VoxelMesh& mesh)> on_lod0_mesh;
};

/// A mesh finished since the last take_ready() (upload it; it may be shown in a later frame).
struct ReadyMesh {
    u64 mesh_id = 0;
    ChunkKey key;
    u8 mask = 0;
    std::shared_ptr<const VoxelMesh> mesh;
};

/// A chunk to draw this frame (mesh_id of a ReadyMesh; empty chunks are not listed).
struct ShownChunk {
    ChunkKey key;
    u64 mesh_id = 0;
    u8 mask = 0;
};

struct TimingStat {
    f64 last_ms = 0.0;
    f64 max_ms = 0.0;
    f64 total_ms = 0.0;
    u64 count = 0;
    std::vector<f64> recent; ///< last 256 samples (p50 / p95)
    void add(f64 ms);
    [[nodiscard]] f64 percentile(f64 p) const;
};

struct VoxelStats {
    u32 shown_chunks = 0;
    std::array<u32, kMaxLods> shown_per_lod{};
    u32 entries = 0;        ///< chunks with data (shown, pending or in flight)
    u32 pending_chunks = 0; ///< leaves of a set waiting to be swapped in
    u32 jobs_queued = 0;
    u32 jobs_running = 0;
    u64 triangles = 0;      ///< of the shown chunks
    u64 vertices = 0;
    u64 sample_bytes = 0;
    u64 mesh_bytes = 0;     ///< CPU copies of the shown meshes (= GPU vertex + index bytes)
    u32 set_swaps = 0;
    u32 balance_splits = 0;
    u32 edits = 0;
    u32 edits_committed = 0;
    TimingStat generate_ms;   ///< worker: SDF fill + edit replay of a new chunk
    TimingStat edit_ms;       ///< worker: sphere edit on a resident chunk
    TimingStat mesh_ms;       ///< worker: Transvoxel mesh of one chunk
    TimingStat collider_ms;   ///< worker: on_lod0_mesh
    TimingStat edit_chunk_ms; ///< worker: edit + mesh + collider of one chunk an edit touched
    TimingStat edit_total_ms; ///< wall time from edit() to the commit of every touched chunk
    TimingStat update_ms;     ///< main thread: update()
    u32 last_edit_chunks = 0;  ///< chunks the last committed edit remeshed
    f64 last_edit_worker_ms = 0.0; ///< summed worker ms of those chunks
    std::array<f32, 6> region{};
};

class VoxelWorld {
public:
    explicit VoxelWorld(VoxelWorldDesc desc);
    ~VoxelWorld();
    VoxelWorld(const VoxelWorld&) = delete;
    VoxelWorld& operator=(const VoxelWorld&) = delete;

    /// `allow_set_swap` = false holds a finished leaf set back (edits still commit), e.g. while the
    /// caller has not uploaded the meshes of the previous take_ready() yet.
    void update(const std::array<f32, 3>& camera, bool allow_set_swap = true);
    [[nodiscard]] std::vector<ReadyMesh> take_ready();
    [[nodiscard]] const std::vector<ShownChunk>& shown() const noexcept;
    /// Every mesh id still referenced (shown, or the latest mesh of a live chunk); others can be freed.
    [[nodiscard]] std::vector<u64> live_mesh_ids() const;
    /// Mesh of a live id (nullptr when freed).
    [[nodiscard]] std::shared_ptr<const VoxelMesh> mesh(u64 mesh_id) const;

    /// Queues a sphere edit; returns its 1-based index.
    u32 edit(const VoxelEdit& edit);
    /// true while an edit is not committed or a set swap is pending or jobs are running.
    [[nodiscard]] bool busy() const;
    /// Blocks (calling update(camera) in between) until !busy() or `timeout_ms` passes.
    bool settle(const std::array<f32, 3>& camera, f64 timeout_ms = 30000.0);

    [[nodiscard]] VoxelStats stats() const;
    /// Clears every TimingStat (counters stay), e.g. before a steady-state or edit measurement.
    void reset_timings();
    [[nodiscard]] const VoxelWorldDesc& desc() const noexcept;
    [[nodiscard]] f32 clamp_m() const noexcept;
    [[nodiscard]] const std::array<f32, 6>& region() const noexcept;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace yr::voxel
