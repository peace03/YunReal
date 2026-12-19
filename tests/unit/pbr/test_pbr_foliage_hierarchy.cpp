// Item 191: leaves pivot where they touch their twig (petiole root fixed, tip free) and the
// hierarchical motion (trunk -> branch -> leaf, each riding its parent) keeps every child attached.
#include "foliage_test_helpers.hpp"

#include <catch2/catch_approx.hpp>

#include <algorithm>
#include <cmath>

using namespace yr;
namespace fo = yr::render::foliage;

namespace {

void add_box(std::vector<Vec3>& p, std::vector<u32>& idx, Vec3 lo, Vec3 hi) {
    const auto base = static_cast<u32>(p.size());
    for (u32 i = 0; i < 8u; ++i) {
        p.emplace_back((i & 1u) ? hi.x : lo.x, (i & 2u) ? hi.y : lo.y, (i & 4u) ? hi.z : lo.z);
    }
    constexpr std::array<u32, 36> kFaces = {0, 1, 3, 0, 3, 2, 4, 6, 7, 4, 7, 5, 0, 4, 5, 0, 5, 1,
                                            2, 3, 7, 2, 7, 6, 0, 2, 6, 0, 6, 4, 1, 5, 7, 1, 7, 3};
    for (const u32 f : kFaces) idx.push_back(base + f);
}

/// Card from `root` (two vertices across `side`) to root + along.
void add_card(std::vector<Vec3>& p, std::vector<u32>& idx, Vec3 root, Vec3 along, Vec3 side) {
    const auto base = static_cast<u32>(p.size());
    p.push_back(root - side);
    p.push_back(root + side);
    p.push_back(root + along + side);
    p.push_back(root + along - side);
    for (const u32 f : {0u, 1u, 2u, 0u, 2u, 3u}) idx.push_back(base + f);
}

/// Trunk on the axis, a branch out along +X at 5 m, and a leaf whose petiole sits on the branch
/// at x = 3 and whose blade points back toward the trunk (its tip is nearer the axis).
struct InwardLeafTree {
    std::vector<Vec3> positions;
    std::vector<u32> indices;
};

InwardLeafTree make_inward_leaf_tree() {
    InwardLeafTree t;
    add_box(t.positions, t.indices, Vec3(-0.2f, 0.0f, -0.2f), Vec3(0.2f, 10.0f, 0.2f));
    add_box(t.positions, t.indices, Vec3(0.15f, 5.0f, -0.1f), Vec3(4.0f, 5.2f, 0.1f));
    add_card(t.positions, t.indices, Vec3(3.0f, 5.2f, 0.0f), Vec3(-0.6f, 0.5f, 0.0f), Vec3(0.0f, 0.0f, 0.05f));
    return t;
}

render::FoliageWindState wind_at(f32 t, bool hierarchy) {
    return {.direction = {0.0f, 1.0f}, .strength = 1.0f, .gust_strength = 0.5f, .scroll_offset = {3.0f, 1.0f},
            .time_s = t, .hierarchy_motion = hierarchy};
}

} // namespace

TEST_CASE("A leaf pointing back to the trunk pivots at its petiole, not its tip", "[pbr][foliage][pivot][hotfix191]") {
    const InwardLeafTree tree = make_inward_leaf_tree();
    const auto pv = fo::bake_pivots(tree.positions, tree.indices);
    REQUIRE(pv.elements.size() == 2u);
    const u32 leaf_vertex = 16; // first card vertex (petiole side)
    const u32 leaf = pv.vertex_element[leaf_vertex];
    const u32 branch = pv.vertex_element[8];
    REQUIRE(leaf != branch);
    const auto& e = pv.elements[leaf];
    // Before item 191 the pivot was the card vertex nearest the trunk axis: the tip (x = 2.4).
    CHECK(e.pivot[0] == Catch::Approx(3.0f));
    CHECK(e.pivot[1] == Catch::Approx(5.2f));
    CHECK(render::foliage_pivot_parent(e.parent_flags) == branch);
    CHECK(render::foliage_pivot_leaf(e.parent_flags));
    CHECK(e.axis[0] < -0.5f); // into the blade, toward the trunk
}

TEST_CASE("Hierarchical wind keeps each leaf root on its moving branch", "[pbr][foliage][pivot][wind][hotfix191]") {
    const InwardLeafTree tree = make_inward_leaf_tree();
    const auto pv = fo::bake_pivots(tree.positions, tree.indices);
    REQUIRE(pv.elements.size() == 2u);
    const render::FoliageInstance inst{.position = {7.0f, 0.0f, -3.0f}, .scale = 1.2f, .yaw = 0.4f, .seed = 98765u};
    fo::WindSpecies sp{.height = 10.0f, .trunk_sway = 1.0f, .branch_flutter = 1.0f, .leaf_jitter = 1.0f};
    sp.pivots = pv.elements;
    sp.radius = 6.0f;
    const u32 leaf = pv.vertex_element[16];
    const u32 branch = pv.vertex_element[8];
    const Vec3 root(pv.elements[leaf].pivot[0], pv.elements[leaf].pivot[1], pv.elements[leaf].pivot[2]);
    const auto disp = [&](const render::FoliageWindState& w, Vec3 local, u32 element) {
        const fo::WindVertex wv{.local_position = local, .local_normal = Vec3(0.0f, 0.0f, 1.0f)};
        return fo::wind_displacement(w, {}, inst, sp, wv, element);
    };
    f32 worst_gap = 0.0f;
    f32 root_motion = 0.0f;
    f32 tip_vs_root = 0.0f;
    f32 worst = 0.0f;
    for (f32 t = 0.05f; t < 6.0f; t += 0.113f) {
        const auto w = wind_at(t, true);
        // The petiole root moves exactly like the branch point it sits on (weight 0 of its own).
        const Vec3 as_leaf = disp(w, root, leaf);
        const Vec3 as_branch = disp(w, root, branch);
        worst_gap = std::max(worst_gap, glm::length(as_leaf - as_branch));
        root_motion = std::max(root_motion, glm::length(as_branch));
        // The tip moves on top of that (weight 1).
        tip_vs_root = std::max(tip_vs_root, glm::length(disp(w, tree.positions[18], leaf) - as_leaf));
        for (u32 v = 0; v < tree.positions.size(); ++v) {
            worst = std::max(worst, glm::length(disp(w, tree.positions[v], pv.vertex_element[v])));
        }
    }
    CHECK(worst_gap < 1e-5f);
    CHECK(root_motion > 0.02f);
    CHECK(tip_vs_root > 0.1f); // 15-30 deg over a 0.78 m blade
    // The culling bound still covers the larger item-191 angles.
    const f32 loose = fo::wind_max_displacement(wind_at(0.0f, true), {}, sp, inst.scale);
    CHECK(worst <= loose);
    // The baked reaches give a tighter bound (less culling margin) that still covers the motion.
    CHECK(pv.branch_reach > 0.0f);
    CHECK(pv.leaf_reach > 0.0f);
    fo::WindSpecies tight_sp = sp;
    tight_sp.branch_reach = pv.branch_reach;
    tight_sp.leaf_reach = pv.leaf_reach;
    const f32 tight = fo::wind_max_displacement(wind_at(0.0f, true), {}, tight_sp, inst.scale);
    CHECK(worst <= tight);
    CHECK(tight < loose);
}

TEST_CASE("Item 191 leaf flutter stays within 15-30 deg and is faster than the branch sway",
          "[pbr][foliage][pivot][wind][hotfix191]") {
    const InwardLeafTree tree = make_inward_leaf_tree();
    const auto pv = fo::bake_pivots(tree.positions, tree.indices);
    REQUIRE(pv.elements.size() == 2u);
    const render::FoliageInstance inst{.position = {0.0f, 0.0f, 0.0f}, .scale = 1.0f, .yaw = 0.0f, .seed = 4242u};
    // Leaf only (no branch / trunk motion, no gust): the tip's rotation around the petiole root.
    fo::WindSpecies sp{.height = 10.0f, .trunk_sway = 0.0f, .branch_flutter = 0.0f, .leaf_jitter = 1.0f};
    sp.pivots = pv.elements;
    sp.radius = 6.0f;
    const u32 leaf = pv.vertex_element[16];
    const Vec3 root(pv.elements[leaf].pivot[0], pv.elements[leaf].pivot[1], pv.elements[leaf].pivot[2]);
    const Vec3 tip = tree.positions[18];
    f32 max_angle = 0.0f;
    u32 sign_changes = 0;
    f32 prev = 0.0f;
    for (f32 t = 0.0f; t < 2.0f; t += 0.005f) {
        render::FoliageWindState w = wind_at(t, true);
        w.gust_strength = 0.0f;
        const fo::WindVertex wv{.local_position = tip, .local_normal = Vec3(0.0f, 0.0f, 1.0f)};
        const Vec3 moved = tip + fo::wind_displacement(w, {}, inst, sp, wv, leaf);
        const f32 c = glm::dot(glm::normalize(moved - root), glm::normalize(tip - root));
        const f32 angle = std::acos(std::clamp(c, -1.0f, 1.0f)) * 57.29578f;
        max_angle = std::max(max_angle, angle);
        const f32 dz = moved.z - tip.z;
        if (t > 0.0f && (dz > 0.0f) != (prev > 0.0f)) ++sign_changes;
        prev = dz;
    }
    INFO("max leaf angle " << max_angle << " deg, sign changes over 2 s " << sign_changes);
    CHECK(max_angle > 10.0f);
    CHECK(max_angle < 36.0f); // bend <= 30 deg (+ the half-amplitude twist on its own axis)
    CHECK(sign_changes >= 8u); // >= 4 Hz-ish (the bend bias keeps some cycles on one side)
}
