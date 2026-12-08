// Orchestration of the generated-asset bridge: textures to BC DDS, material file, outputs.

#include "generated_asset_internal.hpp"
#include "generated_asset_output.hpp"
#include "mesh_glb_internal.hpp"

#include "yunreal/asset/asset_importer.hpp"
#include "yunreal/asset/dds.hpp"
#include "yunreal/core/vfs.hpp"

#include <glaze/glaze.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <format>
#include <map>

namespace yr::asset {

namespace generated_detail {

// .yun.mat.json shape (glaze reflection needs external linkage).
struct MatTexture {
    std::string path;
    std::string color_space;
};
struct MatDocument {
    std::string version = "1.0";
    std::string shader = "pbr_deferred";
    bool double_sided = false;
    std::map<std::string, f32> scalars;
    std::map<std::string, std::vector<f32>> vectors;
    std::map<std::string, MatTexture> textures;
};

struct Slot {
    const char* name;
    BcFormat format;
    const char* format_name;
    const std::string GeneratedAssetOptions::* override_path;
    const std::string MaterialAsset::* gltf_texture;
};

constexpr std::array<Slot, 5> kSlots{{
    {"albedo", BcFormat::BC7Srgb, "BC7_SRGB", &GeneratedAssetOptions::albedo, &MaterialAsset::base_color_texture},
    {"normal", BcFormat::BC5Unorm, "BC5_UNORM", &GeneratedAssetOptions::normal, &MaterialAsset::normal_texture},
    {"metallic_roughness", BcFormat::BC7Unorm, "BC7_UNORM", &GeneratedAssetOptions::metallic_roughness,
     &MaterialAsset::metallic_roughness_texture},
    {"emissive", BcFormat::BC7Srgb, "BC7_SRGB", &GeneratedAssetOptions::emissive, &MaterialAsset::emissive_texture},
    {"occlusion", BcFormat::BC7Unorm, "BC7_UNORM", &GeneratedAssetOptions::occlusion,
     &MaterialAsset::occlusion_texture},
}};

[[nodiscard]] bool is_safe_name(std::string_view name) {
    return !name.empty() && name.size() <= 96 && name.front() != '.' && name.find("..") == std::string_view::npos &&
           std::ranges::all_of(name, [](char c) {
               return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' ||
                      c == '-' || c == '.';
           });
}

/// Encoded bytes of a slot: the override file, else the .glb image. Empty = the slot has none.
[[nodiscard]] Result<std::vector<u8>> slot_bytes(const Slot& slot, const GeneratedAssetOptions& options,
                                                 const MaterialAsset* material, const SceneAsset& scene,
                                                 const std::filesystem::path& source) {
    if (const std::string& override_path = options.*slot.override_path; !override_path.empty()) {
        return read_texture_file(from_utf8(override_path));
    }
    if (material == nullptr || (material->*slot.gltf_texture).empty()) {
        return std::vector<u8>{};
    }
    const std::string& key = material->*slot.gltf_texture;
    if (key.starts_with("glb://") || key.starts_with("data:")) {
        const auto it = std::ranges::find(scene.embedded_images, key, &EmbeddedImage::name);
        if (it == scene.embedded_images.end()) {
            return make_error(ErrorCode::ParseError, std::string("Missing image data for slot ") + slot.name);
        }
        return it->bytes;
    }
    return read_texture_file(source.parent_path() / from_utf8(key)); // URI checked by inspect_glb
}

[[nodiscard]] Result<void> convert_textures(const GeneratedAssetOptions& options, const MaterialAsset* material,
                                            const SceneAsset& scene, const std::filesystem::path& source,
                                            OutputFolder& out, GeneratedAssetReport& report, MatDocument& doc) {
    for (const Slot& slot : kSlots) {
        auto bytes = slot_bytes(slot, options, material, scene, source);
        if (!bytes) {
            return std::unexpected(bytes.error());
        }
        if (bytes->empty()) {
            continue;
        }
        auto image = decode_texture_bytes(*bytes, std::string("Texture '") + slot.name + "'");
        if (!image) {
            return std::unexpected(image.error());
        }
        const BcImage compressed = compress_bc(*image, slot.format);
        const std::vector<u8> dds = write_dds(compressed);
        GeneratedTexture texture{.slot = slot.name,
                                 .path = report.name + "_" + slot.name + ".dds",
                                 .format = slot.format_name,
                                 .width = compressed.width,
                                 .height = compressed.height,
                                 .mip_levels = static_cast<u32>(compressed.mips.size()),
                                 .dds_payload_bytes = dds.size() - kDdsHeaderBytes};
        for (u32 level = 0; level < texture.mip_levels; ++level) {
            texture.rgba8_bytes += static_cast<u64>(std::max(1u, texture.width >> level)) *
                                   std::max(1u, texture.height >> level) * 4u;
        }
        if (auto r = out.write(texture.path, std::span<const u8>(dds)); !r) {
            return r;
        }
        doc.textures[slot.name] = {.path = texture.path,
                                   .color_space = slot.format == BcFormat::BC7Srgb ? "srgb" : "linear"};
        report.textures.push_back(std::move(texture));
    }
    return {};
}

/// The existing importer writes the prefab (scale, bottom pivot, box collider) next to the mesh.
[[nodiscard]] Result<void> write_prefab(const GeneratedAssetOptions& options, GeneratedAssetReport& report,
                                        const std::filesystem::path& out_dir, OutputFolder& out) {
    std::error_code ec;
    if (std::filesystem::is_symlink(std::filesystem::symlink_status(out_dir / "import_report.json", ec))) {
        return make_error(ErrorCode::InvalidArgument, "Output file is a link: import_report.json");
    }
    if (!std::filesystem::exists(out_dir / "import_report.json", ec)) {
        out.created.paths.push_back(out_dir / "import_report.json");
    }
    if (!std::filesystem::exists(out_dir / from_utf8(report.prefab_path), ec)) {
        out.created.paths.push_back(out_dir / from_utf8(report.prefab_path));
    }
    const auto imported = import_gltf_asset({.source_gltf_path = to_utf8(out_dir / from_utf8(report.mesh_path)),
                                             .output_dir = to_utf8(out_dir),
                                             .prefab_name = report.name,
                                             .target_height_meters = options.target_height_meters,
                                             .material_path = report.material_path});
    if (!imported) {
        return std::unexpected(imported.error());
    }
    report.warnings.insert(report.warnings.end(), imported->warnings.begin(), imported->warnings.end());
    return {};
}

} // namespace generated_detail

std::string to_json(const GeneratedAssetReport& report) {
    std::string out;
    if (glz::write<glz::opts{.prettify = true}>(report, out)) {
        return "{}";
    }
    return out;
}

Result<GeneratedAssetReport> convert_generated_asset(const GeneratedAssetOptions& options) {
    using namespace generated_detail;
    if (options.max_triangles < kMinGeneratedTriangleBudget || options.max_triangles > kMaxGeneratedTriangleBudget) {
        return make_error(ErrorCode::InvalidArgument,
                          std::format("max_triangles must be in [{}, {}].", kMinGeneratedTriangleBudget,
                                      kMaxGeneratedTriangleBudget));
    }
    if (options.source_glb.empty() || options.output_dir.empty()) {
        return make_error(ErrorCode::InvalidArgument, "source_glb and output_dir are required.");
    }
    if (!std::isfinite(options.target_height_meters) || options.target_height_meters < 0.0f) {
        return make_error(ErrorCode::InvalidArgument, "target_height_meters must be finite and >= 0.");
    }
    const std::filesystem::path source = from_utf8(options.source_glb);
    GeneratedAssetReport report{.name = options.name.empty() ? to_utf8(source.stem()) : options.name,
                                .max_triangles = options.max_triangles};
    if (!is_safe_name(report.name)) {
        return make_error(ErrorCode::InvalidArgument,
                          "name must use [A-Za-z0-9_.-] without a leading '.': " + report.name);
    }
    report.mesh_path = report.name + ".glb";
    report.material_path = report.name + ".yun.mat.json";
    report.report_path = report.name + ".bridge_report.json";
    if (options.generate_prefab) {
        report.prefab_path = report.name + ".yun.prefab.json";
    }

    auto info = inspect_glb(source);
    if (!info) {
        return std::unexpected(info.error());
    }
    auto scene = load_gltf_scene(options.source_glb);
    if (!scene) {
        return std::unexpected(scene.error());
    }
    report.warnings = std::move(info->warnings);

    i32 material_index = -1;
    bool has_colors = false;
    auto mesh = merge_instances(*scene, material_index, has_colors);
    if (!mesh) {
        return std::unexpected(mesh.error());
    }
    if (has_colors) {
        report.warnings.emplace_back("COLOR_0 vertex colors are not carried over.");
    }
    if (!info->all_uvs) {
        report.warnings.emplace_back("TEXCOORD_0 is missing: textures cannot map onto those triangles.");
    }
    report.generated_normals = !info->all_normals || !normals_valid(*mesh);
    if (report.generated_normals) {
        generate_normals(*mesh);
    }
    report.source = mesh_stats(*mesh);

    bool crossed_seams = false;
    report.simplify_error = simplify_to_budget(*mesh, options.max_triangles, crossed_seams);
    if (crossed_seams) {
        report.warnings.emplace_back("Decimation collapsed UV seams to reach the budget: inspect texture seams.");
    }
    report.budget_met = mesh->indices.size() / 3 <= options.max_triangles;
    if (!report.budget_met) {
        report.warnings.push_back(std::format("Triangle budget {} not reached: the topology stops at {}.",
                                              options.max_triangles, mesh->indices.size() / 3));
    }
    // Decimation keeps the source vertices, so authored tangents survive it.
    report.generated_tangents = !info->all_tangents || report.generated_normals;
    if (report.generated_tangents) {
        generate_tangents(*mesh);
    }
    mesh->name = report.name;
    if (auto r = optimize_and_build_meshlets(*mesh); !r) {
        return std::unexpected(r.error());
    }
    report.output = mesh_stats(*mesh);
    if (!report.output.watertight) {
        report.warnings.push_back(std::format("Mesh is not watertight ({} boundary, {} non-manifold edges).",
                                              report.output.boundary_edges, report.output.non_manifold_edges));
    }

    const MaterialAsset* material =
        material_index >= 0 && static_cast<usize>(material_index) < scene->materials.size()
            ? &scene->materials[static_cast<usize>(material_index)]
            : nullptr;

    // Every name is checked before the first byte is written.
    std::error_code ec;
    const std::filesystem::path out_dir = from_utf8(options.output_dir);
    std::filesystem::create_directories(out_dir, ec);
    if (ec) {
        return make_error(ErrorCode::IoError, "Failed to create output_dir.", ec.message());
    }
    OutputFolder out(out_dir, options.overwrite);
    std::vector<std::string> names{report.mesh_path, report.material_path, report.report_path};
    for (const Slot& slot : kSlots) {
        names.push_back(report.name + "_" + slot.name + ".dds");
    }
    if (options.generate_prefab) {
        names.push_back(report.prefab_path);
    }
    for (const std::string& name : names) {
        if (auto r = out.target(name); !r) {
            return std::unexpected(r.error());
        }
    }
    // Overwriting the input would destroy the high-poly original.
    if (std::filesystem::equivalent(source, out_dir / from_utf8(report.mesh_path), ec)) {
        return make_error(ErrorCode::InvalidArgument, "The output .glb would replace the source file.");
    }

    GlbMaterial glb_material{.name = report.name};
    MatDocument doc;
    std::array<f32, 3> emissive{0.0f, 0.0f, 0.0f};
    std::array<f32, 4> base_color{1.0f, 1.0f, 1.0f, 1.0f};
    f32 metallic = 1.0f;
    f32 roughness = 1.0f;
    if (material != nullptr) {
        base_color = material->base_color_factor;
        metallic = material->metallic_factor;
        roughness = material->roughness_factor;
        emissive = material->emissive_factor;
        doc.double_sided = material->double_sided;
        glb_material.blend = material->transparent;
        glb_material.alpha_cutoff = material->alpha_cutoff;
        if (material->transparent) {
            doc.scalars["transparent"] = 1.0f;
        }
        if (material->transmission > 0.0f) {
            doc.scalars["transmission"] = material->transmission;
            doc.scalars["ior"] = material->ior;
        }
    }
    if (!options.emissive.empty() && emissive == std::array<f32, 3>{0.0f, 0.0f, 0.0f}) {
        emissive = {1.0f, 1.0f, 1.0f}; // an added emissive map is meant to show
    }
    doc.scalars["metallic"] = metallic;
    doc.scalars["roughness"] = roughness;
    doc.vectors["base_color"] = {base_color.begin(), base_color.end()};
    doc.vectors["emissive"] = {emissive.begin(), emissive.end()};
    glb_material.base_color = base_color;
    glb_material.metallic = metallic;
    glb_material.roughness = roughness;
    glb_material.double_sided = doc.double_sided;
    for (usize i = 0; i < 3; ++i) {
        glb_material.emissive[i] = std::clamp(emissive[i], 0.0f, 1.0f);
    }

    if (auto r = convert_textures(options, material, *scene, source, out, report, doc); !r) {
        return std::unexpected(r.error());
    }

    // The output .glb carries no images: the runtime would upload them as RGBA8 next to the DDS.
    const std::array<GlbMesh, 1> meshes{GlbMesh{.name = report.name, .mesh = &*mesh}};
    const std::array<GlbMaterial, 1> materials{glb_material};
    auto glb = write_mesh_glb(meshes, materials, kMaxGeneratedInputBytes);
    if (!glb) {
        return std::unexpected(glb.error());
    }
    if (auto r = out.write(report.mesh_path, std::span<const u8>(glb->bytes)); !r) {
        return std::unexpected(r.error());
    }
    std::string material_json;
    if (glz::write<glz::opts{.prettify = true}>(doc, material_json)) {
        return make_error(ErrorCode::ParseError, "Failed to serialize the material.");
    }
    if (auto r = out.write(report.material_path, std::string_view(material_json)); !r) {
        return std::unexpected(r.error());
    }
    if (options.generate_prefab) {
        if (auto r = write_prefab(options, report, out_dir, out); !r) {
            return std::unexpected(r.error());
        }
    }
    if (auto r = out.write(report.report_path, std::string_view(to_json(report))); !r) {
        return std::unexpected(r.error());
    }
    out.created.keep = true;
    return report;
}

} // namespace yr::asset
