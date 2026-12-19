// Item 176 scene.add_decals: procedural Decal entities (crack, water stain, moss, grime) placed on
// the terrain (scatter with a slope filter, oriented to the terrain normal), at one point with a
// given normal, or wrapped around a mesh's sides and top. The Decal box projects along its local
// -Y, so local +Y is set to the surface normal and local +Z to "up along the surface" (water stains
// run down, grime gathers at the bottom).
#include "yunreal/ecs/transform_math.hpp"
#include "yunreal/scene/scene_authoring.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <random>
#include <string>
#include <vector>

namespace yr::scene {
namespace {

struct KindInfo {
    std::string_view name;
    f32 pattern_scale_m;
    f32 normal_strength;
};

constexpr KindInfo kKinds[] = {
    {"crack", 0.8f, 0.8f},
    {"water_stain", 1.0f, 0.0f},
    {"moss", 0.6f, 0.6f},
    {"grime", 1.2f, 0.0f},
};

const KindInfo* find_kind(std::string_view kind) {
    const auto it = std::ranges::find(kKinds, kind, &KindInfo::name);
    return it == std::end(kKinds) ? nullptr : &*it;
}

bool finite3(const std::array<f32, 3>& v) {
    return std::isfinite(v[0]) && std::isfinite(v[1]) && std::isfinite(v[2]);
}

/// Terrain normal by central differences (nullopt off the terrain).
std::optional<Vec3> terrain_normal(const TerrainHeightFn& h, f32 x, f32 z) {
    constexpr f32 e = 0.5f;
    const auto hx0 = h(x - e, z);
    const auto hx1 = h(x + e, z);
    const auto hz0 = h(x, z - e);
    const auto hz1 = h(x, z + e);
    if (!hx0 || !hx1 || !hz0 || !hz1) {
        return std::nullopt;
    }
    return glm::normalize(Vec3(*hx0 - *hx1, 2.0f * e, *hz0 - *hz1));
}

/// Transform whose local +Y is `n` and local +Z is world-up projected on the surface plane.
ecs::Transform oriented(const Vec3& pos, Vec3 n, f32 size, f32 depth, f32 roll_deg) {
    n = glm::normalize(n);
    Vec3 up = Vec3(0.0f, 1.0f, 0.0f) - n * n.y;
    if (glm::length(up) < 1e-3f) {
        up = Vec3(0.0f, 0.0f, -1.0f) - n * n.z; // flat ground: any stable direction
    }
    up = glm::normalize(up);
    const f32 r = glm::radians(roll_deg);
    up = glm::normalize(up * std::cos(r) + glm::cross(n, up) * std::sin(r));
    const Vec3 x = glm::normalize(glm::cross(n, up));
    const glm::mat3 basis(x, n, glm::cross(x, n)); // columns: local X, Y (= n), Z (= up)
    return ecs::Transform{.position = {pos.x, pos.y, pos.z},
                          .rotation_euler_deg = ecs::euler_yxz_deg_from_rotation(basis),
                          .scale = {size, depth, size}};
}

} // namespace

Result<std::vector<std::string>> add_decals(ecs::SceneDocument& doc, const DecalPlaceRequest& req,
                                            const TerrainHeightFn& terrain_height) {
    const KindInfo* kind = find_kind(req.kind);
    if (!kind) {
        return make_error(ErrorCode::InvalidArgument,
                          "add_decals: kind must be crack, water_stain, moss or grime", req.kind);
    }
    if (!finite3(req.center) || !std::isfinite(req.size_m) || req.size_m <= 0.0f || !std::isfinite(req.depth_m) ||
        req.depth_m <= 0.0f || !std::isfinite(req.radius_m) || req.radius_m < 0.0f || req.count == 0u ||
        req.count > 512u || (req.normal && !finite3(*req.normal)) ||
        (req.wrap_half_extents && !finite3(*req.wrap_half_extents))) {
        return make_error(ErrorCode::InvalidArgument,
                          "add_decals: needs finite center, size_m / depth_m > 0, radius_m >= 0, count 1-512");
    }
    const std::string prefix = req.id_prefix.empty() ? "decal_" + req.kind : req.id_prefix;
    std::mt19937_64 rng(req.seed);
    std::uniform_real_distribution<f32> u01(0.0f, 1.0f);
    const auto jittered = [&](f32 base) { return base * (1.0f + req.size_jitter * (u01(rng) * 2.0f - 1.0f)); };

    std::vector<ecs::Transform> placements;
    const Vec3 c(req.center[0], req.center[1], req.center[2]);
    if (req.wrap_half_extents) {
        const Vec3 h = glm::abs(Vec3((*req.wrap_half_extents)[0], (*req.wrap_half_extents)[1],
                                     (*req.wrap_half_extents)[2]));
        // Each side decal covers its face; the projection depth spans the whole body (back faces
        // fade out by the decal angle test), the top one covers the upper half.
        const Vec3 faces[4] = {{1, 0, 0}, {-1, 0, 0}, {0, 0, 1}, {0, 0, -1}};
        for (const Vec3& f : faces) {
            const f32 across = std::abs(f.x) > 0.5f ? h.z : h.x;
            const ecs::Transform t = oriented(c, f, 2.0f * std::max(across, h.y) * 1.1f,
                                              2.0f * (std::abs(f.x) > 0.5f ? h.x : h.z) * 1.2f, 0.0f);
            placements.push_back(t);
        }
        placements.push_back(oriented(c + Vec3(0.0f, h.y * 0.5f, 0.0f), Vec3(0.0f, 1.0f, 0.0f),
                                      2.0f * std::max(h.x, h.z) * 1.1f, h.y * 1.4f, u01(rng) * 360.0f));
    } else if (req.count > 1u || req.radius_m > 0.0f) {
        if (!terrain_height) {
            return make_error(ErrorCode::InvalidArgument, "add_decals: count > 1 / radius_m scatter needs a terrain");
        }
        const f32 min_s = std::clamp(req.min_slope_deg, 0.0f, 90.0f);
        const f32 max_s = std::clamp(req.max_slope_deg, min_s, 90.0f);
        const u32 attempts = req.count * 24u;
        for (u32 a = 0; a < attempts && placements.size() < req.count; ++a) {
            const f32 ang = u01(rng) * 2.0f * std::numbers::pi_v<f32>;
            const f32 r = req.radius_m * std::sqrt(u01(rng));
            const f32 x = c.x + r * std::cos(ang);
            const f32 z = c.z + r * std::sin(ang);
            const auto y = terrain_height(x, z);
            const auto n = terrain_normal(terrain_height, x, z);
            if (!y || !n) {
                continue;
            }
            const f32 slope = glm::degrees(std::acos(std::clamp(n->y, -1.0f, 1.0f)));
            if (slope < min_s || slope > max_s) {
                continue;
            }
            const Vec3 surface_n = req.normal ? Vec3((*req.normal)[0], (*req.normal)[1], (*req.normal)[2]) : *n;
            placements.push_back(oriented(Vec3(x, *y, z), surface_n, jittered(req.size_m), req.depth_m,
                                          (req.kind == "crack" || req.kind == "moss") ? u01(rng) * 360.0f : 0.0f));
        }
    } else {
        Vec3 n(0.0f, 1.0f, 0.0f);
        if (req.normal) {
            n = Vec3((*req.normal)[0], (*req.normal)[1], (*req.normal)[2]);
        } else if (terrain_height) {
            if (const auto tn = terrain_normal(terrain_height, c.x, c.z)) n = *tn;
        }
        if (glm::length(n) < 1e-4f) {
            return make_error(ErrorCode::InvalidArgument, "add_decals: normal must not be zero");
        }
        placements.push_back(oriented(c, n, req.size_m, req.depth_m, 0.0f));
    }

    std::vector<std::string> ids;
    std::vector<ecs::SceneEntityDesc> added;
    u32 next = 0;
    const f32 scale_m = req.pattern_scale_m > 0.0f && std::isfinite(req.pattern_scale_m) ? req.pattern_scale_m
                                                                                         : kind->pattern_scale_m;
    for (const ecs::Transform& t : placements) {
        std::string id;
        do {
            id = prefix + "_" + std::to_string(next++);
        } while (std::ranges::find(doc.entities, id, &ecs::SceneEntityDesc::id) != doc.entities.end());
        ecs::SceneComponents comps;
        comps.transform = t;
        comps.decal = ecs::Decal{
            .color = {req.color[0], req.color[1], req.color[2], std::clamp(req.opacity, 0.0f, 1.0f)},
            .albedo_strength = 1.0f,
            .normal_strength = kind->normal_strength,
            .roughness = 0.5f,
            .roughness_strength = 0.0f,
            .angle_fade_deg = 75.0f,
            .fade_distance_m = (std::max)(req.fade_distance_m, 0.0f),
            .sort_order = 0,
            .visible = true,
            .kind = req.kind,
            .pattern_scale_m = scale_m,
            .seed = static_cast<u32>((req.seed * 131u + next * 7919u) % 65536u),
        };
        added.push_back(ecs::SceneEntityDesc{.id = id, .name = id, .components = std::move(comps)});
        ids.push_back(id);
    }
    for (auto& e : added) {
        doc.entities.push_back(std::move(e));
    }
    return ids;
}

} // namespace yr::scene
