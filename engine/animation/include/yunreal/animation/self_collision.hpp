#pragma once

// Phase J-2b: keeps the arms out of the body. The torso, pelvis, thighs and the opposite shoulder are swept ellipses (a signed
// distance per bone, fitted to the bind mesh), the arms a row of spheres. An arm that penetrates is turned
// about its shoulder until it touches; the correction is smoothed over time. Off unless
// AnimatorInput::self_collision is set. measure_self_penetration is the mesh-based check of the result.

#include "yunreal/animation/character_rig.hpp"

#include <array>
#include <span>
#include <vector>

namespace yr::animation {

/// Ellipses across one bone in bind space: knot k lies at a + (b - a) * k / (kKnots - 1).
struct BodyPart {
    static constexpr u32 kKnots = 7;
    u32 joint = 0;
    i32 arm = -1; ///< the arm this shoulder or upper arm belongs to: solid for the other arm only
    Vec3 a{0.0f}, axis{0.0f, 1.0f, 0.0f}, side{1.0f, 0.0f, 0.0f}, front{0.0f, 0.0f, 1.0f};
    f32 length = 0.0f;
    struct Knot {
        f32 cx = 0.0f, cz = 0.0f, rx = 0.0f, rz = 0.0f; ///< centre and half widths along side / front
    };
    std::array<Knot, kKnots> knots{};
};

struct ArmSphere {
    u32 joint = 0; ///< moves with this joint
    Vec3 centre{0.0f}; ///< bind space
    f32 radius = 0.0f;
};

struct ArmChain {
    u32 shoulder = 0; ///< upper arm joint
    std::vector<ArmSphere> spheres;
};

struct SelfCollisionStats {
    std::array<f32, 2> depth_m{};     ///< deepest sphere before the correction, per arm
    std::array<f32, 2> residual_m{};  ///< after it
    std::array<f32, 2> turn_deg{};    ///< applied shoulder turn
};

class SelfCollision {
public:
    /// Fits the body parts and arm spheres of a humanoid rig; no arms or torso = inactive.
    [[nodiscard]] static SelfCollision fit(const CharacterRig& rig, const SkinnedMeshData& mesh);
    [[nodiscard]] bool active() const noexcept { return !parts_.empty() && !arms_.empty(); }
    [[nodiscard]] std::span<const BodyPart> parts() const noexcept { return parts_; }
    [[nodiscard]] std::span<const ArmChain> arms() const noexcept { return arms_; }
    /// Distance from a model-space point of arm `arm` to the body (negative inside) and the outward direction.
    [[nodiscard]] f32 distance(u32 arm, std::span<const Mat4> palette, const Vec3& p, Vec3& outward) const noexcept;
    /// Model-space turn about the shoulder that frees arm i in this pose (identity when it touches nothing).
    [[nodiscard]] Quat solve(u32 arm, std::span<const Mat4> palette, f32& depth) const noexcept;
    /// Deepest sphere of arm i when it is turned by q about its shoulder.
    [[nodiscard]] f32 depth(u32 arm, std::span<const Mat4> palette, const Quat& q) const noexcept;

private:
    std::vector<BodyPart> parts_;
    std::vector<ArmChain> arms_;
    std::vector<Vec3> shoulders_; ///< bind space
};

/// Per-character smoothing state: follows a needed push quickly, lets go slowly.
struct SelfCollisionState {
    std::array<Quat, 2> turn{Quat(1.0f, 0.0f, 0.0f, 0.0f), Quat(1.0f, 0.0f, 0.0f, 0.0f)};
    bool started = false;
};
inline constexpr f32 kSelfCollisionAttack = 45.0f; ///< 1/s
inline constexpr f32 kSelfCollisionRelease = 6.0f;

struct SelfPenetration {
    u32 arm_vertices = 0;
    u32 inside = 0;        ///< arm vertices inside the rest of the body
    f32 max_depth_m = 0.0f; ///< to the nearest body vertex
};
/// Skinned arm vertices (forearm, hand, lower half of the upper arm) inside the surface of the torso, pelvis and
/// legs, by winding number. Offline QA: arm vertices x body triangles.
[[nodiscard]] SelfPenetration measure_self_penetration(const CharacterRig& rig, const SkinnedMeshData& mesh, std::span<const Vec3> posed);

} // namespace yr::animation
