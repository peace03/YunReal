// asset.import / asset.apply / material.write: an AI agent builds and binds PBR materials and
// models with MCP calls only. Every write is confined (tool_paths::confine), extension
// whitelisted and atomic.

#include "mcp_tool_paths.hpp"

#include "yunreal/asset/asset_importer.hpp"
#include "yunreal/asset/image_io.hpp"
#include "yunreal/asset/mesh_loader.hpp"

#include <array>
#include <cmath>
#include <cstring>
#include <fstream>
#include <glaze/glaze.hpp>
#include <map>
#include <optional>
#include <ostream>
#include <span>
#include <utility>

namespace yr::ai_bridge {

namespace asset_tools_detail {

namespace fs = std::filesystem;
using tool_paths::from_utf8;
using tool_paths::has_suffix;
using tool_paths::to_utf8;

constexpr std::uintmax_t kMaxAssetBytes = 256u * 1024u * 1024u;
constexpr std::array<std::string_view, 7> kTextureSlots = {
    "albedo",    "normal",        "metallic_roughness", "emissive",
    "occlusion", "detail_albedo", "detail_normal"};

struct ImportParams {
    std::string source_path;
    std::string data_base64;
    std::string file_name;
    std::string dest_dir;
    bool generate_prefab = true;
    f32 target_height_meters = 0.0f;
};

struct ImportResponse {
    bool ok = true;
    std::string kind; ///< "texture" | "model" | "environment"
    std::string path; ///< scene-relative: use it in material.write / asset.apply
    std::vector<std::string> written; ///< files created by this call (empty = already imported)
    std::optional<std::string> prefab_path;
    u32 mesh_count = 0;
    u64 triangle_count = 0;
};

struct MaterialParams {
    std::string material_path;
    std::optional<std::map<std::string, std::optional<std::string>>> textures;
    std::optional<std::vector<f64>> base_color_factor;
    std::optional<f64> metallic_factor;
    std::optional<f64> roughness_factor;
    std::optional<std::vector<f64>> emissive_factor;
    std::optional<bool> double_sided;
    std::optional<std::map<std::string, f64>> scalars;
    std::optional<std::map<std::string, std::vector<f64>>> vectors;
    bool merge = true;
};

struct MaterialResponse {
    bool ok = true;
    std::string material_path; ///< scene-relative
    bool created = false;
    std::vector<std::string> entities; ///< live entities already rendering with it
};

struct ApplyParams {
    std::string entity_id;
    std::optional<std::string> mesh;
    std::optional<std::string> material;
};

struct ApplyResponse {
    bool ok = true;
    std::string entity_id;
    std::optional<std::string> mesh;
    std::optional<std::string> material;
};

template <class T>
[[nodiscard]] Result<T> parse_params(std::string_view json, std::string_view tool) {
    T value{};
    if (auto ec = glz::read_json(value, json); ec) {
        return make_error(ErrorCode::ParseError,
                          "Failed to parse " + std::string(tool) + " parameters.",
                          glz::format_error(ec, json));
    }
    return value;
}

template <class T>
[[nodiscard]] Result<std::string> to_json(const T& value) {
    std::string out;
    if (glz::write_json(value, out)) {
        return make_error(ErrorCode::ParseError, "Failed to serialize MCP tool response.");
    }
    return out;
}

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

/// The form stored in scene / material files: relative to the scene folder when possible.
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

/// Confines `path` (relative = to the scene folder) and requires one of `suffixes` both as given
/// and after links are resolved.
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

/// Relative input is stored as given; absolute input is rebased onto the scene folder.
[[nodiscard]] std::string stored_form(const std::string& input,
                                      const fs::path& resolved,
                                      const fs::path& scene_dir) {
    const fs::path given = from_utf8(input);
    return given.is_relative() ? to_utf8(given.lexically_normal())
                               : scene_relative(resolved, scene_dir);
}

// ---- asset.import ---------------------------------------------------------------------------

[[nodiscard]] Result<std::string> decode_base64(std::string_view in) {
    std::string out;
    out.reserve(in.size() / 4 * 3);
    u32 buffer = 0;
    int bits = 0;
    usize padding = 0;
    for (const char c : in) {
        int v = -1;
        if (c >= 'A' && c <= 'Z') v = c - 'A';
        else if (c >= 'a' && c <= 'z') v = c - 'a' + 26;
        else if (c >= '0' && c <= '9') v = c - '0' + 52;
        else if (c == '+') v = 62;
        else if (c == '/') v = 63;
        else if (c == '=') { ++padding; continue; }
        else if (c == '\n' || c == '\r') continue;
        if (v < 0 || padding > 0) {
            return make_error(ErrorCode::InvalidArgument, "data_base64 is not valid base64.");
        }
        buffer = (buffer << 6) | static_cast<u32>(v);
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            out.push_back(static_cast<char>((buffer >> bits) & 0xFFu));
        }
    }
    return out;
}

/// One safe file name: no separators, drive letters, "..", leading '.' or shell metacharacters.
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

/// External file URIs (buffers, images) of a .gltf document or a .glb JSON chunk.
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

struct PlannedFile {
    fs::path target;
    std::string bytes;
};

/// Removes the files created by a failed import.
struct CreatedFiles {
    std::vector<fs::path> paths;
    bool keep = false;
    ~CreatedFiles() {
        if (!keep) {
            for (const auto& p : paths) {
                std::error_code ec;
                fs::remove(p, ec);
            }
        }
    }
};

[[nodiscard]] Result<std::string> import_asset(const McpEngineHooks& hooks,
                                               const fs::path& scene_dir,
                                               const ImportParams& p) {
    const bool inline_data = !p.data_base64.empty();
    if (inline_data == !p.source_path.empty()) {
        return make_error(ErrorCode::InvalidArgument,
                          "asset.import needs exactly one of source_path or data_base64.");
    }
    if (p.dest_dir.empty()) {
        return make_error(ErrorCode::InvalidArgument, "dest_dir is required.");
    }
    const std::string name = !p.file_name.empty() ? p.file_name
                                                  : to_utf8(from_utf8(p.source_path).filename());
    if (!is_safe_file_name(name)) {
        return make_error(ErrorCode::InvalidArgument,
                          "file_name must use [A-Za-z0-9_.-] without a leading '.': " + name);
    }
    const bool texture = has_suffix(from_utf8(name), {".png", ".jpg", ".jpeg"});
    const bool environment = has_suffix(from_utf8(name), {".hdr"});
    const bool model = has_suffix(from_utf8(name), {".gltf", ".glb"});
    if (!texture && !environment && !model) {
        return make_error(ErrorCode::InvalidArgument,
                          "Only .png/.jpg/.jpeg/.hdr/.gltf/.glb can be imported: " + name);
    }
    if (inline_data && !texture) {
        return make_error(ErrorCode::InvalidArgument, "data_base64 imports textures only.");
    }

    auto dest = tool_paths::confine(hooks, from_utf8(p.dest_dir), scene_dir, base_dir(scene_dir));
    if (!dest) {
        return std::unexpected(dest.error());
    }
    // Every target is re-checked inside dest, so a link inside it cannot redirect a write.
    const std::array<fs::path, 1> dest_root{*dest};

    std::vector<PlannedFile> plan;
    const auto add = [&](const fs::path& relative, std::string bytes) -> Result<void> {
        auto target = validate_path_within_roots(relative, dest_root);
        if (!target) {
            return std::unexpected(target.error());
        }
        if (*target != (*dest / relative).lexically_normal()) {
            return make_error(ErrorCode::InvalidArgument,
                              "Import target is a link: " + to_utf8(relative));
        }
        plan.push_back({.target = std::move(*target), .bytes = std::move(bytes)});
        return {};
    };

    if (inline_data) {
        auto bytes = decode_base64(p.data_base64);
        if (!bytes) {
            return std::unexpected(bytes.error());
        }
        if (auto r = add(from_utf8(name), std::move(*bytes)); !r) {
            return std::unexpected(r.error());
        }
    } else {
        auto source = checked_path(hooks, scene_dir, p.source_path,
                                   {".png", ".jpg", ".jpeg", ".hdr", ".gltf", ".glb"},
                                   "source_path");
        if (!source) {
            return std::unexpected(source.error());
        }
        if (to_utf8(source->extension()) != to_utf8(from_utf8(name).extension())) {
            return make_error(ErrorCode::InvalidArgument,
                              "file_name must keep the source extension.");
        }
        auto bytes = read_file(*source);
        if (!bytes) {
            return std::unexpected(bytes.error());
        }
        if (model) {
            auto uris = gltf_uris(*bytes, has_suffix(*source, {".glb"}));
            if (!uris) {
                return std::unexpected(uris.error());
            }
            const std::array<fs::path, 1> source_root{source->parent_path()};
            for (const std::string& uri : *uris) {
                const std::string decoded = percent_decode(uri);
                const fs::path rel = from_utf8(decoded).lexically_normal();
                if (decoded.find(':') != std::string::npos || rel.has_root_directory() ||
                    rel.empty() || *rel.begin() == ".." ||
                    !has_suffix(rel, {".bin", ".png", ".jpg", ".jpeg"})) {
                    return make_error(ErrorCode::InvalidArgument,
                                      "glTF references a file outside its folder or of an "
                                      "unsupported type: " + uri);
                }
                auto dep = validate_path_within_roots(rel, source_root);
                if (!dep) {
                    return std::unexpected(dep.error());
                }
                auto dep_bytes = read_file(*dep);
                if (!dep_bytes) {
                    return std::unexpected(dep_bytes.error());
                }
                if (auto r = add(rel, std::move(*dep_bytes)); !r) {
                    return std::unexpected(r.error());
                }
            }
        }
        if (auto r = add(from_utf8(name), std::move(*bytes)); !r) {
            return std::unexpected(r.error());
        }
    }

    const PlannedFile& main_file = plan.back();
    if (texture) {
        const std::span<const u8> encoded(reinterpret_cast<const u8*>(main_file.bytes.data()),
                                          main_file.bytes.size());
        if (auto image = asset::load_image_rgba8_from_memory(encoded); !image) {
            return make_error(ErrorCode::InvalidArgument, "Not a decodable image: " + name,
                              image.error().message);
        }
    } else if (environment && !main_file.bytes.starts_with("#?")) {
        return make_error(ErrorCode::InvalidArgument, "Not a Radiance .hdr file: " + name);
    }

    // Never replaces a different file: cached GPU assets and hand-edited files stay valid.
    std::vector<const PlannedFile*> to_write;
    for (const auto& file : plan) {
        std::error_code ec;
        if (!fs::exists(file.target, ec)) {
            to_write.push_back(&file);
            continue;
        }
        const auto existing = read_file(file.target);
        if (!existing || *existing != file.bytes) {
            return make_error(ErrorCode::AlreadyExists,
                              "A different file already exists (choose another file_name or "
                              "dest_dir): " + to_utf8(file.target));
        }
    }

    CreatedFiles created;
    ImportResponse resp{.kind = texture ? "texture" : (model ? "model" : "environment")};
    for (const PlannedFile* file : to_write) {
        std::error_code ec;
        fs::create_directories(file->target.parent_path(), ec);
        if (ec) {
            return make_error(ErrorCode::IoError,
                              "Failed to create folder for: " + to_utf8(file->target), ec.message());
        }
        if (auto r = write_file_atomic(file->target,
                                       [&](std::ostream& out) {
                                           out.write(file->bytes.data(),
                                                     static_cast<std::streamsize>(file->bytes.size()));
                                       });
            !r) {
            return std::unexpected(r.error());
        }
        created.paths.push_back(file->target);
        resp.written.push_back(scene_relative(file->target, scene_dir));
    }
    resp.path = scene_relative(main_file.target, scene_dir);

    if (model) {
        const std::string target_utf8 = to_utf8(main_file.target);
        auto loaded = asset::load_gltf_scene(target_utf8);
        if (!loaded) {
            return std::unexpected(loaded.error());
        }
        resp.mesh_count = static_cast<u32>(loaded->meshes.size());
        for (const auto& mesh : loaded->meshes) {
            resp.triangle_count += mesh.indices.size() / 3;
        }
        if (p.generate_prefab) {
            const std::string stem = to_utf8(main_file.target.stem());
            const fs::path prefab = *dest / from_utf8(stem + ".yun.prefab.json");
            std::error_code ec;
            if (!fs::exists(prefab, ec)) { // an existing (possibly edited) prefab is kept
                auto report = asset::import_gltf_asset(
                    {.source_gltf_path = target_utf8,
                     .output_dir = to_utf8(*dest),
                     .prefab_name = stem,
                     .target_height_meters = p.target_height_meters});
                if (!report) {
                    return std::unexpected(report.error());
                }
            }
            resp.prefab_path = scene_relative(prefab, scene_dir);
        }
    }
    created.keep = true;
    return to_json(resp);
}

// ---- material.write -------------------------------------------------------------------------

[[nodiscard]] bool all_finite(const std::vector<f64>& values) {
    return std::ranges::all_of(values, [](f64 v) { return std::isfinite(v); });
}

[[nodiscard]] glz::generic number_array(const std::vector<f64>& values) {
    glz::generic::array_t out;
    for (const f64 v : values) {
        glz::generic item{};
        item = v;
        out.push_back(std::move(item));
    }
    glz::generic result{};
    result = std::move(out);
    return result;
}

/// The object member `key` of `parent`, replacing anything that is not an object.
[[nodiscard]] glz::generic::object_t& object_member(glz::generic::object_t& parent,
                                                    const std::string& key) {
    glz::generic& value = parent[key];
    if (!value.is_object()) {
        value = glz::generic::object_t{};
    }
    return value.get_object();
}

[[nodiscard]] Result<std::string> write_material(const McpEngineHooks& hooks,
                                                 const fs::path& scene_dir,
                                                 const MaterialParams& p) {
    auto target = checked_path(hooks, scene_dir, p.material_path, {".yun.mat.json"},
                               "material_path");
    if (!target) {
        return std::unexpected(target.error());
    }

    const auto bad = [](const std::string& what) {
        return make_error(ErrorCode::InvalidArgument, what);
    };
    const auto unit = [](f64 v) { return std::isfinite(v) && v >= 0.0 && v <= 1.0; };
    if ((p.metallic_factor && !unit(*p.metallic_factor)) ||
        (p.roughness_factor && !unit(*p.roughness_factor))) {
        return bad("metallic_factor and roughness_factor must be in [0, 1].");
    }
    if (p.base_color_factor &&
        (p.base_color_factor->size() < 3 || p.base_color_factor->size() > 4 ||
         !std::ranges::all_of(*p.base_color_factor, unit))) {
        return bad("base_color_factor must be 3 or 4 numbers in [0, 1].");
    }
    if (p.emissive_factor &&
        (p.emissive_factor->size() != 3 || !all_finite(*p.emissive_factor) ||
         std::ranges::any_of(*p.emissive_factor, [](f64 v) { return v < 0.0; }))) {
        return bad("emissive_factor must be 3 non-negative numbers.");
    }

    glz::generic doc{};
    doc = glz::generic::object_t{};
    std::error_code ec;
    const bool exists = fs::exists(*target, ec);
    if (exists && p.merge) {
        auto text = read_file(*target);
        if (!text) {
            return std::unexpected(text.error());
        }
        if (glz::read_json(doc, *text) || !doc.is_object()) {
            return make_error(ErrorCode::ParseError,
                              "Existing material is not a JSON object (pass merge=false to "
                              "replace it): " + p.material_path);
        }
    }
    auto& root = doc.get_object();
    root["version"] = std::string("1.0");
    if (!root.contains("shader")) {
        root["shader"] = std::string("pbr_deferred");
    }
    if (p.double_sided) {
        root["double_sided"] = *p.double_sided;
    }

    if (p.textures) {
        for (const auto& [slot, path] : *p.textures) {
            if (std::ranges::find(kTextureSlots, slot) == kTextureSlots.end()) {
                return bad("Unknown texture slot: " + slot);
            }
            auto& textures = object_member(root, "textures");
            if (!path || path->empty()) {
                textures.erase(slot);
                continue;
            }
            auto resolved = checked_path(hooks, scene_dir, *path, {".png", ".jpg", ".jpeg"},
                                         "texture '" + slot + "'");
            if (!resolved) {
                return std::unexpected(resolved.error());
            }
            if (!fs::is_regular_file(*resolved, ec)) {
                return make_error(ErrorCode::NotFound,
                                  "Texture '" + slot + "' not found: " + *path);
            }
            const bool srgb =
                slot == "albedo" || slot == "emissive" || slot == "detail_albedo";
            glz::generic::object_t ref;
            ref["path"] = stored_form(*path, *resolved, scene_dir);
            ref["color_space"] = std::string(srgb ? "srgb" : "linear");
            textures[slot] = std::move(ref);
        }
    }

    // Explicit scalars / vectors first; the named PBR factors win over them.
    if (p.scalars) {
        for (const auto& [key, value] : *p.scalars) {
            if (!std::isfinite(value)) {
                return bad("scalars." + key + " must be finite.");
            }
            object_member(root, "scalars")[key] = value;
        }
    }
    if (p.vectors) {
        for (const auto& [key, value] : *p.vectors) {
            if (value.size() < 2 || value.size() > 4 || !all_finite(value)) {
                return bad("vectors." + key + " must be 2 to 4 finite numbers.");
            }
            object_member(root, "vectors")[key] = number_array(value);
        }
    }
    if (p.metallic_factor) {
        object_member(root, "scalars")["metallic"] = *p.metallic_factor;
    }
    if (p.roughness_factor) {
        object_member(root, "scalars")["roughness"] = *p.roughness_factor;
    }
    if (p.base_color_factor) {
        object_member(root, "vectors")["base_color"] = number_array(*p.base_color_factor);
    }
    if (p.emissive_factor) {
        object_member(root, "vectors")["emissive"] = number_array(*p.emissive_factor);
    }

    std::string text;
    if (glz::write<glz::opts{.prettify = true}>(doc, text)) {
        return make_error(ErrorCode::ParseError, "Failed to serialize material.");
    }
    fs::create_directories(target->parent_path(), ec);
    if (ec) {
        return make_error(ErrorCode::IoError, "Failed to create material folder.", ec.message());
    }
    if (auto r = write_file_atomic(*target, [&](std::ostream& out) { out << text << '\n'; }); !r) {
        return std::unexpected(r.error());
    }

    MaterialResponse resp{.material_path = stored_form(p.material_path, *target, scene_dir),
                          .created = !exists};
    if (hooks.on_material_written) {
        resp.entities = hooks.on_material_written(*target);
    }
    return to_json(resp);
}

// ---- asset.apply ----------------------------------------------------------------------------

[[nodiscard]] Result<std::string> apply_asset(const McpEngineHooks& hooks,
                                              const fs::path& scene_dir,
                                              ApplyParams p) {
    if (!hooks.apply_asset) {
        return make_error(ErrorCode::UnsupportedFeature, "asset.apply hook is not bound.");
    }
    if (p.entity_id.empty() || (!p.mesh && !p.material)) {
        return make_error(ErrorCode::InvalidArgument,
                          "asset.apply needs entity_id and at least one of mesh / material.");
    }
    const auto check = [&](std::string& path,
                           std::initializer_list<std::string_view> suffixes,
                           std::string_view what) -> Result<void> {
        auto resolved = checked_path(hooks, scene_dir, path, suffixes, what);
        if (!resolved) {
            return std::unexpected(resolved.error());
        }
        std::error_code ec;
        if (!fs::is_regular_file(*resolved, ec)) {
            return make_error(ErrorCode::NotFound, std::string(what) + " not found: " + path);
        }
        path = stored_form(path, *resolved, scene_dir);
        return {};
    };
    if (p.mesh && *p.mesh != "procedural://cube" && *p.mesh != "procedural://uv_sphere") {
        if (auto r = check(*p.mesh, {".gltf", ".glb"}, "mesh"); !r) {
            return std::unexpected(r.error());
        }
    }
    if (p.material && !p.material->empty()) { // "" removes the material override
        if (auto r = check(*p.material, {".yun.mat.json"}, "material"); !r) {
            return std::unexpected(r.error());
        }
    }
    if (auto r = hooks.apply_asset(p.entity_id, p.mesh, p.material); !r) {
        return std::unexpected(r.error());
    }
    return to_json(ApplyResponse{.entity_id = p.entity_id, .mesh = p.mesh, .material = p.material});
}

} // namespace asset_tools_detail

void register_asset_tools(IMcpToolRegistry& registry,
                          const McpEngineHooks& hooks,
                          std::function<std::filesystem::path()> scene_dir) {
    using namespace asset_tools_detail;
    const auto notify = [](const McpEngineHooks& h, std::string_view tool,
                           const Result<std::string>& result) {
        if (result && h.on_live_sync) {
            h.on_live_sync(tool, *result);
        }
    };

    registry.register_tool(
        McpToolInfo{
            .name = "asset.import",
            .description =
                "Imports a texture (.png/.jpg/.hdr) or model (.gltf/.glb with its buffers and "
                "images) into dest_dir, from source_path or inline data_base64 (textures). "
                "Relative paths are relative to the scene folder. Never overwrites a different file.",
            .input_schema_json = R"({"type":"object","properties":{"source_path":{"type":"string"},"data_base64":{"type":"string"},"file_name":{"type":"string"},"dest_dir":{"type":"string"},"generate_prefab":{"type":"boolean","default":true},"target_height_meters":{"type":"number","default":0}},"required":["dest_dir"]})",
        },
        [hooks, scene_dir, notify](std::string_view params_json) -> Result<std::string> {
            auto p = parse_params<ImportParams>(params_json, "asset.import");
            if (!p) {
                return std::unexpected(p.error());
            }
            auto result = import_asset(hooks, scene_dir(), *p);
            notify(hooks, "asset.import", result);
            return result;
        });

    registry.register_tool(
        McpToolInfo{
            .name = "material.write",
            .description =
                "Creates or updates a .yun.mat.json PBR material (texture slots + factors). "
                "Live entities using it re-render with it immediately.",
            .input_schema_json = R"({"type":"object","properties":{"material_path":{"type":"string"},"textures":{"type":"object","properties":{"albedo":{"type":["string","null"]},"normal":{"type":["string","null"]},"metallic_roughness":{"type":["string","null"]},"emissive":{"type":["string","null"]},"occlusion":{"type":["string","null"]},"detail_albedo":{"type":["string","null"]},"detail_normal":{"type":["string","null"]}},"additionalProperties":false},"base_color_factor":{"type":"array","items":{"type":"number"},"minItems":3,"maxItems":4},"metallic_factor":{"type":"number"},"roughness_factor":{"type":"number"},"emissive_factor":{"type":"array","items":{"type":"number"},"minItems":3,"maxItems":3},"double_sided":{"type":"boolean"},"scalars":{"type":"object"},"vectors":{"type":"object"},"merge":{"type":"boolean","default":true}},"required":["material_path"]})",
        },
        [hooks, scene_dir, notify](std::string_view params_json) -> Result<std::string> {
            auto p = parse_params<MaterialParams>(params_json, "material.write");
            if (!p) {
                return std::unexpected(p.error());
            }
            auto result = write_material(hooks, scene_dir(), *p);
            notify(hooks, "material.write", result);
            return result;
        });

    registry.register_tool(
        McpToolInfo{
            .name = "asset.apply",
            .description = "Binds a mesh and/or .yun.mat.json to a live entity's MeshRenderer "
                           "(material \"\" removes the override).",
            .input_schema_json = R"({"type":"object","properties":{"entity_id":{"type":"string"},"mesh":{"type":"string"},"material":{"type":"string"}},"required":["entity_id"]})",
        },
        [hooks, scene_dir, notify](std::string_view params_json) -> Result<std::string> {
            auto p = parse_params<ApplyParams>(params_json, "asset.apply");
            if (!p) {
                return std::unexpected(p.error());
            }
            auto result = apply_asset(hooks, scene_dir(), std::move(*p));
            notify(hooks, "asset.apply", result);
            return result;
        });
}

} // namespace yr::ai_bridge
