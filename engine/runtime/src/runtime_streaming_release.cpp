// ECR-G09 World Partition release half: cell unloads, ref-counted model eviction with delayed GPU
// destruction, streamer reset (scene switch / rebuild / shutdown) and the stats snapshot.
#include "runtime_streaming.hpp"

#include <taskflow/taskflow.hpp>

#include <algorithm>

namespace yr::runtime {

namespace {

using streaming::CellState;
using streaming::StreamingState;

constexpr u64 kMotionKeyMul = 0x9E3779B97F4A7C15ull; // runtime_frame.cpp motion key

[[nodiscard]] bool texture_in_use(const std::unordered_map<std::string, CachedGpuModel>& models,
                                  rhi::TextureHandle t) {
    for (const auto& [k, model] : models) {
        for (const auto& mesh : model.meshes) {
            for (const auto& part : mesh.parts) {
                const auto& m = part.material;
                if (m.albedo_tex == t || m.normal_tex == t || m.metallic_roughness_tex == t || m.emissive_tex == t) {
                    return true;
                }
            }
        }
    }
    return false;
}

} // namespace

void EngineRuntime::Impl::forget_motion(flecs::entity e) {
    const u64 eid = static_cast<u64>(e.id());
    usize instances = 1;
    if (const auto* mr = e.try_get<ecs::MeshRenderer>()) {
        const auto it = mesh_cache.find(mr->mesh.empty() ? std::string("procedural://uv_sphere") : mr->mesh);
        instances = it != mesh_cache.end() ? (std::max<usize>)(it->second.instances.size(), 1u) : 1u;
    }
    for (usize i = 0; i < instances; ++i) {
        prev_model_matrices.erase(eid ^ (static_cast<u64>(i) * kMotionKeyMul));
        lod_levels.erase(eid ^ (static_cast<u64>(i) * kMotionKeyMul));
    }
}

void EngineRuntime::Impl::unload_streamed_cell(streaming::Cell& c) {
    StreamingState& s = *streaming;
    const bool was_live = c.state == CellState::Committing || c.state == CellState::Active;
    std::vector<flecs::entity> alive;
    for (const flecs::entity_t id : c.entities) {
        flecs::entity e(world.raw(), id);
        if (e.is_alive()) {
            forget_motion(e);
            alive.push_back(e);
        }
    }
    for (flecs::entity e : alive) {
        if (e.is_alive()) e.destruct(); // children may already be gone with their parent
    }
    release_model_refs(c.model_refs);
    release_staged_textures(c.staged); // a model left half uploaded
    const bool failed = c.failed;
    c = streaming::Cell{};
    c.failed = failed;
    s.stats.cell_unloads += was_live ? 1u : 0u;
}

void EngineRuntime::Impl::release_model_refs(std::vector<std::string>& keys) {
    StreamingState& s = *streaming;
    for (const auto& key : keys) {
        const auto it = s.model_refs.find(key);
        if (it != s.model_refs.end() && --it->second == 0) {
            s.model_refs.erase(it);
            evict_streamed_model(key);
        }
    }
    keys.clear();
}

void EngineRuntime::Impl::evict_streamed_model(const std::string& key) {
    StreamingState& s = *streaming;
    if (!s.owned_models.erase(key)) return; // loaded by the scene itself: never evicted here
    const auto mit = mesh_cache.find(key);
    if (mit == mesh_cache.end()) return;
    streaming::PendingDestroy pd{.frame = s.update_index + s.cfg.destroy_delay_frames,
                                 .submission = device ? device->last_submission_id() : 0u};
    std::vector<rhi::TextureHandle> used;
    for (auto& mesh : mit->second.meshes) {
        if (mesh.vb.is_valid()) pd.buffers.push_back(mesh.vb);
        if (mesh.ib.is_valid()) pd.buffers.push_back(mesh.ib);
        for (const auto& part : mesh.parts) {
            const auto& m = part.material;
            for (const auto t : {m.albedo_tex, m.normal_tex, m.metallic_roughness_tex, m.emissive_tex}) {
                if (t.is_valid()) used.push_back(t);
            }
        }
    }
    mesh_cache.erase(mit);
    for (auto it = texture_cache.begin(); it != texture_cache.end();) {
        if (it->second.is_valid() && std::ranges::find(used, it->second) != used.end() &&
            !texture_in_use(mesh_cache, it->second) && !texture_staged(it->first)) {
            pd.textures.push_back(it->second);
            it = texture_cache.erase(it);
        } else {
            ++it;
        }
    }
    if (!pd.buffers.empty() || !pd.textures.empty()) s.pending.push_back(std::move(pd));
}

bool EngineRuntime::Impl::texture_staged(const std::string& key) const {
    if (!streaming) return false;
    for (const auto& [coord, c] : streaming->cells) {
        if (std::ranges::find(c.staged, key) != c.staged.end()) return true;
    }
    for (const auto& [coord, h] : streaming->hlod) {
        if (std::ranges::find(h.staged, key) != h.staged.end()) return true;
    }
    return false;
}

void EngineRuntime::Impl::release_staged_textures(std::vector<std::string>& keys) {
    StreamingState& s = *streaming;
    streaming::PendingDestroy pd{.frame = s.update_index + s.cfg.destroy_delay_frames,
                                 .submission = device ? device->last_submission_id() : 0u};
    for (const auto& key : keys) {
        const auto it = texture_cache.find(key);
        if (it == texture_cache.end()) continue;
        if (it->second.is_valid() && texture_in_use(mesh_cache, it->second)) continue;
        if (it->second.is_valid()) pd.textures.push_back(it->second);
        texture_cache.erase(it);
    }
    keys.clear();
    if (!pd.textures.empty()) s.pending.push_back(std::move(pd));
}

void EngineRuntime::Impl::reset_streaming(bool immediate) {
    if (!streaming) return;
    StreamingState& s = *streaming;
    if (s.jobs) s.jobs->executor().wait_for_all(); // join: no worker outlives the configuration
    {
        std::scoped_lock lock(s.done->mutex);
        s.done->cells.clear();
        s.done->hlod_models.clear();
    }
    for (auto& [coord, c] : s.cells) unload_streamed_cell(c);
    for (auto& [coord, h] : s.hlod) {
        flecs::entity e(world.raw(), h.entity);
        if (e.is_alive()) {
            forget_motion(e);
            e.destruct();
        }
        release_staged_textures(h.staged);
    }
    for (std::string key : std::vector<std::string>(s.owned_models.begin(), s.owned_models.end())) {
        evict_streamed_model(key); // HLOD meshes (never ref-counted)
    }
    s.cells.clear();
    s.hlod.clear();
    s.model_refs.clear();
    s.configured = false;
    s.partition = 0;
    s.warned.clear();
    ++s.generation;
    const u64 loads = s.stats.cell_loads, unloads = s.stats.cell_unloads, failures = s.stats.load_failures;
    s.stats = StreamingStats{.cell_loads = loads, .cell_unloads = unloads, .load_failures = failures};
    if (immediate && device) {
        device->wait_idle(); // shutdown only
        for (const auto& p : s.pending) {
            for (const auto b : p.buffers) device->destroy_buffer(b);
            for (const auto t : p.textures) device->destroy_texture(t);
        }
        s.pending.clear();
    }
}

StreamingStats EngineRuntime::Impl::collect_streaming_stats() const {
    StreamingStats out = streaming ? streaming->stats : StreamingStats{};
    out.resident_models = static_cast<u32>(mesh_cache.size());
    out.resident_textures = static_cast<u32>(texture_cache.size());
    out.motion_entries = static_cast<u32>(prev_model_matrices.size());
    if (!streaming) return out;
    const StreamingState& s = *streaming;
    out.active = s.configured;
    out.pending_destroys = static_cast<u32>(s.pending.size());
    for (const auto& [coord, c] : s.cells) {
        out.cells_loading += (c.state == CellState::Loading || c.state == CellState::Ready) ? 1u : 0u;
        out.cells_committing += c.state == CellState::Committing ? 1u : 0u;
        if (c.state == CellState::Active) {
            ++out.cells_active;
            out.active_cells.push_back({coord.first, coord.second});
        }
        for (const flecs::entity_t id : c.entities) {
            out.streamed_entities += world.raw().is_alive(id) ? 1u : 0u;
        }
    }
    return out;
}

StreamingStats EngineRuntime::streaming_stats() const {
    return impl_ ? impl_->collect_streaming_stats() : StreamingStats{};
}

} // namespace yr::runtime
