// scene_spatial_query: geometric placement check for AI agents (ground gap / penetration, camera
// occlusion, relation of two entities) instead of guessing from screenshots.

#include "runtime_internal.hpp"

#include "yunreal/core/log.hpp"
#include "yunreal/ecs/transform_math.hpp"

#include <glaze/glaze.hpp>

#include <algorithm>
#include <cmath>
#include <map>
#include <optional>

namespace yr::runtime {

namespace spatial_detail {

struct Params {
    std::string target;
    std::string camera; ///< optional: occlusion from this camera entity
    std::string other;  ///< optional: relation target -> other
    std::string frame = "world"; ///< "world" or an entity whose axes name the directions
    f32 tolerance_m = 0.02f;
    u32 width = 1920;
    u32 height = 1080;
};
struct Box {
    std::array<f32, 3> min{};
    std::array<f32, 3> max{};
};
struct Ground {
    std::string status; ///< resting | floating | sunk | no_support
    std::optional<f32> gap_m;
    std::string support;
    u32 samples_hit = 0;
    u32 samples_touching = 0;
};
struct Penetration {
    std::string entity;
    f32 depth_m = 0.0f;
    std::string method; ///< shape | aabb
};
struct Blocker {
    std::string entity;
    u32 rays = 0;
};
struct Occlusion {
    std::string status; ///< visible | partial | occluded | out_of_view
    f32 visible_fraction = 0.0f;
    u32 rays = 0;
    u32 rays_in_view = 0;
    std::vector<Blocker> blockers;
};
struct Relation {
    std::string other;
    f32 distance_m = 0.0f;        ///< closest distance of the two AABBs (0 = they overlap)
    f32 center_distance_m = 0.0f;
    std::string frame;
    std::string convention = "direction of other seen from target; right=+X, up=+Y, front=-Z of the frame";
    std::array<f32, 3> offset_right_up_front{};
    std::vector<std::string> direction; ///< largest component first
};
struct Response {
    std::string target;
    Box bounds;
    Ground ground;
    std::vector<Penetration> penetrations;
    std::optional<Occlusion> occlusion;
    std::optional<Relation> relation;
};

#ifdef YR_RUNTIME_HAS_PHASE3

/// Bodies of one queried entity: its subtree, or else the nearest ancestor that has a collider.
struct Subject {
    std::vector<physics::BodyHandle> own;
    std::vector<physics::BodyHandle> others;
    Vec3 min{1e30f};
    Vec3 max{-1e30f};
};

[[nodiscard]] bool within(flecs::entity e, flecs::entity root) {
    for (; e.is_valid(); e = e.parent()) {
        if (e == root) return true;
    }
    return false;
}

[[nodiscard]] Result<Subject> subject_of(ecs::World& world, const physics::PhysicsWorld& physics,
                                         const std::vector<physics::BodyHandle>& all, const std::string& id) {
    const u64 found = detail::find_scene_entity<ecs::Transform>(world, id);
    if (found == 0) return make_error(ErrorCode::NotFound, "Entity not found: " + id);
    for (flecs::entity root(world.raw(), found); root.is_valid(); root = root.parent()) {
        Subject s;
        for (const auto h : all) {
            if (!within(flecs::entity(world.raw(), physics.body_user_data(h)), root)) {
                s.others.push_back(h);
                continue;
            }
            s.own.push_back(h);
            if (const auto b = physics.body_bounds(h)) {
                s.min = glm::min(s.min, b->min);
                s.max = glm::max(s.max, b->max);
            }
        }
        if (!s.own.empty()) return s;
    }
    return make_error(ErrorCode::InvalidArgument, "Entity has no solid collider or mesh: " + id);
}

/// Throw-away physics world mirroring the ECS as it is now (the live one does not follow static or
/// dynamic Transform edits). Meshes without any collider get their render triangles as a static body.
[[nodiscard]] Result<void> build_query_world(ecs::World& world, physics::PhysicsWorld& physics) {
    if (auto r = physics.sync_from_ecs(world); !r) log_warn("scene_spatial_query: " + describe(r.error()));
    std::vector<flecs::entity> bare;
    world.raw().each([&](flecs::entity e, const ecs::MeshRenderer& mr, const ecs::Transform&) {
        if (!mr.visible) return;
        for (flecs::entity p = e; p.is_valid(); p = p.parent()) {
            if (p.has<ecs::Collider>()) return;
        }
        bare.push_back(e);
    });
    for (const flecs::entity e : bare) {
        const glm::mat4 m = ecs::world_matrix(e);
        glm::vec3 scale(glm::length(glm::vec3(m[0])), glm::length(glm::vec3(m[1])), glm::length(glm::vec3(m[2])));
        if (!(scale.x > 1e-6f && scale.y > 1e-6f && scale.z > 1e-6f)) continue;
        if (glm::determinant(glm::mat3(m)) < 0.0f) scale.x = -scale.x;
        const glm::mat3 rot(glm::vec3(m[0]) / scale.x, glm::vec3(m[1]) / scale.y, glm::vec3(m[2]) / scale.z);
        physics::BodyDesc d;
        d.body.motion_type = "static";
        d.collider.shape = "mesh";
        d.mesh_key = e.get<ecs::MeshRenderer>().mesh;
        d.scale = scale;
        d.position = Vec3(m[3]);
        d.rotation = glm::quat_cast(rot);
        d.user_data = e.id();
        (void)physics.create_body(d); // unloadable mesh: it stays unknown to the query
    }
    return {};
}

[[nodiscard]] std::string name_of(ecs::World& world, u64 id) {
    const flecs::entity e(world.raw(), id);
    return e.is_valid() && e.name().size() > 0 ? std::string(e.name().c_str()) : "#" + std::to_string(id);
}

[[nodiscard]] Ground ground_of(ecs::World& world, const physics::PhysicsWorld& physics, const Subject& s, f32 tol) {
    Ground g;
    const Vec3 center = (s.min + s.max) * 0.5f;
    const Vec3 half = (s.max - s.min) * 0.5f;
    // Start just under the top, so a thing lying on the target is not mistaken for its support.
    const f32 top = s.max.y - (std::min)(0.01f, half.y);
    for (const f32 x : {-0.9f, 0.0f, 0.9f}) {
        for (const f32 z : {-0.9f, 0.0f, 0.9f}) {
            const Vec3 origin(center.x + x * half.x, top, center.z + z * half.z);
            const auto hit = physics.raycast_bodies(s.others, origin, Vec3(0.0f, -1.0f, 0.0f), 1000.0f);
            if (!hit) continue;
            const f32 gap = hit->distance - (top - s.min.y);
            ++g.samples_hit;
            if (std::abs(gap) <= tol) ++g.samples_touching;
            if (!g.gap_m || gap < *g.gap_m) {
                g.gap_m = gap;
                g.support = name_of(world, hit->user_data);
            }
        }
    }
    g.status = !g.gap_m ? "no_support" : *g.gap_m > tol ? "floating" : *g.gap_m < -tol ? "sunk" : "resting";
    return g;
}

[[nodiscard]] std::vector<Penetration> penetrations_of(ecs::World& world, const physics::PhysicsWorld& physics,
                                                       const Subject& s, f32 tol) {
    std::map<u64, Penetration> deepest;
    for (const auto a : s.own) {
        for (const auto b : s.others) {
            const auto p = physics.penetration(a, b);
            if (!p || p->depth <= tol) continue;
            const u64 id = physics.body_user_data(b);
            auto& out = deepest[id];
            if (p->depth > out.depth_m) out = {name_of(world, id), p->depth, p->exact ? "shape" : "aabb"};
        }
    }
    std::vector<Penetration> out;
    for (auto& [id, p] : deepest) out.push_back(std::move(p));
    std::ranges::sort(out, std::greater{}, &Penetration::depth_m);
    return out;
}

[[nodiscard]] Result<Occlusion> occlusion_of(ecs::World& world, const physics::PhysicsWorld& physics,
                                             const Subject& s, const Params& p) {
    const u64 id = detail::find_camera_entity(world, p.camera);
    if (id == 0) return make_error(ErrorCode::NotFound, "Camera entity not found: " + p.camera);
    const flecs::entity cam(world.raw(), id);
    const glm::mat4 m = ecs::world_matrix(cam);
    const Vec3 eye(m[3]);
    const Vec3 right = glm::normalize(Vec3(m[0])), up = glm::normalize(Vec3(m[1])), back = glm::normalize(Vec3(m[2]));
    const f32 tan_y = std::tan(glm::radians(std::clamp(cam.get<ecs::Camera>().fov_deg, 5.0f, 170.0f)) * 0.5f);
    const f32 tan_x = tan_y * static_cast<f32>((std::max)(p.width, 1u)) / static_cast<f32>((std::max)(p.height, 1u));
    std::vector<physics::BodyHandle> blockers; // a body carrying the camera does not hide anything
    for (const auto h : s.others) {
        if (!within(cam, flecs::entity(world.raw(), physics.body_user_data(h)))) blockers.push_back(h);
    }
    Occlusion o;
    std::map<u64, u32> hidden_by;
    u32 visible = 0;
    const Vec3 center = (s.min + s.max) * 0.5f;
    const Vec3 half = (s.max - s.min) * 0.5f;
    for (const f32 x : {-0.9f, 0.0f, 0.9f}) {
        for (const f32 y : {-0.9f, 0.0f, 0.9f}) {
            for (const f32 z : {-0.9f, 0.0f, 0.9f}) {
                const Vec3 d = center + Vec3(x, y, z) * half - eye;
                const f32 depth = -glm::dot(d, back);
                ++o.rays;
                if (depth < 0.05f || std::abs(glm::dot(d, right)) > depth * tan_x ||
                    std::abs(glm::dot(d, up)) > depth * tan_y) {
                    continue;
                }
                ++o.rays_in_view;
                const f32 len = glm::length(d);
                if (const auto hit = physics.raycast_bodies(blockers, eye, d / len, len)) {
                    ++hidden_by[hit->user_data];
                } else {
                    ++visible;
                }
            }
        }
    }
    for (const auto& [blocker, rays] : hidden_by) o.blockers.push_back({name_of(world, blocker), rays});
    std::ranges::sort(o.blockers, std::greater{}, &Blocker::rays);
    o.visible_fraction = static_cast<f32>(visible) / static_cast<f32>(o.rays);
    o.status = o.rays_in_view == 0 ? "out_of_view" : visible == 0 ? "occluded" : visible == o.rays ? "visible" : "partial";
    return o;
}

[[nodiscard]] Result<Relation> relation_of(ecs::World& world, const Subject& a, const Subject& b, const Params& p) {
    Relation r{.other = p.other, .frame = p.frame};
    const Vec3 gap = glm::max(glm::max(a.min - b.max, b.min - a.max), Vec3(0.0f));
    r.distance_m = glm::length(gap);
    const Vec3 delta = (b.min + b.max - a.min - a.max) * 0.5f;
    r.center_distance_m = glm::length(delta);
    Vec3 right(1, 0, 0), up(0, 1, 0), front(0, 0, -1);
    if (p.frame != "world") {
        const u64 id = detail::find_scene_entity<ecs::Transform>(world, p.frame);
        if (id == 0) return make_error(ErrorCode::NotFound, "Frame entity not found: " + p.frame);
        const glm::mat4 m = ecs::world_matrix(flecs::entity(world.raw(), id));
        right = glm::normalize(Vec3(m[0]));
        up = glm::normalize(Vec3(m[1]));
        front = -glm::normalize(Vec3(m[2]));
    }
    r.offset_right_up_front = {glm::dot(delta, right), glm::dot(delta, up), glm::dot(delta, front)};
    static constexpr std::array<std::array<const char*, 2>, 3> kNames{
        {{"right", "left"}, {"up", "down"}, {"front", "back"}}};
    std::array<int, 3> axes{0, 1, 2};
    const auto size = [&r](int i) { return std::abs(r.offset_right_up_front[static_cast<std::size_t>(i)]); };
    std::ranges::stable_sort(axes, [&size](int i, int j) { return size(i) > size(j); });
    for (const int i : axes) { // components under a quarter of the largest are noise, not a direction
        if (size(i) > 1e-4f && size(i) >= 0.25f * size(axes[0])) {
            r.direction.emplace_back(kNames[static_cast<std::size_t>(i)][r.offset_right_up_front[static_cast<std::size_t>(i)] < 0.0f]);
        }
    }
    return r;
}
#endif

} // namespace spatial_detail

Result<std::string> EngineRuntime::Impl::spatial_query_json(std::string_view params) {
    spatial_detail::Params p;
    if (glz::read_json(p, params.empty() ? std::string_view("{}") : params)) {
        return make_error(ErrorCode::ParseError, "Failed to parse scene_spatial_query parameters.");
    }
    if (p.target.empty() || !std::isfinite(p.tolerance_m) || p.tolerance_m < 0.0f) {
        return make_error(ErrorCode::InvalidArgument, "scene_spatial_query needs target and tolerance_m >= 0.");
    }
#ifdef YR_RUNTIME_HAS_PHASE3
    physics::PhysicsWorld physics;
    physics::PhysicsWorldDesc desc{};
    desc.max_bodies = (std::max)(config.physics_max_bodies, 1u);
    if (auto r = physics.initialize(desc); !r) return std::unexpected(r.error());
    install_physics_mesh_provider(physics);
    install_physics_heightfield_provider(physics);
    if (auto r = spatial_detail::build_query_world(world, physics); !r) return std::unexpected(r.error());
    const std::vector<physics::BodyHandle> all = physics.bodies_in_aabb(Vec3(-1.0e7f), Vec3(1.0e7f));

    auto subject = spatial_detail::subject_of(world, physics, all, p.target);
    if (!subject) return std::unexpected(subject.error());
    spatial_detail::Response resp{.target = p.target};
    resp.bounds = {{subject->min.x, subject->min.y, subject->min.z}, {subject->max.x, subject->max.y, subject->max.z}};
    resp.ground = spatial_detail::ground_of(world, physics, *subject, p.tolerance_m);
    resp.penetrations = spatial_detail::penetrations_of(world, physics, *subject, p.tolerance_m);
    if (!p.camera.empty()) {
        auto o = spatial_detail::occlusion_of(world, physics, *subject, p);
        if (!o) return std::unexpected(o.error());
        resp.occlusion = std::move(*o);
    }
    if (!p.other.empty()) {
        auto other = spatial_detail::subject_of(world, physics, all, p.other);
        if (!other) return std::unexpected(other.error());
        auto rel = spatial_detail::relation_of(world, *subject, *other, p);
        if (!rel) return std::unexpected(rel.error());
        resp.relation = std::move(*rel);
    }
    std::string out;
    if (glz::write_json(resp, out)) return make_error(ErrorCode::ParseError, "Failed to serialize scene_spatial_query.");
    return out;
#else
    return make_error(ErrorCode::UnsupportedFeature, "scene_spatial_query needs the physics subsystem.");
#endif
}

void EngineRuntime::Impl::register_spatial_query_tools(ai_bridge::IMcpToolRegistry& registry) {
    registry.register_tool(
        {.name = "scene_spatial_query",
         .description =
             "Check a placement with numbers instead of guessing from screenshots. ground: gap to the support "
             "below (floating | resting | sunk | no_support); penetrations: what the target overlaps and how "
             "deep; with camera: how much of the target that camera sees and what hides it; with other: "
             "distance and direction in the named frame. Limits: ground = 9 downward rays over the target's "
             "world AABB (a support narrower than the ray spacing is missed); occlusion = 27 rays into the AABB "
             "(perspective cameras; thin blockers can slip between rays, glass / alpha-masked parts never hide); "
             "relation distance = AABB to AABB; penetration uses the real shapes, but triangle mesh vs triangle "
             "mesh falls back to AABB overlap (method aabb) and a body entirely inside a closed triangle mesh "
             "is not reported. Meshes without a collider count with their render triangles; triggers, "
             "characters, foliage scatter, voxels and debris are not seen. Builds a fresh collision world per call.",
         .input_schema_json =
             R"J({"type":"object","additionalProperties":false,"required":["target"],"properties":{"target":{"type":"string"},"camera":{"type":"string","description":"camera entity for the occlusion check"},"other":{"type":"string","description":"second entity for distance / direction"},"frame":{"type":"string","default":"world","description":"world, or an entity whose axes name the directions (right=+X, up=+Y, front=-Z)"},"tolerance_m":{"type":"number","minimum":0,"default":0.02},"width":{"type":"integer","default":1920},"height":{"type":"integer","default":1080}}})J"},
        [this](std::string_view params) { return spatial_query_json(params); });
}

} // namespace yr::runtime
