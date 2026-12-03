#include "physics_impl.hpp"

#include <cmath>
#include <numbers>

namespace yr::physics {

namespace {

constexpr u32 kSegments = 24;
constexpr u32 kColorStatic = 0x808080FFu;
constexpr u32 kColorMoving = 0x00FF00FFu;
constexpr u32 kColorCharacter = 0x00FFFFFFu;

struct LineSink {
    std::vector<DebugLine>& out;
    Vec3 origin;
    Quat rotation;
    u32 color;

    void line(const Vec3& a, const Vec3& b) {
        out.push_back({origin + rotation * a, origin + rotation * b, color});
    }
    /// Arc around `center` in the plane spanned by unit vectors u, v (angles in radians).
    void arc(const Vec3& center, const Vec3& u, const Vec3& v, f32 r, f32 a0, f32 a1) {
        Vec3 prev = center + r * (std::cos(a0) * u + std::sin(a0) * v);
        for (u32 i = 1; i <= kSegments; ++i) {
            const f32 a = a0 + (a1 - a0) * static_cast<f32>(i) / static_cast<f32>(kSegments);
            const Vec3 next = center + r * (std::cos(a) * u + std::sin(a) * v);
            line(prev, next);
            prev = next;
        }
    }
};

constexpr f32 kPi = std::numbers::pi_v<f32>;
constexpr Vec3 kX{1, 0, 0};
constexpr Vec3 kY{0, 1, 0};
constexpr Vec3 kZ{0, 0, 1};

void add_capsule(LineSink& s, f32 half_height, f32 radius) {
    const Vec3 top(0, half_height, 0);
    const Vec3 bottom(0, -half_height, 0);
    s.arc(top, kX, kZ, radius, 0, 2 * kPi);
    s.arc(bottom, kX, kZ, radius, 0, 2 * kPi);
    for (const Vec3& d : {kX, -kX, kZ, -kZ}) {
        s.line(top + d * radius, bottom + d * radius);
    }
    for (const Vec3& side : {kX, kZ}) {
        s.arc(top, side, kY, radius, 0, kPi);
        s.arc(bottom, side, kY, radius, kPi, 2 * kPi);
    }
}

void add_shape(LineSink& s, const ShapeInfo& shape) {
    switch (shape.kind) {
    case ShapeInfo::Kind::Box: {
        const Vec3 h = shape.half_extents;
        Vec3 c[8];
        for (int i = 0; i < 8; ++i) {
            c[i] = Vec3((i & 1) ? h.x : -h.x, (i & 2) ? h.y : -h.y, (i & 4) ? h.z : -h.z);
        }
        for (int i = 0; i < 8; ++i) {
            for (int bit = 1; bit <= 4; bit <<= 1) {
                if ((i & bit) == 0) {
                    s.line(c[i], c[i | bit]); // 12 edges
                }
            }
        }
        break;
    }
    case ShapeInfo::Kind::Sphere:
        s.arc(Vec3(0), kX, kY, shape.radius, 0, 2 * kPi);
        s.arc(Vec3(0), kY, kZ, shape.radius, 0, 2 * kPi);
        s.arc(Vec3(0), kZ, kX, shape.radius, 0, 2 * kPi);
        break;
    case ShapeInfo::Kind::Capsule:
        add_capsule(s, shape.half_height, shape.radius);
        break;
    case ShapeInfo::Kind::Mesh:
        break; // drawn as a world-space AABB by collect_debug_lines
    }
}

} // namespace

std::vector<DebugLine> PhysicsWorld::collect_debug_lines() const {
    const Impl& m = *impl_;
    std::vector<DebugLine> lines;
    if (!m.initialized) {
        return lines;
    }
    const JPH::BodyInterface& bi = m.system->GetBodyInterface();
    for (const BodySlot& slot : m.bodies) {
        if (!slot.alive) {
            continue;
        }
        if (slot.shape.kind == ShapeInfo::Kind::Mesh) {
            const JPH::AABox box = bi.GetTransformedShape(slot.id).GetWorldSpaceBounds();
            LineSink sink{lines, to_glm(box.GetCenter()), Quat(1, 0, 0, 0), kDebugColorMeshBounds};
            add_shape(sink, ShapeInfo{ShapeInfo::Kind::Box, to_glm(box.GetExtent()), 0.0f, 0.0f});
            continue;
        }
        const bool is_static = bi.GetMotionType(slot.id) == JPH::EMotionType::Static;
        LineSink sink{lines, to_glm(bi.GetPosition(slot.id)), to_glm(bi.GetRotation(slot.id)),
                      is_static ? kColorStatic : kColorMoving};
        add_shape(sink, slot.shape);
    }
    for (const CharSlot& c : m.characters) {
        if (!c.alive) {
            continue;
        }
        const Vec3 feet = to_glm(JPH::Vec3(c.character->GetPosition()));
        LineSink sink{lines, feet + Vec3(0, 0.5f * c.desc.height, 0), Quat(1, 0, 0, 0), kColorCharacter};
        add_capsule(sink, 0.5f * c.desc.height - c.desc.radius, c.desc.radius);
    }
    return lines;
}

} // namespace yr::physics
