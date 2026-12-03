// ECR-G09 deferred decals: every visible ecs::Decal (with a Transform) becomes a PbrDecalData box
// for the PBR "decals" pass. Textures resolve against the scene and share the material texture
// cache (uploaded once, mip-mapped).
#include "runtime_internal.hpp"

#include "yunreal/ecs/components.hpp"
#include "yunreal/ecs/transform_math.hpp"

#include <cstring>
#include <glm/gtc/type_ptr.hpp>
#include <vector>

namespace yr::runtime {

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

} // namespace yr::runtime
