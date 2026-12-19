// ECR-G09 deferred decals: every visible ecs::Decal (with a Transform) becomes a PbrDecalData box
// for the PBR "decals" pass. Textures resolve against the scene and share the material texture
// cache (uploaded once, mip-mapped).
#include "runtime_internal.hpp"

#include "yunreal/ecs/components.hpp"
#include "yunreal/ecs/transform_math.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <string_view>
#include <glm/gtc/type_ptr.hpp>
#include <vector>

namespace yr::runtime {

namespace {

u32 decal_kind_id(std::string_view kind) noexcept {
    if (kind == "crack") return 1u;
    if (kind == "water_stain") return 2u;
    if (kind == "moss") return 3u;
    if (kind == "grime") return 4u;
    return 0u; // "" / "texture" (unknown kinds are reported by scene validation)
}

} // namespace

void EngineRuntime::Impl::update_decal_render() {
    if (!pbr_initialized) {
        return;
    }
    std::vector<render::PbrDecalData> decals;
    world.raw().each([&](flecs::entity e, const ecs::Transform& tr, const ecs::Decal& decal) {
        if (!decal.visible) {
            return;
        }
        render::PbrDecalData d{
            .color = decal.color,
            .albedo_strength = decal.albedo_strength,
            .normal_strength = decal.normal_strength,
            .roughness = decal.roughness,
            .roughness_strength = decal.roughness_strength,
            .angle_fade_deg = decal.angle_fade_deg,
            .fade_distance_m = decal.fade_distance_m,
            .sort_order = decal.sort_order,
            .kind = decal_kind_id(decal.kind),
            .pattern_scale_m = decal.pattern_scale_m,
            .seed = decal.seed,
            .uv_rect = decal.uv_rect,
            .stain_color = decal.stain_color,
            .stain_mix = decal.stain_mix,
        };
        const Mat4 m = ecs::world_matrix(e, tr);
        std::memcpy(d.model.data(), glm::value_ptr(m), sizeof(d.model));
        auto texture = [&](const std::string& rel, bool srgb) {
            // Path resolution hits the filesystem: once per scene; the handle lookup stays per frame
            // so a texture the streamer evicted is simply uploaded again.
            auto [it, inserted] = decal_texture_paths.try_emplace(rel);
            if (inserted) {
                it->second = detail::resolve_scene_asset_path(active_scene_dir, rel);
            }
            return it->second.empty() ? rhi::TextureHandle{} : get_or_upload_texture(it->second, srgb);
        };
        if (!decal.albedo.empty()) {
            d.albedo_tex = texture(decal.albedo, true);
        }
        if (!decal.normal.empty()) {
            d.normal_tex = texture(decal.normal, false);
        }
        decals.push_back(d);
    });
    pbr_pipeline.set_decals(std::move(decals));
}

void EngineRuntime::Impl::update_light_shaft_render(const render::PbrLightData& lights) {
    if (!pbr_initialized) {
        return;
    }
    // In-scattering per meter of beam in the deferred pass's sun units (30000 lux = 1, as
    // sun_radiance_shadows), times a dusty-air scattering coefficient (intensity 1 ~ hazy forest air).
    constexpr f32 kScatterPerMeter = 0.06f;
    const f32 sun_scale = (std::max)(lights.sun.intensity_lux, 0.0f) / 30000.0f;
    const f32 base = sun_scale * kScatterPerMeter;
    Vec3 travel(lights.sun_direction[0], lights.sun_direction[1], lights.sun_direction[2]);
    const f32 travel_len = glm::length(travel);
    travel = travel_len > 1e-6f ? travel / travel_len : Vec3(0.0f, -1.0f, 0.0f);
    std::vector<render::PbrLightShaftData> shafts;
    world.raw().each([&](flecs::entity e, const ecs::Transform& tr, const ecs::LightShaft& ls) {
        if (!ls.visible || !(ls.intensity > 0.0f) || !(base > 0.0f)) {
            return;
        }
        Mat4 m = ecs::world_matrix(e, tr);
        if (ls.align_to_sun) {
            // Keep position and per-axis scale; local -Y follows the sun's travel direction.
            const Vec3 scale(glm::length(Vec3(m[0])), glm::length(Vec3(m[1])), glm::length(Vec3(m[2])));
            const Vec3 y_axis = -travel;
            const Vec3 ref = std::abs(y_axis.y) < 0.95f ? Vec3(0.0f, 1.0f, 0.0f) : Vec3(1.0f, 0.0f, 0.0f);
            const Vec3 x_axis = glm::normalize(glm::cross(ref, y_axis));
            const Vec3 z_axis = glm::cross(x_axis, y_axis);
            const Vec4 pos = m[3];
            m = Mat4(Vec4(x_axis * scale.x, 0.0f), Vec4(y_axis * scale.y, 0.0f), Vec4(z_axis * scale.z, 0.0f), pos);
        }
        render::PbrLightShaftData d{
            .radiance = {base * ls.intensity * ls.color[0] * lights.sun.color[0],
                         base * ls.intensity * ls.color[1] * lights.sun.color[1],
                         base * ls.intensity * ls.color[2] * lights.sun.color[2]},
            .phase_g = ls.phase_g,
            .softness = ls.softness,
            .noise = ls.noise_strength,
            .near_fade_m = ls.near_fade_m,
            .seed = ls.seed,
        };
        std::memcpy(d.model.data(), glm::value_ptr(m), sizeof(d.model));
        shafts.push_back(d);
    });
    pbr_pipeline.set_light_shafts(std::move(shafts), sim_time_seconds);
}

} // namespace yr::runtime
