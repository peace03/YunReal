#pragma once

#include "yunreal/core/result.hpp"
#include "yunreal/core/types.hpp"
#include "yunreal/vfs/pak_crypto.hpp"
#include "yunreal/vfs/pak_format.hpp"

#include <filesystem>
#include <glaze/core/common.hpp>
#include <optional>
#include <string>
#include <vector>

namespace yr::vfs {

struct AssetDependencyNode {
    std::string virtual_path;
    std::filesystem::path source_path;
    u32 category = static_cast<u32>(AssetCategory::General);
    u64 source_size_bytes = 0;
    std::vector<std::string> dependencies;
};

struct AssetDependencyGraph {
    std::vector<std::string> root_scenes;
    std::vector<AssetDependencyNode> nodes;      ///< Topologically ordered (dependencies before roots)
    std::vector<std::string> missing_references; ///< Referenced paths not found on disk (reported, not fatal unless strict)
    u32 edge_count = 0;
};

struct CookPolicy {
    u64 gdeflate_min_bytes = 16384ull;  ///< GPU assets >= this size use GDeflate; smaller use Zstd
    i32 zstd_level = 3;
    u32 gdeflate_level = 6;
    bool strict_missing_assets = false; ///< true = fail cook when a scene references a missing file
    std::optional<CompressionCodec> force_codec; ///< Optional override for A/B benchmarks
};

struct CookSourceEntry {
    std::string virtual_path;
    std::filesystem::path source_path;
    AssetCategory category = AssetCategory::General;
};

struct CookRequest {
    std::string pack_name;
    MountLayer layer = MountLayer::Base;
    u32 layer_priority = 0;
    std::filesystem::path asset_root;
    std::vector<std::filesystem::path> scene_paths; ///< Root .yun.scene.json files for DAG cooking
    std::vector<CookSourceEntry> extra_entries;     ///< Explicit additional assets (e.g. patches / DLC overrides)
    std::filesystem::path output_pak_path;
    SecretKey signing_key{};
    /// packs/packs.json for the AI SBOM release gate. Empty = no pack known: weights / AI provenance are refused.
    std::filesystem::path pack_manifest_path;
    CookPolicy policy{};
};

struct CookReport {
    std::string pack_name;
    std::string output_path;
    u32 layer = static_cast<u32>(MountLayer::Base);
    u32 entry_count = 0;
    u32 dependency_edges = 0;
    u32 zstd_entries = 0;
    u32 gdeflate_entries = 0;
    u32 uncompressed_entries = 0;
    u32 missing_reference_count = 0;
    u64 total_uncompressed_bytes = 0;
    u64 total_compressed_bytes = 0;
    u64 pak_file_bytes = 0;
    f64 cook_ms = 0.0;
    std::string manifest_hash_hex;
    std::vector<std::string> missing_references;
};

/// Classifies an asset path by extension (BC7/BC5 DDS -> TextureBc7, GLB/GLTF/BIN -> Mesh, etc.).
[[nodiscard]] AssetCategory classify_asset_path(const std::filesystem::path& path);

/// Builds the deduplicated dependency DAG from one or more root `.yun.scene.json` files.
[[nodiscard]] Result<AssetDependencyGraph> build_asset_dependency_graph(
    const std::filesystem::path& asset_root,
    std::span<const std::filesystem::path> scene_paths);

/// Cooks the dependency graph (and any explicit extra entries) into a signed `.pak` archive.
[[nodiscard]] Result<CookReport> cook_pak(const CookRequest& request);

} // namespace yr::vfs

template <>
struct glz::meta<yr::vfs::CookReport> {
    using T = yr::vfs::CookReport;
    static constexpr auto value = glz::object(
        "pack_name", &T::pack_name,
        "output_path", &T::output_path,
        "layer", &T::layer,
        "entry_count", &T::entry_count,
        "dependency_edges", &T::dependency_edges,
        "zstd_entries", &T::zstd_entries,
        "gdeflate_entries", &T::gdeflate_entries,
        "uncompressed_entries", &T::uncompressed_entries,
        "missing_reference_count", &T::missing_reference_count,
        "total_uncompressed_bytes", &T::total_uncompressed_bytes,
        "total_compressed_bytes", &T::total_compressed_bytes,
        "pak_file_bytes", &T::pak_file_bytes,
        "cook_ms", &T::cook_ms,
        "manifest_hash_hex", &T::manifest_hash_hex,
        "missing_references", &T::missing_references);
};
