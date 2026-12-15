#pragma once

// Cheap-fake VFX ①: flipbook cards baked by the engine from a 2D fluid simulation (Stam 1999
// "Stable Fluids": semi-Lagrangian advection, buoyancy, vorticity confinement, pressure projection).
// The bake runs once on the CPU when a recipe layer asks for it; playing it back costs one textured
// card per particle instead of hundreds of overlapping sprites.

#include "yunreal/core/result.hpp"
#include "yunreal/core/types.hpp"

#include <array>
#include <string_view>
#include <vector>

namespace yr::render {

/// Flipbook sources the engine can bake (index + 1 is the GPU source id; 0 = no flipbook).
inline constexpr std::array<std::string_view, 2> kVfxFlipbookSources{"fire", "smoke"};
inline constexpr u32 kVfxFlipbookGrid = 8;                                  ///< frames per atlas row / column
inline constexpr u32 kVfxFlipbookFrames = kVfxFlipbookGrid * kVfxFlipbookGrid; ///< 64 looping frames
/// Motion vectors are stored as 0.5 + d / (2 * kVfxFlipbookMaxMotion) (d = cell-uv shift per frame).
inline constexpr f32 kVfxFlipbookMaxMotion = 0.08f;

/// One baked source: kVfxFlipbookGrid^2 cells of `cell_px`^2, row-major from the top-left, each
/// cell's image upright (row 0 = top). RGBA8 per texel: R = heat (fire) or self-shadowed shade
/// (smoke), G = opacity, B/A = motion to the next frame (cell uv, see kVfxFlipbookMaxMotion).
/// The 64 frames loop: the last frames are cross-faded into the first.
struct VfxFlipbookImage {
    u32 cell_px = 0;
    u32 width = 0;  ///< cell_px * kVfxFlipbookGrid
    u32 height = 0;
    std::vector<u8> rgba;
};

/// Deterministic bake (same source, size and seed -> same bytes). `cell_px` in [16, 256].
[[nodiscard]] Result<VfxFlipbookImage> bake_vfx_flipbook(std::string_view source, u32 cell_px, u32 seed);

/// Process-wide cache of bake_vfx_flipbook (a scene with 20 fires bakes once).
[[nodiscard]] Result<const VfxFlipbookImage*> cached_vfx_flipbook(std::string_view source, u32 cell_px, u32 seed);

} // namespace yr::render
