#pragma once

// Path policy shared by the MCP tools that touch the disk (scene.save, asset.*, material.*).

#include "yunreal/ai_bridge/mcp_server.hpp"
#include "yunreal/core/result.hpp"
#include "yunreal/core/vfs.hpp"

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <functional>
#include <initializer_list>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

namespace yr::ai_bridge::tool_paths {

[[nodiscard]] inline std::filesystem::path from_utf8(std::string_view utf8) {
    return std::filesystem::path(
        std::u8string_view(reinterpret_cast<const char8_t*>(utf8.data()), utf8.size()));
}

[[nodiscard]] inline std::string to_utf8(const std::filesystem::path& path) {
    const std::u8string u8 = path.generic_u8string();
    return std::string(reinterpret_cast<const char*>(u8.data()), u8.size());
}

/// Case-insensitive file name suffix check ("a.YUN.MAT.JSON" ends with ".yun.mat.json").
[[nodiscard]] inline bool has_suffix(const std::filesystem::path& path,
                                     std::initializer_list<std::string_view> suffixes) {
    std::string name = to_utf8(path.filename());
    std::ranges::transform(name, name.begin(), [](char c) {
        return static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    });
    return std::ranges::any_of(suffixes, [&](std::string_view s) {
        return name.size() > s.size() && name.ends_with(s);
    });
}

/// Always confines: to hooks.allowed_path_roots, or without any to the host's writable roots, the
/// working directory and the loaded scene's folder. Links and junctions are resolved first and the
/// returned path is the one to use. `relative_base` empty = the first of those fallback roots.
[[nodiscard]] inline Result<std::filesystem::path> confine(
    const McpEngineHooks& hooks,
    const std::filesystem::path& candidate,
    const std::filesystem::path& scene_dir,
    std::filesystem::path relative_base = {}) {
    std::vector<std::filesystem::path> roots = hooks.allowed_path_roots;
    if (roots.empty()) {
        std::error_code ec;
        roots = hooks.writable_roots;
        roots.push_back(std::filesystem::current_path(ec));
        roots.push_back(scene_dir);
        if (relative_base.empty()) {
            relative_base = roots.front();
        }
    }
    return validate_path_within_roots(candidate, roots, relative_base);
}

} // namespace yr::ai_bridge::tool_paths

namespace yr::ai_bridge {

/// asset.import, asset.apply and material.write (mcp_asset_tools.cpp). Relative paths in these
/// tools are relative to `scene_dir()`, exactly as scene and material files reference assets.
void register_asset_tools(IMcpToolRegistry& registry,
                          const McpEngineHooks& hooks,
                          std::function<std::filesystem::path()> scene_dir);

/// asset.search_polyhaven and asset.fetch_polyhaven (mcp_polyhaven_tools.cpp, Phase H-a).
void register_polyhaven_tools(IMcpToolRegistry& registry,
                              const McpEngineHooks& hooks,
                              ecs::World& world,
                              std::function<std::filesystem::path()> scene_dir);

/// mesh.generate and mesh.lint (mcp_mesh_tools.cpp), with the same path rules.
void register_mesh_tools(IMcpToolRegistry& registry,
                         const McpEngineHooks& hooks,
                         std::function<std::filesystem::path()> scene_dir);

/// Item 211: mesh.optimize and noise.generate (mcp_e1_tools.cpp), with the same path rules.
void register_e1_tools(IMcpToolRegistry& registry,
                       const McpEngineHooks& hooks,
                       std::function<std::filesystem::path()> scene_dir);

/// Item 214: material.graph_bake and vfx.effekseer_status (mcp_e4_tools.cpp), same path rules.
void register_e4_tools(IMcpToolRegistry& registry,
                       const McpEngineHooks& hooks,
                       std::function<std::filesystem::path()> scene_dir);

/// terrain.generate (mcp_terrain_tools.cpp), with the same path rules.
void register_terrain_tools(IMcpToolRegistry& registry,
                            const McpEngineHooks& hooks,
                            std::function<std::filesystem::path()> scene_dir);

/// anim.import, anim.edit and anim.qa (mcp_anim_tools.cpp), with the same path rules.
void register_anim_tools(IMcpToolRegistry& registry,
                         const McpEngineHooks& hooks,
                         std::function<std::filesystem::path()> scene_dir);

/// rig.qa, rig.weight_edit and rig.auto (mcp_rig_tools.cpp, mcp_rig_auto_tool.cpp), same path rules.
void register_rig_tools(IMcpToolRegistry& registry,
                        const McpEngineHooks& hooks,
                        std::function<std::filesystem::path()> scene_dir);

/// look.list_presets and scene.apply_look_preset (mcp_look_tools.cpp).
void register_look_tools(IMcpToolRegistry& registry,
                         const McpEngineHooks& hooks,
                         ecs::World& world,
                         std::function<std::filesystem::path()> scene_dir);

/// audio.list_procedural_presets / audio.add_procedural_sound / audio.configure_listener /
/// audio.preview_procedural (mcp_audio_tools.cpp, item 175).
void register_audio_tools(IMcpToolRegistry& registry,
                          const McpEngineHooks& hooks,
                          ecs::World& world,
                          std::function<std::filesystem::path()> scene_dir);

/// Item 215: audio.gen_status / audio.tts / audio.generate_sfx / audio.verify_wav
/// (mcp_audio_gen_tools.cpp, only with YR_ENABLE_AUDIO_GEN). Item 219 adds audio.modal_impact /
/// audio.modal_fit (mcp_audio_gen_v2_tools.cpp) and generate_sfx version 2.
void register_audio_gen_tools(IMcpToolRegistry& registry,
                              const McpEngineHooks& hooks,
                              std::function<std::filesystem::path()> scene_dir);

/// camera.frame_qa (mcp_frame_qa_tool.cpp).
void register_frame_qa_tool(IMcpToolRegistry& registry, const McpEngineHooks& hooks, ecs::World& world);

/// tools.index / tools.domain / tools.describe / tools.template (mcp_meta_tools.cpp). Looks the
/// registry up on every call, so tools registered later are included.
void register_meta_tools(IMcpToolRegistry& registry);

/// batch.run (mcp_batch_tool.cpp): conditional DAG of the registry's other tools.
void register_batch_tool(IMcpToolRegistry& registry);

} // namespace yr::ai_bridge
