// Subdivision with a fixed vertex order, the data package, the seam table and the ray tree.
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "portrait_mesh.hpp"

#include <algorithm>
#include <bit>

using namespace yr;
using namespace yr::render::portrait;

namespace {

PortraitPackage open(const char* name, PackageKind kind) {
    auto r = PortraitPackage::load(std::string(YR_REPO_ROOT "/assets/third_party/nobody/") + name, kind);
    if (!r) throw std::runtime_error(describe(r.error()));
    return std::move(*r);
}
const PortraitPackage& package() {
    static const PortraitPackage pool = open("human_pool.yhpool", PackageKind::Pool);
    static const PortraitPackage p = [] {
        auto r = open("adam58.yhuman", PackageKind::Person);
        if (auto attached = r.attach(pool); !attached) throw std::runtime_error(describe(attached.error()));
        return r;
    }();
    return p;
}
const PortraitMesh& mesh() {
    static const PortraitMesh m = [] {
        auto r = build_portrait_mesh(package());
        if (!r) throw std::runtime_error(describe(r.error()));
        return std::move(*r);
    }();
    return m;
}
const std::vector<Quad> kCube{{0, 1, 3, 2}, {4, 6, 7, 5}, {0, 4, 5, 1}, {2, 3, 7, 6}, {0, 2, 6, 4}, {1, 5, 7, 3}};

std::vector<f64> cube_points() {
    std::vector<f64> p;
    for (u32 i = 0; i < 8; ++i) p.insert(p.end(), {i & 4u ? 1.0 : -1.0, i & 2u ? 1.0 : -1.0, i & 1u ? 1.0 : -1.0});
    return p;
}

} // namespace

TEST_CASE("Portrait subdivision keeps the vertex order and rounds a cube", "[portrait]") {
    const SubdivisionLevel level(8, kCube, {});
    CHECK(level.fine_vertices() == 8 + 12 + 6);
    CHECK(level.fine_quads().size() == 24);
    const auto p = level.carry(cube_points(), 3);
    REQUIRE(p.size() == 26 * 3);
    CHECK(std::abs(p[0]) == Catch::Approx(5.0 / 9.0));                // corner of a cube after one Catmull-Clark step
    CHECK(p[20 * 3] == Catch::Approx(-1.0));                          // first face point: centre of the x = -1 face
    CHECK(std::abs(p[8 * 3]) == Catch::Approx(0.75));                 // first edge point
}

TEST_CASE("Portrait subdivision holds sharp creases", "[portrait]") {
    CreaseMap creases;
    for (const Quad& q : kCube) {
        for (u32 i = 0; i < 4; ++i) creases[edge_key(q[i], q[(i + 1) % 4])] = 4.0;
    }
    const auto p = SubdivisionLevel(8, kCube, creases).carry(cube_points(), 3);
    CHECK(std::abs(p[0]) == Catch::Approx(1.0));
    CHECK(std::abs(p[8 * 3]) == Catch::Approx(1.0));
}

TEST_CASE("Portrait package decodes every entry", "[portrait]") {
    REQUIRE(package().entries().size() > 20);
    for (const PackageEntry& e : package().entries()) {
        const auto a = package().read(e.name);
        INFO(e.name);
        REQUIRE(a.has_value());
        usize n = e.type == "u8" ? 1 : e.type == "u16" ? 2 : 4;
        for (const u32 d : e.shape) n *= d;
        CHECK(a->bytes.size() == n);
    }
    CHECK_FALSE(package().read("missing").has_value());
    CHECK_FALSE(PortraitPackage::parse({1, 2, 3, 4}, PackageKind::Person).has_value());
}

TEST_CASE("Portrait mesh has the size and layout its tables expect", "[portrait]") {
    const PortraitMesh& m = mesh();
    CHECK(m.skin_vertices == 165'855);
    CHECK(m.vertices == 168'255);
    CHECK(m.skin_triangles == 329'984);
    CHECK(m.patch_vertices == 167'426);
    CHECK(m.patch_triangles == 333'390);
    CHECK(m.triangles.size() == (usize{m.skin_triangles} + m.eye_triangles) * 3);
    CHECK(*std::ranges::max_element(m.triangles) < m.vertices);
    CHECK(m.patch_corner_ids.size() == usize{m.patch_triangles} * 3);
    CHECK(*std::ranges::max_element(m.patch_corner_ids) < m.vertices + m.patch_vertices);
    CHECK(m.positions.size() == usize{m.vertices} * 3);
    CHECK(m.zones.size() == usize{m.vertices} * 8);
    CHECK(std::ranges::all_of(m.welded, [&](u32 w) { return w < m.vertices && m.welded[w] == w; }));
    for (const Vec3 c : m.eye_centres) CHECK((std::abs(c.x) > 0.02f && std::abs(c.x) < 0.045f));
}

TEST_CASE("Portrait seam table points to the other side of a seam", "[portrait]") {
    const auto seam = build_seam_map(mesh(), 256);
    REQUIRE(seam.size() == 256 * 256 * 2);
    u32 inside = 0, linked = 0;
    for (usize i = 0; i < seam.size(); i += 2) {
        if (seam[i] == -1.0f) ++inside;
        if (seam[i] >= 0.0f) {
            ++linked;
            CHECK((seam[i] <= 1.0f && seam[i + 1] >= 0.0f && seam[i + 1] <= 1.0f));
        }
    }
    CHECK(inside > 256u * 256u / 4u);
    CHECK(linked > 100u);
}

TEST_CASE("Portrait ray tree covers every triangle once", "[portrait]") {
    const PortraitMesh& m = mesh();
    const PortraitBvh tree = build_portrait_bvh(m.positions, m.proxy);
    const usize triangles = m.proxy.size() / 3;
    REQUIRE(tree.corners.size() == triangles * 3);
    REQUIRE(tree.levels.size() > 2);
    CHECK(tree.levels.front() == 0);
    CHECK(tree.nodes.size() == usize{tree.levels.back()} * 16);
    std::vector<u32> seen(triangles);
    for (usize n = 0; n < tree.nodes.size(); n += 8) {
        const u32 first = std::bit_cast<u32>(tree.nodes[n + 3]), count = std::bit_cast<u32>(tree.nodes[n + 7]);
        if (count == 0) {
            CHECK(first < tree.levels.back());
            continue;
        }
        for (u32 t = first; t < first + count; ++t) {
            REQUIRE(t < triangles);
            ++seen[t];
        }
    }
    CHECK(std::ranges::all_of(seen, [](u32 c) { return c == 1; }));
}
