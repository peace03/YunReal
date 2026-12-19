#pragma once

// Item 181 weather particles: a fixed GPU budget of rain streaks, fog motes and wind-blown leaves
// in camera-centred boxes. One compute pass moves every particle and wraps it back into its box
// around the camera (the volume is recycled, nothing is spawned or killed), one draw renders the
// share the weather asks for. Cost does not depend on the weather beyond the drawn count.

#include "yunreal/core/result.hpp"
#include "yunreal/core/types.hpp"
#include "yunreal/render/pbr_passes.hpp"
#include "yunreal/render/render_graph.hpp"
#include "yunreal/rhi/rhi_device.hpp"

#include <array>
#include <memory>
#include <string>

namespace yr::render {

struct WeatherParticlesDesc {
    u32 rain_particles = 32768;
    u32 mote_particles = 8192;
    u32 leaf_particles = 1536;
    u64 seed = 181;
    /// RGBA16_FLOAT target the particles blend onto (premultiplied, alpha kept).
    std::string output_resource = "hdr_lit";
    /// D32 depth tested read-only (Reversed-Z when reversed_z).
    std::string depth_resource = "depth";
    bool reversed_z = true;
    /// Passes go before this pass when the graph has it (pre-TAA composite); else appended.
    std::string insert_before = "taa";
};

/// This frame's weather as the particles see it (weights from ecs::WeatherMix).
struct WeatherParticleFrame {
    f32 rain = 0.0f;
    f32 fog = 0.0f;
    f32 wind = 0.0f;
    f32 density = 1.0f; ///< 0-1 share of the budget
    std::array<f32, 3> wind_velocity_mps{0.0f, 0.0f, 0.0f};
    f32 dt = 0.0f;          ///< simulation step (0 = frozen)
    f32 time_seconds = 0.0f;
    f32 fog_density = 0.0f; ///< froxel fog extinction (m^-1): fades distant particles like the fog
    std::array<f32, 3> to_sun{0.0f, 1.0f, 0.0f};
    std::array<f32, 3> sun_radiance{0.0f, 0.0f, 0.0f};
    rhi::TextureHandle irradiance_cubemap{}; ///< IBL diffuse; invalid = nothing drawn
};

struct WeatherParticleStats {
    u32 rain = 0;  ///< drawn last frame
    u32 motes = 0;
    u32 leaves = 0;
    u32 capacity = 0; ///< simulated every frame
};

[[nodiscard]] constexpr bool weather_particles_wanted(const WeatherParticleFrame& f) noexcept {
    return f.density > 0.0f && (f.rain > 0.0f || f.fog > 0.0f || f.wind > 0.0f);
}

class WeatherParticles {
public:
    WeatherParticles();
    ~WeatherParticles();
    WeatherParticles(const WeatherParticles&) = delete;
    WeatherParticles& operator=(const WeatherParticles&) = delete;
    WeatherParticles(WeatherParticles&&) noexcept;
    WeatherParticles& operator=(WeatherParticles&&) noexcept;

    /// Compiles the pipelines and allocates the fixed buffers (scene activation; never per frame).
    [[nodiscard]] Result<void> initialize(rhi::IRhiDevice& device, const WeatherParticlesDesc& desc = {});
    [[nodiscard]] bool initialized() const noexcept;

    /// Adds "weather_particles_simulate" + "weather_particles_draw". Registers nothing (returns
    /// false) when the frame wants no particle or has no irradiance cubemap.
    [[nodiscard]] Result<bool> register_with_rdg(RenderGraph& graph, const PbrCameraData& camera,
                                                 const WeatherParticleFrame& frame);
    /// Re-scatters every particle around the camera on the next registered frame.
    void reset() noexcept;
    [[nodiscard]] WeatherParticleStats stats() const noexcept;
    void destroy(rhi::IRhiDevice& device);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace yr::render
