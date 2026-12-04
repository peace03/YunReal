#pragma once

#include "yunreal/core/types.hpp"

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
};

struct FrameReport {
    u64 frame_index = 0;
    u32 width = 1280;
    u32 height = 720;
    f64 total_cpu_ms = 0.0;
    f64 total_gpu_ms = 0.0;
    f64 vram_used_mb = 0.0;
    u32 validation_errors = 0;
    std::vector<PassTimingReport> passes;
    FoliageFrameReport foliage;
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
