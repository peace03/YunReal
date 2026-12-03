// ECR-U08 asynchronous scene model preload: CPU work (file parse, texture decode) on worker
// threads, GPU uploads on the render thread one model per poll, so a loading screen can keep
// presenting frames.
#include "runtime_internal.hpp"

#include "yunreal/core/log.hpp"
#include "yunreal/ecs/components.hpp"

#include <algorithm>
#include <chrono>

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
    im.world.raw().each([&](flecs::entity, const ecs::MeshRenderer& mr) {
        const std::string key = mr.mesh.empty() ? "procedural://uv_sphere" : mr.mesh;
        if (mr.visible && !im.mesh_cache.contains(key) && std::ranges::find(im.preload.keys, key) == im.preload.keys.end()) {
            im.preload.keys.push_back(key);
        }
    });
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
        const std::shared_ptr<PreparedModel> prepared = p.in_flight.front().get();
        p.in_flight.pop_front();
        p.current = prepared_model_key(*prepared);
        if (im.device) {
            if (auto r = im.upload_prepared_model(*prepared); !r) {
                log_warn("Preload upload failed for '" + p.current + "': " + r.error().message);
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
