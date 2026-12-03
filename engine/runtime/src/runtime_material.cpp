#include "runtime_internal.hpp"

#include <filesystem>
#include <fstream>
#include <glaze/glaze.hpp>
#include <iterator>
#include <optional>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace yr::runtime {

namespace material_detail {

struct TextureRef {
    std::string path;
    std::string color_space; // "srgb" | "linear"; empty = slot default
};

struct MaterialDoc {
    std::string shader = "pbr_deferred";
    std::optional<bool> double_sided;
    std::unordered_map<std::string, f32> scalars;
    std::unordered_map<std::string, std::vector<f32>> vectors;
    // Raw so a malformed or shorthand "textures" entry never fails the whole document.
    std::unordered_map<std::string, glz::raw_json> textures;
};

/// Schema form `{ "path": ..., "color_space": ... }` or a bare path string; nullopt otherwise.
std::optional<TextureRef> parse_texture_ref(const glz::raw_json& raw) {
    TextureRef ref{};
    if (!glz::read<glz::opts{.error_on_unknown_keys = false}>(ref, raw.str)) {
        return ref;
    }
    std::string bare;
    if (!glz::read_json(bare, raw.str)) {
        return TextureRef{.path = std::move(bare)};
    }
    return std::nullopt;
}

/// Set only inside a MaterialTextureLoaderScope (the render thread's frame build).
thread_local detail::MaterialTextureLoader t_texture_loader;

} // namespace material_detail

namespace detail {

MaterialTextureLoaderScope::MaterialTextureLoaderScope(MaterialTextureLoader loader)
    : previous_(std::exchange(material_detail::t_texture_loader, std::move(loader))) {}

MaterialTextureLoaderScope::~MaterialTextureLoaderScope() {
    material_detail::t_texture_loader = std::move(previous_);
}

void apply_material_file(const std::filesystem::path& scene_dir,
                         const std::string& mat_rel_path,
                         render::PbrMaterialData& out_mat) {
    const std::filesystem::path mat_path = detail::resolve_scene_asset_path(scene_dir, mat_rel_path);
    if (mat_path.empty()) {
        return;
    }
    std::ifstream ifs(mat_path, std::ios::in | std::ios::binary);
    if (!ifs) {
        return;
    }
    const std::string text((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
    material_detail::MaterialDoc doc{};
    if (glz::read<glz::opts{.error_on_unknown_keys = false}>(doc, text)) {
        return;
    }
    if (auto it = doc.scalars.find("metallic"); it != doc.scalars.end()) {
        out_mat.metallic_factor = it->second;
    }
    if (auto it = doc.scalars.find("roughness"); it != doc.scalars.end()) {
        out_mat.roughness_factor = it->second;
    }
    // Glass/water: "transparent" (0/1), "transmission", "ior", "absorption_distance" (meters).
    if (auto it = doc.scalars.find("transparent"); it != doc.scalars.end()) {
        out_mat.transparent = it->second != 0.0f;
    }
    if (auto it = doc.scalars.find("transmission"); it != doc.scalars.end()) {
        out_mat.transmission = it->second;
    }
    if (auto it = doc.scalars.find("ior"); it != doc.scalars.end()) {
        out_mat.ior = it->second;
    }
    if (auto it = doc.scalars.find("absorption_distance"); it != doc.scalars.end()) {
        out_mat.absorption_distance = it->second;
    }
    const std::pair<const char*, f32*> extra_scalars[] = {
        {"translucency", &out_mat.translucency},
        {"detail_strength", &out_mat.detail_strength},
        {"triplanar_slope_threshold", &out_mat.triplanar_slope_threshold},
        {"triplanar_strength", &out_mat.triplanar_strength},
        {"max_refraction_path", &out_mat.max_refraction_path},
        {"water_foam_depth", &out_mat.water_foam_depth},
        {"water_normal_scroll_speed", &out_mat.water_normal_scroll_speed},
    };
    for (const auto& [name, dst] : extra_scalars) {
        if (auto it = doc.scalars.find(name); it != doc.scalars.end()) {
            *dst = it->second;
        }
    }
    if (doc.double_sided.has_value()) {
        out_mat.double_sided = *doc.double_sided;
    }
    if (auto it = doc.vectors.find("detail_tiling");
        it != doc.vectors.end() && it->second.size() >= 2) {
        out_mat.detail_tiling = {it->second[0], it->second[1]};
    }
    const std::pair<const char*, rhi::TextureHandle*> texture_slots[] = {
        {"detail_albedo", &out_mat.detail_albedo_tex},
        {"detail_normal", &out_mat.detail_normal_tex},
    };
    for (const auto& [name, dst] : texture_slots) {
        const auto it = doc.textures.find(name);
        if (it == doc.textures.end() || !material_detail::t_texture_loader) {
            continue;
        }
        const auto ref = material_detail::parse_texture_ref(it->second);
        if (!ref || ref->path.empty()) {
            continue;
        }
        const std::filesystem::path tex_path =
            detail::resolve_scene_asset_path(scene_dir, ref->path);
        if (tex_path.empty()) {
            continue;
        }
        const bool srgb = ref->color_space.empty() ? dst == &out_mat.detail_albedo_tex
                                                   : ref->color_space == "srgb";
        *dst = material_detail::t_texture_loader(tex_path, srgb);
    }
    if (auto it = doc.vectors.find("base_color");
        it != doc.vectors.end() && it->second.size() >= 3) {
        out_mat.base_color_factor = {
            it->second[0],
            it->second[1],
            it->second[2],
            it->second.size() >= 4 ? it->second[3] : 1.0f,
        };
    }
    if (auto it = doc.vectors.find("emissive");
        it != doc.vectors.end() && it->second.size() >= 3) {
        out_mat.emissive_factor = {it->second[0], it->second[1], it->second[2]};
    }
}

} // namespace detail

} // namespace yr::runtime
