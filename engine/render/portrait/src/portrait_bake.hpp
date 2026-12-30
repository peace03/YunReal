#pragma once

#include "portrait_gpu.hpp"
#include "portrait_package.hpp"

namespace yr::render::portrait {

inline constexpr u32 kSkinMapSize = 2048; ///< texels on each side for 400 mm of UV space
inline constexpr u32 kSkinMapMips = 12;

/// Generated once per head: everything the skin shader looks up in "cloth" millimetres.
struct SkinMaps {
    rhi::TextureHandle height; ///< r16f, 8 layers: 4 crease quarters, relief, pores and micro lines, ears, eyelids
    rhi::TextureHandle colour; ///< rgba8, 3 layers: base colour, two parameter layers
    rhi::BufferHandle nodes;   ///< cell centres, their tiles, dome table
    rhi::BufferHandle cells;   ///< 16-byte cell records
};

/// Runs the generator shaders of "Nobody" (EddizEge/nobody, MIT) in the original order.
[[nodiscard]] Result<SkinMaps> bake_skin_maps(PortraitGpu& gpu, const PortraitPackage& package);

} // namespace yr::render::portrait
