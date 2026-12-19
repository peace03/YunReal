// ECR-U08 asynchronous scene model preload: CPU work (file parse, texture decode) on worker
// threads, GPU uploads on the render thread one model per poll, so a loading screen can keep
// presenting frames.
#include "runtime_internal.hpp"

#include "yunreal/core/log.hpp"
#include "yunreal/ecs/components.hpp"

#include <algorithm>
#include <chrono>
#include <exception>
#include <thread>

namespace yr::runtime {

namespace {

/// Models prepared at once: bounds decoded-texture memory (each decode job is already parallel).
constexpr usize kMaxInFlight = 2u;

} // namespace

void EngineRuntime::begin_preload() {
    if (!impl_) {
        return;
    }
    Impl& im = *impl_;
    im.preload = {}; // joins whatever an earlier preload left in flight
    const auto add = [&](const std::string& key) {
        if (!key.empty() && !im.mesh_cache.contains(key) &&
            std::ranges::find(im.preload.keys, key) == im.preload.keys.end()) {
            im.preload.keys.push_back(key);
        }
    };
    im.world.raw().each([&](flecs::entity, const ecs::MeshRenderer& mr) {
        if (mr.visible) {
            add(mr.mesh.empty() ? "procedural://uv_sphere" : mr.mesh);
        }
    });
    // Phase B2: FoliageField species meshes go through the same model cache (build_foliage ->
    // get_or_upload_model); parsed on the workers here, they no longer stall the first frame.
    im.world.raw().each([&](flecs::entity, const ecs::FoliageField& field) {
        if (!field.visible) {
            return;
        }
        for (const ecs::FoliageSpecies& sp : field.species) {
            add(sp.mesh);
            add(sp.lod1_mesh);
        }
    });
}

Result<u32> EngineRuntime::prewarm_frames(u32 frames) {
    if (!impl_ || !impl_->initialized) {
        return make_error(ErrorCode::InvalidArgument, "EngineRuntime must be initialized before prewarm_frames().");
    }
    Impl& im = *impl_;
    // Models first, on the preload threads (a no-op after a finished loading screen preload).
    begin_preload();
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::minutes(10);
    while (!poll_preload().finished && std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    if (!im.device || !im.pbr_initialized) {
        return u32{0};
    }
    const u64 pso_before = im.device->pipeline_create_counters().created;
    {
        // Rendered like a capture: TAA / exposure history is reset afterwards, so the first visible
        // frame matches a cold start except that every lazy build and pipeline already exists.
        // Effects do not advance and the frame counter (TAA jitter / noise phase) is restored.
        const Impl::CaptureViewScope scope(im, 0, true);
        const u64 frame_index = im.frame_index;
        const bool capturing = im.capture_in_progress;
        im.capture_in_progress = true; // particles_frozen(): VFX / particles keep their state
        Result<void> rendered{};
        for (u32 i = 0; i < frames && rendered; ++i) {
            if (auto r = im.render_frame_internal({}, false); !r) {
                rendered = std::unexpected(r.error());
            }
        }
        im.device->wait_for_submission(im.device->last_submission_id());
        im.capture_in_progress = capturing;
        im.frame_index = frame_index;
        if (!rendered) {
            return std::unexpected(rendered.error());
        }
    }
    const u32 created = static_cast<u32>(im.device->pipeline_create_counters().created - pso_before);
    if (auto saved = im.device->save_pipeline_cache(); !saved) {
        log_warn("Pipeline cache not saved after prewarm: " + describe(saved.error()));
    }
    return created;
}

PreloadProgress EngineRuntime::poll_preload() {
    if (!impl_) {
        return {};
    }
    Impl& im = *impl_;
    auto& p = im.preload;
    auto launch = [&] {
        std::unordered_set<std::string> cached;
        for (const auto& [tex_key, handle] : im.texture_cache) {
            cached.insert(tex_key);
        }
        while (p.in_flight.size() < kMaxInFlight && p.launched < p.keys.size()) {
            p.in_flight.push_back(std::async(std::launch::async, prepare_model, im.active_scene_dir,
                                             p.keys[p.launched++], cached));
        }
    };
    launch();
    p.current.clear();
    if (!p.in_flight.empty() &&
        p.in_flight.front().wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
        // Jobs finish in launch order, so the front job is keys[done].
        p.current = p.keys[p.done];
        std::shared_ptr<PreparedModel> prepared;
        try {
            prepared = p.in_flight.front().get();
        } catch (const std::exception& e) { // a worker exception must not escape the frame loop
            log_warn("Preload failed for '" + p.current + "': " + e.what() + " (loaded on first use instead)");
        } catch (...) {
            log_warn("Preload failed for '" + p.current + "' (loaded on first use instead)");
        }
        p.in_flight.pop_front();
        if (prepared) {
            p.current = prepared_model_key(*prepared);
            if (im.device) {
                if (auto r = im.upload_prepared_model(*prepared); !r) {
                    log_warn("Preload upload failed for '" + p.current + "': " + r.error().message);
                }
            }
        }
        ++p.done;
        launch(); // keep the workers busy while the caller presents a frame
    }
    return {.done = static_cast<u32>(p.done),
            .total = static_cast<u32>(p.keys.size()),
            .current = p.current,
            .finished = p.done == p.keys.size()};
}

void EngineRuntime::set_motion_blur_allowed(bool allowed) noexcept {
    if (impl_) {
        impl_->motion_blur_allowed = allowed;
    }
}

} // namespace yr::runtime
