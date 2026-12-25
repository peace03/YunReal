// Phase J-1: GPU objects of render::HairStrands (hair_strands.cpp, hair_strands_setup.cpp).
#pragma once

#include "yunreal/render/hair_strands.hpp"

#include <string_view>
#include <unordered_map>

namespace yr::render {

namespace hair_detail {

constexpr u32 kMaxLights = 4;
constexpr u64 kUboSlotBytes = 1280;
constexpr u32 kUboSlots = 64; ///< fresh slot per groom and frame: a recorded frame never sees a later upload
constexpr u32 kShadeGroup = 256;
constexpr u32 kShadeGroupsX = 4096;

/// HairConstants of shaders/hair/hair_common.slang.
struct alignas(16) ConstantsGpu {
    std::array<f32, 16> view_proj{}, prev_view_proj{}, head{}, world_to_prev{}, inv_view_proj{}, world_to_bind{};
    std::array<std::array<f32, 16>, 4> light_view_proj{};
    std::array<std::array<f32, 4>, kMaxLights> light_pos{}, light_color{};
    std::array<f32, 4> csm_splits{}, csm_params{}, sun_world{}, cam_local{}, cam_world{}, cam_forward{};
    std::array<f32, 4> bounds_min{}, bounds_step{}, vol_origin{};
    std::array<u32, 4> vol_size{}, draw{};
    std::array<f32, 4> look{}, screen{}, planes{};
};
static_assert(sizeof(ConstantsGpu) <= kUboSlotBytes);

struct Groom {
    rhi::BufferHandle points, strands, density, visibility, light, shade, indices;
    HairStrandsMesh info; ///< spans cleared
    u32 strand_count = 0;
    Vec3 lo{0.0f}, step{1.0f}, centre{0.0f};
    f32 radius = 0.1f;
    f32 segment_m = 0.005f; ///< mean distance of two points
    u64 bytes = 0;
};

} // namespace hair_detail

struct HairStrands::Impl {
    bool ready = false;
    u32 next_id = 1;
    u32 next_slot = 0;
    std::unordered_map<u32, hair_detail::Groom> grooms;
    rhi::BufferHandle ubo;
    std::vector<rhi::ShaderHandle> shaders;
    rhi::ComputePipelineHandle light_pipe, shade_pipe;
    rhi::PipelineHandle solid_pipe, front_pipe, occlusion_pipe, accum_pipe, resolve_pipe, surface_pipe;
    rhi::SamplerHandle linear, shadow_cmp;
    rhi::TextureHandle no_shadow;
    HairStrandsStats stats;

    [[nodiscard]] Result<void> create(rhi::IRhiDevice& device);
    void release(rhi::IRhiDevice& device);
    void release_groom(rhi::IRhiDevice& device, hair_detail::Groom& g);
};

} // namespace yr::render
