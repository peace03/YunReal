#pragma once

// Item 205 (Phase D1-c): shared between forensic_renderer.cpp and forensic_overlay_build.cpp.

#include "yunreal/forensics/forensic_renderer.hpp"

#include <array>
#include <vector>

namespace yr::forensics::detail {

/// Matches OverlayQuad in shaders/forensics/forensic_overlay.slang (64 B).
struct OverlayQuadGpu {
    std::array<f32, 4> a{};
    std::array<f32, 4> b{};
    std::array<f32, 4> color{};
    std::array<u32, 4> meta{};
};
static_assert(sizeof(OverlayQuadGpu) == 64);

inline constexpr u32 kQuadGlyph = 0u;
inline constexpr u32 kQuadPanel = 1u;
inline constexpr u32 kQuadSegment = 2u;
inline constexpr u32 kMaxOverlayQuads = 8192u;

struct OverlayBuildStats {
    u32 segments = 0;
    u32 glyphs = 0;
};

/// Projects the frame's trajectories and labels with `view_proj` (unjittered) / `view` into
/// pixel-space quads (near-plane clipped, behind-camera labels skipped). At most kMaxOverlayQuads.
[[nodiscard]] std::vector<OverlayQuadGpu> build_overlay_quads(const ForensicFrame& frame, const asset::MsdfAtlas& atlas,
                                                              const Mat4& view_proj, const Mat4& view, u32 width,
                                                              u32 height, OverlayBuildStats& stats);

} // namespace yr::forensics::detail
