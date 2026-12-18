#pragma once

// 2.5-B3 waterfall pass state (waterfall_pass.cpp, waterfall_math.cpp). Included by pbr_internal.hpp.
#include "yunreal/render/pbr_passes.hpp"

#include <array>
#include <vector>

namespace yr::render::pbr_detail {

/// cbuffer WaterfallConstants (shaders/pbr/waterfall.slang).
struct alignas(16) WaterfallConstantsGpu {
    std::array<f32, 16> view_proj{};
    std::array<std::array<f32, 16>, 4> light_view_proj{};
    std::array<f32, 4> camera_pos_near{};
    std::array<f32, 4> sun_dir_far{};
    std::array<f32, 4> sun_radiance_time{};
    std::array<f32, 4> screen{};      // xy: 1 / res, z: prefilter max mip, w: flags
    std::array<f32, 4> sky_params{};
    std::array<f32, 4> csm_splits{};
    std::array<f32, 4> csm_params{};  // x: cascade count (0 = unshadowed), y: shadow texel (uv)
    std::array<f32, 4> camera_forward{};
};
static_assert(sizeof(WaterfallConstantsGpu) == 448);

/// cbuffer WaterfallDraw.
struct alignas(16) WaterfallDrawGpu {
    std::array<f32, 4> draw_params{};  // rows, columns, mode (0 sheet, 1 pool), flow cycle
    std::array<f32, 4> look_params{};  // streak scale, opacity, foam, foam depth
    std::array<f32, 4> water_tint{};   // rgb tint, w: lip speed
    std::array<f32, 4> pool{};         // centre xyz, radius
    std::array<f32, 4> sheet_params{}; // bulge, total drop, lip width, seed
};
static_assert(sizeof(WaterfallDrawGpu) == 80);

/// struct WaterfallRow (StructuredBuffer g_rows).
struct alignas(16) WaterfallRowGpu {
    std::array<f32, 4> pos_flow{};
    std::array<f32, 4> tangent_speed{};
    std::array<f32, 4> side_half{};
    std::array<f32, 4> normal_drop{};
};
static_assert(sizeof(WaterfallRowGpu) == 64);

inline constexpr u32 kWaterfallColumns = 8;

struct WaterfallPassState {
    std::vector<PbrWaterfallData> falls;
    rhi::ShaderHandle vs{};
    rhi::ShaderHandle fs{};
    rhi::PipelineHandle pso{};
    bool failed = false; ///< compile failed once: waterfalls stay off (warned)
    u32 last_draw_count = 0;
};

} // namespace yr::render::pbr_detail
