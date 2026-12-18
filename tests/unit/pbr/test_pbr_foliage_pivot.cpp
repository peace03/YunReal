// Stage 2.5 bundle 4: Pivot Painter bake and hierarchical wind (CPU mirror and GPU), the wind (WPO)
// fade before the impostor band (no pop at the LOD1 -> impostor switch) and the leaf transmission
// term.
#include "foliage_test_helpers.hpp"

#include <catch2/catch_approx.hpp>

#include <algorithm>
#include <cmath>

using namespace yr;
using namespace yr::pbr_test;
using namespace yr::terrain_test;
using namespace yr::foliage_test;
namespace fo = yr::render::foliage;

namespace {

const auto kVoid = [](f32, f32) { return -500.0f; };

void add_box(std::vector<Vec3>& p, std::vector<u32>& idx, Vec3 lo, Vec3 hi) {
    const auto base = static_cast<u32>(p.size());
    for (u32 i = 0; i < 8u; ++i) {
        p.emplace_back((i & 1u) ? hi.x : lo.x, (i & 2u) ? hi.y : lo.y, (i & 4u) ? hi.z : lo.z);
    }
    constexpr std::array<u32, 36> kFaces = {0, 1, 3, 0, 3, 2, 4, 6, 7, 4, 7, 5, 0, 4, 5, 0, 5, 1,
                                            2, 3, 7, 2, 7, 6, 0, 2, 6, 0, 6, 4, 1, 5, 7, 1, 7, 3};
    for (const u32 f : kFaces) idx.push_back(base + f);
}

void add_card(std::vector<Vec3>& p, std::vector<u32>& idx, Vec3 attach, Vec3 along, Vec3 side) {
    const auto base = static_cast<u32>(p.size());
    p.push_back(attach - side);
    p.push_back(attach + side);
    p.push_back(attach + along + side);
    p.push_back(attach + along - side);
    for (const u32 f : {0u, 1u, 2u, 0u, 2u, 3u}) idx.push_back(base + f);
}

/// Trunk (10 m box on the axis), one branch box out along +X at 5 m, two cards hanging from it.
struct TestTree {
    std::vector<Vec3> positions;
    std::vector<u32> indices;
};

TestTree make_tree() {
    TestTree t;
    add_box(t.positions, t.indices, Vec3(-0.2f, 0.0f, -0.2f), Vec3(0.2f, 10.0f, 0.2f));
    add_box(t.positions, t.indices, Vec3(0.15f, 5.0f, -0.1f), Vec3(4.0f, 5.2f, 0.1f));
    add_card(t.positions, t.indices, Vec3(2.0f, 5.2f, 0.0f), Vec3(0.5f, 0.6f, 0.0f), Vec3(0.0f, 0.0f, 0.2f));
    add_card(t.positions, t.indices, Vec3(3.5f, 5.2f, 0.0f), Vec3(0.4f, 0.5f, 0.0f), Vec3(0.0f, 0.0f, 0.2f));
    return t;
}

render::FoliageWindState wind_at(f32 strength, f32 t) {
    return {.direction = {0.0f, 1.0f}, .strength = strength, .gust_strength = 0.0f, .time_s = t};
}

f32 luminance_of(const std::array<f32, 4>& c) {
    return 0.2126f * c[0] + 0.7152f * c[1] + 0.0722f * c[2];
}

} // namespace

TEST_CASE("Pivot bake: trunk, branch and cards form a hierarchy", "[pbr][foliage][pivot]") {
    const TestTree tree = make_tree();
    const auto pv = fo::bake_pivots(tree.positions, tree.indices);
    REQUIRE(pv.vertex_element.size() == tree.positions.size());
    REQUIRE(pv.elements.size() == 3u);
    for (u32 i = 0; i < 8u; ++i) CHECK(pv.vertex_element[i] == render::kNoFoliagePivot); // trunk
    CHECK(pv.trunk_vertices == 8u);
    const u32 branch = pv.vertex_element[8];
    const u32 card_a = pv.vertex_element[16];
    const u32 card_b = pv.vertex_element[20];
    REQUIRE(branch < 3u);
    const auto& b = pv.elements[branch];
    CHECK(render::foliage_pivot_parent(b.parent_flags) == render::kNoFoliagePivot);
    CHECK(render::foliage_pivot_depth(b.parent_flags) == 0u);
    CHECK_FALSE(render::foliage_pivot_leaf(b.parent_flags));
    CHECK(b.pivot[0] == Catch::Approx(0.15f)); // the end touching the trunk
    CHECK(b.axis[0] > 0.95f);
    CHECK(b.extent > 3.8f);
    for (const u32 c : {card_a, card_b}) {
        const auto& e = pv.elements[c];
        INFO("card element " << c);
        CHECK(render::foliage_pivot_parent(e.parent_flags) == branch);
        CHECK(render::foliage_pivot_depth(e.parent_flags) == 1u);
        CHECK(render::foliage_pivot_leaf(e.parent_flags));
        CHECK(e.pivot[1] == Catch::Approx(5.2f));
    }
    // Deterministic and robust to a single piece / bad input.
    const auto again = fo::bake_pivots(tree.positions, tree.indices);
    CHECK(again.vertex_element == pv.vertex_element);
    std::vector<Vec3> one;
    std::vector<u32> one_idx;
    add_box(one, one_idx, Vec3(-0.2f, 0.0f, -0.2f), Vec3(0.2f, 3.0f, 0.2f));
    CHECK(fo::bake_pivots(one, one_idx).elements.empty());
    one[0].x = std::numeric_limits<f32>::quiet_NaN();
    CHECK(fo::bake_pivots(one, one_idx).elements.empty());
}

TEST_CASE("Pivot wind keeps pieces rigid where the translation wind stretches them", "[pbr][foliage][pivot][wind]") {
    const TestTree tree = make_tree();
    const auto pv = fo::bake_pivots(tree.positions, tree.indices);
    const render::FoliageInstance inst{.position = {3.0f, 0.0f, -2.0f}, .scale = 1.3f, .yaw = 0.7f, .seed = 12345u};
    fo::WindSpecies legacy{.height = 10.0f, .trunk_sway = 0.0f, .branch_flutter = 1.0f, .leaf_jitter = 0.0f};
    fo::WindSpecies pivot = legacy;
    pivot.pivots = pv.elements;
    pivot.radius = 6.0f;
    pivot.leaf_jitter = 1.0f; // twist and bend of the cards too
    const auto moved = [&](const fo::WindSpecies& sp, u32 v, f32 t) {
        const fo::WindVertex wv{.local_position = tree.positions[v], .local_normal = Vec3(0.0f, 0.0f, 1.0f)};
        return fo::instance_local_to_world(inst, tree.positions[v]) +
               fo::wind_displacement(wind_at(1.0f, t), {}, inst, sp, wv, pv.vertex_element[v]);
    };
    // Every edge of a branch / card keeps its length (rotations only, no trunk bend here).
    f32 pivot_stretch = 0.0f;
    f32 legacy_stretch = 0.0f;
    f32 pivot_motion = 0.0f;
    for (f32 t = 0.3f; t < 6.0f; t += 0.7f) {
        for (usize i = 36; i + 2u < tree.indices.size(); i += 3u) { // skip the trunk
            for (u32 e = 0; e < 3u; ++e) {
                const u32 a = tree.indices[i + e];
                const u32 b = tree.indices[i + (e + 1u) % 3u];
                const f32 rest = glm::length(fo::instance_local_to_world(inst, tree.positions[a]) -
                                             fo::instance_local_to_world(inst, tree.positions[b]));
                pivot_stretch = std::max(pivot_stretch, std::abs(glm::length(moved(pivot, a, t) - moved(pivot, b, t)) - rest) / rest);
                legacy_stretch =
                    std::max(legacy_stretch, std::abs(glm::length(moved(legacy, a, t) - moved(legacy, b, t)) - rest) / rest);
            }
        }
        pivot_motion = std::max(pivot_motion, glm::length(moved(pivot, 18, t) - fo::instance_local_to_world(inst, tree.positions[18])));
    }
    WARN("max relative edge stretch: pivot " << pivot_stretch << ", legacy translation " << legacy_stretch
                                             << "; card tip motion " << pivot_motion << " m");
    CHECK(pivot_stretch < 1e-4f);
    CHECK(legacy_stretch > 0.01f);
    CHECK(pivot_motion > 0.05f);
    // A card follows its branch: its pivot stays on the moved branch surface (rigid attach), i.e.
    // the card pivot moves like the branch point it hangs from.
    const u32 card_vertex = 16;
    const auto& card = pv.elements[pv.vertex_element[card_vertex]];
    const Vec3 card_pivot(card.pivot[0], card.pivot[1], card.pivot[2]);
    const fo::WindSpecies branch_only = [&] {
        fo::WindSpecies s = pivot;
        s.leaf_jitter = 0.0f; // cards do not move on their own
        return s;
    }();
    const auto at = [&](Vec3 local, u32 element) {
        const fo::WindVertex wv{.local_position = local, .local_normal = Vec3(0.0f, 0.0f, 1.0f)};
        return fo::wind_displacement(wind_at(1.0f, 2.1f), {}, inst, branch_only, wv, element);
    };
    const Vec3 via_card = at(card_pivot, pv.vertex_element[card_vertex]);
    const Vec3 via_branch = at(card_pivot, pv.vertex_element[8]);
    CHECK(glm::length(via_card - via_branch) < 1e-5f);
    CHECK(glm::length(via_branch) > 1e-3f);
    // The culling bound covers the pivot motion with the trunk bend on.
    pivot.trunk_sway = 1.0f;
    const f32 bound = fo::wind_max_displacement(wind_at(1.0f, 0.0f), {}, pivot, inst.scale);
    f32 worst = 0.0f;
    for (f32 t = 0.0f; t < 8.0f; t += 0.37f) {
        for (u32 v = 0; v < tree.positions.size(); ++v) {
            const fo::WindVertex wv{.local_position = tree.positions[v], .local_normal = Vec3(0.0f, 0.0f, 1.0f)};
            worst = std::max(worst, glm::length(fo::wind_displacement(wind_at(1.0f, t), {}, inst, pivot, wv, pv.vertex_element[v])));
        }
    }
    INFO("max displacement " << worst << " <= bound " << bound);
    CHECK(worst <= bound);
}

TEST_CASE("Wind fades out before the impostor cross-fade", "[pbr][foliage][pivot][wind]") {
    const auto band = fo::wind_lod_band(14.0f, 45.0f, 6.0f, true);
    CHECK(band[1] == Catch::Approx(39.0f)); // impostor cross-fade starts at 45 - 6
    CHECK(band[0] == Catch::Approx(39.0f - 0.4f * 25.0f));
    CHECK(fo::wind_lod_fade(band, 10.0f) == 1.0f);
    CHECK(fo::wind_lod_fade(band, band[0]) == 1.0f);
    CHECK(fo::wind_lod_fade(band, band[1]) == 0.0f);
    CHECK(fo::wind_lod_fade(band, 100.0f) == 0.0f);
    f32 prev = 1.0f;
    for (f32 d = band[0]; d <= band[1]; d += 0.25f) {
        const f32 f = fo::wind_lod_fade(band, d);
        CHECK(f <= prev);
        prev = f;
    }
    // Shrubs: an 8 m cross-fade into a 14 m impostor starts at 6 m, before LOD1 (10 m). The fade
    // still spans a quarter of the distance instead of stopping hard.
    const auto shrub = fo::wind_lod_band(10.0f, 14.0f, 8.0f, true);
    CHECK(shrub[1] == Catch::Approx(6.0f));
    CHECK(shrub[0] == Catch::Approx(4.5f));
    const auto none = fo::wind_lod_band(14.0f, 45.0f, 6.0f, false);
    CHECK(fo::wind_lod_fade(none, 1000.0f) == 1.0f);
    // A static instance: lod_fade 0 leaves only the interactors.
    const render::FoliageInstance inst{.scale = 1.0f, .seed = 7u};
    const fo::WindSpecies ws{.height = 2.0f};
    const fo::WindVertex top{.local_position = Vec3(0.5f, 2.0f, 0.0f), .local_normal = Vec3(0.0f, 0.0f, 1.0f)};
    CHECK(glm::length(fo::wind_displacement(wind_at(2.0f, 1.3f), {}, inst, ws, top, render::kNoFoliagePivot, 0.0f)) == 0.0f);
    CHECK(glm::length(fo::wind_displacement(wind_at(2.0f, 1.3f), {}, inst, ws, top)) > 0.01f);
}

TEST_CASE("Foliage LOD1 is still at the impostor band and sways closer in", "[pbr][foliage][pivot][wind][vulkan]") {
    FoliageRig rig;
    if (!rig.init_foliage(false, kVoid)) return;
    auto& sp = rig.data.species[0];
    // Impostor LOD without baking one: valid handles are enough for the band (the impostor draw
    // itself is never reached at these distances).
    sp.lod1_distance_m = 1.0f;
    sp.impostor_distance_m = 40.0f;
    sp.cull_distance_m = 200.0f;
    sp.fade_width_m = 4.0f;
    const auto atlas = rig.device->create_texture({.width = 8, .height = 8, .format = rhi::Format::RGBA8_UNORM,
                                                   .debug_name = "test_impostor_stub"});
    REQUIRE(atlas.has_value());
    sp.impostor = {.albedo_alpha = *atlas, .normal_thickness = *atlas};
    // Pivot data on the cross quads: each quad is a leaf element hanging from the trunk.
    const auto verts = cross_quads(rig.plant_height);
    std::vector<Vec3> pos;
    for (const auto& v : verts) pos.emplace_back(v.position[0], v.position[1], v.position[2]);
    std::vector<Vec3> with_trunk = pos;
    std::vector<u32> idx = kCrossIndices;
    add_box(with_trunk, idx, Vec3(-0.02f, 0.0f, -0.02f), Vec3(0.02f, 2.0f, 0.02f));
    const auto pv = fo::bake_pivots(with_trunk, idx);
    REQUIRE(pv.elements.size() == 2u);
    std::vector<u32> words(pv.vertex_element.begin(), pv.vertex_element.begin() + 8);
    const usize first = words.size();
    words.resize(first + pv.elements.size() * 8u);
    std::memcpy(words.data() + first, pv.elements.data(), pv.elements.size() * sizeof(render::FoliagePivotElement));
    const auto pivot_buffer =
        rig.upload(std::span<const u8>(reinterpret_cast<const u8*>(words.data()), words.size() * 4u), false, false);
    sp.lod0.pivots = pivot_buffer;
    sp.lod0.pivot_base = static_cast<u32>(first);
    sp.pivot_wind = true;
    const auto render_at = [&](f32 dist, f32 strength) {
        rig.set_instances({render::FoliageInstance{.position = {0.0f, 0.0f, dist}, .scale = 3.0f, .seed = 99u}});
        rig.data.wind = rig.data.prev_wind = wind_at(strength, 1.7f);
        rig.data.wind.direction = {1.0f, 0.0f};
        rig.data.prev_wind.direction = {1.0f, 0.0f};
        const auto cam = camera_at(Vec3(0.0f, 3.0f, 0.0f), Vec3(0.0f, 3.0f, dist), rig.width, rig.height);
        rig.frame(cam);
        auto a = rig.device->readback_texture(rig.bundle.targets.albedo);
        REQUIRE(a.has_value());
        return std::move(*a);
    };
    // At 37 m (inside the wind fade's end, 36 m = 40 - 4): bit-identical with and without wind.
    const usize far_changed = differing_texels(render_at(37.0f, 0.0f), render_at(37.0f, 3.0f), 4u);
    // At 12 m: the pivot wind moves the quads.
    const usize near_changed = differing_texels(render_at(12.0f, 0.0f), render_at(12.0f, 3.0f), 4u);
    INFO("texels changed by the wind: 37 m " << far_changed << ", 12 m " << near_changed);
    CHECK(far_changed == 0u);
    CHECK(near_changed > 20u);
    CHECK(rig.device->validation_error_count() == 0u);
    rig.device->wait_idle();
    rig.device->destroy_texture(*atlas);
    rig.device->destroy_buffer(pivot_buffer);
}

TEST_CASE("Leaf transmission tints back light and lets the sky through", "[pbr][foliage][vulkan]") {
    // Camera in front, sun behind the plant: only the transmitted light reaches the camera side.
    const auto lit = [](f32 transmission) -> std::array<f32, 4> {
        FoliageRig rig;
        if (!rig.init_foliage(false, kVoid, 0xFF000000u, true)) return {-1.0f, 0.0f, 0.0f, 0.0f};
        rig.data.species[0].lod0.parts[0].material.translucency = 1.0f;
        rig.data.species[0].lod0.parts[0].material.base_color_factor = {0.12f, 0.3f, 0.05f, 1.0f};
        rig.set_instances({render::FoliageInstance{}});
        render::PbrLightData lights{};
        lights.sun.color = {1.0f, 1.0f, 1.0f};
        lights.sun.intensity_lux = 100000.0f;
        lights.sun.cast_shadows = false;
        lights.sun_direction = {0.0f, -0.2f, -1.0f};
        auto cam = camera_at(Vec3(0.0f, 1.0f, -5.0f), Vec3(0.0f, 1.0f, 0.0f), rig.width, rig.height);
        cam.foliage_transmission = transmission;
        rig.frame(cam, &lights);
        const auto hdr = rig.device->readback_texture(rig.bundle.hdr_lit);
        REQUIRE(hdr.has_value());
        std::array<f32, 4> sum{};
        for (u32 y = rig.height / 2u - 10u; y < rig.height / 2u + 10u; ++y) {
            for (u32 x = rig.width / 2u - 5u; x < rig.width / 2u + 5u; ++x) {
                const auto c = read_rgba16f(*hdr, rig.width, x, y);
                for (u32 k = 0; k < 3u; ++k) sum[k] += c[k] / 200.0f;
            }
        }
        CHECK(rig.device->validation_error_count() == 0u);
        return sum;
    };
    const auto before = lit(0.0f);
    if (before[0] < 0.0f) return;
    const auto after = lit(1.0f);
    const auto again = lit(0.0f);
    CHECK(again == before); // 0 = the previous term, deterministic
    // Same brightness band, deeper green: the green share of the transmitted light grows.
    const f32 green_before = before[1] / (before[0] + before[1] + before[2]);
    const f32 green_after = after[1] / (after[0] + after[1] + after[2]);
    INFO("luminance " << luminance_of(before) << " -> " << luminance_of(after) << ", green share " << green_before
                      << " -> " << green_after);
    CHECK(green_after > green_before + 0.02f);
    CHECK(luminance_of(after) > 0.7f * luminance_of(before));
}
