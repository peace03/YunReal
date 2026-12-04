#pragma once
// `yunreal_cli vt build`: an image -> `.yun.vt` SVT page pack (Terrain.virtual_texture_pack), so
// packs are generated at build time instead of being committed.
#include "yunreal/core/result.hpp"
#include "yunreal/core/types.hpp"

#include <filesystem>
#include <span>
#include <string_view>

namespace yr::cli {

struct VtBuildReport {
    u32 source_width = 0;
    u32 source_height = 0;
    u32 virtual_size = 0;
    u32 mip_count = 0;
    u32 page_count = 0;
    u64 bytes = 0;
};

/// Smallest valid virtual size (128 * 2^k) covering `w` x `h`; 0 past the 32768 limit.
[[nodiscard]] u32 default_vt_size(u32 w, u32 h) noexcept;

/// Loads `image` (sRGB color), resamples it to `virtual_size`^2 when it differs (0 = default_vt_size;
/// an image past 32768 then fails instead of shrinking) and writes the pack with sRGB-correct mips
/// to `out` via a temporary file (out == image is rejected). Memory: the whole mip chain, ~5.3 bytes
/// per texel of virtual_size^2 (16384^2 ~ 1.4 GB).
[[nodiscard]] Result<VtBuildReport> build_vt_from_image(const std::filesystem::path& image,
                                                        const std::filesystem::path& out, u32 virtual_size = 0);

/// `yunreal_cli vt build <image> --out <pack.yun.vt> [--size <128*2^k>]`; returns a process exit code.
int handle_vt(std::span<std::string_view> args);

} // namespace yr::cli
