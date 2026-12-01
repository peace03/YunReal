#pragma once

#include "yunreal/core/result.hpp"
#include "yunreal/core/types.hpp"

#include <string>
#include <vector>

namespace yr::asset {

struct ImageRgba8 {
    u32 width = 0;
    u32 height = 0;
    std::vector<u8> pixels;
};

[[nodiscard]] Result<ImageRgba8> load_image_rgba8(const std::string& path);
/// Full mip chain (level 0 = `base`) down to 1x1 with a 2x2 box filter. `srgb` averages in
/// linear space so colour textures do not darken toward the smaller levels.
[[nodiscard]] std::vector<ImageRgba8> generate_mip_chain(const ImageRgba8& base, bool srgb);

[[nodiscard]] Result<void> write_png_rgba8(const std::string& path, const ImageRgba8& image);
[[nodiscard]] Result<void> write_hdr_rgba32f(const std::string& path,
                                             u32 width,
                                             u32 height,
                                             const std::vector<f32>& rgba_floats);

} // namespace yr::asset
