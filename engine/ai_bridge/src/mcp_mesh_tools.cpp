// mesh.generate / mesh.lint: an AI agent builds watertight hard-surface props from a clean-room
// JSON operation tree and gets a mechanical lint (penetration, thin wall, floating, detached
// parts) back. Paths use the asset tools' policy: confined, links resolved, .json / .glb only,
// atomic writes.

#include "mcp_asset_internal.hpp"
#include "qa_gate.hpp"

#include "yunreal/asset/mesh_loader.hpp"
#include "yunreal/asset/mesh_recipe.hpp"

#include <chrono>
#include <ostream>

namespace yr::ai_bridge {

namespace mesh_tools_detail {

using namespace asset_tools_detail;

/// Largest .glb mesh.lint reads back.
inline constexpr std::uintmax_t kMaxLintGlbBytes = 64u * 1024u * 1024u;

struct MeshGenerateParams {
    std::optional<glz::raw_json> recipe;
    std::optional<std::string> recipe_path;
    std::string output_path;
    bool strict = false;
    bool overwrite = false;
    std::optional<glz::raw_json> lint;
};

struct MeshLintParams {
    std::optional<glz::raw_json> recipe;
    std::optional<std::string> recipe_path;
    std::optional<std::string> glb_path;
    std::optional<glz::raw_json> lint;
    std::string output_mode = "full"; ///< "gate": short verdict, <= 1800 bytes
    bool compact = false;             ///< full mode without hint texts and part lists
    u32 max_issues = qa_gate::kDefaultMaxIssues;
};

struct MeshGenerateResponse {
    bool ok = true;        ///< no lint defects
    bool exported = false; ///< false: strict refused, or nothing written
    std::string path;      ///< scene-relative .glb
    bool strict = false;
    u32 part_count = 0;
    u32 mesh_count = 0;
    u64 triangle_count = 0;
    u64 vertex_count = 0;
    u64 bytes = 0;
    f64 build_ms = 0.0;
    f64 lint_ms = 0.0;
    f64 export_ms = 0.0;
    f64 total_ms = 0.0;
    std::vector<std::string> skipped_parts;
    asset::MeshLintReport lint;
};

struct MeshLintResponse {
    bool ok = true;
    std::string source; ///< "recipe" | "glb"
    u32 part_count = 0;
    u64 triangle_count = 0;
    f64 build_ms = 0.0;
    f64 total_ms = 0.0;
    asset::MeshLintReport lint;
};

[[nodiscard]] f64 since(std::chrono::steady_clock::time_point start) {
    return std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now() - start).count();
}

[[nodiscard]] qa_gate::GateFailure gate_failure(const asset::MeshLintDefect& d, const asset::MeshLintOptions& o) {
    f64 limit = 0.0;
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

/// Structured patches of the mesh.lint request that waive an intended defect: an allowed overlap
/// pair (penetration) or an anchored part (floating). Merged into the request's own lint options.
[[nodiscard]] std::vector<qa_gate::GatePatchOp> waiver_patches(const asset::MeshLintReport& report,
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

/// The recipe text, inline (an object) or from a confined .json file, within the byte limit.
[[nodiscard]] Result<std::string> recipe_text(const McpEngineHooks& hooks, const fs::path& scene_dir,
                                              const std::optional<glz::raw_json>& inline_recipe,
                                              const std::optional<std::string>& recipe_path,
                                              const asset::MeshRecipeLimits& limits) {
    if (inline_recipe.has_value() == recipe_path.has_value()) {
        return make_error(ErrorCode::InvalidArgument, "Give exactly one of recipe or recipe_path.");
    }
    if (inline_recipe) {
        return inline_recipe->str;
    }
    auto path = checked_path(hooks, scene_dir, *recipe_path, {".json"}, "recipe_path");
    if (!path) {
        return std::unexpected(path.error());
    }
    std::error_code ec;
    const auto size = fs::file_size(*path, ec);
    if (ec || size > limits.max_json_bytes) {
        return make_error(ErrorCode::InvalidArgument, "recipe_path is missing or larger than " +
                                                          std::to_string(limits.max_json_bytes) + " bytes.");
    }
    return read_file(*path);
}

[[nodiscard]] Result<asset::MeshRecipeModel> build_model(const McpEngineHooks& hooks,
                                                         const fs::path& scene_dir,
                                                         const std::optional<glz::raw_json>& recipe,
                                                         const std::optional<std::string>& recipe_path,
                                                         const std::optional<glz::raw_json>& lint) {
    const asset::MeshRecipeLimits limits{};
    auto text = recipe_text(hooks, scene_dir, recipe, recipe_path, limits);
    if (!text) {
        return std::unexpected(text.error());
    }
    auto model = asset::build_mesh_recipe(*text, limits);
    if (!model) {
        return std::unexpected(model.error());
    }
    if (lint) {
        if (auto r = asset::parse_mesh_lint_options(lint->str, model->lint); !r) {
            return std::unexpected(r.error());
        }
    }
    return model;
}

/// One welded part per placed glTF mesh, in world space.
[[nodiscard]] Result<std::vector<asset::PartMesh>> glb_parts(const fs::path& path, u64& triangles) {
    std::error_code ec;
    const auto size = fs::file_size(path, ec);
    if (ec || size > kMaxLintGlbBytes) {
        return make_error(ErrorCode::InvalidArgument, "glb_path is missing or larger than 64 MiB.");
    }
    // Self-contained files only: an external buffer / image URI could read outside the roots.
    auto bytes = read_file(path);
    if (!bytes) {
        return std::unexpected(bytes.error());
    }
    auto uris = gltf_uris(*bytes, true);
    if (!uris) {
        return std::unexpected(uris.error());
    }
    if (!uris->empty()) {
        return make_error(ErrorCode::InvalidArgument,
                          "glb_path references external files; mesh.lint reads self-contained .glb only.");
    }
    auto scene = asset::load_gltf_scene(to_utf8(path));
    if (!scene) {
        return std::unexpected(scene.error());
    }
    std::vector<asset::MeshInstance> instances = scene->instances;
    if (instances.empty()) {
        for (u32 i = 0; i < scene->meshes.size(); ++i) {
            instances.push_back({.mesh_index = i});
        }
    }
    if (instances.size() > asset::MeshRecipeLimits{}.max_parts * 2u) {
        return make_error(ErrorCode::InvalidArgument, "The .glb places too many meshes to lint.");
    }
    std::vector<asset::PartMesh> parts;
    std::map<std::string, u32> seen;
    for (const auto& inst : instances) {
        if (inst.mesh_index >= scene->meshes.size()) {
            continue;
        }
        const auto& mesh = scene->meshes[inst.mesh_index];
        const auto& m = inst.world;
        std::vector<std::array<f32, 3>> positions;
        positions.reserve(mesh.vertices.size());
        for (const auto& v : mesh.vertices) {
            const auto& p = v.position;
            positions.push_back({m[0] * p[0] + m[4] * p[1] + m[8] * p[2] + m[12],
                                 m[1] * p[0] + m[5] * p[1] + m[9] * p[2] + m[13],
                                 m[2] * p[0] + m[6] * p[1] + m[10] * p[2] + m[14]});
        }
        std::string name = mesh.name.empty() ? "mesh" + std::to_string(inst.mesh_index) : mesh.name;
        if (const u32 n = seen[name]++; n > 0) {
            name += "#" + std::to_string(n);
        }
        triangles += mesh.indices.size() / 3;
        parts.push_back(asset::weld_part(std::move(name), positions, mesh.indices));
    }
    return parts;
}

[[nodiscard]] Result<std::string> generate(const McpEngineHooks& hooks, const fs::path& scene_dir,
                                           const MeshGenerateParams& p) {
    const auto start = std::chrono::steady_clock::now();
    auto target = checked_path(hooks, scene_dir, p.output_path, {".glb"}, "output_path");
    if (!target) {
        return std::unexpected(target.error());
    }
    std::error_code ec;
    if (!p.overwrite && fs::exists(*target, ec)) {
        return make_error(ErrorCode::AlreadyExists,
                          "output_path exists (set overwrite to replace it): " + p.output_path);
    }
    auto model = build_model(hooks, scene_dir, p.recipe, p.recipe_path, p.lint);
    if (!model) {
        return std::unexpected(model.error());
    }
    auto report = asset::lint_parts(model->parts, model->lint, asset::MeshRecipeLimits{}.max_parts);
    if (!report) {
        return std::unexpected(report.error());
    }
    MeshGenerateResponse resp{.ok = report->ok,
                              .path = stored_form(p.output_path, *target, scene_dir),
                              .strict = p.strict,
                              .part_count = static_cast<u32>(model->parts.size()),
                              .build_ms = model->build_ms,
                              .lint_ms = report->lint_ms,
                              .lint = std::move(*report)};
    if (p.strict && !resp.ok) {
        resp.total_ms = since(start);
        return to_json(resp);
    }
    const auto export_start = std::chrono::steady_clock::now();
    auto glb = asset::write_recipe_glb(*model, asset::MeshRecipeLimits{}.max_output_bytes);
    if (!glb) {
        return std::unexpected(glb.error());
    }
    fs::create_directories(target->parent_path(), ec);
    if (ec) {
        return make_error(ErrorCode::IoError, "Failed to create folder for: " + p.output_path, ec.message());
    }
    // write_file_atomic writes a sibling temp file and removes it on any failure.
    if (auto r = write_file_atomic(*target,
                                   [&](std::ostream& out) {
                                       out.write(reinterpret_cast<const char*>(glb->bytes.data()),
                                                 static_cast<std::streamsize>(glb->bytes.size()));
                                   });
        !r) {
        return std::unexpected(r.error());
    }
    resp.exported = true;
    resp.mesh_count = glb->mesh_count;
    resp.triangle_count = glb->triangle_count;
    resp.vertex_count = glb->vertex_count;
    resp.bytes = glb->bytes.size();
    resp.skipped_parts = std::move(glb->skipped_parts);
    resp.export_ms = since(export_start);
    resp.total_ms = since(start);
    return to_json(resp);
}

[[nodiscard]] Result<std::string> lint(const McpEngineHooks& hooks, const fs::path& scene_dir,
                                       const MeshLintParams& p) {
    const auto start = std::chrono::steady_clock::now();
    MeshLintResponse resp;
    std::vector<asset::PartMesh> parts;
    asset::MeshLintOptions options;
    if (p.glb_path) {
        if (p.recipe || p.recipe_path) {
            return make_error(ErrorCode::InvalidArgument, "Give one of recipe, recipe_path or glb_path.");
        }
        auto path = checked_path(hooks, scene_dir, *p.glb_path, {".glb"}, "glb_path");
        if (!path) {
            return std::unexpected(path.error());
        }
        auto loaded = glb_parts(*path, resp.triangle_count);
        if (!loaded) {
            return std::unexpected(loaded.error());
        }
        parts = std::move(*loaded);
        if (p.lint) {
            if (auto r = asset::parse_mesh_lint_options(p.lint->str, options); !r) {
                return std::unexpected(r.error());
            }
        }
        resp.source = "glb";
    } else {
        auto model = build_model(hooks, scene_dir, p.recipe, p.recipe_path, p.lint);
        if (!model) {
            return std::unexpected(model.error());
        }
        parts = std::move(model->parts);
        options = std::move(model->lint);
        resp.build_ms = model->build_ms;
        for (const auto& part : parts) {
            resp.triangle_count += part.indices.size() / 3;
        }
        resp.source = "recipe";
    }
    auto report = asset::lint_parts(parts, options, asset::MeshRecipeLimits{}.max_parts * 2u);
    if (!report) {
        return std::unexpected(report.error());
    }
    auto gate_mode = qa_gate::parse_output_mode(p.output_mode);
    if (!gate_mode) {
        return std::unexpected(gate_mode.error());
    }
    if (*gate_mode) {
        qa_gate::GateReport g;
        g.passed = report->ok;
        for (const auto& d : report->defects) {
            g.failures.push_back(gate_failure(d, options));
        }
        g.suggested_patches = waiver_patches(*report, p.lint);
        return qa_gate::serialize_gate(std::move(g), p.max_issues);
    }
    resp.ok = report->ok;
    resp.part_count = report->part_count;
    resp.lint = std::move(*report);
    if (p.compact) {
        resp.lint.grounded_parts.clear();
        for (auto& d : resp.lint.defects) {
            d.hint.clear();
            d.parts.clear();
        }
    }
    resp.total_ms = since(start);
    return to_json(resp);
}

/// Refuses oversized or deeply nested requests before glaze parses them.
[[nodiscard]] Result<void> check_request(std::string_view params_json) {
    const asset::MeshRecipeLimits limits{};
    if (params_json.size() > limits.max_json_bytes + 65536u) {
        return make_error(ErrorCode::InvalidArgument, "mesh request is too large.");
    }
    if (asset::json_nesting_depth(params_json) > 2u * limits.max_depth + 16u) {
        return make_error(ErrorCode::InvalidArgument, "mesh request is nested too deeply.");
    }
    return {};
}

} // namespace mesh_tools_detail

void register_mesh_tools(IMcpToolRegistry& registry,
                         const McpEngineHooks& hooks,
                         std::function<std::filesystem::path()> scene_dir) {
    using namespace mesh_tools_detail;
    registry.register_tool(
        McpToolInfo{
            .name = "mesh.generate",
            .description =
                "Builds a watertight hard-surface .glb from a JSON operation tree (parts of box / "
                "cylinder / cone / sphere, translate / rotate(deg) / scale, union / difference / "
                "intersection; meters, +Y up) and lints it: non-manifold, penetration, thin wall, "
                "floating and detached parts. strict refuses to export when the lint finds defects. "
                "Relative paths are relative to the scene folder.",
            .input_schema_json = R"({"type":"object","properties":{"recipe":{"type":"object"},"recipe_path":{"type":"string"},"output_path":{"type":"string"},"strict":{"type":"boolean","default":false},"overwrite":{"type":"boolean","default":false},"lint":{"type":"object","properties":{"ground_y":{"type":"number"},"require_ground":{"type":"boolean"},"single_assembly":{"type":"boolean"},"contact_tolerance":{"type":"number"},"max_penetration":{"type":"number"},"min_thickness":{"type":"number"},"allowed_overlaps":{"type":"array"},"anchored_parts":{"type":"array"}},"additionalProperties":false}},"required":["output_path"]})",
        },
        [hooks, scene_dir](std::string_view params_json) -> Result<std::string> {
            if (auto r = check_request(params_json); !r) {
                return std::unexpected(r.error());
            }
            auto p = parse_params<MeshGenerateParams>(params_json, "mesh.generate");
            if (!p) {
                return std::unexpected(p.error());
            }
            auto result = generate(hooks, scene_dir(), *p);
            if (result && hooks.on_live_sync) {
                hooks.on_live_sync("mesh.generate", *result);
            }
            return result;
        });

    registry.register_tool(
        McpToolInfo{
            .name = "mesh.lint",
            .description =
                "Lints a JSON operation tree (recipe / recipe_path) or the meshes of a .glb "
                "(glb_path) without writing anything: returns defects {type, part, other_part, "
                "value, unit, hint, parts} for non_manifold, empty_volume, penetration, thin_wall, "
                "floating and disconnected.",
            .input_schema_json = R"({"type":"object","properties":{"recipe":{"type":"object"},"recipe_path":{"type":"string"},"glb_path":{"type":"string"},"lint":{"type":"object"},"output_mode":{"type":"string","enum":["full","gate"],"default":"full"},"compact":{"type":"boolean","default":false},"max_issues":{"type":"integer","default":8}}})",
        },
        [hooks, scene_dir](std::string_view params_json) -> Result<std::string> {
            if (auto r = check_request(params_json); !r) {
                return std::unexpected(r.error());
            }
            auto p = parse_params<MeshLintParams>(params_json, "mesh.lint");
            if (!p) {
                return std::unexpected(p.error());
            }
            return lint(hooks, scene_dir(), *p);
        });
}

} // namespace yr::ai_bridge
