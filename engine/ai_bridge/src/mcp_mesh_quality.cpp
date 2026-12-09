// mesh.lint QA gate: failures and waiver patches of the mechanical lint, and the `quality`
// render-quality metrics (razor edges, shading pinches, slivers, UV overlap, texel density) folded
// into the lint verdict.

#include "mcp_mesh_internal.hpp"

#include <cmath>

namespace yr::ai_bridge::mesh_tools_detail {

namespace {

/// Request key of each quality defect's limit.
[[nodiscard]] const char* limit_key(std::string_view type) {
    if (type == "razor_edge") return "max_razor_edge_ratio";
    if (type == "shading_pinch") return "max_shading_pinch_count";
    if (type == "sliver") return "max_sliver_ratio";
    if (type == "uv_overlap") return "max_uv_overlap_ratio";
    if (type == "texel_density") return "max_texel_density_cv";
    return nullptr;
}

} // namespace

Result<QualityRun> run_quality(std::span<const asset::QualityMesh> meshes, const glz::raw_json& quality_json,
                               bool tiling_uvs) {
    QualityRun run;
    run.options.check_uv_overlap = !tiling_uvs;
    const std::string_view text = quality_json.str;
    if (!text.empty() && text != "{}") {
        if (auto r = asset::parse_mesh_quality_options(text, run.options); !r) {
            return std::unexpected(r.error());
        }
    }
    auto report = asset::analyze_mesh_quality(meshes, run.options);
    if (!report) {
        return std::unexpected(report.error());
    }
    run.report = std::move(*report);
    return run;
}

std::optional<f64> quality_limit(std::string_view type, const asset::MeshQualityOptions& o) {
    if (type == "razor_edge") return o.max_razor_edge_ratio;
    if (type == "shading_pinch") return static_cast<f64>(o.max_shading_pinch_count);
    if (type == "sliver") return o.max_sliver_ratio;
    if (type == "uv_overlap") return o.max_uv_overlap_ratio;
    if (type == "texel_density") return o.max_texel_density_cv;
    return std::nullopt;
}

std::vector<qa_gate::GatePatchOp> quality_patches(const asset::MeshQualityReport& report) {
    std::vector<qa_gate::GatePatchOp> ops;
    for (const auto& d : report.defects) {
        const char* key = limit_key(d.type);
        if (!key) {
            continue;
        }
        // Rounded up so the waived value passes the same "<=" comparison.
        const f64 waived = d.unit == "count" ? d.value : std::ceil(d.value * 1e4) / 1e4;
        ops.push_back({"add", std::string("/quality/") + key,
                       d.unit == "count" ? qa_gate::raw_value(static_cast<u32>(waived)) : qa_gate::raw_value(waived)});
    }
    return ops;
}

qa_gate::GateFailure gate_failure(const asset::MeshLintDefect& d, const asset::MeshLintOptions& o,
                                               const asset::MeshQualityOptions& q) {
    f64 limit = quality_limit(d.type, q).value_or(0.0);
    std::string metric = d.unit == "m" ? d.type + "_m" : d.type + "_" + d.unit;
    if (d.type == "penetration") {
        limit = o.max_penetration;
    } else if (d.type == "thin_wall") {
        limit = o.min_thickness;
    } else if (d.type == "floating") {
        limit = o.contact_tolerance;
    }
    qa_gate::GateFailure f{.code = d.type, .metric = std::move(metric), .value = d.value, .limit = limit};
    if (!d.part.empty()) {
        f.target = d.other_part.empty() ? d.part : d.part + "/" + d.other_part;
    }
    if (!d.hint.empty()) {
        f.fix = d.hint;
    }
    return f;
}

std::vector<qa_gate::GatePatchOp> waiver_patches(const asset::MeshLintReport& report,
                                                               const std::optional<glz::raw_json>& lint) {
    std::vector<std::array<std::string, 2>> overlaps;
    std::vector<std::string> anchored;
    for (const auto& d : report.defects) {
        if (d.type == "penetration" && !d.part.empty() && !d.other_part.empty()) {
            overlaps.push_back({d.part, d.other_part});
        } else if (d.type == "floating" && !d.part.empty()) {
            anchored.push_back(d.part);
        }
    }
    std::vector<qa_gate::GatePatchOp> ops;
    if (overlaps.empty() && anchored.empty()) {
        return ops;
    }
    glz::generic existing{};
    const bool has_lint = lint && !glz::read_json(existing, lint->str) && existing.is_object();
    const auto has_key = [&](const char* key) {
        return has_lint && existing.get_object().contains(key);
    };
    const auto add = [&](const char* key, const auto& values) {
        if (values.empty()) {
            return;
        }
        if (!has_lint) {
            return; // folded into the single "add /lint" op below
        }
        if (has_key(key)) {
            for (const auto& v : values) {
                ops.push_back({"add", std::string("/lint/") + key + "/-", qa_gate::raw_value(v)});
            }
        } else {
            ops.push_back({"add", std::string("/lint/") + key, qa_gate::raw_value(values)});
        }
    };
    if (!has_lint) {
        std::string body = "{";
        std::string a;
        std::string b;
        if (!overlaps.empty() && !glz::write_json(overlaps, a)) {
            body += R"("allowed_overlaps":)" + a;
        }
        if (!anchored.empty() && !glz::write_json(anchored, b)) {
            body += std::string(body.size() > 1 ? "," : "") + R"("anchored_parts":)" + b;
        }
        ops.push_back({"add", "/lint", glz::raw_json{body + "}"}});
        return ops;
    }
    add("allowed_overlaps", overlaps);
    add("anchored_parts", anchored);
    return ops;
}

} // namespace yr::ai_bridge::mesh_tools_detail
