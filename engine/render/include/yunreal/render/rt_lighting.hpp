#pragma once

#include "yunreal/core/result.hpp"
#include "yunreal/core/types.hpp"
#include "yunreal/render/pbr_passes.hpp"
#include "yunreal/render/render_graph.hpp"
#include "yunreal/render/soft_ray_scene.hpp"
#include "yunreal/rhi/rhi_device.hpp"

#include <array>
#include <functional>
#include <memory>
#include <optional>

namespace yr::render {

/// 2026 lighting (item 174) A: DDGI-style probe GI (Majercik et al. 2019, JCGT 8(2)). Camera-centred
/// scrolling 3D probe grid in kProbeCascades cascades (spacing x4 each), irradiance + Chebyshev
/// distance moments per probe in octahedral atlases, rays traced against the RT scene (TLAS meshes +
/// terrain heightfield), hysteresis blending, no bake. enabled = false records nothing.
enum class ProbeGiMethod : u32 {
    Probes = 0,    ///< DDGI probe cascades (default)
    HashCache = 1, ///< comparison path: world-space surface hash radiance cache (no probes)
};

struct ProbeGiSettings {
    bool enabled = false;
    ProbeGiMethod method = ProbeGiMethod::Probes;
    f32 spacing_m = 2.0f;        ///< cascade 0 probe spacing; cascade c uses spacing_m * 4^c
    u32 rays_per_probe = 64;     ///< 32 .. 128 (rounded to a multiple of 32)
    u32 update_period = 2;       ///< each probe is retraced every update_period frames (1 .. 8)
    f32 hysteresis = 0.95f;      ///< history weight of the probe blend
    f32 intensity = 1.0f;        ///< scale of the probe irradiance
    f32 max_ray_distance_m = 120.0f;
    /// ECR-G14 look controls (defaults = unchanged): albedo scale of terrain ray hits, irradiance
    /// tint, and the 0-1 blend back toward the IBL irradiance in deferred lighting.
    f32 ground_bounce = 1.0f;
    std::array<f32, 3> tint{1.0f, 1.0f, 1.0f};
    f32 ibl_mix = 0.0f;
    [[nodiscard]] bool operator==(const ProbeGiSettings&) const noexcept = default;
};

/// 2026 lighting B: ReSTIR DI (Bitterli et al. 2020) over every PointLight: per-pixel RIS from a
/// screen-tile light list, temporal + spatial reservoir reuse, one shadow ray per pixel (TLAS +
/// terrain), temporal accumulation + edge-aware a-trous denoise. Replaces the deferred point-light
/// loop (unshadowed) while enabled; enabled = false records nothing.
struct ManyLightsSettings {
    bool enabled = false;
    u32 candidates = 8;          ///< RIS candidates per pixel (1 .. 32)
    u32 spatial_samples = 3;     ///< spatial reuse neighbours (0 = off)
    bool temporal_reuse = true;
    bool shadows = true;         ///< false = unshadowed (validation / comparison)
    u32 atrous_iterations = 2;   ///< 0 .. 4 (0 = temporal accumulation only)
    [[nodiscard]] bool operator==(const ManyLightsSettings&) const noexcept = default;
};

/// Terrain heightfield the RT lighting traces (world = origin + (x, height, z)); textures owned by the caller.
struct RtLightingTerrain {
    rhi::TextureHandle heights{};          ///< R32_FLOAT, meters
    rhi::TextureHandle splatmap0{};        ///< RGBA8 weights of layers 0-3 (invalid = layer 0 only)
    rhi::TextureHandle layer_albedo{};     ///< Texture2DArray rgb albedo (invalid = albedo below)
    rhi::TextureHandle macro_albedo{};     ///< optional; wins over the layers
    std::array<f32, 3> origin{0.0f, 0.0f, 0.0f};
    u32 width = 0;
    u32 depth = 0;
    f32 spacing_m = 1.0f;
    u32 layer_count = 1;
    std::array<f32, 3> albedo{0.25f, 0.22f, 0.18f};
};

struct RtLightingStats {
    u32 probes = 0;          ///< probes in all cascades
    u32 probe_rays = 0;      ///< rays traced by the probes per frame (scheduled probes x rays)
    u32 lights = 0;          ///< point lights fed to ReSTIR DI
    bool probe_gi_active = false;
    bool many_lights_active = false;
};

/// Records the probe GI and ReSTIR DI passes before "deferred_lighting" (they write
/// "rt_lighting_token", which PbrPipeline::set_external_lighting makes deferred_lighting read) and
/// owns their persistent textures. Needs ray query and the RT scene of RtGiPipeline (rt_accel_build).
/// Phase G4-c: initialize(software_trace = true) runs the probe GI (Probes method only, no ReSTIR DI)
/// without ray query, tracing the compute BVH given by set_soft_scene.
class RtLightingPipeline {
public:
    RtLightingPipeline();
    ~RtLightingPipeline();
    RtLightingPipeline(const RtLightingPipeline&) = delete;
    RtLightingPipeline& operator=(const RtLightingPipeline&) = delete;
    RtLightingPipeline(RtLightingPipeline&&) noexcept;
    RtLightingPipeline& operator=(RtLightingPipeline&&) noexcept;

    [[nodiscard]] Result<void> initialize(rhi::IRhiDevice& device, bool reversed_z = true,
                                          bool software_trace = false);
    [[nodiscard]] bool software_trace() const noexcept;
    /// Software trace only: the scene of the next frames (instance_count 0 = terrain and sky only).
    void set_soft_scene(const SoftRayBuffers& scene) noexcept;
    [[nodiscard]] bool initialized() const noexcept;
    void set_terrain(std::optional<RtLightingTerrain> terrain) noexcept;
    void set_environment(const IblResources& ibl) noexcept;
    /// Creates/resizes the frame's textures and returns what deferred_lighting reads (invalid
    /// handles for disabled features).
    [[nodiscard]] Result<PbrExternalLighting> prepare(rhi::IRhiDevice& device, u32 width, u32 height,
                                                      const ProbeGiSettings& probe_gi,
                                                      const ManyLightsSettings& many_lights);
    /// `scene` is called while the passes record (after rt_accel_build); an invalid TLAS skips the
    /// frame's tracing (the deferred pass then sees last frame's results).
    [[nodiscard]] Result<void> register_with_rdg(RenderGraph& graph, const PbrCameraData& camera,
                                                 const PbrLightData& lights,
                                                 std::function<PbrRayScene()> scene);
    [[nodiscard]] RtLightingStats stats() const noexcept;
    void destroy(rhi::IRhiDevice& device);

    struct Impl;

private:
    std::unique_ptr<Impl> impl_;
};

} // namespace yr::render
