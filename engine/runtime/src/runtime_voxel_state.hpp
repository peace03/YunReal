// Item 213 (Phase E3): VoxelVolume runtime state shared by runtime_voxel*.cpp.
#pragma once

#include "runtime_internal.hpp"

#include "yunreal/voxel/voxel_world.hpp"

#include <atomic>
#include <deque>
#include <map>
#include <memory>
#include <optional>
#include <mutex>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace yr::runtime {

namespace voxel_detail {

/// Main-thread voxel work of one frame, by step (voxel.status worst_frame).
struct MainBreakdown {
    f64 total_ms = 0.0;
    f64 setup_ms = 0.0; ///< state / material + VoxelWorld::update
    f64 upload_ms = 0.0;
    f64 prune_ms = 0.0; ///< stats + freeing unreferenced meshes
    f64 body_ms = 0.0;
    f64 draws_ms = 0.0;
};

} // namespace voxel_detail

struct EngineRuntime::Impl::VoxelRuntime {
    rhi::IRhiDevice* device = nullptr;
    u64 entity = 0;
    std::string signature;  ///< generation inputs (a change rebuilds the volume; edits are runtime only)
    std::string shape_prefix; ///< physics mesh keys "<prefix><mesh id>"
    std::unique_ptr<voxel::VoxelWorld> world;
    bool colliders = false; ///< the worker hook cooks LOD0 shapes (physics was up at creation)

    /// First-fit range allocator with coalescing (offsets / sizes in elements).
    class RangeAllocator {
    public:
        explicit RangeAllocator(u64 size) { free_[0] = size; }
        [[nodiscard]] std::optional<u64> alloc(u64 n) {
            for (auto it = free_.begin(); it != free_.end(); ++it) {
                if (it->second < n) continue;
                const u64 off = it->first, rest = it->second - n;
                free_.erase(it);
                if (rest > 0u) free_[off + n] = rest;
                return off;
            }
            return std::nullopt;
        }
        void release(u64 off, u64 n) {
            auto it = free_.emplace(off, n).first;
            if (auto next = std::next(it); next != free_.end() && it->first + it->second == next->first) {
                it->second += next->second;
                free_.erase(next);
            }
            if (it != free_.begin()) {
                if (auto prev = std::prev(it); prev->first + prev->second == it->first) {
                    prev->second += it->second;
                    free_.erase(it);
                }
            }
        }

    private:
        std::map<u64, u64> free_; ///< offset -> size
    };
    /// Chunk meshes live in shared pages (one vertex + one index buffer each): an upload is two
    /// buffer writes, never a buffer creation. Indices are rebased to the page's vertex range.
    static constexpr u64 kPageVertices = 1u << 18u; ///< 12 MiB
    static constexpr u64 kPageIndices = 3u << 19u;  ///< 6 MiB
    struct Page {
        rhi::BufferHandle vb, ib;
        RangeAllocator vertices{kPageVertices};
        RangeAllocator indices{kPageIndices};
    };
    std::vector<std::unique_ptr<Page>> pages;
    struct Gpu {
        u32 page = 0;
        u64 vertex_offset = 0, vertex_count = 0;
        u64 index_offset = 0, index_count = 0;
        std::array<f32, 6> bounds{};
    };
    std::unordered_map<u64, Gpu> gpu; ///< mesh id -> page ranges
    std::deque<voxel::ReadyMesh> upload_queue; ///< finished meshes not uploaded yet
    static constexpr f64 kUploadBudgetMs = 0.25; ///< per frame, beyond the meshes shown chunks need
    struct Retired {
        Gpu range;
        u64 frame = 0;
    };
    std::vector<Retired> retired; ///< ranges freed kRetireFrames after their last draw
    static constexpr u64 kRetireFrames = 4;

    /// LOD0 mesh ids whose shape the worker hook cooked (guarded: written by workers).
    std::mutex cooked_mutex;
    std::unordered_set<u64> cooked;
    std::atomic<u64> collider_triangles_in{0};  ///< render triangles handed to the hook
    std::atomic<u64> collider_triangles_out{0}; ///< after collider simplification
#ifdef YR_RUNTIME_HAS_PHASE3
    std::unordered_map<u64, physics::BodyHandle> bodies; ///< shown LOD0 mesh id -> static body
#endif

    render::PbrMaterialData material{};
    std::string material_key;
    u64 frame = 0;
    std::array<f32, 3> last_camera{}; ///< camera of the last update (voxel.edit wait settles around it)
    u32 last_commits = 0; ///< set swaps + committed edits at the last GPU prune

    // Main-thread cost (the PLAN's "main stall"): update + uploads + body swaps per frame.
    voxel::TimingStat main_ms;
    voxel::TimingStat upload_ms;
    voxel::TimingStat body_ms; ///< frames that swapped colliders
    u64 upload_bytes = 0;
    u64 gpu_bytes = 0;
    u32 drawn = 0;
    u32 body_count = 0;
    u32 body_failures = 0;
    u32 hitches = 0; ///< frames whose main-thread voxel work exceeded 0.5 ms
    voxel_detail::MainBreakdown worst; ///< slowest frame since the last timing reset
    std::string error;

    [[nodiscard]] static u64 range_bytes(const Gpu& g) noexcept {
        return g.vertex_count * sizeof(voxel::VoxelVertex) + g.index_count * sizeof(u32);
    }
    void retire(const Gpu& g) {
        retired.push_back({.range = g, .frame = frame});
        gpu_bytes -= std::min(gpu_bytes, range_bytes(g));
    }
    void flush_retired(bool all) {
        std::erase_if(retired, [&](const Retired& r) {
            if (!all && frame < r.frame + kRetireFrames) return false;
            Page& p = *pages[r.range.page];
            p.vertices.release(r.range.vertex_offset, r.range.vertex_count);
            p.indices.release(r.range.index_offset, r.range.index_count);
            return true;
        });
    }
    /// Uploads a chunk mesh into the first page with room (a new page when none has).
    [[nodiscard]] Result<Gpu> upload(const voxel::VoxelMesh& m);
    ~VoxelRuntime() {
        world.reset(); // joins the workers before anything they touch goes away
        if (!device) return;
        device->wait_idle();
        for (auto& p : pages) {
            for (auto* b : {&p->vb, &p->ib}) {
                if (b->is_valid()) device->destroy_buffer(*b);
            }
        }
    }
};

} // namespace yr::runtime
