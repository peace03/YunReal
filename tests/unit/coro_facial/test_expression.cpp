// Phase J-3b: wrinkle weights and surface strain of an expression.
#include "yunreal/facial/arkit.hpp"
#include "yunreal/facial/expression.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

using namespace yr;
using namespace yr::facial;

TEST_CASE("Wrinkle weights: regions follow their ARKit channels, side by side", "[facial][j3b]") {
    ArkitWeights w{};
    for (const f32 v : wrinkle_weights(w).left) CHECK(v == 0.0f);
    w[*arkit_index("mouthSmileLeft")] = 1.0f;
    WrinkleWeights r = wrinkle_weights(w);
    CHECK(r.left[3] > 0.7f);
    CHECK(r.left[2] > 0.3f);
    CHECK(r.left[0] == 0.0f);
    for (const f32 v : r.right) CHECK(v == 0.0f);
    w = {};
    w[*arkit_index("browInnerUp")] = 2.0f; // clamped
    r = wrinkle_weights(w);
    CHECK(r.left[0] == 1.0f);
    CHECK(r.right[0] == 1.0f);
    w[*arkit_index("browDownRight")] = 1.0f; // lowers the raised brow
    r = wrinkle_weights(w);
    CHECK(r.right[0] == Catch::Approx(0.5f));
    CHECK(r.right[1] == 1.0f);
    CHECK(r.left[1] == 0.0f);
}

TEST_CASE("Face tension: compression and stretch are kept apart", "[facial][j3b]") {
    const std::vector<Vec3> p{{0, 0, 0}, {1, 0, 0}, {2, 0, 0}, {1, 1, 0}, {9, 9, 9}};
    const std::vector<u32> tri{0, 1, 3, 1, 2, 3, 2, 4, 3}, moved{0, 1, 2, 3};
    const FaceStrain s = build_face_strain(p, tri, moved);
    CHECK(s.edges.size() == 5); // shared edges once, none to the vertex that never moves
    std::vector<Vec2> out(4);
    face_tension(s, std::vector<Vec3>(4, Vec3(0.3f, 0.0f, 0.0f)), out);
    for (const Vec2& v : out) CHECK(glm::length(v) < 1e-5f); // a shift is no strain
    face_tension(s, std::vector<Vec3>{{0.5f, 0, 0}, {0, 0, 0}, {0.5f, 0, 0}, {0, 0, 0}}, out);
    CHECK(out[0].x > 0.2f);  // edge 0-1 halved
    CHECK(out[0].y == 0.0f);
    CHECK(out[2].y > 0.2f);  // edge 1-2 half as long again
    CHECK(out[2].x == 0.0f);
}
