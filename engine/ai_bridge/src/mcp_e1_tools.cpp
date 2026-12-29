// Item 211 (Phase E1): mesh.optimize (meshoptimizer analysis / automatic LODs / meshlets / codec on
// one glTF, optional .yrscene cache and LOD GLBs) and noise.generate (FastNoise Lite grid, stats,
// optional grayscale PNG). Both only read their inputs and write the files they are asked for.

#include "mcp_asset_internal.hpp"

#include "yunreal/asset/image_io.hpp"
#include "yunreal/asset/mesh_codec.hpp"
#include "yunreal/asset/mesh_optimize.hpp"
#include "yunreal/core/noise.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <format>

namespace yr::ai_bridge {

namespace e1_detail {

using namespace asset_tools_detail;
using Clock = std::chrono::steady_clock;

[[nodiscard]] f64 ms_since(Clock::time_point t0) { return std::chrono::duration<f64, std::milli>(Clock::now() - t0).count(); }

[[nodiscard]] f64 median(std::vector<f64> v) {
    if (v.empty()) return 0.0;
    std::ranges::sort(v);
    return v[v.size() / 2];
}

[[nodiscard]] Result<void> write_bytes(const fs::path& p, std::span<const u8> b) {
    std::error_code ec;
    fs::create_directories(p.parent_path(), ec);
    return write_file_atomic(p, [&](std::ostream& out) {
        out.write(reinterpret_cast<const char*>(b.data()), static_cast<std::streamsize>(b.size()));
    });
}

struct MeshOptimizeParams {
    std::string source_path;
    std::array<f32, 2> ratios{0.5f, 0.25f};
    f32 max_error = 0.0f; ///< > 0: per-mesh LOD error cap in bounding radius units (AutoLodDesc::max_error)
    u32 runs = 5;
    std::string cache_path;  ///< optional .yrscene (lossless, or quantized with quantize_cache)
    bool quantize_cache = false;
    std::string lod_glb_dir; ///< optional: <stem>_lod1.glb / <stem>_lod2.glb
    bool quality = false;    ///< generate_quality_lods (own vertices) instead of index-only LODs
    f32 normal_weight = 1.0f;
    f32 uv_weight = 1.0f;
    f32 crease_deg = 40.0f;
    bool protect_creases = true;
    bool lock_border = false;
    bool prune = true;
    std::array<f32, 2> max_errors{0.01f, 0.024f}; ///< quality mode: LOD1 / LOD2 caps, bounding radius units
};

struct MeshOptimizeMesh {
    std::string name;
    u64 vertices = 0;
    u64 triangles = 0;
    asset::MeshOrderStats file_order;   ///< as stored in the glTF
    asset::MeshOrderStats loader_order; ///< after the engine loader (cache + overdraw + fetch)
    f32 bounding_radius = 0.0f;
    std::vector<asset::AutoLodLevel> lods;
    asset::MeshletStats meshlets;
    asset::MeshletStats meshlets_optimized;
    asset::MeshCodecStats lossless;
    asset::MeshCodecStats quantized;
};

struct MeshOptimizeResponse {
    std::string source_path;
    std::vector<MeshOptimizeMesh> meshes;
    u64 raw_bytes = 0;
    u64 lossless_bytes = 0;
    u64 quantized_bytes = 0;
    f32 lossless_ratio = 0.0f;
    f32 quantized_ratio = 0.0f;
    f64 decode_lossless_ms = 0.0;  ///< all meshes, median of runs (1 thread)
    f64 decode_quantized_ms = 0.0;
    f64 decode_lossless_gbps = 0.0; ///< decoded engine bytes (raw_bytes) per second
    f64 decode_quantized_gbps = 0.0;
    f64 gltf_load_ms = 0.0;         ///< load_gltf_scene, median
    f64 scene_decode_ms = 0.0;      ///< lossless .yrscene decode from memory, median
    f64 cache_file_load_ms = 0.0;   ///< read_scene_cache(cache_path), median (when written)
    f64 lod_ms = 0.0;
    std::vector<std::vector<asset::AutoLodLevel>> quality_lods; ///< per mesh, with quality
    std::vector<std::string> written;
};

Result<std::string> mesh_optimize(const McpEngineHooks& hooks, const fs::path& scene_dir, const MeshOptimizeParams& p) {
    auto src = tool_paths::confine(hooks, from_utf8(p.source_path), scene_dir, base_dir(scene_dir));
    if (!src) return std::unexpected(src.error());
    if (!has_suffix(*src, {".glb", ".gltf"})) return make_error(ErrorCode::InvalidArgument, "mesh.optimize reads .glb / .gltf.");
    const u32 runs = std::clamp<u32>(p.runs, 1u, 20u);
    MeshOptimizeResponse resp{.source_path = p.source_path};
    std::vector<f64> t;
    Result<asset::SceneAsset> loaded = make_error(ErrorCode::NotFound, "not loaded");
    for (u32 i = 0; i < runs; ++i) {
        const auto t0 = Clock::now();
        loaded = asset::load_gltf_scene(to_utf8(*src));
        t.push_back(ms_since(t0));
        if (!loaded) return std::unexpected(loaded.error());
    }
    resp.gltf_load_ms = median(t);
    auto raw = asset::load_gltf_scene(to_utf8(*src), {.optimize = false});
    if (!raw) return std::unexpected(raw.error());
    const asset::SceneAsset& scene = *loaded;
    std::vector<asset::AutoLodResult> lods;
    std::vector<std::vector<u8>> blobs_lossless, blobs_quantized;
    const auto tl = Clock::now();
    for (usize i = 0; i < scene.meshes.size(); ++i) {
        const asset::MeshAsset& m = scene.meshes[i];
        MeshOptimizeMesh out{.name = m.name, .vertices = m.vertices.size(), .triangles = m.indices.size() / 3};
        if (i < raw->meshes.size()) out.file_order = asset::analyze_mesh_order(raw->meshes[i]);
        out.loader_order = asset::analyze_mesh_order(m);
        lods.push_back(asset::generate_auto_lods(m, {.ratios = p.ratios, .max_error = p.max_error}));
        out.bounding_radius = lods.back().bounding_radius;
        out.lods = lods.back().levels;
        out.meshlets = asset::analyze_meshlets(m);
        out.meshlets_optimized = asset::analyze_meshlets(m, {.optimize = true});
        auto a = asset::encode_mesh(m, {}, &out.lossless);
        auto b = asset::encode_mesh(m, {.quantize = true}, &out.quantized);
        if (!a || !b) return std::unexpected(!a ? a.error() : b.error());
        blobs_lossless.push_back(std::move(*a));
        blobs_quantized.push_back(std::move(*b));
        resp.raw_bytes += out.lossless.raw_bytes;
        resp.lossless_bytes += out.lossless.encoded_bytes;
        resp.quantized_bytes += out.quantized.encoded_bytes;
        resp.meshes.push_back(std::move(out));
    }
    resp.lod_ms = ms_since(tl);
    if (resp.raw_bytes) {
        resp.lossless_ratio = static_cast<f32>(static_cast<f64>(resp.lossless_bytes) / static_cast<f64>(resp.raw_bytes));
        resp.quantized_ratio = static_cast<f32>(static_cast<f64>(resp.quantized_bytes) / static_cast<f64>(resp.raw_bytes));
    }
    const auto time_decode = [&](const std::vector<std::vector<u8>>& blobs) -> Result<f64> {
        std::vector<f64> ts;
        for (u32 i = 0; i < runs; ++i) {
            const auto t0 = Clock::now();
            for (const auto& b : blobs) {
                auto m = asset::decode_mesh(b);
                if (!m) return std::unexpected(m.error());
            }
            ts.push_back(ms_since(t0));
        }
        return median(ts);
    };
    auto dl = time_decode(blobs_lossless);
    auto dq = time_decode(blobs_quantized);
    if (!dl || !dq) return std::unexpected(!dl ? dl.error() : dq.error());
    resp.decode_lossless_ms = *dl;
    resp.decode_quantized_ms = *dq;
    const auto gbps = [&](f64 ms) { return ms > 0.0 ? static_cast<f64>(resp.raw_bytes) / (ms * 1e-3) / 1e9 : 0.0; };
    resp.decode_lossless_gbps = gbps(*dl);
    resp.decode_quantized_gbps = gbps(*dq);
    auto scene_blob = asset::encode_scene(scene);
    if (!scene_blob) return std::unexpected(scene_blob.error());
    t.clear();
    for (u32 i = 0; i < runs; ++i) {
        const auto t0 = Clock::now();
        auto s = asset::decode_scene(*scene_blob);
        t.push_back(ms_since(t0));
        if (!s) return std::unexpected(s.error());
    }
    resp.scene_decode_ms = median(t);

    if (!p.cache_path.empty()) {
        auto dst = tool_paths::confine(hooks, from_utf8(p.cache_path), scene_dir, base_dir(scene_dir));
        if (!dst) return std::unexpected(dst.error());
        if (!has_suffix(*dst, {".yrscene"})) return make_error(ErrorCode::InvalidArgument, "cache_path must end with .yrscene.");
        if (auto w = asset::write_scene_cache(to_utf8(*dst), scene, {.quantize = p.quantize_cache}); !w) return std::unexpected(w.error());
        resp.written.push_back(to_utf8(*dst));
        t.clear();
        for (u32 i = 0; i < runs; ++i) {
            const auto t0 = Clock::now();
            auto s = asset::read_scene_cache(to_utf8(*dst));
            t.push_back(ms_since(t0));
            if (!s) return std::unexpected(s.error());
        }
        resp.cache_file_load_ms = median(t);
    }
    std::array<asset::SceneAsset, asset::kMeshLodCount> quality_scenes;
    if (p.quality) {
        quality_scenes.fill(scene);
        for (usize i = 0; i < scene.meshes.size(); ++i) {
            asset::QualityLods q = asset::generate_quality_lods(
                scene.meshes[i], {.ratios = p.ratios, .max_error = p.max_errors, .normal_weight = p.normal_weight,
                                  .uv_weight = p.uv_weight, .crease_deg = p.crease_deg, .protect_creases = p.protect_creases,
                                  .lock_border = p.lock_border, .prune = p.prune});
            resp.quality_lods.emplace_back(q.levels.begin(), q.levels.end());
            for (usize l = 0; l < q.meshes.size(); ++l) quality_scenes[l + 1].meshes[i] = std::move(q.meshes[l]);
        }
    }
    if (!p.lod_glb_dir.empty()) {
        auto dir = tool_paths::confine(hooks, from_utf8(p.lod_glb_dir), scene_dir, base_dir(scene_dir));
        if (!dir) return std::unexpected(dir.error());
        const std::string stem = to_utf8(src->stem());
        for (u32 level = 0; level < asset::kMeshLodCount; ++level) {
            auto glb = asset::encode_scene_glb(p.quality ? quality_scenes[level] : asset::make_lod_scene(scene, lods, level));
            if (!glb) return std::unexpected(glb.error());
            const fs::path out = *dir / from_utf8(stem + "_lod" + std::to_string(level) + ".glb");
            if (auto w = write_bytes(out, *glb); !w) return std::unexpected(w.error());
            resp.written.push_back(to_utf8(out));
        }
    }
    return to_json(resp);
}

struct NoiseGenerateParams {
    i32 seed = 1337;
    f32 frequency = 0.01f;
    std::string type = "opensimplex2";
    std::string fractal = "none";
    i32 octaves = 3;
    f32 lacunarity = 2.0f;
    f32 gain = 0.5f;
    f32 weighted_strength = 0.0f;
    f32 ping_pong_strength = 2.0f;
    std::string cellular_distance = "euclidean_sq";
    std::string cellular_return = "distance";
    f32 cellular_jitter = 1.0f;
    u32 width = 256;
    u32 height = 256;
    std::array<f32, 2> origin{0.0f, 0.0f};
    f32 step = 1.0f;
    u32 threads = 1;
    u32 runs = 1;
    std::string png_path;
};

struct NoiseGenerateResponse {
    u32 width = 0;
    u32 height = 0;
    f32 min = 0.0f;
    f32 max = 0.0f;
    f64 mean = 0.0;
    f64 stddev = 0.0;
    std::string hash; ///< FNV-1a 64 of the f32 bits, hex
    f64 ms = 0.0;     ///< median of runs
    u32 threads = 1;
    std::string png_path;
};

Result<std::string> noise_generate(const McpEngineHooks& hooks, const fs::path& scene_dir, const NoiseGenerateParams& p) {
    if (p.width == 0 || p.height == 0 || p.width > 8192 || p.height > 8192) {
        return make_error(ErrorCode::InvalidArgument, "noise.generate width / height must be 1..8192.");
    }
    noise::NoiseDesc d{.seed = p.seed, .frequency = p.frequency, .octaves = p.octaves, .lacunarity = p.lacunarity,
                       .gain = p.gain, .weighted_strength = p.weighted_strength, .ping_pong_strength = p.ping_pong_strength,
                       .cellular_jitter = p.cellular_jitter};
    auto ty = noise::parse_noise_type(p.type);
    auto fr = noise::parse_fractal_type(p.fractal);
    auto cd = noise::parse_cellular_distance(p.cellular_distance);
    auto cr = noise::parse_cellular_return(p.cellular_return);
    if (!ty) return std::unexpected(ty.error());
    if (!fr) return std::unexpected(fr.error());
    if (!cd) return std::unexpected(cd.error());
    if (!cr) return std::unexpected(cr.error());
    d.type = *ty;
    d.fractal = *fr;
    d.cellular_distance = *cd;
    d.cellular_return = *cr;
    const noise::NoiseGrid grid{.width = p.width, .height = p.height, .origin = p.origin, .step = p.step};
    std::vector<f32> values(usize{p.width} * p.height);
    std::vector<f64> t;
    for (u32 i = 0; i < std::clamp<u32>(p.runs, 1u, 20u); ++i) {
        const auto t0 = Clock::now();
        if (auto r = noise::fill_noise_2d(d, grid, values, std::clamp<u32>(p.threads, 1u, 64u)); !r) return std::unexpected(r.error());
        t.push_back(ms_since(t0));
    }
    const noise::NoiseMapStats s = noise::noise_map_stats(values);
    NoiseGenerateResponse resp{.width = p.width, .height = p.height, .min = s.min, .max = s.max, .mean = s.mean,
                               .stddev = s.stddev, .hash = std::format("{:016x}", s.hash), .ms = median(t),
                               .threads = std::clamp<u32>(p.threads, 1u, 64u)};
    if (!p.png_path.empty()) {
        auto dst = tool_paths::confine(hooks, from_utf8(p.png_path), scene_dir, base_dir(scene_dir));
        if (!dst) return std::unexpected(dst.error());
        if (!has_suffix(*dst, {".png"})) return make_error(ErrorCode::InvalidArgument, "png_path must end with .png.");
        asset::ImageRgba8 img{.width = p.width, .height = p.height};
        img.pixels.resize(values.size() * 4);
        for (usize i = 0; i < values.size(); ++i) {
            const u8 g = static_cast<u8>(std::lround(std::clamp((values[i] + 1.0f) * 0.5f, 0.0f, 1.0f) * 255.0f));
            img.pixels[i * 4] = img.pixels[i * 4 + 1] = img.pixels[i * 4 + 2] = g;
            img.pixels[i * 4 + 3] = 255;
        }
        auto png = asset::encode_png_rgba8(img);
        if (!png) return std::unexpected(png.error());
        if (auto w = write_bytes(*dst, *png); !w) return std::unexpected(w.error());
        resp.png_path = to_utf8(*dst);
    }
    return to_json(resp);
}

} // namespace e1_detail

void register_e1_tools(IMcpToolRegistry& registry, const McpEngineHooks& hooks,
                       std::function<std::filesystem::path()> scene_dir) {
    using namespace e1_detail;
    registry.register_tool(
        McpToolInfo{
            .name = "mesh.optimize",
            .description =
                "Item 211 meshoptimizer report for one .glb / .gltf (read only unless asked to write): per mesh vertex "
                "cache ACMR / ATVR, overdraw and overfetch in file order and after the engine loader, attribute-aware "
                "automatic LODs at `ratios` (default 50% / 25%) with meshopt and independently measured error (bounding "
                "radius units), meshlet count / size / normal-cone rejection rate with and without meshlet "
                "optimization, vertex + index codec sizes (lossless and 16-bit quantized) with decode time, and glTF "
                "load vs .yrscene decode time (`runs` medians). max_error > 0 caps each LOD's error (bounding radius "
                "units) instead of forcing the ratio. cache_path writes a .yrscene (the runtime's "
                "YR_MESH_CACHE_DIR format); lod_glb_dir writes <stem>_lod0/1/2.glb. "
                "quality builds LODs with their own vertices for assets that lose their shape: welds, protects UV seams "
                "and creases, moves positions / normals / UVs together and stops at max_errors (bounding radius units); "
                "store them as glTF MSFT_lod nodes and the loader uses them instead of its load-time LODs.",
            .input_schema_json =
                R"({"type":"object","properties":{"source_path":{"type":"string"},"ratios":{"type":"array","items":{"type":"number","exclusiveMinimum":0,"maximum":1},"minItems":2,"maxItems":2},"max_error":{"type":"number","minimum":0,"default":0},"runs":{"type":"integer","minimum":1,"maximum":20,"default":5},"cache_path":{"type":"string"},"quantize_cache":{"type":"boolean","default":false},"lod_glb_dir":{"type":"string"},"quality":{"type":"boolean","default":false},"normal_weight":{"type":"number","minimum":0,"default":1},"uv_weight":{"type":"number","minimum":0,"default":1},"crease_deg":{"type":"number","minimum":0,"maximum":180,"default":40},"protect_creases":{"type":"boolean","default":true},"lock_border":{"type":"boolean","default":false},"prune":{"type":"boolean","default":true},"max_errors":{"type":"array","items":{"type":"number","exclusiveMinimum":0},"minItems":2,"maxItems":2}},"required":["source_path"]})",
        },
        [hooks, scene_dir](std::string_view params_json) -> Result<std::string> {
            auto p = parse_params<MeshOptimizeParams>(params_json, "mesh.optimize");
            if (!p) return std::unexpected(p.error());
            return mesh_optimize(hooks, scene_dir(), *p);
        });
    registry.register_tool(
        McpToolInfo{
            .name = "noise.generate",
            .description =
                "Item 211 FastNoise Lite (v1.1.1, MIT) 2D grid: type opensimplex2 | opensimplex2s | cellular | perlin | "
                "value_cubic | value, fractal none | fbm | ridged | ping_pong with octaves / lacunarity / gain / "
                "weighted_strength / ping_pong_strength, cellular distance / return / jitter, seed, frequency; samples "
                "origin + (x, y) * step. Returns min / max / mean / stddev, an FNV-1a hash of the values (determinism) and "
                "the median ms of `runs` on `threads`; png_path writes the grid as grayscale (-1 black .. 1 white).",
            .input_schema_json =
                R"({"type":"object","properties":{"seed":{"type":"integer","default":1337},"frequency":{"type":"number","exclusiveMinimum":0,"default":0.01},"type":{"type":"string","enum":["opensimplex2","opensimplex2s","cellular","perlin","value_cubic","value"],"default":"opensimplex2"},"fractal":{"type":"string","enum":["none","fbm","ridged","ping_pong"],"default":"none"},"octaves":{"type":"integer","minimum":1,"maximum":16,"default":3},"lacunarity":{"type":"number","default":2},"gain":{"type":"number","default":0.5},"weighted_strength":{"type":"number","default":0},"ping_pong_strength":{"type":"number","default":2},"cellular_distance":{"type":"string","enum":["euclidean","euclidean_sq","manhattan","hybrid"],"default":"euclidean_sq"},"cellular_return":{"type":"string","enum":["cell_value","distance","distance2","distance2_add","distance2_sub","distance2_mul","distance2_div"],"default":"distance"},"cellular_jitter":{"type":"number","default":1},"width":{"type":"integer","minimum":1,"maximum":8192,"default":256},"height":{"type":"integer","minimum":1,"maximum":8192,"default":256},"origin":{"type":"array","items":{"type":"number"},"minItems":2,"maxItems":2},"step":{"type":"number","default":1},"threads":{"type":"integer","minimum":1,"maximum":64,"default":1},"runs":{"type":"integer","minimum":1,"maximum":20,"default":1},"png_path":{"type":"string"}}})",
        },
        [hooks, scene_dir](std::string_view params_json) -> Result<std::string> {
            auto p = parse_params<NoiseGenerateParams>(params_json, "noise.generate");
            if (!p) return std::unexpected(p.error());
            return noise_generate(hooks, scene_dir(), *p);
        });
}

} // namespace yr::ai_bridge
