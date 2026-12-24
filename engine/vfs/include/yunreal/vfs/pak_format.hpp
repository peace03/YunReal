#pragma once

#include "yunreal/core/types.hpp"

#include <array>
#include <glaze/core/common.hpp>
#include <string>
#include <string_view>
#include <vector>

namespace yr::vfs {

inline constexpr std::array<u8, 4> kPakMagic{'Y', 'P', 'A', 'K'};
inline constexpr u32 kPakFormatVersion = 1u;
inline constexpr u32 kPakHeaderSize = 128u;
inline constexpr u64 kPakPayloadAlignment = 64ull;
inline constexpr u32 kPakFlagSigned = 1u << 0;

/// Compression algorithm stored per .pak entry.
enum class CompressionCodec : u8 {
    None = 0,
    Zstd = 1,     ///< CPU/general assets (Zstd >= 1.6.0, BSD-3-Clause, CVE-2026-124851 fix)
    GDeflate = 2, ///< Large GPU assets (64 KiB tiles, 32 parallel bitstreams)
};

/// Logical asset category used by the dependency cooker to choose compression policy.
enum class AssetCategory : u8 {
    General = 0,
    SceneJson = 1,
    TextureBc7 = 2,
    Mesh = 3,
    Terrain = 4,
    Audio = 5,
    Shader = 6,
};

/// Mount priority layers: Patch > Dlc > Base.
enum class MountLayer : u8 {
    Base = 0,
    Dlc = 1,
    Patch = 2,
};

/// Binary 128-byte fixed header at offset 0 of every .pak archive.
/// The Ed25519 signature covers `domain_tag || header[0..64) || manifest_bytes`.
struct PakHeader {
    std::array<u8, 4> magic = kPakMagic;
    u32 format_version = kPakFormatVersion;
    u32 header_size = kPakHeaderSize;
    u32 flags = kPakFlagSigned;
    u64 manifest_offset = 0;
    u64 manifest_size = 0;
    u64 payload_end_offset = 0;
    u64 reserved0 = 0;
    u64 reserved1 = 0;
    u64 reserved2 = 0;
    std::array<u8, 64> signature{};
};
static_assert(sizeof(PakHeader) == kPakHeaderSize, "PakHeader must be exactly 128 bytes.");

/// Per-entry metadata recorded inside the signed manifest (Glaze-reflectable C++23 aggregate).
struct PakEntryDesc {
    std::string virtual_path;
    u64 data_offset = 0;
    u64 compressed_size = 0;
    u64 uncompressed_size = 0;
    u32 codec = static_cast<u32>(CompressionCodec::None);
    u32 category = static_cast<u32>(AssetCategory::General);
    u32 tile_count = 0;
    u32 flags = 0;
    std::string content_hash_hex;    ///< BLAKE2b-256 of uncompressed bytes
    std::string compressed_hash_hex; ///< BLAKE2b-256 of compressed bytes on disk

    [[nodiscard]] constexpr CompressionCodec codec_enum() const noexcept {
        return static_cast<CompressionCodec>(codec);
    }
    [[nodiscard]] constexpr AssetCategory category_enum() const noexcept {
        return static_cast<AssetCategory>(category);
    }
};

/// Signed .pak manifest (Glaze-reflectable C++23 aggregate).
struct PakManifest {
    u32 format_version = kPakFormatVersion;
    std::string pack_name;
    u32 layer = static_cast<u32>(MountLayer::Base);
    u32 layer_priority = 0;
    std::vector<std::string> root_scenes;
    std::vector<PakEntryDesc> entries;

    [[nodiscard]] constexpr MountLayer layer_enum() const noexcept {
        return static_cast<MountLayer>(layer);
    }
};

/// Normalizes a virtual path to forward slashes, strips leading "./" or "/", and rejects "..".
[[nodiscard]] std::string normalize_virtual_path(std::string_view raw_path);

[[nodiscard]] constexpr const char* codec_name(CompressionCodec codec) noexcept {
    switch (codec) {
    case CompressionCodec::None: return "none";
    case CompressionCodec::Zstd: return "zstd";
    case CompressionCodec::GDeflate: return "gdeflate";
    }
    return "unknown";
}

[[nodiscard]] constexpr const char* mount_layer_name(MountLayer layer) noexcept {
    switch (layer) {
    case MountLayer::Base: return "base";
    case MountLayer::Dlc: return "dlc";
    case MountLayer::Patch: return "patch";
    }
    return "unknown";
}

} // namespace yr::vfs

template <>
struct glz::meta<yr::vfs::PakEntryDesc> {
    using T = yr::vfs::PakEntryDesc;
    static constexpr auto value = glz::object(
        "virtual_path", &T::virtual_path,
        "data_offset", &T::data_offset,
        "compressed_size", &T::compressed_size,
        "uncompressed_size", &T::uncompressed_size,
        "codec", &T::codec,
        "category", &T::category,
        "tile_count", &T::tile_count,
        "flags", &T::flags,
        "content_hash_hex", &T::content_hash_hex,
        "compressed_hash_hex", &T::compressed_hash_hex);
};

template <>
struct glz::meta<yr::vfs::PakManifest> {
    using T = yr::vfs::PakManifest;
    static constexpr auto value = glz::object(
        "format_version", &T::format_version,
        "pack_name", &T::pack_name,
        "layer", &T::layer,
        "layer_priority", &T::layer_priority,
        "root_scenes", &T::root_scenes,
        "entries", &T::entries);
};
