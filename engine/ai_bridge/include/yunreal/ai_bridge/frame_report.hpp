#pragma once

#include "yunreal/core/types.hpp"

#include <algorithm>
#include <cmath>
#include <span>
#include <string>
#include <vector>

namespace yr::ai_bridge {

// Aggregate structs reflected by Glaze for MCP JSON-RPC responses and schema generation.

struct PassTimingReport {
    std::string pass_name;
    f64 gpu_time_ms = 0.0;
    u64 draw_calls = 0;
    u64 triangles = 0;
    u64 meshlets = 0;
};

/// ECR-G03 GPU foliage counters (render::FoliageStats) of the last completed frame.
/// valid = false when the scene has no foliage or no counters were read back yet.
struct FoliageFrameReport {
    bool valid = false;
    u32 total_instances = 0;
    u32 visible_instances = 0;  ///< passed distance, frustum and both occlusion phases
    u32 culled_instances = 0;   ///< total_instances - visible_instances
    u32 lod0_instances = 0;     ///< LOD draws; fade bands count twice
    u32 lod1_instances = 0;
    u32 impostor_instances = 0;
    u32 phase1_rejected = 0;    ///< failed the previous-frame Hi-Z test
    u32 phase2_recovered = 0;   ///< ... but passed the current-frame Hi-Z test
    u32 shadow_casters = 0;     ///< summed over cascades
    u32 draw_calls = 0;         ///< indirect G-Buffer draws (both phases)
    u32 shadow_draw_calls = 0;  ///< indirect shadow draws (all cascades)
    u32 density_cut_species = 0; ///< species whose density_per_m2 the max_instances budget cut (warned at load)
    f32 min_density_kept = 1.0f; ///< smallest share of the requested scatter kept over the species
};

/// Stage 2.5 GPU grass counters (render::GrassStats) of the last completed frame.
/// valid = false when the scene has no GrassField or no counters were read back yet.
struct GrassFrameReport {
    bool valid = false;
    u32 near_blades = 0; ///< 7-segment blades drawn
    u32 far_blades = 0;  ///< 3-segment blades drawn
    u32 dropped = 0;     ///< visible blades past max_blades
    u32 grid_cells = 0;  ///< placement candidates dispatched
};

/// A frame longer than this misses 60 FPS.
inline constexpr f64 kHitchThresholdMs = 16.6;

struct FrameTimeStats {
    u32 frames_sampled = 0;
    f64 p50_ms = 0.0;
    f64 p95_ms = 0.0;
    f64 p99_ms = 0.0;
    f64 max_ms = 0.0;
    u32 hitch_count = 0; ///< samples above kHitchThresholdMs
};

/// Nearest-rank percentiles: every reported value is a measured sample.
[[nodiscard]] inline FrameTimeStats compute_frame_time_stats(std::span<const f64> samples_ms) {
    FrameTimeStats stats{};
    if (samples_ms.empty()) {
        return stats;
    }
    std::vector<f64> sorted(samples_ms.begin(), samples_ms.end());
    std::ranges::sort(sorted);
    const auto rank = [&](f64 q) {
        const auto n = static_cast<usize>(std::ceil(q * static_cast<f64>(sorted.size())));
        return sorted[(std::max)(n, usize{1}) - 1];
    };
    stats.frames_sampled = static_cast<u32>(sorted.size());
    stats.p50_ms = rank(0.50);
    stats.p95_ms = rank(0.95);
    stats.p99_ms = rank(0.99);
    stats.max_ms = sorted.back();
    stats.hitch_count = static_cast<u32>(
        std::ranges::count_if(sorted, [](f64 ms) { return ms > kHitchThresholdMs; }));
    return stats;
}

struct FrameReport {
    u64 frame_index = 0;
    u32 width = 1280;
    u32 height = 720;
    f64 total_cpu_ms = 0.0;
    f64 total_gpu_ms = 0.0;
    f64 vram_used_mb = 0.0;
    u32 validation_errors = 0;
    /// Vulkan validation layer really loaded: false makes validation_errors == 0 meaningless.
    bool validation_layer_active = false;
    std::vector<PassTimingReport> passes;
    FoliageFrameReport foliage;
    GrassFrameReport grass;
    /// Frame-time distribution of the sampled frames (see compute_frame_time_stats).
    u32 frames_sampled = 0;
    f64 p50_ms = 0.0;
    f64 p95_ms = 0.0;
    f64 max_ms = 0.0;
    u32 hitch_count = 0;
    std::vector<u32> mesh_lod_instances; ///< MeshRenderer node instances drawn at LOD0 / 1 / 2
    u64 material_texture_bytes = 0;      ///< GPU bytes of the cached material textures (all mips)
    /// Phase H-d batching QA of the opaque MeshRenderer draws: every draw binds one material.
    u32 scene_draws = 0;
    u32 scene_materials = 0; ///< distinct materials among scene_draws
    u32 scene_instances = 0;
    /// Phase B1 soak (leak hunting). vram_used_mb above is the adapter's VRAM size; these are this
    /// process's device-local usage / OS budget (VK_EXT_memory_budget, 0 when unsupported).
    f64 vram_usage_mb = 0.0;
    f64 vram_budget_mb = 0.0;
    u32 rhi_live_textures = 0;
    u32 rhi_live_buffers = 0;
    u32 rhi_live_pipelines = 0;
    u32 rhi_live_accel_structs = 0;
    u32 rhi_cached_binding_sets = 0;
    /// Phase B2 stutter / frame-pacing QA (render.profile_frame). Percentiles are nearest-rank over
    /// the sampled frames (warmup excluded).
    f64 p99_ms = 0.0;
    u32 warmup_frames = 0;
    /// Heap counts need an executable linked with yr::heap_tracking (player, editor, runtime tests).
    bool heap_tracking_active = false;
    u64 heap_allocs_p50 = 0; ///< operator new calls per sampled frame
    u64 heap_allocs_p99 = 0;
    u64 heap_allocs_max = 0;
    u64 heap_bytes_p99 = 0;  ///< bytes requested per sampled frame
    u64 heap_bytes_max = 0;
    u32 pipelines_created = 0;     ///< pipelines created during the sampled frames (first-use stutter)
    f64 pipeline_create_ms = 0.0;  ///< wall time inside those creations
    u64 pipelines_created_total = 0;      ///< since device creation (startup + scene loads)
    f64 pipeline_create_total_ms = 0.0;
    f64 pipeline_create_max_ms = 0.0;     ///< slowest single creation since device creation
    bool pipeline_cache_enabled = false;  ///< persistent Vulkan pipeline cache on (RhiDeviceDesc)
    u64 pipeline_cache_loaded_bytes = 0;  ///< pipeline cache fed at device creation (0 = cold)
    /// include_samples: one entry per sampled frame.
    std::vector<f64> frame_ms;
    std::vector<f64> frame_cpu_ms;
    std::vector<u64> frame_heap_allocs;
    std::vector<u32> frame_pipelines;
    std::vector<u32> frame_model_uploads;
    /// trace_path: Chrome trace written for the sampled frames (YR_PROFILE_SCOPE zones).
    std::string trace_path;
    u32 trace_zones = 0;
    /// Phase G4-c: internal size (width / height are the output), preset and global illumination path.
    u32 render_width = 0;
    u32 render_height = 0;
    std::string quality;       ///< low | medium | high | ultra
    std::string gi;            ///< ibl | probe_software | probe_rt | rt_half | rt
    std::string adapter;       ///< adapter, memory and ray tracing support
    u32 shader_permutations = 0;
    u32 resolution_changes = 0; ///< dynamic resolution steps since it started
};

/// render.profile_frame options beyond frames / camera_entity (Phase B2).
struct ProfileFrameRequest {
    u32 frames = 1;
    std::string camera_entity;
    /// Frames rendered (not sampled) first to reach steady GPU clocks. 0 measures the very next
    /// frames, e.g. first-use stutter right after scene.load.
    u32 warmup_frames = 24;
    bool include_samples = false; ///< per-frame arrays in the report
    std::string trace_path;       ///< non-empty: write a Chrome trace of the sampled frames there
};

struct AovCaptureRequest {
    std::string scene_path;
    std::string camera_entity;
    u32 width = 1280;
    u32 height = 720;
    std::vector<std::string> aovs;
    std::string output_dir;
    u32 frames = 1;
};

struct ImageDiffResult {
    std::string candidate_path;
    std::string golden_path;
    f64 flip_mean = 0.0;
    f64 flip_max = 0.0;
    f64 ssim = 1.0;
    f64 psnr = 0.0;
    bool passed = true;
};

} // namespace yr::ai_bridge
