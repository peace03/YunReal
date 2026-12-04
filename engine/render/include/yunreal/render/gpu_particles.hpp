#pragma once

#include "yunreal/core/result.hpp"
#include "yunreal/core/types.hpp"
#include "yunreal/ecs/components.hpp"
#include "yunreal/render/pbr_passes.hpp"
#include "yunreal/render/render_graph.hpp"
#include "yunreal/rhi/rhi_device.hpp"

#include <array>
#include <memory>
#include <string>
#include <span>

namespace yr::render {

struct GpuParticlesDesc {
    u32 max_particles = 1u << 18;
    u32 max_emitters = 256;
    u64 seed = 42; // deterministic emission
    /// RDG texture the billboards are rendered into (RGBA16_FLOAT). Use "hdr_lit" to composite onto the PBR output.
    std::string output_resource = "particles_color";
    bool clear_output = true; ///< false = alpha-blend over the existing contents (RGB only, alpha kept).
    /// Read-only D32 depth the billboards are tested against ("depth" in the PBR graph); empty = no test.
    std::string depth_resource;
    bool reversed_z = false; ///< depth_resource uses Reversed-Z (near 1, far 0).
    /// Passes are declared before this pass when the graph has it ("taa": composite pre-TAA); empty = append.
    std::string insert_before;
};

struct GpuParticleEmitter {
    ecs::ParticleEmitter emitter;
    std::array<f32, 3> world_position{0.0f, 0.0f, 0.0f};
    /// Stable identity (e.g. entity id) that keeps this emitter's fractional spawn across frames
    /// when the emitter list changes; 0 = keyed by list position.
    u64 id = 0;
};

struct GpuParticleStats {
    u32 alive_estimate = 0; ///< CPU lifetime-tracked estimate of live particles (capped at max_particles).
    u32 emitters = 0;       ///< Enabled emitters submitted in the last register_with_rdg call.
};

/// GPU compute particles (emit -> simulate -> render) integrated through the RDG.
class GpuParticles {
public:
    GpuParticles();
    ~GpuParticles();

    GpuParticles(const GpuParticles&) = delete;
    GpuParticles& operator=(const GpuParticles&) = delete;
    GpuParticles(GpuParticles&&) noexcept;
    GpuParticles& operator=(GpuParticles&&) noexcept;

    [[nodiscard]] Result<void> initialize(rhi::IRhiDevice& device, const GpuParticlesDesc& desc = {});

    /// Registers emission, simulation and billboard render passes into the graph.
    [[nodiscard]] Result<void> register_with_rdg(RenderGraph& graph,
                                                 const PbrCameraData& camera,
                                                 std::span<const GpuParticleEmitter> emitters,
                                                 f32 dt);

    /// Kills every live particle and drops the spawn accounting (scene change, emitters re-lit).
    [[nodiscard]] Result<void> reset(rhi::IRhiDevice& device);

    [[nodiscard]] GpuParticleStats stats() const noexcept;
    void destroy(rhi::IRhiDevice& device);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace yr::render
