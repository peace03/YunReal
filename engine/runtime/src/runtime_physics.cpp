// ECR-U04/U05 runtime physics services: CPU mesh collider provider (headless-safe, independent of
// the GPU mesh cache) and the script scene-query adapter over physics::PhysicsWorld.
#include "runtime_internal.hpp"

#include "yunreal/core/log.hpp"

#include <cstring>

namespace yr::runtime {

#ifdef YR_RUNTIME_HAS_PHASE3

namespace {

/// Alpha-tested (MASK), blended and transmissive primitives (grass, leaves, glass, water) are not
/// solid: they never block characters or queries.
[[nodiscard]] bool is_solid(const asset::MaterialAsset& m) noexcept {
    return m.alpha_cutoff <= 0.0f && !m.transparent && m.transmission <= 0.0f && m.base_color_factor[3] >= 0.999f;
}

[[nodiscard]] physics::MeshColliderMesh collider_mesh(const asset::MeshAsset& mesh,
                                                      const std::vector<asset::MaterialAsset>& materials) {
    physics::MeshColliderMesh out;
    out.positions.reserve(mesh.vertices.size());
    for (const asset::Vertex& v : mesh.vertices) {
        out.positions.emplace_back(v.position[0], v.position[1], v.position[2]);
    }
    if (mesh.submeshes.empty()) {
        out.indices = mesh.indices;
        return out;
    }
    for (const asset::SubMesh& sub : mesh.submeshes) {
        const bool has_material =
            sub.material_index >= 0 && static_cast<usize>(sub.material_index) < materials.size();
        if (has_material && !is_solid(materials[static_cast<usize>(sub.material_index)])) {
            continue;
        }
        const usize first = sub.first_index;
        const usize last = std::min(mesh.indices.size(), first + sub.index_count);
        if (first < last) {
            out.indices.insert(out.indices.end(), mesh.indices.begin() + static_cast<std::ptrdiff_t>(first),
                               mesh.indices.begin() + static_cast<std::ptrdiff_t>(last));
        }
    }
    return out;
}

[[nodiscard]] std::shared_ptr<const physics::MeshColliderSource> single_mesh(const asset::MeshAsset& mesh) {
    auto src = std::make_shared<physics::MeshColliderSource>();
    src->meshes.push_back(collider_mesh(mesh, {}));
    src->instances.push_back({});
    return src;
}

/// Mirrors the renderer's MeshRenderer key resolution, but a missing/broken file yields no collider
/// (the renderer's UV-sphere fallback would be an invisible obstacle).
[[nodiscard]] std::shared_ptr<const physics::MeshColliderSource> load_collision_model(
    const std::filesystem::path& scene_dir, std::string_view key) {
    if (key.empty() || key == "procedural://uv_sphere") {
        return single_mesh(asset::create_procedural_uv_sphere(0.55f, 20u, 28u));
    }
    if (key == "procedural://cube") {
        return single_mesh(asset::create_procedural_cube(1.0f));
    }
    std::filesystem::path path = detail::resolve_scene_asset_path(scene_dir, key);
    if (path.empty()) {
        path = detail::path_from_utf8(key);
    }
    auto gltf = asset::load_gltf_scene(detail::path_to_utf8(path));
    if (!gltf) {
        log_warn("Mesh collider skipped (" + describe(gltf.error()) + ")");
        return nullptr;
    }
    auto src = std::make_shared<physics::MeshColliderSource>();
    src->meshes.reserve(gltf->meshes.size());
    for (const asset::MeshAsset& mesh : gltf->meshes) {
        src->meshes.push_back(collider_mesh(mesh, gltf->materials));
    }
    for (const asset::MeshInstance& inst : gltf->instances) {
        physics::MeshColliderInstance out{.mesh_index = inst.mesh_index};
        std::memcpy(&out.transform, inst.world.data(), sizeof(out.transform)); // column-major
        src->instances.push_back(out);
    }
    return src;
}

} // namespace

void EngineRuntime::Impl::install_physics_mesh_provider() {
    physics_world.set_mesh_provider([this](std::string_view key) {
        return load_collision_model(active_scene_dir, key);
    });
}

#else

void EngineRuntime::Impl::install_physics_mesh_provider() {}

#endif

} // namespace yr::runtime
