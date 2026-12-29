// Item 211 (Phase E1): meshoptimizer analysis, attribute-aware automatic LODs, generic attribute
// simplification (skinned LODs) and meshlet statistics. Nothing here is called by the existing
// load / render paths unless a caller opts in.
#include "yunreal/asset/mesh_optimize.hpp"

#include "scene_glb_internal.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <meshoptimizer.h>

namespace yr::asset {

namespace {

using Clock = std::chrono::steady_clock;
[[nodiscard]] f64 ms_since(Clock::time_point t0) {
    return std::chrono::duration<f64, std::milli>(Clock::now() - t0).count();
}

[[nodiscard]] bool indices_valid(const MeshAsset& m) {
    return !m.vertices.empty() && m.indices.size() % 3 == 0 &&
           std::ranges::none_of(m.indices, [&](u32 i) { return i >= m.vertices.size(); });
}

[[nodiscard]] std::vector<LodRange> source_ranges(const MeshAsset& m) {
    std::vector<LodRange> r;
    for (const SubMesh& s : m.submeshes) r.push_back({.first_index = s.first_index, .index_count = s.index_count});
    if (r.empty()) r.push_back({.first_index = 0, .index_count = static_cast<u32>(m.indices.size())});
    return r;
}

[[nodiscard]] f32 bounding_radius(const MeshAsset& m) {
    std::array<f32, 3> lo{1e30f, 1e30f, 1e30f}, hi{-1e30f, -1e30f, -1e30f};
    for (const Vertex& v : m.vertices) {
        for (int k = 0; k < 3; ++k) {
            lo[k] = (std::min)(lo[k], v.position[k]);
            hi[k] = (std::max)(hi[k], v.position[k]);
        }
    }
    const f32 dx = hi[0] - lo[0], dy = hi[1] - lo[1], dz = hi[2] - lo[2];
    return 0.5f * std::sqrt(dx * dx + dy * dy + dz * dz);
}

} // namespace

MeshOrderStats analyze_mesh_order(const MeshAsset& m) {
    MeshOrderStats s;
    if (!indices_valid(m) || m.indices.empty()) return s;
    const auto vc = meshopt_analyzeVertexCache(m.indices.data(), m.indices.size(), m.vertices.size(), 16, 0, 0);
    const auto od = meshopt_analyzeOverdraw(m.indices.data(), m.indices.size(), m.vertices.front().position.data(),
                                            m.vertices.size(), sizeof(Vertex));
    const auto vf = meshopt_analyzeVertexFetch(m.indices.data(), m.indices.size(), m.vertices.size(), sizeof(Vertex));
    return {.acmr = vc.acmr, .atvr = vc.atvr, .overdraw = od.overdraw, .overfetch = vf.overfetch};
}

MeshAsset optimize_mesh_order(const MeshAsset& in) {
    MeshAsset m = in;
    m.meshlets.clear();
    if (!indices_valid(m) || m.indices.empty()) return m;
    for (const LodRange& r : source_ranges(m)) {
        if (r.index_count == 0 || r.index_count % 3 != 0 || r.first_index + r.index_count > m.indices.size()) continue;
        u32* idx = m.indices.data() + r.first_index;
        meshopt_optimizeVertexCache(idx, idx, r.index_count, m.vertices.size());
        meshopt_optimizeOverdraw(idx, idx, r.index_count, m.vertices.front().position.data(), m.vertices.size(),
                                 sizeof(Vertex), 1.05f);
    }
    std::vector<u32> remap(m.vertices.size());
    const usize unique = meshopt_optimizeVertexFetchRemap(remap.data(), m.indices.data(), m.indices.size(), m.vertices.size());
    meshopt_remapIndexBuffer(m.indices.data(), m.indices.data(), m.indices.size(), remap.data());
    std::vector<Vertex> verts(unique);
    meshopt_remapVertexBuffer(verts.data(), m.vertices.data(), m.vertices.size(), sizeof(Vertex), remap.data());
    if (!m.colors.empty()) {
        std::vector<u32> colors(unique);
        meshopt_remapVertexBuffer(colors.data(), m.colors.data(), m.colors.size(), sizeof(u32), remap.data());
        m.colors = std::move(colors);
    }
    m.vertices = std::move(verts);
    return m;
}

AttributeSimplifyResult simplify_with_attributes(const AttributeSimplifyDesc& d) {
    AttributeSimplifyResult out;
    const usize nv = d.positions.size();
    const usize ac = d.attribute_weights.size();
    if (nv == 0 || d.indices.size() < 3 || d.indices.size() % 3 != 0 || ac > 32 || d.attributes.size() != nv * ac) {
        out.indices.assign(d.indices.begin(), d.indices.end());
        return out;
    }
    const usize target = static_cast<usize>(static_cast<f64>(d.indices.size() / 3) * std::clamp(d.target_ratio, 0.0f, 1.0f)) * 3u;
    out.indices.resize(d.indices.size());
    const auto run = [&](unsigned int options) {
        f32 err = 0.0f;
        const usize n = meshopt_simplifyWithAttributes(
            out.indices.data(), d.indices.data(), d.indices.size(), d.positions.front().data(), nv, sizeof(std::array<f32, 3>),
            ac ? d.attributes.data() : nullptr, ac * sizeof(f32), ac ? d.attribute_weights.data() : nullptr, ac, nullptr,
            target, 1.0f, options, &err);
        out.meshopt_error = err;
        return n;
    };
    usize count = run(0u);
    if (d.permissive_fallback && count > target + target / 20u + 3u) {
        count = run(meshopt_SimplifyPermissive);
        out.permissive = true;
    }
    out.indices.resize(count);
    meshopt_optimizeVertexCache(out.indices.data(), out.indices.data(), count, nv);
    return out;
}

AutoLodResult generate_auto_lods(const MeshAsset& m, const AutoLodDesc& d) {
    AutoLodResult res;
    if (!indices_valid(m) || m.indices.empty()) return res;
    const auto t0 = Clock::now();
    res.bounding_radius = bounding_radius(m);
    const f32 scale = meshopt_simplifyScale(m.vertices.front().position.data(), m.vertices.size(), sizeof(Vertex));
    const std::vector<LodRange> ranges = source_ranges(m);
    const unsigned int lock = ranges.size() > 1 ? meshopt_SimplifyLockBorder : 0u;
    // Vertex layout: position(3) normal(3) tangent(4) uv0(2) -> attributes start at normal.
    const std::array<f32, 9> weights{d.normal_weight, d.normal_weight, d.normal_weight, 0.0f, 0.0f, 0.0f, 0.0f,
                                     d.uv_weight, d.uv_weight};
    const u32 base = static_cast<u32>(m.indices.size());
    const u64 tris0 = m.indices.size() / 3;
    // meshopt errors are relative to `scale`; the cap is in bounding radius units.
    const bool capped = d.max_error > 0.0f && scale > 0.0f;
    const f32 target_error = capped ? d.max_error * res.bounding_radius / scale : 1.0f;
    res.levels.assign(kMeshLodCount, AutoLodLevel{.triangles = tris0});
    std::vector<u32> scratch;
    for (const LodRange& src : ranges) {
        LodRanges levels{src, src, src};
        const bool valid = src.index_count % 3 == 0 && src.first_index + src.index_count <= base;
        for (u32 l = 1; l < kMeshLodCount; ++l) {
            if (!valid || src.index_count < 3) continue;
            const usize target = static_cast<usize>(static_cast<f64>(src.index_count / 3) * d.ratios[l - 1]) * 3u;
            scratch.resize(src.index_count);
            f32 err = 0.0f;
            const auto run = [&](unsigned int options) {
                return meshopt_simplifyWithAttributes(scratch.data(), m.indices.data() + src.first_index, src.index_count,
                                                      m.vertices.front().position.data(), m.vertices.size(), sizeof(Vertex),
                                                      m.vertices.front().normal.data(), sizeof(Vertex), weights.data(),
                                                      weights.size(), nullptr, (std::max<usize>)(target, 3u), target_error,
                                                      options | lock, &err);
            };
            usize count = run(0u);
            if (!capped && count > target + target / 20u + 3u) {
                count = run(meshopt_SimplifyPermissive);
                res.levels[l].permissive = true;
            }
            scratch.resize(count);
            meshopt_optimizeVertexCache(scratch.data(), scratch.data(), count, m.vertices.size());
            levels[l] = {.first_index = base + static_cast<u32>(res.lods.indices.size()), .index_count = static_cast<u32>(count)};
            res.lods.indices.insert(res.lods.indices.end(), scratch.begin(), scratch.end());
            res.levels[l].meshopt_error = (std::max)(res.levels[l].meshopt_error, err);
        }
        res.lods.parts.push_back(levels);
    }
    for (u32 l = 1; l < kMeshLodCount; ++l) {
        u64 tris = 0;
        for (const LodRanges& p : res.lods.parts) tris += p[l].index_count / 3;
        AutoLodLevel& lv = res.levels[l];
        lv.triangles = tris;
        lv.ratio = tris0 ? static_cast<f32>(static_cast<f64>(tris) / static_cast<f64>(tris0)) : 1.0f;
        lv.error_radius = res.bounding_radius > 0.0f ? lv.meshopt_error * scale / res.bounding_radius : 0.0f;
    }
    res.simplify_ms = ms_since(t0);
    if (d.measure) {
        const auto t1 = Clock::now();
        std::vector<std::array<f32, 3>> pos(m.vertices.size());
        std::ranges::transform(m.vertices, pos.begin(), [](const Vertex& v) { return v.position; });
        for (u32 l = 1; l < kMeshLodCount; ++l) {
            std::vector<u32> lod;
            for (const LodRanges& p : res.lods.parts) {
                const u32* first = p[l].first_index >= base ? res.lods.indices.data() + (p[l].first_index - base)
                                                            : m.indices.data() + p[l].first_index;
                lod.insert(lod.end(), first, first + p[l].index_count);
            }
            const auto e = measure_surface_distance(pos, m.indices, lod, res.bounding_radius, d.max_error_samples);
            res.levels[l].measured_max = e[0];
            res.levels[l].measured_mean = e[1];
        }
        res.measure_ms = ms_since(t1);
    }
    return res;
}

namespace {

[[nodiscard]] f32 dot3(const std::array<f32, 3>& a, const std::array<f32, 3>& b) {
    return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
}

/// Zero-length input becomes +Y.
void normalize3(std::array<f32, 3>& v) {
    const f32 len = std::sqrt(dot3(v, v));
    v = len > 1e-12f ? std::array<f32, 3>{v[0] / len, v[1] / len, v[2] / len} : std::array<f32, 3>{0.0f, 1.0f, 0.0f};
}

struct WeldedRange {
    std::vector<Vertex> vertices;
    std::vector<u32> indices;
    std::vector<u8> locks; ///< meshopt_SimplifyVertex_Protect on UV seams (and creases)
};

/// One submesh with vertices merged where position and UV match and the normals are within the crease angle.
[[nodiscard]] WeldedRange weld_range(const MeshAsset& m, const LodRange& range, const QualityLodDesc& d) {
    WeldedRange out;
    const std::span<const u32> indices(m.indices.data() + range.first_index, range.index_count);
    std::vector<u32> position(m.vertices.size());
    meshopt_generatePositionRemap(position.data(), m.vertices.front().position.data(), m.vertices.size(), sizeof(Vertex));
    const f32 crease = std::cos(d.crease_deg * 0.01745329252f);
    std::vector<std::vector<u32>> groups(m.vertices.size()); // welded vertices of each position
    std::vector<std::array<f32, 3>> seed;                    // first normal of each welded vertex
    std::vector<u32> welded(m.vertices.size(), ~0u);
    out.indices.reserve(indices.size());
    for (const u32 i : indices) {
        if (welded[i] == ~0u) {
            const Vertex& v = m.vertices[i];
            auto& group = groups[position[i]];
            const auto match = std::ranges::find_if(group, [&](u32 w) {
                const Vertex& o = out.vertices[w];
                return std::abs(o.uv0[0] - v.uv0[0]) < 1e-5f && std::abs(o.uv0[1] - v.uv0[1]) < 1e-5f &&
                       dot3(seed[w], v.normal) >= crease;
            });
            if (match != group.end()) {
                welded[i] = *match;
                for (usize k = 0; k < 3; ++k) out.vertices[*match].normal[k] += v.normal[k];
            } else {
                welded[i] = static_cast<u32>(out.vertices.size());
                group.push_back(welded[i]);
                out.vertices.push_back(v);
                seed.push_back(v.normal);
            }
        }
        out.indices.push_back(welded[i]);
    }
    for (Vertex& v : out.vertices) normalize3(v.normal);
    out.locks.assign(out.vertices.size(), u8{0});
    for (const auto& group : groups) {
        for (const u32 a : group) {
            const bool seam = std::ranges::any_of(group, [&](u32 b) {
                return a != b && (d.protect_creases || out.vertices[a].uv0 != out.vertices[b].uv0);
            });
            if (seam) out.locks[a] = static_cast<u8>(meshopt_SimplifyVertex_Protect);
        }
    }
    return out;
}

/// Reciprocal mean UV edge length per triangle (meshoptimizer README: 1 / sqrt(mean UV area)); 0 without UVs.
[[nodiscard]] f32 uv_density_weight(const WeldedRange& w) {
    f64 area = 0.0;
    for (usize i = 0; i + 2 < w.indices.size(); i += 3) {
        const auto& a = w.vertices[w.indices[i]].uv0;
        const auto& b = w.vertices[w.indices[i + 1]].uv0;
        const auto& c = w.vertices[w.indices[i + 2]].uv0;
        area += 0.5 * std::abs(static_cast<f64>((b[0] - a[0]) * (c[1] - a[1]) - (b[1] - a[1]) * (c[0] - a[0])));
    }
    const f64 mean = w.indices.empty() ? 0.0 : area / static_cast<f64>(w.indices.size() / 3);
    return mean > 1e-14 ? static_cast<f32>(1.0 / std::sqrt(mean)) : 0.0f;
}

} // namespace

QualityLods generate_quality_lods(const MeshAsset& m, const QualityLodDesc& d) {
    QualityLods res;
    if (!indices_valid(m) || m.indices.empty()) return res;
    res.bounding_radius = bounding_radius(m);
    const u64 tris0 = m.indices.size() / 3;
    res.levels.fill(AutoLodLevel{.triangles = tris0});
    std::vector<WeldedRange> welded;
    for (const LodRange& range : source_ranges(m)) {
        welded.push_back(weld_range(m, range, d));
        res.welded_vertices += welded.back().vertices.size();
    }
    std::vector<std::array<f32, 3>> source(m.vertices.size());
    std::ranges::transform(m.vertices, source.begin(), [](const Vertex& v) { return v.position; });
    for (usize l = 1; l < kMeshLodCount; ++l) {
        MeshAsset& out = res.meshes[l - 1];
        AutoLodLevel& level = res.levels[l];
        out.name = m.name;
        for (usize r = 0; r < welded.size(); ++r) {
            WeldedRange part = welded[r]; // simplifyWithUpdate writes positions and attributes in place
            const usize target = static_cast<usize>(static_cast<f64>(part.indices.size() / 3) * d.ratios[l - 1]) * 3u;
            const f32 uv = d.uv_weight * uv_density_weight(part);
            // Attributes start at the normal: normal(3) tangent(4, unused) uv0(2).
            const std::array<f32, 9> weights{d.normal_weight, d.normal_weight, d.normal_weight, 0.0f, 0.0f, 0.0f, 0.0f, uv, uv};
            unsigned int options = meshopt_SimplifyErrorAbsolute | meshopt_SimplifyErrorClamped | meshopt_SimplifyPermissive;
            // Submeshes are simplified apart: their shared edges must stay where they are.
            if (d.lock_border || welded.size() > 1) options |= meshopt_SimplifyLockBorder;
            if (d.prune) options |= meshopt_SimplifyPrune;
            f32 error = 0.0f;
            usize count = part.indices.size();
            if (count >= 3) {
                count = meshopt_simplifyWithUpdate(part.indices.data(), count, part.vertices.front().position.data(),
                                                   part.vertices.size(), sizeof(Vertex), part.vertices.front().normal.data(),
                                                   sizeof(Vertex), weights.data(), weights.size(), part.locks.data(), target,
                                                   d.max_error[l - 1] * res.bounding_radius, options, &error);
            }
            part.indices.resize(count);
            for (Vertex& v : part.vertices) normalize3(v.normal);
            const u32 vertex_base = static_cast<u32>(out.vertices.size());
            SubMesh sub = r < m.submeshes.size() ? m.submeshes[r] : SubMesh{};
            sub.first_index = static_cast<u32>(out.indices.size());
            sub.index_count = static_cast<u32>(count);
            out.submeshes.push_back(sub);
            for (const u32 i : part.indices) out.indices.push_back(vertex_base + i);
            out.vertices.insert(out.vertices.end(), part.vertices.begin(), part.vertices.end());
            level.meshopt_error = (std::max)(level.meshopt_error, error); // absolute, mesh units
        }
        if (!out.indices.empty()) {
            generate_uv_tangents(out);
            out = optimize_mesh_order(out); // also drops the vertices no triangle uses
        }
        level.triangles = out.indices.size() / 3;
        level.ratio = static_cast<f32>(static_cast<f64>(level.triangles) / static_cast<f64>(tris0));
        level.error_radius = res.bounding_radius > 0.0f ? level.meshopt_error / res.bounding_radius : 0.0f;
        level.permissive = true;
        // LOD0 vertices -> LOD surface: the LOD triangles are appended after the source positions.
        std::vector<std::array<f32, 3>> positions = source;
        for (const Vertex& v : out.vertices) positions.push_back(v.position);
        std::vector<u32> lod = out.indices;
        for (u32& i : lod) i += static_cast<u32>(source.size());
        if (!lod.empty()) {
            const auto e = measure_surface_distance(positions, m.indices, lod, res.bounding_radius);
            level.measured_max = e[0];
            level.measured_mean = e[1];
        }
    }
    return res;
}

SceneAsset make_lod_scene(const SceneAsset& scene, std::span<const AutoLodResult> lods, u32 level) {
    SceneAsset out = scene;
    for (usize i = 0; i < out.meshes.size() && i < lods.size(); ++i) {
        MeshAsset& m = out.meshes[i];
        const AutoLodResult& a = lods[i];
        if (a.lods.parts.empty() || level >= kMeshLodCount) continue;
        const u32 base = static_cast<u32>(scene.meshes[i].indices.size());
        std::vector<u32> indices;
        std::vector<SubMesh> subs;
        for (usize p = 0; p < a.lods.parts.size(); ++p) {
            const LodRange r = a.lods.parts[p][level];
            const u32* first = r.first_index >= base ? a.lods.indices.data() + (r.first_index - base)
                                                     : scene.meshes[i].indices.data() + r.first_index;
            SubMesh sub = p < m.submeshes.size() ? m.submeshes[p] : SubMesh{};
            sub.first_index = static_cast<u32>(indices.size());
            sub.index_count = r.index_count;
            indices.insert(indices.end(), first, first + r.index_count);
            subs.push_back(sub);
        }
        m.indices = std::move(indices);
        if (!m.submeshes.empty()) m.submeshes = std::move(subs);
        m.meshlets.clear();
    }
    return out;
}

Result<std::vector<u8>> encode_scene_glb(const SceneAsset& scene) {
    return write_scene_glb(scene, u64{1} << 30);
}

MeshletStats analyze_meshlets(const MeshAsset& m, const MeshletStatsDesc& d) {
    MeshletStats s;
    if (!indices_valid(m) || m.indices.empty()) return s;
    const auto t0 = Clock::now();
    const usize max_v = std::clamp<u32>(d.max_vertices, 3u, 255u);
    const usize max_t = std::clamp<u32>(d.max_triangles & ~3u, 4u, 512u);
    std::vector<u32> indices = m.indices;
    if (d.optimize) {
        meshopt_spatialSortTriangles(indices.data(), indices.data(), indices.size(), m.vertices.front().position.data(),
                                     m.vertices.size(), sizeof(Vertex));
    }
    const usize bound = meshopt_buildMeshletsBound(indices.size(), max_v, max_t);
    std::vector<meshopt_Meshlet> ml(bound);
    std::vector<u32> mv(bound * max_v);
    std::vector<u8> mt(bound * max_t * 3);
    const usize count = meshopt_buildMeshlets(ml.data(), mv.data(), mt.data(), indices.data(), indices.size(),
                                              m.vertices.front().position.data(), m.vertices.size(), sizeof(Vertex), max_v,
                                              max_t, d.cone_weight);
    std::vector<meshopt_Bounds> bounds(count);
    u64 verts = 0, tris = 0;
    for (usize i = 0; i < count; ++i) {
        const meshopt_Meshlet& x = ml[i];
        if (d.optimize) meshopt_optimizeMeshlet(&mv[x.vertex_offset], &mt[x.triangle_offset], x.triangle_count, x.vertex_count);
        bounds[i] = meshopt_computeMeshletBounds(&mv[x.vertex_offset], &mt[x.triangle_offset], x.triangle_count,
                                                 m.vertices.front().position.data(), m.vertices.size(), sizeof(Vertex));
        verts += x.vertex_count;
        tris += x.triangle_count;
    }
    s.build_ms = ms_since(t0);
    s.meshlets = static_cast<u32>(count);
    if (count == 0) return s;
    s.avg_vertices = static_cast<f32>(static_cast<f64>(verts) / static_cast<f64>(count));
    s.avg_triangles = static_cast<f32>(static_cast<f64>(tris) / static_cast<f64>(count));
    s.vertex_refs_per_triangle = tris ? static_cast<f32>(static_cast<f64>(verts) / static_cast<f64>(tris)) : 0.0f;
    u64 rejected = 0, tests = 0;
    for (i32 z = -1; z <= 1; ++z) {
        for (i32 y = -1; y <= 1; ++y) {
            for (i32 x = -1; x <= 1; ++x) {
                if (x == 0 && y == 0 && z == 0) continue;
                const f32 len = std::sqrt(static_cast<f32>(x * x + y * y + z * z));
                const std::array<f32, 3> view{x / len, y / len, z / len}; // camera -> object direction
                for (const meshopt_Bounds& b : bounds) {
                    ++tests;
                    if (b.cone_cutoff_s8 == 127) continue; // degenerate cone: never rejected
                    const f32 dp = view[0] * b.cone_axis[0] + view[1] * b.cone_axis[1] + view[2] * b.cone_axis[2];
                    if (dp >= b.cone_cutoff) ++rejected;
                }
            }
        }
    }
    s.cone_reject_rate = tests ? static_cast<f32>(static_cast<f64>(rejected) / static_cast<f64>(tests)) : 0.0f;
    return s;
}

} // namespace yr::asset
