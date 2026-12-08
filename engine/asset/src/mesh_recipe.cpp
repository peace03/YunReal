// Clean-room JSON operation tree -> manifold::Manifold per part (see mesh_recipe.hpp).

#include "mesh_recipe_internal.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <exception>
#include <format>
#include <map>
#include <set>
#include <string>

namespace yr::asset {

namespace {

using namespace recipe_detail;

[[nodiscard]] bool is_safe_name(std::string_view name) {
    return !name.empty() && name.size() <= 64 && std::ranges::all_of(name, [](char c) {
        return std::isalnum(static_cast<unsigned char>(c)) || c == '_' || c == '-' || c == '.';
    });
}

[[nodiscard]] Result<std::array<f32, 4>> color(const Object& obj, const std::string& key,
                                               const std::string& path, std::array<f32, 4> fallback,
                                               std::size_t components) {
    const auto it = obj.find(key);
    if (it == obj.end()) {
        return fallback;
    }
    const std::string where = path + "." + key;
    if (!it->second.is_array() || it->second.get_array().size() < 3 ||
        it->second.get_array().size() > components) {
        return bad(where, std::format("must hold 3{} numbers", components == 4 ? " or 4" : ""));
    }
    std::array<f32, 4> out = fallback;
    for (std::size_t i = 0; i < it->second.get_array().size(); ++i) {
        const Json& e = it->second.get_array()[i];
        if (!e.is_number() || !std::isfinite(e.get_number()) || e.get_number() < 0.0 ||
            e.get_number() > (components == 4 ? 1.0 : 1000.0)) {
            return bad(where, "components must be finite and in range");
        }
        out[i] = static_cast<f32>(e.get_number());
    }
    return out;
}

[[nodiscard]] Result<std::vector<RecipeMaterial>> parse_materials(const Object& root) {
    std::vector<RecipeMaterial> out;
    const auto it = root.find("materials");
    if (it == root.end()) {
        return out;
    }
    if (!it->second.is_object()) {
        return bad("materials", "must be an object of name -> material");
    }
    for (const auto& [name, value] : it->second.get_object()) {
        const std::string path = "materials." + name;
        if (!is_safe_name(name) || !value.is_object()) {
            return bad(path, "names use [A-Za-z0-9_.-] (max 64) and values are objects");
        }
        const Object& m = value.get_object();
        if (auto r = only_keys(m, {"base_color", "metallic", "roughness", "emissive"}, path); !r) {
            return std::unexpected(r.error());
        }
        RecipeMaterial mat{.name = name};
        auto base = color(m, "base_color", path, mat.base_color, 4);
        auto emissive = color(m, "emissive", path, {0, 0, 0, 0}, 3);
        auto metallic = number(m, "metallic", path, mat.metallic, 0.0, 1.0);
        auto roughness = number(m, "roughness", path, mat.roughness, 0.0, 1.0);
        if (!base) return std::unexpected(base.error());
        if (!emissive) return std::unexpected(emissive.error());
        if (!metallic) return std::unexpected(metallic.error());
        if (!roughness) return std::unexpected(roughness.error());
        mat.base_color = *base;
        mat.emissive = {(*emissive)[0], (*emissive)[1], (*emissive)[2]};
        mat.metallic = static_cast<f32>(*metallic);
        mat.roughness = static_cast<f32>(*roughness);
        out.push_back(std::move(mat));
    }
    return out;
}

[[nodiscard]] Result<MeshRecipeModel> build(const Json& doc, const MeshRecipeLimits& limits) {
    if (!doc.is_object()) {
        return bad("$", "the recipe must be a JSON object");
    }
    const Object& root = doc.get_object();
    if (auto r = only_keys(root, {"version", "units", "segments", "hard_angle_deg", "uv_scale",
                                  "materials", "lint", "parts"}, "$");
        !r) {
        return std::unexpected(r.error());
    }
    MeshRecipeModel model;
    Ctx ctx{.limits = limits};
    auto segments = number(root, "segments", "$", 32, 3, limits.max_segments);
    auto hard = number(root, "hard_angle_deg", "$", model.hard_angle_deg, 0.0, 180.0);
    auto uv_scale = number(root, "uv_scale", "$", model.uv_scale, 1e-3, 1e3);
    if (!segments) return std::unexpected(segments.error());
    if (!hard) return std::unexpected(hard.error());
    if (!uv_scale) return std::unexpected(uv_scale.error());
    ctx.segments = static_cast<u32>(*segments);
    model.hard_angle_deg = static_cast<f32>(*hard);
    model.uv_scale = static_cast<f32>(*uv_scale);
    if (const auto it = root.find("units"); it != root.end() &&
        (!it->second.is_string() || it->second.get_string() != "m")) {
        return bad("$.units", "only \"m\" (meters) is supported");
    }

    auto materials = parse_materials(root);
    if (!materials) {
        return std::unexpected(materials.error());
    }
    model.materials = std::move(*materials);

    if (const auto it = root.find("lint"); it != root.end()) {
        std::string text;
        if (!it->second.is_object() || glz::write_json(it->second, text)) {
            return bad("$.lint", "must be an object");
        }
        if (auto r = parse_mesh_lint_options(text, model.lint); !r) {
            return std::unexpected(r.error());
        }
    }

    const auto parts_it = root.find("parts");
    if (parts_it == root.end() || !parts_it->second.is_array() || parts_it->second.get_array().empty()) {
        return bad("$.parts", "must be a non-empty array");
    }
    const auto& parts = parts_it->second.get_array();
    if (parts.size() > limits.max_parts) {
        return bad("$.parts", std::format("more than {} parts", limits.max_parts));
    }
    std::set<std::string> names;
    bool uses_default = false;
    for (std::size_t i = 0; i < parts.size(); ++i) {
        const std::string path = std::format("parts[{}]", i);
        if (!parts[i].is_object()) {
            return bad(path, "must be an object");
        }
        const Object& p = parts[i].get_object();
        if (auto r = only_keys(p, {"name", "material", "shape"}, path); !r) {
            return std::unexpected(r.error());
        }
        const auto name = p.find("name");
        if (name == p.end() || !name->second.is_string() || !is_safe_name(name->second.get_string()) ||
            !names.insert(name->second.get_string()).second) {
            return bad(path + ".name", "a unique name of [A-Za-z0-9_.-] (max 64) is required");
        }
        std::string material = "default";
        if (const auto m = p.find("material"); m != p.end()) {
            if (!m->second.is_string() ||
                std::ranges::none_of(model.materials, [&](const RecipeMaterial& rm) {
                    return rm.name == m->second.get_string();
                })) {
                return bad(path + ".material", "must name an entry of \"materials\"");
            }
            material = m->second.get_string();
        } else {
            uses_default = true;
        }
        const auto shape = p.find("shape");
        if (shape == p.end()) {
            return bad(path, "\"shape\" is required");
        }
        auto solid = eval(shape->second, path + ".shape", 1, ctx);
        if (!solid) {
            return std::unexpected(solid.error());
        }
        if (const auto status = solid->Status(); status != Manifold::Error::NoError) {
            return bad(path, std::string("CSG evaluation failed: ") + csg_detail::status_name(status));
        }
        if (solid->NumTri() > limits.max_triangles) {
            return bad(path, "the evaluated part has too many triangles");
        }
        model.parts.push_back(csg_detail::to_part(*solid, name->second.get_string(), material));
    }
    if (uses_default && std::ranges::none_of(model.materials, [](const RecipeMaterial& m) {
            return m.name == "default";
        })) {
        model.materials.push_back(RecipeMaterial{.name = "default"});
    }
    return model;
}

} // namespace

u32 json_nesting_depth(std::string_view text) {
    u32 depth = 0;
    u32 deepest = 0;
    bool in_string = false;
    bool escaped = false;
    for (const char c : text) {
        if (in_string) {
            if (escaped) {
                escaped = false;
            } else if (c == '\\') {
                escaped = true;
            } else if (c == '"') {
                in_string = false;
            }
        } else if (c == '"') {
            in_string = true;
        } else if (c == '[' || c == '{') {
            deepest = std::max(deepest, ++depth);
        } else if ((c == ']' || c == '}') && depth > 0) {
            --depth;
        }
    }
    return deepest;
}

Result<MeshRecipeModel> build_mesh_recipe(std::string_view json, const MeshRecipeLimits& limits) {
    const auto start = std::chrono::steady_clock::now();
    if (json.size() > limits.max_json_bytes) {
        return make_error(ErrorCode::InvalidArgument,
                          std::format("Mesh recipe is larger than {} bytes.", limits.max_json_bytes));
    }
    // Each node level is an object plus its children array.
    if (json_nesting_depth(json) > 2u * limits.max_depth + 8u) {
        return make_error(ErrorCode::InvalidArgument, "Mesh recipe is nested too deeply.");
    }
    Json doc{};
    if (auto ec = glz::read_json(doc, json); ec) {
        return make_error(ErrorCode::ParseError, "Failed to parse mesh recipe JSON.",
                          glz::format_error(ec, json));
    }
    try {
        auto model = build(doc, limits);
        if (model) {
            model->build_ms = csg_detail::elapsed_ms(start);
        }
        return model;
    } catch (const std::exception& e) {
        return make_error(ErrorCode::Unknown, "Mesh recipe evaluation failed.", e.what());
    }
}

} // namespace yr::asset
