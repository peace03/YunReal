#pragma once

#include "yunreal/core/result.hpp"
#include "yunreal/core/types.hpp"

#include <filesystem>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace yr::asset {

struct ImageRgba8 {
    u32 width = 0;
    u32 height = 0;
    std::vector<u8> pixels;
};

/// Linear float RGBA (4 floats per pixel, row-major, top row first).
struct HdrImage {
    u32 width = 0;
    u32 height = 0;
    std::vector<f32> pixels;
};

[[nodiscard]] Result<ImageRgba8> load_image_rgba8(const std::string& path);
/// Decodes an encoded image (PNG/JPEG/...) held in memory, e.g. a GLB-embedded texture.
[[nodiscard]] Result<ImageRgba8> load_image_rgba8_from_memory(std::span<const u8> encoded_bytes);
/// Decodes a Radiance `.hdr` (or any stb-decodable image) into linear RGBA32F.
[[nodiscard]] Result<HdrImage> load_hdr_rgba32f(const std::filesystem::path& path);
/// Full mip chain (level 0 = `base`) down to 1x1 with a 2x2 box filter. `srgb` averages in
/// linear space so colour textures do not darken toward the smaller levels.
[[nodiscard]] std::vector<ImageRgba8> generate_mip_chain(const ImageRgba8& base, bool srgb);
/// Precomputed mip chain in one image (the HLOD baker's atlases): level 0 on top, levels 1.. left
/// to right in a strip below it, so the image is W x (H + H/2). Every level halves exactly.
[[nodiscard]] ImageRgba8 pack_mip_strip(std::span<const ImageRgba8> chain);
/// Inverse of pack_mip_strip for `levels` levels; empty when the image does not hold them.
[[nodiscard]] std::vector<ImageRgba8> unpack_mip_strip(const ImageRgba8& packed, u32 levels);
/// Level count of a mip strip file named `<stem>.mips<N>.png`; 0 for any other name.
[[nodiscard]] u32 mip_strip_levels(std::string_view filename) noexcept;
/// Bilinear resample to `width` x `height` (texel centers aligned, edges clamped), channels
/// interpolated as stored. Meant for upscaling / mild size changes: no prefilter when shrinking.
[[nodiscard]] ImageRgba8 resize_rgba8(const ImageRgba8& src, u32 width, u32 height);
/// Block-compressed copy of `image`: BC1 (8 bytes per 4x4 block, rgb) or, with `alpha`, BC3 (16
/// bytes, rgba). Blocks row-major; edge blocks repeat the clamped edge texels.
[[nodiscard]] std::vector<u8> encode_bc(const ImageRgba8& image, bool alpha);

[[nodiscard]] Result<void> write_png_rgba8(const std::string& path, const ImageRgba8& image);
/// PNG bytes of `image` in memory (the caller writes them, e.g. atomically).
[[nodiscard]] Result<std::vector<u8>> encode_png_rgba8(const ImageRgba8& image);
[[nodiscard]] Result<void> write_hdr_rgba32f(const std::string& path,
                                             u32 width,
                                             u32 height,
                                             const std::vector<f32>& rgba_floats);

} // namespace yr::asset
