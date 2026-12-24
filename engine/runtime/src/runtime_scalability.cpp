// Phase G4-c: hardware tier, quality-preset render scale (dynamic resolution + FSR1 upscale) and the
// RT scene / software ray scene the current hardware and preset call for.
#include "runtime_internal.hpp"
#include "yunreal/core/log.hpp"

#include <algorithm>
#include <cmath>
#include <format>

namespace yr::runtime {

namespace {

struct PresetScale {
    f32 nominal;
    f32 min;
    f32 max;
};

/// High / Ultra render at the output size; Low / Medium trade pixels for time.
[[nodiscard]] constexpr PresetScale preset_scale(QualityPreset preset) noexcept {
    switch (preset) {
    case QualityPreset::Low: return {.nominal = 0.67f, .min = 0.5f, .max = 0.77f};
    case QualityPreset::Medium: return {.nominal = 0.85f, .min = 0.67f, .max = 1.0f};
    default: return {.nominal = 1.0f, .min = 0.5f, .max = 1.0f};
    }
}

constexpr f32 kDefaultTargetMs = 15.0f; // the 1080p budget of the perf gate

} // namespace

f32 EngineRuntime::Impl::next_render_scale() {
    if (!render_scaling_allowed || full_resolution_capture) return 1.0f;
    const PresetScale preset = preset_scale(quality_preset);
    const bool explicit_scale = config.render_scale > 0.0f && std::isfinite(config.render_scale);
    const f32 nominal = explicit_scale ? std::clamp(config.render_scale, 0.5f, 1.0f) : preset.nominal;
    // Automatic: windowed play on Low / Medium only. Headless output must not depend on GPU timing.
    const bool automatic = config.dynamic_resolution_ms == 0.0f && !config.headless && !explicit_scale &&
                           (quality_preset == QualityPreset::Low || quality_preset == QualityPreset::Medium);
    if (!automatic && !(config.dynamic_resolution_ms > 0.0f)) {
        dynamic_resolution_active = false;
        return nominal;
    }
    const render::DynamicResolutionDesc desc{
        .target_ms = config.dynamic_resolution_ms > 0.0f ? config.dynamic_resolution_ms : kDefaultTargetMs,
        .min_scale = preset.min,
        .max_scale = preset.max};
    if (!dynamic_resolution_active || !(desc == dynamic_resolution.desc())) {
        dynamic_resolution.configure(desc, nominal);
        dynamic_resolution_active = true;
        return dynamic_resolution.scale();
    }
    return capture_in_progress ? dynamic_resolution.scale() : dynamic_resolution.update(last_stats.gpu_ms);
}

Result<void> EngineRuntime::Impl::begin_frame_scaling() {
    const f32 scale = next_render_scale();
    render_width = render::scaled_extent(config.width, scale);
    render_height = render::scaled_extent(config.height, scale);
    const bool scaled = render_width != config.width || render_height != config.height;
    if (!config.headless && !capture_in_progress && (render_width != logged_render_width || quality_preset != logged_quality)) {
        logged_render_width = render_width;
        logged_quality = quality_preset;
        log_info(std::format("Render resolution {}x{} -> {}x{} ({} preset, last GPU frame {:.1f} ms)", render_width, render_height,
                             config.width, config.height, to_string(quality_preset), last_stats.gpu_ms));
    }
    if (scaled || upscaled_frame) {
        // No-op while the size stays; a change carries the TAA history over.
        if (auto r = postfx_pipeline.resize(*device, render_width, render_height, true); !r) return r;
    }
    if (!scaled) upscaled_frame = false;
    return {};
}

Result<void> EngineRuntime::Impl::upscale_frame() {
    if (render_width == config.width && render_height == config.height) return {};
    if (auto r = upscaler.initialize(*device); !r) return r;
    auto cmd = device->create_command_list();
    if (!cmd) return std::unexpected(cmd.error());
    (*cmd)->begin();
    if (auto r = upscaler.record(*device, **cmd, render_graph.get_texture("final_ldr"), render_width, render_height,
                                 config.width, config.height);
        !r) {
        return r;
    }
    (*cmd)->end();
    if (auto r = device->submit_async(**cmd); !r) return r;
    upscaled_frame = true;
    return {};
}

#ifdef YR_RUNTIME_HAS_PHASE3
void EngineRuntime::Impl::update_rt_scene(ecs::PostProcessVolume& volume) {
    if (!device) return;
    const bool has_rt = device->capabilities().ray_query_supported;
    const bool full = config.enable_rt_gi && has_rt && quality_preset != QualityPreset::Low;
    if (config.enable_rt_gi && !full) {
        volume.probe_gi_enabled = true; // --rt-gi without RT units, or on Low: probe GI + raster instead
    }
    rt_lighting_wanted = !rt_lighting_failed &&
                         (volume.probe_gi_enabled || (volume.many_lights_enabled && has_rt));
    if (volume.many_lights_enabled && !has_rt && !warned_no_many_lights) {
        warned_no_many_lights = true;
        log_warn("PostProcessVolume.many_lights_enabled needs ray query: point lights use the unshadowed deferred "
                 "loop (256 lights at most).");
    }
    bool wants = rt_lighting_wanted;
    world.raw().each([&](const ecs::WaterSurface& w) { wants = wants || (w.visible && w.reflection_mode == "rt"); });
    RtSceneMode mode = RtSceneMode::Off;
    if (has_rt) {
        if (full) {
            mode = config.rt_gi_half_res || quality_preset == QualityPreset::Medium ? RtSceneMode::FullHalfRes : RtSceneMode::Full;
        } else if (wants) {
            mode = RtSceneMode::AccelOnly;
        }
    }
    if (mode == rt_scene_mode || (rt_scene_failed && mode != RtSceneMode::Off)) return;
    if (rt_gi_initialized) {
        rt_gi_pipeline.destroy(*device); // waits for the GPU; only on a mode/scene switch
        rt_gi_initialized = false;
    }
    rt_scene_mode = RtSceneMode::Off;
    if (mode == RtSceneMode::Off) return;
    if (auto r = initialize_rt_scene(mode); !r) {
        log_warn("RT scene setup failed (water rt reflection uses ssr, probe GI / many lights stay off): " +
                 r.error().message);
        rt_scene_failed = true;
    }
}

Result<void> EngineRuntime::Impl::initialize_rt_scene(RtSceneMode mode) {
    const bool full = mode != RtSceneMode::AccelOnly;
    if (auto r = rt_gi_pipeline.initialize(*device, {.enable_shadows = false, // rt_composite never blends rt_shadows (CSM covers it)
                                                     .enable_reflections = full,
                                                     .enable_diffuse_gi = full,
                                                     .half_res_trace = mode == RtSceneMode::FullHalfRes,
                                                     .reversed_z = true});
        !r) {
        return r;
    }
    rt_gi_initialized = true;
    rt_scene_mode = mode;
    return {};
}

bool EngineRuntime::Impl::software_rt_active() const noexcept {
    return rt_lighting_wanted && device && !device->capabilities().ray_query_supported;
}

void EngineRuntime::Impl::update_soft_scene(std::span<const render::SoftRayInstance> draws,
                                            const std::array<f32, 3>& camera) {
    // Offline output must not depend on worker timing; a live view lets meshes join as they finish.
    const render::SoftRaySceneDesc desc{.wait_for_builds = config.headless || capture_in_progress};
    if (auto r = soft_scene.update(*device, draws, camera, desc); !r) {
        log_warn("Software ray scene failed, probe GI off: " + r.error().message);
        rt_lighting_failed = true;
        return;
    }
    rt_lighting.set_soft_scene(soft_scene.buffers());
    const render::SoftRaySceneStats& st = soft_scene.stats();
    if (st.pending_meshes == 0 && st.triangles != logged_soft_triangles) {
        logged_soft_triangles = st.triangles;
        log_info(std::format("Software ray scene: {} meshes, {} instances ({} dropped), {} triangles, {:.1f} MB, update {:.2f} ms",
                             st.meshes, st.instances, st.instances_dropped, st.triangles,
                             static_cast<f64>(st.gpu_bytes) / (1024.0 * 1024.0), st.update_ms));
    }
}
#endif

void EngineRuntime::set_render_scaling_allowed(bool allowed) noexcept {
    if (impl_) impl_->render_scaling_allowed = allowed;
}

GraphicsStatus EngineRuntime::graphics_status() const {
    return impl_ ? impl_->graphics_status() : GraphicsStatus{};
}

GraphicsStatus EngineRuntime::Impl::graphics_status() const {
    GraphicsStatus s;
    const Impl& i = *this;
    s.quality = i.quality_preset;
    s.recommended = i.hardware.tier == render::HardwareTier::High     ? QualityPreset::High
                    : i.hardware.tier == render::HardwareTier::Medium ? QualityPreset::Medium
                                                                      : QualityPreset::Low;
    s.adapter = i.hardware.reason;
    s.hardware_rt = i.hardware.hardware_rt;
    s.render_width = i.render_width;
    s.render_height = i.render_height;
    s.dynamic_resolution = i.dynamic_resolution_active;
    s.resolution_changes = i.dynamic_resolution_active ? i.dynamic_resolution.changes() : 0u;
#ifdef YR_RUNTIME_HAS_PHASE3
    s.gi = i.rt_scene_mode == Impl::RtSceneMode::Full          ? "rt"
           : i.rt_scene_mode == Impl::RtSceneMode::FullHalfRes ? "rt_half"
           : !i.rt_lighting.stats().probe_gi_active            ? "ibl"
           : i.rt_lighting.software_trace()                    ? "probe_software"
                                                               : "probe_rt";
#endif
    return s;
}

std::string_view to_string(QualityPreset preset) noexcept {
    switch (preset) {
    case QualityPreset::Low: return "low";
    case QualityPreset::Medium: return "medium";
    case QualityPreset::Ultra: return "ultra";
    default: return "high";
    }
}

} // namespace yr::runtime
