// Item 211 (Phase E1): skinned LODs (pose displacement attributes) vs the runtime's position-only
// LODs on the conditioned D1-a android, judged by the extreme-pose limb cross-section loss.
// Metric lines start with E1_SKINNED (docs/experiments/phase_e1/LOG.md).
#include "yunreal/animation/character_animator.hpp"
#include "yunreal/animation/character_lod.hpp"

#include <catch2/catch_test_macros.hpp>

#include <cstdio>

using namespace yr;
using namespace yr::animation;

TEST_CASE("skinned LODs keep the extreme-pose cross-section within +0.05 of LOD0", "[animation][e1][lod]") {
    auto a = load_character_asset(std::string(YR_SAMPLES_DIR) + "/skyline42/characters/skyline_android.character.json");
    REQUIRE(a.has_value());
    std::vector<ClipDesc> poses;
    for (const auto& c : (*a)->rig.clips) {
        if (c.name.starts_with("qa_")) poses.push_back(c);
    }
    REQUIRE(poses.size() == 3);
    const SkinnedMeshData& mesh = (*a)->rig.meshes.front();
    auto rep = measure_skinned_lods((*a)->crig, mesh, poses);
    REQUIRE(rep.has_value());
    std::printf("E1_SKINNED triangles pos_only=%u/%u/%u skinned=%u/%u/%u ms=%.0f\n", rep->triangles_position_only[0],
                rep->triangles_position_only[1], rep->triangles_position_only[2], rep->triangles_skinned[0],
                rep->triangles_skinned[1], rep->triangles_skinned[2], rep->ms);
    for (const auto& p : rep->poses) {
        std::printf("E1_SKINNED %s lod0=%.4f pos_only=%.4f/%.4f skinned=%.4f/%.4f\n", p.pose.c_str(), p.loss_lod0,
                    p.loss_position_only[0], p.loss_position_only[1], p.loss_skinned[0], p.loss_skinned[1]);
    }
    std::printf("E1_SKINNED max_delta pos_only=%.4f skinned=%.4f\n", rep->max_delta_position_only, rep->max_delta_skinned);
    // Same triangle budget as the runtime LODs (within 5%).
    for (usize l = 1; l < 3; ++l) {
        const f64 a0 = rep->triangles_position_only[l], b0 = rep->triangles_skinned[l];
        CHECK(b0 <= a0 * 1.05 + 3.0);
    }
    CHECK(rep->max_delta_skinned <= 0.05);
    CHECK(rep->passed);

    // The LOD index buffers reference the same vertices and stay valid triangle lists.
    auto lods = generate_skinned_lods((*a)->crig, mesh, poses);
    REQUIRE(lods.has_value());
    CHECK(lods->poses == 3u);
    for (const auto& idx : lods->indices) {
        CHECK(idx.size() % 3 == 0);
        CHECK(!idx.empty());
        CHECK(std::ranges::all_of(idx, [&](u32 i) { return i < mesh.positions.size(); }));
    }
}
