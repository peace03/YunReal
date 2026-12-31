// Strand tables and hair constants against values read back from the original demo's GPU buffers.
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "portrait_hair.hpp"

#include <algorithm>
#include <bit>
#include <cstring>

using namespace yr;
using namespace yr::render::portrait;

namespace {

constexpr u32 kSkinTriangles = 329'984;

const PortraitPackage& package() {
    static const PortraitPackage p = [] {
        auto r = PortraitPackage::load(YR_REPO_ROOT "/assets/third_party/nobody/adam58.yhuman", PackageKind::Person);
        if (!r) throw std::runtime_error(describe(r.error()));
        return std::move(*r);
    }();
    return p;
}

void check_near(Vec4 a, Vec4 b, f32 tolerance) {
    INFO(a.x << " " << a.y << " " << a.z << " " << a.w << " vs " << b.x << " " << b.y << " " << b.z << " " << b.w);
    CHECK(glm::length(a - b) < tolerance);
}

} // namespace

TEST_CASE("Portrait hair rebuilds the point tables of the original", "[portrait]") {
    const auto hair = load_hair(package(), kSkinTriangles);
    REQUIRE(hair.has_value());
    CHECK(hair->strand_count == 197'162);
    CHECK(hair->segment_count == 464'635);
    CHECK(hair->point_count == 661'797);
    CHECK(hair->first_lash == 196'676);
    CHECK(hair->lash_count == 266);
    CHECK(std::ranges::count_if(hair->fuzz, [](u32 w) { return w != 0; }) == 186'824);
    CHECK(hair->strands.size() == (usize{hair->strand_count} + 19'213) * kStrandWords);
    CHECK(std::bit_cast<f32>(hair->strands[hair->strands.size() - kStrandWords]) == 1.0f);      // weight of age 58
    CHECK(std::bit_cast<f32>(hair->strands[hair->strands.size() - kStrandWords + 5]) == 58.0f); // age
    CHECK(hair->segments[0] == 0);
    CHECK(std::ranges::is_sorted(hair->segments));
    for (u32 i = 0; i < hair->strand_count; i += 97) {
        const u32 first = hair->strands[usize{i} * kStrandWords + 8] & 0x1fffffu;
        const u32 word = hair->point_strand[first];
        CHECK((word & 0xfffffu) == i);
        CHECK(((word >> 20) & 63u) == 0);
        CHECK((word >> 26) == ((hair->strands[usize{i} * kStrandWords + 7] >> 8) & 255u));
    }
}

TEST_CASE("Portrait hair rejects strands outside the head", "[portrait]") {
    CHECK_FALSE(load_hair(package(), 1000).has_value());
}

TEST_CASE("Portrait hair constants match the original frame", "[portrait]") {
    render::PortraitView view;
    const std::array<f32, 16> pose{9.9460953e-01f, -1.3882022e-04f, 1.0369129e-01f, 0.0f, 7.8868140e-03f, 9.9720359e-01f, -7.4315481e-02f, 0.0f,
                                   -1.0339101e-01f, 7.4732684e-02f, 9.9182928e-01f, 0.0f, -4.5926886e-04f, 5.8185024e-04f, 3.3179733e-03f, 1.0f};
    std::memcpy(&view.head_pose, pose.data(), sizeof(pose));
    SceneConstants scene{};
    update_scene_constants(scene, view, {.frame = 5}, 1920, 1080);
    scene.view_projection = unjittered_view_projection(view, 1920, 1080);
    const HairFrame k = hair_frame_constants(scene, {.strand_count = 7}, view.head_pose);
    check_near(k[0], {-0.004f, -0.018f, 1.53f, 4207.792f}, 0.02f);
    check_near(k[3], {0.0f, 0.0f, -1.0f, 1.39f}, 1e-4f);
    CHECK(std::bit_cast<u32>(k[4].x) == 7);
    CHECK(hair_pixel_mm(k) == Catch::Approx(0.36363751f));
    check_near(k[6], {960.0f, 540.0f, 0.0f, 1.25f}, 1e-3f);
    check_near(k[7], {0.045029804f, 0.045125615f, 0.045700464f, 0.99460953f}, 1e-4f);
    check_near(k[9], {-0.0073015667f, -0.0085184947f, -0.010841720f, 0.10369129f}, 1e-4f);
    check_near(k[14], {0.0f, 0.0f, 0.0f, 0.074732684f}, 1e-6f);
    check_near(k[16], {-0.66045326f, 0.87659788f, 0.73391938f, 0.14275220f}, 1e-4f);
    check_near(k[17], {2.9688857f, 3.0854285f, 3.2826991f, 1.7432600f}, 2e-3f);
    check_near(k[19], {0.39414388f, 0.40961584f, 0.43580517f, 2.8923945f}, 1e-3f);
    check_near(k[21], {0.44983453f, 0.45883155f, 0.47370607f, 1.8713863f}, 1e-3f);
    check_near(k[22], {-4.5926886e-04f, 5.8185024e-04f, 3.3179733e-03f, 0.0f}, 1e-6f);
}
