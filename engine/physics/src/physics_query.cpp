// ECR-U05 scene queries: closest-hit raycast and overlap_sphere with Collider.layer masks,
// sensor exclusion and one ignored owner (the calling entity).
#include "physics_impl.hpp"

#ifdef _MSC_VER
#pragma warning(push, 0)
#endif
#include <Jolt/Physics/Collision/BroadPhase/BroadPhaseQuery.h>
#include <Jolt/Physics/Collision/CastResult.h>
#include <Jolt/Physics/Collision/CollisionDispatch.h>
#include <Jolt/Physics/Collision/CollideShape.h>
#include <Jolt/Physics/Collision/ShapeCast.h>
#include <Jolt/Physics/Collision/CollisionCollectorImpl.h>
#ifdef _MSC_VER
#pragma warning(pop)
#endif

#include <algorithm>

namespace yr::physics {

namespace {

class QueryBodyFilter final : public JPH::BodyFilter {
public:
    QueryBodyFilter(const std::unordered_map<u32, u32>& id_to_slot, const std::vector<BodySlot>& bodies,
                    const QueryFilter& f)
        : id_to_slot_(id_to_slot), bodies_(bodies), f_(f) {}

    bool ShouldCollideLocked(const JPH::Body& body) const override {
        if (body.IsSensor() && !f_.include_triggers) {
            return false;
        }
        if (f_.ignore_user_data != 0 && body.GetUserData() == f_.ignore_user_data) {
            return false;
        }
        if (f_.ignore_thin_m > 0.0f) {
            const JPH::Vec3 s = body.GetShape()->GetLocalBounds().GetSize();
            const f32 lo = std::min({s.GetX(), s.GetY(), s.GetZ()});
            const f32 hi = std::max({s.GetX(), s.GetY(), s.GetZ()});
            if (s.GetX() + s.GetY() + s.GetZ() - lo - hi < f_.ignore_thin_m) return false;
        }
        const auto it = id_to_slot_.find(body.GetID().GetIndexAndSequenceNumber());
        return it != id_to_slot_.end() && (bodies_[it->second].layer & f_.layer_mask) != 0u;
    }

private:
    const std::unordered_map<u32, u32>& id_to_slot_;
    const std::vector<BodySlot>& bodies_;
    QueryFilter f_;
};

} // namespace

std::optional<RayHit> PhysicsWorld::raycast(const Vec3& origin, const Vec3& direction, f32 max_distance,
                                            const QueryFilter& filter) const {
    const Impl& m = *impl_;
    const f32 len = glm::length(direction);
    if (!m.initialized || !std::isfinite(max_distance) || !(max_distance > 0.0f) || !finite_v(origin) ||
        !std::isfinite(len) || !(len > 0.0f)) {
        return std::nullopt;
    }
    const Vec3 dir = direction / len;
    const JPH::RRayCast ray(to_jph(origin), to_jph(dir * max_distance));
    JPH::RayCastResult hit;
    const QueryBodyFilter body_filter(m.id_to_slot, m.bodies, filter);
    if (!m.system->GetNarrowPhaseQuery().CastRay(ray, hit, {}, {}, body_filter)) {
        return std::nullopt;
    }
    const auto it = m.id_to_slot.find(hit.mBodyID.GetIndexAndSequenceNumber());
    if (it == m.id_to_slot.end()) {
        return std::nullopt;
    }
    const BodySlot& slot = m.bodies[it->second];
    const JPH::Vec3 point = ray.GetPointOnRay(hit.mFraction);
    RayHit out;
    out.body = BodyHandle{it->second, slot.generation};
    out.user_data = slot.user_data;
    out.point = to_glm(point);
    out.distance = hit.mFraction * max_distance;
    const JPH::BodyLockRead lock(m.system->GetBodyLockInterface(), hit.mBodyID);
    if (lock.Succeeded()) {
        out.normal = to_glm(lock.GetBody().GetWorldSpaceSurfaceNormal(hit.mSubShapeID2, point));
    }
    return out;
}

std::vector<BodyHandle> PhysicsWorld::bodies_in_aabb(const Vec3& min, const Vec3& max,
                                                     const QueryFilter& filter) const {
    const Impl& m = *impl_;
    std::vector<BodyHandle> out;
    if (!m.initialized || !finite_v(min) || !finite_v(max)) return out;
    JPH::AllHitCollisionCollector<JPH::CollideShapeBodyCollector> collector;
    m.system->GetBroadPhaseQuery().CollideAABox(JPH::AABox(to_jph(min), to_jph(max)), collector);
    const QueryBodyFilter body_filter(m.id_to_slot, m.bodies, filter);
    for (const JPH::BodyID& id : collector.mHits) {
        const JPH::BodyLockRead lock(m.system->GetBodyLockInterface(), id);
        if (!lock.Succeeded() || !body_filter.ShouldCollideLocked(lock.GetBody())) continue;
        const auto it = m.id_to_slot.find(id.GetIndexAndSequenceNumber());
        if (it != m.id_to_slot.end()) out.push_back(BodyHandle{it->second, m.bodies[it->second].generation});
    }
    std::ranges::sort(out, [](const BodyHandle& a, const BodyHandle& b) { return a.index < b.index; });
    return out;
}

u64 PhysicsWorld::body_user_data(BodyHandle body) const {
    const BodySlot* slot = impl_->find(body);
    return slot != nullptr ? slot->user_data : 0u;
}

std::optional<RayHit> PhysicsWorld::raycast_bodies(std::span<const BodyHandle> bodies, const Vec3& origin,
                                                   const Vec3& direction, f32 max_distance) const {
    const Impl& m = *impl_;
    const f32 len = glm::length(direction);
    if (!m.initialized || bodies.empty() || !std::isfinite(max_distance) || !(max_distance > 0.0f) ||
        !finite_v(origin) || !std::isfinite(len) || !(len > 0.0f)) {
        return std::nullopt;
    }
    const Vec3 dir = direction / len;
    const JPH::RRayCast ray(to_jph(origin), to_jph(dir * max_distance));
    std::optional<RayHit> best;
    f32 best_fraction = std::nextafter(1.0f, 2.0f); // nothing past max_distance
    for (const BodyHandle h : bodies) {
        const BodySlot* slot = m.find(h);
        if (slot == nullptr) continue;
        const JPH::BodyLockRead lock(m.system->GetBodyLockInterface(), slot->id);
        if (!lock.Succeeded()) continue;
        const JPH::Body& body = lock.GetBody();
        JPH::RayCastResult hit;
        hit.mFraction = best_fraction;
        if (!body.GetTransformedShape().CastRay(ray, hit) || hit.mFraction >= best_fraction) continue;
        best_fraction = hit.mFraction;
        const JPH::RVec3 point = ray.GetPointOnRay(hit.mFraction);
        best = RayHit{.body = h, .user_data = slot->user_data, .point = to_glm(point),
                      .normal = to_glm(body.GetWorldSpaceSurfaceNormal(hit.mSubShapeID2, point)),
                      .distance = hit.mFraction * max_distance};
    }
    return best;
}

std::optional<BodyBounds> PhysicsWorld::body_bounds(BodyHandle body) const {
    const BodySlot* slot = impl_->find(body);
    if (slot == nullptr) return std::nullopt;
    const JPH::BodyLockRead lock(impl_->system->GetBodyLockInterface(), slot->id);
    if (!lock.Succeeded()) return std::nullopt;
    const JPH::AABox box = lock.GetBody().GetTransformedShape().GetWorldSpaceBounds();
    return BodyBounds{to_glm(box.mMin), to_glm(box.mMax)};
}

std::optional<Penetration> PhysicsWorld::penetration(BodyHandle a, BodyHandle b) const {
    const auto box_a = body_bounds(a);
    const auto box_b = body_bounds(b);
    if (!box_a || !box_b) return std::nullopt;
    const Vec3 overlap = glm::min(box_a->max, box_b->max) - glm::max(box_a->min, box_b->min);
    const f32 box_depth = std::min({overlap.x, overlap.y, overlap.z});
    if (!(box_depth > 0.0f)) return std::nullopt;
    const Impl& m = *impl_;
    // One body lock at a time: Jolt asserts on nested locks.
    const auto shape_of = [&m](JPH::BodyID id) {
        const JPH::BodyLockRead lock(m.system->GetBodyLockInterface(), id);
        return lock.Succeeded() ? lock.GetBody().GetTransformedShape() : JPH::TransformedShape();
    };
    const JPH::TransformedShape sa = shape_of(m.find(a)->id);
    const JPH::TransformedShape sb = shape_of(m.find(b)->id);
    if (sa.mShape == nullptr || sb.mShape == nullptr) return std::nullopt;
    // Jolt has no triangle-vs-triangle collision.
    if (sa.mShape->MustBeStatic() && sb.mShape->MustBeStatic()) return Penetration{box_depth, false};
    JPH::CollideShapeSettings settings;
    settings.mBackFaceMode = JPH::EBackFaceMode::CollideWithBackFaces;
    JPH::AllHitCollisionCollector<JPH::CollideShapeCollector> collector;
    JPH::CollisionDispatch::sCollideShapeVsShape(
        sa.mShape, sb.mShape, JPH::Vec3::sReplicate(1.0f), JPH::Vec3::sReplicate(1.0f),
        sa.GetCenterOfMassTransform().ToMat44(), sb.GetCenterOfMassTransform().ToMat44(),
        JPH::SubShapeIDCreator(), JPH::SubShapeIDCreator(), settings, collector);
    f32 depth = 0.0f;
    for (const JPH::CollideShapeResult& r : collector.mHits) depth = std::max(depth, r.mPenetrationDepth);
    if (!(depth > 0.0f)) return std::nullopt;
    return Penetration{depth, true};
}

std::optional<RayHit> PhysicsWorld::cast_sphere(const Vec3& origin, f32 radius, const Vec3& direction,
                                                f32 max_distance, const QueryFilter& filter) const {
    const Impl& m = *impl_;
    const f32 len = glm::length(direction);
    if (!m.initialized || !std::isfinite(max_distance) || !(max_distance > 0.0f) || !finite_v(origin) ||
        !std::isfinite(radius) || !(radius > 0.0f) || !std::isfinite(len) || !(len > 0.0f)) {
        return std::nullopt;
    }
    const Vec3 dir = direction / len;
    JPH::SphereShape sphere(radius);
    sphere.SetEmbedded();
    const JPH::RShapeCast cast(&sphere, JPH::Vec3::sReplicate(1.0f), JPH::RMat44::sTranslation(to_jph(origin)),
                               to_jph(dir * max_distance));
    JPH::ShapeCastSettings settings;
    settings.mReturnDeepestPoint = false;
    JPH::ClosestHitCollisionCollector<JPH::CastShapeCollector> collector;
    const QueryBodyFilter body_filter(m.id_to_slot, m.bodies, filter);
    m.system->GetNarrowPhaseQuery().CastShape(cast, settings, JPH::RVec3::sZero(), collector, {}, {}, body_filter);
    if (!collector.HadHit()) return std::nullopt;
    const JPH::ShapeCastResult& hit = collector.mHit;
    const auto it = m.id_to_slot.find(hit.mBodyID2.GetIndexAndSequenceNumber());
    if (it == m.id_to_slot.end()) return std::nullopt;
    const BodySlot& slot = m.bodies[it->second];
    RayHit out;
    out.body = BodyHandle{it->second, slot.generation};
    out.user_data = slot.user_data;
    out.point = to_glm(JPH::Vec3(hit.mContactPointOn2));
    const JPH::Vec3 n = -hit.mPenetrationAxis;
    out.normal = n.LengthSq() > 1e-12f ? to_glm(n.Normalized()) : -dir;
    out.distance = std::max(0.0f, hit.mFraction) * max_distance;
    return out;
}

std::vector<OverlapHit> PhysicsWorld::overlap_sphere(const Vec3& center, f32 radius,
                                                     const QueryFilter& filter) const {
    const Impl& m = *impl_;
    std::vector<OverlapHit> out;
    if (!m.initialized || !finite_v(center) || !std::isfinite(radius) || !(radius > 0.0f)) {
        return out;
    }
    JPH::SphereShape sphere(radius);
    sphere.SetEmbedded();
    const JPH::CollideShapeSettings settings;
    JPH::AllHitCollisionCollector<JPH::CollideShapeCollector> collector;
    const QueryBodyFilter body_filter(m.id_to_slot, m.bodies, filter);
    m.system->GetNarrowPhaseQuery().CollideShape(&sphere, JPH::Vec3::sReplicate(1.0f),
                                                 JPH::RMat44::sTranslation(to_jph(center)), settings,
                                                 JPH::RVec3::sZero(), collector, {}, {}, body_filter);
    // Compound parts report one hit each: keep one entry per body, in a deterministic order.
    std::vector<u32> slots;
    for (const JPH::CollideShapeResult& r : collector.mHits) {
        const auto it = m.id_to_slot.find(r.mBodyID2.GetIndexAndSequenceNumber());
        if (it != m.id_to_slot.end()) {
            slots.push_back(it->second);
        }
    }
    std::ranges::sort(slots);
    slots.erase(std::unique(slots.begin(), slots.end()), slots.end());
    for (const u32 index : slots) {
        out.push_back({BodyHandle{index, m.bodies[index].generation}, m.bodies[index].user_data});
    }
    std::ranges::sort(out, [](const OverlapHit& a, const OverlapHit& b) {
        return a.user_data != b.user_data ? a.user_data < b.user_data : a.body.index < b.body.index;
    });
    return out;
}

} // namespace yr::physics
