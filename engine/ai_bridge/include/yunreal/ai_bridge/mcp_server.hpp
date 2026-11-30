#pragma once

#include "yunreal/ai_bridge/frame_report.hpp"
#include "yunreal/core/result.hpp"

#include <functional>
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

/// Registry for YunReal MCP / JSON-RPC 2.0 tools (CLI & live editor bridge).
class IMcpToolRegistry {
public:
    virtual ~IMcpToolRegistry() = default;

    virtual void register_tool(McpToolInfo info, McpToolHandler handler) = 0;
    [[nodiscard]] virtual std::vector<McpToolInfo> list_tools() const = 0;
    [[nodiscard]] virtual Result<std::string> invoke(std::string_view tool_name,
                                                     std::string_view params_json) = 0;
};

/// Serializes any Glaze-reflectable AI Bridge report to JSON and JSON Schema.
[[nodiscard]] Result<std::string> frame_report_to_json(const FrameReport& report);
[[nodiscard]] Result<std::string> frame_report_schema_json();

} // namespace yr::ai_bridge
