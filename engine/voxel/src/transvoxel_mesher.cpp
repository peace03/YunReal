// Item 213: Transvoxel chunk mesher (regular + transition cells, transvoxel_tables.hpp).
#include "yunreal/voxel/transvoxel_mesher.hpp"

#include "transvoxel_tables.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <vector>

namespace yr::voxel {

namespace {

constexpr i32 N = kChunkSamples;
constexpr u32 kNone = std::numeric_limits<u32>::max();
// Table winding vs. this engine's CCW-outward convention (outward = toward positive SDF).
constexpr bool kRegularFlip = false;
constexpr bool kTransitionFlip = false;

using I3 = std::array<i32, 3>;

/// In-plane axes (U, V) of a transition face with U x V pointing out of the chunk.
struct FaceFrame {
    int axis;
    bool positive;
    int u;
    int v;
};
constexpr std::array<FaceFrame, 6> kFaces{{{0, false, 2, 1},
                                          {0, true, 1, 2},
                                          {1, false, 0, 2},
                                          {1, true, 2, 0},
                                          {2, false, 1, 0},
                                          {2, true, 0, 1}}};

/// Sample (0..8) of the full-resolution face at bit b of the 9-bit transition case.
constexpr std::array<u32, 9> kTransitionCaseOrder{0, 1, 2, 5, 8, 7, 6, 3, 4};
/// Half-resolution samples 9..C sit over full-resolution corners 0, 2, 6, 8.
constexpr std::array<u32, 4> kHalfResCorner{0, 2, 6, 8};

struct Mesher {
    const ChunkData& data;
    MeshOptions opt;
    u8 mask = 0;
    I3 origin{};
    i32 stride = 1;
    VoxelMesh out;
    std::vector<u32>& fine;
    std::vector<u32>& coarse;

    [[nodiscard]] f32 value(const I3& p) const { return data.values[sample_index(p[0], p[1], p[2])]; }

    [[nodiscard]] std::array<f32, 3> gradient(const I3& p) const {
        std::array<f32, 3> g{};
        for (int a = 0; a < 3; ++a) {
            I3 lo = p, hi = p;
            --lo[a];
            ++hi[a];
            g[a] = value(hi) - value(lo);
        }
        return g;
    }

    [[nodiscard]] static usize cache_index(const I3& p, int axis) {
        return (static_cast<usize>(p[2]) * N * N + static_cast<usize>(p[1]) * N + static_cast<usize>(p[0])) * 3u +
               static_cast<usize>(axis);
    }

    /// Vertex on the edge from grid point `a` to a + len along `axis` (a is the lower end).
    u32 edge_vertex(const I3& a, int axis, i32 len, bool half_res) {
        std::vector<u32>& cache = half_res ? coarse : fine;
        const usize ci = cache_index(a, axis);
        if (cache[ci] != kNone) return cache[ci];
        I3 b = a;
        b[axis] += len;
        const f32 va = value(a);
        const f32 vb = value(b);
        const f32 t = va / (va - vb);
        VoxelVertex vert;
        for (int c = 0; c < 3; ++c) {
            const i32 wa = origin[c] + a[c] * stride;
            const i32 wb = origin[c] + b[c] * stride;
            vert.position[c] = (static_cast<f32>(wa) + t * static_cast<f32>(wb - wa)) * opt.voxel_size_m;
        }
        if (!half_res && opt.transition_width > 0.0f && mask != 0) displace(vert.position);
        const auto ga = gradient(a);
        const auto gb = gradient(b);
        std::array<f32, 3> n{ga[0] + t * (gb[0] - ga[0]), ga[1] + t * (gb[1] - ga[1]), ga[2] + t * (gb[2] - ga[2])};
        const f32 len2 = n[0] * n[0] + n[1] * n[1] + n[2] * n[2];
        if (len2 > 1e-20f && std::isfinite(len2)) {
            const f32 inv = 1.0f / std::sqrt(len2);
            vert.normal = {n[0] * inv, n[1] * inv, n[2] * inv};
        }
        // Any unit tangent perpendicular to the normal (no UVs: the material projects triplanar).
        const auto& nn = vert.normal;
        std::array<f32, 3> r = std::abs(nn[1]) < 0.99f ? std::array<f32, 3>{0.0f, 1.0f, 0.0f}
                                                         : std::array<f32, 3>{1.0f, 0.0f, 0.0f};
        std::array<f32, 3> tg{r[1] * nn[2] - r[2] * nn[1], r[2] * nn[0] - r[0] * nn[2], r[0] * nn[1] - r[1] * nn[0]};
        const f32 tl = std::sqrt(tg[0] * tg[0] + tg[1] * tg[1] + tg[2] * tg[2]);
        if (tl > 1e-12f) vert.tangent = {tg[0] / tl, tg[1] / tl, tg[2] / tl, 1.0f};
        const u32 id = static_cast<u32>(out.vertices.size());
        out.vertices.push_back(vert);
        cache[ci] = id;
        return id;
    }

    /// Shrinks the outer cell layer along each transition face to [width, 1] of a cell.
    void displace(std::array<f32, 3>& p) const {
        const f32 cell = static_cast<f32>(stride) * opt.voxel_size_m;
        for (usize f = 0; f < kFaces.size(); ++f) {
            if ((mask & (1u << f)) == 0u) continue;
            const FaceFrame& fr = kFaces[f];
            const f32 lo = static_cast<f32>(origin[fr.axis]) * opt.voxel_size_m;
            const f32 hi = lo + static_cast<f32>(kChunkCells) * cell;
            const f32 dist = fr.positive ? (hi - p[fr.axis]) / cell : (p[fr.axis] - lo) / cell;
            if (dist >= 1.0f) continue;
            const f32 shift = opt.transition_width * (1.0f - std::max(dist, 0.0f)) * cell;
            p[fr.axis] += fr.positive ? -shift : shift;
        }
    }

    void emit(u32 a, u32 b, u32 c, bool flip) {
        if (a == b || b == c || a == c) return;
        if (flip) std::swap(b, c);
        out.indices.insert(out.indices.end(), {a, b, c});
    }

    void regular_cells() {
        std::array<f32, 8> v{};
        std::array<u32, 12> ids{};
        for (i32 z = 0; z < kChunkCells; ++z) {
            for (i32 y = 0; y < kChunkCells; ++y) {
                for (i32 x = 0; x < kChunkCells; ++x) {
                    u32 code = 0;
                    for (u32 i = 0; i < 8; ++i) {
                        v[i] = data.values[sample_index(x + static_cast<i32>(i & 1u), y + static_cast<i32>((i >> 1u) & 1u),
                                                        z + static_cast<i32>((i >> 2u) & 1u))];
                        code |= (v[i] < 0.0f ? 1u : 0u) << i;
                    }
                    if (code == 0u || code == 255u) continue;
                    const tv::CellGeometry geo = tv::regular_cell_data(tv::regular_cell_class(code));
                    for (u32 k = 0; k < geo.vertex_count; ++k) {
                        const u16 e = tv::regular_vertex_data(code, k);
                        const u32 c0 = (e >> 4u) & 0x0Fu;
                        const u32 c1 = e & 0x0Fu;
                        const I3 p0{x + static_cast<i32>(c0 & 1u), y + static_cast<i32>((c0 >> 1u) & 1u),
                                    z + static_cast<i32>((c0 >> 2u) & 1u)};
                        const I3 p1{x + static_cast<i32>(c1 & 1u), y + static_cast<i32>((c1 >> 1u) & 1u),
                                    z + static_cast<i32>((c1 >> 2u) & 1u)};
                        const int axis = p0[0] != p1[0] ? 0 : (p0[1] != p1[1] ? 1 : 2);
                        ids[k] = edge_vertex(p0[axis] < p1[axis] ? p0 : p1, axis, 1, false);
                    }
                    for (u32 t = 0; t < geo.triangle_count; ++t) {
                        emit(ids[geo.indices[3 * t]], ids[geo.indices[3 * t + 1]], ids[geo.indices[3 * t + 2]],
                             kRegularFlip);
                        ++out.regular_triangles;
                    }
                }
            }
        }
    }

    void transition_cells() {
        constexpr i32 kCells = kChunkCells / 2;
        std::array<I3, 9> pos{};
        std::array<f32, 9> v{};
        std::array<u32, 12> ids{};
        for (usize f = 0; f < kFaces.size(); ++f) {
            if ((mask & (1u << f)) == 0u) continue;
            const FaceFrame& fr = kFaces[f];
            for (i32 cv = 0; cv < kCells; ++cv) {
                for (i32 cu = 0; cu < kCells; ++cu) {
                    for (i32 j = 0; j < 3; ++j) {
                        for (i32 i = 0; i < 3; ++i) {
                            I3 p{};
                            p[fr.axis] = fr.positive ? kChunkCells : 0;
                            p[fr.u] = 2 * cu + i;
                            p[fr.v] = 2 * cv + j;
                            pos[static_cast<usize>(i + 3 * j)] = p;
                            v[static_cast<usize>(i + 3 * j)] = value(p);
                        }
                    }
                    u32 code = 0;
                    for (u32 b = 0; b < 9; ++b) code |= (v[kTransitionCaseOrder[b]] < 0.0f ? 1u : 0u) << b;
                    if (code == 0u || code == 511u) continue;
                    const u8 cls = tv::transition_cell_class(code);
                    const tv::CellGeometry geo = tv::transition_cell_data(cls & 0x7Fu);
                    bool ok = true;
                    for (u32 k = 0; k < geo.vertex_count && ok; ++k) {
                        const u16 e = tv::transition_vertex_data(code, k);
                        u32 s0 = (e >> 4u) & 0x0Fu;
                        u32 s1 = e & 0x0Fu;
                        const bool half = s0 >= 9u;
                        if (half != (s1 >= 9u)) {
                            ok = false; // never in the tables: edges stay within one face
                            break;
                        }
                        if (half) {
                            s0 = kHalfResCorner[s0 - 9u];
                            s1 = kHalfResCorner[s1 - 9u];
                        }
                        const I3& p0 = pos[s0];
                        const I3& p1 = pos[s1];
                        const int axis = p0[0] != p1[0] ? 0 : (p0[1] != p1[1] ? 1 : 2);
                        ids[k] = edge_vertex(p0[axis] < p1[axis] ? p0 : p1, axis, half ? 2 : 1, half);
                    }
                    if (!ok) continue;
                    const bool flip = ((cls & 0x80u) != 0u) != kTransitionFlip;
                    for (u32 t = 0; t < geo.triangle_count; ++t) {
                        emit(ids[geo.indices[3 * t]], ids[geo.indices[3 * t + 1]], ids[geo.indices[3 * t + 2]], flip);
                        ++out.transition_triangles;
                    }
                }
            }
        }
    }
};

} // namespace

VoxelMesh mesh_chunk(const ChunkData& data, const ChunkKey& key, u8 transition_mask, const MeshOptions& options) {
    if (!data.has_surface || data.values.size() != kStoreCount) return {};
    thread_local std::vector<u32> fine;
    thread_local std::vector<u32> coarse;
    const usize cache_size = static_cast<usize>(N) * N * N * 3u;
    fine.assign(cache_size, kNone);
    coarse.assign(cache_size, kNone);
    MeshOptions opt = options;
    opt.transition_width = std::clamp(opt.transition_width, 0.0f, 0.5f);
    Mesher m{.data = data, .opt = opt, .mask = static_cast<u8>(transition_mask & 0x3Fu), .origin = chunk_origin(key),
             .stride = lod_stride(key.lod), .out = {}, .fine = fine, .coarse = coarse};
    m.out.vertices.reserve(4096);
    m.out.indices.reserve(4096 * 6);
    m.regular_cells();
    m.transition_cells();
    if (!m.out.vertices.empty()) {
        std::array<f32, 6> b{std::numeric_limits<f32>::max(), std::numeric_limits<f32>::max(),
                             std::numeric_limits<f32>::max(), -std::numeric_limits<f32>::max(),
                             -std::numeric_limits<f32>::max(), -std::numeric_limits<f32>::max()};
        for (const VoxelVertex& vert : m.out.vertices) {
            for (int a = 0; a < 3; ++a) {
                b[a] = std::min(b[a], vert.position[a]);
                b[a + 3] = std::max(b[a + 3], vert.position[a]);
            }
        }
        m.out.bounds = b;
    }
    return std::move(m.out);
}

} // namespace yr::voxel
