#include "yunreal/ai_bridge/mcp_server.hpp"
#include "yunreal/ai_bridge/image_diff.hpp"
#include "yunreal/asset/shader_compiler.hpp"
#include "yunreal/ecs/scene_codec.hpp"

#include <algorithm>
#include <fstream>
#include <glaze/glaze.hpp>
#include <glaze/json/schema.hpp>
#include <iostream>
#include <sstream>
#include <unordered_map>

namespace yr::ai_bridge {

namespace detail {

struct ToolContentItem {
    std::string type = "text";
    std::string text;
};

struct ToolCallResult {
    std::vector<ToolContentItem> content;
    bool isError = false;
};

struct SceneLoadParams {
    std::string scene_path;
};

struct SceneInspectParams {
    std::string query;
};

struct ScenePatchParams {
    std::optional<std::string> scene_json;
    std::optional<std::string> scene_path;
    glz::raw_json patch;
};

struct ProfileFrameParams {
    u32 frames = 1;
};

struct CompareGoldenParams {
    std::string candidate_path;
    std::string golden_path;
    f64 ssim_threshold = 0.99;
};

struct ShaderRecompileParams {
    std::string shader_path;
};

struct JsonRpcRequest {
    std::string jsonrpc;
    glz::raw_json id;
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
                return handlers_[i](params_json);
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

void register_default_tools(IMcpToolRegistry& registry,
                            ecs::World& world,
                            McpEngineHooks hooks) {
    // 1. scene.load
    registry.register_tool(
        McpToolInfo{
            .name = "scene.load",
            .description = "Loads a scene file into the active ECS world.",
            .input_schema_json = R"({"type":"object","properties":{"scene_path":{"type":"string"}},"required":["scene_path"]})",
        },
        [&world](std::string_view params_json) -> Result<std::string> {
            detail::SceneLoadParams p{};
            auto ec = glz::read_json(p, params_json);
            if (ec) {
                return make_error(ErrorCode::ParseError, "Failed to parse scene.load parameters.");
            }
            auto load_res = ecs::load_scene_file(world, p.scene_path);
            if (!load_res) {
                return std::unexpected(load_res.error());
            }
            return R"({"ok":true,"scene_path":")" + p.scene_path + R"("})";
        });

    // 2. scene.inspect
    registry.register_tool(
        McpToolInfo{
            .name = "scene.inspect",
            .description = "Inspects active ECS world entities and components as JSON.",
            .input_schema_json = R"({"type":"object","properties":{"query":{"type":"string"}}})",
        },
        [&world](std::string_view params_json) -> Result<std::string> {
            detail::SceneInspectParams p{};
            if (!params_json.empty()) {
                (void)glz::read_json(p, params_json);
            }
            auto inspect_res = ecs::inspect_world_json(world, p.query);
            if (!inspect_res && inspect_res.error().code == ErrorCode::NotImplemented) {
                return world.export_world_json();
            }
            return inspect_res;
        });

    // 3. scene.patch
    registry.register_tool(
        McpToolInfo{
            .name = "scene.patch",
            .description = "Applies RFC 6902 JSON patch to a scene document.",
            .input_schema_json = R"({"type":"object","properties":{"scene_json":{"type":"string"},"scene_path":{"type":"string"},"patch":{"type":"array"}}})",
        },
        [](std::string_view params_json) -> Result<std::string> {
            detail::ScenePatchParams p{};
            auto ec = glz::read_json(p, params_json);
            if (ec) {
                return make_error(ErrorCode::ParseError, "Failed to parse scene.patch parameters.");
            }

            std::string scene_text;
            if (p.scene_json.has_value()) {
                scene_text = *p.scene_json;
            } else if (p.scene_path.has_value()) {
                std::ifstream file(*p.scene_path);
                if (!file.is_open()) {
                    return make_error(ErrorCode::IoError,
                                      "Failed to open scene file for patching: " + *p.scene_path);
                }
                scene_text.assign((std::istreambuf_iterator<char>(file)),
                                  std::istreambuf_iterator<char>());
            } else {
                return make_error(ErrorCode::InvalidArgument,
                                  "scene.patch requires either scene_json or scene_path.");
            }

            const std::string patch_str = p.patch.str.empty() ? "[]" : p.patch.str;
            return ecs::apply_scene_patch_json(scene_text, patch_str);
        });

    // 4. render.capture_aov
    std::string aov_schema;
    if (glz::write_json_schema<AovCaptureRequest>(aov_schema)) {
        aov_schema = R"({"type":"object"})";
    }
    registry.register_tool(
        McpToolInfo{
            .name = "render.capture_aov",
            .description = "Captures rendered AOV layers to disk.",
            .input_schema_json = std::move(aov_schema),
        },
        [hooks](std::string_view params_json) -> Result<std::string> {
            AovCaptureRequest req{};
            auto ec = glz::read_json(req, params_json);
            if (ec) {
                return make_error(ErrorCode::ParseError,
                                  "Failed to parse render.capture_aov parameters.");
            }
            if (!hooks.capture_aov) {
                return make_error(ErrorCode::NotImplemented,
                                  "render.capture_aov hook is not bound.");
            }
            auto cap_res = hooks.capture_aov(req);
            if (!cap_res) {
                return std::unexpected(cap_res.error());
            }
            std::string out;
            if (glz::write_json(*cap_res, out)) {
                return make_error(ErrorCode::ParseError, "Failed to serialize capture result.");
            }
            return out;
        });

    // 5. render.profile_frame
    registry.register_tool(
        McpToolInfo{
            .name = "render.profile_frame",
            .description = "Profiles GPU and CPU frame execution metrics.",
            .input_schema_json = R"({"type":"object","properties":{"frames":{"type":"integer","default":1}}})",
        },
        [hooks](std::string_view params_json) -> Result<std::string> {
            detail::ProfileFrameParams p{};
            if (!params_json.empty()) {
                (void)glz::read_json(p, params_json);
            }
            if (hooks.profile_frame) {
                auto rep_res = hooks.profile_frame(p.frames);
                if (!rep_res) {
                    return std::unexpected(rep_res.error());
                }
                return frame_report_to_json(*rep_res);
            }

            FrameReport baseline{
                .frame_index = 0,
                .width = 1280,
                .height = 720,
                .total_cpu_ms = 0.0,
                .total_gpu_ms = 0.0,
                .vram_used_mb = 0.0,
                .validation_errors = 0,
                .passes = {},
            };
            return frame_report_to_json(baseline);
        });

    // 6. render.compare_golden
    registry.register_tool(
        McpToolInfo{
            .name = "render.compare_golden",
            .description = "Compares candidate image against golden reference image.",
            .input_schema_json = R"({"type":"object","properties":{"candidate_path":{"type":"string"},"golden_path":{"type":"string"},"ssim_threshold":{"type":"number","default":0.99}},"required":["candidate_path","golden_path"]})",
        },
        [](std::string_view params_json) -> Result<std::string> {
            detail::CompareGoldenParams p{};
            auto ec = glz::read_json(p, params_json);
            if (ec) {
                return make_error(ErrorCode::ParseError,
                                  "Failed to parse render.compare_golden parameters.");
            }
            auto diff_res = compare_png_files(p.candidate_path, p.golden_path, p.ssim_threshold);
            if (!diff_res) {
                return std::unexpected(diff_res.error());
            }
            std::string out;
            if (glz::write_json(*diff_res, out)) {
                return make_error(ErrorCode::ParseError,
                                  "Failed to serialize ImageDiffResult to JSON.");
            }
            return out;
        });

    // 7. shader.recompile
    registry.register_tool(
        McpToolInfo{
            .name = "shader.recompile",
            .description = "Recompiles a Slang shader and refreshes reflection bindings.",
            .input_schema_json = R"({"type":"object","properties":{"shader_path":{"type":"string"}},"required":["shader_path"]})",
        },
        [hooks](std::string_view params_json) -> Result<std::string> {
            detail::ShaderRecompileParams p{};
            auto ec = glz::read_json(p, params_json);
            if (ec) {
                return make_error(ErrorCode::ParseError,
                                  "Failed to parse shader.recompile parameters.");
            }
            if (hooks.recompile_shader) {
                return hooks.recompile_shader(p.shader_path);
            }
            auto compiler_res = asset::create_slang_compiler();
            if (!compiler_res) {
                return std::unexpected(compiler_res.error());
            }
            auto comp_res = (*compiler_res)->compile(asset::ShaderCompileDesc{
                .source_path = p.shader_path,
            });
            if (!comp_res) {
                return std::unexpected(comp_res.error());
            }
            return R"({"ok":true,"bindings":)" + std::to_string(comp_res->bindings.size()) +
                   R"(,"diagnostics":")" + comp_res->diagnostics + R"("})";
        });
}

std::string handle_json_rpc_message(IMcpToolRegistry& registry, std::string_view json_line) {
    detail::JsonRpcRequest req{};
    auto ec = glz::read_json(req, json_line);
    if (ec) {
        return R"({"jsonrpc":"2.0","id":null,"error":{"code":-32700,"message":"Parse error"}})";
    }

    std::string id_str = req.id.str.empty() ? "null" : req.id.str;

    if (req.method == "initialize") {
        return R"({"jsonrpc":"2.0","id":)" + id_str +
               R"(,"result":{"protocolVersion":"2024-11-05","capabilities":{"tools":{}},"serverInfo":{"name":"yunreal-mcp","version":"0.1.0"}}})";
    }

    if (req.method == "notifications/initialized") {
        if (id_str != "null") {
            return R"({"jsonrpc":"2.0","id":)" + id_str + R"(,"result":{}})";
        }
        return R"({"jsonrpc":"2.0","result":{}})";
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
            std::string escaped_name;
            std::string escaped_desc;
            (void)glz::write_json(tools[i].name, escaped_name);
            (void)glz::write_json(tools[i].description, escaped_desc);

            json += R"({"name":)" + escaped_name + R"(,"description":)" + escaped_desc +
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
            return R"({"jsonrpc":"2.0","id":)" + id_str +
                   R"(,"error":{"code":-32602,"message":"Invalid params: missing tool name"}})";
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
        (void)glz::write_json(result, serialized_result);
        return R"({"jsonrpc":"2.0","id":)" + id_str + R"(,"result":)" + serialized_result + "}";
    }

    return R"({"jsonrpc":"2.0","id":)" + id_str +
           R"(,"error":{"code":-32601,"message":"Method not found: )" + req.method + R"("}})";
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
