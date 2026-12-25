// render.profile_frame: frame-time distribution (p50/p95/p99), per-frame heap allocations and
// pipeline creations (Phase B2 stutter / frame-pacing QA) and an optional Chrome trace of the
// sampled frames (YR_PROFILE_SCOPE zones).
#include "runtime_internal.hpp"

#include "yunreal/asset/shader_compiler.hpp"
#include "yunreal/core/heap_stats.hpp"
#include "yunreal/core/profile.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <fstream>
#include <vector>

namespace yr::runtime {

namespace {

constexpr u32 kMaxProfileFrames = 600u;

/// Nearest rank, like compute_frame_time_stats.
[[nodiscard]] u64 rank_u64(std::vector<u64> v, f64 q) {
    if (v.empty()) {
        return 0;
    }
    std::ranges::sort(v);
    const auto n = static_cast<usize>(std::ceil(q * static_cast<f64>(v.size())));
    return v[(std::max)(n, usize{1}) - 1];
}

/// Turns heap tracking on for the sampled frames and restores the previous state.
struct HeapTrackingScope {
    bool previous;
    HeapTrackingScope() : previous(core::set_heap_tracking_enabled(true)) {}
    ~HeapTrackingScope() { core::set_heap_tracking_enabled(previous); }
    HeapTrackingScope(const HeapTrackingScope&) = delete;
    HeapTrackingScope& operator=(const HeapTrackingScope&) = delete;
};

} // namespace

Result<ai_bridge::FrameReport> EngineRuntime::Impl::profile_frame_internal(
    const ai_bridge::ProfileFrameRequest& request) {
    if (request.frames > kMaxProfileFrames || request.warmup_frames > kMaxProfileFrames) {
        return make_error(ErrorCode::InvalidArgument, "frames and warmup_frames must be <= 600 per call.");
    }
    const u32 count = (std::max)(1u, request.frames);
    u64 camera = 0;
    if (!request.camera_entity.empty()) {
        camera = detail::find_camera_entity(world, request.camera_entity);
        if (camera == 0) {
            return make_error(ErrorCode::NotFound,
                              "camera_entity has no Transform + Camera: " + request.camera_entity);
        }
    }
    const CaptureViewScope view_scope(*this, camera, camera != 0);
    const HeapTrackingScope heap_scope;

    // GPUs downclock when idle and ramp up over ~100 ms of sustained load, which inflated the
    // first profiled frames 2-3x at 4K. Saturate the GPU with pipelined frames first so the
    // measured frame runs at steady-state clocks (warmup_frames 0 = measure the very next frames).
    for (u32 i = 0; i < request.warmup_frames; ++i) {
        if (auto r = render_frame_internal({}, false); !r) {
            return std::unexpected(r.error());
        }
    }
    const rhi::PipelineCreateCounters pso_before =
        device ? device->pipeline_create_counters() : rhi::PipelineCreateCounters{};

    // Several frames: wall time of each pipelined frame, as the running game paces them.
    std::vector<f64> samples;
    std::vector<f64> cpu_samples;
    std::vector<u64> heap_allocs;
    std::vector<u64> heap_bytes;
    std::vector<u32> pipelines;
    std::vector<u32> uploads;
    samples.reserve(count);
    cpu_samples.reserve(count);
    heap_allocs.reserve(count);
    heap_bytes.reserve(count);
    pipelines.reserve(count);
    uploads.reserve(count);
    const bool tracing = !request.trace_path.empty();
    if (tracing) {
        profile::begin_capture();
    }
    if (count > 1 || request.warmup_frames == 0) {
        for (u32 i = 0; i < count; ++i) {
            const auto begin = std::chrono::steady_clock::now();
            auto r = render_frame_internal({}, false);
            if (!r) {
                if (tracing) {
                    (void)profile::end_capture();
                }
                return std::unexpected(r.error());
            }
            samples.push_back(
                std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now() - begin).count());
            cpu_samples.push_back(r->cpu_ms);
            heap_allocs.push_back(r->heap_allocations);
            heap_bytes.push_back(r->heap_bytes);
            pipelines.push_back(r->pipelines_created);
            uploads.push_back(r->model_uploads);
        }
    }
    profile::Capture capture;
    if (tracing) {
        capture = profile::end_capture();
    }
    const rhi::PipelineCreateCounters pso_after =
        device ? device->pipeline_create_counters() : rhi::PipelineCreateCounters{};

    // One more frame on an idle queue for exact per-pass timings (not part of the samples).
    auto exact = render_frame_internal({}, true);
    if (!exact) {
        return std::unexpected(exact.error());
    }
    const RuntimeFrameStats latest = *exact;
    if (samples.empty()) {
        samples.push_back((std::max)(latest.cpu_ms, latest.gpu_ms));
        heap_allocs.push_back(latest.heap_allocations);
        heap_bytes.push_back(latest.heap_bytes);
    }
    const ai_bridge::FrameTimeStats stats = ai_bridge::compute_frame_time_stats(samples);

    ai_bridge::FrameReport report{};
    report.frame_index = latest.frame_index;
    report.width = latest.width;
    report.height = latest.height;
    report.total_cpu_ms = latest.cpu_ms;
    report.total_gpu_ms = latest.gpu_ms;
    report.vram_used_mb =
        device ? static_cast<f64>(device->capabilities().dedicated_vram_bytes) / (1024.0 * 1024.0) : 0.0;
    report.validation_errors = latest.validation_errors;
    report.validation_layer_active = device && device->validation_layer_active();
    report.passes = last_pass_reports;
    const GraphicsStatus graphics = graphics_status();
    report.render_width = graphics.render_width;
    report.render_height = graphics.render_height;
    report.quality = to_string(graphics.quality);
    report.gi = graphics.gi;
    report.adapter = graphics.adapter;
    report.shader_permutations = asset::shader_permutation_stats().total;
    report.resolution_changes = graphics.resolution_changes;
    report.foliage = latest.foliage;
    report.grass = latest.grass;
    report.frames_sampled = stats.frames_sampled;
    report.p50_ms = stats.p50_ms;
    report.p95_ms = stats.p95_ms;
    report.p99_ms = stats.p99_ms;
    report.max_ms = stats.max_ms;
    report.hitch_count = stats.hitch_count;
    report.warmup_frames = request.warmup_frames;
    report.mesh_lod_instances.assign(latest.mesh_lod_instances.begin(), latest.mesh_lod_instances.end());
    report.material_texture_bytes = latest.material_texture_bytes;
    report.scene_draws = latest.scene_draws;
    report.scene_materials = latest.scene_materials;
    report.scene_instances = latest.scene_instances;
    report.heap_tracking_active = core::heap_tracking_installed();
    report.heap_allocs_p50 = rank_u64(heap_allocs, 0.50);
    report.heap_allocs_p99 = rank_u64(heap_allocs, 0.99);
    report.heap_allocs_max = rank_u64(heap_allocs, 1.0);
    report.heap_bytes_p99 = rank_u64(heap_bytes, 0.99);
    report.heap_bytes_max = rank_u64(heap_bytes, 1.0);
    report.pipelines_created = static_cast<u32>(pso_after.created - pso_before.created);
    report.pipeline_create_ms = pso_after.total_ms - pso_before.total_ms;
    if (request.include_samples) {
        report.frame_ms = samples;
        report.frame_cpu_ms = std::move(cpu_samples);
        report.frame_heap_allocs = std::move(heap_allocs);
        report.frame_pipelines = std::move(pipelines);
        report.frame_model_uploads = std::move(uploads);
    }
    if (device) {
        const rhi::RhiResourceStats rs = device->resource_stats();
        constexpr f64 kMiB = 1024.0 * 1024.0;
        report.vram_usage_mb = static_cast<f64>(rs.vram_usage_bytes) / kMiB;
        report.vram_budget_mb = static_cast<f64>(rs.vram_budget_bytes) / kMiB;
        report.rhi_live_textures = rs.textures;
        report.rhi_live_buffers = rs.buffers;
        report.rhi_live_pipelines = rs.pipelines;
        report.rhi_live_accel_structs = rs.accel_structs;
        report.rhi_cached_binding_sets = rs.cached_binding_sets;
        report.pipelines_created_total = rs.pipelines_created;
        report.pipeline_create_total_ms = rs.pipeline_create_ms;
        report.pipeline_create_max_ms = rs.pipeline_create_max_ms;
        report.pipeline_cache_enabled = rs.pipeline_cache_enabled;
        report.pipeline_cache_loaded_bytes = rs.pipeline_cache_loaded_bytes;
    }
    if (tracing) {
        const std::filesystem::path out_path = detail::path_from_utf8(request.trace_path);
        std::error_code ec;
        if (out_path.has_parent_path()) {
            std::filesystem::create_directories(out_path.parent_path(), ec);
        }
        std::ofstream out(out_path, std::ios::binary | std::ios::trunc);
        const std::string json = profile::to_chrome_trace_json(capture);
        if (!out || !out.write(json.data(), static_cast<std::streamsize>(json.size()))) {
            return make_error(ErrorCode::IoError, "Cannot write the trace file.", request.trace_path);
        }
        report.trace_path = request.trace_path;
        report.trace_zones = static_cast<u32>(capture.zones.size());
    }
    return report;
}

} // namespace yr::runtime
