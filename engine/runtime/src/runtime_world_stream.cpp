// Item 236 (Phase G1-c): scene transitions, public API and per-frame update. The render thread never
// waits here: update_world_stream() polls futures and lets world_stream::TransitionTracker decide the
// phase. Loading is in runtime_world_stream_load.cpp, the swap in runtime_world_stream_swap.cpp.
#include "runtime_world_stream_state.hpp"

#include "yunreal/core/log.hpp"
#include "yunreal/core/profile.hpp"
#include "yunreal/ecs/components.hpp"

#include <algorithm>

namespace yr::runtime {

namespace {

using detail::is_ready;
using Clock = std::chrono::steady_clock;
using world_stream::CoverMode;
using world_stream::TransitionPhase;

} // namespace

void EngineRuntime::Impl::WorldStreamRuntimeDeleter::operator()(WorldStreamRuntime* p) const noexcept { delete p; }

EngineRuntime::Impl::WorldStreamRuntime& EngineRuntime::Impl::ensure_world_stream() {
    if (!world_stream) world_stream.reset(new WorldStreamRuntime());
    return *world_stream;
}

std::string EngineRuntime::level_id_of(const std::filesystem::path& scene_path) {
    std::string name = detail::path_to_utf8(scene_path.filename());
    if (const auto dot = name.find('.'); dot != std::string::npos) name.resize(dot);
    const std::string folder = detail::path_to_utf8(scene_path.parent_path().filename());
    return folder.empty() ? name : folder + "/" + name;
}

Result<u64> EngineRuntime::begin_scene_transition(const world_stream::TransitionDesc& desc) {
    if (!impl_ || !impl_->initialized) {
        return make_error(ErrorCode::InvalidArgument, "EngineRuntime must be initialized before begin_scene_transition().");
    }
    Impl& im = *impl_;
    if (!im.device) {
        // The transition advances with rendered frames; without a device there is nothing to hide.
        return make_error(ErrorCode::UnsupportedFeature, "Scene transitions need a GPU device; use load_scene_file().");
    }
    const std::filesystem::path path = detail::path_from_utf8(desc.scene_path);
    std::error_code ec;
    if (!desc.scene_path.empty() && !std::filesystem::is_regular_file(path, ec)) {
        return make_error(ErrorCode::NotFound, "Scene file not found.", desc.scene_path);
    }
    if (desc.cover == CoverMode::Door && !desc.door.empty() &&
        detail::find_scene_entity<ecs::PressureDoor>(im.world, desc.door) == 0) {
        return make_error(ErrorCode::NotFound, "TransitionDesc.door is not a PressureDoor of this scene.", desc.door);
    }
    if (!desc.anchor.empty() && detail::find_scene_entity<ecs::Transform>(im.world, desc.anchor) == 0) {
        return make_error(ErrorCode::NotFound, "TransitionDesc.anchor is not in this scene.", desc.anchor);
    }
    Impl::WorldStreamRuntime& ws = im.ensure_world_stream();
    auto id = ws.tracker.begin(desc, detail::path_to_utf8(im.active_scene_path));
    if (!id) return id;

    im.drop_world_stream_load();
    ws.stats = {.swaps = ws.stats.swaps, .compute_prewarm = ws.stats.compute_prewarm};
    ws.scene_path = path;
    ws.scene_dir = path.has_parent_path() ? path.parent_path() : std::filesystem::current_path(ec);
    ws.last_update = Clock::now();
    LevelPackageRequest req{.scene_path = ws.scene_path, .scene_dir = ws.scene_dir,
                            .scene_json = desc.scene_json, .gpu = im.pbr_initialized,
                       .physics = im.config.enable_physics};
    for (const auto& [key, model] : im.mesh_cache) req.resident_models.emplace(key, model.source_stamp);
    for (const auto& [key, tex] : im.texture_cache) req.resident_textures.insert(key);
    ws.package_job = std::async(std::launch::async, [req = std::move(req)] { return build_level_package(req); });
    if (!ws.prewarm_done && !ws.prewarm_job.valid() && im.config.compute_pipeline_journal) {
        ws.prewarm_job = std::async(std::launch::async, [dev = im.device.get(), cancel = &ws.cancel_prewarm] {
            return dev->prewarm_compute_pipelines(cancel);
        });
    }
    return id;
}

bool EngineRuntime::cancel_scene_transition() {
    if (!impl_ || !impl_->world_stream || !impl_->world_stream->tracker.cancel()) return false;
    impl_->drop_world_stream_load();
    return true;
}

world_stream::TransitionStatus EngineRuntime::scene_transition() const {
    return impl_ ? impl_->scene_transition_status() : world_stream::TransitionStatus{};
}

world_stream::TransitionStatus EngineRuntime::Impl::scene_transition_status() const {
    return world_stream ? world_stream->tracker.status() : world_stream::TransitionStatus{};
}

std::vector<world_stream::TransitionEvent> EngineRuntime::scene_transition_events(u64 after_sequence) const {
    if (!impl_ || !impl_->world_stream) return {};
    return impl_->world_stream->tracker.events_after(after_sequence);
}

world_stream::PersistentWorld& EngineRuntime::persistent_world() { return impl_->ensure_world_stream().persistent; }

WorldStreamStats EngineRuntime::world_stream_stats() const {
    if (!impl_ || !impl_->world_stream) return {};
    WorldStreamStats s = impl_->world_stream->stats;
    s.deferred = impl_->world_stream->graveyard.stats();
    return s;
}

/// Abandons whatever is loading. Models already uploaded go to the deferred queue; textures stay
/// in the shared cache (the live level may have picked them up) until the next swap sweeps them.
void EngineRuntime::Impl::drop_world_stream_load() {
    WorldStreamRuntime& ws = *world_stream;
    if (ws.package_job.valid()) ws.dead_packages.push_back(std::move(ws.package_job));
    for (auto& f : ws.in_flight) ws.dead_units.push_back(std::move(f));
    ws.in_flight.clear();
    for (auto& f : ws.mesh_jobs) f.wait(); // they read staged_models
    ws.mesh_jobs.clear();
    for (auto& f : ws.level_jobs) ws.cpu_frees.push_back(std::move(f));
    ws.level_jobs.clear();
    for (std::shared_ptr<TerrainPrefetch>* t : {&ws.terrain, &terrain_prefetch}) {
        if (*t) {
            for (const auto h : (*t)->owned) ws.graveyard.retire(h, device ? device->last_submission_id() : 0u);
        }
        t->reset();
    }
    ws.foliage.reset();
    foliage_prefetch.reset();
    ws.package.reset();
    ws.uploading.reset();
    ws.launched = ws.decoded = ws.uploaded = 0;
    const u64 now = device ? device->last_submission_id() : 0u;
    for (auto& [key, model] : ws.staged_models) {
        for (const CachedGpuMesh& mesh : model.meshes) {
            ws.graveyard.retire(mesh.vb, now);
            ws.graveyard.retire(mesh.ib, now);
        }
    }
    ws.staged_models.clear();
    ws.swap_step = WorldStreamRuntime::SwapStep::Validate;
    ws.swapped = false;
    ws.rollback_json.clear();
    texture_touch = nullptr;
#ifdef YR_RUNTIME_HAS_PHASE3
    character_prefetch.clear(); // consumed by the first frames of the new level
#endif
}

void EngineRuntime::Impl::supersede_world_stream() {
    if (!world_stream || !world_stream->tracker.status().active) return;
    if (!world_stream->tracker.cancel()) world_stream->tracker.fail("Another scene was loaded.");
    drop_world_stream_load();
}

void EngineRuntime::Impl::release_world_stream() {
    if (!world_stream) return;
    WorldStreamRuntime& ws = *world_stream;
    if (ws.tracker.status().active && !ws.tracker.cancel()) ws.tracker.fail("The runtime shut down.");
    drop_world_stream_load();
    ws.cancel_prewarm = true;
    if (ws.prewarm_job.valid()) ws.prewarm_job.wait();
    ws.prewarm_job = {};
    ws.cancel_prewarm = false;
    ws.prewarm_done = false; // a new device starts with an empty in-memory cache
    ws.dead_packages.clear();
    ws.dead_units.clear();
    ws.cpu_frees.clear();
    if (device) ws.graveyard.flush(*device);
    ws.registry.clear();
}

void EngineRuntime::Impl::update_world_stream() {
    if (!world_stream || !device) return;
    WorldStreamRuntime& ws = *world_stream;
    (void)ws.graveyard.collect(*device);
    std::erase_if(ws.dead_packages, [](const auto& f) { return is_ready(f); });
    std::erase_if(ws.dead_units, [](const auto& f) { return is_ready(f); });
    std::erase_if(ws.cpu_frees, [](const auto& f) { return is_ready(f); });
    if (is_ready(ws.prewarm_job)) {
        if (auto r = ws.prewarm_job.get()) {
            ws.stats.compute_prewarm = *r;
        } else {
            log_warn("Compute pipeline prewarm failed: " + describe(r.error()));
        }
        ws.prewarm_done = true;
    }
#ifdef YR_RUNTIME_HAS_PHASE3
    if (ws.mixer_revision != ws.persistent.revision()) {
        ws.mixer_revision = ws.persistent.revision();
        const auto& mixer = ws.persistent.state().mixer;
        if (const auto it = mixer.find("master"); it != mixer.end() && audio_initialized) {
            audio_engine.set_master_volume(it->second);
        }
    }
#endif
    if (!ws.tracker.status().active) return;
    YR_PROFILE_SCOPE("update_world_stream");

    const auto now = Clock::now();
    const f32 dt = std::chrono::duration<f32>(now - ws.last_update).count();
    ws.last_update = now;
    const TransitionPhase before = ws.tracker.status().phase;
    const world_stream::TransitionDesc& desc = ws.tracker.desc();

    world_stream::TransitionSignals sig;
    if (before == TransitionPhase::Loading) {
        if (is_ready(ws.package_job)) {
            ws.package = ws.package_job.get();
            ws.stats.prepare_ms = ws.package->ms;
            if (!ws.package->ok) {
                ws.tracker.fail(ws.package->error);
                drop_world_stream_load();
                return;
            }
            launch_world_stream_level_jobs();
        }
        launch_world_stream_jobs();
        upload_world_stream_units();
        launch_world_stream_jobs();
        const bool prewarming = ws.prewarm_job.valid();
        if (ws.package) {
            // One extra unit each for the parsed scene, the compute prewarm, the terrain / foliage jobs, the
            // terrain upload and the foliage meshes.
            const bool jobs_done = std::ranges::all_of(ws.level_jobs, is_ready<void>);
            const bool terrain_done = jobs_done && (!ws.terrain || ws.terrain->uploaded || !ws.terrain->cpu || !*ws.terrain->cpu);
            const bool meshes_done = ws.uploaded == ws.package->units.size() && std::ranges::all_of(ws.mesh_jobs, is_ready<void>);
            sig.units_total = static_cast<u32>(2 * ws.package->units.size() + 5);
            sig.units_done = static_cast<u32>(ws.decoded + ws.uploaded + 1 + (prewarming ? 0 : 1) + (jobs_done ? 1 : 0) +
                                              (terrain_done ? 1 : 0) + (meshes_done ? 1 : 0));
            sig.loaded = sig.units_done == sig.units_total;
        }
    }
    if (desc.cover == CoverMode::Door && (before == TransitionPhase::Covering ||
                                          (before == TransitionPhase::Loading && !desc.cover_after_load))) {
        // Repeated until shut: a scene.patch may re-create the door, a script may command it open.
        const u64 id = detail::find_scene_entity<ecs::PressureDoor>(world, desc.door);
        if (id != 0) {
            auto& door = flecs::entity(world.raw(), id).get_mut<ecs::PressureDoor>();
            sig.door_shut = door.state == "locked" && door.open_fraction <= 0.03f;
            door.command = sig.door_shut ? "" : "close";
        }
    }
    sig.swapped = ws.swapped;
    sig.frame_settled = last_stats.pipelines_created == 0 && last_stats.terrain_builds == 0 &&
                        last_stats.foliage_builds == 0 && last_stats.model_uploads == 0;

    const TransitionPhase phase = ws.tracker.update(dt, sig);
    if (phase == TransitionPhase::Swapping) {
        auto swapped = step_world_stream_swap();
        if (!swapped) {
            log_error("Scene transition failed: " + describe(swapped.error()));
            ws.tracker.fail(describe(swapped.error()));
        } else {
            ws.swapped = *swapped;
        }
    }
    if (phase == TransitionPhase::Warming) ++ws.stats.warm_frames;
    if (phase == TransitionPhase::Revealing && before == TransitionPhase::Warming) {
        sweep_level_textures();
        ++ws.stats.swaps;
        if (desc.cover == CoverMode::Door) {
            const std::string& door = desc.arrival_door.empty() ? desc.door : desc.arrival_door;
            if (const u64 id = detail::find_scene_entity<ecs::PressureDoor>(world, door); id != 0) {
                flecs::entity(world.raw(), id).get_mut<ecs::PressureDoor>().command = "open";
            }
        }
    }
    if (!ws.tracker.status().active) drop_world_stream_load();
}

} // namespace yr::runtime
