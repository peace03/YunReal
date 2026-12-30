// Catmull-Clark subdivision of the "Nobody" control cage (EddizEge/nobody, MIT; see
// assets/third_party/nobody/LICENSE.txt). The vertex order matches the original generator.
#include "portrait_mesh.hpp"

#include <algorithm>

namespace yr::render::portrait {

SubdivisionLevel::SubdivisionLevel(u32 vertices, std::vector<Quad> quads, const CreaseMap& creases)
    : vertices_(vertices), quads_(std::move(quads)) {
    std::unordered_map<u64, u32> index;
    index.reserve(quads_.size() * 2 + 64);
    std::vector<Quad> face_edges(quads_.size());
    for (u32 f = 0; f < quads_.size(); ++f) {
        for (u32 j = 0; j < 4; ++j) {
            const u32 p = quads_[f][j];
            const u32 q = quads_[f][(j + 1) % 4];
            const auto [it, inserted] = index.try_emplace(edge_key(p, q), static_cast<u32>(edges_.size()));
            if (inserted) {
                edges_.push_back({.a = std::min(p, q), .b = std::max(p, q), .face0 = f});
            } else {
                edges_[it->second].face1 = static_cast<i32>(f);
            }
            face_edges[f][j] = it->second;
        }
    }
    for (u32 e = 0; e < edges_.size(); ++e) {
        Edge& edge = edges_[e];
        if (edge.face1 < 0) {
            edge.sharpness = 9.0; // open border
            continue;
        }
        if (const auto it = creases.find(edge_key(edge.a, edge.b)); it != creases.end()) edge.sharpness = it->second;
        if (edge.sharpness > 1.0) {
            fine_creases_[edge_key(edge.a, vertices_ + e)] = edge.sharpness - 1.0;
            fine_creases_[edge_key(edge.b, vertices_ + e)] = edge.sharpness - 1.0;
        }
    }
    const u32 first_face = vertices_ + static_cast<u32>(edges_.size());
    fine_vertices_ = first_face + static_cast<u32>(quads_.size());
    fine_quads_.reserve(quads_.size() * 4);
    for (u32 f = 0; f < quads_.size(); ++f) {
        const Quad& q = quads_[f];
        Quad e = face_edges[f];
        for (u32& v : e) v += vertices_;
        const u32 z = first_face + f;
        fine_quads_.push_back({q[0], e[0], z, e[3]});
        fine_quads_.push_back({e[0], q[1], e[1], z});
        fine_quads_.push_back({z, e[1], q[2], e[2]});
        fine_quads_.push_back({e[3], z, e[2], q[3]});
    }
}

std::vector<f64> SubdivisionLevel::carry(const std::vector<f64>& x, u32 dims) const {
    const usize n = vertices_;
    std::vector<f64> out(usize{fine_vertices_} * dims);
    std::vector<f64> face_sum(quads_.size() * dims);
    std::vector<f64> opposite(n * dims), ring(n * dims), crease_ring(n * dims);
    std::vector<f64> valence(n), crease_count(n), crease_sum(n);
    for (usize f = 0; f < quads_.size(); ++f) {
        for (u32 j = 0; j < 4; ++j) {
            for (u32 d = 0; d < dims; ++d) {
                face_sum[f * dims + d] += x[usize{quads_[f][j]} * dims + d];
                opposite[usize{quads_[f][j]} * dims + d] += x[usize{quads_[f][(j + 2) % 4]} * dims + d];
            }
        }
    }
    for (usize i = 0; i < edges_.size(); ++i) {
        const Edge& e = edges_[i];
        const f64 t = std::min(1.0, e.sharpness);
        const bool sharp = e.sharpness > 0.0;
        for (u32 d = 0; d < dims; ++d) {
            const f64 xa = x[usize{e.a} * dims + d];
            const f64 xb = x[usize{e.b} * dims + d];
            f64 v = (0.375 + 0.125 * t) * (xa + xb);
            if (t < 1.0) {
                const f64 other = face_sum[usize{e.face0} * dims + d] + face_sum[static_cast<usize>(e.face1) * dims + d];
                v += (1.0 - t) / 16.0 * (other - 2.0 * (xa + xb));
            }
            out[(n + i) * dims + d] = v;
            ring[usize{e.a} * dims + d] += xb;
            ring[usize{e.b} * dims + d] += xa;
            if (sharp) {
                crease_ring[usize{e.a} * dims + d] += xb;
                crease_ring[usize{e.b} * dims + d] += xa;
            }
        }
        for (const u32 v : {e.a, e.b}) {
            valence[v] += 1.0;
            crease_count[v] += sharp ? 1.0 : 0.0;
            crease_sum[v] += e.sharpness;
        }
    }
    for (usize v = 0; v < n; ++v) {
        const f64 k = valence[v];
        const f64 r = crease_count[v] >= 2.0 ? std::min(1.0, crease_sum[v] / crease_count[v]) : 0.0;
        for (u32 d = 0; d < dims; ++d) {
            const usize i = v * dims + d;
            f64 value = 0.0;
            if (r < 1.0) {
                value += (1.0 - r) * (x[i] * (1.0 - 7.0 / (4.0 * k)) + 1.5 / (k * k) * ring[i] + 0.25 / (k * k) * opposite[i]);
            }
            if (r > 0.0) value += r * (crease_count[v] == 2.0 ? 0.75 * x[i] + 0.125 * crease_ring[i] : x[i]);
            out[i] = value;
        }
    }
    for (usize i = 0; i < face_sum.size(); ++i) out[(n + edges_.size()) * dims + i] = 0.25 * face_sum[i];
    return out;
}

} // namespace yr::render::portrait
