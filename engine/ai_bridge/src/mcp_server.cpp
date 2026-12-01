#include "yunreal/ai_bridge/mcp_server.hpp"

#include <algorithm>
#include <exception>
#include <glaze/glaze.hpp>
#include <glaze/json/schema.hpp>
#include <iostream>
#include <string>
#include <string_view>
#include <vector>

namespace yr::ai_bridge {

namespace detail {

constexpr std::string_view kMissingIdSentinel = "__YR_MISSING_ID__";

[[nodiscard]] std::string json_escape(std::string_view value) {
    std::string encoded;
    if (glz::write_json(value, encoded)) {
        return "\"\"";
    }
    return encoded;
}

[[nodiscard]] std::string make_rpc_error(std::string_view id_json,
                                         int code,
                                         std::string_view message) {
    return std::string(R"({"jsonrpc":"2.0","id":)") + std::string(id_json) +
           R"(,"error":{"code":)" + std::to_string(code) +
           R"(,"message":)" + json_escape(message) + "}}";
}

[[nodiscard]] bool is_valid_rpc_id(std::string_view id_json) noexcept {
    if (id_json.empty()) {
        return false;
    }
    if (id_json == "null") {
        return true;
    }
    const char first = id_json.front();
    if (first == '{' || first == '[' || id_json == "true" || id_json == "false") {
        return false;
    }
    return true;
}

struct ToolContentItem {
    std::string type = "text";
    std::string text;
};

struct ToolCallResult {
    std::vector<ToolContentItem> content;
    bool isError = false;
};

struct JsonRpcRequest {
    std::string jsonrpc;
    glz::raw_json id{std::string(kMissingIdSentinel)};
    std::string method;
    glz::raw_json params;
};

struct ToolCallParams {
    std::string name;
    glz::raw_json arguments;
};

class McpToolRegistry final : public IMcpToolRegistry {
public:
    void register_tool(McpToolInfo info, McpToolHandler handler) override {
        const std::string name = info.name;
        for (size_t i = 0; i < tools_.size(); ++i) {
            if (tools_[i].name == name) {
                tools_[i] = std::move(info);
                handlers_[i] = std::move(handler);
                return;
            }
        }
        tools_.push_back(std::move(info));
        handlers_.push_back(std::move(handler));
    }

    [[nodiscard]] std::vector<McpToolInfo> list_tools() const override {
        return tools_;
    }

    [[nodiscard]] Result<std::string> invoke(std::string_view tool_name,
                                             std::string_view params_json) override {
        for (size_t i = 0; i < tools_.size(); ++i) {
            if (tools_[i].name == tool_name) {
                try {
                    return handlers_[i](params_json);
                } catch (const std::exception& e) {
                    return make_error(ErrorCode::Unknown,
                                      "Tool handler threw exception: " + std::string(tool_name),
                                      e.what());
                } catch (...) {
                    return make_error(ErrorCode::Unknown,
                                      "Tool handler threw unknown exception: " +
                                          std::string(tool_name));
                }
            }
        }
        return make_error(ErrorCode::NotFound,
                          "Tool not found: " + std::string(tool_name));
    }

private:
    std::vector<McpToolInfo> tools_;
    std::vector<McpToolHandler> handlers_;
};

} // namespace detail

std::unique_ptr<IMcpToolRegistry> create_mcp_registry() {
    return std::make_unique<detail::McpToolRegistry>();
}

std::string handle_json_rpc_message(IMcpToolRegistry& registry, std::string_view json_line) {
    std::string id_for_error = "null";
    try {
        const auto first = json_line.find_first_not_of(" \t\r\n");
        if (first == std::string_view::npos) {
            return detail::make_rpc_error("null", -32600, "Invalid Request");
        }
        const auto last = json_line.find_last_not_of(" \t\r\n");
        const std::string_view trimmed = json_line.substr(first, last - first + 1);

        if (trimmed.front() == '[') {
            std::vector<glz::raw_json> batch_items;
            if (glz::read_json(batch_items, trimmed)) {
                return detail::make_rpc_error("null", -32700, "Parse error");
            }
            return detail::make_rpc_error("null", -32600, "Batch requests are not supported");
        }

        detail::JsonRpcRequest req{};
        auto ec = glz::read_json(req, trimmed);
        if (ec) {
            return detail::make_rpc_error("null", -32700, "Parse error");
        }

        const bool is_notification = (req.id.str == detail::kMissingIdSentinel);
        if (!is_notification) {
            if (!detail::is_valid_rpc_id(req.id.str)) {
                return detail::make_rpc_error("null", -32600, "Invalid Request: invalid id");
            }
            id_for_error = req.id.str;
        }

        if (req.jsonrpc != "2.0" || req.method.empty()) {
            return detail::make_rpc_error(id_for_error, -32600, "Invalid Request");
        }

        if (is_notification) {
            return {};
        }

        const std::string& id_str = req.id.str;

        if (req.method == "initialize") {
            return R"({"jsonrpc":"2.0","id":)" + id_str +
                   R"(,"result":{"protocolVersion":"2024-11-05","capabilities":{"tools":{}},"serverInfo":{"name":"yunreal-mcp","version":"0.1.0"}}})";
        }

        if (req.method == "notifications/initialized" || req.method == "ping") {
            return R"({"jsonrpc":"2.0","id":)" + id_str + R"(,"result":{}})";
        }

        if (req.method == "tools/list") {
            auto tools = registry.list_tools();
            std::string json = R"({"jsonrpc":"2.0","id":)" + id_str + R"(,"result":{"tools":[)";
            for (size_t i = 0; i < tools.size(); ++i) {
                if (i > 0) {
                    json += ",";
                }
                std::string schema_str = tools[i].input_schema_json.empty() ? R"({"type":"object"})"
                                                                            : tools[i].input_schema_json;
                json += R"({"name":)" + detail::json_escape(tools[i].name) +
                        R"(,"description":)" + detail::json_escape(tools[i].description) +
                        R"(,"inputSchema":)" + schema_str + "}";
            }
            json += "]}}";
            return json;
        }

        if (req.method == "tools/call") {
            detail::ToolCallParams call_params{};
            std::string params_str = req.params.str.empty() ? "{}" : req.params.str;
            auto param_ec = glz::read_json(call_params, params_str);
            if (param_ec || call_params.name.empty()) {
                return detail::make_rpc_error(id_str, -32602, "Invalid params: missing tool name");
            }

            const auto tools = registry.list_tools();
            const bool tool_exists = std::any_of(
                tools.begin(),
                tools.end(),
                [&](const McpToolInfo& t) { return t.name == call_params.name; });
            if (!tool_exists) {
                return detail::make_rpc_error(
                    id_str, -32602, "Unknown tool: " + call_params.name);
            }

            std::string args = call_params.arguments.str.empty() ? "{}" : call_params.arguments.str;
            auto invoke_res = registry.invoke(call_params.name, args);

            detail::ToolCallResult result{};
            if (invoke_res.has_value()) {
                result.isError = false;
                result.content.push_back(detail::ToolContentItem{
                    .type = "text",
                    .text = *invoke_res,
                });
            } else {
                result.isError = true;
                std::string err_msg = invoke_res.error().message;
                if (!invoke_res.error().detail.empty()) {
                    err_msg += ": " + invoke_res.error().detail;
                }
                result.content.push_back(detail::ToolContentItem{
                    .type = "text",
                    .text = std::move(err_msg),
                });
            }

            std::string serialized_result;
            if (glz::write_json(result, serialized_result)) {
                return detail::make_rpc_error(id_str, -32603, "Failed to serialize tool result");
            }
            return R"({"jsonrpc":"2.0","id":)" + id_str + R"(,"result":)" + serialized_result + "}";
        }

        return detail::make_rpc_error(id_str, -32601, "Method not found: " + req.method);
    } catch (const std::exception& e) {
        return detail::make_rpc_error(
            id_for_error, -32603, std::string("Internal error: ") + e.what());
    } catch (...) {
        return detail::make_rpc_error(id_for_error, -32603, "Internal error");
    }
}

void run_mcp_stdio_loop(IMcpToolRegistry& registry, std::istream& in, std::ostream& out) {
    std::string line;
    while (std::getline(in, line)) {
        auto first = line.find_first_not_of(" \t\r\n");
        if (first == std::string::npos) {
            continue;
        }
        auto last = line.find_last_not_of(" \t\r\n");
        std::string_view trimmed(line.data() + first, last - first + 1);
        if (trimmed.empty()) {
            continue;
        }

        std::string resp = handle_json_rpc_message(registry, trimmed);
        if (!resp.empty()) {
            out << resp << '\n';
            out.flush();
        }
    }
}

Result<std::string> frame_report_to_json(const FrameReport& report) {
    try {
        std::string out;
        auto ec = glz::write_json(report, out);
        if (ec) {
            return make_error(ErrorCode::ParseError, "Failed to serialize FrameReport to JSON.");
        }
        return out;
    } catch (const std::exception& e) {
        return make_error(ErrorCode::Unknown,
                          "Unexpected exception while serializing FrameReport.",
                          e.what());
    }
}

Result<std::string> frame_report_schema_json() {
    try {
        std::string out;
        auto ec = glz::write_json_schema<FrameReport>(out);
        if (ec) {
            return make_error(ErrorCode::SchemaValidationError,
                              "Failed to generate JSON Schema for FrameReport.");
        }
        return out;
    } catch (const std::exception& e) {
        return make_error(ErrorCode::Unknown,
                          "Unexpected exception while generating FrameReport schema.",
                          e.what());
    }
}

} // namespace yr::ai_bridge
