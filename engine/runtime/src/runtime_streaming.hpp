#pragma once
// ECR-G09 World Partition streaming. A WorldPartition entity splits the world into square XZ
// cells stored as `cell_<x>_<z>.yun.cell.json` (SceneDocument format) in `cells_dir`.
//
// Cell life cycle: Unloaded -> Loading (JobSystem worker: file read, parse, id prefixing,
// component filtering, glTF load + texture decode, physics shape cooking; no ECS / RHI access)
// -> Ready -> Committing (main thread under WorldPartition::commit_budget_ms: model uploads first,
// one texture per unit and then the buffers, then entity batches, so entities only appear once
// their GPU data is resident) -> Active ->
// Unloading (entities destroyed, model refs released, GPU buffers destroyed destroy_delay_frames
// later once their last submission completed) -> Unloaded.
//
// HLOD (`hlod.manifest.json`): one proxy entity per manifest cell, visible while the cell is
// within hlod_radius_m and not Active. A cell turning Active hides its proxy in the same update,
// and an unloading cell shows it in the same update: never a frame with neither.
#include "runtime_internal.hpp"

#include "yunreal/core/jobs.hpp"

#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace yr::runtime::streaming {

using CellCoord = std::pair<i32, i32>;

enum class CellState : u8 { Unloaded, Loading, Ready, Committing, Active };

/// What a worker needs to load one cell (copied: workers never read runtime state).
struct CellLoadRequest {
    CellCoord coord{};
    u64 generation = 0;
    std::filesystem::path file;
    std::filesystem::path scene_dir;
    std::unordered_set<std::string> resident_models;   ///< mesh_cache keys at launch
    std::unordered_set<std::string> resident_textures; ///< texture_cache keys at launch
    bool prepare_gpu = false;                          ///< decode models (a GPU device exists)
#ifdef YR_RUNTIME_HAS_PHASE3
    physics::PhysicsWorld* physics = nullptr; ///< cooks mesh/convex shapes (thread-safe API)
#endif
};

/// Worker output of one cell.
struct CellPayload {
    CellCoord coord{};
    u64 generation = 0;
    bool ok = false;
    std::string error; ///< why the cell failed (missing / corrupt file)
    ecs::SceneDocument doc;  ///< ids prefixed `c<x>_<z>__`, disallowed components stripped
    std::vector<std::string> stripped; ///< "Entity: Component" removed by the filter
    std::vector<std::string> model_keys; ///< unique MeshRenderer keys of the cell
    std::vector<std::shared_ptr<PreparedModel>> models; ///< prepared at launch (not resident)
    std::vector<std::vector<usize>> batches; ///< entity indices per commit batch (whole families)
};

/// Reads and prepares one cell; never throws (failures land in `error`).
[[nodiscard]] std::shared_ptr<CellPayload> load_cell(const CellLoadRequest& request);

/// `c<x>_<z>__`: the id prefix of a cell's entities.
[[nodiscard]] std::string cell_prefix(CellCoord coord);

struct Cell {
    CellState state = CellState::Unloaded;
    std::shared_ptr<CellPayload> payload;
    usize next_model = 0;
    usize next_batch = 0;
    bool refs_taken = false;
    /// Keys this cell holds a reference on: while Loading / Ready, the models committing / active cells
    /// referenced at launch (the worker skipped them); from Committing on, the cell's own models.
    std::vector<std::string> model_refs;
    std::vector<std::string> staged; ///< texture keys uploaded for the model being committed
    std::vector<flecs::entity_t> entities;
    bool failed = false; ///< missing / corrupt: warned once, never retried
};

struct PendingDestroy {
    u64 frame = 0;      ///< destroyable from this streamer update on...
    u64 submission = 0; ///< ...once this GPU submission completed
    std::vector<rhi::BufferHandle> buffers;
    std::vector<rhi::TextureHandle> textures;
};

struct HlodProxy {
    std::string mesh;
    flecs::entity_t entity = 0;
    std::shared_ptr<PreparedModel> prepared; ///< until uploaded
    std::vector<std::string> staged;         ///< its textures already uploaded
    bool visible = false;
};

/// Worker results handed to the main thread.
struct DoneQueue {
    std::mutex mutex;
    std::vector<std::shared_ptr<CellPayload>> cells;
    std::vector<std::shared_ptr<PreparedModel>> hlod_models;
};

struct StreamingState {
    // Configuration of the current partition (reset when it changes).
    flecs::entity_t partition = 0;
    ecs::WorldPartition cfg{};
    std::array<f32, 3> origin{0.0f, 0.0f, 0.0f};
    std::filesystem::path cells_dir;
    std::filesystem::path scene_dir;
    bool configured = false;
    bool manifest_bounds = false; ///< the manifest lists the world's cells
    std::map<CellCoord, Cell> cells;
    std::map<CellCoord, HlodProxy> hlod;
    u64 generation = 1; ///< bumps on reset: stale worker results are dropped

    std::unordered_map<std::string, u32> model_refs; ///< streamer-uploaded models only
    std::unordered_set<std::string> owned_models;    ///< uploaded by the streamer (evictable)
    std::vector<PendingDestroy> pending;
    u64 update_index = 0;
    /// The commit budget is per rendered frame, shared by its step_simulation substeps and the
    /// render (a per-update budget let N substeps commit N + 1 budgets in one frame). It refills at
    /// the first update after a render, and at every update once more step-only updates ran than
    /// a frame has substeps (a host that steps without rendering: headless, playtest, minimized).
    f64 frame_commit_ms = 0.0;
    u32 frame_commit_units = 0;
    bool frame_open = false;
    u32 steps_since_render = 9; ///< > kMaxStepsPerRenderedFrame (8): never rendered, every update refills

    std::shared_ptr<DoneQueue> done = std::make_shared<DoneQueue>();
    StreamingStats stats{};
    std::unordered_set<std::string> warned;
    /// Declared last: destroyed (workers joined) before the state the workers write into.
    std::unique_ptr<JobSystem> jobs;
};

} // namespace yr::runtime::streaming
