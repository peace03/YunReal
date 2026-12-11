// AI VFX P4: palette / hex colours, velocity sprites, sprite masks, ground plane and the
// environment motifs (rain, smoke, embers, spray).
#include "vfx_review_sheet.hpp"
#include "yunreal/render/vfx_recipe.hpp"
#include "yunreal/render/vfx_review_renderer.hpp"
#include "yunreal/core/source_path.hpp"
#include "test_temp.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/type_ptr.hpp>

#include <algorithm>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

using namespace yr;
using namespace yr::render;

namespace {

std::filesystem::path repo_root() {
    auto p = yr::source_path(__FILE__).parent_path();
    for (int i = 0; i < 6 && !std::filesystem::exists(p / "schemas"); ++i) p = p.parent_path();
    return p;
}

std::string read_file(const std::filesystem::path& p) {
    std::ifstream f(p, std::ios::binary);
    std::stringstream ss;
    ss << f.rdbuf();
    return ss.str();
}

const std::string& schema() {
    static const std::string s = read_file(repo_root() / "schemas" / "yun.vfx.schema.json");
    return s;
}

VfxRecipe parse_ok(const std::string& json) {
    auto r = parse_vfx_recipe(json, schema());
    INFO(json);
    INFO((r ? std::string() : r.error().message));
    REQUIRE(r.has_value());
    return *r;
}

std::string parse_error(const std::string& json) {
    auto r = parse_vfx_recipe(json, schema());
    INFO(json);
    REQUIRE_FALSE(r.has_value());
    return r.error().message;
}

/// A one-layer recipe with `palette` (may be empty) and extra layer keys.
std::string recipe(const std::string& palette, const std::string& layer_keys) {
    return R"({"version":"0","name":"p",)" + (palette.empty() ? std::string() : "\"palette\":" + palette + ",") +
           R"("layers":[{"name":"a","renderer":"sprite","count":4,"lifetime_sec":1)" + layer_keys + "}]}";
}

bool has_issue(const std::vector<VfxLintIssue>& issues, std::string_view path, std::string_view text) {
    return std::ranges::any_of(issues, [&](const VfxLintIssue& i) {
        return i.path == path && i.message.find(text) != std::string::npos && !i.fix.empty();
    });
}

constexpr u32 kW = 96;
constexpr u32 kH = 64;

PbrCameraData side_camera() {
    const Vec3 pos(0.0f, 1.0f, 6.0f);
    const Mat4 view = glm::lookAtRH(pos, Vec3(0.0f, 1.0f, 0.0f), Vec3(0, 1, 0));
    const Mat4 proj = glm::perspectiveRH_ZO(glm::radians(60.0f), static_cast<f32>(kW) / kH, 0.05f, 100.0f);
    const Mat4 vp = proj * view;
    const Mat4 inv = glm::inverse(vp);
    PbrCameraData cam;
    std::memcpy(cam.view.data(), glm::value_ptr(view), 64);
    std::memcpy(cam.proj.data(), glm::value_ptr(proj), 64);
    std::memcpy(cam.view_proj.data(), glm::value_ptr(vp), 64);
    std::memcpy(cam.inv_view_proj.data(), glm::value_ptr(inv), 64);
    cam.position = {pos.x, pos.y, pos.z};
    cam.width = kW;
    cam.height = kH;
    return cam;
}

struct Rendered {
    std::vector<u8> particles;
    std::vector<u8> background;
};

Rendered render_layers(rhi::IRhiDevice& device, const VfxRecipe& r, u32 steps) {
    VfxReviewRenderer rr;
    REQUIRE(rr.initialize(device, r, {.width = kW, .height = kH}).has_value());
    REQUIRE(rr.advance(steps, 1.0f / 25.0f).has_value());
    auto with = rr.render(side_camera(), VfxBackground::Dark);
    auto without = rr.render(side_camera(), VfxBackground::Dark, false);
    REQUIRE(with.has_value());
    REQUIRE(without.has_value());
    return {std::move(with->pixels), std::move(without->pixels)};
}

struct Box {
    u32 min_x = kW, min_y = kH, max_x = 0, max_y = 0, pixels = 0, pixels_low = 0;
};

/// Pixels the particles change; `low` counts those below image row `low_row`.
Box changed(const Rendered& img, u32 low_row = kH) {
    Box b;
    for (u32 y = 0; y < kH; ++y) {
        for (u32 x = 0; x < kW; ++x) {
            const usize i = (usize{y} * kW + x) * 4u;
            if (std::memcmp(&img.particles[i], &img.background[i], 3) == 0) continue;
            b.min_x = (std::min)(b.min_x, x), b.max_x = (std::max)(b.max_x, x);
            b.min_y = (std::min)(b.min_y, y), b.max_y = (std::max)(b.max_y, y);
            ++b.pixels;
            if (y >= low_row) ++b.pixels_low;
        }
    }
    return b;
}

/// One bright particle falling straight down from y = 2.
VfxLayerDesc falling(f32 size) {
    VfxLayerDesc l{.name = "drop", .count = 1, .lifetime_sec = 4.0f, .emission = "burst"};
    l.emitter = {.position = {0.0f, 2.0f, 0.0f}, .direction = {0.0f, -1.0f, 0.0f}, .speed = {3.0f, 3.0f}};
    l.size = {size, size};
    l.color_start = {0.45f, 0.45f, 0.45f, 1.0f}; // below the bloom knee: no halo, exact footprints
    l.color_end = l.color_start;
    return l;
}

} // namespace

TEST_CASE("VFX P4 hex colours are sRGB, alpha stays linear", "[vfx][p4][palette]") {
    CHECK(*parse_vfx_hex_color("#ffffff") == std::array<f32, 4>{1.0f, 1.0f, 1.0f, 1.0f});
    CHECK(*parse_vfx_hex_color("#000000") == std::array<f32, 4>{0.0f, 0.0f, 0.0f, 1.0f});
    const auto grey = *parse_vfx_hex_color("#80808080");
    CHECK(grey[0] == Catch::Approx(0.2158f).margin(1e-3));
    CHECK(grey[3] == Catch::Approx(128.0f / 255.0f));
    CHECK(parse_vfx_hex_color("#FFaa00")->at(0) == 1.0f);
    for (const char* bad : {"ffffff", "#fff", "#gggggg", "#ffffff0", ""}) CHECK_FALSE(parse_vfx_hex_color(bad).has_value());
}

TEST_CASE("VFX P4 palette references resolve to linear RGBA before validation", "[vfx][p4][palette]") {
    const auto r = parse_ok(recipe(R"({"ember":"#ff0000","hdr":[4,2,1,1]})",
                                   R"(,"color_start":"$ember@0.5","color_end":"$hdr","intensity":1)"));
    CHECK(r.layers[0].color_start == std::array<f32, 4>{1.0f, 0.0f, 0.0f, 0.5f});
    CHECK(r.layers[0].color_end == std::array<f32, 4>{4.0f, 2.0f, 1.0f, 1.0f});
    const auto hex = parse_ok(recipe("", R"(,"color_start":"#ffffff@0","color_end":"#00000080")"));
    CHECK(hex.layers[0].color_start == std::array<f32, 4>{1.0f, 1.0f, 1.0f, 0.0f});
    CHECK(hex.layers[0].color_end[3] == Catch::Approx(128.0f / 255.0f));
    // The same colours written as arrays give the same recipe.
    const auto arrays = parse_ok(recipe("", R"(,"color_start":[1,0,0,0.5],"color_end":[4,2,1,1],"intensity":1)"));
    CHECK(arrays.layers[0].color_start == r.layers[0].color_start);
}

TEST_CASE("VFX P4 palette errors carry the path and a fix", "[vfx][p4][palette]") {
    const auto missing = parse_error(recipe(R"({"sea":"#3070a0"})", R"(,"color_start":"$foam")"));
    CHECK(missing.find("$.layers[0].color_start") != std::string::npos);
    CHECK(missing.find("Fix: add it to \"palette\" or use one of $sea") != std::string::npos);
    CHECK(parse_error(recipe("", R"(,"color_end":"#12")")).find("Fix: write sRGB hex") != std::string::npos);
    CHECK(parse_error(recipe("", R"(,"color_end":"#ffffff@2")")).find("must be a number in [0, 1]. Fix:") != std::string::npos);
    CHECK(parse_error(recipe("", R"(,"color_end":"red")")).find("is not a colour. Fix:") != std::string::npos);
    CHECK(parse_error(recipe(R"({"Sea":"#3070a0"})", "")).find("$.palette.Sea") != std::string::npos);
    CHECK(parse_error(recipe(R"({"sea":[1,1,1]})", "")).find("Fix:") != std::string::npos);
    CHECK(parse_error(recipe(R"({"sea":[1,1,1,2]})", "")).find("$.palette.sea[3]") != std::string::npos);
    CHECK(parse_error(recipe(R"(["#ffffff"])", "")).find("$.palette") != std::string::npos);
}

TEST_CASE("VFX P4 sprite fields, ground and knobs", "[vfx][p4]") {
    const auto r = parse_ok(recipe("", R"(,"orient":"velocity","stretch":0.2,"aspect":3,"mask":"puff",
        "forces":{"ground":{"response":"bounce","height":0.5,"bounce":0.4}},"knobs":{"scale":2,"speed":2})"));
    const auto& l = r.layers[0];
    CHECK(l.orient == "velocity");
    CHECK(l.mask == "puff");
    CHECK(l.aspect == 3.0f);
    CHECK(l.stretch == 0.1f);                 // speed knob: same streak length at twice the speed
    CHECK(l.forces.ground.height == 1.0f);    // scale knob moves the ground with the emitters
    CHECK(l.forces.ground.bounce == 0.4f);
    CHECK(l.forces.ground.response == "bounce");
    CHECK(parse_error(recipe("", R"(,"mask":"star")")).find("Fix: use one of") != std::string::npos);
    CHECK(parse_error(recipe("", R"(,"forces":{"ground":{"response":"stick"}})")).find("$.layers[0].forces.ground.response") !=
          std::string::npos);
    CHECK(parse_error(recipe("", R"(,"aspect":0)")).find("Fix: keep it within") != std::string::npos);
}

TEST_CASE("VFX P4 linter: velocity sprites that never move, ribbon sprite fields, emitters under the ground", "[vfx][p4][lint]") {
    const auto r = parse_ok(R"({"version":"0","name":"l","layers":[
        {"name":"still","renderer":"sprite","count":4,"lifetime_sec":1,"orient":"velocity","emitter":{"speed":[0,0]}},
        {"name":"rib","renderer":"ribbon","count":4,"lifetime_sec":1,"mask":"ring"},
        {"name":"sunk","renderer":"sprite","count":4,"lifetime_sec":1,"emitter":{"direction":[0,-1,0],"speed":[1,1]},
         "forces":{"ground":{"response":"die","height":0.5}}}]})");
    const auto issues = lint_vfx_recipe(r);
    CHECK(has_issue(issues, "$.layers[0].orient", "never moves"));
    CHECK(has_issue(issues, "$.layers[1]", "ignores orient"));
    CHECK(has_issue(issues, "$.layers[2].forces.ground", "below the ground"));
}

TEST_CASE("VFX P4 environment samples parse and lint clean", "[vfx][p4][motif]") {
    usize n = 0;
    for (const auto& e : std::filesystem::directory_iterator(repo_root() / "samples" / "vfx" / "env")) {
        auto m = load_vfx_recipe(e.path());
        INFO(e.path().string());
        INFO((m ? std::string() : m.error().message));
        REQUIRE(m.has_value());
        for (const auto& i : lint_vfx_recipe(*m)) UNSCOPED_INFO(i.path + ": " + i.message);
        CHECK(lint_vfx_recipe(*m).empty());
        ++n;
    }
    CHECK(n == 4u);
    // The environment motifs use hex colours in their presets: they resolve like a recipe's own.
    const auto rain = parse_ok(R"({"version":"0","name":"r","layers":[{"name":"a","motif":"rain"}]})");
    CHECK(rain.layers[0].orient == "velocity");
    CHECK(rain.layers[0].forces.ground.response == "die");
    auto drop = *parse_vfx_hex_color("#9fb4cf");
    drop[3] = 0.6f;
    CHECK(rain.layers[0].color_start == drop);
}

TEST_CASE("VFX P4 velocity sprites stretch along the motion", "[vfx][p4][review][vulkan]") {
    auto dev = rhi::create_rhi_device({.backend = rhi::BackendKind::Vulkan, .headless = true,
                                       .enable_validation = true, .enable_gpu_timestamps = false});
    REQUIRE(dev.has_value());
    auto& device = **dev;

    VfxRecipe square{.name = "s"};
    square.layers = {falling(0.15f)};
    VfxRecipe streak = square;
    streak.layers[0].orient = "velocity";
    streak.layers[0].stretch = 0.4f; // 3 m/s x 0.4 s = a 1.2 m trail above the drop
    const Box a = changed(render_layers(device, square, 8));
    const Box b = changed(render_layers(device, streak, 8));
    REQUIRE(a.pixels > 0u);
    REQUIRE(b.pixels > 0u);
    const u32 a_h = a.max_y - a.min_y + 1, a_w = a.max_x - a.min_x + 1;
    const u32 b_h = b.max_y - b.min_y + 1, b_w = b.max_x - b.min_x + 1;
    INFO("square " << a_w << "x" << a_h << ", streak " << b_w << "x" << b_h);
    CHECK(b_h >= 3u * a_h); // falling streak: much taller on screen
    CHECK(b_w <= a_w + 1u); // and no wider
    CHECK(b.min_y < a.min_y); // the trail is above the head (behind the motion)

    // Masks change the sprite's footprint; soft is the P1 falloff.
    VfxRecipe big = square;
    big.layers[0].size = {0.8f, 0.8f};
    const auto soft = render_layers(device, big, 4);
    for (const char* mask : {"disc", "spark", "ring", "puff"}) {
        VfxRecipe m = big;
        m.layers[0].mask = mask;
        const auto img = render_layers(device, m, 4);
        INFO(mask);
        CHECK(img.particles != soft.particles);
        CHECK(changed(img).pixels > 0u);
    }
    device.wait_idle();
    CHECK(device.validation_error_count() == 0);
}

TEST_CASE("VFX P4 ground plane: die hides particles, bounce keeps them above", "[vfx][p4][review][vulkan]") {
    auto dev = rhi::create_rhi_device({.backend = rhi::BackendKind::Vulkan, .headless = true,
                                       .enable_validation = true, .enable_gpu_timestamps = false});
    REQUIRE(dev.has_value());
    auto& device = **dev;

    // 64 drops fall from y = 2 at 3 m/s; after 1 s they are near y = -1 unless the ground at y = 1
    // (the camera's eye height: below it is the lower half of the image) catches them.
    VfxRecipe none{.name = "g"};
    VfxLayerDesc l = falling(0.12f);
    l.count = 64;
    l.emitter.shape = "disc";
    l.emitter.radius = 1.5f;
    none.layers = {l};
    VfxRecipe die = none;
    die.layers[0].forces.ground = {.response = "die", .height = 1.0f};
    VfxRecipe bounce = none;
    bounce.layers[0].forces.ground = {.response = "bounce", .height = 1.0f, .bounce = 0.5f};

    constexpr u32 kLowRow = kH / 2 + 4; // safely below the y = 1 horizon line
    const Box fell = changed(render_layers(device, none, 25), kLowRow);
    const Box died = changed(render_layers(device, die, 25), kLowRow);
    const Box kept = changed(render_layers(device, bounce, 25), kLowRow);
    INFO("below the ground: none " << fell.pixels_low << ", die " << died.pixels_low << ", bounce " << kept.pixels_low);
    CHECK(fell.pixels_low > 20u);
    CHECK(died.pixels == 0u);        // every drop has landed and is hidden
    CHECK(kept.pixels_low == 0u);    // bounced drops stay on or above the ground
    CHECK(kept.pixels > 0u);
    device.wait_idle();
    CHECK(device.validation_error_count() == 0);
}

TEST_CASE("vfx-review --p2 passes the gates for the environment samples", "[vfx][p4][review][cli][vulkan]") {
    const auto tmp = yr::test::unique_temp_path("yr_vfx_p4_env");
    std::filesystem::remove_all(tmp);
    for (const char* name : {"rain", "campfire_smoke", "embers", "sea_spray"}) {
        const std::string recipe_path = (repo_root() / "samples" / "vfx" / "env" / (std::string(name) + ".yun.vfx.json")).string();
        const std::string dir = (tmp / name).string();
        std::vector<std::string_view> args{recipe_path, "--out", dir, "--p2", "--cost-width", "0"};
        INFO(name);
        CHECK(cli::handle_vfx_review(args) == 0);
        CHECK(std::filesystem::exists(std::filesystem::path(dir) / "contact_sheet.png"));
    }
    std::filesystem::remove_all(tmp);
}
