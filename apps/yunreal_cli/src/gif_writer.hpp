#pragma once

#include "yunreal/asset/image_io.hpp"
#include "yunreal/core/result.hpp"

#include <span>
#include <string>
#include <vector>

namespace yr::cli {

/// Fixed 6x6x6 RGB palette index (r * 36 + g * 6 + b) with 4x4 ordered dithering: deterministic and
/// shared by every frame, so animations do not flicker from per-frame palettes.
[[nodiscard]] std::vector<u8> quantize_rgb666(const asset::ImageRgba8& image);

/// GIF LZW code stream (8-bit minimum code size, clear/EOI included, no sub-block framing).
[[nodiscard]] std::vector<u8> gif_lzw_encode(std::span<const u8> indices);

/// Looping GIF89a of same-sized frames; `delay_cs` is the per-frame delay in 1/100 s.
[[nodiscard]] Result<std::vector<u8>> encode_gif(std::span<const asset::ImageRgba8> frames, u16 delay_cs);
[[nodiscard]] Result<void> write_gif(const std::string& path, std::span<const asset::ImageRgba8> frames, u16 delay_cs);

} // namespace yr::cli
