// Item 214 (Phase E4): CPU interpreter of the material graph. Every node is a function of uv in
// [0, 1)^2; the Slang generator (material_graph_slang.cpp) emits the same expressions.

#include "material_graph_internal.hpp"

#include "yunreal/core/noise.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <thread>

namespace yr::asset {

namespace detail {

namespace {

[[nodiscard]] u64 splitmix(u64& s) {
    u64 z = (s += 0x9E3779B97F4A7C15ull);
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
    return z ^ (z >> 31);
}

[[nodiscard]] f32 unit(u64& s) {
    return static_cast<f32>(splitmix(s) >> 40) / static_cast<f32>(1ull << 24);
}

[[nodiscard]] u64 name_hash(const std::string& n) {
    u64 h = 1469598103934665603ull;
    for (const char c : n) h = (h ^ static_cast<u8>(c)) * 1099511628211ull;
    return h;
}

} // namespace

MatPrepared prepare_material_graph(const MatGraph& g) {
    MatPrepared p;
    const usize n = g.nodes.size();
    p.noise_mean.assign(n, 0.0f);
    p.noise_seed.assign(n, 0);
    p.segments.resize(n);
    p.spots.resize(n);
    for (usize i = 0; i < n; ++i) {
        const MatGraphNode& node = g.nodes[i];
        const MatNodeParams& q = node.params;
        u64 s = g.seed * 0x100000001B3ull ^ name_hash(node.name) ^ (static_cast<u64>(static_cast<u32>(q.seed)) << 17);
        if (node.type == MatNodeType::Noise) {
            p.noise_seed[i] = static_cast<i32>(splitmix(s) & 0x7fffffffu);
            noise::NoiseSampler sampler(noise::NoiseDesc{
                .seed = p.noise_seed[i], .frequency = 1.0f, .type = static_cast<noise::NoiseType>(q.noise_type),
                .fractal = static_cast<noise::FractalType>(q.fractal), .octaves = q.octaves, .lacunarity = q.lacunarity, .gain = q.gain,
                .cellular_distance = static_cast<noise::CellularDistance>(q.cellular_distance),
                .cellular_return = static_cast<noise::CellularReturn>(q.cellular_return), .cellular_jitter = q.cellular_jitter});
            // Mean over a 64 x 64 lattice spanning the tile (rounded to 1e-4 so both evaluators embed
            // the same literal).
            f64 sum = 0.0;
            for (u32 y = 0; y < 64; ++y) {
                for (u32 x = 0; x < 64; ++x) {
                    sum += sampler.sample((static_cast<f32>(x) + 0.5f) / 64.0f * q.frequency, (static_cast<f32>(y) + 0.5f) / 64.0f * q.frequency);
                }
            }
            p.noise_mean[i] = static_cast<f32>(std::round(sum / 4096.0 * 1e4) / 1e4);
        } else if (node.type == MatNodeType::Scratches) {
            for (u32 k = 0; k < q.count; ++k) {
                MatSegment seg;
                seg.c = {unit(s), unit(s)};
                const f32 a = (q.angle + (unit(s) - 0.5f) * q.angle_jitter) * std::numbers::pi_v<f32> / 180.0f;
                seg.d = {std::cos(a), std::sin(a)};
                seg.half_length = 0.5f * (q.length[0] + (q.length[1] - q.length[0]) * unit(s));
                seg.half_width = q.width * (0.5f + unit(s));
                seg.strength = q.strength_range[0] + (q.strength_range[1] - q.strength_range[0]) * unit(s);
                p.segments[i].push_back(seg);
            }
        } else if (node.type == MatNodeType::Spots) {
            for (u32 k = 0; k < q.count; ++k) {
                MatSpot sp;
                sp.c = {unit(s), unit(s)};
                sp.radius = q.length[0] + (q.length[1] - q.length[0]) * unit(s);
                sp.strength = q.strength_range[0] + (q.strength_range[1] - q.strength_range[0]) * unit(s);
                p.spots[i].push_back(sp);
            }
        }
    }
    return p;
}

} // namespace detail

namespace {

using V4 = std::array<f32, 4>;
using detail::MatPrepared;

[[nodiscard]] f32 sat(f32 x) { return std::clamp(x, 0.0f, 1.0f); }
[[nodiscard]] f32 sstep(f32 e0, f32 e1, f32 x) {
    const f32 t = sat((x - e0) / (e1 - e0));
    return t * t * (3.0f - 2.0f * t);
}
[[nodiscard]] f32 wrap(f32 x) { return x - std::floor(x); }
[[nodiscard]] V4 grey(f32 v) { return {v, v, v, 1.0f}; }

class Evaluator {
public:
    Evaluator(const MatGraph& g, u32 size) : g_(g), size_(size), prep_(detail::prepare_material_graph(g)) {
        for (usize i = 0; i < g.nodes.size(); ++i) {
            const MatNodeParams& q = g.nodes[i].params;
            samplers_.emplace_back(noise::NoiseDesc{
                .seed = prep_.noise_seed[i], .frequency = 1.0f, .type = static_cast<noise::NoiseType>(q.noise_type),
                .fractal = static_cast<noise::FractalType>(q.fractal), .octaves = q.octaves, .lacunarity = q.lacunarity, .gain = q.gain,
                .cellular_distance = static_cast<noise::CellularDistance>(q.cellular_distance),
                .cellular_return = static_cast<noise::CellularReturn>(q.cellular_return), .cellular_jitter = q.cellular_jitter});
        }
    }

    /// Value of node `i` at uv; `known` holds already evaluated nodes at the same uv (or is empty).
    [[nodiscard]] V4 eval(i32 i, f32 u, f32 v, const std::vector<V4>* known) const {
        const MatGraphNode& node = g_.nodes[static_cast<usize>(i)];
        const MatNodeParams& q = node.params;
        const auto in = [&](usize port, V4 fallback) -> V4 {
            const i32 s = port < node.inputs.size() ? node.inputs[port] : -1;
            if (s < 0) return fallback;
            return known ? (*known)[static_cast<usize>(s)] : eval(s, u, v, nullptr);
        };
        const auto connected = [&](usize port) { return port < node.inputs.size() && node.inputs[port] >= 0; };
        switch (node.type) {
        case MatNodeType::Constant: return q.value;
        case MatNodeType::Noise: return grey(noise_at(i, u, v));
        case MatNodeType::Scratches: {
            f32 best = 0.0f;
            for (const auto& s : prep_.segments[static_cast<usize>(i)]) {
                f32 qx = u - s.c[0];
                f32 qy = v - s.c[1];
                qx -= std::floor(qx + 0.5f);
                qy -= std::floor(qy + 0.5f);
                const f32 t = std::clamp(qx * s.d[0] + qy * s.d[1], -s.half_length, s.half_length);
                const f32 ex = qx - t * s.d[0];
                const f32 ey = qy - t * s.d[1];
                const f32 dist = std::sqrt(ex * ex + ey * ey);
                const f32 val = s.strength * (1.0f - sstep(0.0f, s.half_width, dist)) * (1.0f - sstep(0.6f * s.half_length, s.half_length, std::abs(t)));
                best = std::max(best, val);
            }
            return grey(best);
        }
        case MatNodeType::Spots: {
            f32 best = 0.0f;
            for (const auto& s : prep_.spots[static_cast<usize>(i)]) {
                f32 qx = u - s.c[0];
                f32 qy = v - s.c[1];
                qx -= std::floor(qx + 0.5f);
                qy -= std::floor(qy + 0.5f);
                const f32 d = std::sqrt(qx * qx + qy * qy);
                const f32 disc = 1.0f - sstep(s.radius * (1.0f - q.width), s.radius, d);
                const f32 rim = sstep(0.6f * s.radius, 0.95f * s.radius, d);
                best = std::max(best, s.strength * disc * ((1.0f - q.ring) + q.ring * rim));
            }
            return grey(best);
        }
        case MatNodeType::Warp: {
            if (!connected(0)) return grey(0.0f);
            const f32 dx = in(1, grey(0.5f))[0];
            const f32 dy = connected(2) ? in(2, grey(0.5f))[0] : dx;
            return eval(node.inputs[0], wrap(u + q.strength * 2.0f * (dx - 0.5f)), wrap(v + q.strength * 2.0f * (dy - 0.5f)), nullptr);
        }
        case MatNodeType::Levels: {
            V4 x = in(0, grey(0.0f));
            for (usize c = 0; c < 3; ++c) x[c] = q.out_min + (q.out_max - q.out_min) * std::pow(sat((x[c] - q.in_min) / (q.in_max - q.in_min)), q.gamma);
            return x;
        }
        case MatNodeType::Smoothstep: {
            V4 x = in(0, grey(0.0f));
            for (usize c = 0; c < 3; ++c) x[c] = sstep(q.in_min, q.in_max, x[c]);
            return x;
        }
        case MatNodeType::Blend: {
            const V4 a = in(0, {0.0f, 0.0f, 0.0f, 1.0f});
            const V4 b = in(1, {1.0f, 1.0f, 1.0f, 1.0f});
            const f32 m = (connected(2) ? in(2, grey(1.0f))[0] : 1.0f) * q.amount;
            V4 r = a;
            for (usize c = 0; c < 3; ++c) {
                f32 f = b[c];
                switch (q.mode) {
                case MatBlendMode::Mix: f = b[c]; break;
                case MatBlendMode::Multiply: f = a[c] * b[c]; break;
                case MatBlendMode::Add: f = a[c] + b[c]; break;
                case MatBlendMode::Subtract: f = a[c] - b[c]; break;
                case MatBlendMode::Screen: f = 1.0f - (1.0f - a[c]) * (1.0f - b[c]); break;
                case MatBlendMode::Max: f = std::max(a[c], b[c]); break;
                case MatBlendMode::Min: f = std::min(a[c], b[c]); break;
                case MatBlendMode::Overlay: f = a[c] < 0.5f ? 2.0f * a[c] * b[c] : 1.0f - 2.0f * (1.0f - a[c]) * (1.0f - b[c]); break;
                }
                r[c] = a[c] + (f - a[c]) * m;
            }
            return r;
        }
        case MatNodeType::Invert: {
            V4 x = in(0, grey(0.0f));
            for (usize c = 0; c < 3; ++c) x[c] = 1.0f - x[c];
            return x;
        }
        case MatNodeType::Colorize: {
            const f32 x = in(0, grey(0.0f))[0];
            const auto& gr = q.gradient;
            if (x <= gr.front()[0]) return {gr.front()[1], gr.front()[2], gr.front()[3], gr.front()[4]};
            for (usize k = 1; k < gr.size(); ++k) {
                if (x < gr[k][0]) {
                    const f32 t = (x - gr[k - 1][0]) / std::max(gr[k][0] - gr[k - 1][0], 1e-6f);
                    return {gr[k - 1][1] + (gr[k][1] - gr[k - 1][1]) * t, gr[k - 1][2] + (gr[k][2] - gr[k - 1][2]) * t,
                            gr[k - 1][3] + (gr[k][3] - gr[k - 1][3]) * t, gr[k - 1][4] + (gr[k][4] - gr[k - 1][4]) * t};
                }
            }
            return {gr.back()[1], gr.back()[2], gr.back()[3], gr.back()[4]};
        }
        case MatNodeType::Normal: {
            if (!connected(0)) return {0.5f, 0.5f, 1.0f, 1.0f};
            const f32 t = 1.0f / static_cast<f32>(size_);
            const i32 s = node.inputs[0];
            const f32 dhdu = (eval(s, wrap(u + t), v, nullptr)[0] - eval(s, wrap(u - t), v, nullptr)[0]) / (2.0f * t);
            const f32 dhdv = (eval(s, u, wrap(v + t), nullptr)[0] - eval(s, u, wrap(v - t), nullptr)[0]) / (2.0f * t);
            const f32 nx = -q.strength * dhdu;
            const f32 ny = q.strength * dhdv;
            const f32 inv = 1.0f / std::sqrt(nx * nx + ny * ny + 1.0f);
            return {nx * inv * 0.5f + 0.5f, ny * inv * 0.5f + 0.5f, inv * 0.5f + 0.5f, 1.0f};
        }
        case MatNodeType::Output: return {}; // assembled by texel()
        }
        return {};
    }

    /// Packed kMatBakeChannels output at uv.
    void texel(f32 u, f32 v, std::vector<V4>& vals, f32* out) const {
        for (usize i = 0; i < g_.nodes.size(); ++i) vals[i] = eval(static_cast<i32>(i), u, v, &vals);
        const MatGraphNode& o = g_.nodes[static_cast<usize>(g_.output)];
        const MatNodeParams& q = o.params;
        const auto port = [&](usize p) -> const V4* { return o.inputs[p] >= 0 ? &vals[static_cast<usize>(o.inputs[p])] : nullptr; };
        const V4* al = port(0);
        for (usize c = 0; c < 3; ++c) out[c] = al ? (*al)[c] * q.albedo[c] : q.albedo[c];
        const V4* nm = port(4);
        out[3] = nm ? (*nm)[0] : 0.5f;
        out[4] = nm ? (*nm)[1] : 0.5f;
        out[5] = nm ? (*nm)[2] : 1.0f;
        out[6] = port(1) ? (*port(1))[0] * q.metallic : q.metallic;
        out[7] = port(2) ? (*port(2))[0] * q.roughness : q.roughness;
        out[8] = port(5) ? (*port(5))[0] * q.ao : q.ao;
        out[9] = port(6) ? (*port(6))[0] : q.height;
        out[10] = port(7) ? (*port(7))[0] * q.opacity : q.opacity;
    }

private:
    [[nodiscard]] f32 noise_at(i32 i, f32 u, f32 v) const {
        const usize k = static_cast<usize>(i);
        const MatNodeParams& q = g_.nodes[k].params;
        const noise::NoiseSampler& s = samplers_[k];
        const f32 p = q.frequency;
        const f32 x = u * p;
        const f32 y = v * p;
        if (!q.tile) return 0.5f + 0.5f * s.sample(x, y);
        // Variance-preserving cosine blend of the four tile images: weights (cos, sin) per axis have
        // squares summing to 1, and at u = 1 the shifted sample is the u = 0 sample (periodic).
        const f32 m = prep_.noise_mean[k];
        const f32 ax = 0.5f * std::numbers::pi_v<f32> * u;
        const f32 ay = 0.5f * std::numbers::pi_v<f32> * v;
        const f32 cx = std::cos(ax), sx = std::sin(ax), cy = std::cos(ay), sy = std::sin(ay);
        const f32 n = cx * cy * (s.sample(x, y) - m) + sx * cy * (s.sample(x - p, y) - m) + cx * sy * (s.sample(x, y - p) - m) +
                      sx * sy * (s.sample(x - p, y - p) - m);
        return 0.5f + 0.5f * (m + n);
    }

    const MatGraph& g_;
    u32 size_ = 0;
    MatPrepared prep_;
    std::vector<noise::NoiseSampler> samplers_;
};

} // namespace

std::array<f32, 4> eval_material_node(const MatGraph& graph, i32 node, std::array<f32, 2> uv, u32 size) {
    if (node < 0 || node >= static_cast<i32>(graph.nodes.size())) return {};
    const Evaluator e(graph, size == 0 ? graph.size : size);
    return e.eval(node, uv[0], uv[1], nullptr);
}

Result<MatBakeMaps> bake_material_graph(const MatGraph& graph, u32 size, u32 threads) {
    if (graph.output < 0 || graph.nodes.empty()) return make_error(ErrorCode::InvalidArgument, "Material graph has no output node.");
    const u32 n = size == 0 ? graph.size : size;
    if (n < 4 || n > 8192) return make_error(ErrorCode::InvalidArgument, "Material bake size must be 4..8192.");
    const Evaluator e(graph, n);
    std::vector<f32> packed(usize{n} * n * kMatBakeChannels);
    const auto rows = [&](u32 y0, u32 y1) {
        std::vector<V4> vals(graph.nodes.size());
        for (u32 y = y0; y < y1; ++y) {
            for (u32 x = 0; x < n; ++x) {
                const f32 u = (static_cast<f32>(x) + 0.5f) / static_cast<f32>(n);
                const f32 v = (static_cast<f32>(y) + 0.5f) / static_cast<f32>(n);
                e.texel(u, v, vals, &packed[(usize{y} * n + x) * kMatBakeChannels]);
            }
        }
    };
    const u32 t = std::clamp(threads, 1u, std::min(n, 64u));
    if (t <= 1) {
        rows(0, n);
    } else {
        std::vector<std::jthread> pool;
        for (u32 k = 0; k < t; ++k) pool.emplace_back(rows, n * k / t, n * (k + 1) / t);
    }
    return unpack_material_maps(packed, n);
}

std::vector<f32> pack_material_maps(const MatBakeMaps& m) {
    const usize count = usize{m.size} * m.size;
    std::vector<f32> p(count * kMatBakeChannels);
    for (usize i = 0; i < count; ++i) {
        f32* o = &p[i * kMatBakeChannels];
        o[0] = m.albedo[i][0], o[1] = m.albedo[i][1], o[2] = m.albedo[i][2];
        o[3] = m.normal[i][0], o[4] = m.normal[i][1], o[5] = m.normal[i][2];
        o[6] = m.metallic[i], o[7] = m.roughness[i], o[8] = m.ao[i], o[9] = m.height[i], o[10] = m.opacity[i];
    }
    return p;
}

MatBakeMaps unpack_material_maps(std::span<const f32> p, u32 size) {
    MatBakeMaps m;
    m.size = size;
    const usize count = usize{size} * size;
    if (p.size() < count * kMatBakeChannels) return m;
    m.albedo.resize(count), m.normal.resize(count), m.metallic.resize(count), m.roughness.resize(count);
    m.ao.resize(count), m.height.resize(count), m.opacity.resize(count);
    for (usize i = 0; i < count; ++i) {
        const f32* o = &p[i * kMatBakeChannels];
        m.albedo[i] = {o[0], o[1], o[2]};
        m.normal[i] = {o[3], o[4], o[5]};
        m.metallic[i] = o[6], m.roughness[i] = o[7], m.ao[i] = o[8], m.height[i] = o[9], m.opacity[i] = o[10];
    }
    return m;
}

} // namespace yr::asset
