#pragma once

// Private to yr_render_vfx: GPU layouts and pipeline setup of VfxReviewRenderer.

#include "yunreal/render/vfx_recipe.hpp"
#include "yunreal/render/vfx_review_renderer.hpp"
#include "yunreal/rhi/rhi_device.hpp"

#include <array>
#include <filesystem>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace yr::render::vfx_detail {

/// Must match Layer in shaders/vfx/vfx_review.slang (17 x 16 bytes).
struct LayerGpu {
    std::array<u32, 4> slots{};   // first_slot, count, renderer, points
    std::array<u32, 4> draw{};    // history_base, vertex_base, vertex_count, blend
    std::array<f32, 4> emit_pos{};
    std::array<f32, 4> emit_dir{};
    std::array<f32, 4> speed_life{};
    std::array<f32, 4> gravity_drag{};
    std::array<f32, 4> vortex_origin{};
    std::array<f32, 4> vortex_axis{};
    std::array<f32, 4> vortex_misc{};
    std::array<f32, 4> size_misc{};
    std::array<f32, 4> color_start{};
    std::array<f32, 4> color_end{};
    std::array<u32, 4> misc{}; // shape, layer index, effect index, P3 emission (1 = burst)
    std::array<f32, 4> shading{}; // P2: lit, soft, emissive, P3 toon bands
    std::array<f32, 4> sprite{};  // P4: stretch, aspect, ground height, ground bounce
    std::array<u32, 4> modes{};   // P4: orient (1 = velocity), mask (kVfxMaskNames index), ground (1 die, 2 bounce), friction bits
    std::array<u32, 4> flipbook{}; // cheap-fake ①: flags (kFlipbook*), fps bits, atlas v0 bits, atlas v scale bits
};
static_assert(sizeof(LayerGpu) == 272);

/// LayerGpu::flipbook[0] bits; the source index (kVfxFlipbookSources) sits in bits 8..15.
inline constexpr u32 kFlipbookEnabled = 1u;
inline constexpr u32 kFlipbookMotionVectors = 2u;
inline constexpr u32 kFlipbookRandomStart = 4u;

/// Must match cbuffer VfxConstants in shaders/vfx/vfx_review.slang.
struct alignas(16) ConstantsGpu {
    std::array<f32, 16> view_proj{};
    std::array<f32, 16> inv_view_proj{};
    std::array<f32, 4> cam_pos{};
    std::array<f32, 4> cam_right{};
    std::array<f32, 4> cam_up{};
    std::array<f32, 4> bg_top{};
    std::array<f32, 4> bg_bottom{};
    std::array<f32, 4> grid{};
    std::array<f32, 4> post{};
    std::array<u32, 4> info{};
    std::array<f32, 4> sim{};
    // AI VFX P2 (zero and unused while VfxReviewDesc::quality_floor is off).
    std::array<u32, 4> p2{};       // flags (bit0 quality floor, bit1 occluder), 0, 0, 0
    std::array<f32, 4> sun_dir{};  // xyz toward the light
    std::array<f32, 4> sun_color{};
    std::array<f32, 4> ambient{};
    std::array<f32, 4> occ_min{};
    std::array<f32, 4> occ_max{};
};
static_assert(sizeof(ConstantsGpu) == 368);

inline constexpr u64 kStateBytes = 48; ///< [32] generation, steps, P4 flags (bit0 = died on the ground), 0
inline constexpr u32 kStateGroundedFlag = 1u;
inline constexpr u64 kHistoryPointBytes = 16;

struct PackedLayers {
    std::vector<LayerGpu> layers;
    u32 total_slots = 0;
    u32 history_points = 0;
    u32 total_vertices = 0;
    u32 flipbook_sources = 0;    ///< bit per kVfxFlipbookSources entry some sprite layer plays
    u32 flipbook_resolution = 0; ///< largest requested cell size (the atlas bakes every source at it)
};

[[nodiscard]] PackedLayers pack_layers(std::span<const VfxEffectPlacement> effects);

struct DrawView {
    std::array<f32, 3> cam_pos{};
    std::array<f32, 3> forward{};
};

/// P2 draw order: global quad ids (vertex / 6 of the P1 single draw), effects back-to-front by
/// sort_priority then squared camera distance of the bounds centre (vfx_effect_distance_sq), each effect's live particles/ribbons back-to-front (sort =
/// "depth") or in slot order ("none"). Layers whose bit is clear in `layer_mask` and dead or unborn
/// particles are left out (kept when `include_dead`; `spans`, when given, receives (effect index,
/// end quad offset) per effect in draw order: a stale readback must not hide live particles).
/// `state` is the readback of the particle state buffer.
[[nodiscard]] std::vector<u32> build_draw_order(const PackedLayers& packed, std::span<const VfxEffectPlacement> effects,
                                                std::span<const u8> state, const DrawView& view, u64 layer_mask,
                                                bool include_dead = false,
                                                std::vector<std::pair<u32, u32>>* spans = nullptr);

struct Pipelines {
    std::vector<rhi::ShaderHandle> shaders;
    rhi::ComputePipelineHandle reset, simulate, background, prefilter, blur_h, blur_v, tonemap;
    rhi::PipelineHandle draw, overdraw;
    // quality_floor only (left invalid otherwise, so the P1 path compiles exactly what it did).
    rhi::ComputePipelineHandle scene;
    rhi::PipelineHandle draw_p2;

    void release(rhi::IRhiDevice& device);
};

/// Directory holding vfx_review.slang: `override_dir` when set, else found from the working directory
/// or this source tree.
[[nodiscard]] Result<std::filesystem::path> resolve_shader_dir(const std::string& override_dir);

/// Compiles shaders/vfx/vfx_review.slang (from `shader_dir`, or located automatically) and builds
/// every pipeline. Leaves nothing allocated on failure.
[[nodiscard]] Result<Pipelines> create_pipelines(rhi::IRhiDevice& device, const std::string& shader_dir, bool quality_floor);

} // namespace yr::render::vfx_detail
