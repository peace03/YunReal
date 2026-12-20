// Structured "warnings" of the MCP tools: what renders with a fallback right now.
#include "runtime_internal.hpp"

#include "yunreal/ecs/components.hpp"

#include <algorithm>
#include <array>
#include <map>
#include <system_error>

namespace yr::runtime {

namespace {

constexpr usize kMaxWarnings = 64;
constexpr usize kMaxEntitiesPerWarning = 16;

[[nodiscard]] bool is_procedural(const std::string& mesh) {
    return mesh.empty() || mesh == "procedural://cube" || mesh == "procedural://uv_sphere" ||
           mesh == "procedural://cylinder";
}

} // namespace

std::vector<ai_bridge::AssetWarning> EngineRuntime::Impl::collect_asset_warnings(
    std::string_view entity_id, const std::filesystem::path& material) {
    const u64 only = entity_id.empty() ? 0 : detail::find_scene_entity<ecs::MeshRenderer>(world, entity_id);
    if (!entity_id.empty() && only == 0) {
        return {};
    }
    // Material / mesh string -> the entities using it (std::map: stable output order).
    std::map<std::string, std::vector<std::string>> materials;
    std::map<std::string, std::vector<std::string>> meshes;
    world.raw().each([&](flecs::entity e, const ecs::MeshRenderer& mr) {
        if (only != 0 && e.id() != only) {
            return;
        }
        const auto note = [&](std::vector<std::string>& users) {
            if (users.size() < kMaxEntitiesPerWarning) users.emplace_back(e.name().c_str());
        };
        if (!mr.material.empty()) note(materials[mr.material]);
        if (!is_procedural(mr.mesh)) note(meshes[mr.mesh]);
    });
    if (!material.empty()) { // one file: only the material strings naming it; no mesh warnings
        meshes.clear();
        std::erase_if(materials, [&](const auto& entry) {
            std::error_code ec;
            const auto resolved = detail::resolve_scene_asset_path(active_scene_dir, entry.first);
            return resolved.empty() || !std::filesystem::equivalent(resolved, material, ec) || ec;
        });
        std::error_code ec;
        if (materials.empty()) { // not used by any entity yet: check the file itself
            const auto utf8 = material.lexically_relative(std::filesystem::weakly_canonical(active_scene_dir, ec));
            materials[detail::path_to_utf8(utf8.empty() ? material : utf8)] = {};
        }
    }

    const auto load_failed = [this](const std::filesystem::path& path, bool srgb) {
        return std::ranges::any_of(std::array{false, true}, [&](bool cutout) {
            const auto it = texture_cache.find(detail::texture_cache_key(path, srgb, cutout));
            return it != texture_cache.end() && !it->second.is_valid();
        });
    };

    std::vector<ai_bridge::AssetWarning> out;
    detail::advance_material_cache_frame(); // no frame may have run since an edit
    for (const auto& [name, users] : materials) {
        for (auto& warning : detail::material_warnings(active_scene_dir, name, load_failed)) {
            warning.entities = users;
            out.push_back(std::move(warning));
        }
    }
    for (const auto& [key, users] : meshes) {
        const auto cached = mesh_cache.find(key);
        const bool failed = cached != mesh_cache.end()
                                ? cached->second.fallback
                                : detail::resolve_scene_asset_path(active_scene_dir, key).empty();
        if (failed) {
            out.push_back({.code = "mesh_load_failed",
                           .message = "mesh failed to load, a placeholder sphere is drawn: " + key,
                           .material = {}, .slot = {}, .path = key, .entities = users});
        }
    }
    // Textures that failed outside a .yun.mat.json (glTF materials, decals): scene-wide only.
    if (entity_id.empty() && material.empty()) {
        std::vector<std::string> failed;
        for (const auto& [key, texture] : texture_cache) {
            if (!texture.is_valid()) failed.push_back(key.substr(0, key.rfind('|')));
        }
        std::ranges::sort(failed);
        for (const std::string& path : failed) {
            const auto name = detail::path_to_utf8(detail::path_from_utf8(path).filename());
            const bool reported = std::ranges::any_of(out, [&](const ai_bridge::AssetWarning& w) {
                return w.code == "texture_load_failed" &&
                       detail::path_to_utf8(detail::path_from_utf8(w.path).filename()) == name;
            });
            if (!reported) {
                out.push_back({.code = "texture_load_failed", .message = "texture failed to load: " + name,
                               .material = {}, .slot = {}, .path = name, .entities = {}});
            }
        }
    }
    if (out.size() > kMaxWarnings) {
        out.resize(kMaxWarnings);
    }
    return out;
}

} // namespace yr::runtime
