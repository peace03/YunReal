#pragma once

// ECR-G05/G06 ocean pass state (water_pass.cpp, water_fft.cpp). Included by pbr_internal.hpp.
#include "yunreal/render/pbr_passes.hpp"

#include <array>
#include <functional>
#include <optional>

namespace yr::render::pbr_detail {

/// cbuffer WaterConstants (shaders/pbr/water_surface.slang).
struct alignas(16) WaterConstantsGpu {
    std::array<f32, 16> view_proj{};
    std::array<f32, 16> inv_view_proj{};
    std::array<f32, 4> camera_pos_near{0.0f, 0.0f, 0.0f, 0.1f};
    std::array<f32, 4> sun_dir_far{0.0f, 1.0f, 0.0f, 1000.0f};
    std::array<f32, 4> sun_radiance_time{0.0f, 0.0f, 0.0f, 0.0f}; // w: wrapped wave clock (s)
    std::array<f32, 4> screen{1.0f, 1.0f, 4.0f, 0.0f};            // xy: 1 / res, z: prefilter mips, w: flags
    std::array<f32, 4> grid{0.0f, 0.0f, 0.0f, 0.0f};             // xy: local frame origin XZ, z: sea level, w: horizon push
    std::array<f32, 4> grid_lod{0.0f, 0.0f, 48.0f, 61.0f};       // xy: camera local XZ, zw: morph start/end (cells)
    std::array<f32, 4> outer_square{0.0f, 0.0f, 0.0f, 0.0f};     // coarsest level square (local min xy, max zw)
    std::array<f32, 4> absorption{0.45f, 0.07f, 0.02f, 60.0f};   // rgb: sigma (1/m), w: max depth
    std::array<f32, 4> scatter{0.0f, 0.2f, 0.26f, 0.15f};        // rgb: scatter color * strength, w: edge fade
    std::array<f32, 4> foam{1.2f, 1.0f, 0.0f, 1.0f};             // shore depth/intensity, crest threshold/intensity
    std::array<f32, 4> shore{0.0f, 0.0f, 0.0f, 0.0f};            // xy: shore wave vector, z: omega * t, w: last level
    std::array<f32, 4> reflection{1.0f, 1.0f, 0.0f, 1.5f};       // x: mode (0 ibl, 1 ssr), y: strength, z: frame, w: refraction cap
    std::array<f32, 4> fft{400.0f, 100.0f, 25.0f, 0.0f};          // xyz: cascade lengths (m), w: 1 = FFT waves
    std::array<f32, 4> fft_params{0.6f, 0.0f, 0.0f, 0.0f};       // x: choppiness lambda, yzw: longest wave per cascade
    std::array<std::array<f32, 4>, 2 * water::kMaxWaves> waves{}; // (dir.xz, k, A), (omega, phase, Q, 0)
    std::array<f32, 4> foam_mask{};                               // xy: mask uv (0, 0) world XZ, zw: 1 / extent
};
static_assert(sizeof(WaterConstantsGpu) == 624);

/// cbuffer WaterFxConstants (shaders/pbr/deferred_lighting.slang): underwater sun caustics.
struct alignas(16) WaterFxConstantsGpu {
    std::array<f32, 4> caustics{};   // x: sea level, y: intensity (0 = off), z: cells per meter, w: max depth (m)
    std::array<f32, 4> absorption{}; // rgb: sigma (1/m), w: wrapped wave clock (s)
    std::array<f32, 4> wind{};       // xy: unit wind direction XZ, z: 1 = FFT slope_div texture
    std::array<f32, 4> fft{};        // xyz: FFT cascade lengths (m)
    std::array<std::array<f32, 4>, 2 * water::kMaxWaves> waves{}; // same packing as WaterConstantsGpu
};
static_assert(sizeof(WaterFxConstantsGpu) == 320);

/// cbuffer PlanarConstants (shaders/pbr/water_planar.slang).
struct alignas(16) WaterPlanarConstantsGpu {
    std::array<f32, 16> view_proj{};
    std::array<f32, 16> inv_view_proj{};
    std::array<f32, 4> plane{}; // x: sea level, y: near plane
};
static_assert(sizeof(WaterPlanarConstantsGpu) == 144);

/// cbuffer WaterRtConstants (shaders/pbr/water_surface.slang, WATER_RT_TRACE).
struct alignas(16) WaterRtConstantsGpu {
    std::array<f32, 4> params{}; // x: max ray distance (m), y: max radiance, z: normal bias (m)
};
static_assert(sizeof(WaterRtConstantsGpu) == 16);

inline constexpr u32 kWaterVariantPlanar = 0u;
inline constexpr u32 kWaterVariantRt = 1u;
inline constexpr u32 kWaterVariantNone = 2u;

/// G06 Planar / Rt reflection, compiled on first use: the water fragment variant reading the
/// reflection target, its compute passes and full-resolution targets.
struct WaterReflectionVariant {
    rhi::ShaderHandle fs{};
    rhi::PipelineHandle pso{};
    std::array<rhi::ShaderHandle, 3> cs{};
    std::array<rhi::ComputePipelineHandle, 3> cps{}; ///< planar: clear, project, resolve; rt: trace
    std::array<rhi::TextureHandle, 2> targets{};     ///< planar: key (R32_UINT), color; rt: radiance
    bool failed = false;                              ///< compile failed once: stays on SSR
};

inline constexpr u32 kWaterFlagIbl = 1u;
inline constexpr u32 kWaterFlagFoamTex = 2u;
inline constexpr u32 kWaterFlagDetailNormal = 4u;
inline constexpr u32 kWaterFlagFoamMask = 8u;

/// cbuffer FftConstants (shaders/pbr/water_fft_*.slang).
struct alignas(16) WaterFftConstantsGpu {
    std::array<f32, 4> lengths_time{}; // xyz: cascade lengths (m), w: wrapped wave clock (s)
    std::array<f32, 4> params{};       // x: wave speed scale, y: FFT axis (0 rows, 1 columns)
};
static_assert(sizeof(WaterFftConstantsGpu) == 32);

/// FFT backend: h0 (uploaded), two in-place spectrum arrays and the resolved displacement/slope.
struct WaterFftState {
    std::array<rhi::ShaderHandle, 3> cs{}; ///< spectrum, butterfly, resolve
    std::array<rhi::ComputePipelineHandle, 3> pso{};
    rhi::TextureHandle h0{};
    rhi::TextureHandle spec0{};
    rhi::TextureHandle spec1{};
    rhi::TextureHandle disp{};  ///< per cascade: Dx, Dy, Dz, Dxz
    rhi::TextureHandle slope{}; ///< per cascade: dh/dx, dh/dz, Dxx, Dzz
    rhi::TextureHandle slope_div{}; ///< per cascade: x = height Laplacian (deferred caustics)
    u64 h0_key = 0;             ///< spectrum parameter hash h0 was built from (0 = none yet)
    bool resolved = false;      ///< the resolve pass has been recorded at least once
};

/// Ocean pipeline, depth snapshot and the FFT backend textures.
struct WaterPassState {
    WaterFftState fft{};
    rhi::ShaderHandle vs{};
    rhi::ShaderHandle fs{};
    rhi::PipelineHandle pso{};
    rhi::TextureHandle depth_copy{};   ///< D32 snapshot of the opaque depth the shader reads
    rhi::TextureHandle fallback_fft{}; ///< 2-slice RGBA16F zero array bound while waves are Gerstner
    std::optional<PbrWaterData> data;
    u32 last_patch_count = 0;
    std::array<WaterReflectionVariant, 2> variants{}; ///< kWaterVariantPlanar, kWaterVariantRt
    std::function<PbrRayScene()> ray_scene;
    bool inject_variant_failure = false;
    bool warned_rt = false;
};

/// Terrain shoreline wetness constants (TerrainConstants wet0/wet1); zero without water.
[[nodiscard]] std::array<std::array<f32, 4>, 2> water_wet_constants(const std::optional<PbrWaterData>& water) noexcept;

/// Deferred caustic constants; intensity 0 (no water, or caustics off) leaves lighting bit-identical.
/// `fft_ready`: the FFT slope_div texture holds a resolved frame and is bound.
[[nodiscard]] WaterFxConstantsGpu water_fx_constants(const std::optional<PbrWaterData>& water, bool fft_ready) noexcept;

/// Wave clock wrapped into [0, water::kRepeatSeconds).
[[nodiscard]] f32 wrapped_water_time(f32 t) noexcept;

} // namespace yr::render::pbr_detail
