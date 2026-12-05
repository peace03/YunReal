#pragma once
// ECR-G09 offline HLOD baker: merges each World Partition cell's meshes into one simplified mesh
// with one base-color atlas holding its own mip chain, writing `<cells_dir>/hlod/hlod_<x>_<z>.glb`,
// `hlod_<x>_<z>.mips<N>.png` (asset::pack_mip_strip) and the
// `hlod.manifest.json` the runtime streamer reads.

#include "yunreal/asset/image_io.hpp"
#include "yunreal/core/result.hpp"
#include "yunreal/core/types.hpp"

#include <array>
#include <filesystem>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace yr::cli {

struct HlodBakeOptions {
    std::filesystem::path scene; ///< scene holding the WorldPartition entity
    u32 tile_size = 64;          ///< atlas texels per source texture (power of two; cell kCellTiles x wide);
                                 ///< halved per cell (with a warning) while the atlas row exceeds max_atlas_size
    u32 max_atlas_size = 4096;   ///< larger atlases are an error
    f32 ratio = 0.25f;           ///< target triangle fraction after simplification (opaque triangles)
    f32 masked_ratio = 1.0f;     ///< same for alpha-tested/blended triangles; 1 keeps them all
};

struct HlodCellReport {
    std::array<i32, 2> cell{0, 0};
    std::string hlod_mesh; ///< scene-relative key written to the manifest
    u32 source_triangles = 0;
    u32 triangles = 0;
    u32 textures = 0;
    std::array<u32, 2> atlas{0, 0}; ///< first baked image (the opaque atlas when the cell has one)
    u32 primitives = 0;             ///< GLB primitives = proxy draws per pass
    u32 tile_size = 0;              ///< tile actually used (below the option when the row had to shrink)
};

struct HlodBakeReport {
    std::string manifest;
    std::vector<HlodCellReport> cells;
    std::vector<std::string> warnings; ///< non-fatal: shrunk tiles, ignored metallic-roughness textures
};

/// Bakes every `cell_<x>_<z>.yun.cell.json` of the scene's partition. Nothing is written unless
/// every cell bakes. Same inputs give byte-identical outputs.
[[nodiscard]] Result<HlodBakeReport> bake_hlod(const HlodBakeOptions& options);

/// `yunreal_cli hlod bake --scene <path> ...`; returns a process exit code.
int handle_hlod(std::span<std::string_view> args);

namespace hlod_detail {
struct BakeVertex {
    std::array<f32, 3> p{};
    std::array<f32, 3> n{};
    std::array<f32, 2> uv{}; ///< tile-local [0, 1] until the atlas layout is known
};
static_assert(sizeof(BakeVertex) == 32, "welded byte-wise: no padding");

/// Atlas cell width in tiles (odd): the tile repeats across the cell and UVs map to the middle copy,
/// so filter taps up to (kCellTiles - 1) / 2 tiles off the tile still read the same texture.
inline constexpr u32 kCellTiles = 3;

/// Writes `src` times `factor` (linear) into cell `cx` of every level of a one-row atlas; cells are
/// kCellTiles*`tile` x `tile` texels at level 0. Level L holds the source's own runtime mip
/// (generate_mip_chain, so the same colour and alpha coverage) for a tile of tile>>L texels. The row
/// is one tile high, so the repeat sampler wraps V inside the tile like the source; U repeats the
/// tile across the cell (see kCellTiles). Alpha is 255 when `cutoff` is 0, else remapped so `cutoff` lands on the
/// atlas material's `atlas_cutoff` (kept as is when they are equal: same bilinear alpha test).
void write_tile(std::span<asset::ImageRgba8> levels, u32 cx, u32 tile, const asset::ImageRgba8& src,
                std::array<f32, 4> factor, f32 cutoff, f32 atlas_cutoff);

/// One GLB primitive: `count` indices from `first`, with its own material sampling `image_uri`.
struct GlbPrimitive {
    u32 first = 0;
    u32 count = 0;
    std::string image_uri; ///< relative to the GLB
    std::string mr_uri;    ///< optional metallicRoughnessTexture (G roughness, B metallic), relative too
    std::array<f32, 4> base_color_factor{1.0f, 1.0f, 1.0f, 1.0f};
    f32 metallic = 0.0f;
    f32 roughness = 1.0f;
    f32 alpha_cutoff = 0.0f; ///< > 0: alphaMode MASK
    bool double_sided = false;
};
/// GLB lengths are u32 and the merged mesh uses u32 indices: false when either would overflow.
[[nodiscard]] constexpr bool fits_glb(u64 vertex_count, u64 index_count, u64 json_bytes) {
    constexpr u64 kMax = 0xFFFFFFFFull;
    if (vertex_count >= kMax || index_count >= kMax || json_bytes >= kMax) return false;
    const u64 bin = vertex_count * sizeof(BakeVertex) + index_count * 4; // no u64 overflow below 2^32 each
    return 12 + 8 + (json_bytes + 3) + 8 + (bin + 3) <= kMax;
}

/// GLB 2.0 bytes: POSITION/NORMAL/TEXCOORD_0, u32 indices, one primitive per `prims` entry.
/// Fails when the result would not fit GLB's 32-bit lengths (fits_glb).
[[nodiscard]] Result<std::vector<u8>> encode_glb(std::span<const BakeVertex> verts, std::span<const u32> indices,
                                                 std::span<const GlbPrimitive> prims);
} // namespace hlod_detail

} // namespace yr::cli
