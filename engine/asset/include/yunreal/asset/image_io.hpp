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
[[nodiscard]] Result<void> write_png_rgba8(const std::string& path, const ImageRgba8& image);
[[nodiscard]] Result<void> write_hdr_rgba32f(const std::string& path,
                                             u32 width,
                                             u32 height,
                                             const std::vector<f32>& rgba_floats);

} // namespace yr::asset
