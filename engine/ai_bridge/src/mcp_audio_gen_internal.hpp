#pragma once

// Items 215 / 219: shared pieces of the audio generation MCP tools (YR_ENABLE_AUDIO_GEN only).

#include "mcp_asset_internal.hpp"

#include "yunreal/audio_gen/generate.hpp"

#include <functional>
#include <string>

namespace yr::ai_bridge {

namespace audio_gen_detail {

using namespace asset_tools_detail;
namespace ag = yr::audio_gen;

[[nodiscard]] inline Result<std::string> write_output(const McpEngineHooks& hooks, const fs::path& scene_dir, const std::string& out,
                                               const audio::PcmSnapshot& pcm) {
    if (out.empty()) return std::string{};
    auto path = checked_path(hooks, scene_dir, out, {".wav"}, "output_path");
    if (!path) return std::unexpected(path.error());
    std::error_code ec;
    fs::create_directories(path->parent_path(), ec);
    if (auto w = ag::write_wav(*path, pcm, false); !w) return std::unexpected(w.error());
    return tool_paths::to_utf8(*path);
}

} // namespace audio_gen_detail

/// Item 219: audio.modal_impact and audio.modal_fit (mcp_audio_gen_v2_tools.cpp).
void register_audio_gen_v2_tools(IMcpToolRegistry& registry, const McpEngineHooks& hooks,
                                 std::function<std::filesystem::path()> scene_dir);

/// Phase G3-b: audio.generate_vocal (mcp_audio_vocal_tool.cpp).
void register_audio_vocal_tool(IMcpToolRegistry& registry, const McpEngineHooks& hooks,
                               std::function<std::filesystem::path()> scene_dir);

} // namespace yr::ai_bridge
