// Phase J-1: GPU objects of render::HairStrands (hair_strands.cpp, hair_strands_setup.cpp).
#pragma once

#include "yunreal/asset/shader_compiler.hpp"
#include "yunreal/render/hair_strands.hpp"

#include <string_view>
#include <unordered_map>

namespace yr::render {

namespace hair_detail {

constexpr u32 kMaxLights = 4;
constexpr u64 kUboSlotBytes = 1536;
constexpr u32 kUboSlots = 64; ///< fresh slot per groom and frame: a recorded frame never sees a later upload
constexpr u32 kShadeGroup = 256;
constexpr u32 kShadeGroupsX = 4096;
constexpr u32 kOpacitySize = 128; ///< kOpacitySize of hair_light.slang

/// HairConstants of shaders/hair/hair_common.slang.
struct alignas(16) ConstantsGpu {
    std::array<f32, 16> view_proj{}, prev_view_proj{}, head{}, world_to_prev{}, inv_view_proj{}, world_to_bind{};
    std::array<std::array<f32, 16>, 4> light_view_proj{};
    std::array<std::array<f32, 4>, kMaxLights> light_pos{}, light_color{};
    std::array<f32, 4> csm_splits{}, csm_params{}, sun_world{}, cam_local{}, cam_world{}, cam_forward{};
    std::array<f32, 4> bounds_min{}, bounds_step{}, vol_origin{};
    std::array<u32, 4> vol_size{}, draw{};
    std::array<f32, 4> look{}, screen{}, planes{};
    std::array<std::array<f32, 4>, kMaxLights> opacity_x{}, opacity_y{};
    std::array<f32, 4> fast{};
};
static_assert(sizeof(ConstantsGpu) <= kUboSlotBytes);

struct Groom {
    rhi::BufferHandle points, strands, density, visibility, light, shade, indices, opacity;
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
    std::shared_ptr<asset::IShaderCompiler> compiler;
    std::vector<rhi::ShaderHandle> shaders;
    rhi::ComputePipelineHandle light_pipe, shade_pipe;
    rhi::ComputePipelineHandle opacity_pipe, fast_shade_pipe; ///< Phase J-3b: created with the first groom that asks
    rhi::PipelineHandle solid_pipe, front_pipe, occlusion_pipe, accum_pipe, resolve_pipe, surface_pipe;
    rhi::SamplerHandle linear, shadow_cmp;
    rhi::TextureHandle no_shadow, scatter_lut;
    HairStrandsStats stats;

    [[nodiscard]] Result<void> create(rhi::IRhiDevice& device);
    /// One entry point of shaders/hair (created shaders are kept in `shaders`).
    [[nodiscard]] Result<rhi::ShaderHandle> compile(rhi::IRhiDevice& device, const char* file, const char* entry, rhi::ShaderStage stage,
                                                    const char* define = nullptr);
    [[nodiscard]] Result<void> create_fast(rhi::IRhiDevice& device);
    void release(rhi::IRhiDevice& device);
    void release_groom(rhi::IRhiDevice& device, hair_detail::Groom& g);
};

} // namespace yr::render
