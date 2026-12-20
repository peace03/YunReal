// Item 202 (Phase D1-a): MCP `character.status` / `character.drive` of the character runtime.

#include "runtime_character_state.hpp"

#ifdef YR_RUNTIME_HAS_PHASE3
#include "yunreal/animation/character_limits.hpp"
#endif

#include <glaze/glaze.hpp>

#include <algorithm>
#include <cmath>

namespace yr::runtime {

namespace character_json {

constexpr glz::opts kLenient{.error_on_unknown_keys = false};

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
                               .ik_error_m = s.ik_error_m});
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
