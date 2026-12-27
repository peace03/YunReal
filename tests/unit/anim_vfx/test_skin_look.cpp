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

TEST_CASE("Lashes: rooted on the margins, 30 .. 60 an upper lid, lids follow the rim", "[skin][j3b]") {
    const Vec3 ball(0.032f, 1.65f, 0.1f);
    const std::vector<Vec3> rim = margin(ball, 0.0125f, 0.0105f, 0.0045f, 0.0035f);
    std::vector<u32> ids(rim.size());
    std::iota(ids.begin(), ids.end(), 0u);
    const SkinFaceInput face{.eye = {ball + Vec3(0.0f, 0.0f, 0.0125f), Vec3(-0.032f, 1.65f, 0.1125f)}, .eye_half_width = 0.0105f, .rims = ids};
    auto e = fit_eye(rim, face, 0);
    REQUIRE(e.has_value());
    for (const auto* chain : {&e->upper_rim, &e->lower_rim}) {
        REQUIRE(chain->size() > 8);
        for (usize i = 1; i < chain->size(); ++i) CHECK(rim[(*chain)[i]].x > rim[(*chain)[i - 1]].x);
    }
    LashRecipe recipe{.enabled = true, .count = 50};
    const LashSet l = make_lashes(rim, std::span(&*e, 1), recipe);
    REQUIRE(l.lids.size() == 2);
    CHECK(l.strands.size() == 75);
    CHECK(l.lids[0].count == 50);
    for (const LashSet::Lid& lid : l.lids) {
        for (u32 i = lid.first; i < lid.first + lid.count; ++i) {
            const LashStrand& s = l.strands[i];
            CHECK((s.t >= 0.0f && s.t <= 1.0f && s.a != s.b));
            const Vec3 root = glm::mix(rim[s.a], rim[s.b], s.t);
            CHECK((root.y > ball.y) == lid.upper);
            CHECK(s.length_m > 0.001f);
        }
    }
    CHECK(make_lashes(rim, std::span(&*e, 1), recipe).strands[7].length_m == l.strands[7].length_m); // same seed, same lashes

    std::array<f32, 3> up{}, low{};
    REQUIRE(morph_lids(*e, rim, [](u32) { return Vec3(0.0f); }, up, low));
    CHECK(up == e->upper);
    // A blink: the upper margin drops by 6 mm in the middle.
    REQUIRE(morph_lids(*e, rim, [&](u32 v) { return rim[v].y > ball.y + 1e-5f ? Vec3(0.0f, -0.006f, 0.0f) : Vec3(0.0f); }, up, low));
    CHECK(up[0] < e->upper[0] - 0.004f);
    CHECK(low[0] == Catch::Approx(e->lower[0]).margin(1e-6));
    CHECK_FALSE(morph_lids(EyeOpening{}, rim, [](u32) { return Vec3(0.0f); }, up, low));

    CHECK_FALSE(parse_skin_recipe(R"({"lashes": {"count": 200}})").has_value());
    CHECK_FALSE(parse_skin_recipe(R"({"wrinkles": {"strength": 9}})").has_value());
    CHECK_FALSE(SkinRecipe{}.lashes.enabled); // off by default
    CHECK(SkinRecipe{}.wrinkles.strength == 0.0f);
}

TEST_CASE("Lash detail: strands near, cards between, paint far", "[skin][j3b]") {
    CHECK(render::SkinShading::lash_lod(200.0f) == std::array{1.0f, 0.0f, 0.0f});
    CHECK(render::SkinShading::lash_lod(30.0f) == std::array{0.0f, 1.0f, 0.0f});
    CHECK(render::SkinShading::lash_lod(5.0f) == std::array{0.0f, 0.0f, 1.0f});
    for (f32 px = 1.0f; px < 100.0f; px += 1.0f) {
        const auto w = render::SkinShading::lash_lod(px);
        CHECK(w[0] + w[1] + w[2] == Catch::Approx(1.0f).margin(1e-5)); // no gap between the levels
    }
}

TEST_CASE("Wrinkle mask: four separate regions on the front of the face", "[skin][j3b]") {
    const SkinFaceInput f{.head_joint = {0, 1.5f, 0}, .head_height = 0.25f, .mouth_centre = {0, 1.56f, 0.1f}, .mouth_left = {0.025f, 1.56f, 0.09f},
                          .mouth_right = {-0.025f, 1.56f, 0.09f}, .eye = {Vec3(0.032f, 1.63f, 0.08f), Vec3(-0.032f, 1.63f, 0.08f)}, .eye_half_width = 0.0125f,
                          .nose_tip = {0, 1.59f, 0.12f}, .chin = {0, 1.52f, 0.1f}};
    const std::vector<Vec3> p{{0, 1.67f, 0.1f}, {0, 1.645f, 0.1f}, {-0.058f, 1.63f, 0.06f}, {0.025f, 1.575f, 0.09f}, {0, 1.5f, 0.1f}, {0, 1.67f, -0.1f}};
    std::vector<Vec3> n(p.size(), Vec3(0, 0, 1));
    n.back().z = -1.0f;
    const auto m = wrinkle_mask(p, n, f);
    for (u32 k = 0; k < 4u; ++k) CHECK(((m[k] >> (8u * k)) & 255u) > 180u);
    CHECK((m[0] >> 16u) == 0u);
    CHECK(m[4] == 0u); // below the chin
    CHECK(m[5] == 0u); // back of the head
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

TEST_CASE("Portrait look: lid curves follow the margin, brows grow over the eyes, off by default", "[skin][j4]") {
    CHECK_FALSE(SkinRecipe{}.portrait.enabled);
    CHECK_FALSE(SkinRecipe{}.brow_strands.enabled);
    CHECK_FALSE(parse_skin_recipe(R"({"brow_strands": {"count": 9000}})").has_value());
    CHECK_FALSE(parse_skin_recipe(R"({"portrait": {"flush": 9}})").has_value());
    std::ifstream in(std::string(YR_SAMPLES_DIR) + "/skyline42/skin/j4_youth.skin.json", std::ios::binary);
    auto r = parse_skin_recipe(std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>()));
    REQUIRE(r.has_value());
    CHECK(r->portrait.enabled);

    const Vec3 ball(0.032f, 1.65f, 0.1f);
    std::vector<Vec3> rim = margin(ball, 0.0125f, 0.0105f, 0.0045f, 0.0035f);
    std::vector<u32> ids(rim.size());
    std::iota(ids.begin(), ids.end(), 0u);
    const SkinFaceInput face{.eye = {ball + Vec3(0.0f, 0.0f, 0.0125f), Vec3(-0.032f, 1.65f, 0.1125f)}, .eye_half_width = 0.0105f, .rims = ids};
    auto e = fit_eye(rim, face, 0);
    REQUIRE(e.has_value());
    const auto still = [](u32) { return Vec3(0.0f); };
    const LidCurve up = lid_curve(*e, rim, still, true), low = lid_curve(*e, rim, still, false);
    for (usize i = 0; i < kLidSamples; ++i) {
        const f32 x = 2.0f * static_cast<f32>(i) / static_cast<f32>(kLidSamples - 1) - 1.0f, open = 1.0f - x * x;
        CHECK(up[i] == Catch::Approx(ball.y + 0.0045f * open).margin(6e-4));
        CHECK(low[i] == Catch::Approx(ball.y - 0.0035f * open).margin(6e-4));
    }
    const LidCurve down = lid_curve(*e, rim, [](u32) { return Vec3(0.0f, -0.003f, 0.0f); }, true);
    CHECK(down[8] == Catch::Approx(up[8] - 0.003f).margin(1e-5));

    // Brows on a flat grid in front of the eye.
    std::vector<Vec3> p, n;
    std::vector<u32> tris;
    for (u32 y = 0; y < 31; ++y) {
        for (u32 x = 0; x < 41; ++x) {
            p.push_back(ball + Vec3(-0.03f + 0.0015f * static_cast<f32>(x), -0.01f + 0.0015f * static_cast<f32>(y), 0.0125f));
            n.push_back({0.0f, 0.0f, 1.0f});
            if (x < 40 && y < 30) {
                const u32 a = y * 41 + x;
                tris.insert(tris.end(), {a, a + 1, a + 42, a, a + 42, a + 41});
            }
        }
    }
    const auto brow = make_brows(p, n, tris, std::span(&*e, 1), 0.25f, r->brow_strands);
    REQUIRE(brow.size() > r->brow_strands.count / 2);
    for (const LashStrand& s : brow) {
        const Vec3 root = glm::mix(p[s.a], p[s.b], s.t);
        CHECK((root.y > ball.y + 0.008f && root.y < ball.y + 0.03f));
    }
}
