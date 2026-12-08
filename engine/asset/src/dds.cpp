#include "yunreal/asset/dds.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cstring>
#include <fstream>
#include <limits>
#include <system_error>

namespace yr::asset {

namespace {

constexpr u32 kMagic = 0x20534444u;     // "DDS "
constexpr u32 kFourCcDx10 = 0x30315844u; // "DX10"
constexpr u32 kDxgiBc5Unorm = 83u;
constexpr u32 kDxgiBc7Unorm = 98u;
constexpr u32 kDxgiBc7Srgb = 99u;
constexpr u32 kMaxExtent = 16384u;

[[nodiscard]] u32 read_u32(std::span<const u8> bytes, usize offset) noexcept {
    u32 value = 0;
    std::memcpy(&value, bytes.data() + offset, sizeof(value));
    return value;
}

[[nodiscard]] std::string utf8(const std::filesystem::path& path) {
    const auto text = path.u8string();
    return {reinterpret_cast<const char*>(text.data()), text.size()};
}

} // namespace

u32 max_mip_levels(u32 width, u32 height) noexcept {
    return static_cast<u32>(std::bit_width(std::max(width, height)));
}

u64 bc_level_bytes(u32 width, u32 height, u32 level) noexcept {
    if (level >= max_mip_levels(width, height)) {
        return 0; // also keeps the shifts below under 32 bits
    }
    const u64 w = std::max(1u, width >> level);
    const u64 h = std::max(1u, height >> level);
    const u64 blocks = ((w + 3u) / 4u) * ((h + 3u) / 4u); // at most 2^60
    constexpr u64 kMax = std::numeric_limits<u64>::max();
    return blocks > kMax / 16u ? kMax : blocks * 16u;
}

Result<DdsInfo> parse_dds_header(std::span<const u8> header, u64 file_size) {
    const auto bad = [](const char* what) {
        return make_error(ErrorCode::ParseError, std::string("Invalid DDS: ") + what);
    };
    if (header.size() < kDdsHeaderBytes || file_size < kDdsHeaderBytes) {
        return bad("file is shorter than the DX10 header.");
    }
    if (read_u32(header, 0) != kMagic || read_u32(header, 4) != 124u || read_u32(header, 76) != 32u) {
        return bad("wrong magic or header size.");
    }
    if ((read_u32(header, 80) & 0x4u) == 0u || read_u32(header, 84) != kFourCcDx10) {
        return bad("only DX10 extended headers are supported (BC5 / BC7).");
    }
    DdsInfo info{.width = read_u32(header, 16), .height = read_u32(header, 12),
                 .mip_levels = std::max(1u, read_u32(header, 28))};
    switch (read_u32(header, 128)) {
    case kDxgiBc5Unorm: info.format = BcFormat::BC5Unorm; break;
    case kDxgiBc7Unorm: info.format = BcFormat::BC7Unorm; break;
    case kDxgiBc7Srgb: info.format = BcFormat::BC7Srgb; break;
    default: return bad("DXGI format must be BC5_UNORM, BC7_UNORM or BC7_UNORM_SRGB.");
    }
    // resourceDimension 3 = TEXTURE2D; miscFlag 0x4 = cube; caps2 = cube / volume bits.
    if (read_u32(header, 132) != 3u || (read_u32(header, 136) & 0x4u) != 0u || read_u32(header, 140) != 1u ||
        read_u32(header, 24) > 1u || read_u32(header, 112) != 0u) {
        return bad("only single 2D textures are supported (no arrays, cubes or volumes).");
    }
    if (info.width == 0 || info.height == 0 || info.width > kMaxExtent || info.height > kMaxExtent) {
        return bad("dimensions must be in [1, 16384].");
    }
    if (info.mip_levels > max_mip_levels(info.width, info.height)) {
        return bad("more mip levels than the dimensions allow.");
    }
    u64 payload = 0;
    for (u32 level = 0; level < info.mip_levels; ++level) {
        const u64 bytes = bc_level_bytes(info.width, info.height, level);
        if (bytes > kMaxDdsPayloadBytes - payload) { // checked add: payload never passes the limit
            return bad("texture data exceeds 256 MiB.");
        }
        payload += bytes;
    }
    if (kDdsHeaderBytes + payload != file_size) {
        return bad("payload size does not match the declared mip levels.");
    }
    return info;
}

Result<BcImage> parse_dds(std::span<const u8> bytes) {
    const auto info = parse_dds_header(bytes, bytes.size());
    if (!info) {
        return std::unexpected(info.error());
    }
    BcImage image{.format = info->format, .width = info->width, .height = info->height, .mips = {}};
    usize offset = kDdsHeaderBytes;
    for (u32 level = 0; level < info->mip_levels; ++level) {
        const usize size = static_cast<usize>(bc_level_bytes(info->width, info->height, level));
        const auto begin = bytes.begin() + static_cast<std::ptrdiff_t>(offset);
        image.mips.emplace_back(begin, begin + static_cast<std::ptrdiff_t>(size));
        offset += size;
    }
    return image;
}

Result<DdsInfo> probe_dds(const std::filesystem::path& path) {
    std::error_code ec;
    const auto size = std::filesystem::file_size(path, ec);
    std::ifstream file(path, std::ios::binary);
    std::array<u8, kDdsHeaderBytes> header{};
    if (ec || !file || !file.read(reinterpret_cast<char*>(header.data()), header.size())) {
        return make_error(ErrorCode::IoError, "Cannot read DDS header: " + utf8(path));
    }
    return parse_dds_header(header, size);
}

Result<BcImage> load_dds(const std::filesystem::path& path) {
    std::error_code ec;
    const auto size = std::filesystem::file_size(path, ec);
    if (ec || size > kDdsHeaderBytes + kMaxDdsPayloadBytes) {
        return make_error(ErrorCode::IoError, "Cannot read DDS (missing or too large): " + utf8(path));
    }
    std::ifstream file(path, std::ios::binary);
    std::vector<u8> bytes(static_cast<usize>(size));
    if (!file.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()))) {
        return make_error(ErrorCode::IoError, "Cannot read DDS: " + utf8(path));
    }
    auto image = parse_dds(bytes);
    if (!image) {
        return make_error(image.error().code, image.error().message + " (" + utf8(path) + ")");
    }
    return image;
}

std::vector<u8> write_dds(const BcImage& image) {
    std::vector<u8> out(kDdsHeaderBytes, 0);
    const auto put = [&](usize offset, u32 value) { std::memcpy(out.data() + offset, &value, sizeof(value)); };
    put(0, kMagic);
    put(4, 124u);
    put(8, 0x1u | 0x2u | 0x4u | 0x1000u | 0x20000u | 0x80000u); // caps, h, w, format, mips, linear size
    put(12, image.height);
    put(16, image.width);
    put(20, static_cast<u32>(bc_level_bytes(image.width, image.height, 0)));
    put(28, static_cast<u32>(image.mips.size()));
    put(76, 32u);
    put(80, 0x4u); // DDPF_FOURCC
    put(84, kFourCcDx10);
    put(108, 0x1000u | (image.mips.size() > 1 ? 0x400008u : 0u));
    put(128, image.format == BcFormat::BC5Unorm ? kDxgiBc5Unorm
             : image.format == BcFormat::BC7Unorm ? kDxgiBc7Unorm : kDxgiBc7Srgb);
    put(132, 3u);
    put(140, 1u);
    for (const auto& mip : image.mips) {
        out.insert(out.end(), mip.begin(), mip.end());
    }
    return out;
}

} // namespace yr::asset
