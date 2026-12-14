// Geometry steps of the asset importer's processing: leaf-card thinning, solid simplification,
// dropped submeshes and foliage wind weights in COLOR_0.

#include "asset_import_internal.hpp"

#include <meshoptimizer.h>

#include <algorithm>
#include <cmath>
#include <numeric>

namespace yr::asset::import_detail {

namespace {

[[nodiscard]] std::array<f32, 3> transform_point(const std::array<f32, 16>& m, const std::array<f32, 3>& p) noexcept {
    std::array<f32, 3> out{};
    for (usize a = 0; a < 3; ++a) {
        out[a] = m[a] * p[0] + m[4 + a] * p[1] + m[8 + a] * p[2] + m[12 + a];
    }
    return out;
}

/// First placement of each mesh (identity when none): the frame its wind weights are measured in.
[[nodiscard]] std::array<f32, 16> first_world(const SceneAsset& scene, usize mesh_index) noexcept {
    for (const MeshInstance& inst : scene.instances) {
        if (inst.mesh_index == mesh_index) {
            return inst.world;
        }
    }
    return MeshInstance{}.world;
}

/// Rebuilds the index buffer from per-submesh triangle lists; empty submeshes are removed.
void set_submesh_indices(MeshAsset& mesh, std::vector<std::vector<u32>>& per_submesh) {
    std::vector<u32> indices;
    std::vector<SubMesh> ranges;
    for (usize s = 0; s < per_submesh.size(); ++s) {
        if (per_submesh[s].empty()) {
            continue;
        }
        SubMesh r = mesh.submeshes[s];
        r.first_index = static_cast<u32>(indices.size());
        r.index_count = static_cast<u32>(per_submesh[s].size());
        indices.insert(indices.end(), per_submesh[s].begin(), per_submesh[s].end());
        ranges.push_back(r);
    }
    mesh.indices = std::move(indices);
    mesh.submeshes = std::move(ranges);
}

[[nodiscard]] std::vector<std::vector<u32>> submesh_indices(const MeshAsset& mesh) {
    std::vector<std::vector<u32>> out;
    for (const SubMesh& r : mesh.submeshes) {
        const auto first = mesh.indices.begin() + r.first_index;
        out.emplace_back(first, first + r.index_count);
    }
    return out;
}

[[nodiscard]] u32 pack_rgba(f32 r, f32 g, f32 b, f32 a) noexcept {
    const auto q = [](f32 v) { return static_cast<u32>(std::lround(std::clamp(v, 0.0f, 1.0f) * 255.0f)); };
    return q(r) | (q(g) << 8u) | (q(b) << 16u) | (q(a) << 24u);
}

[[nodiscard]] f32 fract(f32 v) noexcept { return v - std::floor(v); }

} // namespace

f32 hash01(u64 seed, u64 n) noexcept {
    // splitmix64: identical on every platform, unlike std:: distributions.
    u64 z = seed * 0x9E3779B97F4A7C15ull + n + 0x632BE59BD9B4E019ull;
    z = (z ^ (z >> 30u)) * 0xBF58476D1CE4E5B9ull;
    z = (z ^ (z >> 27u)) * 0x94D049BB133111EBull;
    z ^= z >> 31u;
    return static_cast<f32>(z >> 40u) / static_cast<f32>(1ull << 24u);
}

ModelFrame model_frame(const SceneAsset& scene) {
    std::vector<std::array<f32, 3>> points;
    for (const MeshInstance& inst : scene.instances) {
        if (inst.mesh_index < scene.meshes.size()) {
            for (const Vertex& v : scene.meshes[inst.mesh_index].vertices) {
                points.push_back(transform_point(inst.world, v.position));
            }
        }
    }
    ModelFrame f;
    if (points.empty()) {
        return f;
    }
    f32 lo = points.front()[1];
    f32 hi = lo;
    for (const auto& p : points) {
        lo = std::min(lo, p[1]);
        hi = std::max(hi, p[1]);
    }
    f.base_y = lo;
    f.height = std::max(hi - lo, 1e-3f);
    f64 sx = 0.0, sz = 0.0;
    usize n = 0;
    for (const auto& p : points) {
        if (p[1] <= lo + 0.05f * f.height) {
            sx += p[0];
            sz += p[2];
            ++n;
        }
    }
    // n >= 1 (the lowest point always qualifies); the max keeps MSVC /O2 from reporting C4723.
    const f64 count = static_cast<f64>(std::max<usize>(n, 1u));
    f.base_x = static_cast<f32>(sx / count);
    f.base_z = static_cast<f32>(sz / count);
    f.radius = 1e-3f;
    for (const auto& p : points) {
        f.radius = std::max(f.radius, std::hypot(p[0] - f.base_x, p[2] - f.base_z));
    }
    return f;
}

Islands card_islands(const MeshAsset& mesh, const SubMesh& range) {
    Islands out;
    const u32 tri_count = range.index_count / 3u;
    out.of_triangle.assign(tri_count, 0u);
    if (tri_count == 0 || mesh.vertices.empty()) {
        return out;
    }
    // Vertices split at UV / tangent seams still belong to one card: weld by position.
    std::vector<unsigned int> weld(mesh.vertices.size());
    meshopt_generatePositionRemap(weld.data(), mesh.vertices.front().position.data(), mesh.vertices.size(),
                                  sizeof(Vertex));
    std::vector<u32> parent(mesh.vertices.size());
    std::iota(parent.begin(), parent.end(), 0u);
    const auto find = [&](u32 x) {
        while (parent[x] != x) {
            parent[x] = parent[parent[x]];
            x = parent[x];
        }
        return x;
    };
    const u32* idx = mesh.indices.data() + range.first_index;
    for (u32 t = 0; t < tri_count; ++t) {
        const u32 a = find(weld[idx[3 * t]]);
        for (u32 k = 1; k < 3; ++k) {
            const u32 b = find(weld[idx[3 * t + k]]);
            if (a != b) {
                parent[std::max(a, b)] = std::min(a, b);
            }
        }
    }
    std::vector<u32> label(mesh.vertices.size(), ~0u);
    for (u32 t = 0; t < tri_count; ++t) {
        const u32 root = find(weld[idx[3 * t]]);
        if (label[root] == ~0u) {
            label[root] = out.count++;
        }
        out.of_triangle[t] = label[root];
    }
    return out;
}

void drop_submeshes(SceneAsset& scene, const SubmeshFlags& drop) {
    for (usize mi = 0; mi < scene.meshes.size(); ++mi) {
        MeshAsset& mesh = scene.meshes[mi];
        auto lists = submesh_indices(mesh);
        for (usize s = 0; s < lists.size(); ++s) {
            if (drop[mi][s]) {
                lists[s].clear();
            }
        }
        set_submesh_indices(mesh, lists);
    }
}

void thin_cards(SceneAsset& scene, const SubmeshFlags& is_card, const AssetProcessOptions& opts,
                AssetImportReport& report) {
    struct Card {
        u32 mesh, submesh, island;
        f32 rank;
    };
    std::vector<std::vector<Islands>> islands(scene.meshes.size());
    std::vector<Card> cards;
    for (u32 mi = 0; mi < scene.meshes.size(); ++mi) {
        const MeshAsset& mesh = scene.meshes[mi];
        islands[mi].resize(mesh.submeshes.size());
        for (u32 s = 0; s < mesh.submeshes.size(); ++s) {
            if (!is_card[mi][s]) {
                continue;
            }
            islands[mi][s] = card_islands(mesh, mesh.submeshes[s]);
            for (u32 i = 0; i < islands[mi][s].count; ++i) {
                cards.push_back({mi, s, i, hash01(opts.card_seed, cards.size())});
            }
        }
    }
    const usize total = cards.size();
    report.cards_before = total;
    report.cards_after = total;
    usize keep = total;
    if (opts.card_target_count > 0) {
        keep = std::min<usize>(opts.card_target_count, total);
    } else if (opts.card_keep_ratio < 1.0f) {
        keep = std::clamp<usize>(static_cast<usize>(std::llround(static_cast<f64>(total) * opts.card_keep_ratio)),
                                 total > 0 ? 1u : 0u, total);
    }
    if (keep >= total) {
        return;
    }
    // The `keep` lowest hash ranks survive (ties by order): an exact, seed-stable subset.
    std::vector<usize> order(total);
    std::iota(order.begin(), order.end(), usize{0});
    std::ranges::stable_sort(order, [&](usize a, usize b) { return cards[a].rank < cards[b].rank; });
    std::vector<std::vector<std::vector<bool>>> kept(scene.meshes.size());
    for (u32 mi = 0; mi < scene.meshes.size(); ++mi) {
        kept[mi].resize(islands[mi].size());
        for (usize s = 0; s < islands[mi].size(); ++s) {
            kept[mi][s].assign(islands[mi][s].count, false);
        }
    }
    for (usize k = 0; k < keep; ++k) {
        const Card& c = cards[order[k]];
        kept[c.mesh][c.submesh][c.island] = true;
    }
    const f32 grow = opts.card_grow > 0.0f
                         ? opts.card_grow
                         : std::min(std::sqrt(static_cast<f32>(total) / static_cast<f32>(keep)), 3.0f);
    report.cards_after = keep;
    report.card_grow = grow;

    for (u32 mi = 0; mi < scene.meshes.size(); ++mi) {
        MeshAsset& mesh = scene.meshes[mi];
        auto lists = submesh_indices(mesh);
        std::vector<u8> scaled(mesh.vertices.size(), 0u);
        for (u32 s = 0; s < lists.size(); ++s) {
            if (!is_card[mi][s]) {
                continue;
            }
            const Islands& isl = islands[mi][s];
            std::vector<u32> out;
            std::vector<std::array<f64, 4>> centre(isl.count, {0.0, 0.0, 0.0, 0.0});
            std::vector<i32> vertex_island(mesh.vertices.size(), -1);
            for (u32 t = 0; t < isl.of_triangle.size(); ++t) {
                const u32 id = isl.of_triangle[t];
                if (!kept[mi][s][id]) {
                    continue;
                }
                for (u32 k = 0; k < 3; ++k) {
                    const u32 v = lists[s][3 * t + k];
                    out.push_back(v);
                    if (vertex_island[v] < 0) {
                        vertex_island[v] = static_cast<i32>(id);
                        for (usize a = 0; a < 3; ++a) {
                            centre[id][a] += mesh.vertices[v].position[a];
                        }
                        centre[id][3] += 1.0;
                    }
                }
            }
            for (usize v = 0; v < mesh.vertices.size(); ++v) {
                if (vertex_island[v] < 0 || scaled[v] != 0u) {
                    continue;
                }
                const auto& c = centre[static_cast<usize>(vertex_island[v])];
                auto& p = mesh.vertices[v].position;
                for (usize a = 0; a < 3; ++a) {
                    const f64 m = c[a] / c[3];
                    p[a] = static_cast<f32>(m + (p[a] - m) * grow);
                }
                scaled[v] = 1u;
            }
            lists[s] = std::move(out);
        }
        set_submesh_indices(mesh, lists);
    }
}

void simplify_solids(SceneAsset& scene, const SubmeshFlags& is_card, f32 ratio, AssetImportReport& report) {
    for (usize mi = 0; mi < scene.meshes.size(); ++mi) {
        MeshAsset& mesh = scene.meshes[mi];
        if (mesh.vertices.empty()) {
            continue;
        }
        // Normals and UVs take part in the error so shading and texture mapping survive.
        std::vector<f32> attributes;
        attributes.reserve(mesh.vertices.size() * 5u);
        for (const Vertex& v : mesh.vertices) {
            attributes.insert(attributes.end(), {v.normal[0], v.normal[1], v.normal[2], v.uv0[0], v.uv0[1]});
        }
        constexpr std::array<f32, 5> kWeights{0.5f, 0.5f, 0.5f, 1.0f, 1.0f};
        auto lists = submesh_indices(mesh);
        for (usize s = 0; s < lists.size(); ++s) {
            if (is_card[mi][s] || lists[s].size() < 3u * 64u) {
                continue;
            }
            const usize target = std::max<usize>(3u, static_cast<usize>(static_cast<f64>(lists[s].size() / 3u) * ratio) * 3u);
            std::vector<u32> out(lists[s].size());
            const auto run = [&](unsigned int options) {
                return meshopt_simplifyWithAttributes(out.data(), lists[s].data(), lists[s].size(),
                                                      mesh.vertices.front().position.data(), mesh.vertices.size(),
                                                      sizeof(Vertex), attributes.data(), 5u * sizeof(f32),
                                                      kWeights.data(), kWeights.size(), nullptr, target, 1.0f,
                                                      options, nullptr);
            };
            usize count = run(0);
            if (count > target) {
                count = run(meshopt_SimplifyPermissive); // dense UV charts block seam-preserving collapses
            }
            if (count > target + target / 4u) {
                report.warnings.push_back("simplify_ratio: '" + mesh.name + "' stopped at " +
                                          std::to_string(count / 3u) + " triangles (asked " +
                                          std::to_string(target / 3u) + ")");
            }
            if (count > 0 && count < lists[s].size()) {
                out.resize(count);
                lists[s] = std::move(out);
            }
        }
        set_submesh_indices(mesh, lists);
    }
}

void write_vertex_colors(SceneAsset& scene, const SubmeshFlags& is_card, VertexColorMode mode, u32 seed) {
    if (mode == VertexColorMode::Keep) {
        return;
    }
    if (mode == VertexColorMode::Drop) {
        for (MeshAsset& mesh : scene.meshes) {
            mesh.colors.clear();
        }
        return;
    }
    const ModelFrame f = model_frame(scene);
    for (usize mi = 0; mi < scene.meshes.size(); ++mi) {
        MeshAsset& mesh = scene.meshes[mi];
        const auto world = first_world(scene, mi);
        // Wood (and anything outside a submesh) first; card submeshes overwrite their vertices.
        mesh.colors.assign(mesh.vertices.size(), 0u);
        std::vector<u8> card_vertex(mesh.vertices.size(), 0u);
        for (usize s = 0; s < mesh.submeshes.size(); ++s) {
            if (!is_card[mi][s]) {
                continue;
            }
            const SubMesh& r = mesh.submeshes[s];
            const Islands isl = card_islands(mesh, r);
            for (u32 t = 0; t < isl.of_triangle.size(); ++t) {
                const f32 phase = hash01(u64{seed} + 100u, (u64{s} << 32u) | isl.of_triangle[t]);
                for (u32 k = 0; k < 3; ++k) {
                    const u32 v = mesh.indices[r.first_index + 3 * t + k];
                    const auto p = transform_point(world, mesh.vertices[v].position);
                    const f32 radial = std::hypot(p[0] - f.base_x, p[2] - f.base_z);
                    const f32 h = std::clamp((p[1] - f.base_y) / f.height, 0.0f, 1.0f);
                    mesh.colors[v] = mode == VertexColorMode::WindTree
                                         ? pack_rgba(radial / f.radius, 0.7f, phase, 0.3f)
                                         : pack_rgba(h, 0.5f, phase, 0.3f);
                    card_vertex[v] = 1u;
                }
            }
        }
        for (usize v = 0; v < mesh.vertices.size(); ++v) {
            if (card_vertex[v] != 0u) {
                continue;
            }
            const auto p = transform_point(world, mesh.vertices[v].position);
            const f32 radial = std::hypot(p[0] - f.base_x, p[2] - f.base_z);
            const f32 h = std::clamp((p[1] - f.base_y) / f.height, 0.0f, 1.0f);
            mesh.colors[v] = mode == VertexColorMode::WindTree
                                 ? pack_rgba(0.6f * radial / f.radius, 0.0f, fract(radial * 0.37f), 1.0f)
                                 : pack_rgba(h, 0.5f, fract(p[0] * 1.7f + p[2] * 2.3f), 0.3f);
        }
    }
}

} // namespace yr::asset::import_detail
