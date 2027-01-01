#pragma once

#include "portrait_gpu.hpp"
#include "portrait_package.hpp"

namespace yr::render::portrait {

inline constexpr u32 kSkinMapSize = 2048;
inline constexpr u32 kSkinMapMips = 12;

/// Buffers and textures of one bake; the destructor releases them.
class BakeScratch {
public:
    explicit BakeScratch(PortraitGpu& gpu) : gpu_(gpu) {}
    ~BakeScratch() {
        for (const auto b : buffers_) gpu_.release(b);
        for (const auto t : textures_) gpu_.release(t);
    }
    BakeScratch(const BakeScratch&) = delete;
    BakeScratch& operator=(const BakeScratch&) = delete;

    rhi::BufferHandle keep(rhi::BufferHandle b) { return buffers_.emplace_back(b); }
    rhi::TextureHandle keep(rhi::TextureHandle t) { return textures_.emplace_back(t); }

private:
    PortraitGpu& gpu_;
    std::vector<rhi::BufferHandle> buffers_;
    std::vector<rhi::TextureHandle> textures_;
};

/// Reads an entry; a failure sticks to `gpu` and gives a tiny array of zeros.
[[nodiscard]] PackageArray read_entry(PortraitGpu& gpu, const PortraitPackage& package, std::string_view name);
/// Uploads a (layers, height, width, channels) entry.
[[nodiscard]] rhi::TextureHandle entry_texture(PortraitGpu& gpu, const PortraitPackage& package, std::string_view name, rhi::Format format,
                                               bool volume = false);

/// 3D skin cells: one node per texel (place, pore size and depth), tile numbers, then the records of the used 32 x 32 tiles.
struct SkinCells {
    rhi::BufferHandle nodes, records;
    rhi::BufferHandle pore_list; ///< node numbers of the pores, for the pore relief of the skin maps
    u32 pores = 0;
};
/// Grows the cells on the GPU from the entry `fields` (first five layers of the skin fields) and "cell_tiles". Uses gpu.table.
/// A person's own cells also start from the measured "follicles" and carry the dome table behind the tile numbers.
[[nodiscard]] SkinCells bake_skin_cells(PortraitGpu& gpu, const PortraitPackage& package, std::string_view fields, u32 seed);

struct SkinMaps {
    rhi::TextureHandle height; ///< 8 layers of r16f: 4 wrinkle quarters, relief, pores, ears, eyelids
    rhi::TextureHandle colour; ///< 3 layers of rgba8: colour, parameter tiles and wrinkle moments, portrait offsets
};
/// Draws the maps with the generators of the original, over the relief of `cells`.
[[nodiscard]] Result<SkinMaps> bake_skin_maps(PortraitGpu& gpu, const PortraitPackage& package, const SkinCells& cells);

/// The same maps in about a sixth of the memory; read by skin_maps.slang under YR_COMPACT.
struct CompactSkinMaps {
    rhi::TextureHandle height_coarse; ///< r16f, mips 2.. of `height`
    rhi::TextureHandle height_fine;   ///< BC5, two layers per slice: mips 0 and 1 minus the coarse map, then zero
    rhi::BufferHandle height_scale;   ///< uniform, 8 floats: millimetres of the largest rest per layer
    rhi::TextureHandle colour;        ///< BC7, layer 0 of `colour`
    rhi::TextureHandle moment;        ///< BC7, wrinkle moments
    rhi::TextureHandle parameters;    ///< BC7, the eight parameter tiles
    rhi::TextureHandle blocks;        ///< rgba8, two blocks that need exact texels
};
/// Reads the full maps back, writes the compact ones and releases the full ones.
[[nodiscard]] CompactSkinMaps compact_skin_maps(PortraitGpu& gpu, const SkinMaps& maps);
/// Block-compressed copy of a (layers, height, width, 4) entry of bytes. BC5 takes (2, height, width, 1): one slice, a layer per channel.
[[nodiscard]] rhi::TextureHandle compressed_entry(PortraitGpu& gpu, const PortraitPackage& package, std::string_view name, rhi::Format format);

} // namespace yr::render::portrait
