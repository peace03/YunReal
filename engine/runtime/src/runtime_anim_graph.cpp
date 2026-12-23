// Phase G3-a: Lazy runtime MCP tools for ozz-animation v0.17 AnimGraph & notifies
// (`anim_graph.attach`, `anim_graph.set`, `anim_graph.status`, `anim_graph.detach`).
// Default off: characters untouched by `anim_graph.attach` keep `anim_graph == nullptr` and run
// the existing CharacterAnimator path with zero overhead and 0 pixel difference.

#include "runtime_character_state.hpp"

#include <glaze/glaze.hpp>

#include <algorithm>
#include <array>
#include <optional>
#include <string>
#include <vector>

namespace yr::runtime {

namespace anim_graph_json {

constexpr glz::opts kLenient{.error_on_unknown_keys = false};

struct AttachParams {
    std::string entity;
    std::string graph_json;       ///< optional custom AnimGraphDesc JSON (empty = default humanoid graph)
    f32 iframe_interval_sec = 0.5f;
    bool extract_root_motion = true;
    bool root_motion_enabled = false;
    bool optimize = false;
};

struct TwoBoneSet {
    std::string name;
    bool enabled = true;
    std::array<f32, 3> target{0.0f, 0.0f, 0.0f};
    std::array<f32, 3> pole{0.0f, 0.0f, 1.0f};
    f32 weight = 1.0f;
    f32 soften = -1.0f;
};

struct AimSet {
    std::string name = "head_aim";
    bool enabled = true;
    std::array<f32, 3> target{0.0f, 1.5f, 2.0f};
    f32 weight = 1.0f;
};

struct SetParams {
    std::string entity;
    std::optional<std::string> state;
    std::optional<f32> transition_sec;
    std::optional<std::string> transition_mode; ///< quintic | spring | crossfade
    std::optional<f32> speed;
    std::optional<f32> strafe_x;
    std::optional<f32> strafe_y;
    std::optional<f32> upper_weight;
    std::optional<f32> seek_time_s;
    std::optional<bool> seek_emit_notifies;
    std::optional<bool> root_motion_enabled;
    std::optional<TwoBoneSet> two_bone_ik;
    std::optional<AimSet> aim_ik;
    std::optional<bool> clear_notifies;
};

struct DetachParams {
    std::string entity;
};

struct StatusParams {
    std::string entity;
    u64 after_serial = 0;
};

struct NotifyItem {
    u64 serial = 0;
    std::string clip;
    std::string name;
    std::string category;
    std::string edge;
    f32 ratio = 0.0f;
    f32 clip_time_s = 0.0f;
    std::string bone;
    std::string payload;
};

struct IkItem {
    std::string name;
    bool enabled = false;
    bool reached = false;
    f32 error_m = 0.0f;
    f32 aim_angle_deg = 0.0f;
};

struct EntityStatus {
    std::string entity;
    bool attached = false;
    std::string active_state;
    f32 state_time_s = 0.0f;
    f32 state_ratio = 0.0f;
    bool inertializing = false;
    f32 inertialize_elapsed_s = 0.0f;
    f32 inertialize_duration_s = 0.0f;
    f32 max_joint_step_deg = 0.0f;
    f32 upper_layer_weight = 0.0f;
    u32 active_clips = 0;
    u64 notifies_total = 0;
    bool hit_window_active = false;
    f64 evaluate_us = 0.0;
    bool root_motion_enabled = false;
    std::array<f32, 3> root_motion_delta{};
    std::array<f32, 3> root_motion_accum{};
    f32 root_motion_yaw_deg = 0.0f;
    u64 library_bytes = 0;
    std::vector<IkItem> ik;
    std::vector<NotifyItem> notifies;
};

struct StatusResponse {
    u32 attached_count = 0;
    std::vector<EntityStatus> list;
};

#ifdef YR_RUNTIME_HAS_PHASE3
[[nodiscard]] std::string category_name(anim::NotifyCategory c) {
    switch (c) {
    case anim::NotifyCategory::Footstep: return "footstep";
    case anim::NotifyCategory::Vfx: return "vfx";
    case anim::NotifyCategory::HitWindow: return "hit_window";
    case anim::NotifyCategory::Audio: return "audio";
    case anim::NotifyCategory::Custom: return "custom";
    }
    return "custom";
}

[[nodiscard]] anim::TransitionMode parse_mode(std::string_view s) {
    if (s == "spring") return anim::TransitionMode::InertializeSpring;
    if (s == "crossfade") return anim::TransitionMode::Crossfade;
    return anim::TransitionMode::InertializeQuintic;
}
#endif

} // namespace anim_graph_json

void EngineRuntime::Impl::register_anim_graph_tools(ai_bridge::IMcpToolRegistry& registry) {
    const auto status_fn = [this](std::string_view params) -> Result<std::string> {
        anim_graph_json::StatusParams p;
        if (!params.empty() && params != "{}") {
            if (auto err = glz::read<anim_graph_json::kLenient>(p, params)) {
                return make_error(ErrorCode::ParseError, glz::format_error(err, params));
            }
        }
        anim_graph_json::StatusResponse resp;
#ifdef YR_RUNTIME_HAS_PHASE3
        if (characters && !characters->failed) {
            const flecs::world& w = world.raw();
            for (const auto& [id, inst] : characters->instances) {
                const std::string lbl = facial_label(w, id);
                if (!p.entity.empty() && lbl != p.entity) continue;
                anim_graph_json::EntityStatus es;
                es.entity = lbl;
                es.attached = inst.anim_graph != nullptr;
                if (inst.anim_graph) {
                    ++resp.attached_count;
                    const anim::AnimGraphStats& st = inst.anim_graph->stats();
                    es.active_state = st.active_state;
                    es.state_time_s = st.state_time_sec;
                    es.state_ratio = st.state_ratio;
                    es.inertializing = st.inertializing;
                    es.inertialize_elapsed_s = st.inertialize_elapsed_sec;
                    es.inertialize_duration_s = st.inertialize_duration_sec;
                    es.max_joint_step_deg = st.max_joint_step_deg;
                    es.upper_layer_weight = st.upper_layer_weight;
                    es.active_clips = st.active_clips;
                    es.notifies_total = st.notifies_fired_total;
                    es.hit_window_active = st.hit_window_active;
                    es.evaluate_us = st.evaluate_us;
                    es.root_motion_enabled = inst.anim_graph->root_motion_enabled();
                    es.root_motion_delta = {st.root_motion.translation.x, st.root_motion.translation.y,
                                            st.root_motion.translation.z};
                    es.root_motion_accum = {inst.root_motion_accum.x, inst.root_motion_accum.y,
                                            inst.root_motion_accum.z};
                    es.root_motion_yaw_deg = glm::degrees(inst.root_motion_yaw_rad);
                    es.library_bytes = inst.anim_graph->library().total_bytes();
                    for (const anim::IkSolveStatus& ik : st.ik_status) {
                        es.ik.push_back({ik.name, ik.enabled, ik.reached, ik.error_m, ik.aim_angle_deg});
                    }
                    for (const anim::AnimNotifyEvent& n : inst.anim_graph->notify_history()) {
                        if (n.serial <= p.after_serial) continue;
                        es.notifies.push_back({
                            .serial = n.serial,
                            .clip = n.clip,
                            .name = n.name,
                            .category = anim_graph_json::category_name(n.category),
                            .edge = n.edge == anim::NotifyEdge::Rising ? "rising" : "falling",
                            .ratio = n.ratio,
                            .clip_time_s = n.clip_time_sec,
                            .bone = n.bone,
                            .payload = n.payload,
                        });
                    }
                }
                resp.list.push_back(std::move(es));
            }
            std::ranges::sort(resp.list, {}, &anim_graph_json::EntityStatus::entity);
        }
#endif
        std::string out;
        if (glz::write_json(resp, out)) {
            return make_error(ErrorCode::ParseError, "Failed to serialize anim_graph.status.");
        }
        return out;
    };

    (void)registry.register_tool(
        {.name = "anim_graph.attach",
         .description = "Attach an ozz-animation v0.17 AnimGraph (blend spaces, inertialization, bone masks, "
                        "IK, root motion, iframe seek, edge notifies) to a SkinnedCharacter entity.",
         .input_schema_json =
             R"({"type":"object","properties":{"entity":{"type":"string"},"graph_json":{"type":"string"},)"
             R"("iframe_interval_sec":{"type":"number"},"extract_root_motion":{"type":"boolean"},)"
             R"("root_motion_enabled":{"type":"boolean"},"optimize":{"type":"boolean"}}})"},
        [this, status_fn](std::string_view params) -> Result<std::string> {
#ifndef YR_RUNTIME_HAS_PHASE3
            (void)params;
            return make_error(ErrorCode::NotSupported, "Phase 3 animation subsystem is disabled.");
#else
            anim_graph_json::AttachParams p;
            if (!params.empty() && params != "{}") {
                if (auto err = glz::read<anim_graph_json::kLenient>(p, params)) {
                    return make_error(ErrorCode::ParseError, glz::format_error(err, params));
                }
            }
            if (!characters || characters->failed) {
                return make_error(ErrorCode::InvalidArgument,
                                  "No active SkinnedCharacter runtime (render a frame first).");
            }
            const flecs::world& w = world.raw();
            u32 attached = 0;
            for (auto& [id, inst] : characters->instances) {
                if (!p.entity.empty() && facial_label(w, id) != p.entity) continue;
                const auto it = characters->assets.find(inst.key);
                if (it == characters->assets.end()) continue;
                CharacterRuntime::Asset& asset = it->second;

                anim::AnimGraphDesc desc;
                if (!p.graph_json.empty()) {
                    auto parsed = anim::parse_anim_graph_desc(p.graph_json);
                    if (!parsed) return std::unexpected(parsed.error());
                    desc = std::move(*parsed);
                } else {
                    desc = anim::make_default_humanoid_graph_desc(asset.asset->crig);
                }
                desc.root_motion_enabled = p.root_motion_enabled;

                anim::AnimBuildOptions opt;
                opt.optimize = p.optimize;
                opt.iframe_interval_sec = p.iframe_interval_sec;
                opt.extract_root_motion = p.extract_root_motion;
                opt.root_motion_joint = asset.asset->crig.desc().root;

                auto lib = anim::AnimLibrary::create(asset.asset->crig, asset.asset->rig.clips, desc.notifies, opt);
                if (!lib) return std::unexpected(lib.error());
                asset.anim_lib = *lib;

                auto graph = anim::AnimGraphInstance::create(*lib, desc, &asset.asset->crig);
                if (!graph) return std::unexpected(graph.error());
                inst.anim_graph = std::move(*graph);
                inst.root_motion_accum = Vec3(0.0f);
                inst.root_motion_yaw_rad = 0.0f;
                ++attached;
            }
            if (attached == 0u) {
                return make_error(ErrorCode::NotFound, "No SkinnedCharacter entity matched.", p.entity);
            }
            return status_fn(p.entity.empty() ? "{}" : ("{\"entity\":\"" + p.entity + "\"}"));
#endif
        });

    (void)registry.register_tool(
        {.name = "anim_graph.set",
         .description = "Drive parameters, state transitions (inertialization/crossfade), bone-mask layer weights, "
                        "two-bone/aim IK targets, root motion, or iframe seek on an attached AnimGraph.",
         .input_schema_json =
             R"({"type":"object","properties":{"entity":{"type":"string"},"state":{"type":"string"},)"
             R"("transition_sec":{"type":"number"},"transition_mode":{"type":"string"},)"
             R"("speed":{"type":"number"},"strafe_x":{"type":"number"},"strafe_y":{"type":"number"},)"
             R"("upper_weight":{"type":"number"},"seek_time_s":{"type":"number"},)"
             R"("seek_emit_notifies":{"type":"boolean"},"root_motion_enabled":{"type":"boolean"},)"
             R"("two_bone_ik":{"type":"object"},"aim_ik":{"type":"object"},"clear_notifies":{"type":"boolean"}}})"},
        [this, status_fn](std::string_view params) -> Result<std::string> {
#ifndef YR_RUNTIME_HAS_PHASE3
            (void)params;
            return make_error(ErrorCode::NotSupported, "Phase 3 animation subsystem is disabled.");
#else
            anim_graph_json::SetParams p;
            if (params.empty() || glz::read<anim_graph_json::kLenient>(p, params)) {
                return make_error(ErrorCode::ParseError, "Failed to parse anim_graph.set parameters.");
            }
            if (!characters || characters->failed) {
                return make_error(ErrorCode::InvalidArgument, "No active SkinnedCharacter runtime.");
            }
            const flecs::world& w = world.raw();
            u32 touched = 0;
            for (auto& [id, inst] : characters->instances) {
                if (!p.entity.empty() && facial_label(w, id) != p.entity) continue;
                if (!inst.anim_graph) continue;
                anim::AnimGraphInstance& g = *inst.anim_graph;
                if (p.speed) g.set_float("speed", *p.speed);
                if (p.strafe_x) g.set_float("strafe_x", *p.strafe_x);
                if (p.strafe_y) g.set_float("strafe_y", *p.strafe_y);
                if (p.upper_weight) g.set_float("upper_weight", *p.upper_weight);
                if (p.root_motion_enabled) g.set_root_motion_enabled(*p.root_motion_enabled);
                if (p.clear_notifies && *p.clear_notifies) g.clear_notify_history();
                if (p.two_bone_ik) {
                    const auto& ik = *p.two_bone_ik;
                    g.set_two_bone_ik(ik.name, ik.enabled, Vec3(ik.target[0], ik.target[1], ik.target[2]),
                                      Vec3(ik.pole[0], ik.pole[1], ik.pole[2]), ik.weight, ik.soften);
                }
                if (p.aim_ik) {
                    const auto& aim = *p.aim_ik;
                    g.set_aim_ik(aim.name, aim.enabled, Vec3(aim.target[0], aim.target[1], aim.target[2]), aim.weight);
                }
                if (p.state) {
                    const f32 dur = p.transition_sec ? *p.transition_sec : -1.0f;
                    const bool ov = p.transition_mode.has_value();
                    const anim::TransitionMode mode =
                        ov ? anim_graph_json::parse_mode(*p.transition_mode) : anim::TransitionMode::InertializeQuintic;
                    if (auto r = g.transition_to(*p.state, dur, mode, ov); !r) return std::unexpected(r.error());
                }
                if (p.seek_time_s) {
                    const bool emit = p.seek_emit_notifies.value_or(false);
                    if (auto r = g.seek(*p.seek_time_s, emit); !r) return std::unexpected(r.error());
                }
                ++touched;
            }
            if (touched == 0u) {
                return make_error(ErrorCode::NotFound, "No attached AnimGraph matched.", p.entity);
            }
            return status_fn(p.entity.empty() ? "{}" : ("{\"entity\":\"" + p.entity + "\"}"));
#endif
        });

    (void)registry.register_tool(
        {.name = "anim_graph.status",
         .description = "Inspect ozz v0.17 AnimGraph state, inertialization, IK solve status, root motion, and notifies.",
         .input_schema_json = R"({"type":"object","properties":{"entity":{"type":"string"},"after_serial":{"type":"integer"}}})"},
        status_fn);

    (void)registry.register_tool(
        {.name = "anim_graph.detach",
         .description = "Detach AnimGraph from a SkinnedCharacter entity and restore the default CharacterAnimator.",
         .input_schema_json = R"({"type":"object","properties":{"entity":{"type":"string"}}})"},
        [this, status_fn](std::string_view params) -> Result<std::string> {
#ifndef YR_RUNTIME_HAS_PHASE3
            (void)params;
            return make_error(ErrorCode::NotSupported, "Phase 3 animation subsystem is disabled.");
#else
            anim_graph_json::DetachParams p;
            if (!params.empty() && params != "{}") {
                if (auto err = glz::read<anim_graph_json::kLenient>(p, params)) {
                    return make_error(ErrorCode::ParseError, glz::format_error(err, params));
                }
            }
            if (characters && !characters->failed) {
                const flecs::world& w = world.raw();
                for (auto& [id, inst] : characters->instances) {
                    if (!p.entity.empty() && facial_label(w, id) != p.entity) continue;
                    inst.anim_graph.reset();
                }
            }
            return status_fn({});
#endif
        });
}

} // namespace yr::runtime
