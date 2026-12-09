// mesh.shape_diff: compares a recipe / .glb silhouette with a reference image without rendering
// (CPU orthographic raster, isotropic auto-alignment). Reads only; the optional diff overlay is
// written atomically to a confined .png that never replaces the reference.

#include "mcp_mesh_internal.hpp"

#include "yunreal/asset/mesh_shape_diff.hpp"

#include <format>
#include <ostream>

namespace yr::ai_bridge::mesh_tools_detail {

namespace shape_diff_detail {

/// Largest reference image read (bytes, and pixels per side).
inline constexpr std::uintmax_t kMaxReferenceBytes = 32u * 1024u * 1024u;
inline constexpr u32 kMaxReferenceSide = 8192;

struct ShapeDiffParams {
    std::optional<glz::raw_json> recipe;
    std::optional<std::string> recipe_path;
    std::optional<std::string> glb_path;
    std::string reference_path;
    std::string view = "front";
    std::string bg_mode = "alpha";
    u32 bg_tolerance = 32;
    u32 slices = 8;
    u32 resolution = 256;
    f64 slice_tolerance_pct = 10.0;
    f64 min_iou = 0.9;
    f64 max_aspect_err_pct = 5.0;
    std::optional<std::string> diff_overlay_out;
    bool overwrite = false;
    std::string output_mode = "full";
    u32 max_issues = qa_gate::kDefaultMaxIssues;
};

struct ShapeDiffResponse {
    bool passed = false;
    std::string source; ///< "recipe" | "glb"
    std::string view;
    f64 silhouette_iou = 0.0;
    f64 contour_chamfer_px = 0.0;
    f64 aspect_ratio_err_pct = 0.0;
    f64 mesh_aspect = 0.0;
    f64 ref_aspect = 0.0;
    f64 global_scale_x_hint = 1.0;
    std::vector<asset::ShapeSlice> slice_errors;
    asset::ShapeAlignment align;
    u32 work_width = 0;
    u32 work_height = 0;
    std::optional<std::string> overlay_path;
    f64 build_ms = 0.0;
    f64 diff_ms = 0.0;
    f64 total_ms = 0.0;
};

[[nodiscard]] bool slice_ok(const asset::ShapeSlice& s) { return s.status == "ok" || s.status == "empty"; }

[[nodiscard]] std::string slice_fix(const asset::ShapeSlice& s) {
    if (s.status == "missing") {
        return "add geometry: the reference has a shape in this band";
    }
    if (s.status == "extra") {
        return "remove geometry: the reference is empty in this band";
    }
    return std::format("scale x by {:.3f} and move {:+.3f} m in this band", s.scale_x_hint, s.offset_x_m);
}

[[nodiscard]] Result<asset::SilhouetteMask> load_reference(const McpEngineHooks& hooks, const fs::path& scene_dir,
                                                           const ShapeDiffParams& p, fs::path& resolved) {
    auto path = checked_path(hooks, scene_dir, p.reference_path, {".png"}, "reference_path");
    if (!path) {
        return std::unexpected(path.error());
    }
    resolved = *path;
    std::error_code ec;
    const auto size = fs::file_size(*path, ec);
    if (ec || size > kMaxReferenceBytes) {
        return make_error(ErrorCode::InvalidArgument, "reference_path is missing or larger than 32 MiB.");
    }
    auto image = asset::load_image_rgba8(to_utf8(*path));
    if (!image) {
        return std::unexpected(image.error());
    }
    if (image->width > kMaxReferenceSide || image->height > kMaxReferenceSide) {
        return make_error(ErrorCode::InvalidArgument, "The reference image is larger than 8192 pixels per side.");
    }
    auto mode = asset::parse_background_mode(p.bg_mode);
    if (!mode) {
        return std::unexpected(mode.error());
    }
    if (p.bg_tolerance > 255) {
        return make_error(ErrorCode::InvalidArgument, "bg_tolerance must be 0..255.");
    }
    return asset::reference_mask(*image, *mode, static_cast<u8>(p.bg_tolerance));
}

[[nodiscard]] Result<std::string> write_overlay(const McpEngineHooks& hooks, const fs::path& scene_dir,
                                                const ShapeDiffParams& p, const fs::path& reference,
                                                const asset::ShapeDiffResult& diff) {
    auto target = checked_path(hooks, scene_dir, *p.diff_overlay_out, {".png"}, "diff_overlay_out");
    if (!target) {
        return std::unexpected(target.error());
    }
    std::error_code ec;
    if (fs::equivalent(*target, reference, ec)) {
        return make_error(ErrorCode::InvalidArgument, "diff_overlay_out must not replace reference_path.");
    }
    if (!p.overwrite && fs::exists(*target, ec)) {
        return make_error(ErrorCode::AlreadyExists,
                          "diff_overlay_out exists (set overwrite to replace it): " + *p.diff_overlay_out);
    }
    auto png = asset::encode_png_rgba8(asset::shape_diff_overlay(diff));
    if (!png) {
        return std::unexpected(png.error());
    }
    fs::create_directories(target->parent_path(), ec);
    if (ec) {
        return make_error(ErrorCode::IoError, "Failed to create folder for: " + *p.diff_overlay_out, ec.message());
    }
    if (auto r = write_file_atomic(*target,
                                   [&](std::ostream& out) {
                                       out.write(reinterpret_cast<const char*>(png->data()),
                                                 static_cast<std::streamsize>(png->size()));
                                   });
        !r) {
        return std::unexpected(r.error());
    }
    return stored_form(*p.diff_overlay_out, *target, scene_dir);
}

[[nodiscard]] Result<std::string> shape_diff(const McpEngineHooks& hooks, const fs::path& scene_dir,
                                             const ShapeDiffParams& p) {
    const auto start = std::chrono::steady_clock::now();
    auto gate_mode = qa_gate::parse_output_mode(p.output_mode);
    if (!gate_mode) {
        return std::unexpected(gate_mode.error());
    }
    auto view = asset::parse_shape_view(p.view);
    if (!view) {
        return std::unexpected(view.error());
    }
    if (!(p.min_iou >= 0.0 && p.min_iou <= 1.0) || !(p.max_aspect_err_pct >= 0.0 && p.max_aspect_err_pct <= 1000.0)) {
        return make_error(ErrorCode::InvalidArgument, "min_iou must be 0..1 and max_aspect_err_pct 0..1000.");
    }
    ShapeDiffResponse resp;
    std::vector<asset::PartMesh> parts;
    if (p.glb_path) {
        if (p.recipe || p.recipe_path) {
            return make_error(ErrorCode::InvalidArgument, "Give one of recipe, recipe_path or glb_path.");
        }
        auto path = checked_path(hooks, scene_dir, *p.glb_path, {".glb"}, "glb_path");
        if (!path) {
            return std::unexpected(path.error());
        }
        u64 triangles = 0;
        auto loaded = glb_parts(*path, triangles);
        if (!loaded) {
            return std::unexpected(loaded.error());
        }
        parts = std::move(*loaded);
        resp.source = "glb";
    } else {
        auto model = build_model(hooks, scene_dir, p.recipe, p.recipe_path, std::nullopt);
        if (!model) {
            return std::unexpected(model.error());
        }
        parts = std::move(model->parts);
        resp.build_ms = model->build_ms;
        resp.source = "recipe";
    }
    fs::path reference;
    auto mask = load_reference(hooks, scene_dir, p, reference);
    if (!mask) {
        return std::unexpected(mask.error());
    }
    auto diff = asset::diff_shape(parts, *mask,
                                  {.view = *view, .slices = p.slices, .resolution = p.resolution,
                                   .slice_tolerance_pct = p.slice_tolerance_pct});
    if (!diff) {
        return std::unexpected(diff.error());
    }
    const asset::ShapeDiffReport& r = diff->report;
    resp.passed = r.silhouette_iou >= p.min_iou && r.aspect_ratio_err_pct <= p.max_aspect_err_pct &&
                  std::ranges::all_of(r.slice_errors, slice_ok);
    if (p.diff_overlay_out) {
        auto written = write_overlay(hooks, scene_dir, p, reference, *diff);
        if (!written) {
            return std::unexpected(written.error());
        }
        resp.overlay_path = std::move(*written);
    }
    if (*gate_mode) {
        qa_gate::GateReport g{.passed = resp.passed};
        if (r.silhouette_iou < p.min_iou) {
            g.failures.push_back({.code = "low_iou", .metric = "silhouette_iou", .value = r.silhouette_iou,
                                  .limit = p.min_iou, .target = r.view,
                                  .fix = std::format("align mode {}; see slice failures", r.align.mode)});
        }
        if (r.aspect_ratio_err_pct > p.max_aspect_err_pct) {
            g.failures.push_back({.code = "aspect_ratio", .metric = "aspect_ratio_err_pct",
                                  .value = r.aspect_ratio_err_pct, .limit = p.max_aspect_err_pct, .target = r.view,
                                  .fix = std::format("mesh w/h {:.3f} vs reference {:.3f}", r.mesh_aspect, r.ref_aspect)});
        }
        if (r.global_scale_x_hint != 1.0) {
            g.failures.push_back({.code = "stretched", .metric = "global_scale_x_hint", .value = r.global_scale_x_hint,
                                  .limit = 1.0, .target = r.view,
                                  .fix = std::format("scale the whole mesh's view x by {:.3f}", r.global_scale_x_hint)});
        }
        for (const auto& s : r.slice_errors) {
            if (!slice_ok(s)) {
                g.failures.push_back({.code = s.status, .metric = "slice_width_err_pct", .value = s.width_err_pct,
                                      .limit = p.slice_tolerance_pct,
                                      .target = std::format("slice {} (y {:.2f}-{:.2f})", s.index, s.y_top, s.y_bottom),
                                      .fix = slice_fix(s)});
            }
        }
        return qa_gate::serialize_gate(std::move(g), p.max_issues);
    }
    resp.view = r.view;
    resp.silhouette_iou = r.silhouette_iou;
    resp.contour_chamfer_px = r.contour_chamfer_px;
    resp.aspect_ratio_err_pct = r.aspect_ratio_err_pct;
    resp.mesh_aspect = r.mesh_aspect;
    resp.ref_aspect = r.ref_aspect;
    resp.global_scale_x_hint = r.global_scale_x_hint;
    resp.slice_errors = r.slice_errors;
    resp.align = r.align;
    resp.work_width = r.work_width;
    resp.work_height = r.work_height;
    resp.diff_ms = r.diff_ms;
    resp.total_ms = since(start);
    return to_json(resp);
}

} // namespace shape_diff_detail

void register_shape_diff_tool(IMcpToolRegistry& registry, const McpEngineHooks& hooks,
                              std::function<std::filesystem::path()> scene_dir) {
    registry.register_tool(
        McpToolInfo{
            .name = "mesh.shape_diff",
            .description =
                "Compares the silhouette of a recipe / .glb (front, side or top orthographic view, "
                "no GPU) with a reference .png (alpha or corner-color background), auto-aligned with "
                "one scale: silhouette_iou, contour_chamfer_px, aspect_ratio_err_pct and per-slice "
                "width errors with scale / offset hints. Read-only; diff_overlay_out writes a "
                "4-color overlay .png.",
            .input_schema_json = R"({"type":"object","properties":{"recipe":{"type":"object"},"recipe_path":{"type":"string"},"glb_path":{"type":"string"},"reference_path":{"type":"string"},"view":{"type":"string","enum":["front","side","top"],"default":"front"},"bg_mode":{"type":"string","enum":["alpha","corner_color"],"default":"alpha"},"bg_tolerance":{"type":"integer","default":32},"slices":{"type":"integer","default":8},"resolution":{"type":"integer","default":256},"slice_tolerance_pct":{"type":"number","default":10},"min_iou":{"type":"number","default":0.9},"max_aspect_err_pct":{"type":"number","default":5},"diff_overlay_out":{"type":"string"},"overwrite":{"type":"boolean","default":false},"output_mode":{"type":"string","enum":["full","gate"],"default":"full"},"max_issues":{"type":"integer","default":8}},"required":["reference_path"]})",
        },
        [hooks, scene_dir](std::string_view params_json) -> Result<std::string> {
            if (auto r = check_request(params_json); !r) {
                return std::unexpected(r.error());
            }
            auto p = parse_params<shape_diff_detail::ShapeDiffParams>(params_json, "mesh.shape_diff");
            if (!p) {
                return std::unexpected(p.error());
            }
            return shape_diff_detail::shape_diff(hooks, scene_dir(), *p);
        });
}

} // namespace yr::ai_bridge::mesh_tools_detail
