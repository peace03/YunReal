#pragma once

#include "yunreal/asset/image_io.hpp"
#include "yunreal/core/result.hpp"
#include "yunreal/core/types.hpp"

#include <filesystem>
#include <span>
#include <vector>

namespace yr::asset {

/// Block-compressed formats of the runtime: 4x4 blocks of 16 bytes.
enum class BcFormat : u8 {
    BC5Unorm,  ///< two channels (tangent-space normal XY)
    BC7Unorm,
    BC7Srgb,
};

struct BcImage {
    BcFormat format = BcFormat::BC7Unorm;
    u32 width = 0;
    u32 height = 0;
    std::vector<std::vector<u8>> mips; ///< level 0 first, tightly packed block rows
};

struct DdsInfo {
    BcFormat format = BcFormat::BC7Unorm;
    u32 width = 0;
    u32 height = 0;
    u32 mip_levels = 1;
};

inline constexpr usize kDdsHeaderBytes = 148; ///< magic + DDS_HEADER + DDS_HEADER_DXT10

/// Largest accepted sum of all mips (the MCP asset size limit).
inline constexpr u64 kMaxDdsPayloadBytes = 256ull * 1024ull * 1024ull;

/// Length of the full mip chain: at most 32, 0 for an empty extent.
[[nodiscard]] u32 max_mip_levels(u32 width, u32 height) noexcept;

/// Bytes of one mip level (partial blocks count as whole ones). 0 for a level outside the chain;
/// saturates at the u64 maximum instead of wrapping.
[[nodiscard]] u64 bc_level_bytes(u32 width, u32 height, u32 level) noexcept;

/// Validates a DDS (DX10 header, 2D, one slice, BC5/BC7) from its first kDdsHeaderBytes bytes and
/// the size of the whole file, which must hold exactly the declared mips, at most
/// kMaxDdsPayloadBytes of them.
[[nodiscard]] Result<DdsInfo> parse_dds_header(std::span<const u8> header, u64 file_size);
[[nodiscard]] Result<BcImage> parse_dds(std::span<const u8> bytes);
[[nodiscard]] Result<BcImage> load_dds(const std::filesystem::path& path);
/// Header-only check of a file on disk.
[[nodiscard]] Result<DdsInfo> probe_dds(const std::filesystem::path& path);
[[nodiscard]] std::vector<u8> write_dds(const BcImage& image);

/// Offline encoder: full mip chain of `base`. BC5 keeps the red/green of renormalized normals;
/// BC7 uses mode 6 only (one subset, RGBA) with sRGB-correct mips for BC7Srgb.
/// ponytail: mode 6 is fast and decent, not the best quality; use an external encoder for final art.
/// `unit_normals` = false stores red and green of BC5 as they are (two data channels, no normal).
[[nodiscard]] BcImage compress_bc(const ImageRgba8& base, BcFormat format, bool mips = true, bool unit_normals = true);

} // namespace yr::asset
