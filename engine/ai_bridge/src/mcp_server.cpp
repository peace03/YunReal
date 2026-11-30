#include "yunreal/ai_bridge/mcp_server.hpp"
#include "yunreal/ai_bridge/image_diff.hpp"
#include "yunreal/asset/shader_compiler.hpp"
#include "yunreal/ecs/scene_codec.hpp"

#include <algorithm>
#include <exception>
#include <filesystem>
#include <fstream>
#include <glaze/glaze.hpp>
#include <glaze/json/schema.hpp>
#include <iostream>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <unordered_map>

namespace yr::ai_bridge {

namespace detail {

constexpr std::string_view kMissingIdSentinel = "__YR_MISSING_ID__";

[[nodiscard]] std::filesystem::path path_from_utf8(std::string_view utf8) {
    return std::filesystem::path(
        std::u8string_view(reinterpret_cast<const char8_t*>(utf8.data()), utf8.size()));
}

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
            if (p.scene_path.empty()) {
                return make_error(ErrorCode::InvalidArgument, "scene_path cannot be empty.");
            }
            auto load_res = ecs::load_scene_file(world, detail::path_from_utf8(p.scene_path));
            if (!load_res) {
                return std::unexpected(load_res.error());
            }
            return std::string(R"({"ok":true,"scene_path":)") +
                   detail::json_escape(p.scene_path) + "}";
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
                if (auto ec = glz::read_json(p, params_json); ec) {
                    return make_error(ErrorCode::ParseError,
                                      "Failed to parse scene.inspect parameters.");
                }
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
            .input_schema_json = R"({"type":"object","properties":{"scene_json":{"type":"string"},"scene_path":{"type":"string"},"patch":{"type":"array"}},"required":["patch"]})",
        },
        [](std::string_view params_json) -> Result<std::string> {
            detail::ScenePatchParams p{};
            auto ec = glz::read_json(p, params_json);
            if (ec) {
                return make_error(ErrorCode::ParseError, "Failed to parse scene.patch parameters.");
            }
            if (p.patch.str.empty()) {
                return make_error(ErrorCode::InvalidArgument,
                                  "scene.patch requires a RFC 6902 'patch' array.");
            }

            std::string scene_text;
            if (p.scene_json.has_value()) {
                scene_text = *p.scene_json;
            } else if (p.scene_path.has_value()) {
                const auto fs_path = detail::path_from_utf8(*p.scene_path);
                std::error_code fs_ec;
                if (!std::filesystem::is_regular_file(fs_path, fs_ec) || fs_ec) {
                    return make_error(ErrorCode::NotFound,
                                      "Scene file not found for patching: " + *p.scene_path);
                }
                std::ifstream file(fs_path, std::ios::in | std::ios::binary);
                if (!file.is_open()) {
                    return make_error(ErrorCode::IoError,
                                      "Failed to open scene file for patching: " + *p.scene_path);
                }
                scene_text.assign((std::istreambuf_iterator<char>(file)),
                                  std::istreambuf_iterator<char>());
                if (file.bad()) {
                    return make_error(ErrorCode::IoError,
                                      "Failed while reading scene file for patching: " +
                                          *p.scene_path);
                }
            } else {
                return make_error(ErrorCode::InvalidArgument,
                                  "scene.patch requires either scene_json or scene_path.");
            }

            return ecs::apply_scene_patch_json(scene_text, p.patch.str);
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
                if (auto ec = glz::read_json(p, params_json); ec) {
                    return make_error(ErrorCode::ParseError,
                                      "Failed to parse render.profile_frame parameters.");
                }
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
            if (p.shader_path.empty()) {
                return make_error(ErrorCode::InvalidArgument, "shader_path cannot be empty.");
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
            return std::string(R"({"ok":true,"bindings":)") +
                   std::to_string(comp_res->bindings.size()) +
                   R"(,"diagnostics":)" + detail::json_escape(comp_res->diagnostics) + "}";
        });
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
