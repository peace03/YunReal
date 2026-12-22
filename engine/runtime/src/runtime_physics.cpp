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

[[nodiscard]] std::shared_ptr<physics::MeshColliderSource> single_mesh(const asset::MeshAsset& mesh) {
    auto src = std::make_shared<physics::MeshColliderSource>();
    src->meshes.push_back(collider_mesh(mesh, {}));
    src->instances.push_back({});
    return src;
}

} // namespace

namespace detail {

std::shared_ptr<physics::MeshColliderSource> load_collision_model(
    const std::filesystem::path& scene_dir, std::string_view key) {
    if (key.empty()) {
        return nullptr; // no MeshRenderer.mesh: never an invisible fallback sphere
    }
    if (key == "procedural://uv_sphere") {
        return single_mesh(asset::create_procedural_uv_sphere(0.55f, 20u, 28u));
    }
    if (key == "procedural://cube") {
        return single_mesh(asset::create_procedural_cube(1.0f));
    }
    if (key == "procedural://cylinder") {
        return single_mesh(asset::create_procedural_cylinder(0.5f, 1.0f, 16u));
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

std::shared_ptr<physics::HeightfieldSource> make_heightfield_source(const ecs::Terrain& terrain, std::vector<f32> heights) {
    auto src = std::make_shared<physics::HeightfieldSource>();
    src->width = terrain.heightmap_width;
    src->depth = terrain.heightmap_height;
    src->spacing = terrain.sample_spacing_m;
    src->heights = std::move(heights);
    return src;
}

} // namespace detail

void EngineRuntime::Impl::install_physics_mesh_provider() {
    physics_world.set_mesh_provider([this](std::string_view key) -> std::shared_ptr<const physics::MeshColliderSource> {
        if (const auto it = collision_prefetch.find(std::string(key)); it != collision_prefetch.end()) return it->second;
        return detail::load_collision_model(active_scene_dir, key);
    });
}

void EngineRuntime::Impl::install_physics_heightfield_provider() {
    physics_world.set_heightfield_provider(
        [this](const ecs::Terrain& terrain) -> std::shared_ptr<const physics::HeightfieldSource> {
            if (terrain_prefetch && terrain_prefetch->collider && // item 236: read and cooked while the level loaded
                terrain_prefetch->collider->spacing == terrain.sample_spacing_m &&
                terrain_prefetch->signature == detail::terrain_signature(active_scene_dir, terrain)) {
                return terrain_prefetch->collider;
            }
            auto heights = detail::load_terrain_heights(active_scene_dir, terrain);
            if (!heights) {
                log_warn("Terrain collider skipped (" + describe(heights.error()) + ")");
                return nullptr;
            }
            return detail::make_heightfield_source(terrain, std::move(*heights));
        });
}

#else

void EngineRuntime::Impl::install_physics_mesh_provider() {}
void EngineRuntime::Impl::install_physics_heightfield_provider() {}

#endif

#if defined(YR_RUNTIME_HAS_PHASE3) && defined(YR_RUNTIME_HAS_SCRIPT)

namespace {

/// ctx.raycast / ctx.overlapSphere over the live physics world (last sync state).
class PhysicsSceneQuery final : public script::IScriptSceneQuery {
public:
    PhysicsSceneQuery(const physics::PhysicsWorld& world, const bool& initialized)
        : world_(world), initialized_(initialized) {}

    script::ScriptRayHit raycast(const std::array<f32, 3>& origin, const std::array<f32, 3>& direction,
                                 f32 max_distance, u32 layer_mask, u64 ignore_entity) const override {
        script::ScriptRayHit out;
        if (!initialized_) {
            return out;
        }
        const auto hit = world_.raycast(
            Vec3(origin[0], origin[1], origin[2]), Vec3(direction[0], direction[1], direction[2]), max_distance,
            physics::QueryFilter{.layer_mask = layer_mask, .ignore_user_data = ignore_entity});
        if (!hit) {
            return out;
        }
        out.hit = true;
        out.entity_id = hit->user_data;
        out.point = {hit->point.x, hit->point.y, hit->point.z};
        out.normal = {hit->normal.x, hit->normal.y, hit->normal.z};
        out.distance = hit->distance;
        return out;
    }

    std::vector<u64> overlap_sphere(const std::array<f32, 3>& center, f32 radius, u32 layer_mask,
                                    u64 ignore_entity) const override {
        std::vector<u64> ids;
        if (!initialized_) {
            return ids;
        }
        for (const physics::OverlapHit& h : world_.overlap_sphere(
                 Vec3(center[0], center[1], center[2]), radius,
                 physics::QueryFilter{.layer_mask = layer_mask, .ignore_user_data = ignore_entity})) {
            if (h.user_data != 0 && (ids.empty() || ids.back() != h.user_data)) {
                ids.push_back(h.user_data); // already sorted by user_data
            }
        }
        return ids;
    }

private:
    const physics::PhysicsWorld& world_;
    const bool& initialized_; // physics is re-initialized per scene; queries miss while it is down
};

} // namespace

std::unique_ptr<script::IScriptSceneQuery> EngineRuntime::Impl::make_scene_query() const {
    return std::make_unique<PhysicsSceneQuery>(physics_world, physics_initialized);
}

#endif

} // namespace yr::runtime
