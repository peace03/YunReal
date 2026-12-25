#pragma once

// Phase I-4 per-object shader effects of the PBR passes (ecs::SurfaceFx): dissolve / reveal with a
// glowing edge, the fluid texture layer, stealth cloak and see-through silhouette. A draw whose
// material carries a PbrSurfaceFx uses the *_fx.slang pipelines, compiled on first use; every other
// draw keeps its pipeline, shader and constants.

#include "yunreal/core/types.hpp"
#include "yunreal/rhi/rhi_device.hpp"

#include <array>

namespace yr::render {

/// cbuffer SurfaceFxConstants of shaders/pbr/surface_fx.slang (field meanings there).
struct alignas(16) SurfaceFxConstantsGpu {
    std::array<f32, 16> object_from_world{1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f,
                                          0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f};
    std::array<f32, 4> mask{};
    std::array<f32, 4> noise{};
    std::array<f32, 4> axis{};
    std::array<f32, 4> eye{};
    std::array<f32, 4> edge{};
    std::array<f32, 4> fluid{};
    std::array<f32, 4> fluid_uv{1.0f, 1.0f, 0.0f, 0.0f};
    std::array<f32, 4> fluid_mode{};
    std::array<f32, 4> color_a{};
    std::array<f32, 4> color_b{};
    std::array<f32, 4> see{};
    std::array<f32, 4> see_window{};
    std::array<u32, 4> mode{};
};
static_assert(sizeof(SurfaceFxConstantsGpu) == 272);

struct PbrSurfaceFx {
    enum class Mode : u32 {
        Surface = 0,    ///< the object itself, opaque or blended
        Cloak = 1,      ///< the dissolved part, refracting the scene (transparent pass)
        SeeThrough = 2, ///< silhouette where something hides the object (transparent pass)
    };
    SurfaceFxConstantsGpu constants{};
    rhi::TextureHandle fluid{}; ///< Texture2DArray of FluidTextureCache; invalid = no fluid
    bool cuts_shadow = false;   ///< the shadow casters run the dissolve mask too
};

} // namespace yr::render
