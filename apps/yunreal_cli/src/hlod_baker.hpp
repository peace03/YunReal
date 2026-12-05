#pragma once
// ECR-G09 offline HLOD baker: merges each World Partition cell's meshes into one simplified mesh
// with a base-color atlas for its opaque materials (alpha-tested materials sample their source
// textures), writing `<cells_dir>/hlod/hlod_<x>_<z>.glb`, `hlod_<x>_<z>[_<n>].png` and the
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
    u32 tile_size = 256;         ///< atlas texels per source texture (incl. edge padding)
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
};

struct HlodBakeReport {
    std::string manifest;
    std::vector<HlodCellReport> cells;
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

/// Writes one `tile`-sized square at (ox, oy) of `atlas`: `src` (prefiltered through its mip chain)
/// times `factor` (linear), inside a `pad`-texel clamped border. Alpha is 255 when `cutoff` is 0,
/// else 0/255 by `cutoff`: binary alpha keeps the runtime's coverage-preserving mips switched on.
void write_tile(asset::ImageRgba8& atlas, u32 ox, u32 oy, u32 tile, u32 pad, const asset::ImageRgba8& src,
                std::array<f32, 4> factor, f32 cutoff);

/// One GLB primitive: `count` indices from `first`, with its own material sampling `image_uri`.
struct GlbPrimitive {
    u32 first = 0;
    u32 count = 0;
    std::string image_uri; ///< relative to the GLB
    std::array<f32, 4> base_color_factor{1.0f, 1.0f, 1.0f, 1.0f};
    f32 metallic = 0.0f;
    f32 roughness = 1.0f;
    f32 alpha_cutoff = 0.0f; ///< > 0: alphaMode MASK
    bool repeat = false;     ///< sampler wrap: repeat (source texture) or clamp (baked atlas)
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
