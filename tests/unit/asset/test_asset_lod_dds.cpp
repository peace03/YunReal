// Mesh LOD generation, DDS (BC5 / BC7) parsing and the offline block encoders.
#include <catch2/catch_test_macros.hpp>

#include "yunreal/asset/dds.hpp"
#include "yunreal/asset/mesh_lod.hpp"
#include "test_temp.hpp"

#include <algorithm>
#include <array>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>

using namespace yr;

TEST_CASE("Mesh LODs halve and fifth a dense mesh and skip small ones", "[asset][lod]") {
    const auto dense = asset::create_procedural_uv_sphere(1.0f, 64u, 96u);
    const u32 source = static_cast<u32>(dense.indices.size());
    const auto lods = asset::generate_mesh_lods(dense);
    REQUIRE(lods.parts.size() == 1);
    const auto& levels = lods.parts.front();
    CHECK(levels[0].first_index == 0);
    CHECK(levels[0].index_count == source);
    CHECK(levels[1].index_count <= source * 55u / 100u);
    CHECK(levels[2].index_count <= source * 30u / 100u);
    CHECK(levels[2].index_count < levels[1].index_count);
    for (u32 level = 1; level < asset::kMeshLodCount; ++level) {
        REQUIRE(levels[level].first_index >= source);
        REQUIRE(levels[level].first_index - source + levels[level].index_count <= lods.indices.size());
    }
    CHECK(std::ranges::all_of(lods.indices, [&](u32 i) { return i < dense.vertices.size(); }));

    // Below the triangle threshold: LOD0 only (the built-in sphere and cube stay as they were).
    CHECK(asset::generate_mesh_lods(asset::create_procedural_uv_sphere(0.55f, 20u, 28u)).parts.empty());
    CHECK(asset::generate_mesh_lods(asset::create_procedural_cube(1.0f)).parts.empty());

    // Submeshes keep their own ranges.
    auto split = dense;
    const u32 half = source / 6u * 3u;
    split.submeshes = {{.first_index = 0, .index_count = half}, {.first_index = half, .index_count = source - half}};
    const auto split_lods = asset::generate_mesh_lods(split);
    REQUIRE(split_lods.parts.size() == 2);
    CHECK(split_lods.parts[1][0].first_index == half);
    CHECK(split_lods.parts[0][1].index_count < half);
}

namespace {

/// Reference decoder of a BC7 mode 6 block (the only mode compress_bc writes).
std::array<std::array<int, 4>, 16> decode_mode6(const u8* block) {
    u32 bit = 0;
    const auto take = [&](u32 count) {
        u32 value = 0;
        for (u32 i = 0; i < count; ++i, ++bit) value |= ((block[bit / 8] >> (bit % 8)) & 1u) << i;
        return value;
    };
    REQUIRE(take(7) == 0x40u);
    std::array<std::array<int, 4>, 2> e{};
    for (int c = 0; c < 4; ++c) {
        e[0][c] = static_cast<int>(take(7));
        e[1][c] = static_cast<int>(take(7));
    }
    for (int end = 0; end < 2; ++end) {
        const int p = static_cast<int>(take(1));
        for (int c = 0; c < 4; ++c) e[end][c] = (e[end][c] << 1) | p;
    }
    constexpr int weights[16] = {0, 4, 9, 13, 17, 21, 26, 30, 34, 38, 43, 47, 51, 55, 60, 64};
    std::array<std::array<int, 4>, 16> out{};
    for (int i = 0; i < 16; ++i) {
        const int w = weights[take(i == 0 ? 3u : 4u)];
        for (int c = 0; c < 4; ++c) out[i][c] = ((64 - w) * e[0][c] + w * e[1][c] + 32) >> 6;
    }
    return out;
}

} // namespace

TEST_CASE("BC7 encoder reproduces solid and gradient blocks", "[asset][dds]") {
    const auto worst = [](const asset::ImageRgba8& image) {
        const auto bc = asset::compress_bc(image, asset::BcFormat::BC7Unorm, false);
        const auto texels = decode_mode6(bc.mips.front().data());
        int error = 0;
        for (int i = 0; i < 16; ++i) {
            for (int c = 0; c < 4; ++c) {
                error = (std::max)(error, std::abs(texels[i][c] - static_cast<int>(image.pixels[i * 4 + c])));
            }
        }
        return error;
    };
    asset::ImageRgba8 image{.width = 4, .height = 4, .pixels = std::vector<u8>(64)};
    for (const std::array<u8, 4> color : {std::array<u8, 4>{200, 100, 229, 255}, {200, 90, 40, 255},
                                          {0, 0, 0, 255}, {255, 255, 255, 0}, {1, 2, 3, 4}}) {
        for (int i = 0; i < 64; ++i) image.pixels[i] = color[i % 4];
        CHECK(worst(image) <= 1);
    }
    for (int i = 0; i < 16; ++i) { // two-colour ramp on one axis, including a descending channel
        const u8 pixel[4] = {static_cast<u8>(i * 16), static_cast<u8>(240 - i * 16), 128, 255};
        std::memcpy(&image.pixels[i * 4], pixel, 4);
    }
    CHECK(worst(image) <= 6);
}

TEST_CASE("DDS BC5 / BC7 round trips and rejects malformed files", "[asset][dds]") {
    asset::ImageRgba8 image{.width = 10, .height = 6, .pixels = std::vector<u8>(10 * 6 * 4, 128)};
    for (const auto format : {asset::BcFormat::BC5Unorm, asset::BcFormat::BC7Unorm, asset::BcFormat::BC7Srgb}) {
        const auto compressed = asset::compress_bc(image, format);
        REQUIRE(compressed.mips.size() == 4); // 10x6, 5x3, 2x1, 1x1
        CHECK(compressed.mips[0].size() == 3u * 2u * 16u);
        CHECK(compressed.mips[3].size() == 16u);
        const auto bytes = asset::write_dds(compressed);
        const auto parsed = asset::parse_dds(bytes);
        REQUIRE(parsed.has_value());
        CHECK(parsed->format == format);
        CHECK(parsed->width == 10);
        CHECK(parsed->height == 6);
        CHECK(parsed->mips == compressed.mips);
    }

    const auto good = asset::write_dds(asset::compress_bc(image, asset::BcFormat::BC7Unorm));
    const auto rejects = [&](usize offset, u32 value) {
        auto bytes = good;
        std::memcpy(bytes.data() + offset, &value, sizeof(value));
        return !asset::parse_dds(bytes).has_value();
    };
    CHECK(rejects(0, 0u));            // magic
    CHECK(rejects(4, 100u));          // header size
    CHECK(rejects(84, 0x31545844u));  // legacy "DXT1" fourCC
    CHECK(rejects(128, 28u));         // DXGI RGBA8
    CHECK(rejects(140, 2u));          // array
    CHECK(rejects(136, 4u));          // cube
    CHECK(rejects(16, 0u));           // zero width
    CHECK(rejects(16, 100000u));      // huge width
    CHECK(rejects(28, 9u));           // too many mips
    CHECK_FALSE(asset::parse_dds(std::span(good).first(good.size() - 1)).has_value()); // truncated
    auto longer = good;
    longer.push_back(0);
    CHECK_FALSE(asset::parse_dds(longer).has_value()); // trailing bytes
    CHECK_FALSE(asset::parse_dds(std::span(good).first(64)).has_value());
}

TEST_CASE("DDS mip sizes never shift past 31 bits or wrap around", "[asset][dds]") {
    constexpr u32 kHuge = std::numeric_limits<u32>::max();
    CHECK(asset::bc_level_bytes(1024, 1024, 10) == 16u); // last level of an 11-level chain
    for (const u32 level : {11u, 31u, 32u, 33u, 64u, kHuge}) {
        CHECK(asset::bc_level_bytes(1024, 1024, level) == 0u);
    }
    CHECK(asset::bc_level_bytes(kHuge, kHuge, 31) == 16u);
    CHECK(asset::bc_level_bytes(kHuge, kHuge, 32) == 0u);
    // 2^30 x 2^30 blocks of 16 bytes is 2^64: it must saturate, not wrap to 0.
    CHECK(asset::bc_level_bytes(kHuge, kHuge, 0) == std::numeric_limits<u64>::max());
}

TEST_CASE("DDS headers with abnormal mips, dimensions or payload size are rejected", "[asset][dds]") {
    const auto base = asset::write_dds(asset::compress_bc(
        asset::ImageRgba8{.width = 4, .height = 4, .pixels = std::vector<u8>(64, 128)},
        asset::BcFormat::BC7Unorm, false));
    const auto header = [&](u32 width, u32 height, u32 mips) {
        std::vector<u8> h(base.begin(), base.begin() + asset::kDdsHeaderBytes);
        std::memcpy(h.data() + 16, &width, sizeof(width));
        std::memcpy(h.data() + 12, &height, sizeof(height));
        std::memcpy(h.data() + 28, &mips, sizeof(mips));
        return h;
    };
    // File size matching a full chain, so only the limits can reject the header.
    const auto file_size = [](u32 extent, u32 mips) {
        u64 size = asset::kDdsHeaderBytes;
        for (u32 level = 0; level < mips; ++level) size += asset::bc_level_bytes(extent, extent, level);
        return size;
    };
    constexpr u32 kHuge = std::numeric_limits<u32>::max();
    for (const u32 mips : {16u, 32u, 33u, 64u, kHuge}) {
        CHECK_FALSE(asset::parse_dds_header(header(16384, 16384, mips), file_size(16384, 15)).has_value());
    }
    CHECK_FALSE(asset::parse_dds_header(header(kHuge, kHuge, 1), asset::kDdsHeaderBytes).has_value());
    CHECK_FALSE(asset::parse_dds_header(header(65536, 65536, 17), asset::kDdsHeaderBytes).has_value());

    // 256 MiB of payload is the limit: one 16384^2 level fits exactly, its mip chain does not.
    CHECK(asset::parse_dds_header(header(16384, 16384, 1), file_size(16384, 1)).has_value());
    const auto oversize = header(16384, 16384, 15);
    CHECK_FALSE(asset::parse_dds_header(oversize, file_size(16384, 15)).has_value());

    // The same header on disk, through the header-only probe.
    const auto path = yr::test::unique_temp_path("yr_test_oversize.dds");
    std::ofstream(path, std::ios::binary)
        .write(reinterpret_cast<const char*>(oversize.data()), static_cast<std::streamsize>(oversize.size()));
    std::filesystem::resize_file(path, file_size(16384, 15));
    CHECK_FALSE(asset::probe_dds(path).has_value());
    CHECK_FALSE(asset::load_dds(path).has_value());
    std::filesystem::remove(path);
}
