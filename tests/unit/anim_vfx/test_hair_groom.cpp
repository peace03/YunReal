// Phase J-1 strand hair: groom generation on the sample character (deterministic, hair length kept, outside
// the body, curl control), the Character Conditioner option, and the GPU passes of render::HairStrands.
#include "yunreal/animation/character_animator.hpp"
#include "yunreal/animation/character_conditioner.hpp"
#include "yunreal/animation/hair_groom.hpp"
#include "yunreal/render/hair_strands.hpp"
#include "yunreal/rhi/rhi_device.hpp"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/packing.hpp>

#include <chrono>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>

using namespace yr;
using namespace yr::animation;

namespace {

std::shared_ptr<const CharacterAsset> android() {
    static std::shared_ptr<const CharacterAsset> a = [] {
        auto r = load_character_asset(std::string(YR_SAMPLES_DIR) + "/skyline42/characters/skyline_android.character.json");
        REQUIRE(r.has_value());
        return *r;
    }();
    return a;
}

HairRecipe sample(const char* name, u32 strands) {
    std::ifstream in(std::string(YR_SAMPLES_DIR) + "/skyline42/hair/" + name + ".hair.json", std::ios::binary);
    auto r = parse_hair_recipe(std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>()));
    REQUIRE(r.has_value());
    r->scalp.strands = strands;
    return *r;
}

Result<HairGroom> grow(const HairRecipe& r) {
    const auto a = android();
    return build_hair_groom(a->crig.joints(), a->crig.inverse_bind(), a->rig.meshes.front(), r);
}

/// Mean distance root to tip over hair length: 1 = straight.
f32 straightness(const HairGroom& g) {
    f32 sum = 0.0f;
    for (usize i = 0; i < g.strands.size(); ++i) {
        sum += glm::length(g.positions[(i + 1) * g.points - 1] - g.positions[i * g.points]) / g.strands[i].length_m;
    }
    return sum / static_cast<f32>(g.strands.size());
}

} // namespace

TEST_CASE("Hair groom: the sample styles pass their checks and are deterministic", "[hair][j1]") {
    for (const char* name : {"j1_long_wavy", "j1_short_textured", "j1_ringlets", "j1_coily"}) {
        INFO(name);
        const HairRecipe r = sample(name, 3000);
        auto a = grow(r);
        REQUIRE(a.has_value());
        CHECK(a->strands.size() == 3000u);
        CHECK(a->positions.size() == a->strands.size() * a->points);
        CHECK(a->qa.passed);
        CHECK(a->qa.inside_body_pct < 0.5f);
        CHECK(a->qa.root_offset_max_m < 0.004f);
        CHECK(a->joint == "head");
        bool finite = true;
        for (const Vec3& p : a->positions) finite &= std::isfinite(p.x) && std::isfinite(p.y) && std::isfinite(p.z);
        CHECK(finite);
        auto b = grow(r);
        REQUIRE(b.has_value());
        CHECK(std::memcmp(a->positions.data(), b->positions.data(), a->positions.size() * sizeof(Vec3)) == 0);
        CHECK(a->volume.density == b->volume.density);
        const HairShadowProxy proxy = make_hair_shadow_proxy(*a, 500);
        CHECK(proxy.indices.size() == 500u * 7u * 6u);
        CHECK(*std::ranges::max_element(proxy.indices) < proxy.positions.size());
    }
}

TEST_CASE("Hair curl: tighter curls shorten the reach, not the hair", "[hair][j1]") {
    HairRecipe r = sample("j1_ringlets", 2000);
    r.curl.weight = 0.0f;
    r.frizz = {.amplitude_m = 0.0f, .flyaways = 0.0f};
    r.style.length_random = 0.0f;
    HairRecipe straight = r;
    straight.curl.shape = "none";
    HairRecipe loose = r;
    loose.curl.turns_per_m = 8.0f;
    auto s = grow(straight), l = grow(loose), t = grow(r);
    REQUIRE((s && l && t));
    CHECK(s->qa.curl_turns_mean == 0.0f);
    CHECK(l->qa.curl_turns_mean > 1.0f);
    CHECK(t->qa.curl_turns_mean > 1.5f * l->qa.curl_turns_mean);
    CHECK(straightness(*l) < straightness(*s));
    CHECK(straightness(*t) < straightness(*l));
    CHECK(std::abs(t->qa.length_mean_m - s->qa.length_mean_m) < 0.1f * s->qa.length_mean_m);
}

TEST_CASE("Hair recipe: unknown keys, bad values and a missing head joint are refused", "[hair][j1]") {
    CHECK(parse_hair_recipe("{}").has_value());
    CHECK_FALSE(parse_hair_recipe(R"({"curls": {}})"));
    CHECK_FALSE(parse_hair_recipe(R"({"scalp": {"strands": 5000000}})"));
    CHECK_FALSE(parse_hair_recipe(R"({"curl": {"shape": "spiral"}})"));
    CHECK_FALSE(parse_hair_recipe(R"({"style": {"length_top_m": -1}})"));
    HairRecipe nan;
    nan.curl.radius_m = NAN;
    CHECK_FALSE(validate_hair_recipe(nan));
    const HairRecipe r = sample("j1_ringlets", 500);
    auto text = write_hair_recipe(r);
    REQUIRE(text.has_value());
    auto back = parse_hair_recipe(*text);
    REQUIRE(back.has_value());
    CHECK(back->curl.turns_per_m == r.curl.turns_per_m);
    const auto a = android();
    CHECK_FALSE(build_hair_groom(a->crig.joints(), a->crig.inverse_bind(), a->rig.meshes.front(), r, "tail"));
}

TEST_CASE("Character conditioner: a hair recipe is grown, checked and saved with the character", "[hair][j1][character]") {
    // The sample character back as a source: its animation joints, twist weights returned to their bones.
    const auto a = android();
    const auto& mesh = a->rig.meshes.front();
    const u32 nj = static_cast<u32>(a->crig.desc().animation_joints.size());
    CharacterSource s{.name = "hairy", .license = {.spdx = "self-generated", .author = "YunReal J-1", .basis = "sample character of this repository (CC0)"}};
    for (u32 j = 0; j < nj; ++j) {
        const Vec3 h = Vec3(glm::inverse(a->crig.inverse_bind()[j])[3]);
        s.joints.push_back({.name = a->crig.joints()[j].name, .parent = a->crig.joints()[j].parent, .head = {h.x, h.y, h.z}, .tail = {h.x, h.y + 0.05f, h.z}});
    }
    for (usize i = 0; i < mesh.positions.size(); ++i) {
        s.positions.push_back({mesh.positions[i].x, mesh.positions[i].y, mesh.positions[i].z});
        auto& inf = s.influences.emplace_back();
        for (u32 k = 0; k < 4; ++k) {
            const f32 w = mesh.weights[i][static_cast<int>(k)];
            const u32 j = mesh.joints[i][k];
            if (w > 0.0f) inf.push_back({static_cast<f32>(j < nj ? j : static_cast<u32>(a->crig.joints()[j].parent)), w});
        }
    }
    for (usize t = 0; t < mesh.indices.size(); t += 3) s.triangles.push_back({mesh.indices[t], mesh.indices[t + 1], mesh.indices[t + 2]});

    auto bald = condition_character_source(s, {.qa = false});
    REQUIRE(bald.has_value());
    CHECK_FALSE(bald->report.hair.has_value());
    auto plain = write_character_desc(bald->desc);
    REQUIRE(plain.has_value());
    CHECK(plain->find("\"hair\"") == std::string::npos); // output without the option is what it was

    CharacterConditionOptions o{.qa = false};
    o.hair = sample("j1_ringlets", 2000);
    auto hairy = condition_character_source(s, o);
    REQUIRE(hairy.has_value());
    REQUIRE(hairy->report.hair.has_value());
    CHECK(hairy->report.hair->strands == 2000u);
    CHECK(hairy->report.hair->passed);
    CHECK(hairy->desc.hair == "hairy.hair.json");
    auto text = write_character_desc(hairy->desc);
    REQUIRE(text.has_value());
    auto back = parse_character_desc(*text);
    REQUIRE(back.has_value());
    CHECK(back->hair == "hairy.hair.json");
}

TEST_CASE("Hair strands: GPU passes draw the groom over the scene, nothing without draws", "[hair][j1][gpu]") {
    const bool ortho = GENERATE(false, true);
    CAPTURE(ortho);
    auto dev = rhi::create_rhi_device({.headless = true, .enable_validation = true});
    if (!dev) SKIP("Headless Vulkan unavailable: " << dev.error().message);
    auto& device = **dev;
    auto g = grow(sample("j1_long_wavy", 8000));
    REQUIRE(g.has_value());
    render::HairStrandsMesh m{.points = g->points, .positions = g->positions, .strands = {},
                              .volume_origin = g->volume.origin, .volume_cell_m = g->volume.cell_m, .volume_size = g->volume.size,
                              .density = g->volume.density, .visibility = g->volume.visibility};
    for (const auto& s : g->strands) m.strands.push_back({s.color[0], s.color[1], s.color[2], s.width_scale});
    render::HairStrands hair;
    render::HairStrandsMesh broken = m;
    broken.points = m.points + 1u;
    CHECK_FALSE(hair.add_groom(device, broken));
    auto id = hair.add_groom(device, m);
    REQUIRE(id.has_value());

    constexpr u32 kSize = 256;
    auto cube = device.create_texture({.width = 4, .height = 4, .format = rhi::Format::RGBA16_FLOAT, .render_target = true,
                                       .debug_name = "test_sky", .array_size = 6, .is_cubemap = true});
    REQUIRE(cube.has_value());
    const Mat4 view = glm::lookAt(Vec3(0.0f, 1.6f, 1.2f), Vec3(0.0f, 1.6f, 0.0f), Vec3(0.0f, 1.0f, 0.0f));
    constexpr f32 n = 0.1f, f = 50.0f;
    Mat4 proj(0.0f); // reversed Z
    proj[0][0] = proj[1][1] = 1.0f / std::tan(glm::radians(20.0f));
    proj[2][2] = n / (f - n);
    proj[2][3] = -1.0f;
    proj[3][2] = n * f / (f - n);
    if (ortho) { // 0.9 m high: about what the perspective camera sees at the head
        proj = Mat4(0.0f);
        proj[0][0] = proj[1][1] = 2.0f / 0.9f;
        proj[2][2] = 1.0f / (f - n);
        proj[3][2] = f / (f - n);
        proj[3][3] = 1.0f;
    }
    const auto arr = [](const Mat4& x) {
        std::array<f32, 16> v{};
        std::memcpy(v.data(), &x, sizeof(v));
        return v;
    };
    render::PbrCameraData cam{};
    cam.view = arr(view);
    cam.proj = arr(proj);
    cam.view_proj = cam.prev_view_proj = arr(proj * view);
    cam.inv_view_proj = arr(glm::inverse(proj * view));
    cam.position = {0.0f, 1.6f, 1.2f};
    cam.near_plane = ortho ? -n : n;
    cam.far_plane = f;
    cam.width = cam.height = kSize;
    render::PbrLightData lights{};

    render::RenderGraph graph;
    const auto render = [&](bool with_hair, std::vector<u8>& lit, std::vector<u8>& velocity) {
        graph.clear();
        for (const render::RdgResourceDesc& r : {render::RdgResourceDesc{.name = "hdr_lit", .format = "RGBA16_FLOAT"},
                                                 render::RdgResourceDesc{.name = "gbuffer_velocity", .format = "RG16_FLOAT"},
                                                 render::RdgResourceDesc{.name = "depth", .format = "D32_FLOAT"},
                                                 render::RdgResourceDesc{.name = "shadow_cascades", .format = "D32_FLOAT"}}) {
            REQUIRE(graph.add_resource(r).has_value());
        }
        REQUIRE(graph.add_pass({.name = "clear", .writes = {"shadow_cascades", "hdr_lit", "gbuffer_velocity", "depth"}},
                               [&](rhi::IRhiCommandList& cmd, const render::RdgExecutionContext& ctx) -> Result<void> {
                                   for (u32 face = 0; face < 6; ++face) {
                                       cmd.begin_render_pass({.color_targets = {*cube}, .clear_colors = {{.rgba = {1, 1, 1, 1}}}, .width = 4, .height = 4,
                                                              .debug_name = "sky", .color_array_slice = face});
                                       cmd.end_render_pass();
                                   }
                                   cmd.begin_render_pass({.color_targets = {ctx.texture("hdr_lit"), ctx.texture("gbuffer_velocity")},
                                                          .clear_colors = {{.rgba = {0, 0, 1, 1}}, {.rgba = {0, 0, 0, 0}}},
                                                          .depth_target = ctx.texture("depth"), .depth_clear_value = 0.0f,
                                                          .width = kSize, .height = kSize, .debug_name = "clear"});
                                   cmd.end_render_pass();
                                   return {};
                               })
                    .has_value());
        const render::HairDraw draw{.groom = *id, .prev_head = glm::translate(Mat4(1.0f), Vec3(0.05f, 0.0f, 0.0f))};
        auto added = hair.register_with_rdg(graph, cam, lights, with_hair ? std::span(&draw, 1) : std::span<const render::HairDraw>{},
                                            [&] { return render::HairSunShadow{.ibl = {.irradiance_cubemap = *cube, .prefilter_cubemap = *cube}}; });
        REQUIRE(added.has_value());
        CHECK(*added == with_hair);
        REQUIRE(graph.mark_output("hdr_lit").has_value());
        REQUIRE(graph.mark_output("gbuffer_velocity").has_value());
        REQUIRE(graph.compile(device, kSize, kSize).has_value());
        CHECK(graph.last_stats().active_passes == (with_hair ? 3u : 1u));
        auto cmd = device.create_command_list();
        REQUIRE(cmd.has_value());
        (*cmd)->begin();
        REQUIRE(graph.execute(device, **cmd).has_value());
        (*cmd)->end();
        REQUIRE(device.submit(**cmd).has_value());
        auto a = device.readback_texture(graph.get_texture("hdr_lit"));
        auto b = device.readback_texture(graph.get_texture("gbuffer_velocity"));
        REQUIRE((a.has_value() && b.has_value()));
        lit = *a;
        velocity = *b;
    };
    std::vector<u8> bald, still, lit, velocity, again, again_velocity;
    render(false, bald, still);
    render(true, lit, velocity);
    render(true, again, again_velocity);
    CHECK(lit == again); // same frame, same pixels
    u32 covered = 0, changed_corner = 0, moving = 0, bad = 0;
    for (u32 i = 0; i < kSize * kSize; ++i) {
        std::array<u16, 4> h{};
        std::memcpy(h.data(), lit.data() + i * 8u, 8u);
        for (const u16 v : h) bad += std::isfinite(glm::unpackHalf1x16(v)) ? 0u : 1u;
        const bool c = std::memcmp(lit.data() + i * 8u, bald.data() + i * 8u, 8u) != 0;
        covered += c ? 1u : 0u;
        if (i % kSize < 16u && i / kSize < 16u) changed_corner += c ? 1u : 0u;
        moving += std::memcmp(velocity.data() + i * 4u, still.data() + i * 4u, 4u) != 0 ? 1u : 0u;
    }
    CHECK(bad == 0u);
    CHECK(covered > kSize * kSize / 20u);
    CHECK(moving > kSize * kSize / 40u);
    CHECK(changed_corner == 0u);
    CHECK(hair.stats().grooms == 1u);
    CHECK(device.validation_error_count() == 0u);
    device.wait_idle();
    hair.remove_groom(device, *id);
    hair.destroy(device);
    graph.release_gpu_resources(device);
    device.destroy_texture(*cube);
}

TEST_CASE("Hair performance options: off by default, checked, table keeps energy", "[hair][j3b]") {
    const HairRecipe r;
    CHECK(r.performance.min_width_px == 0.0f);
    CHECK_FALSE(r.performance.dual_scattering);
    CHECK_FALSE(r.performance.opacity_map);
    CHECK(parse_hair_recipe(R"({"performance": {"min_width_px": 0.8, "dual_scattering": true, "opacity_map": true}})").has_value());
    CHECK_FALSE(parse_hair_recipe(R"({"performance": {"min_width_px": 5}})").has_value());

    const auto lut = render::hair_scatter_lut();
    REQUIRE(lut.size() == usize{render::kHairLutSize} * render::kHairLutSize * 4u);
    const auto at = [&](u32 x, u32 y, u32 c) { return lut[(usize{y} * render::kHairLutSize + x) * 4u + c]; };
    for (u32 y = 1; y < render::kHairLutSize; ++y) CHECK(at(0, y, 0) <= at(0, y - 1u, 0)); // light hair lets more through
    CHECK(at(0, render::kHairLutSize - 1u, 0) > 0);                                       // but never everything
    CHECK(at(render::kHairLutSize - 1u, 16, 1) < at(0, 16, 1) / 2);                        // light along the fibre hardly returns
}
