// Item 202 (Phase D1-a): MCP `character.status` / `character.drive` of the character runtime.

#include "runtime_character_state.hpp"

#include "yunreal/facial/face_sculpt.hpp"

#ifdef YR_RUNTIME_HAS_PHASE3
#include "yunreal/animation/character_limits.hpp"
#endif

#include <glaze/glaze.hpp>

#include <algorithm>
#include <cmath>

namespace yr::runtime {

namespace character_json {

constexpr glz::opts kLenient{.error_on_unknown_keys = false};

struct SoftRegion {
    std::string name;
    u32 tets = 0;
    u32 nodes = 0;
    u32 free_nodes = 0;
    u32 embedded = 0;
    f64 step_ms = 0.0;
    f32 max_offset_m = 0.0f;
    f32 rms_rel_speed = 0.0f;
    f32 volume_ratio = 1.0f;
    f32 lbs_volume_ratio = 1.0f;
    f32 activation = 0.0f;
    u32 core_contacts = 0;
    u32 inverted_tets = 0;
    bool sleeping = false;
    u32 explosions = 0;
};

struct GarmentLayer { ///< Phase I-1b
    std::string name;
    u32 nodes = 0;
    u32 triangles = 0;
};

struct HairInfo { ///< Phase J-1
    std::string name;
    u32 strands = 0;
    u32 points = 0;           ///< control points of the whole groom
    u32 clumps = 0;
    f32 length_mean_m = 0.0f;
    f32 curl_turns_mean = 0.0f;
    f32 inside_body_pct = 0.0f;
    f32 build_ms = 0.0f;
    bool qa_passed = false;
};

struct FaceInfo { ///< Phase J-4, millimetres (heights in metres)
    facial::FaceMeasures before, after;
    u32 vertices = 0, added_vertices = 0;
    f64 build_ms = 0.0;
};

struct Character {
    std::string entity;
    std::string state;
    std::array<f32, 3> position{};
    u32 lod_interval = 1;
    bool skinned_this_frame = false;
    f32 clip_time = 0.0f;
    f32 rate = 1.0f;
    f32 stride_scale = 1.0f;
    f32 lean_deg = 0.0f;
    f32 pelvis_drop_m = 0.0f;
    f32 ik_error_m = 0.0f;
    bool soft_active = false;
    std::vector<SoftRegion> soft;
    std::vector<GarmentLayer> garments;
    f64 garment_ms = 0.0;     ///< solver step + display mesh of the last update
    u32 garment_resets = 0;   ///< restarts from the drape (first frame, teleport, long step)
    std::optional<HairInfo> hair;
    std::optional<FaceInfo> face;
    u32 corrective_units = 0;            ///< Phase J-2b: active pose corrective units (0 = off)
    f32 corrective_max_offset_m = 0.0f;
    f64 correctives_ms = 0.0;
    u32 limited_joints = 0;              ///< joints clamped by joint_limits in the last update
    std::array<f32, 2> arm_depth_m{};    ///< self_collision, left / right arm: penetration before the push,
    std::array<f32, 2> arm_residual_m{}; ///< left after it,
    std::array<f32, 2> arm_turn_deg{};   ///< and the shoulder turn
    f32 self_collision_ms = 0.0f;
};

struct Status {
    bool active = false;
    bool failed = false;
    std::string error;
    u32 characters = 0;
    u32 skipped = 0;          ///< characters / crowds skipped last frame (invalid input or load failure)
    std::string skip_error;   ///< reason of the most recent skip
    u32 skinned_this_frame = 0;
    u64 vertices_this_frame = 0;
    u32 vat_crowds = 0;
    u32 vat_instances = 0;
    f64 animate_ms = 0.0;     ///< CPU: path + animator + palette of every character, last frame
    f64 animate_ms_max = 0.0;
    f64 vat_bake_ms = 0.0;    ///< CPU: VAT bakes so far
    f64 load_ms = 0.0;        ///< CPU: character GLB loads so far (not in animate_ms)
    std::array<u32, 3> lod_triangles{}; ///< mesh LOD0..2 of the first loaded character
    std::string rt_mode = "refit";
    u32 hair_strands = 0;     ///< Phase J-1: strands drawn last frame (level of detail) of hair_strands_total
    u32 hair_strands_total = 0;
    u32 hair_points = 0;      ///< control points lit last frame
    u32 hair_triangles = 0;
    u32 skin_draws = 0;       ///< Phase J-3: skin and eye draws of the last frame
    u64 skin_gpu_bytes = 0;   ///< their bind data (without maps and transient targets)
    u64 hair_gpu_bytes = 0;   ///< groom buffers of the drawn characters
    f64 garment_ms = 0.0;     ///< Phase I-1b: CPU ms of every garment step + display mesh, last frame
    f64 correctives_ms = 0.0; ///< Phase J-2b: CPU ms of every pose corrective update, last frame
    f64 soft_ms = 0.0;        ///< Item 204: CPU ms of every soft tissue solver step, last frame
    u32 soft_dispatches = 0;  ///< GPU embedding dispatches of the last record
    u64 soft_vertices = 0;
    bool soft_bench = false;
    std::vector<Character> list;
};

struct DriveParams {
    std::string entity;
    std::optional<bool> enabled;
    std::optional<f32> speed_mps;
    std::optional<std::vector<std::array<f32, 3>>> path;
    std::optional<bool> loop;
    std::optional<std::string> lod;
    std::optional<std::string> ik_solver;
    std::optional<std::string> twist;
    std::optional<bool> foot_ik;
    std::optional<std::string> rt_mode; ///< refit | rebuild | off (all characters)
    std::optional<std::string> soft_tissue;
    std::optional<f32> soft_activation;
    std::optional<u32> soft_substeps;
    std::optional<std::string> garments;
    std::optional<std::string> hair;
    std::optional<std::string> skin;
    std::optional<std::string> face;
    std::optional<f32> pose_correctives;
    std::optional<bool> joint_limits;
    std::optional<bool> self_collision;
    std::optional<bool> soft_bench;     ///< all characters
};

[[nodiscard]] std::string label(const flecs::world& w, u64 id) {
    const flecs::entity e(w, id);
    if (!e.is_alive()) return {};
    const char* n = e.name().c_str();
    return (n != nullptr && n[0] != '\0') ? std::string(n) : "#" + std::to_string(id);
}

} // namespace character_json

Result<std::string> EngineRuntime::Impl::character_status_json(std::string_view) {
    character_json::Status st;
#ifdef YR_RUNTIME_HAS_PHASE3
    if (characters) {
        const CharacterRuntime& cr = *characters;
        const flecs::world& w = world.raw();
        st.active = true;
        st.failed = cr.failed;
        st.error = cr.error;
        st.animate_ms = cr.animate_ms;
        st.animate_ms_max = cr.animate_ms_max;
        st.vat_bake_ms = cr.vat_bake_ms;
        st.load_ms = cr.load_ms;
        st.skipped = cr.skipped;
        st.skip_error = cr.skip_error;
        if (!cr.assets.empty()) {
            const auto& l = cr.assets.begin()->second.lod;
            st.lod_triangles = {l[0][1] / 3u, l[1][1] / 3u, l[2][1] / 3u};
        }
        st.rt_mode = cr.rt_mode;
        const render::CharacterSkinStats ss = cr.skinning.stats();
        st.skinned_this_frame = ss.dispatches_last_record;
        st.vertices_this_frame = ss.vertices_last_record;
        st.garment_ms = cr.garment_ms;
        const render::HairStrandsStats hs = cr.hair.stats();
        st.hair_strands = hs.strands;
        st.hair_strands_total = hs.strands_total;
        st.hair_points = hs.points;
        st.hair_triangles = hs.triangles;
        st.hair_gpu_bytes = hs.gpu_bytes;
        const render::SkinShadingStats ks = cr.skin_shading.stats();
        st.skin_draws = cr.skin_draws.empty() ? 0u : ks.draws;
        st.skin_gpu_bytes = cr.skin_draws.empty() ? 0u : ks.gpu_bytes;
        st.soft_ms = cr.soft_ms;
        st.correctives_ms = cr.correctives_ms;
        st.soft_dispatches = ss.soft_dispatches_last_record;
        st.soft_vertices = ss.soft_vertices_last_record;
        st.soft_bench = cr.soft_bench;
        for (const auto& [id, inst] : cr.instances) {
            const animation::AnimatorStats& s = inst.anim->stats();
            const flecs::entity e(w, id);
            const ecs::Transform* tr = e.is_alive() ? e.try_get<ecs::Transform>() : nullptr;
            static constexpr const char* kStates[] = {"idle", "walk", "stop", "reach"};
            st.list.push_back({.entity = character_json::label(w, id),
                               .state = kStates[static_cast<u32>(s.state)],
                               .position = tr ? tr->position : std::array<f32, 3>{},
                               .lod_interval = inst.lod_interval,
                               .skinned_this_frame = inst.skinned,
                               .clip_time = s.clip_time,
                               .rate = s.rate,
                               .stride_scale = s.stride_scale,
                               .lean_deg = glm::degrees(s.lean_yaw),
                               .pelvis_drop_m = s.pelvis_drop_m,
                               .ik_error_m = s.ik_error_m,
                               .soft_active = inst.soft_active});
            if (inst.correctives) {
                st.list.back().corrective_units = inst.correctives->stats.active_units;
                st.list.back().corrective_max_offset_m = inst.correctives->stats.max_offset_m;
                st.list.back().correctives_ms = inst.correctives->update_ms;
            }
            st.list.back().limited_joints = s.limited_joints;
            st.list.back().arm_depth_m = s.self_collision.depth_m;
            st.list.back().arm_residual_m = s.self_collision.residual_m;
            st.list.back().arm_turn_deg = s.self_collision.turn_deg;
            st.list.back().self_collision_ms = s.self_collision_ms;
            if (inst.garments) {
                const auto& g = *inst.garments;
                for (usize k = 0; k < g.layers.size(); ++k) {
                    const auto& l = g.set->sewn.desc.layers[k];
                    st.list.back().garments.push_back({.name = l.name,
                                                       .nodes = static_cast<u32>(l.bind.size()),
                                                       .triangles = static_cast<u32>(g.set->sewn.display[k].indices.size() / 3)});
                }
                st.list.back().garment_ms = g.update_ms;
                st.list.back().garment_resets = g.resets;
            }
            if (inst.hair && inst.hair->set) {
                const animation::HairGroom& g = inst.hair->set->groom;
                st.list.back().hair = character_json::HairInfo{.name = g.name, .strands = g.qa.strands, .points = g.qa.points,
                                                               .clumps = g.qa.clumps, .length_mean_m = g.qa.length_mean_m,
                                                               .curl_turns_mean = g.qa.curl_turns_mean,
                                                               .inside_body_pct = g.qa.inside_body_pct,
                                                               .build_ms = g.qa.build_ms, .qa_passed = g.qa.passed};
            }
            const auto asset_it = std::ranges::find_if(cr.assets, [&](const auto& kv) { return kv.second.asset->path == inst.key; });
            if (asset_it != cr.assets.end() && !asset_it->second.face_parents.empty()) {
                const CharacterRuntime::Asset& fa = asset_it->second;
                st.list.back().face = character_json::FaceInfo{.before = fa.face_before, .after = fa.face_after,
                                                               .vertices = static_cast<u32>(fa.asset->rig.meshes.front().positions.size()),
                                                               .added_vertices = static_cast<u32>(fa.face_parents.size()), .build_ms = fa.sculpt_ms};
            }
            for (usize r = 0; r < inst.soft_regions.size() && asset_it != cr.assets.end(); ++r) {
                const animation::SoftTissueMesh& m = asset_it->second.soft[inst.soft_regions[r]];
                const animation::SoftTissueStepStats& q = inst.soft_stats[r];
                st.list.back().soft.push_back({.name = m.name,
                                               .tets = static_cast<u32>(m.tets.size()),
                                               .nodes = static_cast<u32>(m.rest.size()),
                                               .free_nodes = m.free_nodes,
                                               .embedded = static_cast<u32>(m.embed_vertex.size()),
                                               .step_ms = inst.soft_step_ms[r],
                                               .max_offset_m = q.max_offset_m,
                                               .rms_rel_speed = q.rms_rel_speed,
                                               .volume_ratio = q.volume_ratio,
                                               .lbs_volume_ratio = q.skinned_volume_ratio,
                                               .activation = q.activation,
                                               .core_contacts = q.core_contacts,
                                               .inverted_tets = q.inverted_tets,
                                               .sleeping = q.sleeping,
                                               .explosions = inst.soft_explosions[r]});
            }
        }
        std::ranges::sort(st.list, {}, &character_json::Character::entity);
        st.characters = static_cast<u32>(cr.instances.size());
        st.vat_crowds = static_cast<u32>(cr.crowds.size());
        for (const auto& [id, c] : cr.crowds) st.vat_instances += static_cast<u32>(c.local.size());
    }
#endif
    std::string out;
    if (glz::write_json(st, out)) return make_error(ErrorCode::ParseError, "Failed to serialize character.status.");
    return out;
}

Result<std::string> EngineRuntime::Impl::character_drive_json(std::string_view params) {
    character_json::DriveParams p;
    if (params.empty() || glz::read<character_json::kLenient>(p, params)) {
        return make_error(ErrorCode::ParseError, "Failed to parse character.drive parameters.");
    }
    // Item 207: reject before touching any entity (a failed request changes nothing).
    if (p.speed_mps && !std::isfinite(*p.speed_mps)) {
        return make_error(ErrorCode::InvalidArgument, "speed_mps must be finite.");
    }
    if (p.pose_correctives && !std::isfinite(*p.pose_correctives)) {
        return make_error(ErrorCode::InvalidArgument, "pose_correctives must be finite.");
    }
#ifdef YR_RUNTIME_HAS_PHASE3
    if (p.path) {
        if (auto r = animation::validate_character_path(*p.path); !r) return std::unexpected(r.error());
    }
#endif
    if (p.rt_mode) {
        if (*p.rt_mode != "refit" && *p.rt_mode != "rebuild" && *p.rt_mode != "off") {
            return make_error(ErrorCode::InvalidArgument, "rt_mode must be refit | rebuild | off.");
        }
#ifdef YR_RUNTIME_HAS_PHASE3
        if (characters) characters->rt_mode = *p.rt_mode;
#endif
    }
    if (p.soft_bench) {
#ifdef YR_RUNTIME_HAS_PHASE3
        if (characters) characters->soft_bench = *p.soft_bench;
#endif
    }
    u32 changed = 0;
    world.raw().each([&](flecs::entity e, ecs::SkinnedCharacter& c) {
        if (!p.entity.empty() && character_json::label(world.raw(), e.id()) != p.entity) return;
        if (p.enabled) c.enabled = *p.enabled;
        if (p.speed_mps) c.speed_mps = std::clamp(*p.speed_mps, 0.0f, 3.0f);
        if (p.path) {
            c.path = *p.path;
            c.waypoint = 0;
        }
        if (p.loop) c.loop = *p.loop;
        if (p.lod) c.lod = *p.lod;
        if (p.ik_solver) c.ik_solver = *p.ik_solver;
        if (p.twist) c.twist = *p.twist;
        if (p.foot_ik) c.foot_ik = *p.foot_ik;
        if (p.soft_tissue) c.soft_tissue = *p.soft_tissue;
        if (p.garments) c.garments = *p.garments;
        if (p.hair) c.hair = *p.hair;
        if (p.skin) c.skin = *p.skin;
        if (p.face) c.face = *p.face;
        if (p.pose_correctives) c.pose_correctives = std::clamp(*p.pose_correctives, 0.0f, 1.0f);
        if (p.joint_limits) c.joint_limits = *p.joint_limits;
        if (p.self_collision) c.self_collision = *p.self_collision;
        if (p.soft_activation) c.soft_activation = std::clamp(*p.soft_activation, 0.0f, 1.0f);
        if (p.soft_substeps) c.soft_substeps = std::clamp(*p.soft_substeps, 1u, 16u);
        ++changed;
    });
    if (!p.entity.empty() && changed == 0) return make_error(ErrorCode::NotFound, "No SkinnedCharacter entity.", p.entity);
    return character_status_json({});
}

void EngineRuntime::Impl::bind_character_hooks(ai_bridge::McpEngineHooks& hooks) {
    hooks.character_status = [this](std::string_view params) { return character_status_json(params); };
    hooks.character_drive = [this](std::string_view params) { return character_drive_json(params); };
}

} // namespace yr::runtime
