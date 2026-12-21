// Item 214 (Phase E4): material graph -> Slang compute source. Two functions per node (function
// form `n<i>(uv)` and local form `m<i>(uv, inputs)`, see emit_node), the same expressions as material_graph_eval.cpp; generator data
// (noise seeds and means, scratch segments, spots) is embedded as literals by prepare_material_graph
// so both evaluators use identical constants.

#include "material_graph_internal.hpp"

#include <format>
#include <string>

namespace yr::asset {

namespace {

[[nodiscard]] std::string f(f32 v) {
    return std::format("{:.9g}", v) + (std::format("{:.9g}", v).find_first_of(".e") == std::string::npos ? ".0" : "");
}

/// Input `port` of `n`: `n<j>(uv)` in a function-form node (re-evaluated at that uv), the
/// precomputed `i<port>` argument in a local-form node; `fallback` when unconnected.
[[nodiscard]] std::string arg(const MatGraphNode& n, usize port, std::string_view fallback, bool local) {
    if (port < n.inputs.size() && n.inputs[port] >= 0) return local ? std::format("i{}", port) : std::format("n{}(uv)", n.inputs[port]);
    return std::string(fallback);
}

/// Generator tables (scratch segments, spots) as global constant arrays.
void emit_tables(std::string& s, const detail::MatPrepared& prep, usize i) {
    if (!prep.segments[i].empty()) {
        s += std::format("static const float4 kA{}[{}] = {{\n", i, prep.segments[i].size());
        for (const auto& g : prep.segments[i]) s += std::format("    float4({}, {}, {}, {}),\n", f(g.c[0]), f(g.c[1]), f(g.d[0]), f(g.d[1]));
        s += std::format("}};\nstatic const float3 kB{}[{}] = {{\n", i, prep.segments[i].size());
        for (const auto& g : prep.segments[i]) s += std::format("    float3({}, {}, {}),\n", f(g.half_length), f(g.half_width), f(g.strength));
        s += "};\n\n";
    }
    if (!prep.spots[i].empty()) {
        s += std::format("static const float4 kS{}[{}] = {{\n", i, prep.spots[i].size());
        for (const auto& p : prep.spots[i]) s += std::format("    float4({}, {}, {}, {}),\n", f(p.c[0]), f(p.c[1]), f(p.radius), f(p.strength));
        s += "};\n\n";
    }
}

/// Function form `float4 n<i>(float2 uv)` re-evaluates the inputs at uv (used under Warp / Normal,
/// which sample other uvs); local form `float4 m<i>(float2 uv, float4 i0, float4 i1, float4 i2)`
/// takes the inputs already evaluated at uv, so the entry point evaluates every node once per texel
/// (as the CPU interpreter's per-texel cache does) instead of once per consumer.
void emit_node(std::string& s, const MatGraph& g, const detail::MatPrepared& prep, usize i, bool local) {
    const MatGraphNode& n = g.nodes[i];
    const MatNodeParams& q = n.params;
    const auto connected = [&](usize p) { return p < n.inputs.size() && n.inputs[p] >= 0; };
    if (local) {
        s += std::format("float4 m{}(float2 uv, float4 i0, float4 i1, float4 i2) {{\n", i);
    } else {
        s += std::format("float4 n{}(float2 uv) {{\n", i);
    }
    switch (n.type) {
    case MatNodeType::Constant:
        s += std::format("    return float4({}, {}, {}, {});\n", f(q.value[0]), f(q.value[1]), f(q.value[2]), f(q.value[3]));
        break;
    case MatNodeType::Noise:
        // One shared tile_noise() body for every noise node keeps the SPIR-V (and the pipeline
        // compile) small: FastNoise Lite's fnlGetNoise2D is instantiated four times in total.
        s += std::format("    return grey(tile_noise({}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, {}, uv));\n", prep.noise_seed[i], q.noise_type,
                         q.fractal, q.octaves, f(q.lacunarity), f(q.gain), q.cellular_distance, q.cellular_return, f(q.cellular_jitter),
                         f(q.frequency), f(q.tile ? prep.noise_mean[i] : 0.0f), q.tile ? 1 : 0);
        break;
    case MatNodeType::Scratches: {
        const usize count = prep.segments[i].size();
        s += std::format("    float best = 0.0;\n    for (int k = 0; k < {}; ++k) {{\n", count);
        s += std::format("        const float4 A = kA{0}[k];\n        const float3 B = kB{0}[k];\n", i);
        s += "        float2 qq = uv - A.xy;\n        qq -= floor(qq + 0.5);\n"
             "        const float t = clamp(qq.x * A.z + qq.y * A.w, -B.x, B.x);\n"
             "        const float2 e = qq - t * A.zw;\n        const float dist = sqrt(e.x * e.x + e.y * e.y);\n"
             "        const float val = B.z * (1.0 - sstep(0.0, B.y, dist)) * (1.0 - sstep(0.6 * B.x, B.x, abs(t)));\n"
             "        best = max(best, val);\n    }\n    return grey(best);\n";
        break;
    }
    case MatNodeType::Spots: {
        const usize count = prep.spots[i].size();
        s += std::format("    float best = 0.0;\n    for (int k = 0; k < {}; ++k) {{\n", count);
        s += std::format("        const float4 S = kS{}[k];\n", i);
        s += "        float2 qq = uv - S.xy;\n        qq -= floor(qq + 0.5);\n        const float d = sqrt(qq.x * qq.x + qq.y * qq.y);\n";
        s += std::format("        const float disc = 1.0 - sstep(S.z * (1.0 - {}), S.z, d);\n", f(q.width));
        s += "        const float rim = sstep(0.6 * S.z, 0.95 * S.z, d);\n";
        s += std::format("        best = max(best, S.w * disc * ((1.0 - {0}) + {0} * rim));\n    }}\n    return grey(best);\n", f(q.ring));
        break;
    }
    case MatNodeType::Warp:
        if (!connected(0)) {
            s += "    return grey(0.0);\n";
            break;
        }
        s += std::format("    const float dx = {}.x;\n", arg(n, 1, "grey(0.5)", local));
        s += std::format("    const float dy = {};\n", connected(2) ? arg(n, 2, "grey(0.5)", local) + ".x" : std::string("dx"));
        s += std::format("    return n{}(wrap2(uv + {} * 2.0 * float2(dx - 0.5, dy - 0.5)));\n", n.inputs[0], f(q.strength));
        break;
    case MatNodeType::Levels:
        s += std::format("    float4 x = {};\n", arg(n, 0, "grey(0.0)", local));
        s += std::format("    x.rgb = {} + ({} - {}) * pow(saturate((x.rgb - {}) / ({} - {})), {});\n    return x;\n", f(q.out_min), f(q.out_max),
                         f(q.out_min), f(q.in_min), f(q.in_max), f(q.in_min), f(q.gamma));
        break;
    case MatNodeType::Smoothstep:
        s += std::format("    float4 x = {};\n", arg(n, 0, "grey(0.0)", local));
        s += std::format("    x.r = sstep({0}, {1}, x.r); x.g = sstep({0}, {1}, x.g); x.b = sstep({0}, {1}, x.b);\n    return x;\n", f(q.in_min), f(q.in_max));
        break;
    case MatNodeType::Blend: {
        s += std::format("    const float4 a = {};\n    const float4 b = {};\n", arg(n, 0, "float4(0.0, 0.0, 0.0, 1.0)", local), arg(n, 1, "float4(1.0, 1.0, 1.0, 1.0)", local));
        s += std::format("    const float m = {} * {};\n", connected(2) ? arg(n, 2, "grey(1.0)", local) + ".x" : std::string("1.0"), f(q.amount));
        static constexpr std::array<std::string_view, 8> kExpr{
            "b.rgb", "a.rgb * b.rgb", "a.rgb + b.rgb", "a.rgb - b.rgb", "1.0 - (1.0 - a.rgb) * (1.0 - b.rgb)", "max(a.rgb, b.rgb)",
            "min(a.rgb, b.rgb)", "overlay3(a.rgb, b.rgb)"};
        s += std::format("    const float3 fr = {};\n    return float4(a.rgb + (fr - a.rgb) * m, a.a);\n", kExpr[static_cast<usize>(q.mode)]);
        break;
    }
    case MatNodeType::Invert:
        s += std::format("    float4 x = {};\n    x.rgb = 1.0 - x.rgb;\n    return x;\n", arg(n, 0, "grey(0.0)", local));
        break;
    case MatNodeType::Colorize: {
        const auto& gr = q.gradient;
        s += std::format("    const float x = {}.x;\n", arg(n, 0, "grey(0.0)", local));
        const auto col = [&](usize k) { return std::format("float4({}, {}, {}, {})", f(gr[k][1]), f(gr[k][2]), f(gr[k][3]), f(gr[k][4])); };
        s += std::format("    if (x <= {}) return {};\n", f(gr.front()[0]), col(0));
        for (usize k = 1; k < gr.size(); ++k) {
            s += std::format("    if (x < {}) return lerp({}, {}, (x - {}) / {});\n", f(gr[k][0]), col(k - 1), col(k), f(gr[k - 1][0]),
                             f(std::max(gr[k][0] - gr[k - 1][0], 1e-6f)));
        }
        s += std::format("    return {};\n", col(gr.size() - 1));
        break;
    }
    case MatNodeType::Normal:
        if (!connected(0)) {
            s += "    return float4(0.5, 0.5, 1.0, 1.0);\n";
            break;
        }
        s += "    const float t = 1.0 / float(dims.x);\n";
        s += std::format("    const float dhdu = (n{0}(wrap2(uv + float2(t, 0.0))).x - n{0}(wrap2(uv - float2(t, 0.0))).x) / (2.0 * t);\n", n.inputs[0]);
        s += std::format("    const float dhdv = (n{0}(wrap2(uv + float2(0.0, t))).x - n{0}(wrap2(uv - float2(0.0, t))).x) / (2.0 * t);\n", n.inputs[0]);
        s += std::format("    const float nx = -{0} * dhdu;\n    const float ny = {0} * dhdv;\n", f(q.strength));
        s += "    const float inv = 1.0 / sqrt(nx * nx + ny * ny + 1.0);\n";
        s += "    return float4(nx * inv * 0.5 + 0.5, ny * inv * 0.5 + 0.5, inv * 0.5 + 0.5, 1.0);\n";
        break;
    case MatNodeType::Output:
        s += "    return float4(0.0, 0.0, 0.0, 0.0);\n";
        break;
    }
    s += "}\n\n";
}

} // namespace

std::string material_graph_slang_source(const MatGraph& graph) {
    const detail::MatPrepared prep = detail::prepare_material_graph(graph);
    std::string s;
    s += "// Generated by yr::asset::material_graph_slang_source (item 214). Graph: " + graph.name + "\n";
    s += "#include \"FastNoiseLite.hlsl\"\n\n";
    s += "[[vk::binding(0, 0)]] cbuffer MatBakeConstants { int4 dims; };\n";
    s += "[[vk::binding(1, 0)]] RWStructuredBuffer<float> g_out;\n\n";
    s += "static const float kPi = 3.14159274;\n";
    s += "float4 grey(float v) { return float4(v, v, v, 1.0); }\n";
    s += "float sstep(float e0, float e1, float x) { const float t = saturate((x - e0) / (e1 - e0)); return t * t * (3.0 - 2.0 * t); }\n";
    s += "float2 wrap2(float2 p) { return p - floor(p); }\n";
    // [noinline] + a [loop] over the four tile images: FastNoise Lite's large fnlGetNoise2D body
    // exists once in the SPIR-V instead of once per call site (5 MB of SPIR-V and minutes of
    // pipeline compile for a 15-node graph otherwise).
    s += "[noinline]\nfloat tile_noise(int seed, int type, int fractal, int octaves, float lac, float gain, int cdist, int cret, float jit,\n"
         "                 float p, float m, int tile, float2 uv) {\n"
         "    fnl_state st = fnlCreateState(seed);\n"
         "    st.frequency = 1.0; st.noise_type = type; st.fractal_type = fractal; st.octaves = octaves;\n"
         "    st.lacunarity = lac; st.gain = gain; st.cellular_distance_func = cdist; st.cellular_return_type = cret; st.cellular_jitter_mod = jit;\n"
         "    const float x = uv.x * p;\n    const float y = uv.y * p;\n"
         "    const float ax = 0.5 * kPi * uv.x;\n    const float ay = 0.5 * kPi * uv.y;\n"
         "    const float cx = cos(ax), sx = sin(ax), cy = cos(ay), sy = sin(ay);\n"
         "    const int images = tile != 0 ? 4 : 1;\n"
         "    float nn = 0.0;\n"
         "    [loop] for (int k = 0; k < images; ++k) {\n"
         "        const float ox = (k & 1) != 0 ? p : 0.0;\n        const float oy = (k & 2) != 0 ? p : 0.0;\n"
         "        const float w = ((k & 1) != 0 ? sx : cx) * ((k & 2) != 0 ? sy : cy);\n"
         "        const float v = fnlGetNoise2D(st, x - ox, y - oy);\n"
         "        if (tile == 0) return 0.5 + 0.5 * v;\n"
         "        nn += w * (v - m);\n    }\n"
         "    return 0.5 + 0.5 * (m + nn);\n}\n";
    s += "float3 overlay3(float3 a, float3 b) { return float3(a.x < 0.5 ? 2.0 * a.x * b.x : 1.0 - 2.0 * (1.0 - a.x) * (1.0 - b.x),"
         " a.y < 0.5 ? 2.0 * a.y * b.y : 1.0 - 2.0 * (1.0 - a.y) * (1.0 - b.y), a.z < 0.5 ? 2.0 * a.z * b.z : 1.0 - 2.0 * (1.0 - a.z) * (1.0 - b.z)); }\n\n";
    for (usize i = 0; i < graph.nodes.size(); ++i) emit_tables(s, prep, i);
    for (usize i = 0; i < graph.nodes.size(); ++i) {
        if (graph.nodes[i].type == MatNodeType::Output) continue;
        emit_node(s, graph, prep, i, false);
        emit_node(s, graph, prep, i, true);
    }
    const MatGraphNode& o = graph.nodes[static_cast<usize>(graph.output)];
    const MatNodeParams& q = o.params;
    const auto port = [&](usize p) { return o.inputs[p] >= 0 ? std::format("v{}", o.inputs[p]) : std::string(); };
    s += "[shader(\"compute\")]\n[numthreads(8, 8, 1)]\nvoid cs_material_bake(uint3 id : SV_DispatchThreadID) {\n";
    s += "    const int n = dims.x;\n    if (int(id.x) >= n || int(id.y) >= n) return;\n";
    s += "    const float2 uv = (float2(id.xy) + 0.5) / float(n);\n";
    s += std::format("    const uint o = (id.y * uint(n) + id.x) * {}u;\n", kMatBakeChannels);
    for (usize i = 0; i < graph.nodes.size(); ++i) { // topological order: inputs come first
        const MatGraphNode& gn = graph.nodes[i];
        if (gn.type == MatNodeType::Output) continue;
        std::string args;
        for (usize p = 0; p < 3; ++p) {
            args += p < gn.inputs.size() && gn.inputs[p] >= 0 ? std::format(", v{}", gn.inputs[p]) : std::string(", float4(0.0, 0.0, 0.0, 0.0)");
        }
        s += std::format("    const float4 v{} = m{}(uv{});\n", i, i, args);
    }
    const std::string al = port(0);
    s += std::format("    const float3 al = {};\n", al.empty() ? std::format("float3({}, {}, {})", f(q.albedo[0]), f(q.albedo[1]), f(q.albedo[2]))
                                                           : std::format("{}.rgb * float3({}, {}, {})", al, f(q.albedo[0]), f(q.albedo[1]), f(q.albedo[2])));
    const std::string nm = port(4);
    s += std::format("    const float3 nm = {};\n", nm.empty() ? std::string("float3(0.5, 0.5, 1.0)") : nm + ".rgb");
    const auto scal = [&](usize p, f32 v, bool mul) {
        const std::string e = port(p);
        if (e.empty()) return f(v);
        return mul ? std::format("{}.x * {}", e, f(v)) : e + ".x";
    };
    s += "    g_out[o + 0] = al.x; g_out[o + 1] = al.y; g_out[o + 2] = al.z;\n";
    s += "    g_out[o + 3] = nm.x; g_out[o + 4] = nm.y; g_out[o + 5] = nm.z;\n";
    s += std::format("    g_out[o + 6] = {};\n", scal(1, q.metallic, true));
    s += std::format("    g_out[o + 7] = {};\n", scal(2, q.roughness, true));
    s += std::format("    g_out[o + 8] = {};\n", scal(5, q.ao, true));
    s += std::format("    g_out[o + 9] = {};\n", scal(6, q.height, false));
    s += std::format("    g_out[o + 10] = {};\n", scal(7, q.opacity, true));
    s += "}\n";
    return s;
}

} // namespace yr::asset
