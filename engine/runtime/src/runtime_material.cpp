#include "runtime_internal.hpp"

#include <filesystem>
#include <fstream>
#include <glaze/glaze.hpp>
#include <iterator>
#include <string>
#include <unordered_map>
#include <vector>

namespace yr::runtime {

namespace material_detail {

struct MaterialDoc {
    std::string shader = "pbr_deferred";
    std::unordered_map<std::string, f32> scalars;
    std::unordered_map<std::string, std::vector<f32>> vectors;
};

} // namespace material_detail

namespace detail {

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
