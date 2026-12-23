#include "yunreal/anim/anim_graph.hpp"

#include <glaze/glaze.hpp>

namespace yr::anim {

namespace {
constexpr glz::opts kLenient{.error_on_unknown_keys = false};
}

Result<AnimGraphDesc> parse_anim_graph_desc(std::string_view json) {
    if (json.empty()) {
        return make_error(ErrorCode::ParseError, "AnimGraph JSON is empty.");
    }
    AnimGraphDesc desc;
    const auto err = glz::read<kLenient>(desc, json);
    if (err) {
        return make_error(ErrorCode::ParseError, glz::format_error(err, json));
    }
    if (desc.states.empty()) {
        return make_error(ErrorCode::InvalidArgument, "AnimGraph must define at least one state.");
    }
    return desc;
}

Result<std::string> write_anim_graph_desc(const AnimGraphDesc& desc) {
    std::string out;
    const auto err = glz::write<glz::opts{.prettify = true}>(desc, out);
    if (err) {
        return make_error(ErrorCode::ParseError, "Failed to serialize AnimGraphDesc.");
    }
    return out;
}

AnimGraphDesc make_default_humanoid_graph_desc(const animation::CharacterRig& rig) {
    AnimGraphDesc desc;
    desc.name = "humanoid_locomotion_g3a";
    desc.initial_state = "locomotion_1d";
    desc.transition_mode = TransitionMode::InertializeQuintic;
    desc.default_transition_sec = 0.25f;
    desc.root_motion_enabled = false;

    // 1D speed blend space (idle -> stop/slow -> walk)
    BlendSpace1DDesc bs1d;
    bs1d.name = "loco_1d";
    bs1d.param = "speed";
    bs1d.sync_phase = true;
    bs1d.loop = true;
    bs1d.samples = {
        {.clip = "idle", .coord = 0.0f, .rate_scale = 1.0f},
        {.clip = "walk", .coord = 1.2f, .rate_scale = 1.0f},
    };
    desc.blend_spaces_1d.push_back(bs1d);

    // 2D directional/speed blend space (idle center + walk/stop/reach anchors)
    BlendSpace2DDesc bs2d;
    bs2d.name = "loco_2d";
    bs2d.param_x = "strafe_x";
    bs2d.param_y = "strafe_y";
    bs2d.sync_phase = true;
    bs2d.loop = true;
    bs2d.samples = {
        {.clip = "idle", .x = 0.0f, .y = 0.0f, .rate_scale = 1.0f},
        {.clip = "walk", .x = 0.0f, .y = 1.0f, .rate_scale = 1.0f},
        {.clip = "stop", .x = 0.0f, .y = -1.0f, .rate_scale = 1.0f},
        {.clip = "walk", .x = -1.0f, .y = 0.0f, .rate_scale = 0.9f},
        {.clip = "walk", .x = 1.0f, .y = 0.0f, .rate_scale = 0.9f},
    };
    desc.blend_spaces_2d.push_back(bs2d);

    desc.states = {
        {.name = "locomotion_1d", .kind = AnimStateKind::BlendSpace1D, .source = "loco_1d", .loop = true, .rate = 1.0f},
        {.name = "locomotion_2d", .kind = AnimStateKind::BlendSpace2D, .source = "loco_2d", .loop = true, .rate = 1.0f},
        {.name = "idle", .kind = AnimStateKind::Clip, .source = "idle", .loop = true, .rate = 1.0f},
        {.name = "walk", .kind = AnimStateKind::Clip, .source = "walk", .loop = true, .rate = 1.0f},
        {.name = "stop", .kind = AnimStateKind::Clip, .source = "stop", .loop = false, .rate = 1.0f},
        {.name = "reach", .kind = AnimStateKind::Clip, .source = "reach", .loop = false, .rate = 1.0f},
    };

    // Upper-body bone mask with spine ramp + lower-body complement.
    LayerMaskDesc upper;
    upper.name = "upper_body";
    const auto& spine = rig.desc().spine;
    upper.root_joint = spine.empty() ? "spine_01" : spine.front();
    for (usize i = 0; i < spine.size(); ++i) {
        const f32 w = static_cast<f32>(i + 1u) / static_cast<f32>(spine.size() + 1u);
        upper.overrides.push_back({spine[i], w});
    }
    desc.masks.push_back(upper);

    LayerMaskDesc lower = upper;
    lower.name = "lower_body";
    lower.invert = true;
    desc.masks.push_back(lower);

    desc.layers.push_back({
        .name = "upper_reach",
        .clip = "reach",
        .mask_name = "upper_body",
        .weight_param = "upper_weight",
        .additive = false,
        .loop = true,
        .rate = 1.0f,
    });

    // Two-bone IK rigs (left/right feet + right arm).
    for (const animation::CharacterFoot& f : rig.desc().feet) {
        desc.two_bone_iks.push_back({
            .name = "foot_" + f.name,
            .start_joint = f.thigh,
            .mid_joint = f.calf,
            .end_joint = f.foot,
            .mid_axis_local = {1.0f, 0.0f, 0.0f},
            .pole_vector_model = {0.0f, 0.0f, 1.0f},
            .soften = 0.97f,
            .twist_angle = 0.0f,
            .weight = 1.0f,
            .enabled = false,
        });
    }
    if (rig.find("upperarm_r") >= 0 && rig.find("lowerarm_r") >= 0 && rig.find("hand_r") >= 0) {
        desc.two_bone_iks.push_back({
            .name = "hand_r",
            .start_joint = "upperarm_r",
            .mid_joint = "lowerarm_r",
            .end_joint = "hand_r",
            .mid_axis_local = {0.0f, 1.0f, 0.0f},
            .pole_vector_model = {0.0f, -0.5f, -1.0f},
            .soften = 0.97f,
            .twist_angle = 0.0f,
            .weight = 1.0f,
            .enabled = false,
        });
    }

    // Multi-joint Aim IK chain (spine -> neck -> head).
    AimIkDesc aim;
    aim.name = "head_aim";
    if (rig.find("spine_02") >= 0) aim.chain.push_back({"spine_02", 0.25f});
    if (rig.find("spine_03") >= 0) aim.chain.push_back({"spine_03", 0.35f});
    if (rig.find("neck_01") >= 0) aim.chain.push_back({"neck_01", 0.55f});
    if (rig.find("head") >= 0) aim.chain.push_back({"head", 1.0f});
    aim.forward_local = {0.0f, 0.0f, 1.0f};
    aim.up_local = {0.0f, 1.0f, 0.0f};
    aim.pole_vector_model = {0.0f, 1.0f, 0.0f};
    aim.enabled = false;
    if (!aim.chain.empty()) desc.aim_iks.push_back(std::move(aim));

    // Authored notify tracks: walk footsteps + dust VFX, reach hit window + contact VFX.
    desc.notifies = {
        {.clip = "walk", .name = "footstep_l", .category = NotifyCategory::Footstep,
         .start_sec = 0.04f, .end_sec = 0.14f, .bone = "foot_l", .payload = "concrete_l"},
        {.clip = "walk", .name = "footstep_r", .category = NotifyCategory::Footstep,
         .start_sec = 0.52f, .end_sec = 0.62f, .bone = "foot_r", .payload = "concrete_r"},
        {.clip = "walk", .name = "dust_step_l", .category = NotifyCategory::Vfx,
         .start_sec = 0.04f, .end_sec = 0.12f, .bone = "foot_l", .payload = "dust_puff"},
        {.clip = "walk", .name = "dust_step_r", .category = NotifyCategory::Vfx,
         .start_sec = 0.52f, .end_sec = 0.60f, .bone = "foot_r", .payload = "dust_puff"},
        {.clip = "reach", .name = "reach_hit_window", .category = NotifyCategory::HitWindow,
         .start_sec = 0.60f, .end_sec = 1.05f, .bone = "hand_r", .payload = "melee_reach"},
        {.clip = "reach", .name = "reach_spark", .category = NotifyCategory::Vfx,
         .start_sec = 0.78f, .end_sec = 0.86f, .bone = "hand_r", .payload = "contact_spark"},
    };
    return desc;
}

} // namespace yr::anim
