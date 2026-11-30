#include "yunreal/ai_bridge/image_diff.hpp"
#include "yunreal/ai_bridge/mcp_server.hpp"

#include <glaze/glaze.hpp>
#include <glaze/json/schema.hpp>

namespace yr::ai_bridge {

namespace {

class StubMcpRegistry final : public IMcpToolRegistry {
public:
    void register_tool(McpToolInfo info, McpToolHandler handler) override {
        tools_.push_back(std::move(info));
        handlers_.push_back(std::move(handler));
    }

    [[nodiscard]] std::vector<McpToolInfo> list_tools() const override {
        return tools_;
    }

    [[nodiscard]] Result<std::string> invoke(std::string_view /*tool_name*/,
                                             std::string_view /*params_json*/) override {
        return make_error(ErrorCode::NotImplemented,
                          "MCP tool invocation is scheduled for Phase 1.");
    }

private:
    std::vector<McpToolInfo> tools_;
    std::vector<McpToolHandler> handlers_;
};

} // namespace

std::unique_ptr<IMcpToolRegistry> create_mcp_registry() {
    return std::make_unique<StubMcpRegistry>();
}

void register_default_tools(IMcpToolRegistry& /*registry*/,
                            ecs::World& /*world*/,
                            McpEngineHooks /*hooks*/) {
}

std::string handle_json_rpc_message(IMcpToolRegistry& /*registry*/,
                                    std::string_view /*json_line*/) {
    return R"({"jsonrpc":"2.0","id":null,"error":{"code":-32601,"message":"Not implemented"}})";
}

void run_mcp_stdio_loop(IMcpToolRegistry& /*registry*/, std::istream& /*in*/, std::ostream& /*out*/) {
}

Result<ImageDiffResult> compare_images_rgba8(const asset::ImageRgba8& /*candidate*/,
                                             const asset::ImageRgba8& /*golden*/,
                                             f64 /*ssim_threshold*/) {
    return make_error(ErrorCode::NotImplemented,
                      "compare_images_rgba8 is scheduled for Phase 1.");
}

Result<ImageDiffResult> compare_png_files(const std::string& /*candidate_path*/,
                                          const std::string& /*golden_path*/,
                                          f64 /*ssim_threshold*/) {
    return make_error(ErrorCode::NotImplemented,
                      "compare_png_files is scheduled for Phase 1.");
}

Result<std::string> frame_report_to_json(const FrameReport& report) {
    std::string out;
    auto ec = glz::write_json(report, out);
    if (ec) {
        return make_error(ErrorCode::ParseError, "Failed to serialize FrameReport to JSON.");
    }
    return out;
}

Result<std::string> frame_report_schema_json() {
    std::string out;
    auto ec = glz::write_json_schema<FrameReport>(out);
    if (ec) {
        return make_error(ErrorCode::SchemaValidationError,
                          "Failed to generate JSON Schema for FrameReport.");
    }
    return out;
}

} // namespace yr::ai_bridge
