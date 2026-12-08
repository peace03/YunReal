// Path, payload and file content checks of the asset tools.

#include "mcp_asset_internal.hpp"

#include "yunreal/asset/dds.hpp"
#include "yunreal/asset/image_io.hpp"

#include <cstring>
#include <fstream>
#include <span>

namespace yr::ai_bridge::asset_tools_detail {

[[nodiscard]] Result<std::string> read_file(const fs::path& path) {
    std::error_code ec;
    if (!fs::is_regular_file(path, ec) || ec) {
        return make_error(ErrorCode::NotFound, "File not found: " + to_utf8(path));
    }
    const auto size = fs::file_size(path, ec);
    if (ec || size > kMaxAssetBytes) {
        return make_error(ErrorCode::InvalidArgument, "File is too large: " + to_utf8(path));
    }
    std::ifstream file(path, std::ios::in | std::ios::binary);
    std::string bytes(static_cast<usize>(size), '\0');
    if (!file.read(bytes.data(), static_cast<std::streamsize>(bytes.size()))) {
        return make_error(ErrorCode::IoError, "Failed to read file: " + to_utf8(path));
    }
    return bytes;
}

[[nodiscard]] std::string scene_relative(const fs::path& resolved, const fs::path& scene_dir) {
    if (!scene_dir.empty()) {
        std::error_code ec;
        const fs::path base = fs::weakly_canonical(scene_dir, ec);
        const fs::path rel = ec ? fs::path{} : resolved.lexically_relative(base);
        if (!rel.empty()) {
            return to_utf8(rel);
        }
    }
    return to_utf8(resolved);
}

[[nodiscard]] fs::path base_dir(const fs::path& scene_dir) {
    std::error_code ec;
    return scene_dir.empty() ? fs::current_path(ec) : scene_dir;
}

[[nodiscard]] Result<fs::path> checked_path(const McpEngineHooks& hooks,
                                            const fs::path& scene_dir,
                                            const std::string& path,
                                            std::initializer_list<std::string_view> suffixes,
                                            std::string_view what) {
    if (path.empty() || !has_suffix(from_utf8(path), suffixes)) {
        return make_error(ErrorCode::InvalidArgument,
                          std::string(what) + " has an unsupported extension: " + path);
    }
    auto resolved =
        tool_paths::confine(hooks, from_utf8(path), scene_dir, base_dir(scene_dir));
    if (resolved && !has_suffix(*resolved, suffixes)) {
        return make_error(ErrorCode::InvalidArgument,
                          std::string(what) + " resolves to an unsupported file type: " + path);
    }
    return resolved;
}

[[nodiscard]] std::string stored_form(const std::string& input,
                                      const fs::path& resolved,
                                      const fs::path& scene_dir) {
    const fs::path given = from_utf8(input);
    return given.is_relative() ? to_utf8(given.lexically_normal())
                               : scene_relative(resolved, scene_dir);
}

[[nodiscard]] Result<std::string> decode_base64(std::string_view in, std::uintmax_t max_bytes) {
    const auto invalid = [] {
        return make_error(ErrorCode::InvalidArgument, "data_base64 is not valid base64.");
    };
    const auto too_large = [] {
        return make_error(ErrorCode::InvalidArgument, "data_base64 is too large.");
    };
    if (in.size() > base64_length(max_bytes)) {
        return too_large();
    }
    if (in.size() % 4 != 0) {
        return invalid();
    }
    const usize padding = in.ends_with("==") ? 2u : (in.ends_with('=') ? 1u : 0u);
    const usize size = in.size() / 4 * 3 - padding;
    if (size > max_bytes) {
        return too_large();
    }
    std::string out;
    out.reserve(size);
    u32 buffer = 0;
    int bits = 0;
    for (const char c : in.substr(0, in.size() - padding)) {
        int v = -1;
        if (c >= 'A' && c <= 'Z') v = c - 'A';
        else if (c >= 'a' && c <= 'z') v = c - 'a' + 26;
        else if (c >= '0' && c <= '9') v = c - '0' + 52;
        else if (c == '+') v = 62;
        else if (c == '/') v = 63;
        if (v < 0) {
            return invalid();
        }
        buffer = (buffer << 6) | static_cast<u32>(v);
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            out.push_back(static_cast<char>((buffer >> bits) & 0xFFu));
        }
    }
    if ((buffer & ((1u << bits) - 1u)) != 0) {
        return invalid();
    }
    return out;
}

[[nodiscard]] Result<void> check_texture(std::string_view bytes, const std::string& name) {
    if (has_suffix(from_utf8(name), {".dds"})) {
        const std::span<const u8> data(reinterpret_cast<const u8*>(bytes.data()), bytes.size());
        if (auto info = asset::parse_dds_header(data, data.size()); !info) {
            return make_error(ErrorCode::InvalidArgument, "Not a supported DDS texture: " + name,
                              info.error().message);
        }
        return {};
    }
    if (bytes.starts_with("#?")) {
        return make_error(ErrorCode::InvalidArgument, "HDR data is not an LDR texture: " + name);
    }
    const std::span<const u8> encoded(reinterpret_cast<const u8*>(bytes.data()), bytes.size());
    if (auto image = asset::load_image_rgba8_from_memory(encoded); !image) {
        return make_error(ErrorCode::InvalidArgument, "Not a decodable image: " + name,
                          image.error().message);
    }
    return {};
}

[[nodiscard]] bool is_safe_file_name(std::string_view name) {
    return !name.empty() && name.front() != '.' && name.find("..") == std::string_view::npos &&
           std::ranges::all_of(name, [](char c) {
               return std::isalnum(static_cast<unsigned char>(c)) || c == '_' || c == '-' || c == '.';
           });
}

[[nodiscard]] std::string percent_decode(std::string_view uri) {
    std::string out;
    for (usize i = 0; i < uri.size(); ++i) {
        if (uri[i] == '%' && i + 2 < uri.size() &&
            std::isxdigit(static_cast<unsigned char>(uri[i + 1])) &&
            std::isxdigit(static_cast<unsigned char>(uri[i + 2]))) {
            out.push_back(static_cast<char>(
                std::stoi(std::string(uri.substr(i + 1, 2)), nullptr, 16)));
            i += 2;
        } else {
            out.push_back(uri[i]);
        }
    }
    return out;
}

[[nodiscard]] Result<std::vector<std::string>> gltf_uris(const std::string& bytes, bool binary) {
    std::string_view json = bytes;
    if (binary) {
        u32 chunk_length = 0;
        if (bytes.size() < 20 || !bytes.starts_with("glTF")) {
            return make_error(ErrorCode::ParseError, "Not a GLB file.");
        }
        std::memcpy(&chunk_length, bytes.data() + 12, sizeof(chunk_length));
        if (bytes.compare(16, 4, "JSON") != 0 || chunk_length > bytes.size() - 20) {
            return make_error(ErrorCode::ParseError, "Malformed GLB JSON chunk.");
        }
        json = json.substr(20, chunk_length);
    }
    glz::generic doc{};
    if (glz::read_json(doc, std::string(json)) || !doc.is_object()) {
        return make_error(ErrorCode::ParseError, "Failed to parse glTF JSON.");
    }
    std::vector<std::string> uris;
    auto& root = doc.get_object();
    for (const char* section : {"buffers", "images"}) {
        const auto it = root.find(section);
        if (it == root.end() || !it->second.is_array()) {
            continue;
        }
        for (auto& item : it->second.get_array()) {
            if (!item.is_object()) {
                continue;
            }
            const auto uri = item.get_object().find("uri");
            if (uri != item.get_object().end() && uri->second.is_string() &&
                !uri->second.get_string().starts_with("data:")) {
                uris.push_back(uri->second.get_string());
            }
        }
    }
    return uris;
}

} // namespace yr::ai_bridge::asset_tools_detail
