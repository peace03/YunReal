#pragma once

// ECR-G07 dynamic sky state owned by PbrPipeline (atmo_luts.cpp, cloud_noise.cpp, pbr_sky_ibl.cpp).
// Included by pbr_internal.hpp.
#include "yunreal/render/pbr_passes.hpp"

#include <array>

namespace yr::render::pbr_detail {

using atmosphere::AtmosphereGpu;
using atmosphere::CloudGpu;
using atmosphere::make_atmosphere_gpu;
using atmosphere::make_cloud_gpu;

/// cbuffer AtmoLutConstants (shaders/atmosphere/atmosphere_luts.slang).
struct alignas(16) AtmoLutConstantsGpu {
    AtmosphereGpu atmo{};
    std::array<f32, 16> inv_view_proj{};
    std::array<f32, 4> camera_pos_m{};
    std::array<u32, 4> dims{};
};
static_assert(sizeof(AtmoLutConstantsGpu) == 192);

/// cbuffer CloudGenConstants (shaders/clouds/cloud_noise.slang).
struct alignas(16) CloudGenConstantsGpu {
    CloudGpu cloud{};
    std::array<f32, 4> shadow{};  // xy shadow map centre XZ (m), z extent (m), w unused
    std::array<u32, 4> dims{};    // xyz output size, w seed
};
static_assert(sizeof(CloudGenConstantsGpu) == 96);

/// cbuffer SkyShConstants (shaders/pbr/sky_sh.slang).
struct alignas(16) SkyShConstantsGpu {
    AtmosphereGpu atmo{};
    std::array<f32, 4> constant_radiance{}; // w > 0: project this instead of the Sky-View LUT
    std::array<f32, 4> cloud{};             // x: overcast blend (coverage, 0 = no clouds)
    std::array<u32, 4> face{};              // x: cube face, y: bit0 cycle start, bit1 swap
};
static_assert(sizeof(SkyShConstantsGpu) == 144);

/// cbuffer CloudShadowConstants (deferred_lighting.slang, water_surface.slang).
struct alignas(16) CloudShadowConstantsGpu {
    std::array<f32, 4> params{}; // AtmosphereFrame::cloud_shadow_params (w 0 = off)
    std::array<f32, 4> base{};   // x: cloud base (m)
};
static_assert(sizeof(CloudShadowConstantsGpu) == 32);

[[nodiscard]] inline bool cloud_shadow_on(const AtmosphereFrame& f) noexcept {
    return f.atmosphere && f.clouds && f.cloud_shadow.is_valid() && f.cloud_shadow_params[3] > 0.0f;
}
[[nodiscard]] inline CloudShadowConstantsGpu cloud_shadow_constants(const AtmosphereFrame& f) noexcept {
    if (!cloud_shadow_on(f)) return {};
    return {.params = f.cloud_shadow_params, .base = {f.sky.cloud_base_m, 0.0f, 0.0f, 0.0f}};
}

inline constexpr u32 kTransmittanceW = 256;
inline constexpr u32 kTransmittanceH = 64;
inline constexpr u32 kMultiScatterSize = 32;
inline constexpr u32 kSkyViewW = 192;
inline constexpr u32 kSkyViewH = 108;
inline constexpr u32 kCloudShapeSize = 128;
inline constexpr u32 kCloudDetailSize = 32;
inline constexpr u32 kCloudWeatherSize = 512;
inline constexpr u32 kSkyIblEnvSize = 128;
inline constexpr u32 kSkyIblPrefilterSize = 256;
inline constexpr u32 kSkyIblPrefilterMips = 6;
inline constexpr u32 kSkyIblIrradianceSize = 32;
inline constexpr u32 kSkyIblJobCount = 6u + 6u * kSkyIblPrefilterMips; // env faces + prefilter mip faces

/// Sky-SH diffuse + round-robin specular IBL (pbr_sky_ibl.cpp).
struct SkyIblState {
    rhi::ShaderHandle sh_cs{};
    rhi::ShaderHandle irr_vs{};
    rhi::ShaderHandle irr_fs{};
    rhi::ShaderHandle env_fs{};
    rhi::ComputePipelineHandle sh_pso{};
    rhi::PipelineHandle irr_pso{};
    rhi::PipelineHandle env_pso{};
    rhi::BufferHandle sh_buffer{};          ///< 9 L2 coefficients, set sky levels, specular scale
    rhi::TextureHandle irradiance{};        ///< 32^2 cube, rewritten every frame (E / pi)
    std::array<rhi::TextureHandle, 2> env{};       ///< 128^2 cubes: front / back
    std::array<rhi::TextureHandle, 2> prefilter{}; ///< 256^2 x 6 mips cubes: front / back
    rhi::TextureHandle brdf_lut{};
    u32 front = 0;
    u32 next_job = 0;           ///< next back-set job (0..kSkyIblJobCount)
    bool front_valid = false;   ///< a complete set has been swapped in
    std::array<f32, 3> cycle_sun{0.0f, 0.0f, 0.0f};
    u64 cycle_key = 0;          ///< atmosphere parameter hash of the cycle in progress
    u32 last_jobs = 0;
};

struct AtmospherePassState {
    AtmosphereSettings settings{};
    AtmosphereFrame frame{};
    bool shaders_ready = false;
    std::array<rhi::ShaderHandle, 4> lut_cs{};       ///< transmittance, multi-scatter, sky view, aerial
    std::array<rhi::ComputePipelineHandle, 4> lut_pso{};
    std::array<rhi::ShaderHandle, 4> cloud_cs{};     ///< shape, detail, weather, shadow
    std::array<rhi::ComputePipelineHandle, 4> cloud_pso{};
    u64 static_lut_key = 0;   ///< transmittance / multi-scatter inputs (0 = not built)
    bool noise_built = false; ///< shape + detail noise (generated once)
    u64 weather_key = 0;      ///< coverage / type the weather map was built for (0 = not built)
    SkyIblState ibl{};
};

} // namespace yr::render::pbr_detail
