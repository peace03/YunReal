// ECR-U04 "mesh"/"convex" colliders: one static compound body per entity built from the
// MeshProvider geometry. Each unique mesh becomes one shared MeshShape/ConvexHullShape (memory
// cache keyed by shape kind + mesh key); node and entity scale wrap it in a ScaledShape.
#include "physics_impl.hpp"

#ifdef _MSC_VER
#pragma warning(push, 0)
#endif
#include <Jolt/Physics/Collision/Shape/ConvexHullShape.h>
#include <Jolt/Physics/Collision/Shape/MeshShape.h>
#include <Jolt/Physics/Collision/Shape/ScaledShape.h>
#include <Jolt/Physics/Collision/Shape/StaticCompoundShape.h>
#ifdef _MSC_VER
#pragma warning(pop)
#endif

#include <glm/gtc/quaternion.hpp>

namespace yr::physics {

namespace {

[[nodiscard]] JPH::ShapeRefC build_mesh(const MeshColliderMesh& mesh) {
    if (mesh.positions.empty() || mesh.indices.size() < 3) {
        return nullptr;
    }
    JPH::VertexList vertices;
    vertices.reserve(mesh.positions.size());
    for (const Vec3& p : mesh.positions) {
        vertices.push_back(JPH::Float3(p.x, p.y, p.z));
    }
    JPH::IndexedTriangleList triangles;
    triangles.reserve(mesh.indices.size() / 3);
    const u32 count = static_cast<u32>(mesh.positions.size());
    for (usize i = 0; i + 2 < mesh.indices.size(); i += 3) {
        const u32 a = mesh.indices[i];
        const u32 b = mesh.indices[i + 1];
        const u32 c = mesh.indices[i + 2];
        if (a < count && b < count && c < count) {
            triangles.push_back(JPH::IndexedTriangle(a, b, c));
        }
    }
    if (triangles.empty()) {
        return nullptr;
    }
    const JPH::MeshShapeSettings settings(std::move(vertices), std::move(triangles));
    const auto result = settings.Create();
    return result.HasError() ? nullptr : result.Get();
}

[[nodiscard]] JPH::ShapeRefC build_convex(const MeshColliderMesh& mesh) {
    if (mesh.positions.size() < 4) {
        return nullptr;
    }
    JPH::Array<JPH::Vec3> points;
    points.reserve(mesh.positions.size());
    for (const Vec3& p : mesh.positions) {
        points.push_back(to_jph(p));
    }
    const JPH::ConvexHullShapeSettings settings(points);
    const auto result = settings.Create();
    return result.HasError() ? nullptr : result.Get();
}

[[nodiscard]] bool near_one(const Vec3& s) {
    return glm::all(glm::lessThan(glm::abs(s - Vec3(1.0f)), Vec3(1e-5f)));
}

} // namespace

Trs decompose_trs(const Mat4& m) {
    Trs out;
    out.t = Vec3(m[3]);
    Vec3 c0(m[0]);
    const Vec3 c1(m[1]);
    const Vec3 c2(m[2]);
    out.s = Vec3(glm::length(c0), glm::length(c1), glm::length(c2));
    if (glm::determinant(glm::mat3(c0, c1, c2)) < 0.0f) {
        out.s.x = -out.s.x; // mirrored placement: keep a proper rotation, flip one axis
        c0 = -c0;
    }
    if (std::abs(out.s.x) > 1e-6f && out.s.y > 1e-6f && out.s.z > 1e-6f) {
        out.r = glm::normalize(glm::quat_cast(glm::mat3(c0 / std::abs(out.s.x), c1 / out.s.y, c2 / out.s.z)));
    }
    return out;
}

Result<JPH::ShapeRefC> PhysicsWorld::Impl::build_model_shape(const std::string& mesh_key, bool convex,
                                                             const Vec3& scale) {
    const std::string cache_key = (convex ? "convex|" : "mesh|") + mesh_key;
    std::scoped_lock lock(shape_mutex);
    auto it = shape_cache.find(cache_key);
    if (it == shape_cache.end()) {
        if (!mesh_provider) {
            return make_error(ErrorCode::InvalidArgument, "No mesh provider for mesh/convex collider.", mesh_key);
        }
        const std::shared_ptr<const MeshColliderSource> source = mesh_provider(mesh_key);
        if (source == nullptr) {
            shape_cache.emplace(cache_key, CachedModelShape{.missing = true});
            return make_error(ErrorCode::NotFound, "Mesh collider geometry unavailable.", mesh_key);
        }
        CachedModelShape cached;
        cached.instances = source->instances;
        if (source->cooked && (convex ? source->cooked->has_convex : source->cooked->has_mesh)) {
            cached.meshes = convex ? source->cooked->convex : source->cooked->mesh;
        } else {
            for (const MeshColliderMesh& mesh : source->meshes) {
                cached.meshes.push_back(convex ? build_convex(mesh) : build_mesh(mesh));
            }
        }
        it = shape_cache.emplace(cache_key, std::move(cached)).first;
    }
    const CachedModelShape& model = it->second;
    if (model.missing) {
        return make_error(ErrorCode::NotFound, "Mesh collider geometry unavailable.", mesh_key);
    }

    JPH::StaticCompoundShapeSettings compound;
    u32 parts = 0;
    for (const MeshColliderInstance& inst : model.instances) {
        if (inst.mesh_index >= model.meshes.size() || model.meshes[inst.mesh_index] == nullptr) {
            continue; // fully non-solid or degenerate mesh
        }
        // Entity scale applies in the entity frame, before its rotation (body pose = entity T/R).
        const Trs local = decompose_trs(glm::scale(Mat4(1.0f), scale) * inst.transform);
        const JPH::Shape* base = model.meshes[inst.mesh_index].GetPtr();
        JPH::ShapeRefC part = base;
        if (!near_one(local.s)) {
            const JPH::Vec3 s = base->MakeScaleValid(to_jph(local.s));
            const auto scaled = JPH::ScaledShapeSettings(base, s).Create();
            if (scaled.HasError()) {
                continue;
            }
            part = scaled.Get();
        }
        compound.AddShape(to_jph(local.t), to_jph(local.r), part.GetPtr());
        ++parts;
    }
    if (parts == 0) {
        return make_error(ErrorCode::InvalidArgument, "Mesh collider has no solid triangles.", mesh_key);
    }
    const auto result = compound.Create();
    if (result.HasError()) {
        return make_error(ErrorCode::InvalidArgument, "Failed to build mesh collider.",
                          std::string(result.GetError().c_str()));
    }
    return result.Get();
}

Result<void> PhysicsWorld::prepare_mesh_shape(std::string_view mesh_key, const MeshColliderSource& source,
                                              bool convex) {
    if (!impl_->initialized) {
        return make_error(ErrorCode::InvalidArgument, "PhysicsWorld must be initialized before prepare_mesh_shape.");
    }
    const std::string cache_key = (convex ? "convex|" : "mesh|") + std::string(mesh_key);
    {
        std::scoped_lock lock(impl_->shape_mutex);
        if (impl_->shape_cache.contains(cache_key)) {
            return {};
        }
    }
    // Cook outside the lock (the world keeps stepping); the Jolt factory stays alive meanwhile.
    acquire_jolt_global();
    CachedModelShape cached;
    cached.instances = source.instances;
    for (const MeshColliderMesh& mesh : source.meshes) {
        cached.meshes.push_back(convex ? build_convex(mesh) : build_mesh(mesh));
    }
    {
        std::scoped_lock lock(impl_->shape_mutex);
        impl_->shape_cache.try_emplace(cache_key, std::move(cached));
    }
    release_jolt_global();
    return {};
}

void cook_mesh_colliders(MeshColliderSource& source, bool mesh, bool convex) {
    auto out = std::make_shared<CookedShapes>();
    out->has_mesh = mesh;
    out->has_convex = convex;
    for (const MeshColliderMesh& m : source.meshes) {
        if (mesh) out->mesh.push_back(build_mesh(m));
        if (convex) out->convex.push_back(build_convex(m));
    }
    source.cooked = std::move(out);
}

void PhysicsWorld::release_mesh_shape(std::string_view mesh_key, bool convex) {
    const std::string cache_key = (convex ? "convex|" : "mesh|") + std::string(mesh_key);
    std::scoped_lock lock(impl_->shape_mutex);
    impl_->shape_cache.erase(cache_key);
}

} // namespace yr::physics
