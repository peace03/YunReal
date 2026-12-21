// Item 213 (Phase E3): Terrain3D-style control map loader. A `.r32` file holds one little-endian
// uint32 per heightmap sample (row-major, width x depth): base layer = bits 27-31, overlay layer =
// 22-26, overlay blend = 14-21, hole = bit 2 (the renderer decodes it, see terrain_material.slang).
#include "runtime_internal.hpp"

#include <algorithm>
#include <bit>
#include <cstring>
#include <fstream>

namespace yr::runtime::detail {

Result<TerrainControlMap> load_terrain_control(const std::filesystem::path& scene_dir, const ecs::Terrain& terrain) {
    static_assert(std::endian::native == std::endian::little, "control maps are little-endian");
    const std::filesystem::path path = resolve_terrain_asset(scene_dir, terrain.control_map);
    std::ifstream in(path, std::ios::binary | std::ios::ate);
    if (!in) {
        return make_error(ErrorCode::NotFound, "Terrain.control_map not found: " + path_to_utf8(path));
    }
    const u64 expected = static_cast<u64>(terrain.heightmap_width) * terrain.heightmap_height * sizeof(u32);
    const auto size = static_cast<u64>(in.tellg());
    if (expected == 0u || size != expected) {
        return make_error(ErrorCode::InvalidArgument,
                          "Terrain.control_map must hold heightmap_width x heightmap_height uint32 (" +
                              std::to_string(expected) + " bytes, file has " + std::to_string(size) + ").");
    }
    TerrainControlMap out;
    out.texels.resize(static_cast<usize>(expected / sizeof(u32)));
    in.seekg(0);
    if (!in.read(reinterpret_cast<char*>(out.texels.data()), static_cast<std::streamsize>(expected))) {
        return make_error(ErrorCode::IoError, "Terrain.control_map read failed: " + path_to_utf8(path));
    }
    for (const u32 v : out.texels) {
        out.has_holes = out.has_holes || ((v >> 2u) & 1u) != 0u;
        out.max_layer = std::max({out.max_layer, v >> 27u, (v >> 22u) & 31u});
    }
    return out;
}

} // namespace yr::runtime::detail
