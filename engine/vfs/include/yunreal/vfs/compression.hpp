#pragma once

#include "yunreal/core/result.hpp"
#include "yunreal/core/types.hpp"

#include <span>
#include <string>
#include <vector>

namespace yr::vfs {

/// Standard GDeflate independent tile size (64 KiB, 32 interleaved bitstreams per tile).
inline constexpr u32 kGDeflateTileSize = 65536u;
inline constexpr u8 kGDeflateCodecId = 0x04u;
inline constexpr u32 kGDeflateStreamHeaderSize = 8u;

struct ZstdVersion {
    u32 major = 0;
    u32 minor = 0;
    u32 release = 0;
    u32 version_number = 0; ///< ZSTD_VERSION_NUMBER (major*10000 + minor*100 + release)
};

/// Returns the linked Zstd runtime version (guaranteed >= 1.6.0, CVE-2026-124851 fix).
[[nodiscard]] ZstdVersion zstd_runtime_version() noexcept;

/// Compresses bytes using Zstd >= 1.6.0 (BSD-3-Clause).
[[nodiscard]] Result<std::vector<u8>> zstd_compress(std::span<const u8> src, i32 level = 3);

/// Decompresses a Zstd frame and validates exact uncompressed size.
[[nodiscard]] Result<std::vector<u8>> zstd_decompress(std::span<const u8> src, u64 expected_uncompressed_size);

/// Describes one independent 64 KiB GDeflate tile inside a DirectStorage TileStream blob.
struct GDeflateTileInfo {
    u32 tile_index = 0;
    u32 compressed_offset = 0;   ///< Byte offset inside the TileStream blob
    u32 compressed_size = 0;     ///< Compressed byte count of this tile
    u32 uncompressed_offset = 0; ///< Byte offset inside the output buffer (tile_index * 65536)
    u32 uncompressed_size = 0;   ///< 65536 for full tiles, <= 65536 for the last tile
};

struct GDeflateStreamInfo {
    u32 num_tiles = 0;
    u64 uncompressed_size = 0;
    std::vector<GDeflateTileInfo> tiles;
};

/// Compresses `src` into a DirectStorage-compatible GDeflate 1.0 TileStream blob
/// (8-byte TileStream header + numTiles*4 offset table + raw 32-stream GDeflate tiles).
[[nodiscard]] Result<std::vector<u8>> gdeflate_compress(std::span<const u8> src, u32 level = 6);

/// Validates a GDeflate TileStream blob and extracts every independent tile descriptor.
[[nodiscard]] Result<GDeflateStreamInfo> gdeflate_parse_tiles(std::span<const u8> blob);

/// Reference CPU GDeflate decompression via NVIDIA/libdeflate (bit-exact oracle for GPU paths).
[[nodiscard]] Result<std::vector<u8>> gdeflate_decompress_cpu(std::span<const u8> blob,
                                                              u64 expected_uncompressed_size);

} // namespace yr::vfs
