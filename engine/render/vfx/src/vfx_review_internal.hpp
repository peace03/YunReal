#pragma once

// Private to yr_render_vfx: GPU layouts and pipeline setup of VfxReviewRenderer.

#include "yunreal/render/vfx_recipe.hpp"
#include "yunreal/rhi/rhi_device.hpp"

#include <array>
#include <filesystem>
#include <string>
#include <vector>

namespace yr::render::vfx_detail {

/// Must match Layer in shaders/vfx/vfx_review.slang (13 x 16 bytes).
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
    std::array<u32, 4> misc{}; // shape, layer index
};
static_assert(sizeof(LayerGpu) == 208);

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
};
static_assert(sizeof(ConstantsGpu) == 272);

inline constexpr u64 kStateBytes = 48;
inline constexpr u64 kHistoryPointBytes = 16;

struct PackedLayers {
    std::vector<LayerGpu> layers;
    u32 total_slots = 0;
    u32 history_points = 0;
    u32 total_vertices = 0;
};

[[nodiscard]] PackedLayers pack_layers(const VfxRecipe& recipe);

struct Pipelines {
    std::vector<rhi::ShaderHandle> shaders;
    rhi::ComputePipelineHandle reset, simulate, background, prefilter, blur_h, blur_v, tonemap;
    rhi::PipelineHandle draw, overdraw;

    void release(rhi::IRhiDevice& device);
};

/// Compiles shaders/vfx/vfx_review.slang (from `shader_dir`, or located automatically) and builds
/// every pipeline. Leaves nothing allocated on failure.
[[nodiscard]] Result<Pipelines> create_pipelines(rhi::IRhiDevice& device, const std::string& shader_dir);

} // namespace yr::render::vfx_detail
