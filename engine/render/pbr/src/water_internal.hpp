#pragma once

// ECR-G05/G06 ocean pass state (water_pass.cpp, water_fft.cpp). Included by pbr_internal.hpp.
#include "water_splash.hpp"
#include "yunreal/render/pbr_passes.hpp"

#include <array>
#include <functional>
#include <optional>
#include <span>
#include <vector>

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
    std::array<f32, 4> bounds{};                                  // world XZ rect min xy, max zw (unbounded unless max > min)
    std::array<f32, 4> disc{};                                    // xy: center XZ, z: radius (0 = none), w: edge softness
    std::array<f32, 4> sky_params{1.0f, 1.0f, 1.0f, 1.0f};        // rgb: visible sky scale, w: IBL intensity
    std::array<f32, 4> ocean{};                                   // x: FFT detiling 0-1, y: shallow depth (m), 0 = off, z: SSR reach (m, 0 = far / 4), w: whitecap threshold shift
    std::array<f32, 4> ripple{};                                  // xy: ripple grid corner (world XZ), z: 1 / extent, w: cell (m); kWaterFlagRipple
    std::array<f32, 4> meniscus{};                                // x: strength (0 = off), y: width (m), z: metres per pixel per metre of depth
};
static_assert(sizeof(WaterConstantsGpu) == 720);

/// struct WaterFxBody (shaders/pbr/deferred_lighting.slang): underwater sun caustics of one body.
struct alignas(16) WaterFxBodyGpu {
    std::array<f32, 4> caustics{};   // x: sea level, y: intensity (0 = off), z: cells per meter, w: max depth (m)
    std::array<f32, 4> absorption{}; // rgb: sigma (1/m), w: wrapped wave clock (s)
    std::array<f32, 4> wind{};       // xy: unit wind direction XZ, z: 1 = FFT slope_div texture
    std::array<f32, 4> fft{};        // xyz: FFT cascade lengths (m)
    std::array<f32, 4> rect{};       // world XZ rect min xy, max zw (unbounded unless max > min)
    std::array<f32, 4> disc{};       // center xy, radius z (0 = none), edge softness w
    std::array<std::array<f32, 4>, 2 * water::kMaxWaves> waves{}; // same packing as WaterConstantsGpu
};
static_assert(sizeof(WaterFxBodyGpu) == 352);

/// cbuffer WaterFxConstants: the bodies with caustics (count 0 = lighting bit-identical).
struct alignas(16) WaterFxConstantsGpu {
    std::array<f32, 4> count{}; // x: body count
    std::array<WaterFxBodyGpu, kMaxWaterBodies> bodies{};
    std::array<f32, 4> ripple0{}; // xy: ripple grid corner (world XZ), z: 1 / extent, w: 1 + body with ripple light (0 = none)
    std::array<f32, 4> ripple1{}; // xy: refracted sun slant (m per m), z: 1 / sharpest depth, w: strength
};
static_assert(sizeof(WaterFxConstantsGpu) == 48 + 352 * kMaxWaterBodies);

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

/// Water fragment shader with the contact line (WATER_MENISCUS), compiled on first use. A separate
/// shader because even an untaken branch changes how the driver rounds the rest of the water.
struct WaterMeniscusVariant {
    rhi::ShaderHandle vs{}; ///< `wet` only
    rhi::ShaderHandle fs{};
    rhi::PipelineHandle pso{};
    bool failed = false;
};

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
inline constexpr u32 kWaterFlagBounded = 16u;
inline constexpr u32 kWaterFlagFoamPersist = 32u; ///< 2.5-B3: slope_div.y holds the persistent Jacobian
inline constexpr u32 kWaterFlagRipple = 64u;      ///< interactive ripple field bound at 22

inline constexpr u32 kMaxRippleContacts = 32u;

/// cbuffer RippleConstants (shaders/pbr/water_ripple.slang).
struct alignas(16) WaterRippleConstantsGpu {
    std::array<i32, 4> shift_count{};
    std::array<f32, 4> grid{};
    std::array<f32, 4> sim{};
    std::array<f32, 4> look{};
    std::array<f32, 4> sun_ray{};
    std::array<f32, 4> rect{};
    std::array<f32, 4> disc{};
    std::array<std::array<f32, 4>, 2u * kMaxRippleContacts> contacts{};
};
static_assert(sizeof(WaterRippleConstantsGpu) == 112 + 32 * kMaxRippleContacts);

/// Interactive ripple grid (water_ripple.cpp); textures exist once a body asked for ripples.
struct WaterRippleState {
    std::array<rhi::ShaderHandle, 4> cs{}; ///< step, resolve, light x, light z
    std::array<rhi::ComputePipelineHandle, 4> pso{};
    std::array<rhi::TextureHandle, 2> state{}; ///< RG32F height, velocity (ping-pong)
    u32 current = 0;
    rhi::TextureHandle field{};
    std::array<rhi::TextureHandle, 2> sums{};
    rhi::TextureHandle light{};
    u32 side = 0;
    f32 cell = 0.0f;
    f32 level = 0.0f;
    u32 stepped_body = 0;
    std::array<i64, 2> corner{}; ///< world cell of texel (0, 0)
    PbrWaterRippleFrame frame{};
    bool pending = false;      ///< `frame` not consumed yet
    bool active = false;       ///< not calm
    bool ready = false;        ///< `field` holds this run's ripples
    bool reset = false;        ///< the next step starts from still water
    bool light_ready = false;
    f32 quiet_s = 0.0f;        ///< time since the last contact
    f32 step_debt = 0.0f;      ///< fixed steps owed
    Vec2 slant{0.0f};
    u32 last_steps = 0;
    u64 total_steps = 0;
};

/// cbuffer FftConstants (shaders/pbr/water_fft_*.slang).
struct alignas(16) WaterFftConstantsGpu {
    std::array<f32, 4> lengths_time{}; // xyz: cascade lengths (m), w: wrapped wave clock (s)
    std::array<f32, 4> params{};       // x: wave speed scale, y: FFT axis (0 rows, 1 columns), z: choppiness,
                                       // w: foam persistence (-1 off, 0 reset, (0, 1] per-frame relax keep)
    std::array<f32, 4> weather{1.0f, 0.0f, 0.0f, 0.0f}; // x: item 181 amplitude scale of h(k, t)
};
static_assert(sizeof(WaterFftConstantsGpu) == 48);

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
    f32 foam_time = -1.0f;      ///< 2.5-B3 wave clock of the last persistent-foam update (-1 = none yet)
};

/// Ocean pipeline, depth snapshot and the FFT backend textures.
struct WaterPassState {
    WaterFftState fft{};
    WaterRippleState ripple{};
    WaterSplashState splash{};
    rhi::ShaderHandle vs{};
    rhi::ShaderHandle fs{};
    rhi::PipelineHandle pso{};
    rhi::TextureHandle depth_copy{};   ///< D32 snapshot of the opaque depth the shader reads
    rhi::TextureHandle fallback_fft{}; ///< 2-slice RGBA16F zero array bound while waves are Gerstner
    std::optional<PbrWaterData> data; ///< primary body: also drives shore wetness and caustics
    std::vector<PbrWaterData> extra;  ///< further bodies (lakes), drawn after `data`
    std::vector<WaterFftState> extra_fft; ///< FFT textures of `extra[i]` (pipelines live in `fft`)
    u32 last_patch_count = 0;
    std::array<WaterReflectionVariant, 2> variants{}; ///< kWaterVariantPlanar, kWaterVariantRt
    std::array<WaterMeniscusVariant, 3> meniscus{};   ///< by reflection variant, kWaterVariantNone = SSR
    WaterMeniscusVariant wet{};                       ///< wet band on solids standing in the water (fs_wet)
    std::function<PbrRayScene()> ray_scene;
    bool inject_variant_failure = false;
    bool warned_rt = false;
};

/// Terrain shoreline wetness constants (TerrainConstants wet0/wet1); zero without water.
[[nodiscard]] std::array<std::array<f32, 4>, 2> water_wet_constants(const std::optional<PbrWaterData>& water) noexcept;

/// Deferred caustic constants of `primary` then `extra` (bodies with caustics off are left out; none =
/// lighting bit-identical). `fft_ready`: the primary's FFT slope_div texture is resolved and bound.
/// `ripple`: the grid whose bed light is bound, null = none.
[[nodiscard]] WaterFxConstantsGpu water_fx_constants(const std::optional<PbrWaterData>& primary,
                                                     std::span<const PbrWaterData> extra, bool fft_ready,
                                                     const WaterRippleState* ripple) noexcept;

/// True when `w` covers a finite region (bounds_xz rectangle and/or disc).
[[nodiscard]] bool water_bounded(const PbrWaterData& w) noexcept;
/// The region as shader vectors: rect (zero = unbounded) and disc (center xz, radius, softness).
[[nodiscard]] std::array<std::array<f32, 4>, 2> water_region(const PbrWaterData& w) noexcept;

/// Wave clock wrapped into [0, water::kRepeatSeconds).
[[nodiscard]] f32 wrapped_water_time(f32 t) noexcept;

} // namespace yr::render::pbr_detail
