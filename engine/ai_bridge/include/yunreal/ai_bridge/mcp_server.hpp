#pragma once

#include "yunreal/ai_bridge/frame_report.hpp"
#include "yunreal/core/result.hpp"
#include "yunreal/ecs/world.hpp"

#include <filesystem>
#include <functional>
#include <iosfwd>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace yr::ai_bridge {

struct McpToolInfo {
    std::string name;
    std::string description;
    std::string input_schema_json;
};

using McpToolHandler = std::function<Result<std::string>(std::string_view params_json)>;

/// Optional engine runtime callbacks hooked into MCP default tools.
struct McpEngineHooks {
    std::function<Result<std::vector<std::string>>(const AovCaptureRequest&)> capture_aov;
    std::function<Result<FrameReport>(u32 frames)> profile_frame;
    std::function<Result<std::string>(std::string_view shader_path)> recompile_shader;

    // Phase 4 runtime & live-editor synchronization hooks.
    std::function<Result<std::string>(std::string_view scene_path)> load_scene;
    std::function<Result<std::string>(std::string_view patch_json)> patch_live_scene;
    std::function<Result<ImageDiffResult>(std::string_view candidate_path,
                                          std::string_view golden_path,
                                          f64 ssim_threshold,
                                          std::optional<f64> flip_threshold)>
        compare_golden;
    std::function<Result<std::string>(std::string_view module_path)> reload_script;
    std::function<Result<std::string>(u32 steps, f32 fixed_dt, u64 seed)> step_simulation;
    // Optional workflow hooks (params JSON in, result JSON out); tools return UnsupportedFeature when unbound.
    std::function<Result<std::string>(std::string_view params_json)> place_grounded;
    std::function<Result<std::string>(std::string_view params_json)> scatter_grounded;
    std::function<Result<std::string>(std::string_view params_json)> checkpoint_scene;
    std::function<Result<std::string>(std::string_view params_json)> rollback_scene;
    std::function<Result<std::string>(std::string_view params_json)> run_playtest;
    std::function<void(std::string_view event_name, std::string_view payload_json)> on_live_sync;
    /// scene.save writer (falls back to ecs::save_scene_file of the registry's world).
    std::function<Result<void>(std::string_view scene_path)> save_scene;
    /// Loads `scene_path` only when it is not already the active scene (render.capture_review_pack).
    std::function<Result<void>(std::string_view scene_path)> ensure_scene;
    /// Folder of the loaded scene: a scene.save base when no allowed_path_roots are set.
    std::function<std::filesystem::path()> active_scene_dir;
    /// Live entities as text, compared around a review pack (default: serialize the world).
    std::function<Result<std::string>()> snapshot_entities;

    /// When non-empty, path arguments of the default tools must stay inside one of these roots.
    std::vector<std::filesystem::path> allowed_path_roots{};
};

/// Registry for YunReal MCP / JSON-RPC 2.0 tools (CLI & live editor bridge).
class IMcpToolRegistry {
public:
    virtual ~IMcpToolRegistry() = default;

    virtual void register_tool(McpToolInfo info, McpToolHandler handler) = 0;
    [[nodiscard]] virtual std::vector<McpToolInfo> list_tools() const = 0;
    [[nodiscard]] virtual Result<std::string> invoke(std::string_view tool_name,
                                                     std::string_view params_json) = 0;
};

/// Creates a standard MCP tool registry instance.
[[nodiscard]] std::unique_ptr<IMcpToolRegistry> create_mcp_registry();

/// Registers YunReal's 16 canonical MCP tools against a live ECS world + optional runtime hooks.
void register_default_tools(IMcpToolRegistry& registry,
                            ecs::World& world,
                            McpEngineHooks hooks = {});

/// Processes a single JSON-RPC 2.0 request line and returns serialized JSON-RPC 2.0 response.
[[nodiscard]] std::string handle_json_rpc_message(IMcpToolRegistry& registry,
                                                  std::string_view json_line);

/// Runs line-delimited JSON-RPC 2.0 MCP server loop until EOF.
void run_mcp_stdio_loop(IMcpToolRegistry& registry, std::istream& in, std::ostream& out);

/// Serializes any Glaze-reflectable AI Bridge report to JSON and JSON Schema.
[[nodiscard]] Result<std::string> frame_report_to_json(const FrameReport& report);
[[nodiscard]] Result<std::string> frame_report_schema_json();

} // namespace yr::ai_bridge
