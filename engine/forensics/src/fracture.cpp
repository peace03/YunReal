// Item 205 (Phase D1-c): Voronoi pre-fracture with manifold (fracture.hpp).
#include "yunreal/forensics/fracture.hpp"

#include <manifold/manifold.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <numeric>

namespace yr::forensics {

namespace {

/// splitmix64: deterministic across platforms (std distributions are not).
struct Rng {
    u64 s;
    [[nodiscard]] u64 next() noexcept {
        u64 z = (s += 0x9E3779B97F4A7C15ull);
        z = (z ^ (z >> 30u)) * 0xBF58476D1CE4E5B9ull;
        z = (z ^ (z >> 27u)) * 0x94D049BB133111EBull;
        return z ^ (z >> 31u);
    }
    [[nodiscard]] f64 unit() noexcept { return static_cast<f64>(next() >> 11u) * (1.0 / 9007199254740992.0); }
};

using V3 = manifold::vec3;

[[nodiscard]] V3 to_v3(const Vec3& v) { return {v.x, v.y, v.z}; }

[[nodiscard]] f64 corner_radius(const manifold::Box& b, const V3& p) {
    f64 r = 0.0;
    for (int c = 0; c < 8; ++c) {
        const V3 q((c & 1) ? b.max.x : b.min.x, (c & 2) ? b.max.y : b.min.y, (c & 4) ? b.max.z : b.min.z);
        r = (std::max)(r, manifold::la::length(q - p));
    }
    return r;
}

} // namespace

FractureSource make_box_source(const Vec3& h) {
    FractureSource s{.is_box = true};
    for (int c = 0; c < 8; ++c) {
        s.positions.emplace_back((c & 1) ? h.x : -h.x, (c & 2) ? h.y : -h.y, (c & 4) ? h.z : -h.z);
    }
    // Outward-facing triangles (counter-clockwise seen from outside).
    s.indices = {0, 2, 3, 0, 3, 1, 4, 5, 7, 4, 7, 6, 0, 1, 5, 0, 5, 4,
                 2, 6, 7, 2, 7, 3, 0, 4, 6, 0, 6, 2, 1, 3, 7, 1, 7, 5};
    return s;
}

Result<FractureResult> fracture_voronoi(const FractureSource& source, const FractureDesc& desc) {
    const auto t0 = std::chrono::steady_clock::now();
    if (source.positions.empty() || source.indices.size() < 12u || source.indices.size() % 3u != 0u) {
        return make_error(ErrorCode::InvalidArgument, "Fracture source needs a closed triangle mesh.");
    }
    if (desc.pieces == 0u || desc.pieces > 1024u) {
        return make_error(ErrorCode::InvalidArgument, "Fracture pieces must be in 1..1024.");
    }
    manifold::MeshGL gl;
    gl.numProp = 3;
    for (const Vec3& p : source.positions) gl.vertProperties.insert(gl.vertProperties.end(), {p.x, p.y, p.z});
    gl.triVerts.assign(source.indices.begin(), source.indices.end());
    if (!source.is_box) gl.Merge(); // glTF meshes split vertices at UV / normal seams
    const manifold::Manifold solid(gl);
    if (solid.Status() != manifold::Manifold::Error::NoError || solid.IsEmpty()) {
        return make_error(ErrorCode::InvalidArgument, "Fracture source is not a closed manifold mesh.");
    }
    FractureResult out;
    out.source_volume = static_cast<f32>(solid.Volume());
    const manifold::Box box = solid.BoundingBox();
    const V3 size = box.max - box.min;

    // Seeds: uniform in the bounds, `impact_bias` of them pulled toward the impact point (closer
    // seeds = smaller shards around it). Thin axes keep their seeds in the middle plane.
    Rng rng{.s = 0x5EEDull ^ (static_cast<u64>(desc.seed) * 0x9E3779B97F4A7C15ull)};
    V3 impact = to_v3(desc.impact_point);
    for (int a = 0; a < 3; ++a) impact[a] = std::clamp(impact[a], box.min[a], box.max[a]);
    const f64 reach = manifold::la::length(size) * 0.5;
    const f64 thin = (std::min)({size.x, size.y, size.z});
    std::vector<V3> seeds;
    seeds.reserve(desc.pieces);
    for (u32 i = 0; i < desc.pieces; ++i) {
        V3 p(box.min.x + rng.unit() * size.x, box.min.y + rng.unit() * size.y, box.min.z + rng.unit() * size.z);
        if (rng.unit() < static_cast<f64>(std::clamp(desc.impact_bias, 0.0f, 1.0f))) {
            const f64 a = rng.unit() * 6.283185307179586;
            const f64 b = std::acos(1.0 - 2.0 * rng.unit());
            const f64 r = reach * std::pow(rng.unit(), 1.6);
            p = impact + V3(std::sin(b) * std::cos(a), std::cos(b), std::sin(b) * std::sin(a)) * r;
        }
        for (int a = 0; a < 3; ++a) {
            if (size[a] <= thin * 1.0001 && size[a] < 0.25 * reach) p[a] = (box.min[a] + box.max[a]) * 0.5;
            p[a] = std::clamp(p[a], box.min[a] + size[a] * 1e-4, box.max[a] - size[a] * 1e-4);
        }
        seeds.push_back(p);
    }

    const manifold::Manifold bounds_cube = manifold::Manifold::Cube(size).Translate(box.min);
    std::vector<u32> order(seeds.size());
    for (u32 i = 0; i < seeds.size(); ++i) {
        const V3 si = seeds[i];
        std::iota(order.begin(), order.end(), 0u);
        std::sort(order.begin(), order.end(), [&](u32 a, u32 b) {
            const f64 da = manifold::la::length2(seeds[a] - si);
            const f64 db = manifold::la::length2(seeds[b] - si);
            return da != db ? da < db : a < b;
        });
        manifold::Manifold cell = bounds_cube;
        f64 radius = corner_radius(cell.BoundingBox(), si);
        for (const u32 j : order) {
            if (j == i) continue;
            const V3 d = seeds[j] - si;
            const f64 dist = manifold::la::length(d);
            if (dist < 1e-9) continue; // duplicate seed: the lower index keeps the cell
            if (dist * 0.5 > radius) break; // no farther seed reaches this cell
            const V3 n = -d / dist;    // keeps the side of seed i
            cell = cell.TrimByPlane(n, manifold::la::dot((si + seeds[j]) * 0.5, n));
            ++out.plane_trims;
            if (cell.IsEmpty()) break;
            radius = corner_radius(cell.BoundingBox(), si);
        }
        if (!source.is_box && !cell.IsEmpty()) cell = cell ^ solid;
        if (cell.IsEmpty()) continue;
        const manifold::MeshGL m = cell.GetMeshGL();
        const usize np = m.numProp;
        const auto pos = [&](u32 v) {
            return Vec3(m.vertProperties[v * np], m.vertProperties[v * np + 1], m.vertProperties[v * np + 2]);
        };
        // Volume-weighted centroid of the closed mesh (tetrahedra against the origin).
        f64 vol6 = 0.0;
        glm::dvec3 acc(0.0);
        for (usize t = 0; t + 2 < m.triVerts.size(); t += 3) {
            const glm::dvec3 a(pos(m.triVerts[t])), b(pos(m.triVerts[t + 1])), c(pos(m.triVerts[t + 2]));
            const f64 v = glm::dot(a, glm::cross(b, c));
            vol6 += v;
            acc += v * (a + b + c);
        }
        if (!(vol6 > 1e-12)) continue;
        const Vec3 center(acc / (4.0 * vol6));
        FracturePiece piece{.center = center, .volume = static_cast<f32>(vol6 / 6.0),
                            .first_index = static_cast<u32>(out.indices.size())};
        Vec3 lo(1e30f), hi(-1e30f);
        for (usize v = 0; v < m.vertProperties.size() / np; ++v) {
            const Vec3 p = pos(static_cast<u32>(v)) - center;
            piece.hull.push_back(p);
            lo = glm::min(lo, p);
            hi = glm::max(hi, p);
        }
        piece.bounds = {lo.x, lo.y, lo.z, hi.x, hi.y, hi.z};
        for (usize t = 0; t + 2 < m.triVerts.size(); t += 3) {
            const Vec3 a = pos(m.triVerts[t]) - center, b = pos(m.triVerts[t + 1]) - center,
                       c = pos(m.triVerts[t + 2]) - center;
            const Vec3 cr = glm::cross(b - a, c - a);
            const f32 len = glm::length(cr);
            if (!(len > 1e-12f)) continue;
            const Vec3 n = cr / len;
            for (const Vec3& p : {a, b, c}) {
                const Vec3 w = p + center;
                out.indices.push_back(static_cast<u32>(out.vertices.size()));
                out.vertices.push_back(asset::Vertex{.position = {p.x, p.y, p.z},
                                                     .normal = {n.x, n.y, n.z},
                                                     .tangent = {1.0f, 0.0f, 0.0f, 1.0f},
                                                     .uv0 = {w.x * desc.uv_scale, w.y * desc.uv_scale}});
            }
        }
        piece.index_count = static_cast<u32>(out.indices.size()) - piece.first_index;
        out.pieces_volume += piece.volume;
        out.pieces.push_back(std::move(piece));
    }
    out.build_ms = std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now() - t0).count();
    if (out.pieces.empty()) return make_error(ErrorCode::InvalidArgument, "Fracture produced no piece.");
    return out;
}

} // namespace yr::forensics
