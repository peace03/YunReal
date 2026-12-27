#pragma once

// Phase J-2b: sparse pose-space corrective shapes added to the bind-pose mesh before linear blend
// skinning (baked by packs/body/tools/mhr_correctives.py from the MHR v1.2.2 network). Joint
// rotations since the bind pose -> 6D features -> one sparse layer -> ReLU -> sparse vertex offsets.
// Evaluated on the CPU for the units that are active; a character without the file never uses it.

#include "yunreal/animation/gltf_rig.hpp"
#include "yunreal/core/result.hpp"
#include "yunreal/core/types.hpp"

#include <array>
#include <span>
#include <string>
#include <vector>

namespace yr::animation {

/// One rotation input E = a^-1 * (R_parent^-1 * R_joint) * b, R = joint rotation since the bind pose.
struct CorrectiveSlot {
    enum class Kind : u32 {
        Free = 0,       ///< E as it is
        Hinge = 1,      ///< roll about z by the bend angle; factor = its sign (0 = the sign seen)
        Twist = 2,      ///< roll about x that comes before the bend (forearm roll carried by the hand)
        AfterTwist = 3, ///< E without the roll of slot `source`
        Share = 4,      ///< roll about x by factor * the roll of slot `source` (helper twist joints)
    };
    Kind kind = Kind::Free;
    i32 joint = -1;
    i32 parent = -1;
    i32 source = -1; ///< an earlier slot (AfterTwist, Share)
    f32 factor = 0.0f;
    Quat a{1.0f, 0.0f, 0.0f, 0.0f};
    Quat b{1.0f, 0.0f, 0.0f, 0.0f};
};

/// Unit u: activation = relu(sum link_weight * feature[link_feature]) over links [link_begin[u], link_begin[u + 1]);
/// it adds activation * entry_offset to its entries. feature = slot * 6 + component.
struct PoseCorrectives {
    u32 vertex_count = 0;
    std::vector<CorrectiveSlot> slots;
    std::vector<u32> link_begin, link_feature;
    std::vector<f32> link_weight;
    std::vector<u32> entry_begin, entry_vertex;
    std::vector<Vec3> entry_offset; ///< bind space
};

/// Sizes, ranges, order and finite values; joint_count bounds the slot joints.
[[nodiscard]] Result<void> validate_pose_correctives(const PoseCorrectives& c, u32 joint_count);
[[nodiscard]] Result<PoseCorrectives> read_pose_correctives(const std::string& path);
[[nodiscard]] Result<void> write_pose_correctives(const std::string& path, const PoseCorrectives& c);
/// New vertices after the existing ones: vertex vertex_count + i repeats copy_of[i] (UV seam splits).
void append_vertex_copies(PoseCorrectives& c, std::span<const u32> copy_of);

/// Phase J-4: vertex vertex_count + i moves by the mean of its two parents (mesh refinement; parents come first).
void append_vertex_blends(PoseCorrectives& c, std::span<const std::array<u32, 2>> parents);

struct CorrectiveStats {
    u32 active_units = 0;
    f32 max_offset_m = 0.0f;
};

/// Offsets for one pose. `palette` = model * inverse bind per joint; offsets has vertex_count entries.
/// Allocation free once `scratch` has grown.
struct CorrectiveScratch {
    std::vector<Mat3> rotations;
    std::vector<f32> features;
    std::vector<f32> sums; ///< x, y, z, unused per vertex
};
CorrectiveStats evaluate_pose_correctives(const PoseCorrectives& c, std::span<const Mat4> palette, std::span<Vec3> offsets,
                                          CorrectiveScratch& scratch);

/// Bind mesh plus offsets with normals rebuilt over UV seams. Built once per mesh.
class CorrectedSurface {
public:
    explicit CorrectedSurface(const SkinnedMeshData& mesh);
    /// positions = bind + weight * offsets, normals area-weighted over the triangles.
    void update(const SkinnedMeshData& mesh, std::span<const Vec3> offsets, f32 weight, std::vector<Vec3>& positions,
                std::vector<Vec3>& normals) const;

private:
    std::vector<u32> shared_; ///< per vertex: first vertex at the same bind position with the same normal
};

} // namespace yr::animation
