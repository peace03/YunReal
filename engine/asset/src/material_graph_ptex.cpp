// Item 214 (Phase E4): Material Maker `.ptex` node -> material graph node. Format compatibility only:
// node type names, parameter names and input port order of Material Maker 1.8 (MIT, RodZill4 and
// contributors). The visual result differs (our noise is FastNoise Lite, not Material Maker's GLSL);
// the import report says which parameters were approximated.

#include "material_graph_internal.hpp"

#include <glaze/glaze.hpp>

#include <algorithm>
#include <cmath>

namespace yr::asset::detail {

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

[[nodiscard]] f32 num(const Json& params, std::string_view key, f32 fallback) {
    const Json* v = member(params, key);
    if (v && v->holds<double>()) return static_cast<f32>(v->get<double>());
    if (v && v->holds<bool>()) return v->get<bool>() ? 1.0f : 0.0f;
    return fallback;
}

[[nodiscard]] f32 srgb_to_linear(f32 c) {
    c = std::clamp(c, 0.0f, 1.0f);
    return c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f);
}

[[nodiscard]] std::array<f32, 4> rgba(const Json* v, std::array<f32, 4> fallback) {
    if (!v || !v->holds<Json::object_t>()) return fallback;
    return {srgb_to_linear(num(*v, "r", 1.0f)), srgb_to_linear(num(*v, "g", 1.0f)), srgb_to_linear(num(*v, "b", 1.0f)), num(*v, "a", 1.0f)};
}

/// Stable per-node seed from the node name (Material Maker seeds nodes by position; we only need
/// distinct, reproducible values).
[[nodiscard]] i32 name_seed(const std::string& name) {
    u32 h = 2166136261u;
    for (const char c : name) h = (h ^ static_cast<u8>(c)) * 16777619u;
    return static_cast<i32>(h & 0x7fffu);
}

void noise_from_scale(const Json& p, PtexMapped& m, const std::string& name) {
    const f32 sx = num(p, "scale_x", 4.0f);
    const f32 sy = num(p, "scale_y", 4.0f);
    if (sx != sy) m.warnings.push_back("node '" + name + "': scale_x != scale_y, using scale_x (square tile)");
    m.params.frequency = std::max(1.0f, std::round(sx));
    m.params.octaves = std::clamp(static_cast<i32>(num(p, "iterations", 3.0f)), 1, 12);
    m.params.gain = num(p, "persistence", 0.5f);
    m.params.fractal = 1; // FBm
    m.params.seed = name_seed(name);
}

} // namespace

Result<PtexMapped> map_ptex_node(const std::string& name, std::string_view type, const glz::generic& p) {
    PtexMapped m;
    if (type == "perlin") {
        m.type = MatNodeType::Noise;
        m.params.noise_type = 3; // Perlin
        noise_from_scale(p, m, name);
    } else if (type == "fbm2" || type == "fbm") {
        m.type = MatNodeType::Noise;
        // Material Maker fbm2 "noise": Value, Perlin, Simplex, Cellular, Cellular 2..6, Voronoise.
        const i32 kind = static_cast<i32>(num(p, "noise", 2.0f));
        static constexpr std::array<i32, 3> kBasic{5, 3, 0}; // value, perlin, opensimplex2
        if (kind >= 0 && kind < 3) {
            m.params.noise_type = kBasic[static_cast<usize>(kind)];
        } else {
            m.params.noise_type = 2; // cellular
            m.params.cellular_return = kind == 3 ? 1 : 2;
            if (kind > 4) m.warnings.push_back("node '" + name + "': fbm2 noise " + std::to_string(kind) + " approximated by cellular distance2");
        }
        noise_from_scale(p, m, name);
        if (num(p, "folds", 0.0f) != 0.0f || num(p, "offset", 0.0f) != 0.0f) m.warnings.push_back("node '" + name + "': fbm2 folds / offset ignored");
        m.port_map = {-1};
    } else if (type == "colorize") {
        m.type = MatNodeType::Colorize;
        const Json* g = member(p, "gradient");
        const Json* pts = g ? member(*g, "points") : nullptr;
        if (pts && pts->holds<Json::array_t>()) {
            for (const Json& s : pts->get<Json::array_t>()) {
                const auto c = rgba(&s, {1.0f, 1.0f, 1.0f, 1.0f});
                m.params.gradient.push_back({num(s, "pos", 0.0f), c[0], c[1], c[2], c[3]});
            }
        }
        if (m.params.gradient.empty()) m.params.gradient = {{0.0f, 0.0f, 0.0f, 0.0f, 1.0f}, {1.0f, 1.0f, 1.0f, 1.0f, 1.0f}};
        std::ranges::stable_sort(m.params.gradient, [](const auto& a, const auto& b) { return a[0] < b[0]; });
        if (g && num(*g, "interpolation", 1.0f) != 1.0f) m.warnings.push_back("node '" + name + "': gradient interpolation treated as linear");
        m.port_map = {0};
    } else if (type == "blend2" || type == "blend") {
        m.type = MatNodeType::Blend;
        // Ports: b (background), l1 (layer), a1 (amount map). Layers beyond the first are ignored.
        static constexpr std::array<MatBlendMode, 13> kModes{
            MatBlendMode::Mix,      MatBlendMode::Mix, MatBlendMode::Multiply, MatBlendMode::Screen, MatBlendMode::Overlay,
            MatBlendMode::Overlay,  MatBlendMode::Overlay, MatBlendMode::Multiply, MatBlendMode::Screen, MatBlendMode::Max,
            MatBlendMode::Min,      MatBlendMode::Subtract, MatBlendMode::Add};
        const bool multi = type == "blend2";
        const i32 bt = static_cast<i32>(num(p, multi ? "blend_type1" : "blend_type", 0.0f));
        m.params.mode = bt >= 0 && bt < static_cast<i32>(kModes.size()) ? kModes[static_cast<usize>(bt)] : MatBlendMode::Mix;
        if (bt == 1 || (bt >= 5 && bt <= 8) || bt == 11 || bt > 12) m.warnings.push_back("node '" + name + "': blend type " + std::to_string(bt) + " approximated");
        m.params.amount = num(p, multi ? "amount1" : "amount", 0.5f);
        m.port_map = multi ? std::vector<i32>{0, 1, 2} : std::vector<i32>{1, 0, 2};
        if (multi && num(p, "layers", 1.0f) > 1.0f) m.warnings.push_back("node '" + name + "': only the first blend2 layer is imported");
    } else if (type == "invert") {
        m.type = MatNodeType::Invert;
        m.port_map = {0};
    } else if (type == "uniform_greyscale") {
        m.type = MatNodeType::Constant;
        const f32 v = num(p, "color", 0.5f);
        m.params.value = {v, v, v, 1.0f};
    } else if (type == "uniform") {
        m.type = MatNodeType::Constant;
        m.params.value = rgba(member(p, "color"), {1.0f, 1.0f, 1.0f, 1.0f});
    } else if (type == "tones_map") {
        m.type = MatNodeType::Levels;
        m.params.in_min = num(p, "in_min", 0.0f);
        m.params.in_max = num(p, "in_max", 1.0f);
        m.params.out_min = num(p, "out_min", 0.0f);
        m.params.out_max = num(p, "out_max", 1.0f);
        if (m.params.in_min == m.params.in_max) m.params.in_max = m.params.in_min + 1e-3f;
        m.port_map = {0};
    } else if (type == "normal_map" || type == "normal_map2") {
        m.type = MatNodeType::Normal;
        m.params.strength = 0.02f;
        m.warnings.push_back("node '" + name + "': normal map parameters not mapped (strength 0.02)");
        m.port_map = {0};
    } else if (type == "material") {
        m.type = MatNodeType::Output;
        const auto a = rgba(member(p, "albedo_color"), {1.0f, 1.0f, 1.0f, 1.0f});
        m.params.albedo = {a[0], a[1], a[2]};
        // Material Maker's scalars multiply their texture (as ours do when the port is connected).
        m.params.metallic = num(p, "metallic", 0.0f);
        m.params.roughness = num(p, "roughness", 1.0f);
        m.params.ao = num(p, "ao", 1.0f);
        m.params.opacity = 1.0f;
        // albedo, metallic, roughness, emission, normal, ao, depth, opacity (sss ignored).
        m.port_map = {0, 1, 2, 3, 4, 5, 6, 7, -1};
    } else {
        return std::unexpected(Error{ErrorCode::UnsupportedFeature,
                                     "Material graph: Material Maker node '" + name + "' of type '" + std::string(type) +
                                         "' is not supported (perlin, fbm2, colorize, blend2, invert, uniform_greyscale, uniform, "
                                         "tones_map, normal_map, material)",
                                     {}});
    }
    return m;
}

} // namespace yr::asset::detail
