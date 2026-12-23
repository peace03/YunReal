#pragma once

// Phase G3-a (engine/anim): C++23 aggregate data contracts for the ozz-animation v0.17 AnimGraph
// and notify subsystem. Every struct is an aggregate with default member initializers so Glaze
// JSON serialization and JSON schema generation work automatically.

#include "yunreal/core/types.hpp"

#include <array>
#include <string>
#include <vector>

namespace yr::anim {

enum class TransitionMode : u8 {
    InertializeQuintic = 0, ///< Bollo 2017 C2 quintic polynomial inertialization (single-pose eval)
    InertializeSpring = 1,  ///< Critically damped spring inertialization (exact analytical decay)
    Crossfade = 2,          ///< Classic dual-pose crossfade (reference comparison)
};

enum class NotifyCategory : u8 {
    Footstep = 0,
    Vfx = 1,
    HitWindow = 2,
    Audio = 3,
    Custom = 4,
};

enum class NotifyEdge : u8 {
    Rising = 0,  ///< Low -> High transition (window begin / event trigger)
    Falling = 1, ///< High -> Low transition (window end)
};

enum class AnimStateKind : u8 {
    Clip = 0,
    BlendSpace1D = 1,
    BlendSpace2D = 2,
};

/// Offline build options for ozz-animation v0.17 clips, iframe seek keys, and root motion.
struct AnimBuildOptions {
    bool optimize = false;
    f32 tolerance_m = 0.0005f;
    f32 distance_m = 0.1f;
    /// Interval between ozz iframe seek keys in seconds (0 = no iframes; >0 = fast random seek).
    f32 iframe_interval_sec = 0.5f;
    /// Run ozz::animation::offline::MotionExtractor to separate root motion into runtime tracks.
    bool extract_root_motion = true;
    std::string root_motion_joint = "Root";
    bool extract_pos_xz = true;
    bool extract_pos_y = false;
    bool extract_rot_y = true;
    bool loop_root_motion = false;
    /// Optional clip names to also compile as additive clips via AdditiveAnimationBuilder.
    std::vector<std::string> additive_clips;
};

struct AnimClipInfo {
    std::string name;
    f32 duration_sec = 0.0f;
    u64 ozz_bytes = 0;
    u64 motion_track_bytes = 0;
    u64 notify_track_bytes = 0;
    bool has_root_motion = false;
    bool has_additive = false;
    f32 iframe_interval_sec = 0.0f;
};

struct BlendSample1D {
    std::string clip;
    f32 coord = 0.0f;
    f32 rate_scale = 1.0f;
};

struct BlendSpace1DDesc {
    std::string name;
    std::string param = "speed";
    std::vector<BlendSample1D> samples;
    bool sync_phase = true;
    bool loop = true;
};

struct BlendSample2D {
    std::string clip;
    f32 x = 0.0f;
    f32 y = 0.0f;
    f32 rate_scale = 1.0f;
};

struct BlendSpace2DDesc {
    std::string name;
    std::string param_x = "strafe_x";
    std::string param_y = "strafe_y";
    std::vector<BlendSample2D> samples;
    bool sync_phase = true;
    bool loop = true;
};

struct BoneWeightOverride {
    std::string joint;
    f32 weight = 1.0f;
};

/// Upper/lower-body bone mask descriptor: subtree rooted at `root_joint` gets weight 1, optional
/// ramp/overrides customize spine falloff, `invert` builds the lower-body complement.
struct LayerMaskDesc {
    std::string name = "upper_body";
    std::string root_joint = "spine_01";
    std::vector<BoneWeightOverride> overrides;
    bool invert = false;
};

struct OverlayLayerDesc {
    std::string name = "upper_layer";
    std::string clip = "reach";
    std::string mask_name = "upper_body";
    std::string weight_param = "upper_weight";
    bool additive = false;
    bool loop = true;
    f32 rate = 1.0f;
};

struct TwoBoneIkDesc {
    std::string name;
    std::string start_joint;
    std::string mid_joint;
    std::string end_joint;
    std::array<f32, 3> mid_axis_local{0.0f, 0.0f, 1.0f};
    std::array<f32, 3> pole_vector_model{0.0f, 0.0f, 1.0f};
    f32 soften = 0.97f;
    f32 twist_angle = 0.0f;
    f32 weight = 1.0f;
    bool enabled = false;
};

struct AimIkJointDesc {
    std::string joint;
    f32 weight = 1.0f;
};

struct AimIkDesc {
    std::string name = "head_aim";
    std::vector<AimIkJointDesc> chain;
    std::array<f32, 3> forward_local{0.0f, 0.0f, 1.0f};
    std::array<f32, 3> up_local{0.0f, 1.0f, 0.0f};
    std::array<f32, 3> offset_local{0.0f, 0.0f, 0.0f};
    std::array<f32, 3> pole_vector_model{0.0f, 1.0f, 0.0f};
    f32 twist_angle = 0.0f;
    f32 weight = 1.0f;
    bool enabled = false;
};

/// Authored notify window on a clip, compiled into an ozz::animation::FloatTrack.
struct NotifyWindowDesc {
    std::string clip;
    std::string name;
    NotifyCategory category = NotifyCategory::Footstep;
    f32 start_sec = 0.0f;
    f32 end_sec = 0.0f; ///< <= start_sec creates a crisp pulse window
    std::string bone;
    std::string payload;
    f32 threshold = 0.5f;
};

struct AnimStateDesc {
    std::string name;
    AnimStateKind kind = AnimStateKind::Clip;
    std::string source; ///< clip name or blend space name
    bool loop = true;
    f32 rate = 1.0f;
};

struct AnimGraphDesc {
    u32 version = 1;
    std::string name = "default_anim_graph";
    std::string initial_state = "locomotion";
    TransitionMode transition_mode = TransitionMode::InertializeQuintic;
    f32 default_transition_sec = 0.25f;
    bool root_motion_enabled = false;
    std::vector<AnimStateDesc> states;
    std::vector<BlendSpace1DDesc> blend_spaces_1d;
    std::vector<BlendSpace2DDesc> blend_spaces_2d;
    std::vector<LayerMaskDesc> masks;
    std::vector<OverlayLayerDesc> layers;
    std::vector<TwoBoneIkDesc> two_bone_iks;
    std::vector<AimIkDesc> aim_iks;
    std::vector<NotifyWindowDesc> notifies;
};

/// Runtime notify event emitted on rising or falling edge of an ozz FloatTrack.
struct AnimNotifyEvent {
    u64 serial = 0;
    std::string clip;
    std::string name;
    NotifyCategory category = NotifyCategory::Footstep;
    NotifyEdge edge = NotifyEdge::Rising;
    f32 ratio = 0.0f;
    f32 clip_time_sec = 0.0f;
    f32 track_value = 0.0f;
    std::string bone;
    std::string payload;
};

struct RootMotionDelta {
    Vec3 translation{0.0f};
    Quat rotation{1.0f, 0.0f, 0.0f, 0.0f};
};

struct IkSolveStatus {
    std::string name;
    bool enabled = false;
    bool reached = false;
    f32 error_m = 0.0f;
    f32 aim_angle_deg = 0.0f;
};

struct AnimGraphStats {
    std::string active_state;
    f32 state_time_sec = 0.0f;
    f32 state_ratio = 0.0f;
    bool inertializing = false;
    f32 inertialize_elapsed_sec = 0.0f;
    f32 inertialize_duration_sec = 0.0f;
    f32 max_joint_step_deg = 0.0f;
    f32 upper_layer_weight = 0.0f;
    u32 active_clips = 0;
    u64 notifies_fired_total = 0;
    u32 notifies_fired_last = 0;
    bool hit_window_active = false;
    f64 evaluate_us = 0.0;
    RootMotionDelta root_motion{};
    std::vector<IkSolveStatus> ik_status;
};

} // namespace yr::anim
