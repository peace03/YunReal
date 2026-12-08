#pragma once
// `yunreal_cli texture compress`: PNG/JPEG/TGA/BMP -> BC5 / BC7 DDS (DX10 header, full mip chain)
// for the material texture slots.
#include <span>
#include <string_view>

namespace yr::cli {

/// `yunreal_cli texture compress <image> --out <file.dds> --format bc7|bc7-srgb|bc5 [--no-mips]`;
/// returns a process exit code.
int handle_texture(std::span<std::string_view> args);

} // namespace yr::cli
