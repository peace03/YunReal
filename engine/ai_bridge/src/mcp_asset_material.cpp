// material.write (.yun.mat.json PBR materials) and asset.apply (binding to live entities).

#include "mcp_asset_internal.hpp"

#include "yunreal/asset/dds.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <span>
#include <cmath>
#include <ostream>

namespace yr::ai_bridge::asset_tools_detail {

namespace {

constexpr std::array<std::string_view, 8> kTextureSlots = {
    "albedo",    "normal",        "metallic_roughness", "emissive",
    "occlusion", "detail_albedo", "detail_normal",      "height"};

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

} // namespace

// ---- material.write -------------------------------------------------------------------------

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
    if (p.per_instance_variation && !unit(*p.per_instance_variation)) {
        return bad("per_instance_variation must be in [0, 1].");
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

    std::optional<std::string> alpha_mode = p.alpha_mode; // upper case, as glTF spells it
    if (alpha_mode) {
        std::ranges::transform(*alpha_mode, alpha_mode->begin(), [](char c) {
            return static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
        });
        if (!alpha_mode->empty() && *alpha_mode != "OPAQUE" && *alpha_mode != "MASK" && *alpha_mode != "BLEND") {
            return bad("alpha_mode must be OPAQUE, MASK or BLEND (\"\" removes it).");
        }
    }
    if (p.alpha_cutoff && !(std::isfinite(*p.alpha_cutoff) && (*p.alpha_cutoff < 0.0 ||
                                                              (*p.alpha_cutoff > 0.0 && *p.alpha_cutoff <= 1.0)))) {
        return bad("alpha_cutoff must be in (0, 1] (a negative value removes it).");
    }
    if (p.uv_transform) {
        const auto& t = *p.uv_transform;
        const std::vector<f64> all{t.offset[0], t.offset[1], t.scale[0], t.scale[1], t.rotation};
        if (!all_finite(all) || t.scale[0] == 0.0 || t.scale[1] == 0.0) {
            return bad("uv_transform needs finite offset / scale / rotation and a non-zero scale.");
        }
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
    if (alpha_mode) {
        if (alpha_mode->empty()) {
            root.erase("alpha_mode");
        } else {
            root["alpha_mode"] = *alpha_mode;
        }
    }
    if (p.alpha_cutoff) {
        if (*p.alpha_cutoff < 0.0) {
            root.erase("alpha_cutoff");
        } else {
            root["alpha_cutoff"] = *p.alpha_cutoff;
        }
    }
    if (p.reset_uv_transform) {
        root.erase("uv_transform");
    }
    if (p.uv_transform) {
        glz::generic::object_t t;
        t["offset"] = number_array({p.uv_transform->offset[0], p.uv_transform->offset[1]});
        t["scale"] = number_array({p.uv_transform->scale[0], p.uv_transform->scale[1]});
        t["rotation"] = p.uv_transform->rotation;
        root["uv_transform"] = std::move(t);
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
            auto resolved = checked_path(hooks, scene_dir, *path, kTextureSuffixes,
                                         "texture '" + slot + "'");
            if (!resolved) {
                return std::unexpected(resolved.error());
            }
            if (!fs::is_regular_file(*resolved, ec)) {
                return make_error(ErrorCode::NotFound,
                                  "Texture '" + slot + "' not found: " + *path);
            }
            const auto bytes = read_file(*resolved);
            if (!bytes) {
                return std::unexpected(bytes.error());
            }
            if (auto r = check_texture(*bytes, *path); !r) {
                return std::unexpected(r.error());
            }
            const bool srgb =
                slot == "albedo" || slot == "emissive" || slot == "detail_albedo";
            if (has_suffix(*resolved, {".dds"}) && (srgb || slot == "metallic_roughness")) {
                const std::span<const u8> data(reinterpret_cast<const u8*>(bytes->data()), bytes->size());
                const auto info = asset::parse_dds_header(data, data.size());
                if (info && info->format == asset::BcFormat::BC5Unorm) {
                    return bad("Texture '" + slot + "' needs color channels; BC5 holds only two: " + *path);
                }
            }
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
    if (p.per_instance_variation) {
        object_member(root, "scalars")["per_instance_variation"] = *p.per_instance_variation;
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
    if (hooks.asset_warnings) {
        resp.warnings = hooks.asset_warnings({}, *target);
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
    if (p.mesh && *p.mesh != "procedural://cube" && *p.mesh != "procedural://uv_sphere" &&
        *p.mesh != "procedural://cylinder") {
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
    ApplyResponse resp{.entity_id = p.entity_id, .mesh = p.mesh, .material = p.material, .warnings = {}};
    if (hooks.asset_warnings) {
        resp.warnings = hooks.asset_warnings(p.entity_id, {});
    }
    return to_json(resp);
}

} // namespace yr::ai_bridge::asset_tools_detail
