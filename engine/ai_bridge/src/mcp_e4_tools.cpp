// Item 214 (Phase E4): material.graph_bake (procedural material graph -> CPU bake -> PNG maps,
// preview GLB, provenance, Asset Conditioner; optional GPU bake through the runtime hook compared
// with the CPU bake), vfx.convert_efkefc (partial .efkefc -> VFX recipe converter) and
// vfx.effekseer_status (Effekseer runtime statistics, runtime hook).

#include "mcp_asset_internal.hpp"

#include "yunreal/asset/efkefc_convert.hpp"
#include "yunreal/asset/material_graph.hpp"

#include <algorithm>
#include <chrono>
#include <format>
#include <thread>

namespace yr::ai_bridge {

namespace e4_detail {

using namespace asset_tools_detail;
using Clock = std::chrono::steady_clock;

struct GraphBakeParams {
    std::string graph_path;  ///< .json (yr.matgraph) or .ptex (Material Maker graph subset)
    std::string output_dir;  ///< empty = no files (timing / seam / hash only)
    std::string name;
    u32 size = 0;            ///< 0 = graph size
    u32 threads = 0;         ///< 0 = hardware concurrency
    u32 runs = 1;
    bool gpu = false;
    bool condition = true;
    std::string slang_path;  ///< optional: writes the generated Slang compute source (.slang)
};

struct GraphBakeResponse {
    std::string name;
    std::string source_format;
    u32 size = 0;
    u32 nodes = 0;
    std::string graph_hash;
    std::string maps_hash;
    f64 cpu_ms = 0.0;        ///< median of runs
    u32 threads = 0;
    asset::MatSeamStats albedo_seam;
    asset::MatSeamStats height_seam;
    std::vector<std::string> warnings;
    glz::raw_json export_report{"null"};
    glz::raw_json gpu{"null"};
};

struct GpuBakeRequest {
    std::string graph_path;
    u32 size = 0;
};

Result<std::string> graph_bake(const McpEngineHooks& hooks, const fs::path& scene_dir, const GraphBakeParams& p) {
    auto src = tool_paths::confine(hooks, from_utf8(p.graph_path), scene_dir, base_dir(scene_dir));
    if (!src) return std::unexpected(src.error());
    if (!has_suffix(*src, {".json", ".ptex"})) return make_error(ErrorCode::InvalidArgument, "graph_path must end with .json or .ptex.");
    auto graph = asset::load_material_graph(to_utf8(*src));
    if (!graph) return std::unexpected(graph.error());
    const u32 size = p.size != 0 ? p.size : graph->size;
    if (size == 0 || size > 4096) return make_error(ErrorCode::InvalidArgument, "material.graph_bake size must be 1..4096.");
    const u32 threads = p.threads != 0 ? std::min(p.threads, 64u) : std::max(1u, std::thread::hardware_concurrency());
    std::vector<f64> times;
    Result<asset::MatBakeMaps> maps = make_error(ErrorCode::Unknown, "not baked");
    for (u32 i = 0; i < std::clamp(p.runs, 1u, 20u); ++i) {
        const auto t0 = Clock::now();
        maps = asset::bake_material_graph(*graph, size, threads);
        if (!maps) return std::unexpected(maps.error());
        times.push_back(std::chrono::duration<f64, std::milli>(Clock::now() - t0).count());
    }
    std::ranges::sort(times);
    GraphBakeResponse resp{.name = p.name.empty() ? graph->name : p.name, .source_format = graph->source_format,
                           .size = size, .nodes = static_cast<u32>(graph->nodes.size()),
                           .graph_hash = std::format("{:016x}", graph->hash), .cpu_ms = times[times.size() / 2],
                           .threads = threads, .warnings = graph->warnings};
    resp.albedo_seam = asset::material_seam_delta_e(maps->albedo, size);
    std::vector<std::array<f32, 3>> h(maps->height.size());
    for (usize i = 0; i < h.size(); ++i) h[i] = {maps->height[i], maps->height[i], maps->height[i]};
    resp.height_seam = asset::material_seam_delta_e(h, size);
    if (!p.output_dir.empty()) {
        auto dst = tool_paths::confine(hooks, from_utf8(p.output_dir), scene_dir, base_dir(scene_dir));
        if (!dst) return std::unexpected(dst.error());
        auto rep = asset::export_material_bake(*graph, *maps, {.output_dir = to_utf8(*dst), .name = resp.name,
                                                               .source_path = p.graph_path, .run_conditioner = p.condition});
        if (!rep) return std::unexpected(rep.error());
        resp.maps_hash = std::format("{:016x}", rep->maps_hash);
        resp.export_report.str = asset::to_json(*rep);
    }
    if (!p.slang_path.empty()) {
        auto dst = tool_paths::confine(hooks, from_utf8(p.slang_path), scene_dir, base_dir(scene_dir));
        if (!dst) return std::unexpected(dst.error());
        if (!has_suffix(*dst, {".slang"})) return make_error(ErrorCode::InvalidArgument, "slang_path must end with .slang.");
        const std::string src_text = asset::material_graph_slang_source(*graph);
        std::error_code ec;
        fs::create_directories(dst->parent_path(), ec);
        if (auto w = write_file_atomic(*dst, [&](std::ostream& out) { out << src_text; }); !w) return std::unexpected(w.error());
    }
    if (p.gpu) {
        if (!hooks.material_bake_gpu) return make_error(ErrorCode::UnsupportedFeature, "material.graph_bake gpu needs a live renderer.");
        std::string req;
        const GpuBakeRequest r{.graph_path = to_utf8(*src), .size = size};
        if (glz::write_json(r, req)) return make_error(ErrorCode::Unknown, "material.graph_bake: request serialization failed");
        auto g = hooks.material_bake_gpu(req);
        if (!g) return std::unexpected(g.error());
        resp.gpu.str = std::move(*g);
    }
    return to_json(resp);
}

struct ConvertEfkefcParams {
    std::string source_path; ///< .efkefc (editor data chunk required)
    std::string output_path; ///< .yun.vfx.json; empty = report only
    std::string name;        ///< recipe name; empty = file stem
};

struct ConvertEfkefcResponse {
    std::string output_path;
    glz::raw_json report{"null"};
};

Result<std::string> convert_efkefc(const McpEngineHooks& hooks, const fs::path& scene_dir, const ConvertEfkefcParams& p) {
    auto src = tool_paths::confine(hooks, from_utf8(p.source_path), scene_dir, base_dir(scene_dir));
    if (!src) return std::unexpected(src.error());
    if (!has_suffix(*src, {".efkefc"})) return make_error(ErrorCode::InvalidArgument, "source_path must end with .efkefc.");
    auto file = asset::load_efkefc(to_utf8(*src));
    if (!file) return std::unexpected(file.error());
    std::string name = p.name.empty() ? to_utf8(src->stem()) : p.name;
    auto conv = asset::convert_efkefc_to_vfx_recipe(*file, name);
    if (!conv) return std::unexpected(conv.error());
    ConvertEfkefcResponse resp;
    if (!p.output_path.empty()) {
        auto dst = tool_paths::confine(hooks, from_utf8(p.output_path), scene_dir, base_dir(scene_dir));
        if (!dst) return std::unexpected(dst.error());
        if (!has_suffix(*dst, {".vfx.json"})) return make_error(ErrorCode::InvalidArgument, "output_path must end with .vfx.json.");
        std::error_code ec;
        fs::create_directories(dst->parent_path(), ec);
        if (auto w = write_file_atomic(*dst, [&](std::ostream& out) { out << conv->recipe_json; }); !w) return std::unexpected(w.error());
        resp.output_path = to_utf8(*dst);
    }
    resp.report.str = asset::to_json(conv->report);
    return to_json(resp);
}

} // namespace e4_detail

void register_e4_tools(IMcpToolRegistry& registry, const McpEngineHooks& hooks,
                       std::function<std::filesystem::path()> scene_dir) {
    using namespace e4_detail;
    registry.register_tool(
        McpToolInfo{
            .name = "material.graph_bake",
            .description =
                "Item 214 procedural material graph bake. graph_path is a yr.matgraph .json or a Material Maker .ptex "
                "(supported node subset, approximations reported in warnings). Bakes tileable albedo / normal / "
                "metallic / roughness / AO / height / opacity at `size` on `threads` (median ms of `runs`) and reports "
                "the CIELAB dE76 tile-seam excess of albedo and height. output_dir writes PNG maps, a preview 1 m "
                "plane GLB, provenance and (condition) the Asset Conditioner report. gpu compiles the graph to Slang, "
                "bakes it on the GPU and compares with the CPU bake (max / mean abs diff, values over 1/255). slang_path writes the "
                "generated Slang source.",
            .input_schema_json =
                R"({"type":"object","properties":{"graph_path":{"type":"string"},"output_dir":{"type":"string"},"name":{"type":"string"},"size":{"type":"integer","minimum":0,"maximum":4096,"default":0},"threads":{"type":"integer","minimum":0,"maximum":64,"default":0},"runs":{"type":"integer","minimum":1,"maximum":20,"default":1},"gpu":{"type":"boolean","default":false},"condition":{"type":"boolean","default":true},"slang_path":{"type":"string"}},"required":["graph_path"]})",
        },
        [hooks, scene_dir](std::string_view params_json) -> Result<std::string> {
            auto p = parse_params<GraphBakeParams>(params_json, "material.graph_bake");
            if (!p) return std::unexpected(p.error());
            return graph_bake(hooks, scene_dir(), *p);
        });
    registry.register_tool(
        McpToolInfo{
            .name = "vfx.convert_efkefc",
            .description =
                "Item 214 partial Effekseer converter (fallback path): reads the editor data of an .efkefc (EDIT chunk) and "
                "writes an engine VFX recipe (.yun.vfx.json, schema v0): sprite nodes -> sprite layers, ribbon / track "
                "nodes -> ribbon layers (life, spawn rate -> count, PVA position / velocity / gravity -> emitter / forces, "
                "scale / width, colour easing, alpha / additive blend, emissive scaling). The report lists per layer the "
                "estimated live instance count and every field that could not be carried (parent motion, textures, curves).",
            .input_schema_json =
                R"({"type":"object","properties":{"source_path":{"type":"string"},"output_path":{"type":"string"},"name":{"type":"string"}},"required":["source_path"]})",
        },
        [hooks, scene_dir](std::string_view params_json) -> Result<std::string> {
            auto p = parse_params<ConvertEfkefcParams>(params_json, "vfx.convert_efkefc");
            if (!p) return std::unexpected(p.error());
            return convert_efkefc(hooks, scene_dir(), *p);
        });
    registry.register_tool(
        McpToolInfo{
            .name = "vfx.effekseer_status",
            .description =
                "Item 214 Effekseer (MIT) runtime spike statistics: available (built with YR_ENABLE_EFFEKSEER), "
                "initialized, playing handles, live instances, loaded effects, LLGI pipelines created, draw calls / "
                "vertices, CPU update / record / load ms of the last frame, Effekseer heap bytes (now / peak) and "
                "frames drawn. The GPU time is the 'effekseer_draw' pass of render.profile_frame.",
            .input_schema_json = R"({"type":"object","properties":{}})",
        },
        [hooks](std::string_view params_json) -> Result<std::string> {
            if (!hooks.effekseer_status) return std::string(R"({"available":false,"initialized":false})");
            return hooks.effekseer_status(params_json);
        });
}

} // namespace yr::ai_bridge
