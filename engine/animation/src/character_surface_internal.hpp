// Phase J-2b: Character Conditioner steps for spread twist joints, UV seams and pose correctives.
#pragma once

#include "yunreal/animation/character_conditioner.hpp"
#include "yunreal/animation/pose_correctives.hpp"

#include <span>
#include <utility>
#include <vector>

namespace yr::animation::character_detail {

using SparseWeights = std::vector<std::pair<u32, f32>>;

/// `count` twist joints along one bone; the skin between two of them rolls by a linear mix. proximal: the bone's
/// own roll is undone at its start (upper arm, thigh); otherwise the child's roll builds up to its end (forearm).
struct SpreadTwist {
    const char* stem;   ///< joint name without the number, e.g. "upperarm_twist_"
    const char* side;   ///< "_l" | "_r"
    const char* driver; ///< joint whose roll is spread
    bool proximal = false;
    u32 bone = 0;
    Vec3 a{0.0f}, b{0.0f}; ///< bone start and end
};
void add_spread_twist(const SpreadTwist& t, u32 count, std::span<const Vec3> positions, std::vector<JointDesc>& skeleton,
                      std::vector<Vec3>& heads, std::vector<TwistJoint>& twists, std::vector<SparseWeights>& weights);

/// Gives the mesh one UV per vertex: a vertex with several UVs is repeated after the existing vertices.
/// Returns the vertex each added one repeats.
[[nodiscard]] std::vector<u32> split_uv_seams(SkinnedMeshData& mesh, std::span<const std::array<f32, 2>> uvs,
                                              std::span<const std::array<u32, 3>> uv_triangles);

/// One arm turned about its shoulder by the A-pose step, blended by `blend` (0..1) per vertex.
struct ArmTurn {
    Quat q{1.0f, 0.0f, 0.0f, 0.0f};
    std::vector<u8> joints;  ///< subtree mask
    std::vector<f32> blend;
};
/// Source units and bind pose -> the conditioned character's.
void rebind_correctives(PoseCorrectives& c, f32 scale, std::span<const ArmTurn> turns);

} // namespace yr::animation::character_detail
