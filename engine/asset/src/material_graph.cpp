// Item 214 (Phase E4): material graph parsing (own `*.yrmatgraph.json` and the Material Maker `.ptex`
// graph shape). Only the JSON layout (nodes / connections / parameters, node type names and port
// order) of Material Maker is followed; none of its node code is used.

#include "yunreal/asset/material_graph.hpp"

#include "material_graph_internal.hpp"

#include "yunreal/core/noise.hpp"

#include <glaze/glaze.hpp>

#include <algorithm>
#include <cmath>
#include <fstream>
#include <map>
#include <sstream>

namespace yr::asset {

namespace {

using Json = glz::generic;

[[nodiscard]] const Json* member(const Json& obj, std::string_view key) {
    const auto* o = obj.get_if<Json::object_t>();
    if (!o) return nullptr;
    for (const auto& [k, v] : *o) {
        if (k == key) return &v;
    }
    return nullptr;
}

[[nodiscard]] std::unexpected<Error> fail(const std::string& msg) {
    return std::unexpected(Error{ErrorCode::SchemaValidationError, "Material graph: " + msg, {}});
}

[[nodiscard]] f32 num(const Json& params, std::string_view key, f32 fallback) {
    const Json* v = member(params, key);
    if (v && v->holds<double>()) return static_cast<f32>(v->get<double>());
    if (v && v->holds<bool>()) return v->get<bool>() ? 1.0f : 0.0f;
    return fallback;
}

[[nodiscard]] std::string str(const Json& params, std::string_view key, std::string fallback = {}) {
    const Json* v = member(params, key);
    return v && v->holds<std::string>() ? v->get<std::string>() : fallback;
}

[[nodiscard]] std::array<f32, 2> range2(const Json& params, std::string_view key, std::array<f32, 2> fallback) {
    const Json* v = member(params, key);
    if (!v) return fallback;
    if (v->holds<double>()) {
        const f32 x = static_cast<f32>(v->get<double>());
        return {x, x};
    }
    const auto* a = v->get_if<Json::array_t>();
    if (a && a->size() == 2 && (*a)[0].holds<double>() && (*a)[1].holds<double>()) {
        return {static_cast<f32>((*a)[0].get<double>()), static_cast<f32>((*a)[1].get<double>())};
    }
    return fallback;
}

[[nodiscard]] f32 srgb_to_linear(f32 c) {
    return c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f);
}

[[nodiscard]] Result<std::array<f32, 4>> hex_color(std::string_view hex) {
    if (hex.empty() || hex[0] != '#' || (hex.size() != 7 && hex.size() != 9)) return fail("colour '" + std::string(hex) + "' is not #rrggbb[aa]");
    std::array<f32, 4> c{0.0f, 0.0f, 0.0f, 1.0f};
    for (usize i = 0; i + 1 < hex.size(); i += 2) {
        const auto byte = std::stoi(std::string(hex.substr(i + 1, 2)), nullptr, 16);
        const f32 v = static_cast<f32>(byte) / 255.0f;
        c[i / 2] = i / 2 < 3 ? srgb_to_linear(v) : v;
    }
    return c;
}

/// {r, g, b, a} object (Material Maker colours, sRGB-encoded floats) -> linear.
[[nodiscard]] std::array<f32, 4> rgba_object(const Json& v, std::array<f32, 4> fallback) {
    if (!v.holds<Json::object_t>()) return fallback;
    return {srgb_to_linear(num(v, "r", 1.0f)), srgb_to_linear(num(v, "g", 1.0f)), srgb_to_linear(num(v, "b", 1.0f)), num(v, "a", 1.0f)};
}

struct RawNode {
    std::string name;
    MatNodeType type = MatNodeType::Constant;
    MatNodeParams params;
    u32 inputs = 0;
};

[[nodiscard]] Result<MatNodeType> parse_type(std::string_view t) {
    static const std::map<std::string, MatNodeType, std::less<>> kTypes{
        {"constant", MatNodeType::Constant}, {"noise", MatNodeType::Noise},     {"scratches", MatNodeType::Scratches},
        {"spots", MatNodeType::Spots},       {"warp", MatNodeType::Warp},       {"levels", MatNodeType::Levels},
        {"smoothstep", MatNodeType::Smoothstep}, {"blend", MatNodeType::Blend}, {"invert", MatNodeType::Invert},
        {"colorize", MatNodeType::Colorize}, {"normal", MatNodeType::Normal},   {"output", MatNodeType::Output}};
    const auto it = kTypes.find(t);
    if (it == kTypes.end()) return fail("unknown node type '" + std::string(t) + "'");
    return it->second;
}

[[nodiscard]] Result<MatBlendMode> parse_mode(std::string_view m) {
    static constexpr std::array<std::string_view, 8> kModes{"mix", "multiply", "add", "subtract", "screen", "max", "min", "overlay"};
    for (usize i = 0; i < kModes.size(); ++i) {
        if (kModes[i] == m) return static_cast<MatBlendMode>(i);
    }
    return fail("unknown blend mode '" + std::string(m) + "'");
}

[[nodiscard]] Result<void> parse_gradient(const Json* g, MatNodeParams& p) {
    const auto* arr = g ? g->get_if<Json::array_t>() : nullptr;
    if (!arr || arr->empty()) return fail("colorize needs a non-empty gradient");
    for (const Json& stop : *arr) {
        auto c = hex_color(str(stop, "color", "#ffffff"));
        if (!c) return std::unexpected(c.error());
        p.gradient.push_back({num(stop, "pos", 0.0f), (*c)[0], (*c)[1], (*c)[2], (*c)[3]});
    }
    std::ranges::stable_sort(p.gradient, [](const auto& a, const auto& b) { return a[0] < b[0]; });
    return {};
}

/// Own-format parameters.
[[nodiscard]] Result<void> parse_params(const Json& params, RawNode& n) {
    MatNodeParams& p = n.params;
    switch (n.type) {
    case MatNodeType::Constant:
        if (const std::string c = str(params, "color"); !c.empty()) {
            auto col = hex_color(c);
            if (!col) return std::unexpected(col.error());
            p.value = *col;
        } else {
            const f32 v = num(params, "value", 0.5f);
            p.value = {v, v, v, 1.0f};
        }
        break;
    case MatNodeType::Noise: {
        auto t = noise::parse_noise_type(str(params, "noise", "opensimplex2"));
        auto f = noise::parse_fractal_type(str(params, "fractal", "fbm"));
        auto cd = noise::parse_cellular_distance(str(params, "cellular_distance", "euclidean_sq"));
        auto cr = noise::parse_cellular_return(str(params, "cellular_return", "distance"));
        if (!t || !f || !cd || !cr) return fail("node '" + n.name + "': bad noise / fractal / cellular name");
        p.noise_type = static_cast<i32>(*t);
        p.fractal = static_cast<i32>(*f);
        p.cellular_distance = static_cast<i32>(*cd);
        p.cellular_return = static_cast<i32>(*cr);
        p.octaves = static_cast<i32>(num(params, "octaves", 4.0f));
        p.frequency = num(params, "frequency", 4.0f);
        p.lacunarity = num(params, "lacunarity", 2.0f);
        p.gain = num(params, "gain", 0.5f);
        p.cellular_jitter = num(params, "cellular_jitter", 1.0f);
        p.tile = num(params, "tile", 1.0f) != 0.0f;
        p.seed = static_cast<i32>(num(params, "seed", 0.0f));
        if (p.octaves < 1 || p.octaves > 12 || !(p.frequency > 0.0f) || p.frequency > 4096.0f) {
            return fail("node '" + n.name + "': octaves 1..12 and frequency 0..4096 required");
        }
        break;
    }
    case MatNodeType::Scratches:
    case MatNodeType::Spots:
        p.count = static_cast<u32>(std::clamp(num(params, "count", 32.0f), 1.0f, 1024.0f));
        p.length = range2(params, n.type == MatNodeType::Spots ? "radius" : "length", n.type == MatNodeType::Spots ? std::array{0.02f, 0.08f} : std::array{0.05f, 0.25f});
        p.width = num(params, n.type == MatNodeType::Spots ? "softness" : "width", n.type == MatNodeType::Spots ? 0.5f : 0.003f);
        p.angle = num(params, "angle", 0.0f);
        p.angle_jitter = num(params, "angle_jitter", 180.0f);
        p.ring = num(params, "ring", 0.0f);
        p.strength_range = range2(params, "strength", {0.5f, 1.0f});
        p.seed = static_cast<i32>(num(params, "seed", 0.0f));
        if (p.length[1] > 0.45f || p.length[0] < 0.0f || p.length[0] > p.length[1]) {
            return fail("node '" + n.name + "': length / radius must satisfy 0 <= min <= max <= 0.45 (one wrap image)");
        }
        break;
    case MatNodeType::Warp:
    case MatNodeType::Normal:
        p.strength = num(params, "strength", n.type == MatNodeType::Warp ? 0.05f : 0.02f);
        break;
    case MatNodeType::Levels:
        p.in_min = num(params, "in_min", 0.0f);
        p.in_max = num(params, "in_max", 1.0f);
        p.gamma = num(params, "gamma", 1.0f);
        p.out_min = num(params, "out_min", 0.0f);
        p.out_max = num(params, "out_max", 1.0f);
        if (p.in_max == p.in_min || !(p.gamma > 0.0f)) return fail("node '" + n.name + "': in_max != in_min and gamma > 0 required");
        break;
    case MatNodeType::Smoothstep:
        p.in_min = num(params, "edge0", 0.0f);
        p.in_max = num(params, "edge1", 1.0f);
        if (p.in_max == p.in_min) return fail("node '" + n.name + "': edge0 != edge1 required");
        break;
    case MatNodeType::Blend: {
        auto m = parse_mode(str(params, "mode", "mix"));
        if (!m) return std::unexpected(m.error());
        p.mode = *m;
        p.amount = num(params, "amount", 1.0f);
        break;
    }
    case MatNodeType::Invert:
        break;
    case MatNodeType::Colorize:
        return parse_gradient(member(params, "gradient"), p);
    case MatNodeType::Output: {
        if (const std::string c = str(params, "albedo"); !c.empty()) {
            auto col = hex_color(c);
            if (!col) return std::unexpected(col.error());
            p.albedo = {(*col)[0], (*col)[1], (*col)[2]};
        }
        p.metallic = num(params, "metallic", 0.0f);
        p.roughness = num(params, "roughness", 1.0f);
        p.ao = num(params, "ao", 1.0f);
        p.height = num(params, "height", 0.5f);
        p.opacity = num(params, "opacity", 1.0f);
        break;
    }
    }
    return {};
}

[[nodiscard]] u64 fnv(u64 h, const void* data, usize n) {
    const auto* b = static_cast<const u8*>(data);
    for (usize i = 0; i < n; ++i) h = (h ^ b[i]) * 1099511628211ull;
    return h;
}

} // namespace


MatNodeInfo material_graph_node_info(MatNodeType type) noexcept {
    switch (type) {
    case MatNodeType::Constant: return {"constant", 0};
    case MatNodeType::Noise: return {"noise", 0};
    case MatNodeType::Scratches: return {"scratches", 0};
    case MatNodeType::Spots: return {"spots", 0};
    case MatNodeType::Warp: return {"warp", 3};
    case MatNodeType::Levels: return {"levels", 1};
    case MatNodeType::Smoothstep: return {"smoothstep", 1};
    case MatNodeType::Blend: return {"blend", 3};
    case MatNodeType::Invert: return {"invert", 1};
    case MatNodeType::Colorize: return {"colorize", 1};
    case MatNodeType::Normal: return {"normal", 1};
    case MatNodeType::Output: return {"output", 8};
    }
    return {"?", 0};
}

Result<MatGraph> parse_material_graph(std::string_view json) {
    Json doc;
    if (auto ec = glz::read_json(doc, json); ec) return make_error(ErrorCode::ParseError, "Material graph is not valid JSON.");
    MatGraph g;
    const bool ptex = str(doc, "type") == "graph" && str(doc, "format").empty();
    if (!ptex && str(doc, "format") != "yr.matgraph") return fail("expected \"format\": \"yr.matgraph\" or a Material Maker graph (\"type\": \"graph\")");
    g.source_format = ptex ? "ptex" : "yrmatgraph";
    g.name = str(doc, ptex ? "label" : "name", "material");
    if (ptex && (g.name.empty() || g.name == "Graph")) g.name = str(doc, "name", "material");
    g.seed = static_cast<u64>(num(doc, "seed", 1.0f));
    g.size = static_cast<u32>(num(doc, "size", 1024.0f));
    if (g.size < 16 || g.size > 8192) return fail("size must be 16..8192");

    const auto* nodes = member(doc, "nodes") ? member(doc, "nodes")->get_if<Json::array_t>() : nullptr;
    if (!nodes || nodes->empty()) return fail("\"nodes\" must be a non-empty array");
    std::vector<RawNode> raw;
    std::vector<std::vector<i32>> port_maps;
    std::map<std::string, i32, std::less<>> index;
    for (const Json& jn : *nodes) {
        RawNode n;
        n.name = str(jn, "name");
        if (n.name.empty() || index.contains(n.name)) return fail("every node needs a unique \"name\" ('" + n.name + "')");
        const Json empty_obj = Json::object_t{};
        const Json* params = member(jn, "parameters");
        const Json& pj = params && params->holds<Json::object_t>() ? *params : empty_obj;
        std::vector<i32> port_map;
        if (ptex) {
            auto mapped = detail::map_ptex_node(n.name, str(jn, "type"), pj);
            if (!mapped) return std::unexpected(mapped.error());
            n.type = mapped->type;
            n.params = std::move(mapped->params);
            port_map = std::move(mapped->port_map);
            for (auto& w : mapped->warnings) g.warnings.push_back(std::move(w));
        } else {
            auto t = parse_type(str(jn, "type"));
            if (!t) return std::unexpected(t.error());
            n.type = *t;
            if (auto r = parse_params(pj, n); !r) return std::unexpected(r.error());
        }
        n.inputs = material_graph_node_info(n.type).inputs;
        index.emplace(n.name, static_cast<i32>(raw.size()));
        raw.push_back(std::move(n));
        port_maps.push_back(std::move(port_map));
    }

    std::vector<std::vector<i32>> inputs(raw.size());
    for (usize i = 0; i < raw.size(); ++i) inputs[i].assign(raw[i].inputs, -1);
    if (const Json* cj = member(doc, "connections"); cj && cj->holds<Json::array_t>()) {
        for (const Json& c : cj->get<Json::array_t>()) {
            const auto from = index.find(str(c, "from"));
            const auto to = index.find(str(c, "to"));
            if (from == index.end() || to == index.end()) return fail("connection names an unknown node ('" + str(c, "from") + "' -> '" + str(c, "to") + "')");
            i32 port = static_cast<i32>(num(c, "to_port", 0.0f));
            const auto& pm = port_maps[static_cast<usize>(to->second)];
            if (ptex) {
                if (port < 0 || port >= static_cast<i32>(pm.size()) || pm[static_cast<usize>(port)] < 0) {
                    g.warnings.push_back("connection into '" + to->first + "' port " + std::to_string(port) + " ignored (unsupported port)");
                    continue;
                }
                port = pm[static_cast<usize>(port)];
            }
            if (num(c, "from_port", 0.0f) != 0.0f) return fail("node '" + from->first + "': only output port 0 exists");
            auto& in = inputs[static_cast<usize>(to->second)];
            if (port < 0 || port >= static_cast<i32>(in.size())) return fail("node '" + to->first + "' has no input port " + std::to_string(port));
            in[static_cast<usize>(port)] = from->second;
        }
    }

    // Topological order (Kahn); a leftover node means a cycle.
    std::vector<i32> order;
    std::vector<u32> pending(raw.size(), 0);
    std::vector<std::vector<i32>> users(raw.size());
    for (usize i = 0; i < raw.size(); ++i) {
        for (i32 s : inputs[i]) {
            if (s >= 0) {
                ++pending[i];
                users[static_cast<usize>(s)].push_back(static_cast<i32>(i));
            }
        }
    }
    for (usize i = 0; i < raw.size(); ++i) {
        if (pending[i] == 0) order.push_back(static_cast<i32>(i));
    }
    for (usize k = 0; k < order.size(); ++k) {
        for (i32 u : users[static_cast<usize>(order[k])]) {
            if (--pending[static_cast<usize>(u)] == 0) order.push_back(u);
        }
    }
    if (order.size() != raw.size()) return fail("the graph has a cycle");
    std::vector<i32> remap(raw.size(), -1);
    for (usize k = 0; k < order.size(); ++k) remap[static_cast<usize>(order[k])] = static_cast<i32>(k);
    u64 h = 1469598103934665603ull;
    for (i32 oi : order) {
        const usize o = static_cast<usize>(oi);
        MatGraphNode node{.name = raw[o].name, .type = raw[o].type, .params = std::move(raw[o].params), .inputs = {}};
        for (i32 s : inputs[o]) node.inputs.push_back(s >= 0 ? remap[static_cast<usize>(s)] : -1);
        if (node.type == MatNodeType::Output) {
            if (g.output >= 0) return fail("more than one output node");
            g.output = static_cast<i32>(g.nodes.size());
        }
        const u32 t = static_cast<u32>(node.type);
        h = fnv(h, &t, sizeof(t));
        h = fnv(h, node.name.data(), node.name.size());
        for (i32 in : node.inputs) h = fnv(h, &in, sizeof(in));
        const auto& p = node.params;
        const std::array<f32, 32> f{p.value[0], p.value[1], p.value[2], p.value[3], static_cast<f32>(p.noise_type), static_cast<f32>(p.fractal),
                                    static_cast<f32>(p.octaves), p.frequency, p.lacunarity, p.gain, static_cast<f32>(p.seed), static_cast<f32>(p.count),
                                    p.length[0], p.length[1], p.width, p.angle, p.angle_jitter, p.ring, p.strength, p.in_min, p.in_max, p.gamma,
                                    p.out_min, p.out_max, static_cast<f32>(p.mode), p.amount, p.metallic, p.roughness, p.ao, p.height,
                                    p.opacity, p.tile ? 1.0f : 0.0f};
        h = fnv(h, f.data(), sizeof(f));
        for (const auto& s : p.gradient) h = fnv(h, s.data(), sizeof(s));
        g.nodes.push_back(std::move(node));
    }
    if (g.output < 0) return fail("no output node");
    h = fnv(h, &g.seed, sizeof(g.seed));
    g.hash = fnv(h, &g.size, sizeof(g.size));
    return g;
}

Result<MatGraph> load_material_graph(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) return make_error(ErrorCode::NotFound, "Material graph not found.", path);
    std::stringstream ss;
    ss << in.rdbuf();
    return parse_material_graph(ss.str());
}

} // namespace yr::asset
