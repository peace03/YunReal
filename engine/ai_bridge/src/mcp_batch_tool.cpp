// batch.run: several MCP tool calls as one conditional DAG. A step runs after the steps it reads
// ("@step.field" strings in its params, replaced by that JSON value) and, with only_if_pass, only
// when that step ran and passed. The plan is validated before anything runs (and alone with
// dry_run): unique ids, known tools, no nested batch.run, known references, no cycles, <= 32 steps.

#include "mcp_asset_internal.hpp"
#include "qa_gate.hpp"

#include "yunreal/asset/mesh_recipe.hpp"

#include <chrono>
#include <format>
#include <set>

namespace yr::ai_bridge {

namespace batch_detail {

using namespace asset_tools_detail;
using Json = glz::generic;

inline constexpr usize kMaxSteps = 32;
inline constexpr usize kMaxRequestBytes = 2u * 1024u * 1024u;
inline constexpr u32 kMaxNesting = 96;
inline constexpr std::string_view kBatchTool = "batch.run";

struct BatchStep {
    std::string id;
    std::string tool;
    std::optional<glz::raw_json> params;
    std::optional<std::string> only_if_pass;
};

struct BatchParams {
    std::vector<BatchStep> steps;
    bool dry_run = false;
    std::string output_mode = "full";
    bool include_outputs = true;
    u32 max_issues = qa_gate::kDefaultMaxIssues;
};

struct StepReceipt {
    std::string id;
    std::string tool;
    std::string status; ///< ok | failed | skipped (planned under dry_run)
    f64 duration_ms = 0.0;
    std::optional<bool> passed;
    std::optional<std::string> error;
    std::optional<std::string> reason; ///< why a step was skipped
    std::optional<glz::raw_json> summary; ///< a few top-level scalars of the output
    std::optional<glz::raw_json> output;
};

struct BatchResponse {
    std::string status; ///< ok (no step failed) | failed | valid (dry_run)
    bool passed = false; ///< every step ran and passed
    bool dry_run = false;
    std::vector<std::string> order;
    u32 ok_count = 0;
    u32 failed_count = 0;
    u32 skipped_count = 0;
    std::vector<StepReceipt> steps;
    f64 total_ms = 0.0;
};

struct Plan {
    std::vector<Json> params;                ///< parsed params per step
    std::vector<std::set<usize>> refs;       ///< steps read through "@id..."
    std::vector<std::optional<usize>> gate;  ///< only_if_pass step
    std::vector<usize> order;
};

[[nodiscard]] bool valid_id(std::string_view id) {
    return !id.empty() && id.size() <= 64 && std::ranges::all_of(id, [](char c) {
        return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-';
    });
}

/// "@id.a.0.b" -> id; "@@..." is a literal string, not a reference.
[[nodiscard]] std::optional<std::string_view> ref_id(std::string_view s) {
    if (s.size() < 2 || s[0] != '@' || s[1] == '@') {
        return std::nullopt;
    }
    const auto dot = s.find('.');
    return s.substr(1, dot == std::string_view::npos ? std::string_view::npos : dot - 1);
}

template <class F>
void walk_strings(Json& node, F&& f) {
    if (node.is_string()) {
        f(node);
    } else if (node.is_array()) {
        for (auto& v : node.get_array()) {
            walk_strings(v, f);
        }
    } else if (node.is_object()) {
        for (auto& [k, v] : node.get_object()) {
            walk_strings(v, f);
        }
    }
}

[[nodiscard]] Result<Plan> validate(IMcpToolRegistry& registry, const BatchParams& p) {
    if (p.steps.empty() || p.steps.size() > kMaxSteps) {
        return make_error(ErrorCode::InvalidArgument, std::format("batch.run takes 1..{} steps.", kMaxSteps));
    }
    std::map<std::string, usize, std::less<>> index;
    const auto tools = registry.list_tools();
    for (usize i = 0; i < p.steps.size(); ++i) {
        const BatchStep& s = p.steps[i];
        if (!valid_id(s.id)) {
            return make_error(ErrorCode::InvalidArgument, "Step id must be 1..64 of [A-Za-z0-9_-]: \"" + s.id + "\"");
        }
        if (!index.emplace(s.id, i).second) {
            return make_error(ErrorCode::InvalidArgument, "Duplicate step id: " + s.id);
        }
        if (s.tool == kBatchTool) {
            return make_error(ErrorCode::InvalidArgument, "Step " + s.id + ": batch.run cannot be nested.");
        }
        if (std::ranges::find(tools, s.tool, &McpToolInfo::name) == tools.end()) {
            return make_error(ErrorCode::NotFound, "Step " + s.id + ": unknown tool " + s.tool);
        }
    }
    Plan plan;
    plan.params.resize(p.steps.size());
    plan.refs.resize(p.steps.size());
    plan.gate.resize(p.steps.size());
    for (usize i = 0; i < p.steps.size(); ++i) {
        const BatchStep& s = p.steps[i];
        Json& params = plan.params[i];
        const std::string_view text = s.params ? std::string_view(s.params->str) : std::string_view("{}");
        if (glz::read_json(params, text) || !params.is_object()) {
            return make_error(ErrorCode::InvalidArgument, "Step " + s.id + ": params must be a JSON object.");
        }
        std::optional<std::string> missing;
        walk_strings(params, [&](Json& node) {
            if (const auto id = ref_id(node.get_string())) {
                if (const auto it = index.find(*id); it != index.end()) {
                    plan.refs[i].insert(it->second);
                } else if (!missing) {
                    missing = std::string(*id);
                }
            }
        });
        if (missing) {
            return make_error(ErrorCode::InvalidArgument, "Step " + s.id + " references unknown step @" + *missing);
        }
        if (s.only_if_pass) {
            const auto it = index.find(*s.only_if_pass);
            if (it == index.end()) {
                return make_error(ErrorCode::InvalidArgument,
                                  "Step " + s.id + ": only_if_pass names unknown step " + *s.only_if_pass);
            }
            plan.gate[i] = it->second;
        }
    }
    // Kahn's algorithm, ready steps in declaration order.
    const usize n = p.steps.size();
    std::vector<usize> pending(n, 0);
    std::vector<std::vector<usize>> users(n);
    for (usize i = 0; i < n; ++i) {
        std::set<usize> deps = plan.refs[i];
        if (plan.gate[i]) {
            deps.insert(*plan.gate[i]);
        }
        pending[i] = deps.size();
        for (const usize d : deps) {
            users[d].push_back(i);
        }
    }
    std::set<usize> ready;
    for (usize i = 0; i < n; ++i) {
        if (pending[i] == 0) {
            ready.insert(i);
        }
    }
    while (!ready.empty()) {
        const usize i = *ready.begin();
        ready.erase(ready.begin());
        plan.order.push_back(i);
        for (const usize u : users[i]) {
            if (--pending[u] == 0) {
                ready.insert(u);
            }
        }
    }
    if (plan.order.size() != n) {
        std::string cycle;
        for (usize i = 0; i < n; ++i) {
            if (pending[i] > 0) {
                cycle += (cycle.empty() ? "" : ", ") + p.steps[i].id;
            }
        }
        return make_error(ErrorCode::InvalidArgument, "Dependency cycle between steps: " + cycle);
    }
    return plan;
}

/// The value "@id.a.0.b" points at in the outputs.
[[nodiscard]] Result<Json> resolve(std::string_view ref, const std::map<std::string, Json, std::less<>>& outputs) {
    const auto id = *ref_id(ref);
    const auto it = outputs.find(id);
    if (it == outputs.end()) {
        return make_error(ErrorCode::NotFound, "No output for " + std::string(ref));
    }
    const Json* node = &it->second;
    std::string_view rest = ref.substr(1 + id.size());
    while (!rest.empty()) {
        rest.remove_prefix(1); // '.'
        const auto dot = rest.find('.');
        const std::string key(rest.substr(0, dot));
        rest = dot == std::string_view::npos ? std::string_view() : rest.substr(dot);
        if (node->is_object()) {
            const auto& o = node->get_object();
            const auto f = o.find(key);
            node = f == o.end() ? nullptr : &f->second;
        } else if (node->is_array() && !key.empty() && std::ranges::all_of(key, [](char c) { return c >= '0' && c <= '9'; }) &&
                   key.size() < 9 && std::stoul(key) < node->get_array().size()) {
            node = &node->get_array()[std::stoul(key)];
        } else {
            node = nullptr;
        }
        if (!node) {
            return make_error(ErrorCode::NotFound, "Reference " + std::string(ref) + " not found in the step output.");
        }
    }
    return *node;
}

[[nodiscard]] bool output_passed(const Json& out) {
    if (!out.is_object()) {
        return true;
    }
    const auto& o = out.get_object();
    for (const char* key : {"passed", "ok"}) {
        if (const auto it = o.find(key); it != o.end() && it->second.is_boolean()) {
            return it->second.get_boolean();
        }
    }
    return true;
}

[[nodiscard]] std::optional<glz::raw_json> summarize(const Json& out) {
    if (!out.is_object()) {
        return std::nullopt;
    }
    std::string text = "{";
    usize n = 0;
    for (const auto& [k, v] : out.get_object()) {
        const bool scalar = v.is_boolean() || v.is_number() || (v.is_string() && v.get_string().size() <= 80);
        std::string key, value;
        if (!scalar || n >= 8 || glz::write_json(k, key) || glz::write_json(v, value)) {
            continue;
        }
        text += (n++ ? "," : "") + key + ":" + value;
    }
    if (n == 0) {
        return std::nullopt;
    }
    return glz::raw_json{text + "}"};
}

[[nodiscard]] Result<std::string> run(IMcpToolRegistry& registry, std::string_view params_json) {
    const auto start = std::chrono::steady_clock::now();
    if (params_json.size() > kMaxRequestBytes || asset::json_nesting_depth(params_json) > kMaxNesting) {
        return make_error(ErrorCode::InvalidArgument, "batch.run request is too large or nested too deeply.");
    }
    auto p = parse_params<BatchParams>(params_json, "batch.run");
    if (!p) {
        return std::unexpected(p.error());
    }
    auto gate_mode = qa_gate::parse_output_mode(p->output_mode);
    if (!gate_mode) {
        return std::unexpected(gate_mode.error());
    }
    auto plan = validate(registry, *p);
    if (!plan) {
        return std::unexpected(plan.error());
    }
    BatchResponse resp{.dry_run = p->dry_run};
    const usize n = p->steps.size();
    resp.steps.resize(n);
    for (usize i = 0; i < n; ++i) {
        resp.steps[i].id = p->steps[i].id;
        resp.steps[i].tool = p->steps[i].tool;
        resp.steps[i].status = "planned";
    }
    for (const usize i : plan->order) {
        resp.order.push_back(p->steps[i].id);
    }
    if (p->dry_run) {
        resp.status = "valid";
        resp.passed = true;
        resp.total_ms = std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now() - start).count();
        return to_json(resp);
    }

    std::map<std::string, Json, std::less<>> outputs;
    for (const usize i : plan->order) {
        StepReceipt& r = resp.steps[i];
        const auto skip_reason = [&]() -> std::optional<std::string> {
            if (const auto g = plan->gate[i]) {
                const StepReceipt& d = resp.steps[*g];
                if (d.status != "ok" || !d.passed.value_or(false)) {
                    return "only_if_pass: " + d.id + (d.status == "ok" ? " did not pass" : " " + d.status);
                }
            }
            for (const usize d : plan->refs[i]) {
                if (resp.steps[d].status != "ok") {
                    return "input @" + resp.steps[d].id + " " + resp.steps[d].status;
                }
            }
            return std::nullopt;
        }();
        if (skip_reason) {
            r.status = "skipped";
            r.reason = *skip_reason;
            ++resp.skipped_count;
            continue;
        }
        const auto step_start = std::chrono::steady_clock::now();
        Json params = plan->params[i];
        std::optional<std::string> bad_ref;
        walk_strings(params, [&](Json& node) {
            const std::string text = node.get_string();
            if (ref_id(text)) {
                auto value = resolve(text, outputs);
                if (value) {
                    node = std::move(*value);
                } else if (!bad_ref) {
                    bad_ref = value.error().message;
                }
            } else if (text.starts_with("@@")) {
                node.get_string() = text.substr(1);
            }
        });
        std::string args;
        Result<std::string> out = std::string();
        if (bad_ref) {
            out = make_error(ErrorCode::NotFound, *bad_ref);
        } else if (glz::write_json(params, args)) {
            out = make_error(ErrorCode::ParseError, "Failed to serialize step params.");
        } else {
            out = registry.invoke(r.tool, args);
        }
        r.duration_ms = std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now() - step_start).count();
        if (!out) {
            r.status = "failed";
            r.error = describe(out.error());
            ++resp.failed_count;
            continue;
        }
        Json parsed{};
        if (glz::read_json(parsed, *out)) {
            parsed = std::string_view(*out); // not JSON: keep the text
        }
        r.status = "ok";
        r.passed = output_passed(parsed);
        r.summary = summarize(parsed);
        if (p->include_outputs && !*gate_mode) {
            r.output = glz::raw_json{*out};
        }
        outputs.emplace(r.id, std::move(parsed));
        ++resp.ok_count;
    }
    resp.status = resp.failed_count ? "failed" : "ok";
    resp.passed = resp.ok_count == n && std::ranges::all_of(resp.steps, [](const StepReceipt& r) {
        return r.passed.value_or(false);
    });
    resp.total_ms = std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now() - start).count();
    if (*gate_mode) {
        qa_gate::GateReport g{.passed = resp.passed};
        for (const usize i : plan->order) {
            const StepReceipt& r = resp.steps[i];
            if (r.status == "ok" && r.passed.value_or(false)) {
                continue;
            }
            const std::string code = r.status == "ok" ? "not_passed" : r.status;
            g.failures.push_back({.code = code, .metric = "duration_ms", .value = r.duration_ms, .limit = 0.0,
                                  .target = r.id + " (" + r.tool + ")",
                                  .fix = r.error ? r.error : r.reason});
        }
        return qa_gate::serialize_gate(std::move(g), p->max_issues);
    }
    return to_json(resp);
}

} // namespace batch_detail

void register_batch_tool(IMcpToolRegistry& registry) {
    IMcpToolRegistry* reg = &registry; // the registry owns this handler and outlives it
    registry.register_tool(
        McpToolInfo{
            .name = "batch.run",
            .description =
                "Runs up to 32 tool calls as one DAG: steps [{id, tool, params, only_if_pass}]. "
                "A string \"@step.field.0.x\" in params is replaced by that JSON value of an earlier "
                "step's output (\"@@\" escapes a literal @); only_if_pass runs a step only when that "
                "step's output has passed / ok true, otherwise it is skipped. dry_run validates the "
                "DAG only (unique ids, known tools, no nested batch.run, known references, no "
                "cycles). Returns a receipt: status, per-step ok / failed / skipped with duration_ms "
                "and a summary.",
            .input_schema_json = R"({"type":"object","properties":{"steps":{"type":"array","minItems":1,"maxItems":32,"items":{"type":"object","properties":{"id":{"type":"string"},"tool":{"type":"string"},"params":{"type":"object"},"only_if_pass":{"type":"string"}},"required":["id","tool"]}},"dry_run":{"type":"boolean","default":false},"output_mode":{"type":"string","enum":["full","gate"],"default":"full"},"include_outputs":{"type":"boolean","default":true},"max_issues":{"type":"integer","default":8}},"required":["steps"]})",
        },
        [reg](std::string_view params) -> Result<std::string> { return batch_detail::run(*reg, params); });
}

} // namespace yr::ai_bridge
