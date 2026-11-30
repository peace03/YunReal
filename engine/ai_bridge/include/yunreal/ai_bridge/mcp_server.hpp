#pragma once

#include "yunreal/ai_bridge/frame_report.hpp"
#include "yunreal/core/result.hpp"
#include "yunreal/ecs/world.hpp"

#include <functional>
#include <iosfwd>
#include <memory>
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

/// Registers YunReal's canonical Phase 1 MCP tools against a live ECS world + optional render hooks.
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
