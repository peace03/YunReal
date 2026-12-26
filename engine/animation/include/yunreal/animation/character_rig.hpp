#pragma once

// Item 202 (Phase D1-a) character core: the two-layer skeleton a Character Conditioner writes.
// Layer 1 (animation joints) carries clips, warping and IK; layer 2 (deform joints) is what the
// skin palette uses: the weighted animation joints plus leaf twist joints that take a share of a
// driver joint's roll about their bone axis (swing-twist decomposition). Pose evaluation here is
// allocation free after CharacterRig::create (fixed-size scratch owned by the caller).

#include "yunreal/animation/gltf_rig.hpp"
#include "yunreal/core/result.hpp"
#include "yunreal/core/types.hpp"

#include <array>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace yr::animation {

/// Leaf deform joint on `bone` that rolls by `ratio` x the roll of `driver` about the bone axis
/// (driver == bone: the bone's own roll relative to its parent, used with a negative ratio near
/// the shoulder / hip; driver = child joint: the child's roll, e.g. the hand's along the forearm).
struct TwistJoint {
    std::string name;
    std::string bone;
    std::string driver;
    f32 ratio = 0.5f;
};

struct CharacterFoot {
    std::string name; ///< "l" | "r"
    std::string thigh;
    std::string calf;
    std::string foot;
    std::string ball;
};

/// Marker on a clip (time warping aligns it with a gameplay moment).
struct ClipEvent {
    std::string clip;
    std::string name;
    f32 time_sec = 0.0f;
};

/// Root-motion summary of one clip, sampled at `fps` (distance matching, stride warping).
struct ClipLocomotion {
    std::string clip;
    f32 fps = 30.0f;
    f32 speed_mps = 0.0f;              ///< mean horizontal root speed
    std::vector<f32> distance_m;       ///< cumulative horizontal root distance per sample
    /// Planted spans per foot (seconds), in CharacterDesc::feet order.
    std::vector<std::vector<std::array<f32, 2>>> contacts;
};

/// `<name>.character.json` next to the rig GLB.
struct CharacterDesc {
    u32 version = 1;
    std::string rig;                          ///< GLB file name (same folder)
    std::string root = "Root";                ///< root-motion joint (ground)
    std::string pelvis = "pelvis";
    std::vector<std::string> spine;           ///< orientation warping counter-rotation chain, pelvis excluded
    std::vector<std::string> animation_joints;
    std::vector<std::string> deform_joints;
    std::vector<TwistJoint> twists;
    std::vector<CharacterFoot> feet;
    std::vector<ClipEvent> events;
    std::vector<ClipLocomotion> locomotion;
    f32 height_m = 0.0f;
    f32 ankle_height_m = 0.0f;                ///< ankle joint height in the bind pose
    std::optional<std::string> hair;          ///< Phase J-1: .hair.json in the same folder (absent = none)
    std::optional<std::string> correctives;   ///< Phase J-2b: .correctives.bin in the same folder (absent = none)
};

[[nodiscard]] Result<CharacterDesc> parse_character_desc(std::string_view json);
[[nodiscard]] Result<std::string> write_character_desc(const CharacterDesc& desc);

/// Swing-twist: signed angle (rad) of the twist of `q` about unit `axis`.
[[nodiscard]] f32 twist_angle(const Quat& q, const Vec3& axis) noexcept;

/// Resolved rig: joint indices, rest data and the twist layer of one GLB + character.json.
class CharacterRig {
public:
    struct Twist {
        u32 joint = 0;
        u32 bone = 0;
        u32 driver = 0;
        u32 driver_parent = 0;  ///< parent of driver (the roll is measured relative to it)
        Vec3 axis_driver_parent{0.0f, 1.0f, 0.0f}; ///< bone axis in the driver parent's rest frame
        Quat rest_rel{1.0f, 0.0f, 0.0f, 0.0f};    ///< driver's rest rotation relative to driver_parent
        Vec3 axis_bone{0.0f, 1.0f, 0.0f};          ///< bone axis in the bone's rest frame
        f32 ratio = 0.5f;
    };
    struct Foot {
        u32 thigh = 0, calf = 0, foot = 0, ball = 0;
    };

    [[nodiscard]] static Result<CharacterRig> create(const GltfRig& rig, const CharacterDesc& desc);

    [[nodiscard]] u32 joint_count() const noexcept { return static_cast<u32>(joints_.size()); }
    [[nodiscard]] std::span<const JointDesc> joints() const noexcept { return joints_; }
    [[nodiscard]] std::span<const Mat4> inverse_bind() const noexcept { return inverse_bind_; }
    [[nodiscard]] std::span<const i32> parents() const noexcept { return parents_; }
    [[nodiscard]] std::span<const Twist> twists() const noexcept { return twists_; }
    [[nodiscard]] std::span<const Foot> feet() const noexcept { return feet_; }
    [[nodiscard]] std::span<const u32> spine() const noexcept { return spine_; }
    [[nodiscard]] u32 root() const noexcept { return root_; }
    [[nodiscard]] u32 pelvis() const noexcept { return pelvis_; }
    [[nodiscard]] const CharacterDesc& desc() const noexcept { return desc_; }
    [[nodiscard]] i32 find(std::string_view name) const noexcept;
    /// Rest model matrices (bind pose).
    [[nodiscard]] std::span<const Mat4> rest_model() const noexcept { return rest_model_; }

    /// Linear / nlerp clip sample (as ozz samples it) into local poses; empty channels = rest.
    void sample(const ClipDesc& clip, f32 time_sec, std::span<JointPose> out_local) const noexcept;
    /// out = lerp / nlerp(a, b, w) per joint.
    static void blend(std::span<const JointPose> a, std::span<const JointPose> b, f32 w,
                      std::span<JointPose> out) noexcept;
    /// Local -> model (parents precede children).
    void local_to_model(std::span<const JointPose> local, std::span<Mat4> out_model) const noexcept;
    /// Overwrites the twist joints' model matrices (deform layer). No-op without twists.
    void apply_twist(std::span<Mat4> model) const noexcept;
    /// Twist joints follow their bone rigidly (the deform layer switched off: plain LBS).
    void apply_rigid_twist(std::span<Mat4> model) const noexcept;
    /// palette[j] = model[j] * inverse_bind[j].
    void palette(std::span<const Mat4> model, std::span<Mat4> out) const noexcept;
    /// Model -> local for one joint after its model matrix changed (IK writes model space).
    [[nodiscard]] JointPose model_to_local(std::span<const Mat4> model, u32 joint) const noexcept;

private:
    CharacterDesc desc_;
    std::vector<JointDesc> joints_;
    std::vector<i32> parents_;
    std::vector<Mat4> inverse_bind_;
    std::vector<Mat4> rest_model_;
    std::vector<Twist> twists_;
    std::vector<Foot> feet_;
    std::vector<u32> spine_;
    u32 root_ = 0;
    u32 pelvis_ = 0;
};

/// CPU dual quaternion skinning (comparison reference for the LBS + twist choice). Palette
/// matrices must be rigid (rotation + translation); scale is ignored.
[[nodiscard]] Result<void> skin_vertices_dqs(std::span<const Mat4> palette, const SkinnedMeshData& mesh,
                                             std::vector<Vec3>& out_positions);

} // namespace yr::animation
