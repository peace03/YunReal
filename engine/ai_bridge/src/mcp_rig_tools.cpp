// rig.qa: render-free extreme-pose stress test of a skinned glTF (candy-wrapper twist loss,
// foreign branch drag, weight spikes). The source file is only read; `weight_edits` are applied
// in memory first, so gate patches (appended to /weight_edits) can be re-checked directly.
// rig.weight_edit: the same edits written to a new skinned glTF (skeleton and clips kept).

#include "mcp_rig_internal.hpp"

#include "yunreal/animation/gltf_rig_export.hpp"

#include <chrono>
#include <format>

namespace yr::ai_bridge::rig_tools_detail {

using animation::SkinWeightEditOp;

// Request / response types stay out of the anonymous namespace: glaze reflection needs linkage.

struct RigQaParams {
    std::string source_path;
    u32 skin_index = 0;
    std::vector<SkinWeightEditOp> weight_edits;
    std::optional<animation::RigQaOptions> options;
    std::string output_mode = "full";
    u32 max_issues = qa_gate::kDefaultMaxIssues;
};

struct RigQaResponse {
    bool passed = true;
    std::string source;
    u32 joint_count = 0;
    u32 vertex_count = 0;
    u32 stressed_joints = 0;
    u32 poses = 0;
    f32 model_height = 0.0f;
    f64 max_twist_volume_loss = 0.0;
    f64 max_drag_m = 0.0;
    f64 max_spike = 0.0;
    u32 issue_count = 0;
    std::vector<animation::RigQaIssue> issues;
    u32 omitted_issues = 0;
    std::vector<animation::RigQaJointStat> joints;
    std::vector<std::string> notes;
    std::vector<SkinWeightEditOp> suggested_edits;
    u32 edits_applied = 0;
    f64 analyze_ms = 0.0;
};

struct RigWeightEditParams {
    std::string source_path;
    u32 skin_index = 0;
    std::vector<SkinWeightEditOp> ops;
    std::string out_path;
    bool overwrite = false;
};

struct RigWeightEditResponse {
    bool ok = true;
    std::string out_path;
    u32 ops_applied = 0;
    u32 vertex_count = 0;
    u32 changed_vertices = 0;
    u32 clips = 0;
};

namespace {

constexpr usize kMaxFullIssues = 64;

[[nodiscard]] Result<std::string> run_rig_qa(const McpEngineHooks& hooks, const fs::path& scene_dir, const RigQaParams& p) {
    const auto start = std::chrono::steady_clock::now();
    auto gate_mode = qa_gate::parse_output_mode(p.output_mode);
    if (!gate_mode) return std::unexpected(gate_mode.error());
    if (p.weight_edits.size() > animation::kMaxWeightEditOps) {
        return make_error(ErrorCode::InvalidArgument, "weight_edits holds at most 64 edits.");
    }
    auto loaded = load_rig_source(hooks, scene_dir, p.source_path, p.skin_index);
    if (!loaded) return std::unexpected(loaded.error());
    const auto& skin = loaded->rig.skin;
    if (!p.weight_edits.empty()) {
        auto edited = animation::apply_skin_weight_edits(skin.joints, skin.inverse_bind_matrices, std::move(loaded->mesh),
                                                         p.weight_edits);
        if (!edited) return std::unexpected(edited.error());
        loaded->mesh = std::move(*edited);
    }
    auto report = animation::analyze_rig(skin.joints, skin.inverse_bind_matrices, loaded->mesh,
                                         p.options.value_or(animation::RigQaOptions{}));
    if (!report) return std::unexpected(report.error());
    const animation::RigQaReport& r = *report;
    if (*gate_mode) {
        qa_gate::GateReport g{.passed = r.passed};
        for (const auto& issue : r.issues) g.failures.push_back(rig_gate_failure(issue));
        for (const auto& e : r.suggested_edits) {
            g.suggested_patches.push_back({.op = "add", .path = "/weight_edits/-", .value = glz::raw_json{weight_edit_json(e)}});
        }
        return qa_gate::serialize_gate(std::move(g), p.max_issues);
    }
    RigQaResponse resp{.passed = r.passed, .source = p.source_path, .joint_count = r.joint_count, .vertex_count = r.vertex_count,
                       .stressed_joints = r.stressed_joints, .poses = r.poses, .model_height = r.model_height,
                       .max_twist_volume_loss = r.max_twist_volume_loss, .max_drag_m = r.max_drag_m, .max_spike = r.max_spike,
                       .issue_count = static_cast<u32>(r.issues.size()), .issues = r.issues, .joints = r.joints,
                       .notes = r.notes, .suggested_edits = r.suggested_edits,
                       .edits_applied = static_cast<u32>(p.weight_edits.size())};
    if (resp.issues.size() > kMaxFullIssues) {
        resp.omitted_issues = static_cast<u32>(resp.issues.size() - kMaxFullIssues);
        resp.issues.resize(kMaxFullIssues);
    }
    resp.analyze_ms = since(start);
    return to_json(resp);
}

[[nodiscard]] Result<std::string> run_weight_edit(const McpEngineHooks& hooks, const fs::path& scene_dir,
                                                 const RigWeightEditParams& p) {
    if (p.ops.empty() || p.ops.size() > animation::kMaxWeightEditOps) {
        return make_error(ErrorCode::InvalidArgument, "ops must hold 1..64 weight edits.");
    }
    auto loaded = load_rig_source(hooks, scene_dir, p.source_path, p.skin_index);
    if (!loaded) return std::unexpected(loaded.error());
    auto target = checked_path(hooks, scene_dir, p.out_path, {".gltf", ".glb"}, "out_path");
    if (!target) return std::unexpected(target.error());
    std::error_code ec;
    if (fs::equivalent(*target, loaded->path, ec)) {
        return make_error(ErrorCode::InvalidArgument, "out_path must differ from source_path (the source is never modified).");
    }
    if (!p.overwrite && fs::exists(*target, ec)) {
        return make_error(ErrorCode::AlreadyExists, "out_path exists (set overwrite to replace it): " + p.out_path);
    }
    const auto& skin = loaded->rig.skin;
    auto edited = animation::apply_skin_weight_edits(skin.joints, skin.inverse_bind_matrices, loaded->mesh, p.ops);
    if (!edited) return std::unexpected(edited.error());
    RigWeightEditResponse resp{.vertex_count = static_cast<u32>(edited->positions.size()),
                               .clips = static_cast<u32>(loaded->rig.clips.size())};
    for (usize v = 0; v < edited->positions.size(); ++v) {
        if (edited->weights[v] != loaded->mesh.weights[v] || edited->joints[v] != loaded->mesh.joints[v]) ++resp.changed_vertices;
    }
    animation::GltfRigExport ex{.name = to_utf8(target->stem()), .joints = skin.joints, .inverse_bind = skin.inverse_bind_matrices,
                                .mesh = std::move(*edited), .clips = std::move(loaded->rig.clips),
                                .generator = "YunReal rig.weight_edit"};
    auto bytes = animation::encode_gltf_rig(ex, has_suffix(*target, {".glb"}));
    if (!bytes) return std::unexpected(bytes.error());
    fs::create_directories(target->parent_path(), ec);
    if (ec) return make_error(ErrorCode::IoError, "Failed to create folder for: " + p.out_path, ec.message());
    if (auto w = write_file_atomic(*target, [&](std::ostream& out) { out.write(bytes->data(), static_cast<std::streamsize>(bytes->size())); });
        !w) {
        return std::unexpected(w.error());
    }
    resp.out_path = stored_form(p.out_path, *target, scene_dir);
    resp.ops_applied = static_cast<u32>(p.ops.size());
    return to_json(resp);
}

template <class P, class F>
[[nodiscard]] McpToolHandler handler(const char* tool, std::function<std::filesystem::path()> scene_dir,
                                     const McpEngineHooks& hooks, F run) {
    return [hooks, scene_dir, tool, run](std::string_view params_json) -> Result<std::string> {
        if (auto r = check_request(params_json); !r) return std::unexpected(r.error());
        auto p = parse_params<P>(params_json, tool);
        if (!p) return std::unexpected(p.error());
        return run(hooks, scene_dir(), *p);
    };
}

} // namespace

Result<fs::path> checked_gltf_source(const McpEngineHooks& hooks, const fs::path& scene_dir, const std::string& source_path) {
    auto path = checked_path(hooks, scene_dir, source_path, {".gltf", ".glb"}, "source_path");
    if (!path) return std::unexpected(path.error());
    std::error_code ec;
    const auto size = fs::file_size(*path, ec);
    if (ec || size > kMaxRigSourceBytes) {
        return make_error(ErrorCode::InvalidArgument, "source_path is missing or larger than 64 MiB: " + source_path);
    }
    auto bytes = read_file(*path);
    if (!bytes) return std::unexpected(bytes.error());
    auto uris = gltf_uris(*bytes, has_suffix(*path, {".glb"}));
    if (!uris) return std::unexpected(uris.error());
    if (!uris->empty()) {
        return make_error(ErrorCode::InvalidArgument, "source_path references external files; rig tools read self-contained glTF only.");
    }
    return path;
}

Result<LoadedRig> load_rig_source(const McpEngineHooks& hooks, const fs::path& scene_dir, const std::string& source_path,
                                  u32 skin_index) {
    auto path = checked_gltf_source(hooks, scene_dir, source_path);
    if (!path) return std::unexpected(path.error());
    auto rig = animation::load_gltf_rig(to_utf8(*path), {.skin_index = skin_index});
    if (!rig) return std::unexpected(rig.error());
    if (rig->meshes.empty()) return make_error(ErrorCode::InvalidArgument, "The glTF skin has no skinned mesh: " + source_path);
    if (rig->skin.joints.size() > animation::kMaxRigJoints) {
        return make_error(ErrorCode::InvalidArgument, "The glTF skin has more than 1024 joints.");
    }
    auto merged = animation::merge_skinned_meshes(rig->meshes);
    if (!merged) return std::unexpected(merged.error());
    LoadedRig out{.rig = std::move(*rig), .mesh = std::move(*merged), .path = *path};
    out.rig.meshes.clear();
    return out;
}

std::string weight_edit_json(const SkinWeightEditOp& op) {
    const auto n = [](f64 v) { return std::format("{}", qa_gate::round4(v)); };
    std::string out = R"({"op":")" + op.op + "\"";
    if (!op.bone.empty()) out += R"(,"bone":")" + op.bone + "\"";
    if (op.op == "smooth") {
        if (!op.vertices.empty()) {
            out += R"(,"vertices":[)";
            for (usize i = 0; i < op.vertices.size(); ++i) out += (i ? "," : "") + std::to_string(op.vertices[i]);
            out += "]";
        }
        if (op.center) out += R"(,"center":[)" + n((*op.center)[0]) + "," + n((*op.center)[1]) + "," + n((*op.center)[2]) + "]";
        if (op.radius > 0.0f) out += R"(,"radius":)" + n(op.radius);
        out += R"(,"passes":)" + std::to_string(op.passes);
    }
    // Rounded up so the patch never selects fewer vertices than the analysis meant.
    if (op.op == "isolate") out += R"(,"near_radius":)" + std::format("{}", std::ceil(static_cast<f64>(op.near_radius) * 1e4) / 1e4);
    if (op.op == "falloff") out += R"(,"width":)" + n(op.width);
    return out + "}";
}

qa_gate::GateFailure rig_gate_failure(const animation::RigQaIssue& i) {
    qa_gate::GateFailure f{.code = i.kind, .value = i.value, .limit = i.limit};
    if (i.kind == "candy_wrapper") {
        f.metric = "twist_volume_loss";
        f.target = i.joint + " " + i.pose;
        f.fix = "narrow the blend with a falloff edit (patch)";
    } else if (i.kind == "limb_drag") {
        f.metric = "drag_m";
        f.target = std::format("{} {} drags {} v{} (+{})", i.joint, i.pose, i.other_bone, i.vertex, i.vertex_count);
        f.fix = "isolate the branch weights (patch)";
    } else {
        f.metric = "spike_ratio";
        f.target = std::format("v{} {} ({})", i.vertex, i.joint, i.pose);
        f.fix = "smooth the spike vertices (patch)";
    }
    return f;
}

} // namespace yr::ai_bridge::rig_tools_detail

namespace yr::ai_bridge {

void register_rig_tools(IMcpToolRegistry& registry, const McpEngineHooks& hooks, std::function<std::filesystem::path()> scene_dir) {
    using namespace rig_tools_detail;
    registry.register_tool(
        McpToolInfo{
            .name = "rig.qa",
            .description = "Render-free rig stress test of a skinned .gltf / .glb: bends every joint +-90/120 degrees and "
                           "twists it 90 degrees in memory, reporting candy-wrapper twist volume loss, other branches "
                           "dragged along (weight bleed) and weight spikes. The file is not modified; `weight_edits` are "
                           "applied first and gate patches append to /weight_edits (send \"weight_edits\":[]), re-run to verify.",
            .input_schema_json =
                std::string(R"({"type":"object","properties":{"source_path":{"type":"string"},"skin_index":{"type":"integer","default":0},"weight_edits":{"type":"array","items":)") +
                kWeightEditSchema +
                R"(},"options":{"type":"object","properties":{"bend_deg":{"type":"array","items":{"type":"number"}},"twist_deg":{"type":"number"},"joints":{"type":"array","items":{"type":"string"}},"twist_volume_loss_limit":{"type":"number"},"drag_limit_ratio":{"type":"number"},"near_scale":{"type":"number"},"spike_limit":{"type":"number"},"spike_weight_jump":{"type":"number"},"min_weight":{"type":"number"}}},"output_mode":{"type":"string","enum":["full","gate"],"default":"full"},"max_issues":{"type":"integer","default":8}},"required":["source_path"]})",
        },
        handler<RigQaParams>("rig.qa", scene_dir, hooks, run_rig_qa));
    registry.register_tool(
        McpToolInfo{
            .name = "rig.weight_edit",
            .description = "Applies skin weight edits (smooth spike vertices, isolate a branch, falloff a twist blend) to a "
                           "skinned .gltf / .glb and writes out_path (.glb / .gltf, skeleton and clips kept). Same op "
                           "objects as rig.qa weight_edits / suggested patches. The source is never modified.",
            .input_schema_json =
                std::string(R"({"type":"object","properties":{"source_path":{"type":"string"},"skin_index":{"type":"integer","default":0},"ops":{"type":"array","items":)") +
                kWeightEditSchema +
                R"(},"out_path":{"type":"string"},"overwrite":{"type":"boolean","default":false}},"required":["source_path","ops","out_path"]})",
        },
        handler<RigWeightEditParams>("rig.weight_edit", scene_dir, hooks, run_weight_edit));
    register_character_condition_tool(registry, hooks, scene_dir); // item 208
    register_rig_auto_tool(registry, hooks, std::move(scene_dir));
}

} // namespace yr::ai_bridge
