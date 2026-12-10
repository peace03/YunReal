#include "rig_voxel.hpp"

#include "yunreal/animation/auto_rig.hpp"

#include <algorithm>
#include <cmath>
#include <functional>
#include <limits>
#include <queue>
#include <string>
#include <utility>

namespace yr::animation::rig_detail {

namespace {

constexpr f32 kInf = std::numeric_limits<f32>::infinity();
constexpr u64 kMaxSurfaceSamples = u64{1} << 28;
constexpr u64 kMaxRayCrossings = u64{1} << 26;

struct Crossing {
    u32 column = 0;
    f32 coord = 0.0f;
};

/// Parity of the rays along axis `a` through every column centre; adds one vote per inside cell.
void vote_axis(const VoxelGrid& g, std::span<const Vec3> p, std::span<const u32> idx, int a, std::vector<u8>& votes,
               std::vector<Crossing>& crossings) {
    const int u = (a + 1) % 3;
    const int v = (a + 2) % 3;
    const i32 nu = g.dims[u];
    const i32 nv = g.dims[v];
    // Off-centre rays: mesh vertices on exact cell-centre lines would be hit twice.
    const f64 off_u = 0.5 + 1.37e-4;
    const f64 off_v = 0.5 + 2.71e-4;
    crossings.clear();
    for (usize t = 0; t + 2 < idx.size(); t += 3) {
        const Vec3& A = p[idx[t]];
        const Vec3& B = p[idx[t + 1]];
        const Vec3& C = p[idx[t + 2]];
        const f64 au = (A[u] - g.origin[u]) / g.h, av = (A[v] - g.origin[v]) / g.h;
        const f64 bu = (B[u] - g.origin[u]) / g.h, bv = (B[v] - g.origin[v]) / g.h;
        const f64 cu = (C[u] - g.origin[u]) / g.h, cv = (C[v] - g.origin[v]) / g.h;
        const f64 area = (bu - au) * (cv - av) - (bv - av) * (cu - au);
        if (std::abs(area) < 1e-14) continue;
        const i32 u0 = std::max(0, static_cast<i32>(std::ceil(std::min({au, bu, cu}) - off_u)));
        const i32 u1 = std::min(nu - 1, static_cast<i32>(std::floor(std::max({au, bu, cu}) - off_u)));
        const i32 v0 = std::max(0, static_cast<i32>(std::ceil(std::min({av, bv, cv}) - off_v)));
        const i32 v1 = std::min(nv - 1, static_cast<i32>(std::floor(std::max({av, bv, cv}) - off_v)));
        for (i32 iu = u0; iu <= u1; ++iu) {
            for (i32 iv = v0; iv <= v1; ++iv) {
                const f64 qu = iu + off_u, qv = iv + off_v;
                const f64 w0 = ((bu - qu) * (cv - qv) - (bv - qv) * (cu - qu)) / area;
                const f64 w1 = ((cu - qu) * (av - qv) - (cv - qv) * (au - qu)) / area;
                const f64 w2 = 1.0 - w0 - w1;
                if (w0 < 0.0 || w1 < 0.0 || w2 < 0.0) continue;
                if (crossings.size() >= kMaxRayCrossings) return;
                const f64 coord = w0 * A[a] + w1 * B[a] + w2 * C[a];
                crossings.push_back({static_cast<u32>(iv) * static_cast<u32>(nu) + static_cast<u32>(iu), static_cast<f32>(coord)});
            }
        }
    }
    std::sort(crossings.begin(), crossings.end(),
              [](const Crossing& l, const Crossing& r) { return l.column != r.column ? l.column < r.column : l.coord < r.coord; });
    for (usize i = 0; i < crossings.size();) {
        usize j = i;
        while (j < crossings.size() && crossings[j].column == crossings[i].column) ++j;
        const i32 iu = static_cast<i32>(crossings[i].column % static_cast<u32>(nu));
        const i32 iv = static_cast<i32>(crossings[i].column / static_cast<u32>(nu));
        usize k = i;
        for (i32 ia = 0; ia < g.dims[a]; ++ia) {
            const f32 c = g.origin[a] + (static_cast<f32>(ia) + 0.5f) * g.h;
            while (k < j && crossings[k].coord < c) ++k;
            if (((k - i) & 1u) == 0) continue;
            std::array<i32, 3> xyz{};
            xyz[a] = ia;
            xyz[u] = iu;
            xyz[v] = iv;
            ++votes[g.index(xyz[0], xyz[1], xyz[2])];
        }
        i = j;
    }
}

[[nodiscard]] Result<void> mark_surface(const VoxelGrid& g, std::span<const Vec3> p, std::span<const u32> idx,
                                        std::vector<u8>& surface) {
    std::vector<u32> steps(idx.size() / 3);
    u64 total = 0;
    for (usize t = 0; t < steps.size(); ++t) {
        const Vec3& A = p[idx[3 * t]];
        const Vec3& B = p[idx[3 * t + 1]];
        const Vec3& C = p[idx[3 * t + 2]];
        const f32 e = std::max({glm::length(B - A), glm::length(C - B), glm::length(A - C)});
        const u32 n = static_cast<u32>(std::ceil(e / (0.5f * g.h))) + 1u;
        steps[t] = n;
        total += static_cast<u64>(n + 1) * static_cast<u64>(n + 2) / 2;
        if (total > kMaxSurfaceSamples) {
            return make_error(ErrorCode::InvalidArgument, "Mesh triangles are too large for the voxel resolution.",
                              "surface samples exceed " + std::to_string(kMaxSurfaceSamples));
        }
    }
    for (usize t = 0; t < steps.size(); ++t) {
        const Vec3& A = p[idx[3 * t]];
        const Vec3 ab = p[idx[3 * t + 1]] - A;
        const Vec3 ac = p[idx[3 * t + 2]] - A;
        const u32 n = steps[t];
        for (u32 i = 0; i <= n; ++i) {
            for (u32 j = 0; i + j <= n; ++j) {
                const Vec3 q = A + ab * (static_cast<f32>(i) / static_cast<f32>(n)) + ac * (static_cast<f32>(j) / static_cast<f32>(n));
                const auto c = g.cell_of(q);
                surface[g.index(c[0], c[1], c[2])] = 1;
            }
        }
    }
    return {};
}

template <class Fn>
void for_neighbors26(const VoxelGrid& g, usize cell, Fn&& fn) {
    const auto c = g.coords(cell);
    for (i32 dz = -1; dz <= 1; ++dz) {
        for (i32 dy = -1; dy <= 1; ++dy) {
            for (i32 dx = -1; dx <= 1; ++dx) {
                if ((dx | dy | dz) == 0) continue;
                const i32 x = c[0] + dx, y = c[1] + dy, z = c[2] + dz;
                if (!g.inside(x, y, z)) continue;
                fn(g.index(x, y, z), std::abs(dx) + std::abs(dy) + std::abs(dz));
            }
        }
    }
}

void keep_largest_component(VoxelGrid& g) {
    std::vector<i32> label(g.cell_count(), -1);
    std::vector<usize> stack;
    i32 best = -1;
    usize best_size = 0;
    i32 next = 0;
    for (usize s = 0; s < g.cell_count(); ++s) {
        if (!g.solid[s] || label[s] >= 0) continue;
        usize size = 0;
        label[s] = next;
        stack.push_back(s);
        while (!stack.empty()) {
            const usize c = stack.back();
            stack.pop_back();
            ++size;
            for_neighbors26(g, c, [&](usize n, int) {
                if (g.solid[n] && label[n] < 0) {
                    label[n] = next;
                    stack.push_back(n);
                }
            });
        }
        if (size > best_size) {
            best_size = size;
            best = next;
        }
        ++next;
    }
    for (usize s = 0; s < g.cell_count(); ++s) g.solid[s] = (g.solid[s] && label[s] == best) ? 1 : 0;
}

/// 1D squared distance transform (lower envelope of parabolas over the finite sites), in place
/// over `f` with stride. Sites with f = inf do not contribute.
void edt_1d(std::vector<f32>& f, usize start, usize stride, usize n, std::vector<f32>& d, std::vector<i32>& v,
            std::vector<f32>& z, std::vector<f32>& tmp) {
    for (usize q = 0; q < n; ++q) tmp[q] = f[start + q * stride];
    i64 k = -1;
    const auto at = [&](i32 i) { return tmp[static_cast<usize>(i)]; };
    for (i32 q = 0; q < static_cast<i32>(n); ++q) {
        if (at(q) == kInf) continue;
        while (true) {
            if (k < 0) {
                k = 0;
                v[0] = q;
                z[0] = -kInf;
                z[1] = kInf;
                break;
            }
            const i32 r = v[static_cast<usize>(k)];
            const f32 s = ((at(q) + static_cast<f32>(q) * static_cast<f32>(q)) - (at(r) + static_cast<f32>(r) * static_cast<f32>(r))) /
                          (2.0f * static_cast<f32>(q - r));
            if (s <= z[static_cast<usize>(k)]) {
                --k;
                continue;
            }
            ++k;
            v[static_cast<usize>(k)] = q;
            z[static_cast<usize>(k)] = s;
            z[static_cast<usize>(k) + 1] = kInf;
            break;
        }
    }
    if (k < 0) return; // no finite site: the line stays inf
    usize e = 0;
    for (i32 q = 0; q < static_cast<i32>(n); ++q) {
        while (z[e + 1] < static_cast<f32>(q)) ++e;
        const i32 r = v[e];
        d[static_cast<usize>(q)] = at(r) + static_cast<f32>(q - r) * static_cast<f32>(q - r);
    }
    for (usize q = 0; q < n; ++q) f[start + q * stride] = d[q];
}

} // namespace

std::array<i32, 3> VoxelGrid::coords(usize cell) const noexcept {
    const usize nx = static_cast<usize>(dims[0]);
    const usize ny = static_cast<usize>(dims[1]);
    return {static_cast<i32>(cell % nx), static_cast<i32>((cell / nx) % ny), static_cast<i32>(cell / (nx * ny))};
}

Vec3 VoxelGrid::center(usize cell) const noexcept {
    const auto c = coords(cell);
    return origin + (Vec3(static_cast<f32>(c[0]), static_cast<f32>(c[1]), static_cast<f32>(c[2])) + 0.5f) * h;
}

std::array<i32, 3> VoxelGrid::cell_of(const Vec3& p) const noexcept {
    std::array<i32, 3> c{};
    for (int a = 0; a < 3; ++a) {
        const f32 f = std::floor((p[a] - origin[a]) / h);
        c[a] = static_cast<i32>(std::clamp(f, 0.0f, static_cast<f32>(dims[a] - 1)));
    }
    return c;
}

i32 VoxelGrid::solid_at(const Vec3& p) const noexcept {
    for (int a = 0; a < 3; ++a) {
        const f32 f = (p[a] - origin[a]) / h;
        if (!(f >= 0.0f) || f >= static_cast<f32>(dims[a])) return -1;
    }
    const auto c = cell_of(p);
    return solid_id[index(c[0], c[1], c[2])];
}

Result<VoxelGrid> voxelize(std::span<const Vec3> positions, std::span<const u32> indices, u32 resolution) {
    if (resolution < kMinRigVoxelResolution || resolution > kMaxRigVoxelResolution) {
        return make_error(ErrorCode::InvalidArgument, "voxel_resolution out of range.",
                          std::to_string(kMinRigVoxelResolution) + ".." + std::to_string(kMaxRigVoxelResolution));
    }
    if (positions.empty() || positions.size() > kMaxRigVertices) {
        return make_error(ErrorCode::InvalidArgument, "Vertex count out of range.", "1.." + std::to_string(kMaxRigVertices));
    }
    if (indices.empty() || indices.size() % 3 != 0 || indices.size() / 3 > kMaxRigTriangles) {
        return make_error(ErrorCode::InvalidArgument, "Index count must be a positive multiple of 3 within the triangle limit.",
                          std::to_string(kMaxRigTriangles) + " triangles");
    }
    VoxelGrid g;
    g.bounds_min = Vec3(kInf);
    g.bounds_max = Vec3(-kInf);
    for (const Vec3& p : positions) {
        if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z)) {
            return make_error(ErrorCode::InvalidArgument, "Mesh positions must be finite.");
        }
        g.bounds_min = glm::min(g.bounds_min, p);
        g.bounds_max = glm::max(g.bounds_max, p);
    }
    for (const u32 i : indices) {
        if (i >= positions.size()) return make_error(ErrorCode::InvalidArgument, "Mesh index out of range.");
    }
    const Vec3 ext = g.bounds_max - g.bounds_min;
    const f32 largest = std::max({ext.x, ext.y, ext.z});
    if (!(largest > 1e-6f) || largest > 1e6f) {
        return make_error(ErrorCode::InvalidArgument, "Mesh extent must be within (1e-6, 1e6).");
    }
    g.h = largest / static_cast<f32>(resolution);
    u64 cells = 1;
    for (int a = 0; a < 3; ++a) {
        g.dims[a] = static_cast<i32>(std::ceil(ext[a] / g.h)) + 4;
        cells *= static_cast<u64>(g.dims[a]);
    }
    if (cells > kMaxRigVoxelCells) {
        return make_error(ErrorCode::InvalidArgument, "Voxel grid too large.",
                          std::to_string(cells) + " cells > " + std::to_string(kMaxRigVoxelCells));
    }
    g.origin = g.bounds_min - Vec3(2.0f * g.h);
    g.solid.assign(static_cast<usize>(cells), 0);
    std::vector<u8> votes(static_cast<usize>(cells), 0);
    std::vector<Crossing> crossings;
    for (int a = 0; a < 3; ++a) vote_axis(g, positions, indices, a, votes, crossings);
    if (auto s = mark_surface(g, positions, indices, g.solid); !s) return std::unexpected(s.error());
    for (usize c = 0; c < g.solid.size(); ++c) g.solid[c] = (g.solid[c] || votes[c] >= 2) ? 1 : 0;
    // The padding ring stays empty so every solid cell has an empty cell within reach.
    for (usize c = 0; c < g.solid.size(); ++c) {
        const auto xyz = g.coords(c);
        for (int a = 0; a < 3; ++a) {
            if (xyz[a] == 0 || xyz[a] == g.dims[a] - 1) g.solid[c] = 0;
        }
    }
    keep_largest_component(g);
    g.solid_id.assign(g.solid.size(), -1);
    for (usize c = 0; c < g.solid.size(); ++c) {
        if (!g.solid[c]) continue;
        g.solid_id[c] = static_cast<i32>(g.cells.size());
        g.cells.push_back(static_cast<u32>(c));
    }
    if (g.cells.empty()) return make_error(ErrorCode::InvalidArgument, "Mesh has no interior at this voxel resolution.");
    return g;
}

std::vector<f32> interior_distance(const VoxelGrid& g) {
    std::vector<f32> f(g.cell_count());
    for (usize c = 0; c < f.size(); ++c) f[c] = g.solid[c] ? kInf : 0.0f;
    const usize nx = static_cast<usize>(g.dims[0]), ny = static_cast<usize>(g.dims[1]), nz = static_cast<usize>(g.dims[2]);
    const usize nmax = std::max({nx, ny, nz});
    std::vector<f32> d(nmax), z(nmax + 1), tmp(nmax);
    std::vector<i32> v(nmax);
    for (usize k = 0; k < nz; ++k)
        for (usize j = 0; j < ny; ++j) edt_1d(f, (k * ny + j) * nx, 1, nx, d, v, z, tmp);
    for (usize k = 0; k < nz; ++k)
        for (usize i = 0; i < nx; ++i) edt_1d(f, k * ny * nx + i, nx, ny, d, v, z, tmp);
    for (usize j = 0; j < ny; ++j)
        for (usize i = 0; i < nx; ++i) edt_1d(f, j * nx + i, nx * ny, nz, d, v, z, tmp);
    for (auto& x : f) x = std::sqrt(x) * g.h;
    return f;
}

void shortest_paths(const VoxelGrid& g, std::span<const DijkstraSeed> seeds, std::span<const f32> node_cost,
                    std::vector<f32>& dist, std::vector<i32>* pred) {
    const usize n = g.cells.size();
    dist.assign(n, kInf);
    if (pred) pred->assign(n, -1);
    using Item = std::pair<f32, i32>;
    std::priority_queue<Item, std::vector<Item>, std::greater<>> heap;
    for (const auto& s : seeds) {
        if (s.id < 0 || static_cast<usize>(s.id) >= n) continue;
        if (s.distance < dist[static_cast<usize>(s.id)]) {
            dist[static_cast<usize>(s.id)] = s.distance;
            heap.push({s.distance, s.id});
        }
    }
    const f32 step[4] = {0.0f, g.h, g.h * std::sqrt(2.0f), g.h * std::sqrt(3.0f)};
    const bool costed = node_cost.size() == n;
    while (!heap.empty()) {
        const auto [d, id] = heap.top();
        heap.pop();
        if (d > dist[static_cast<usize>(id)]) continue;
        const f32 cu = costed ? node_cost[static_cast<usize>(id)] : 1.0f;
        for_neighbors26(g, g.cells[static_cast<usize>(id)], [&](usize cell, int manhattan) {
            const i32 nb = g.solid_id[cell];
            if (nb < 0) return;
            const f32 w = costed ? 0.5f * (cu + node_cost[static_cast<usize>(nb)]) : 1.0f;
            const f32 nd = d + step[manhattan] * w;
            if (nd < dist[static_cast<usize>(nb)]) {
                dist[static_cast<usize>(nb)] = nd;
                if (pred) (*pred)[static_cast<usize>(nb)] = id;
                heap.push({nd, nb});
            }
        });
    }
}

} // namespace yr::animation::rig_detail
