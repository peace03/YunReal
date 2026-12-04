#pragma once

#include "yunreal/ai_bridge/frame_report.hpp"
#include "yunreal/ai_bridge/review_pack.hpp"
#include "yunreal/core/result.hpp"
#include "yunreal/render/vfx_recipe.hpp"

#include <array>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace yr::cli {

struct VfxReviewOptions {
    std::string recipe_path;
    std::string out_dir;
    u32 width = 384;  ///< stills and clip frames
    u32 height = 216;
    u32 fps = 25;     ///< clip rate; also the fixed simulation step (1 / fps)
    std::optional<u64> seed; ///< overrides the recipe seed
    u32 cost_width = 1600; ///< 0 skips the GPU cost run
    u32 cost_height = 900;
    std::string golden_dir; ///< optional previous review: contact sheets are compared
    /// AI VFX P2 quality floor (`--p2`, default off: output is bit-identical to P1). On: depth scene
    /// background, overlap test scene, sorting, zoom LOD, readability gate, tiers, soft/lit shading.
    bool quality_floor = false;
    std::string tier = "high"; ///< --p2 only: scalability tier the sheet is rendered at (low | medium | high)
    std::string style;  ///< P3 `--style`: overrides the recipe's style profile (realistic | toon)
    std::string camera; ///< P3 `--camera`: overrides the recipe's camera profile (review | topdown | fps)
};

// Glaze-reflected report aggregates.

struct VfxReviewStill {
    std::string file;
    std::string background;
    std::string zoom;
    f32 yaw_deg = 0.0f;
    ai_bridge::ReviewCameraPose pose;
};

struct VfxOverdrawReport {
    std::string view;
    f64 mean_layers = 0.0;
    f64 mean_covered_layers = 0.0;
    f64 coverage = 0.0;
    u32 max_layers = 0;
};

struct VfxLodReport {
    std::string zoom;
    std::string lod;                 ///< LOD the effect selects at this review zoom
    std::vector<std::string> layers; ///< layers drawn at that LOD
};

struct VfxReadabilityStill {
    std::string file;
    f64 coverage = 0.0; ///< fraction of pixels visibly changed by the effect
    f64 contrast = 0.0; ///< mean |luma delta| over those pixels
};

/// One quality gate; `hint` says how to fix a failure (linter style).
struct VfxGateReport {
    std::string gate;
    bool passed = true;
    f64 value = 0.0;     ///< worst still
    f64 threshold = 0.0;
    std::string worst;   ///< still holding the worst value
    std::string hint;
};

/// P2 additions to review.json (absent unless --p2).
struct VfxQualityFloorReport {
    std::string overlap_sheet;              ///< effect + probe effect + opaque occluder, near zoom, 8 yaws
    std::vector<VfxReviewStill> overlap;
    std::array<f32, 3> probe_offset{};
    std::array<f32, 3> occluder_min{};
    std::array<f32, 3> occluder_max{};
    std::vector<VfxLodReport> lods;
    std::vector<VfxReadabilityStill> far_readability;
    std::vector<VfxGateReport> gates;
    bool gates_passed = true; ///< false -> vfx-review exits with code 2
    std::string tier;
    u32 particles = 0; ///< simulated slots after the tier and budget were applied
    std::optional<std::string> style;  ///< P3, only when not "realistic"
    std::optional<std::string> camera; ///< P3, only when not "review"
};

/// review.json: deterministic for a given recipe + seed (no timings).
struct VfxReviewReport {
    std::string recipe;
    std::string name;
    u64 seed = 0;
    u32 width = 0;
    u32 height = 0;
    u32 fps = 0;
    u32 prewarm_steps = 0;
    std::string contact_sheet;
    std::string gif;
    std::vector<std::string> frames;
    std::vector<VfxReviewStill> stills;
    std::vector<VfxOverdrawReport> overdraw; ///< measured at cost_width x cost_height
    std::optional<ai_bridge::ImageDiffResult> golden;
    std::optional<VfxQualityFloorReport> quality_floor;
};

struct VfxPassCost {
    std::string pass;
    f64 gpu_ms = 0.0; ///< median of the measured repeats
};

struct VfxTierCost {
    std::string tier;
    u32 particles = 0;
    f64 vfx_ms = 0.0;      ///< vfx_simulate + vfx_draw at cost_width x cost_height
    f64 sort_cpu_ms = 0.0; ///< CPU draw-order build per render
    f64 budget_ms = 0.0;
    bool within_budget = true;
};

/// gpu_cost.json: GPU timings (vary run to run).
struct VfxCostReport {
    u32 width = 0;
    u32 height = 0;
    u32 repeats = 0;
    std::vector<VfxPassCost> passes;
    f64 vfx_ms = 0.0;           ///< vfx_simulate (one step) + vfx_draw: what an in-game effect would cost
    f64 review_post_ms = 0.0;   ///< background + bloom + tonemap of the review renderer only
    f64 budget_ms = 0.5;
    bool within_budget = true;
    std::optional<f64> sort_cpu_ms;               ///< --p2: median CPU draw-order build per render
    std::optional<std::vector<VfxTierCost>> tiers; ///< --p2: the same recipe at low / medium / high
};

/// vfx-lint stdout.
struct VfxLintReport {
    bool ok = true;
    std::string recipe;
    u32 errors = 0;
    u32 warnings = 0;
    std::vector<render::VfxLintIssue> issues;
};

/// P3 camera profile: review cameras (zoom distance x bounds fit, pitch) and gate thresholds.
struct VfxCameraZoom {
    const char* name;
    f32 distance_scale; ///< x the orbit distance that fits the recipe bounds
    f32 pitch_deg;
};

struct VfxCameraProfile {
    std::string_view name;
    std::array<VfxCameraZoom, 3> zooms; ///< near, combat, far
    f32 min_far_coverage = 0.0f;   ///< raised to at least this (the recipe's own value wins if stricter)
    f32 min_far_contrast = 0.0f;
    f32 max_near_occlusion = 1.0f; ///< < 1: gate on the worst near still's strongly covered fraction
};

/// review (P2 cameras), topdown (RTS: steep pitch, 2% minimum-zoom footprint), fps (eye level,
/// near stills may hide at most 30% of the screen). Unknown names fail with a fix hint.
[[nodiscard]] Result<VfxCameraProfile> vfx_camera_profile(std::string_view name);

/// Minimum-zoom readability gates over the far stills; an empty list fails both gates.
[[nodiscard]] std::vector<VfxGateReport> readability_gates(const std::vector<VfxReadabilityStill>& stills,
                                                           const render::VfxReadabilityDesc& want);

/// Renders the review sheet of one recipe into opts.out_dir (stills/, frames/, review.gif,
/// contact_sheet.png, review.json, gpu_cost.json).
[[nodiscard]] Result<VfxReviewReport> run_vfx_review(const VfxReviewOptions& opts);

/// `yunreal_cli vfx-review <recipe.json> --out <dir> [...]`; returns a process exit code
/// (0 ok, 1 error, 2 a --p2 quality gate failed; the sheet is still written).
int handle_vfx_review(std::span<std::string_view> args);

/// `yunreal_cli vfx-lint <recipe.json> [--style s]`: schema + semantic errors and static warnings,
/// each with a fix, as JSON on stdout. Exit 0 no errors (warnings allowed), 2 errors, 1 usage / IO.
int handle_vfx_lint(std::span<std::string_view> args);

} // namespace yr::cli
