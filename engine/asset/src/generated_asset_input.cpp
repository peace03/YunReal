// Input validation of the generated-asset bridge: the file is untrusted (it comes from a remote
// worker), so sizes, extensions, URIs and image extents are checked before anything is decoded.

#include "generated_asset_internal.hpp"

#include "yunreal/asset/mesh_recipe.hpp"
#include "yunreal/core/vfs.hpp"

#include <glaze/glaze.hpp>
#include <stb_image.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cstring>
#include <fstream>

namespace yr::asset::generated_detail {

std::filesystem::path from_utf8(std::string_view utf8) {
    return std::filesystem::path(
        std::u8string_view(reinterpret_cast<const char8_t*>(utf8.data()), utf8.size()));
}

std::string to_utf8(const std::filesystem::path& path) {
    const std::u8string u8 = path.generic_u8string();
    return {reinterpret_cast<const char*>(u8.data()), u8.size()};
}

namespace {

[[nodiscard]] std::string lower_extension(const std::filesystem::path& path) {
    std::string ext = to_utf8(path.extension());
    std::ranges::transform(ext, ext.begin(), [](char c) {
        return static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    });
    return ext;
}

[[nodiscard]] Result<std::vector<u8>> read_bytes(const std::filesystem::path& path) {
    std::error_code ec;
    if (!std::filesystem::is_regular_file(path, ec) || ec) {
        return make_error(ErrorCode::NotFound, "File not found: " + to_utf8(path));
    }
    const auto size = std::filesystem::file_size(path, ec);
    if (ec || size > kMaxGeneratedInputBytes) {
        return make_error(ErrorCode::InvalidArgument, "File is larger than 256 MiB: " + to_utf8(path));
    }
    std::vector<u8> bytes(static_cast<usize>(size));
    std::ifstream file(path, std::ios::binary);
    if (!file.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()))) {
        return make_error(ErrorCode::IoError, "Failed to read file: " + to_utf8(path));
    }
    return bytes;
}

[[nodiscard]] const glz::generic* member(const glz::generic& object, const std::string& key) {
    if (!object.is_object()) {
        return nullptr;
    }
    const auto it = object.get_object().find(key);
    return it == object.get_object().end() ? nullptr : &it->second;
}

[[nodiscard]] const glz::generic::array_t& items(const glz::generic& object, const std::string& key) {
    static const glz::generic::array_t kEmpty;
    const glz::generic* value = member(object, key);
    return value != nullptr && value->is_array() ? value->get_array() : kEmpty;
}

[[nodiscard]] std::string text_of(const glz::generic* value) {
    return value != nullptr && value->is_string() ? value->get_string() : std::string{};
}

/// Relative PNG / JPEG next to the .glb, still inside that folder once links are resolved.
[[nodiscard]] Result<void> check_image_uri(const std::string& uri, const std::filesystem::path& folder) {
    if (uri.starts_with("data:")) {
        if (!uri.starts_with("data:image/png") && !uri.starts_with("data:image/jpeg")) {
            return make_error(ErrorCode::UnsupportedFeature, "Only PNG / JPEG data URIs are supported.");
        }
        return {};
    }
    // ponytail: percent-encoded URIs are refused rather than decoded; generators write plain names.
    const std::filesystem::path rel = from_utf8(uri).lexically_normal();
    const std::string ext = lower_extension(rel);
    if (uri.find_first_of(":%") != std::string::npos || rel.has_root_directory() || rel.empty() ||
        *rel.begin() == ".." || (ext != ".png" && ext != ".jpg" && ext != ".jpeg")) {
        return make_error(ErrorCode::InvalidArgument,
                          "Image URI must be a relative .png / .jpg inside the .glb folder: " + uri);
    }
    const std::array<std::filesystem::path, 1> roots{folder};
    if (auto resolved = validate_path_within_roots(rel, roots); !resolved) {
        return std::unexpected(resolved.error());
    }
    return {};
}

[[nodiscard]] Result<void> check_references(const glz::generic& doc, const std::filesystem::path& path) {
    const auto webp = [] {
        return make_error(ErrorCode::UnsupportedFeature,
                          "WebP textures are not supported; export with PNG / JPEG "
                          "(TRELLIS.2: glb.export(path, extension_webp=False)).");
    };
    for (const glz::generic& ext : items(doc, "extensionsUsed")) {
        if (ext.is_string() && ext.get_string() == "EXT_texture_webp") {
            return webp();
        }
    }
    for (const glz::generic& buffer : items(doc, "buffers")) {
        if (member(buffer, "uri") != nullptr) {
            return make_error(ErrorCode::InvalidArgument,
                              "The .glb must be self-contained (external or data-URI buffer found).");
        }
    }
    const std::filesystem::path folder = path.has_parent_path() ? path.parent_path() : ".";
    for (const glz::generic& image : items(doc, "images")) {
        if (text_of(member(image, "mimeType")) == "image/webp") {
            return webp();
        }
        if (const std::string uri = text_of(member(image, "uri")); !uri.empty()) {
            if (auto r = check_image_uri(uri, folder); !r) {
                return r;
            }
        }
    }
    return {};
}

/// Triangle corners after merging: an instanced mesh counts once per node that places it.
[[nodiscard]] f64 declared_corners(const glz::generic& doc, GlbInfo& info) {
    const auto& accessors = items(doc, "accessors");
    const auto count_of = [&](const glz::generic* index) -> f64 {
        if (index == nullptr || !index->is_number()) {
            return 0.0;
        }
        const f64 i = index->get_number();
        if (!(i >= 0.0) || i >= static_cast<f64>(accessors.size())) {
            return 0.0;
        }
        const glz::generic* count = member(accessors[static_cast<usize>(i)], "count");
        return count != nullptr && count->is_number() ? count->get_number() : 0.0;
    };
    std::vector<f64> per_mesh;
    for (const glz::generic& mesh : items(doc, "meshes")) {
        f64 corners = 0.0;
        for (const glz::generic& primitive : items(mesh, "primitives")) {
            const glz::generic* attributes = member(primitive, "attributes");
            if (attributes == nullptr) {
                continue;
            }
            info.all_normals = info.all_normals && member(*attributes, "NORMAL") != nullptr;
            info.all_tangents = info.all_tangents && member(*attributes, "TANGENT") != nullptr;
            info.all_uvs = info.all_uvs && member(*attributes, "TEXCOORD_0") != nullptr;
            const glz::generic* indices = member(primitive, "indices");
            corners += indices != nullptr ? count_of(indices) : count_of(member(*attributes, "POSITION"));
        }
        per_mesh.push_back(corners);
    }
    f64 total = 0.0;
    for (const f64 corners : per_mesh) {
        total += corners;
    }
    f64 placed = 0.0;
    for (const glz::generic& node : items(doc, "nodes")) {
        const glz::generic* mesh = member(node, "mesh");
        if (mesh != nullptr && mesh->is_number() && mesh->get_number() >= 0.0 &&
            mesh->get_number() < static_cast<f64>(per_mesh.size())) {
            placed += per_mesh[static_cast<usize>(mesh->get_number())];
        }
    }
    return std::max(total, placed);
}

void warn_ignored_material_settings(const glz::generic& doc, GlbInfo& info) {
    for (const glz::generic& material : items(doc, "materials")) {
        const auto differs = [&](const char* slot, const char* key) {
            const glz::generic* texture = member(material, slot);
            const glz::generic* value = texture != nullptr ? member(*texture, key) : nullptr;
            return value != nullptr && value->is_number() && value->get_number() != 1.0;
        };
        if (differs("normalTexture", "scale")) {
            info.warnings.emplace_back("normalTexture.scale is ignored (1 is used).");
        }
        if (differs("occlusionTexture", "strength")) {
            info.warnings.emplace_back("occlusionTexture.strength is ignored (1 is used).");
        }
        for (const char* slot : {"normalTexture", "occlusionTexture", "emissiveTexture"}) {
            if (differs(slot, "texCoord") && member(*member(material, slot), "texCoord")->get_number() != 0.0) {
                info.warnings.emplace_back(std::string(slot) + " uses a second UV set; TEXCOORD_0 is used.");
            }
        }
    }
}

} // namespace

Result<GlbInfo> inspect_glb(const std::filesystem::path& path) {
    if (lower_extension(path) != ".glb") {
        return make_error(ErrorCode::InvalidArgument, "source must be a .glb file: " + to_utf8(path));
    }
    auto bytes = read_bytes(path);
    if (!bytes) {
        return std::unexpected(bytes.error());
    }
    u32 chunk_length = 0;
    if (bytes->size() >= 20) {
        std::memcpy(&chunk_length, bytes->data() + 12, sizeof(chunk_length));
    }
    if (bytes->size() < 20 || std::memcmp(bytes->data(), "glTF", 4) != 0 ||
        std::memcmp(bytes->data() + 16, "JSON", 4) != 0 || chunk_length > bytes->size() - 20) {
        return make_error(ErrorCode::ParseError, "Not a binary glTF: " + to_utf8(path));
    }
    const std::string json(reinterpret_cast<const char*>(bytes->data() + 20), chunk_length);
    // The recursive JSON parser must not see a pathologically nested document.
    if (json_nesting_depth(json) > 64u) {
        return make_error(ErrorCode::ParseError, "glTF JSON is nested too deeply.");
    }
    glz::generic doc{};
    if (glz::read_json(doc, json) || !doc.is_object()) {
        return make_error(ErrorCode::ParseError, "Failed to parse glTF JSON: " + to_utf8(path));
    }
    if (auto r = check_references(doc, path); !r) {
        return std::unexpected(r.error());
    }
    GlbInfo info;
    if (!(declared_corners(doc, info) <= static_cast<f64>(kMaxGeneratedTriangles) * 3.0)) {
        return make_error(ErrorCode::InvalidArgument, "The .glb has more than 4,000,000 triangles.");
    }
    warn_ignored_material_settings(doc, info);
    return info;
}

Result<std::vector<u8>> read_texture_file(const std::filesystem::path& path) {
    const std::string ext = lower_extension(path);
    if (ext != ".png" && ext != ".jpg" && ext != ".jpeg") {
        return make_error(ErrorCode::InvalidArgument, "Textures must be .png / .jpg: " + to_utf8(path));
    }
    return read_bytes(path);
}

Result<ImageRgba8> decode_texture_bytes(const std::vector<u8>& bytes, const std::string& what) {
    constexpr std::array<u8, 4> kPng{0x89, 'P', 'N', 'G'};
    constexpr std::array<u8, 3> kJpeg{0xFF, 0xD8, 0xFF};
    const bool png = bytes.size() > kPng.size() && std::equal(kPng.begin(), kPng.end(), bytes.begin());
    const bool jpeg = bytes.size() > kJpeg.size() && std::equal(kJpeg.begin(), kJpeg.end(), bytes.begin());
    int width = 0;
    int height = 0;
    int channels = 0;
    if ((!png && !jpeg) || bytes.size() > kMaxGeneratedInputBytes ||
        stbi_info_from_memory(bytes.data(), static_cast<int>(bytes.size()), &width, &height, &channels) == 0) {
        return make_error(ErrorCode::UnsupportedFeature, what + " is not a PNG / JPEG image.");
    }
    if (width <= 0 || height <= 0 || width > static_cast<int>(kMaxGeneratedTextureExtent) ||
        height > static_cast<int>(kMaxGeneratedTextureExtent)) {
        return make_error(ErrorCode::InvalidArgument, what + " is larger than 8192 pixels on a side.");
    }
    return load_image_rgba8_from_memory(bytes);
}

} // namespace yr::asset::generated_detail
