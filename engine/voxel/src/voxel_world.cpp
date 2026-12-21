// Item 213: VoxelWorld - LOD leaf sets, worker jobs (generate / edit / mesh / collider hook) and
// all-or-nothing commits of leaf-set swaps and edits.
#include "yunreal/voxel/voxel_world.hpp"

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <unordered_set>

namespace yr::voxel {

namespace {

using Clock = std::chrono::steady_clock;

[[nodiscard]] f64 ms_since(Clock::time_point t0) {
    return std::chrono::duration<f64, std::milli>(Clock::now() - t0).count();
}

struct Job {
    ChunkKey key;
    std::shared_ptr<const ChunkData> data; ///< null = generate (and replay `edits`)
    std::vector<VoxelEdit> edits;          ///< overlapping edits to apply, in order
    u32 edits_target = 0;                  ///< edits reflected after the job
    u32 last_edit = 0;                     ///< 1-based index of the newest edit in the job (stats)
    u8 mask = 0;
    bool force_mesh = false;
    u64 mesh_id = 0;
};

struct JobResult {
    ChunkKey key;
    std::shared_ptr<const ChunkData> data;
    u32 edits_target = 0;
    u32 last_edit = 0;
    u8 mask = 0;
    bool meshed = false;
    u64 mesh_id = 0;
    std::shared_ptr<const VoxelMesh> mesh;
    f64 generate_ms = 0.0, edit_ms = 0.0, mesh_ms = 0.0, collider_ms = 0.0;
};

struct Entry {
    std::shared_ptr<const ChunkData> data;
    u32 edits_done = 0;
    bool meshed = false;
    u8 mesh_mask = 0;
    u32 mesh_edits = 0;
    u64 latest_id = 0; ///< 0 = empty mesh
    bool in_flight = false;
    bool in_shown = false;
    bool in_pending = false;
    u8 shown_mask = 0;
    u8 pending_mask = 0;
};

struct EditInfo {
    VoxelEdit edit;
    std::array<f32, 6> bounds{};
    Clock::time_point queued;
    u32 chunks = 0;
    f64 worker_ms = 0.0;
};

} // namespace

void TimingStat::add(f64 ms) {
    last_ms = ms;
    max_ms = std::max(max_ms, ms);
    total_ms += ms;
    ++count;
    if (recent.size() >= 256u) recent.erase(recent.begin());
    recent.push_back(ms);
}

f64 TimingStat::percentile(f64 p) const {
    if (recent.empty()) return 0.0;
    std::vector<f64> v = recent;
    std::ranges::sort(v);
    const usize i = std::min(v.size() - 1u, static_cast<usize>(p * static_cast<f64>(v.size() - 1u) + 0.5));
    return v[i];
}

struct VoxelWorld::Impl {
    VoxelWorldDesc desc;
    VoxelGenerator gen;
    MeshOptions mesh_opt;
    f32 clamp = 4.0f;

    std::unordered_map<ChunkKey, Entry, ChunkKeyHash> entries;
    std::vector<ShownChunk> shown;
    std::vector<ChunkKey> pending; ///< leaf set waiting for its swap (empty = none)
    std::vector<u8> pending_masks;
    std::vector<ReadyMesh> ready;
    std::unordered_map<u64, std::shared_ptr<const VoxelMesh>> meshes;
    std::vector<EditInfo> edits;
    u32 edits_committed = 0;
    u64 next_mesh_id = 1;
    bool selected = false;
    std::array<f32, 3> last_camera{};
    std::array<f32, 6> region{};
    VoxelStats st;

    // Workers.
    std::mutex mutex;
    std::condition_variable cv;
    std::deque<Job> queue;
    std::vector<JobResult> results;
    u32 running = 0;
    bool stop = false;
    std::vector<std::thread> threads;

    explicit Impl(VoxelWorldDesc d)
        : desc(std::move(d)),
          // SDF clamp = one cell of the coarsest LOD: wide enough for its edge interpolation, small
          // enough that an edit's influence box (sphere + clamp) stays near the sphere.
          gen(desc.gen, desc.gen.voxel_size_m *
                            static_cast<f32>(lod_stride(std::clamp(desc.lod.lod_count, 1u, kMaxLods) - 1u))),
          mesh_opt{.voxel_size_m = desc.gen.voxel_size_m, .transition_width = desc.transition_width} {
        desc.lod.voxel_size_m = desc.gen.voxel_size_m;
        clamp = gen.clamp_m();
        const u32 n = std::clamp(desc.workers, 1u, 16u);
        for (u32 i = 0; i < n; ++i) threads.emplace_back([this] { worker(); });
    }

    ~Impl() {
        {
            std::scoped_lock lock(mutex);
            stop = true;
            queue.clear();
        }
        cv.notify_all();
        for (auto& t : threads) t.join();
    }

    void worker() {
        for (;;) {
            Job job;
            {
                std::unique_lock lock(mutex);
                cv.wait(lock, [this] { return stop || !queue.empty(); });
                if (stop) return;
                job = std::move(queue.front());
                queue.pop_front();
                ++running;
            }
            JobResult r = run(job);
            {
                std::scoped_lock lock(mutex);
                --running;
                results.push_back(std::move(r));
            }
        }
    }

    JobResult run(const Job& job) const {
        JobResult r{.key = job.key, .edits_target = job.edits_target, .last_edit = job.last_edit, .mask = job.mask,
                    .mesh_id = job.mesh_id};
        bool remesh = job.force_mesh;
        if (job.data == nullptr) {
            const auto t0 = Clock::now();
            auto data = std::make_shared<ChunkData>();
            gen.fill(job.key, *data);
            for (const VoxelEdit& e : job.edits) apply_edit(*data, job.key, e, desc.gen.voxel_size_m, clamp);
            r.data = std::move(data);
            r.generate_ms = ms_since(t0);
            remesh = true;
        } else if (!job.edits.empty()) {
            const auto t0 = Clock::now();
            auto data = std::make_shared<ChunkData>(*job.data);
            bool relevant = false;
            for (const VoxelEdit& e : job.edits) relevant |= apply_edit(*data, job.key, e, desc.gen.voxel_size_m, clamp);
            r.data = std::move(data);
            r.edit_ms = ms_since(t0);
            remesh |= relevant;
        } else {
            r.data = job.data;
        }
        if (remesh) {
            const auto t0 = Clock::now();
            auto mesh = std::make_shared<VoxelMesh>(mesh_chunk(*r.data, job.key, job.mask, mesh_opt));
            r.mesh_ms = ms_since(t0);
            if (job.key.lod == 0u && desc.on_lod0_mesh && !mesh->indices.empty()) {
                r.collider_ms = desc.on_lod0_mesh(job.mesh_id, *mesh);
            }
            r.mesh = std::move(mesh);
            r.meshed = true;
        }
        return r;
    }

    [[nodiscard]] u8 want_mask(const Entry& e) const { return e.in_pending ? e.pending_mask : e.shown_mask; }

    [[nodiscard]] static bool mesh_current(const Entry& e, u8 mask) {
        return e.data != nullptr && e.meshed && e.mesh_mask == mask && e.mesh_edits == e.edits_done;
    }

    [[nodiscard]] bool ready_for(const Entry& e, u8 mask) const {
        return !e.in_flight && e.edits_done == edits.size() && mesh_current(e, mask);
    }

    void erase_if_unused(const ChunkKey& key) {
        const auto it = entries.find(key);
        if (it != entries.end() && !it->second.in_shown && !it->second.in_pending && !it->second.in_flight) {
            entries.erase(it);
        }
    }

    void collect_results() {
        std::vector<JobResult> done;
        {
            std::scoped_lock lock(mutex);
            done.swap(results);
        }
        for (JobResult& r : done) {
            if (r.generate_ms > 0.0) st.generate_ms.add(r.generate_ms);
            if (r.edit_ms > 0.0) st.edit_ms.add(r.edit_ms);
            if (r.meshed) st.mesh_ms.add(r.mesh_ms);
            if (r.collider_ms > 0.0) st.collider_ms.add(r.collider_ms);
            if (r.last_edit > 0u && r.edit_ms > 0.0) {
                const f64 chunk_ms = r.edit_ms + r.mesh_ms + r.collider_ms;
                st.edit_chunk_ms.add(chunk_ms);
                EditInfo& info = edits[r.last_edit - 1u];
                info.worker_ms += chunk_ms;
                if (r.meshed) ++info.chunks;
            }
            const auto it = entries.find(r.key);
            if (it == entries.end()) continue;
            Entry& e = it->second;
            e.in_flight = false;
            e.data = std::move(r.data);
            const bool mesh_was_current = e.meshed && e.mesh_edits == e.edits_done;
            e.edits_done = r.edits_target;
            if (r.meshed) {
                e.meshed = true;
                e.mesh_mask = r.mask;
                e.mesh_edits = r.edits_target;
                const bool empty = r.mesh == nullptr || r.mesh->indices.empty();
                e.latest_id = empty ? 0u : r.mesh_id;
                if (!empty) {
                    meshes[r.mesh_id] = r.mesh;
                    ready.push_back({.mesh_id = r.mesh_id, .key = r.key, .mask = r.mask, .mesh = r.mesh});
                }
            } else if (mesh_was_current) {
                e.mesh_edits = r.edits_target; // edits did not touch the surface: the mesh still holds
            }
            erase_if_unused(r.key);
        }
    }

    void select(const std::array<f32, 3>& camera) {
        const f32 dx = camera[0] - last_camera[0], dy = camera[1] - last_camera[1], dz = camera[2] - last_camera[2];
        if (selected && dx * dx + dy * dy + dz * dz < 1.0f) return;
        selected = true;
        last_camera = camera;
        LeafSet set = select_leaves(desc.lod, camera);
        region = set.region;
        st.balance_splits += set.balance_splits;
        // Compare against the target set (pending, else shown).
        bool same = true;
        if (!pending.empty()) {
            same = pending == set.leaves && pending_masks == set.masks;
        } else {
            same = shown_keys_equal(set);
        }
        if (same) return;
        for (const ChunkKey& k : pending) {
            if (auto it = entries.find(k); it != entries.end()) it->second.in_pending = false;
        }
        const std::vector<ChunkKey> old = std::move(pending);
        pending = std::move(set.leaves);
        pending_masks = std::move(set.masks);
        for (usize i = 0; i < pending.size(); ++i) {
            Entry& e = entries[pending[i]];
            e.in_pending = true;
            e.pending_mask = pending_masks[i];
        }
        for (const ChunkKey& k : old) erase_if_unused(k);
    }

    [[nodiscard]] bool shown_keys_equal(const LeafSet& set) const {
        // The shown list holds non-empty chunks only: compare through the entries instead.
        usize count = 0;
        for (const auto& [key, e] : entries) count += e.in_shown ? 1u : 0u;
        if (count != set.leaves.size()) return false;
        for (usize i = 0; i < set.leaves.size(); ++i) {
            const auto it = entries.find(set.leaves[i]);
            if (it == entries.end() || !it->second.in_shown || it->second.shown_mask != set.masks[i]) return false;
        }
        return true;
    }

    void enqueue(Job job, bool front) {
        std::scoped_lock lock(mutex);
        if (front) queue.push_front(std::move(job));
        else queue.push_back(std::move(job));
    }

    void schedule() {
        bool any = false;
        const u32 n_edits = static_cast<u32>(edits.size());
        // Edits first (front of the queue), then new and re-masked chunks in pending order.
        std::vector<std::pair<ChunkKey, Entry*>> wanted;
        wanted.reserve(entries.size());
        for (const ChunkKey& k : pending) wanted.emplace_back(k, &entries[k]);
        for (auto& [k, e] : entries) {
            if (e.in_shown && !e.in_pending) wanted.emplace_back(k, &e);
        }
        for (auto& [key, ep] : wanted) {
            Entry& e = *ep;
            if (e.in_flight) continue;
            const u8 mask = want_mask(e);
            if (e.data == nullptr) {
                Job job{.key = key, .edits_target = n_edits, .mask = mask, .force_mesh = true, .mesh_id = next_mesh_id++};
                const auto cb = chunk_sample_bounds(key, desc.gen.voxel_size_m);
                for (const EditInfo& info : edits) {
                    if (boxes_overlap(cb, info.bounds)) job.edits.push_back(info.edit);
                }
                e.in_flight = true;
                enqueue(std::move(job), false);
                any = true;
                continue;
            }
            Job job{.key = key, .data = e.data, .edits_target = n_edits, .mask = mask, .mesh_id = 0};
            if (e.edits_done < n_edits) {
                const auto cb = chunk_sample_bounds(key, desc.gen.voxel_size_m);
                for (u32 i = e.edits_done; i < n_edits; ++i) {
                    if (boxes_overlap(cb, edits[i].bounds)) {
                        job.edits.push_back(edits[i].edit);
                        job.last_edit = i + 1u;
                    }
                }
                if (job.edits.empty()) {
                    const bool current = e.meshed && e.mesh_edits == e.edits_done;
                    e.edits_done = n_edits;
                    if (current) e.mesh_edits = n_edits;
                }
            }
            const bool needs_mesh = !mesh_current(e, mask) && job.edits.empty();
            if (job.edits.empty() && !needs_mesh) continue;
            job.force_mesh = !(e.meshed && e.mesh_mask == mask && e.mesh_edits == e.edits_done);
            job.mesh_id = next_mesh_id++;
            e.in_flight = true;
            const bool front = !job.edits.empty();
            enqueue(std::move(job), front);
            any = true;
        }
        if (any) cv.notify_all();
    }

    void commit(bool allow_set_swap) {
        // Leaf-set swap once every pending chunk is meshed with its final mask and every edit.
        if (!pending.empty() && allow_set_swap) {
            bool all = true;
            for (usize i = 0; i < pending.size() && all; ++i) {
                const auto it = entries.find(pending[i]);
                all = it != entries.end() && ready_for(it->second, pending_masks[i]);
            }
            if (all) {
                std::vector<ChunkKey> old_shown;
                for (auto& [k, e] : entries) {
                    if (e.in_shown) old_shown.push_back(k);
                    e.in_shown = false;
                }
                for (usize i = 0; i < pending.size(); ++i) {
                    Entry& e = entries[pending[i]];
                    e.in_shown = true;
                    e.in_pending = false;
                    e.shown_mask = pending_masks[i];
                }
                pending.clear();
                pending_masks.clear();
                for (const ChunkKey& k : old_shown) erase_if_unused(k);
                rebuild_shown();
                ++st.set_swaps;
                finish_edits();
                return;
            }
        }
        // Edits: every shown chunk current for its shown mask -> show the new meshes together.
        if (edits_committed < edits.size()) {
            for (const auto& [k, e] : entries) {
                if (e.in_shown && !ready_for(e, e.shown_mask)) return;
            }
            rebuild_shown();
            finish_edits();
        }
    }

    void finish_edits() {
        bool all_current = true;
        for (const auto& [k, e] : entries) {
            if (e.in_shown && !ready_for(e, e.shown_mask)) all_current = false;
        }
        if (!all_current) return;
        for (u32 i = edits_committed; i < edits.size(); ++i) {
            st.edit_total_ms.add(ms_since(edits[i].queued));
            st.last_edit_chunks = edits[i].chunks;
            st.last_edit_worker_ms = edits[i].worker_ms;
        }
        edits_committed = static_cast<u32>(edits.size());
    }

    void rebuild_shown() {
        shown.clear();
        for (const auto& [k, e] : entries) {
            if (e.in_shown && e.latest_id != 0u) shown.push_back({.key = k, .mesh_id = e.latest_id, .mask = e.shown_mask});
        }
        std::ranges::sort(shown, [](const ShownChunk& a, const ShownChunk& b) { return a.mesh_id < b.mesh_id; });
        prune_meshes();
    }

    void prune_meshes() {
        std::unordered_set<u64> live;
        for (const ShownChunk& s : shown) live.insert(s.mesh_id);
        for (const auto& [k, e] : entries) live.insert(e.latest_id);
        std::erase_if(meshes, [&](const auto& kv) { return !live.contains(kv.first); });
    }
};

VoxelWorld::VoxelWorld(VoxelWorldDesc desc) : impl_(std::make_unique<Impl>(std::move(desc))) {}
VoxelWorld::~VoxelWorld() = default;

void VoxelWorld::update(const std::array<f32, 3>& camera, bool allow_set_swap) {
    const auto t0 = Clock::now();
    Impl& m = *impl_;
    m.collect_results();
    m.select(camera);
    m.schedule();
    m.commit(allow_set_swap);
    m.st.update_ms.add(ms_since(t0));
}

std::vector<ReadyMesh> VoxelWorld::take_ready() {
    std::vector<ReadyMesh> out;
    out.swap(impl_->ready);
    return out;
}

const std::vector<ShownChunk>& VoxelWorld::shown() const noexcept { return impl_->shown; }

std::vector<u64> VoxelWorld::live_mesh_ids() const {
    std::vector<u64> ids;
    ids.reserve(impl_->meshes.size());
    for (const auto& [id, m] : impl_->meshes) ids.push_back(id);
    std::ranges::sort(ids);
    return ids;
}

std::shared_ptr<const VoxelMesh> VoxelWorld::mesh(u64 mesh_id) const {
    const auto it = impl_->meshes.find(mesh_id);
    return it == impl_->meshes.end() ? nullptr : it->second;
}

u32 VoxelWorld::edit(const VoxelEdit& e) {
    impl_->edits.push_back({.edit = e, .bounds = edit_bounds(e, impl_->clamp), .queued = Clock::now()});
    return static_cast<u32>(impl_->edits.size());
}

bool VoxelWorld::busy() const {
    const Impl& m = *impl_;
    if (!m.pending.empty() || m.edits_committed < m.edits.size()) return true;
    for (const auto& [k, e] : m.entries) {
        if (e.in_flight) return true;
    }
    std::scoped_lock lock(impl_->mutex);
    return !m.queue.empty() || m.running > 0u || !m.results.empty();
}

bool VoxelWorld::settle(const std::array<f32, 3>& camera, f64 timeout_ms) {
    const auto t0 = Clock::now();
    update(camera);
    while (busy()) {
        if (ms_since(t0) > timeout_ms) return false;
        std::this_thread::sleep_for(std::chrono::microseconds(500));
        update(camera);
    }
    return true;
}

void VoxelWorld::reset_timings() {
    VoxelStats& s = impl_->st;
    for (TimingStat* t : {&s.generate_ms, &s.edit_ms, &s.mesh_ms, &s.collider_ms, &s.edit_chunk_ms, &s.edit_total_ms,
                          &s.update_ms}) {
        *t = {};
    }
}

VoxelStats VoxelWorld::stats() const {
    const Impl& m = *impl_;
    VoxelStats s = m.st;
    s.shown_chunks = static_cast<u32>(m.shown.size());
    s.shown_per_lod = {};
    for (const ShownChunk& c : m.shown) {
        if (c.key.lod < kMaxLods) ++s.shown_per_lod[c.key.lod];
        if (const auto it = m.meshes.find(c.mesh_id); it != m.meshes.end()) {
            s.triangles += it->second->indices.size() / 3u;
            s.vertices += it->second->vertices.size();
            s.mesh_bytes += it->second->vertices.size() * sizeof(VoxelVertex) + it->second->indices.size() * sizeof(u32);
        }
    }
    s.entries = static_cast<u32>(m.entries.size());
    s.pending_chunks = static_cast<u32>(m.pending.size());
    for (const auto& [k, e] : m.entries) {
        if (e.data) s.sample_bytes += e.data->values.size() * sizeof(f32);
    }
    {
        std::scoped_lock lock(impl_->mutex);
        s.jobs_queued = static_cast<u32>(m.queue.size());
        s.jobs_running = m.running;
    }
    s.edits = static_cast<u32>(m.edits.size());
    s.edits_committed = m.edits_committed;
    s.region = m.region;
    return s;
}

const VoxelWorldDesc& VoxelWorld::desc() const noexcept { return impl_->desc; }
f32 VoxelWorld::clamp_m() const noexcept { return impl_->clamp; }
const std::array<f32, 6>& VoxelWorld::region() const noexcept { return impl_->region; }

} // namespace yr::voxel
