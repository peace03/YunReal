// tools.index / tools.domain / tools.describe / tools.template: a three-step lookup of the
// registered MCP tools, so an AI client reads a few hundred bytes instead of the whole tools/list.

#include "mcp_asset_internal.hpp"

#include <algorithm>
#include <map>

namespace yr::ai_bridge {

namespace meta_detail {

using namespace asset_tools_detail;
using Json = glz::generic;

struct DomainInfo {
    std::string_view name;
    std::string_view summary;
};

constexpr std::array<DomainInfo, 17> kDomains{{
    {"scene", "Live scene: load, save, patch, inspect, grounded placement, checkpoints, looks"},
    {"render", "Capture, profile and compare rendered frames"},
    {"mesh", "Generate, lint, shape-compare and optimize (LOD, meshlets, codec) meshes"},
    {"noise", "FastNoise Lite noise grids: stats, hash, timing, PNG"},
    {"terrain", "Generate terrain heightmaps, splatmaps and far-field maps from recipes"},
    {"asset", "Import, convert and apply model / texture assets"},
    {"anim", "Import, edit and motion-QA animation clips"},
    {"rig", "Rig stress QA, humanoid auto rigging and skin weight edits"},
    {"material", "Write material files, bake procedural material graphs"},
    {"camera", "Render-free camera framing checks"},
    {"look", "Cinematic look presets"},
    {"audio", "Procedural (WAV-free) sounds, listener acoustics / binaural options, offline previews"},
    {"sim", "Deterministic simulation and playtests"},
    {"shader", "Shader recompilation"},
    {"script", "Script hot reload"},
    {"tools", "Tool lookup: index, domain, describe, template"},
    {"batch", "Run several tool calls as one conditional DAG"},
}};

[[nodiscard]] std::string domain_of(const std::string& tool) {
    const auto dot = tool.find_first_of(tool.find('.') != std::string::npos ? "." : "_"); // scene_spatial_query -> scene
    return dot == std::string::npos ? "other" : tool.substr(0, dot);
}

[[nodiscard]] std::string first_sentence(const std::string& text, usize max_len = 110) {
    usize end = text.find(". ");
    end = end == std::string::npos ? text.size() : end + 1;
    std::string out = text.substr(0, (std::min)(end, max_len));
    if (out.size() == max_len && end > max_len) {
        out.resize(max_len - 3);
        out += "...";
    }
    return out;
}

[[nodiscard]] Json parse_schema(const McpToolInfo& tool) {
    Json schema{};
    const std::string& text = tool.input_schema_json.empty() ? std::string(R"({"type":"object"})")
                                                             : tool.input_schema_json;
    if (glz::read_json(schema, text) || !schema.is_object()) {
        schema = Json{};
        (void)glz::read_json(schema, std::string_view(R"({"type":"object"})"));
    }
    return schema;
}

[[nodiscard]] const Json* member(const Json& obj, const char* key) {
    if (!obj.is_object()) {
        return nullptr;
    }
    const auto& o = obj.get_object();
    const auto it = o.find(key);
    return it == o.end() ? nullptr : &it->second;
}

[[nodiscard]] std::vector<std::string> required_of(const Json& schema) {
    std::vector<std::string> out;
    if (const Json* req = member(schema, "required"); req && req->is_array()) {
        for (const auto& v : req->get_array()) {
            if (v.is_string()) {
                out.push_back(v.get_string());
            }
        }
    }
    return out;
}

[[nodiscard]] std::string quote(std::string_view s) {
    std::string out;
    if (glz::write_json(s, out)) {
        return "\"\"";
    }
    return out;
}

[[nodiscard]] std::string dump(const Json& v) {
    std::string out;
    if (glz::write_json(v, out)) {
        return "null";
    }
    return out;
}

/// A fill-in value for a schema node: default, first enum value, else a typed placeholder.
[[nodiscard]] std::string skeleton(const Json& node, bool all_fields, int depth) {
    if (!node.is_object()) {
        return "null";
    }
    if (const Json* d = member(node, "default")) {
        return dump(*d);
    }
    if (const Json* e = member(node, "enum"); e && e->is_array() && !e->get_array().empty()) {
        return dump(e->get_array().front());
    }
    std::string type;
    if (const Json* t = member(node, "type")) {
        if (t->is_string()) {
            type = t->get_string();
        } else if (t->is_array() && !t->get_array().empty() && t->get_array().front().is_string()) {
            type = t->get_array().front().get_string();
        }
    }
    if (type == "string") {
        return "\"\"";
    }
    if (type == "integer" || type == "number") {
        if (const Json* mn = member(node, "minimum"); mn && mn->is_number()) {
            return dump(*mn);
        }
        return "0";
    }
    if (type == "boolean") {
        return "false";
    }
    if (type == "array") {
        const Json* items = member(node, "items");
        const Json* min_items = member(node, "minItems");
        if (items && min_items && min_items->is_number() && depth < 3) {
            const int n = static_cast<int>(min_items->get<double>());
            std::string out = "[";
            for (int i = 0; i < n && i < 16; ++i) {
                out += (i ? "," : "") + skeleton(*items, all_fields, depth + 1);
            }
            return out + "]";
        }
        return "[]";
    }
    if (type == "object" || member(node, "properties")) {
        std::string out = "{";
        bool first = true;
        const Json* props = member(node, "properties");
        if (props && props->is_object() && depth < 3) {
            const auto required = required_of(node);
            for (const auto& [key, child] : props->get_object()) {
                const bool is_required = std::ranges::find(required, key) != required.end();
                if (!is_required && !(all_fields && depth == 0)) {
                    continue;
                }
                out += (first ? "" : ",") + quote(key) + ":" + skeleton(child, all_fields, depth + 1);
                first = false;
            }
        }
        return out + "}";
    }
    return "null";
}

struct IndexEntry {
    std::string domain;
    u32 tool_count = 0;
    std::string summary;
};

struct IndexResponse {
    std::vector<IndexEntry> domains;
    u32 total_tools = 0;
    std::string next = "tools.domain {domain}";
};

struct DomainParams {
    std::string domain;
};

struct DomainTool {
    std::string name;
    std::string summary;
    std::vector<std::string> args; ///< property names; a trailing '*' marks a required one
};

struct DomainResponse {
    std::string domain;
    std::vector<DomainTool> tools;
    std::string next = "tools.describe {tool}";
};

struct DescribeParams {
    std::string tool;
    std::optional<std::vector<std::string>> fields;
};

struct TemplateParams {
    std::string tool;
    bool include_optional = false;
};

[[nodiscard]] const McpToolInfo* find_tool(const std::vector<McpToolInfo>& tools, const std::string& name) {
    const auto it = std::ranges::find(tools, name, &McpToolInfo::name);
    return it == tools.end() ? nullptr : &*it;
}

[[nodiscard]] Result<std::string> index_tool(IMcpToolRegistry& registry) {
    const auto tools = registry.list_tools();
    std::map<std::string, u32> counts;
    for (const auto& t : tools) {
        ++counts[domain_of(t.name)];
    }
    IndexResponse resp;
    resp.total_tools = static_cast<u32>(tools.size());
    for (const auto& d : kDomains) {
        if (const auto it = counts.find(std::string(d.name)); it != counts.end()) {
            resp.domains.push_back({std::string(d.name), it->second, std::string(d.summary)});
            counts.erase(it);
        }
    }
    for (const auto& [name, n] : counts) { // domains registered by an embedder
        resp.domains.push_back({name, n, "Other tools"});
    }
    return to_json(resp);
}

[[nodiscard]] Result<std::string> domain_tool(IMcpToolRegistry& registry, std::string_view params_json) {
    auto p = parse_params<DomainParams>(params_json, "tools.domain");
    if (!p) {
        return std::unexpected(p.error());
    }
    DomainResponse resp{.domain = p->domain};
    for (const auto& t : registry.list_tools()) {
        if (domain_of(t.name) != p->domain) {
            continue;
        }
        const Json schema = parse_schema(t);
        const auto required = required_of(schema);
        DomainTool entry{.name = t.name, .summary = first_sentence(t.description)};
        if (const Json* props = member(schema, "properties"); props && props->is_object()) {
            for (const auto& [key, unused] : props->get_object()) {
                const bool req = std::ranges::find(required, key) != required.end();
                entry.args.push_back(req ? key + "*" : key);
            }
        }
        resp.tools.push_back(std::move(entry));
    }
    if (resp.tools.empty()) {
        return make_error(ErrorCode::NotFound, "Unknown tool domain: " + p->domain + " (see tools.index).");
    }
    return to_json(resp);
}

[[nodiscard]] Result<std::string> describe_tool(IMcpToolRegistry& registry, std::string_view params_json) {
    auto p = parse_params<DescribeParams>(params_json, "tools.describe");
    if (!p) {
        return std::unexpected(p.error());
    }
    const auto tools = registry.list_tools();
    const McpToolInfo* tool = find_tool(tools, p->tool);
    if (!tool) {
        return make_error(ErrorCode::NotFound, "Unknown tool: " + p->tool);
    }
    Json schema = parse_schema(*tool);
    std::vector<std::string> unknown;
    if (p->fields) {
        Json* props = nullptr;
        if (schema.is_object()) {
            auto& o = schema.get_object();
            if (auto it = o.find("properties"); it != o.end() && it->second.is_object()) {
                props = &it->second;
            }
        }
        if (props) {
            auto& map = props->get_object();
            for (const auto& f : *p->fields) {
                if (!map.contains(f)) {
                    unknown.push_back(f);
                }
            }
            for (auto it = map.begin(); it != map.end();) {
                it = std::ranges::find(*p->fields, it->first) == p->fields->end() ? map.erase(it) : std::next(it);
            }
            if (Json* req = const_cast<Json*>(member(schema, "required")); req && req->is_array()) {
                std::erase_if(req->get_array(), [&](const Json& v) {
                    return !v.is_string() || std::ranges::find(*p->fields, v.get_string()) == p->fields->end();
                });
            }
        }
    }
    std::string out = R"({"name":)" + quote(tool->name) + R"(,"description":)" + quote(tool->description) +
                      R"(,"input_schema":)" + dump(schema);
    if (!unknown.empty()) {
        std::string list;
        (void)glz::write_json(unknown, list);
        out += R"(,"unknown_fields":)" + list;
    }
    return out + "}";
}

[[nodiscard]] Result<std::string> template_tool(IMcpToolRegistry& registry, std::string_view params_json) {
    auto p = parse_params<TemplateParams>(params_json, "tools.template");
    if (!p) {
        return std::unexpected(p.error());
    }
    const auto tools = registry.list_tools();
    const McpToolInfo* tool = find_tool(tools, p->tool);
    if (!tool) {
        return make_error(ErrorCode::NotFound, "Unknown tool: " + p->tool);
    }
    return R"({"name":)" + quote(tool->name) + R"(,"arguments":)" +
           skeleton(parse_schema(*tool), p->include_optional, 0) + "}";
}

} // namespace meta_detail

void register_meta_tools(IMcpToolRegistry& registry) {
    using namespace meta_detail;
    IMcpToolRegistry* reg = &registry; // the registry owns these handlers and outlives them
    registry.register_tool(
        McpToolInfo{
            .name = "tools.index",
            .description = "Step 1 of 3: lists the tool domains with their tool counts. Cheaper than tools/list.",
            .input_schema_json = R"({"type":"object","properties":{}})",
        },
        [reg](std::string_view) -> Result<std::string> { return index_tool(*reg); });
    registry.register_tool(
        McpToolInfo{
            .name = "tools.domain",
            .description = "Step 2 of 3: lists the tools of one domain with a one-line summary and argument names (* = required).",
            .input_schema_json = R"({"type":"object","properties":{"domain":{"type":"string"}},"required":["domain"]})",
        },
        [reg](std::string_view params) -> Result<std::string> { return domain_tool(*reg, params); });
    registry.register_tool(
        McpToolInfo{
            .name = "tools.describe",
            .description = "Step 3 of 3: the full input schema of one tool; fields narrows it to the named arguments.",
            .input_schema_json = R"({"type":"object","properties":{"tool":{"type":"string"},"fields":{"type":"array","items":{"type":"string"}}},"required":["tool"]})",
        },
        [reg](std::string_view params) -> Result<std::string> { return describe_tool(*reg, params); });
    registry.register_tool(
        McpToolInfo{
            .name = "tools.template",
            .description = "A ready-to-fill call skeleton of one tool: required arguments with defaults or typed placeholders.",
            .input_schema_json = R"({"type":"object","properties":{"tool":{"type":"string"},"include_optional":{"type":"boolean","default":false}},"required":["tool"]})",
        },
        [reg](std::string_view params) -> Result<std::string> { return template_tool(*reg, params); });
}

} // namespace yr::ai_bridge
