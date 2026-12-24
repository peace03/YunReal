#include "yunreal/vfs/asset_cooker.hpp"
#include "yunreal/vfs/compression.hpp"
#include "yunreal/vfs/release_gate.hpp"

#include "yunreal/core/vfs.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstring>
#include <fstream>
#include <glaze/glaze.hpp>
#include <unordered_map>
#include <unordered_set>

namespace yr::vfs {

namespace {

[[nodiscard]] std::string to_lower_ascii(std::string_view s) {
    std::string out(s);
    for (char& c : out) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return out;
}

[[nodiscard]] std::string path_to_utf8(const std::filesystem::path& p) {
    const auto u8s = p.u8string();
    return {reinterpret_cast<const char*>(u8s.data()), u8s.size()};
}

[[nodiscard]] std::filesystem::path path_from_utf8(std::string_view s) {
    return std::filesystem::path(
        std::u8string_view(reinterpret_cast<const char8_t*>(s.data()), s.size()));
}

[[nodiscard]] Result<std::vector<u8>> read_file_bytes(const std::filesystem::path& p) {
    std::ifstream f(p, std::ios::in | std::ios::binary);
    if (!f.is_open()) {
        return make_error(ErrorCode::IoError, "Failed to open source asset: " + path_to_utf8(p));
    }
    f.seekg(0, std::ios::end);
    const auto size = f.tellg();
    if (size < 0) {
        return make_error(ErrorCode::IoError, "Failed to determine file size: " + path_to_utf8(p));
    }
    f.seekg(0, std::ios::beg);
    std::vector<u8> bytes(static_cast<usize>(size));
    if (!bytes.empty()) {
        f.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
        if (!f) {
            return make_error(ErrorCode::IoError, "Failed to read file bytes: " + path_to_utf8(p));
        }
    }
    return bytes;
}

[[nodiscard]] bool looks_like_asset_ref(std::string_view val) noexcept {
    if (val.empty() || val.size() > 512u) return false;
    if (val.starts_with("procedural://") || val.starts_with("glb://") ||
        val.starts_with("data:") || val.starts_with("http://") ||
        val.starts_with("https://") || val.starts_with("modal:")) {
        return false;
    }
    const auto dot = val.rfind('.');
    if (dot == std::string_view::npos || dot + 1u >= val.size()) return false;
    const std::string ext = to_lower_ascii(val.substr(dot));
    static constexpr std::string_view kExts[] = {
        ".json", ".glb", ".gltf", ".bin", ".dds", ".png", ".jpg", ".jpeg",
        ".hdr", ".exr", ".wav", ".ogg", ".r16", ".raw", ".vt", ".ts", ".js",
        ".luau", ".slang", ".spv", ".prefab", ".mat", ".yfacial",
    };
    for (std::string_view e : kExts) {
        if (ext == e) return true;
    }
    return false;
}

void collect_json_string_refs(const glz::generic& node, std::vector<std::string>& refs) {
    if (node.is_string()) {
        const auto& s = node.get_string();
        if (looks_like_asset_ref(s)) {
            refs.push_back(s);
        }
        return;
    }
    if (node.is_array()) {
        for (const auto& item : node.get_array()) {
            collect_json_string_refs(item, refs);
        }
        return;
    }
    if (node.is_object()) {
        for (const auto& [k, v] : node.get_object()) {
            if (k == "$schema") continue;
            collect_json_string_refs(v, refs);
        }
    }
}

[[nodiscard]] std::filesystem::path resolve_dep_path(const std::filesystem::path& owner_dir,
                                                     const std::filesystem::path& asset_root,
                                                     std::string_view ref) {
    const std::filesystem::path rel = path_from_utf8(ref);
    std::error_code ec;
    if (rel.is_absolute()) {
        return std::filesystem::exists(rel, ec) ? rel.lexically_normal() : std::filesystem::path{};
    }
    const std::filesystem::path from_owner = (owner_dir / rel).lexically_normal();
    if (std::filesystem::exists(from_owner, ec)) {
        return from_owner;
    }
    if (!asset_root.empty()) {
        const std::filesystem::path from_root = (asset_root / rel).lexically_normal();
        if (std::filesystem::exists(from_root, ec)) {
            return from_root;
        }
    }
    return {};
}

[[nodiscard]] std::string make_virtual_path(const std::filesystem::path& asset_root,
                                            const std::filesystem::path& file_path) {
    std::error_code ec;
    const auto canon_root = std::filesystem::weakly_canonical(asset_root, ec);
    const auto canon_file = std::filesystem::weakly_canonical(file_path, ec);
    if (!ec && !canon_root.empty()) {
        const auto rel = canon_file.lexically_relative(canon_root);
        if (!rel.empty() && *rel.begin() != "..") {
            return normalize_virtual_path(path_to_utf8(rel));
        }
    }
    return normalize_virtual_path(path_to_utf8(file_path.filename()));
}

[[nodiscard]] bool is_gpu_asset_category(AssetCategory cat) noexcept {
    return cat == AssetCategory::TextureBc7 ||
           cat == AssetCategory::Mesh ||
           cat == AssetCategory::Terrain;
}

[[nodiscard]] u64 align_up(u64 value, u64 alignment) noexcept {
    return (value + alignment - 1ull) & ~(alignment - 1ull);
}

} // namespace

AssetCategory classify_asset_path(const std::filesystem::path& path) {
    const std::string name = to_lower_ascii(path_to_utf8(path.filename()));
    const std::string ext = to_lower_ascii(path_to_utf8(path.extension()));
    if (name.ends_with(".yun.scene.json")) return AssetCategory::SceneJson;
    if (ext == ".dds") return AssetCategory::TextureBc7;
    if (ext == ".glb" || ext == ".gltf" || ext == ".bin") return AssetCategory::Mesh;
    if (ext == ".r16" || ext == ".raw" || name.ends_with(".yun.vt") ||
        name.find("heightmap") != std::string::npos || name.find("control") != std::string::npos) {
        return AssetCategory::Terrain;
    }
    if (ext == ".wav" || ext == ".ogg") return AssetCategory::Audio;
    if (ext == ".slang" || ext == ".spv") return AssetCategory::Shader;
    return AssetCategory::General;
}

Result<AssetDependencyGraph> build_asset_dependency_graph(
    const std::filesystem::path& asset_root,
    std::span<const std::filesystem::path> scene_paths) {
    if (scene_paths.empty()) {
        return make_error(ErrorCode::InvalidArgument, "At least one root scene path is required.");
    }

    AssetDependencyGraph graph{};
    std::unordered_map<std::string, AssetDependencyNode> node_map;
    std::unordered_set<std::string> visited;
    std::unordered_set<std::string> in_stack;
    std::unordered_set<std::string> missing_seen;
    std::vector<std::string> topo_order;

    auto visit = [&](auto&& self, const std::filesystem::path& abs_path) -> Result<std::string> {
        std::error_code ec;
        const auto canon = std::filesystem::weakly_canonical(abs_path, ec);
        const std::filesystem::path actual_path = ec ? abs_path.lexically_normal() : canon;
        if (!std::filesystem::exists(actual_path, ec) || !std::filesystem::is_regular_file(actual_path, ec)) {
            return make_error(ErrorCode::NotFound, "Asset file not found: " + path_to_utf8(actual_path));
        }

        const std::string vpath = make_virtual_path(asset_root, actual_path);
        if (vpath.empty()) {
            return make_error(ErrorCode::InvalidArgument, "Could not derive virtual path for: " + path_to_utf8(actual_path));
        }
        if (visited.contains(vpath) || in_stack.contains(vpath)) {
            return vpath;
        }

        in_stack.insert(vpath);
        AssetDependencyNode node{};
        node.virtual_path = vpath;
        node.source_path = actual_path;
        node.category = static_cast<u32>(classify_asset_path(actual_path));
        node.source_size_bytes = std::filesystem::file_size(actual_path, ec);

        // Parse JSON-based assets (.yun.scene.json, .gltf, .json recipes/prefabs) for transitive deps.
        const std::string ext = to_lower_ascii(path_to_utf8(actual_path.extension()));
        if (ext == ".json" || ext == ".gltf") {
            auto raw = read_file_bytes(actual_path);
            if (raw && !raw->empty()) {
                glz::generic parsed{};
                const std::string_view sv(reinterpret_cast<const char*>(raw->data()), raw->size());
                if (!glz::read_json(parsed, sv)) {
                    std::vector<std::string> refs;
                    collect_json_string_refs(parsed, refs);
                    std::unordered_set<std::string> dep_dedup;
                    for (const std::string& ref : refs) {
                        const auto dep_path = resolve_dep_path(actual_path.parent_path(), asset_root, ref);
                        if (dep_path.empty()) {
                            if (missing_seen.insert(ref).second) {
                                graph.missing_references.push_back(ref);
                            }
                            continue;
                        }
                        auto dep_vpath = self(self, dep_path);
                        if (dep_vpath && *dep_vpath != vpath && dep_dedup.insert(*dep_vpath).second) {
                            node.dependencies.push_back(*dep_vpath);
                            ++graph.edge_count;
                        }
                    }
                }
            }
        }

        in_stack.erase(vpath);
        visited.insert(vpath);
        node_map[vpath] = std::move(node);
        topo_order.push_back(vpath);
        return vpath;
    };

    for (const auto& sp : scene_paths) {
        auto root_vpath = visit(visit, sp);
        if (!root_vpath) {
            return std::unexpected(root_vpath.error());
        }
        graph.root_scenes.push_back(*root_vpath);
    }

    graph.nodes.reserve(topo_order.size());
    for (const std::string& key : topo_order) {
        graph.nodes.push_back(std::move(node_map.at(key)));
    }
    return graph;
}

Result<CookReport> cook_pak(const CookRequest& request) {
    const auto t0 = std::chrono::steady_clock::now();

    if (request.pack_name.empty()) {
        return make_error(ErrorCode::InvalidArgument, "CookRequest.pack_name cannot be empty.");
    }
    if (request.output_pak_path.empty()) {
        return make_error(ErrorCode::InvalidArgument, "CookRequest.output_pak_path cannot be empty.");
    }
    if (request.scene_paths.empty() && request.extra_entries.empty()) {
        return make_error(ErrorCode::InvalidArgument, "CookRequest requires at least one scene or extra entry.");
    }

    struct PendingItem {
        std::string virtual_path;
        std::filesystem::path source_path;
        AssetCategory category = AssetCategory::General;
    };

    std::vector<PendingItem> items;
    std::unordered_set<std::string> seen_vpaths;
    std::vector<std::string> root_scenes;
    std::vector<std::string> missing_refs;
    u32 dep_edges = 0;

    if (!request.scene_paths.empty()) {
        auto dag = build_asset_dependency_graph(request.asset_root, request.scene_paths);
        if (!dag) {
            return std::unexpected(dag.error());
        }
        if (request.policy.strict_missing_assets && !dag->missing_references.empty()) {
            return make_error(ErrorCode::NotFound,
                              "Missing asset reference during strict cook: " + dag->missing_references.front());
        }
        root_scenes = std::move(dag->root_scenes);
        missing_refs = std::move(dag->missing_references);
        dep_edges = dag->edge_count;
        for (const auto& node : dag->nodes) {
            if (seen_vpaths.insert(node.virtual_path).second) {
                items.push_back(PendingItem{
                    .virtual_path = node.virtual_path,
                    .source_path = node.source_path,
                    .category = static_cast<AssetCategory>(node.category),
                });
            }
        }
    }

    for (const auto& extra : request.extra_entries) {
        const std::string norm = normalize_virtual_path(extra.virtual_path);
        if (norm.empty()) {
            return make_error(ErrorCode::InvalidArgument, "Invalid extra entry virtual_path: " + extra.virtual_path);
        }
        if (seen_vpaths.insert(norm).second) {
            items.push_back(PendingItem{
                .virtual_path = norm,
                .source_path = extra.source_path,
                .category = extra.category,
            });
        }
    }

    auto gate = ReleaseGate::load(request.pack_manifest_path);
    if (!gate) {
        return std::unexpected(gate.error());
    }

    PakManifest manifest{};
    manifest.format_version = kPakFormatVersion;
    manifest.pack_name = request.pack_name;
    manifest.layer = static_cast<u32>(request.layer);
    manifest.layer_priority = request.layer_priority;
    manifest.root_scenes = root_scenes;

    CookReport report{};
    report.pack_name = request.pack_name;
    report.output_path = path_to_utf8(request.output_pak_path);
    report.layer = static_cast<u32>(request.layer);
    report.dependency_edges = dep_edges;
    report.missing_reference_count = static_cast<u32>(missing_refs.size());
    report.missing_references = missing_refs;

    // Build payload blob starting right after the 128-byte PakHeader.
    std::vector<u8> payload_buf;
    u64 current_offset = kPakHeaderSize;

    for (const auto& item : items) {
        auto raw_res = read_file_bytes(item.source_path);
        if (!raw_res) {
            return std::unexpected(raw_res.error());
        }
        const std::vector<u8>& raw = *raw_res;
        if (auto allowed = gate->check_file(item.source_path, raw); !allowed) {
            return std::unexpected(allowed.error()); // nothing is written
        }

        CompressionCodec chosen = CompressionCodec::None;
        std::vector<u8> stored;
        u32 tile_count = 0;

        if (!raw.empty()) {
            CompressionCodec target = CompressionCodec::Zstd;
            if (request.policy.force_codec.has_value()) {
                target = *request.policy.force_codec;
            } else if (is_gpu_asset_category(item.category) && raw.size() >= request.policy.gdeflate_min_bytes) {
                target = CompressionCodec::GDeflate;
            }

            if (target == CompressionCodec::GDeflate) {
                auto gd = gdeflate_compress(raw, request.policy.gdeflate_level);
                if (!gd) {
                    return std::unexpected(gd.error());
                }
                if (request.policy.force_codec.has_value() || gd->size() < raw.size()) {
                    chosen = CompressionCodec::GDeflate;
                    stored = std::move(*gd);
                    tile_count = static_cast<u32>((raw.size() + kGDeflateTileSize - 1ull) / kGDeflateTileSize);
                } else {
                    chosen = CompressionCodec::None;
                    stored = raw;
                }
            } else if (target == CompressionCodec::Zstd) {
                auto zs = zstd_compress(raw, request.policy.zstd_level);
                if (!zs) {
                    return std::unexpected(zs.error());
                }
                if (request.policy.force_codec.has_value() || zs->size() < raw.size()) {
                    chosen = CompressionCodec::Zstd;
                    stored = std::move(*zs);
                } else {
                    chosen = CompressionCodec::None;
                    stored = raw;
                }
            } else {
                chosen = CompressionCodec::None;
                stored = raw;
            }
        }

        const u64 aligned_offset = align_up(current_offset, kPakPayloadAlignment);
        const u64 pad = aligned_offset - current_offset;
        if (pad > 0) {
            payload_buf.insert(payload_buf.end(), static_cast<usize>(pad), u8{0});
        }
        payload_buf.insert(payload_buf.end(), stored.begin(), stored.end());
        current_offset = aligned_offset + stored.size();

        PakEntryDesc desc{};
        desc.virtual_path = item.virtual_path;
        desc.data_offset = aligned_offset;
        desc.compressed_size = stored.size();
        desc.uncompressed_size = raw.size();
        desc.codec = static_cast<u32>(chosen);
        desc.category = static_cast<u32>(item.category);
        desc.tile_count = tile_count;
        desc.content_hash_hex = to_hex(blake2b_256(raw));
        desc.compressed_hash_hex = to_hex(blake2b_256(stored));
        manifest.entries.push_back(std::move(desc));

        report.total_uncompressed_bytes += raw.size();
        report.total_compressed_bytes += stored.size();
        switch (chosen) {
        case CompressionCodec::Zstd: ++report.zstd_entries; break;
        case CompressionCodec::GDeflate: ++report.gdeflate_entries; break;
        case CompressionCodec::None: ++report.uncompressed_entries; break;
        }
    }

    const u64 payload_end = current_offset;
    const u64 manifest_offset = align_up(payload_end, kPakPayloadAlignment);
    if (manifest_offset > payload_end) {
        payload_buf.insert(payload_buf.end(), static_cast<usize>(manifest_offset - payload_end), u8{0});
    }

    std::string manifest_json;
    if (const auto err = glz::write_json(manifest, manifest_json); err) {
        return make_error(ErrorCode::ParseError, "Failed to serialize PakManifest JSON.");
    }
    const std::span<const u8> manifest_span(
        reinterpret_cast<const u8*>(manifest_json.data()), manifest_json.size());

    PakHeader header{};
    header.magic = kPakMagic;
    header.format_version = kPakFormatVersion;
    header.header_size = kPakHeaderSize;
    header.flags = kPakFlagSigned;
    header.manifest_offset = manifest_offset;
    header.manifest_size = manifest_json.size();
    header.payload_end_offset = payload_end;

    std::array<u8, 64> header_prefix{};
    std::memcpy(header_prefix.data(), &header, header_prefix.size());
    const std::vector<u8> sign_payload = build_pak_signing_payload(header_prefix, manifest_span);
    header.signature = ed25519_sign(request.signing_key, sign_payload);

    if (request.output_pak_path.has_parent_path()) {
        std::error_code ec;
        std::filesystem::create_directories(request.output_pak_path.parent_path(), ec);
    }
    auto write_res = yr::write_file_atomic(request.output_pak_path, [&](std::ostream& os) {
        os.write(reinterpret_cast<const char*>(&header), sizeof(header));
        if (!payload_buf.empty()) {
            os.write(reinterpret_cast<const char*>(payload_buf.data()),
                     static_cast<std::streamsize>(payload_buf.size()));
        }
        os.write(manifest_json.data(), static_cast<std::streamsize>(manifest_json.size()));
    });
    if (!write_res) {
        return std::unexpected(write_res.error());
    }

    report.entry_count = static_cast<u32>(manifest.entries.size());
    report.pak_file_bytes = manifest_offset + manifest_json.size();
    report.manifest_hash_hex = to_hex(blake2b_256(manifest_span));
    report.cook_ms = std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now() - t0).count();
    return report;
}

} // namespace yr::vfs
