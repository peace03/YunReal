// Item 211 (Phase E1): meshoptimizer analysis, automatic LODs, codec and meshlet statistics.
#include "yunreal/asset/mesh_codec.hpp"
#include "yunreal/asset/mesh_optimize.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <random>

using namespace yr;
using namespace yr::asset;

namespace {

/// Dense sphere with its triangles shuffled (raw "exporter order").
MeshAsset shuffled_sphere(u32 rings = 96, u32 sectors = 128) {
    MeshAsset m = create_procedural_uv_sphere(1.0f, rings, sectors);
    std::vector<std::array<u32, 3>> tris(m.indices.size() / 3);
    std::memcpy(tris.data(), m.indices.data(), m.indices.size() * 4);
    std::mt19937 rng(7);
    std::ranges::shuffle(tris, rng);
    std::memcpy(m.indices.data(), tris.data(), m.indices.size() * 4);
    m.meshlets.clear();
    return m;
}

bool same_bytes(const auto& a, const auto& b) {
    return a.size() == b.size() && (a.empty() || std::memcmp(a.data(), b.data(), a.size() * sizeof(a[0])) == 0);
}

} // namespace

TEST_CASE("mesh order: cache / overdraw / fetch analysis before and after optimization", "[asset][e1][meshopt]") {
    const MeshAsset raw = shuffled_sphere();
    const MeshOrderStats before = analyze_mesh_order(raw);
    const MeshAsset opt = optimize_mesh_order(raw);
    const MeshOrderStats after = analyze_mesh_order(opt);
    CHECK(opt.indices.size() == raw.indices.size());
    CHECK(before.acmr > 1.5f);
    CHECK(after.acmr <= 0.75f);
    CHECK(after.atvr < before.atvr);
    CHECK(after.overdraw <= 1.15f);
    CHECK(after.overfetch <= before.overfetch);
}

TEST_CASE("automatic LODs reach 50% / 25% within 5% and 1% of the bounding radius", "[asset][e1][meshopt]") {
    const MeshAsset m = optimize_mesh_order(shuffled_sphere());
    const AutoLodResult r = generate_auto_lods(m);
    REQUIRE(r.levels.size() == kMeshLodCount);
    REQUIRE(r.lods.parts.size() == 1);
    CHECK(std::abs(r.levels[1].ratio - 0.5f) <= 0.05f);
    CHECK(std::abs(r.levels[2].ratio - 0.25f) <= 0.05f);
    for (u32 l = 1; l < kMeshLodCount; ++l) {
        INFO("level " << l);
        CHECK(r.levels[l].measured_max <= 0.01f);
        CHECK(r.levels[l].error_radius <= 0.01f);
        CHECK(r.levels[l].measured_mean <= r.levels[l].measured_max);
        // Ranges address mesh.indices followed by lods.indices.
        const LodRange range = r.lods.parts[0][l];
        CHECK(range.first_index >= m.indices.size());
        CHECK(range.first_index + range.index_count <= m.indices.size() + r.lods.indices.size());
    }
    // The independent distance is zero against itself and positive against a coarse LOD.
    std::vector<std::array<f32, 3>> pos;
    for (const Vertex& v : m.vertices) pos.push_back(v.position);
    CHECK(measure_surface_distance(pos, m.indices, m.indices, 1.0f)[0] == 0.0f);
    const MeshAsset coarse = create_procedural_uv_sphere(1.0f, 4, 6);
    CHECK(analyze_mesh_order(coarse).acmr > 0.0f);
}

TEST_CASE("automatic LOD error cap keeps low-poly shapes instead of forcing the ratio", "[asset][e1][meshopt]") {
    // A 12-triangle box cannot lose 75% of its triangles without collapsing: the ratio-only mode
    // reaches the ratio with a large error, the capped mode keeps the box.
    const MeshAsset box = create_procedural_cube(1.0f);
    const AutoLodResult forced = generate_auto_lods(box);
    const AutoLodResult capped = generate_auto_lods(box, {.max_error = 0.01f});
    CHECK(forced.levels[2].measured_max > 0.05f);
    CHECK(capped.levels[2].measured_max <= 0.01f);
    CHECK(capped.levels[2].triangles >= forced.levels[2].triangles);
    CHECK_FALSE(capped.levels[2].permissive);
    // On a dense smooth mesh the cap is not binding: same ratios as without it.
    const MeshAsset sphere = optimize_mesh_order(shuffled_sphere());
    const AutoLodResult s = generate_auto_lods(sphere, {.max_error = 0.01f});
    CHECK(std::abs(s.levels[2].ratio - 0.25f) <= 0.05f);
    CHECK(s.levels[2].error_radius <= 0.01f);
}

TEST_CASE("attribute simplification keeps the target ratio and validates input", "[asset][e1][meshopt]") {
    const MeshAsset m = create_procedural_uv_sphere(1.0f, 48, 64);
    std::vector<std::array<f32, 3>> pos;
    std::vector<f32> attr;
    for (const Vertex& v : m.vertices) {
        pos.push_back(v.position);
        attr.insert(attr.end(), v.normal.begin(), v.normal.end());
    }
    const std::array<f32, 3> w{1.0f, 1.0f, 1.0f};
    const auto r = simplify_with_attributes({.positions = pos, .indices = m.indices, .attributes = attr,
                                             .attribute_weights = w, .target_ratio = 0.3f});
    CHECK(r.indices.size() % 3 == 0);
    CHECK(static_cast<f32>(r.indices.size()) <= static_cast<f32>(m.indices.size()) * 0.36f);
    // Mismatched attribute stream: indices come back unchanged.
    const auto bad = simplify_with_attributes({.positions = pos, .indices = m.indices, .attributes = std::span(attr).first(3),
                                               .attribute_weights = w, .target_ratio = 0.3f});
    CHECK(bad.indices.size() == m.indices.size());
}

TEST_CASE("mesh codec: lossless round trip is byte exact, quantized stays within 16-bit error", "[asset][e1][meshopt]") {
    MeshAsset m = shuffled_sphere(48, 64);
    REQUIRE(optimize_and_build_meshlets(m).has_value());
    m.name = "sphere";
    m.submeshes = {{.first_index = 0, .index_count = static_cast<u32>(m.indices.size() / 2 / 3 * 3), .material_index = 2},
                   {.first_index = static_cast<u32>(m.indices.size() / 2 / 3 * 3),
                    .index_count = static_cast<u32>(m.indices.size() - m.indices.size() / 2 / 3 * 3), .material_index = -1,
                    .normals_match_winding = false}};
    m.colors.assign(m.vertices.size(), 0xFF336699u);

    MeshCodecStats lossless{};
    auto blob = encode_mesh(m, {}, &lossless);
    REQUIRE(blob.has_value());
    auto back = decode_mesh(*blob);
    REQUIRE(back.has_value());
    CHECK(back->name == m.name);
    CHECK(same_bytes(back->vertices, m.vertices));
    CHECK(same_bytes(back->indices, m.indices));
    CHECK(same_bytes(back->colors, m.colors));
    CHECK(same_bytes(back->meshlets, m.meshlets));
    REQUIRE(back->submeshes.size() == 2);
    CHECK(back->submeshes[0].material_index == 2);
    CHECK_FALSE(back->submeshes[1].normals_match_winding);
    CHECK(lossless.ratio < 1.0f);

    MeshCodecStats q{};
    auto qblob = encode_mesh(m, {.quantize = true}, &q);
    REQUIRE(qblob.has_value());
    CHECK(q.ratio <= 0.40f);
    CHECK(q.max_position_error <= 2.0f / 65535.0f * 1.01f);
    auto qback = decode_mesh(*qblob);
    REQUIRE(qback.has_value());
    REQUIRE(qback->vertices.size() == m.vertices.size());
    f32 pos_err = 0.0f, n_err = 0.0f;
    for (usize i = 0; i < m.vertices.size(); ++i) {
        for (int k = 0; k < 3; ++k) {
            pos_err = (std::max)(pos_err, std::abs(qback->vertices[i].position[k] - m.vertices[i].position[k]));
            n_err = (std::max)(n_err, std::abs(qback->vertices[i].normal[k] - m.vertices[i].normal[k]));
        }
        CHECK(qback->vertices[i].tangent[3] == m.vertices[i].tangent[3]);
    }
    CHECK(pos_err <= 2.0f / 65535.0f * 1.01f);
    CHECK(n_err <= 1e-3f);
    // The triangle codec may rotate corners (same triangles, same winding).
    REQUIRE(qback->indices.size() == m.indices.size());
    for (usize t = 0; t < m.indices.size(); t += 3) {
        const u32* a = &m.indices[t];
        const u32* b = &qback->indices[t];
        const bool same = (a[0] == b[0] && a[1] == b[1] && a[2] == b[2]) || (a[0] == b[1] && a[1] == b[2] && a[2] == b[0]) ||
                          (a[0] == b[2] && a[1] == b[0] && a[2] == b[1]);
        if (!same) FAIL("triangle " << t / 3 << " changed");
    }

    // Corrupt / foreign data is rejected, not crashed on.
    std::vector<u8> cut(blob->begin(), blob->begin() + static_cast<std::ptrdiff_t>(blob->size() / 2));
    CHECK_FALSE(decode_mesh(cut).has_value());
    CHECK_FALSE(decode_mesh(std::vector<u8>{1, 2, 3}).has_value());
}

TEST_CASE("scene codec round trip keeps materials, instances and embedded images", "[asset][e1][meshopt]") {
    SceneAsset s;
    s.source_path = "models/a.glb";
    s.meshes.push_back(create_procedural_cube(2.0f));
    s.meshes.push_back(create_procedural_uv_sphere(0.5f, 8, 12));
    s.materials.push_back({.name = "red", .base_color_factor = {1.0f, 0.1f, 0.1f, 1.0f}, .base_color_texture = "img0",
                           .alpha_cutoff = 0.5f});
    s.instances.push_back({.mesh_index = 1, .node_name = "ball", .world = {2, 0, 0, 0, 0, 2, 0, 0, 0, 0, 2, 0, 1, 2, 3, 1}});
    s.embedded_images.push_back({.name = "img0", .bytes = {0x89, 'P', 'N', 'G', 0, 1, 2}});
    s.warnings = {"w"};
    s.uv_tangent_primitives = 3;
    auto blob = encode_scene(s);
    REQUIRE(blob.has_value());
    auto back = decode_scene(*blob);
    REQUIRE(back.has_value());
    CHECK(back->source_path == s.source_path);
    REQUIRE(back->meshes.size() == 2);
    CHECK(same_bytes(back->meshes[1].vertices, s.meshes[1].vertices));
    REQUIRE(back->materials.size() == 1);
    CHECK(back->materials[0].base_color_factor == s.materials[0].base_color_factor);
    CHECK(back->materials[0].alpha_cutoff == 0.5f);
    REQUIRE(back->instances.size() == 1);
    CHECK(back->instances[0].world == s.instances[0].world);
    CHECK(back->instances[0].node_name == "ball");
    REQUIRE(back->embedded_images.size() == 1);
    CHECK(back->embedded_images[0].bytes == s.embedded_images[0].bytes);
    CHECK(back->warnings == s.warnings);
    CHECK(back->uv_tangent_primitives == 3u);
}

TEST_CASE("meshlet statistics with and without meshlet optimization", "[asset][e1][meshopt]") {
    const MeshAsset m = optimize_mesh_order(shuffled_sphere(64, 96));
    const MeshletStats plain = analyze_meshlets(m);
    const MeshletStats opt = analyze_meshlets(m, {.optimize = true});
    CHECK(plain.meshlets > 0u);
    CHECK(opt.meshlets > 0u);
    CHECK(plain.avg_triangles <= 124.0f);
    CHECK(plain.avg_vertices <= 64.0f);
    CHECK(plain.cone_reject_rate > 0.05f);
    CHECK(plain.cone_reject_rate < 0.95f);
    CHECK(opt.cone_reject_rate > 0.0f);
}
