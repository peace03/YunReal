// Phase J-3 skin and eyes: recipe checks, the eyeball fitted to an eyelid opening, skin thickness and the
// blur kernel of render::SkinShading.
#include "yunreal/animation/skin_look.hpp"
#include "yunreal/render/skin_shading.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <fstream>
#include <iterator>
#include <numeric>

using namespace yr;
using namespace yr::animation;

namespace {

/// Lid margin of an almond opening on a sphere of radius `r` around `ball`, front at +Z.
std::vector<Vec3> margin(const Vec3& ball, f32 r, f32 half_width, f32 up, f32 down) {
    std::vector<Vec3> p;
    for (u32 i = 0; i < 32; ++i) {
        const f32 a = 6.2831853f * static_cast<f32>(i) / 32.0f;
        const f32 x = half_width * std::cos(a), t = 1.0f - (x / half_width) * (x / half_width);
        const f32 y = std::sin(a) >= 0.0f ? up * t : -down * t;
        p.push_back(ball + Vec3(x, y, std::sqrt(r * r - x * x - y * y)));
    }
    return p;
}

} // namespace

TEST_CASE("Skin recipe: the sample parses, bad values and unknown keys are refused", "[skin][j3]") {
    std::ifstream in(std::string(YR_SAMPLES_DIR) + "/skyline42/skin/j3_natural.skin.json", std::ios::binary);
    const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    auto r = parse_skin_recipe(text);
    REQUIRE(r.has_value());
    CHECK(r->maps.color == "soft_porcelain_v1/color.jpg");
    CHECK(parse_skin_recipe("{}").has_value()); // every field has a default
    CHECK_FALSE(parse_skin_recipe(R"({"tone": {"colour": [1, 1, 1]}})").has_value());
    CHECK_FALSE(parse_skin_recipe(R"({"surface": {"roughness": 0}})").has_value());
    CHECK_FALSE(parse_skin_recipe(R"({"eyes": {"gaze_deg": [90, 0]}})").has_value());
    CHECK_FALSE(parse_skin_recipe(R"({"version": 2})").has_value());
}

TEST_CASE("Skin: the eyeball touches the eyelid margin from behind", "[skin][j3]") {
    const Vec3 ball(0.032f, 1.65f, 0.1f);
    const std::vector<Vec3> rim = margin(ball, 0.0125f, 0.0105f, 0.0045f, 0.0035f);
    std::vector<u32> ids(rim.size());
    std::iota(ids.begin(), ids.end(), 0u);
    SkinFaceInput face{.eye = {ball + Vec3(0.0f, 0.0f, 0.0125f), Vec3(-0.032f, 1.65f, 0.1125f)}, .eye_half_width = 0.0105f, .rims = ids};
    auto e = fit_eye(rim, face, 0);
    REQUIRE(e.has_value());
    CHECK(glm::length(e->ball - ball) < 0.0005f);
    for (const Vec3& p : rim) CHECK(glm::length(p - e->ball) > e->radius); // no eyelid vertex inside
    CHECK(e->radius > 0.0118f);
    CHECK(e->half_width == Catch::Approx(0.0105f).margin(1e-4));
    CHECK(e->upper[0] - e->lower[0] == Catch::Approx(0.008f).margin(4e-4));
    CHECK_FALSE(fit_eye(rim, face, 1).has_value()); // nothing there
    CHECK_FALSE(fit_eye(rim, SkinFaceInput{}, 0).has_value());

    const EyeMesh m = make_eye_mesh(std::span(&*e, 1));
    REQUIRE(m.positions.size() == m.normals.size());
    for (usize t = 0; t < m.indices.size(); t += 3) {
        const Vec3 a = m.positions[m.indices[t]], b = m.positions[m.indices[t + 1]], c = m.positions[m.indices[t + 2]];
        const Vec3 n = glm::cross(b - a, c - a);
        if (glm::length(n) > 1e-12f) REQUIRE(glm::dot(n, m.normals[m.indices[t + 1]]) > 0.0f); // faces outwards
    }
}

TEST_CASE("Skin thickness: thin plate, thick body", "[skin][j3]") {
    for (const f32 thick : {0.004f, 0.2f}) {
        std::vector<Vec3> p, n;
        std::vector<u32> tri;
        for (const f32 side : {1.0f, -1.0f}) {
            const u32 base = static_cast<u32>(p.size());
            for (u32 y = 0; y < 12; ++y) {
                for (u32 x = 0; x < 12; ++x) {
                    p.push_back({static_cast<f32>(x) * 0.001f, static_cast<f32>(y) * 0.001f, side * 0.5f * thick});
                    n.push_back({0.0f, 0.0f, side});
                    if (x + 1 < 12 && y + 1 < 12) {
                        const u32 i = base + y * 12 + x;
                        tri.insert(tri.end(), {i, i + 1, i + 12, i + 1, i + 13, i + 12});
                    }
                }
            }
        }
        for (const f32 t : skin_thickness(p, n, tri, 0.025f)) CHECK(t == Catch::Approx((std::min)(thick, 0.025f)).margin(1e-4));
    }
}

TEST_CASE("Skin blur kernel: energy kept, red reaches furthest", "[skin][j3]") {
    const auto k = render::skin_scatter_kernel();
    std::array<f32, 3> sum{}, spread{};
    for (usize i = 0; i < k.size(); ++i) {
        for (usize c = 0; c < 3; ++c) {
            CHECK(k[i][c] >= 0.0f);
            CHECK(k[i][c] == Catch::Approx(k[k.size() - 1 - i][c]).margin(1e-6));
            sum[c] += k[i][c];
            spread[c] += k[i][c] * k[i][3] * k[i][3];
        }
    }
    for (const f32 s : sum) CHECK(s == Catch::Approx(1.0f).margin(1e-5));
    CHECK(spread[0] > 5.0f * spread[1]);
    CHECK(spread[1] > spread[2]);
}
