// Item 213: Transvoxel tables from the pinned upstream file (cmake/Dependencies.cmake, Transvoxel).
#include "transvoxel_tables.hpp"

#ifndef YR_TRANSVOXEL_TABLES
#error "YR_TRANSVOXEL_TABLES (path of the upstream Transvoxel.cpp) must come from Transvoxel::tables"
#endif

namespace yr::voxel::tv {

namespace upstream {
#ifdef _MSC_VER
#pragma warning(push, 0)
#endif
#include YR_TRANSVOXEL_TABLES
#ifdef _MSC_VER
#pragma warning(pop)
#endif
} // namespace upstream

u8 regular_cell_class(u32 case_code) noexcept { return upstream::regularCellClass[case_code & 0xFFu]; }

CellGeometry regular_cell_data(u32 cell_class) noexcept {
    const auto& d = upstream::regularCellData[cell_class & 0x0Fu];
    return {.vertex_count = static_cast<u32>(d.GetVertexCount()),
            .triangle_count = static_cast<u32>(d.GetTriangleCount()),
            .indices = d.vertexIndex};
}

u16 regular_vertex_data(u32 case_code, u32 vertex) noexcept {
    return upstream::regularVertexData[case_code & 0xFFu][vertex % 12u];
}

u8 transition_cell_class(u32 case_code) noexcept { return upstream::transitionCellClass[case_code & 0x1FFu]; }

CellGeometry transition_cell_data(u32 cell_class) noexcept {
    const auto& d = upstream::transitionCellData[cell_class & 0x7Fu];
    return {.vertex_count = static_cast<u32>(d.GetVertexCount()),
            .triangle_count = static_cast<u32>(d.GetTriangleCount()),
            .indices = d.vertexIndex};
}

u16 transition_vertex_data(u32 case_code, u32 vertex) noexcept {
    return upstream::transitionVertexData[case_code & 0x1FFu][vertex % 12u];
}

} // namespace yr::voxel::tv
