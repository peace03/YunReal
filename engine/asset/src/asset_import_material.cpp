// Asset importer material overrides (AssetProcessOptions::material_alpha_modes / material_uv_transforms):
// glTF alphaMode per material and a UV transform baked into TEXCOORD_0 like KHR_texture_transform.

#include "asset_import_internal.hpp"

#include <algorithm>
#include <cmath>
#include <unordered_map>

namespace yr::asset {

Result<std::array<f32, 6>> uv_transform_matrix(const MaterialUvTransform& t) {
    const bool finite = std::isfinite(t.offset[0]) && std::isfinite(t.offset[1]) && std::isfinite(t.scale[0]) &&
                        std::isfinite(t.scale[1]) && std::isfinite(t.rotation);
    if (!finite || t.scale[0] == 0.0f || t.scale[1] == 0.0f) {
        return make_error(ErrorCode::InvalidArgument, "uv transform needs finite values and a non-zero scale");
    }
    // glTF KHR_texture_transform: T * R * S, rotation counter-clockwise in radians.
    const f32 cs = std::cos(t.rotation);
    const f32 sn = std::sin(t.rotation);
    return std::array<f32, 6>{cs * t.scale[0], sn * t.scale[1], -sn * t.scale[0], cs * t.scale[1], t.offset[0],
                              t.offset[1]};
}

namespace import_detail {

namespace {

/// Bakes `m` into the UVs of `range`: its vertices are copied (other primitives may share them) and
/// the copies transformed, so no other material moves. Tangents follow the new U direction.
void bake_uv(MeshAsset& mesh, const SubMesh& range, const std::array<f32, 6>& m) {
    const f32 det = m[0] * m[3] - m[1] * m[2];
    const usize end = std::min<usize>(static_cast<usize>(range.first_index) + range.index_count, mesh.indices.size());
    std::unordered_map<u32, u32> copies;
    for (usize i = range.first_index; i < end; ++i) {
        const u32 vi = mesh.indices[i];
        if (vi >= mesh.vertices.size()) {
            continue;
        }
        if (const auto it = copies.find(vi); it != copies.end()) {
            mesh.indices[i] = it->second;
            continue;
        }
        Vertex v = mesh.vertices[vi];
        const f32 u = v.uv0[0];
        const f32 w = v.uv0[1];
        v.uv0 = {m[0] * u + m[1] * w + m[4], m[2] * u + m[3] * w + m[5]};
        // T' = dP/du' = T du/du' + dP/dv dv/du' with uv = M^-1 uv'. glTF's bitangent B = cross(N, T) * w
        // points up the image, i.e. dP/dv = -B, so T' = (d T + c B) / det.
        const auto& n = v.normal;
        const auto t = v.tangent;
        const std::array<f32, 3> b{(n[1] * t[2] - n[2] * t[1]) * t[3], (n[2] * t[0] - n[0] * t[2]) * t[3],
                                   (n[0] * t[1] - n[1] * t[0]) * t[3]};
        std::array<f32, 3> nt{};
        for (usize k = 0; k < 3; ++k) {
            nt[k] = (m[3] * t[k] + m[2] * b[k]) / det;
        }
        const f32 along = nt[0] * n[0] + nt[1] * n[1] + nt[2] * n[2];
        for (usize k = 0; k < 3; ++k) {
            nt[k] -= along * n[k];
        }
        const f32 len = std::sqrt(nt[0] * nt[0] + nt[1] * nt[1] + nt[2] * nt[2]);
        if (len > 1e-6f && std::isfinite(len)) {
            v.tangent = {nt[0] / len, nt[1] / len, nt[2] / len, det < 0.0f ? -t[3] : t[3]};
        }
        const u32 copy = static_cast<u32>(mesh.vertices.size());
        mesh.vertices.push_back(v);
        if (!mesh.colors.empty()) {
            mesh.colors.push_back(vi < mesh.colors.size() ? mesh.colors[vi] : 0xFF000000u);
        }
        copies.emplace(vi, copy);
        mesh.indices[i] = copy;
    }
}

} // namespace

Result<void> apply_material_overrides(SceneAsset& scene, const AssetProcessOptions& po, AssetImportReport& report) {
    const auto find = [&](const std::string& name) {
        return std::ranges::find(scene.materials, name, &MaterialAsset::name);
    };
    for (const auto& [name, mode] : po.material_alpha_modes) {
        const auto it = find(name);
        if (it == scene.materials.end()) {
            report.warnings.push_back("material_alpha_modes: no material named '" + name + "'");
            continue;
        }
        if (mode == "OPAQUE") {
            it->alpha_cutoff = 0.0f;
            it->transparent = it->transmission > 0.0f;
            it->base_color_factor[3] = 1.0f;
        } else if (mode == "MASK") {
            it->alpha_cutoff = it->alpha_cutoff > 0.0f ? it->alpha_cutoff : po.alpha_cutoff;
            it->transparent = it->transmission > 0.0f;
        } else if (mode == "BLEND") {
            it->alpha_cutoff = 0.0f;
            it->transparent = true;
        } else {
            return make_error(ErrorCode::InvalidArgument,
                              "material_alpha_modes['" + name + "'] must be OPAQUE, MASK or BLEND: " + mode);
        }
    }
    for (const auto& [name, transform] : po.material_uv_transforms) {
        const auto matrix = uv_transform_matrix(transform);
        if (!matrix) {
            return make_error(ErrorCode::InvalidArgument, "material_uv_transforms['" + name + "']: " + matrix.error().message);
        }
        const auto it = find(name);
        if (it == scene.materials.end()) {
            report.warnings.push_back("material_uv_transforms: no material named '" + name + "'");
            continue;
        }
        const i32 index = static_cast<i32>(it - scene.materials.begin());
        for (MeshAsset& mesh : scene.meshes) {
            for (const SubMesh& sub : mesh.submeshes) {
                if (sub.material_index == index) {
                    bake_uv(mesh, sub, *matrix);
                    ++report.texture_transform_primitives;
                }
            }
        }
    }
    return {};
}

} // namespace import_detail

} // namespace yr::asset
