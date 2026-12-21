// Item 214 (Phase E4): VfxEffect entities whose recipe is an Effekseer effect (.efkefc / .efk)
// play through render::EffekseerEffects. Without YR_ENABLE_EFFEKSEER they are warned about once
// and skipped. A scene without such an effect creates nothing and adds no pass.

#include "runtime_internal.hpp"

#include "yunreal/asset/material_graph.hpp"
#include "yunreal/core/log.hpp"
#include "yunreal/ecs/components.hpp"
#include "yunreal/ecs/transform_math.hpp"
#include "yunreal/render/material_bake_gpu.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>

#include <glaze/glaze.hpp>

namespace yr::runtime {

#ifdef YR_RUNTIME_HAS_PHASE3

namespace phase_e4_json {

struct EffekseerStatusJson {
    bool available = false;
    bool initialized = false;
    bool failed = false;
    u32 playing = 0;
    u32 instances = 0;
    u32 loaded_effects = 0;
    u32 pipelines = 0;
    u32 prewarm_pipelines = 0;
    u32 draw_calls = 0;
    u32 draw_vertices = 0;
    f64 update_ms = 0.0;
    f64 record_ms = 0.0;
    f64 load_ms = 0.0;
    f64 draw_wait_ms = 0.0;
    f64 draw_sets_ms = 0.0;
    u64 heap_bytes = 0;
    u64 heap_peak_bytes = 0;
    u64 frames = 0;
};

struct MaterialBakeGpuParams {
    std::string graph_path;
    u32 size = 0;
};

struct MaterialBakeGpuJson {
    u32 size = 0;
    f64 compile_ms = 0.0;
    f64 gpu_ms = 0.0;
    f64 gpu_total_ms = 0.0;
    f64 cpu_ms = 0.0;
    u64 source_bytes = 0;
    f64 max_abs_diff = 0.0;   ///< over every channel (linear values)
    f64 mean_abs_diff = 0.0;
    u64 over_1_255 = 0;       ///< channel values differing by more than 1/255
    u64 values = 0;
};

} // namespace phase_e4_json

using namespace phase_e4_json;

bool EngineRuntime::Impl::ensure_effekseer() {
    if (effekseer.initialized()) return true;
    if (effekseer_failed || !config.enable_particles || !device) return false;
    // Item 214: 4 worker threads cut 10-effect p50 by ~3 ms (LOG.md); YR_EFFEKSEER_THREADS overrides (0 = frame thread).
    render::EffekseerEffectsDesc desc{.worker_threads = 4};
    if (const char* t = std::getenv("YR_EFFEKSEER_THREADS"); t != nullptr) {
        desc.worker_threads = static_cast<u32>(std::clamp(std::atoi(t), 0, 16));
    }
    if (auto r = effekseer.initialize(*device, desc); !r) {
        effekseer_failed = true;
        log_warn("Effekseer unavailable, Effekseer VfxEffect skipped: " + describe(r.error()));
        return false;
    }
    return true;
}

void EngineRuntime::Impl::reset_effekseer_for_scene() {
    effekseer_paths.clear();
    effekseer_failed = false;
    effekseer.release_effects();
    bool any = false;
    world.raw().each([&](const ecs::VfxEffect& fx) { any = any || render::is_effekseer_effect_path(fx.recipe); });
    if (!any || !ensure_effekseer()) return;
    world.raw().each([&](const ecs::VfxEffect& fx) {
        if (!render::is_effekseer_effect_path(fx.recipe) || effekseer_paths.contains(fx.recipe)) return;
        const std::filesystem::path path = detail::resolve_scene_asset_path(active_scene_dir, fx.recipe);
        std::string resolved = path.empty() ? std::string{} : detail::path_to_utf8(path);
        if (resolved.empty()) {
            log_warn("Effekseer VfxEffect '" + fx.recipe + "' skipped: file not found.");
        } else if (auto r = effekseer.preload(resolved); !r) {
            log_warn("Effekseer VfxEffect '" + fx.recipe + "' skipped: " + describe(r.error()));
            resolved.clear();
        }
        effekseer_paths.emplace(fx.recipe, std::move(resolved));
    });
    // Effekseer creates its pipelines on first draw: draw every effect once offscreen now instead.
    if (auto r = effekseer.prewarm(*device); !r) log_warn("Effekseer prewarm failed: " + describe(r.error()));
}

Result<void> EngineRuntime::Impl::register_effekseer(render::RenderGraph& graph, const render::PbrCameraData& camera) {
    std::vector<render::EffekseerInstance> instances;
    if (config.enable_particles && !effekseer_failed) {
        world.raw().each([&](flecs::entity e, const ecs::Transform& tr, const ecs::VfxEffect& fx) {
            if (!fx.enabled || !render::is_effekseer_effect_path(fx.recipe)) return;
            auto it = effekseer_paths.find(fx.recipe);
            if (it == effekseer_paths.end()) { // added after activation: resolve once
                const std::filesystem::path path = detail::resolve_scene_asset_path(active_scene_dir, fx.recipe);
                if (path.empty()) log_warn("Effekseer VfxEffect '" + fx.recipe + "' skipped: file not found.");
                it = effekseer_paths.emplace(fx.recipe, path.empty() ? std::string{} : detail::path_to_utf8(path)).first;
            }
            if (it->second.empty()) return;
            const Mat4 m = ecs::world_matrix(e, tr);
            const u64 id = static_cast<u64>(e.id());
            instances.push_back({.path = it->second, .position = {m[3][0], m[3][1], m[3][2]}, .id = id,
                                 .seed = static_cast<i32>((id * 2654435761ull) & 0x7fffffffull) | 1});
        });
    }
    if (instances.empty()) {
        if (effekseer.initialized()) effekseer.release_effects();
        return {};
    }
    if (!ensure_effekseer()) return {};
    auto r = effekseer.register_with_rdg(graph, camera, instances, particles_frozen() ? 0.0f : config.fixed_dt);
    if (!r) return std::unexpected(r.error());
    return {};
}

Result<std::string> EngineRuntime::Impl::effekseer_status_json(std::string_view) {
    const render::EffekseerStats s = effekseer.stats();
    const EffekseerStatusJson out{.available = render::EffekseerEffects::available(),
                                  .initialized = effekseer.initialized(),
                                  .failed = effekseer_failed,
                                  .playing = s.playing,
                                  .instances = s.instances,
                                  .loaded_effects = s.loaded_effects,
                                  .pipelines = s.pipelines,
                                  .prewarm_pipelines = s.prewarm_pipelines,
                                  .draw_calls = s.draw_calls,
                                  .draw_vertices = s.draw_vertices,
                                  .update_ms = s.update_ms,
                                  .record_ms = s.record_ms,
                                  .load_ms = s.load_ms,
                                  .draw_wait_ms = s.draw_wait_ms,
                                  .draw_sets_ms = s.draw_sets_ms,
                                  .heap_bytes = s.heap_bytes,
                                  .heap_peak_bytes = s.heap_peak_bytes,
                                  .frames = s.frames};
    std::string json;
    if (auto ec = glz::write_json(out, json); ec) {
        return make_error(ErrorCode::Unknown, "effekseer status serialization failed");
    }
    return json;
}

Result<std::string> EngineRuntime::Impl::material_bake_gpu_json(std::string_view params) {
    MaterialBakeGpuParams p;
    if (glz::read<glz::opts{.error_on_unknown_keys = false}>(p, params)) {
        return make_error(ErrorCode::InvalidArgument, "material.graph_bake gpu: bad parameters");
    }
    if (!device) return make_error(ErrorCode::UnsupportedFeature, "material.graph_bake gpu needs a GPU device.");
    auto graph = asset::load_material_graph(p.graph_path);
    if (!graph) return std::unexpected(graph.error());
    const u32 size = p.size != 0 ? p.size : graph->size;
    render::MaterialBakeGpuStats st;
    auto gpu = render::bake_material_graph_gpu(*device, *graph, size, &st);
    if (!gpu) return std::unexpected(gpu.error());
    const auto t0 = std::chrono::steady_clock::now();
    auto cpu = asset::bake_material_graph(*graph, size);
    if (!cpu) return std::unexpected(cpu.error());
    MaterialBakeGpuJson out{.size = size, .compile_ms = st.compile_ms, .gpu_ms = st.gpu_ms, .gpu_total_ms = st.total_ms,
                            .cpu_ms = std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now() - t0).count(),
                            .source_bytes = st.source_bytes};
    const std::vector<f32> ref = asset::pack_material_maps(*cpu);
    if (ref.size() != gpu->size()) return make_error(ErrorCode::Unknown, "material GPU bake size mismatch");
    f64 sum = 0.0;
    for (usize i = 0; i < ref.size(); ++i) {
        const f64 d = std::abs(static_cast<f64>(ref[i]) - static_cast<f64>((*gpu)[i]));
        out.max_abs_diff = std::max(out.max_abs_diff, std::isfinite(d) ? d : 1e9);
        sum += std::isfinite(d) ? d : 1e9;
        if (!(d <= 1.0 / 255.0)) ++out.over_1_255;
    }
    out.values = ref.size();
    out.mean_abs_diff = ref.empty() ? 0.0 : sum / static_cast<f64>(ref.size());
    std::string json;
    if (auto ec = glz::write_json(out, json); ec) return make_error(ErrorCode::Unknown, "material bake serialization failed");
    return json;
}

#endif

} // namespace yr::runtime
