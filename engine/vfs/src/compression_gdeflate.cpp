#include "yunreal/vfs/compression.hpp"

#include <libdeflate.h>

#include <algorithm>
#include <atomic>
#include <cstring>
#include <limits>
#include <memory>
#include <thread>

namespace yr::vfs {

namespace {

constexpr u32 kMaxTiles = 65535u;
constexpr u32 kMinTilesForParallel = 8u;

struct CompressorDeleter {
    void operator()(libdeflate_gdeflate_compressor* c) const noexcept {
        if (c) libdeflate_free_gdeflate_compressor(c);
    }
};

struct DecompressorDeleter {
    void operator()(libdeflate_gdeflate_decompressor* d) const noexcept {
        if (d) libdeflate_free_gdeflate_decompressor(d);
    }
};

[[nodiscard]] u32 read_u32_le(std::span<const u8> buf, usize offset) noexcept {
    u32 v = 0;
    std::memcpy(&v, buf.data() + offset, sizeof(v));
    return v;
}

void write_u32_le(std::vector<u8>& buf, usize offset, u32 v) noexcept {
    std::memcpy(buf.data() + offset, &v, sizeof(v));
}

} // namespace

Result<std::vector<u8>> gdeflate_compress(std::span<const u8> src, u32 level) {
    if (src.empty()) {
        return make_error(ErrorCode::InvalidArgument, "GDeflate input cannot be empty.");
    }
    const u64 num_tiles_u64 = (src.size() + kGDeflateTileSize - 1ull) / kGDeflateTileSize;
    if (num_tiles_u64 == 0 || num_tiles_u64 > kMaxTiles) {
        return make_error(ErrorCode::InvalidArgument,
                          "GDeflate input exceeds maximum TileStream capacity (65535 * 64 KiB).");
    }
    const u32 num_tiles = static_cast<u32>(num_tiles_u64);
    const u32 clamped_level = std::clamp(level, 1u, 12u);

    std::vector<std::vector<u8>> compressed_tiles(num_tiles);
    std::atomic<u32> next_tile{0};
    std::atomic<bool> failed{false};

    auto worker_fn = [&]() {
        std::unique_ptr<libdeflate_gdeflate_compressor, CompressorDeleter> comp(
            libdeflate_alloc_gdeflate_compressor(static_cast<int>(clamped_level)));
        if (!comp) {
            failed.store(true, std::memory_order_relaxed);
            return;
        }
        size_t page_count = 0;
        const size_t scratch_bound = libdeflate_gdeflate_compress_bound(comp.get(), kGDeflateTileSize, &page_count);
        std::vector<u8> scratch(std::max<size_t>(scratch_bound, kGDeflateTileSize + 2048u));

        while (!failed.load(std::memory_order_relaxed)) {
            const u32 idx = next_tile.fetch_add(1u, std::memory_order_relaxed);
            if (idx >= num_tiles) {
                break;
            }
            const usize src_off = static_cast<usize>(idx) * kGDeflateTileSize;
            const usize tile_uncomp = std::min<usize>(src.size() - src_off, kGDeflateTileSize);
            libdeflate_gdeflate_out_page out_page{scratch.data(), scratch.size()};
            const size_t res = libdeflate_gdeflate_compress(
                comp.get(),
                src.data() + src_off,
                tile_uncomp,
                &out_page,
                1u);
            if (res == 0 || out_page.nbytes == 0 || out_page.nbytes > scratch.size()) {
                failed.store(true, std::memory_order_relaxed);
                return;
            }
            compressed_tiles[idx].assign(scratch.data(), scratch.data() + out_page.nbytes);
        }
    };

    const u32 hw_threads = std::max(1u, std::thread::hardware_concurrency());
    const u32 extra_workers =
        (num_tiles >= kMinTilesForParallel) ? std::min(hw_threads - 1u, num_tiles / 2u) : 0u;
    std::vector<std::thread> threads;
    threads.reserve(extra_workers);
    for (u32 i = 0; i < extra_workers; ++i) {
        threads.emplace_back(worker_fn);
    }
    worker_fn();
    for (auto& t : threads) {
        if (t.joinable()) t.join();
    }
    if (failed.load(std::memory_order_relaxed)) {
        return make_error(ErrorCode::IoError, "GDeflate compression failed on one or more tiles.");
    }

    // DirectStorage TileStream layout:
    //   [0..8)                  : TileStream header (id=0x04, magic=0xFB, numTiles, tileSizeIdx=1, lastTileSize)
    //   [8..8 + numTiles*4)     : tilePtrs[0] = lastTileCompressedSize, tilePtrs[i>0] = offset of tile i from data start
    //   [dataStart..end)        : concatenated raw 32-stream GDeflate tiles (4-byte aligned start per DirectStorage spec)
    std::vector<u32> tile_ptrs(num_tiles, 0u);
    u64 data_size = 0;
    for (u32 i = 0; i < num_tiles; ++i) {
        if (data_size > std::numeric_limits<u32>::max() - compressed_tiles[i].size()) {
            return make_error(ErrorCode::InvalidArgument, "GDeflate compressed stream exceeds 4 GiB offset limit.");
        }
        tile_ptrs[i] = static_cast<u32>(data_size);
        data_size += compressed_tiles[i].size();
    }
    // DirectStorage TileStream convention: tilePtrs[0] holds the compressed byte size of the last tile.
    tile_ptrs[0] = static_cast<u32>(compressed_tiles.back().size());

    const usize table_bytes = static_cast<usize>(num_tiles) * sizeof(u32);
    const usize data_start = kGDeflateStreamHeaderSize + table_bytes;
    std::vector<u8> out(data_start + static_cast<usize>(data_size), 0u);

    const u32 tail_rem = static_cast<u32>(src.size() % kGDeflateTileSize);
    const u32 word0 = static_cast<u32>(kGDeflateCodecId) |
                      (static_cast<u32>(kGDeflateCodecId ^ 0xFFu) << 8u) |
                      (num_tiles << 16u);
    const u32 word1 = 1u | ((tail_rem & 0x3FFFFu) << 2u); // tileSizeIdx=1 (64 KiB), lastTileSize (18 bits)
    write_u32_le(out, 0u, word0);
    write_u32_le(out, 4u, word1);

    for (u32 i = 0; i < num_tiles; ++i) {
        write_u32_le(out, kGDeflateStreamHeaderSize + static_cast<usize>(i) * 4u, tile_ptrs[i]);
    }
    usize cursor = data_start;
    for (u32 i = 0; i < num_tiles; ++i) {
        const auto& tile = compressed_tiles[i];
        std::memcpy(out.data() + cursor, tile.data(), tile.size());
        cursor += tile.size();
    }
    return out;
}

Result<GDeflateStreamInfo> gdeflate_parse_tiles(std::span<const u8> blob) {
    if (blob.size() < kGDeflateStreamHeaderSize) {
        return make_error(ErrorCode::ParseError, "GDeflate blob shorter than 8-byte TileStream header.");
    }
    const u32 word0 = read_u32_le(blob, 0u);
    const u32 word1 = read_u32_le(blob, 4u);
    const u8 id = static_cast<u8>(word0 & 0xFFu);
    const u8 magic = static_cast<u8>((word0 >> 8u) & 0xFFu);
    const u32 num_tiles = (word0 >> 16u) & 0xFFFFu;
    const u32 tile_size_idx = word1 & 0x3u;
    const u32 last_tile_field = (word1 >> 2u) & 0x3FFFFu;

    if (id != kGDeflateCodecId || id != static_cast<u8>(magic ^ 0xFFu)) {
        return make_error(ErrorCode::ParseError, "Invalid GDeflate TileStream codec id or magic.");
    }
    if (num_tiles == 0 || tile_size_idx != 1u) {
        return make_error(ErrorCode::ParseError, "Unsupported GDeflate TileStream tile count or tileSizeIdx.");
    }
    if (last_tile_field > kGDeflateTileSize) {
        return make_error(ErrorCode::ParseError, "GDeflate TileStream lastTileSize exceeds 64 KiB.");
    }
    const usize table_bytes = static_cast<usize>(num_tiles) * sizeof(u32);
    const usize data_start = kGDeflateStreamHeaderSize + table_bytes;
    if (blob.size() < data_start) {
        return make_error(ErrorCode::ParseError, "GDeflate blob truncated inside tile offset table.");
    }

    const u32 last_tile_uncomp = (last_tile_field == 0u) ? kGDeflateTileSize : last_tile_field;
    const u32 last_tile_comp = read_u32_le(blob, kGDeflateStreamHeaderSize);

    GDeflateStreamInfo info{};
    info.num_tiles = num_tiles;
    info.uncompressed_size = static_cast<u64>(num_tiles - 1u) * kGDeflateTileSize + last_tile_uncomp;
    info.tiles.reserve(num_tiles);

    for (u32 i = 0; i < num_tiles; ++i) {
        const u32 rel_off = (i == 0u) ? 0u : read_u32_le(blob, kGDeflateStreamHeaderSize + static_cast<usize>(i) * 4u);
        u32 comp_size = 0;
        if (i + 1u == num_tiles) {
            comp_size = last_tile_comp;
        } else {
            const u32 next_off = read_u32_le(blob, kGDeflateStreamHeaderSize + static_cast<usize>(i + 1u) * 4u);
            if (next_off < rel_off) {
                return make_error(ErrorCode::ParseError, "GDeflate tile offsets are not monotonic.");
            }
            comp_size = next_off - rel_off;
        }
        const u64 abs_off = static_cast<u64>(data_start) + rel_off;
        if (comp_size == 0 || abs_off > blob.size() || comp_size > blob.size() - abs_off) {
            return make_error(ErrorCode::ParseError, "GDeflate tile payload exceeds blob bounds.");
        }
        info.tiles.push_back(GDeflateTileInfo{
            .tile_index = i,
            .compressed_offset = static_cast<u32>(abs_off),
            .compressed_size = comp_size,
            .uncompressed_offset = i * kGDeflateTileSize,
            .uncompressed_size = (i + 1u < num_tiles) ? kGDeflateTileSize : last_tile_uncomp,
        });
    }
    return info;
}

Result<std::vector<u8>> gdeflate_decompress_cpu(std::span<const u8> blob, u64 expected_uncompressed_size) {
    auto parsed = gdeflate_parse_tiles(blob);
    if (!parsed) {
        return std::unexpected(parsed.error());
    }
    if (expected_uncompressed_size != 0 && parsed->uncompressed_size != expected_uncompressed_size) {
        return make_error(ErrorCode::ParseError,
                          "GDeflate TileStream uncompressed size does not match expected size.");
    }

    std::unique_ptr<libdeflate_gdeflate_decompressor, DecompressorDeleter> decomp(
        libdeflate_alloc_gdeflate_decompressor());
    if (!decomp) {
        return make_error(ErrorCode::OutOfMemory, "Failed to allocate libdeflate GDeflate decompressor.");
    }

    std::vector<u8> out(static_cast<usize>(parsed->uncompressed_size));
    for (const auto& tile : parsed->tiles) {
        libdeflate_gdeflate_in_page in_page{
            blob.data() + tile.compressed_offset,
            tile.compressed_size,
        };
        size_t actual_out = 0;
        const enum libdeflate_result r = libdeflate_gdeflate_decompress(
            decomp.get(),
            &in_page,
            1u,
            out.data() + tile.uncompressed_offset,
            tile.uncompressed_size,
            &actual_out);
        if (r != LIBDEFLATE_SUCCESS || actual_out != tile.uncompressed_size) {
            return make_error(ErrorCode::ParseError,
                              "libdeflate_gdeflate_decompress failed on tile " + std::to_string(tile.tile_index));
        }
    }
    return out;
}

} // namespace yr::vfs
