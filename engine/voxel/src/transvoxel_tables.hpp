#pragma once

// Item 213: read-only access to Eric Lengyel's Transvoxel tables (MIT, github.com/EricLengyel/Transvoxel
// 51a494f, THIRD_PARTY_LICENSES.md). transvoxel_tables.cpp includes the upstream Transvoxel.cpp from
// the CPM download; no copy of the tables lives in this tree.

#include "yunreal/core/types.hpp"

namespace yr::voxel::tv {

struct CellGeometry {
    u32 vertex_count = 0;
    u32 triangle_count = 0;
    const u8* indices = nullptr; ///< 3 * triangle_count local vertex indices
};

/// Regular (Marching Cubes) cell: 8-bit case (bit i = corner i solid) -> class 0..15.
[[nodiscard]] u8 regular_cell_class(u32 case_code) noexcept;
[[nodiscard]] CellGeometry regular_cell_data(u32 cell_class) noexcept;
/// Low byte: edge corner indices (high nibble, low nibble); high byte: reuse data.
[[nodiscard]] u16 regular_vertex_data(u32 case_code, u32 vertex) noexcept;

/// Transition cell: 9-bit case -> class (bit 7: reversed winding, & 0x7F: class 0..55).
[[nodiscard]] u8 transition_cell_class(u32 case_code) noexcept;
[[nodiscard]] CellGeometry transition_cell_data(u32 cell_class) noexcept;
/// Low byte: sample indices 0x0..0xC of the edge (high nibble, low nibble); high byte: reuse data.
[[nodiscard]] u16 transition_vertex_data(u32 case_code, u32 vertex) noexcept;

} // namespace yr::voxel::tv
