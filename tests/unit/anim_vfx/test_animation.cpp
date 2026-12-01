#include "yunreal/animation/animation_system.hpp"

#include <catch2/catch_test_macros.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>

#include <cmath>
#include <limits>
#include <span>

using namespace yr;
using namespace yr::animation;

namespace {

constexpr f32 kEps = 1e-3f;

bool near_mat(const Mat4& a, const Mat4& b) {
    for (int c = 0; c < 4; ++c) {
        for (int r = 0; r < 4; ++r) {
            if (std::abs(a[c][r] - b[c][r]) > kEps) return false;
        }
    }
    return true;
}

Mat4 translate(f32 y) { return glm::translate(Mat4(1.0f), Vec3(0.0f, y, 0.0f)); }
Mat4 rot_z(f32 deg) { return glm::rotate(Mat4(1.0f), glm::radians(deg), Vec3(0.0f, 0.0f, 1.0f)); }

SkeletonDesc arm_skeleton() {
    SkeletonDesc d;
    d.joints = {
        {.name = "root", .parent = -1},
        {.name = "upper_arm", .parent = 0, .translation = {0, 1, 0}},
        {.name = "forearm", .parent = 1, .translation = {0, 1, 0}},
    };
    d.inverse_bind = {Mat4(1.0f), translate(-1.0f), translate(-2.0f)};
    return d;
}

struct ArmRig {
    AnimationSystem sys;
    SkeletonHandle skeleton;
    ClipHandle clip_a;
    ClipHandle clip_b;
};

ArmRig make_rig() {
    ArmRig rig;
    rig.skeleton = rig.sys.build_skeleton(arm_skeleton()).value();
    rig.clip_a = rig.sys.build_clip(rig.skeleton, {.name = "A", .duration_sec = 1.0f}).value();
    ClipDesc b{.name = "B", .duration_sec = 1.0f, .tracks = std::vector<JointTrack>(3)};
    b.tracks[1].rotations = {
        {1.0f, glm::angleAxis(glm::radians(90.0f), Vec3(0, 0, 1))}, // unsorted on purpose
        {0.0f, Quat(1, 0, 0, 0)},
    };
    rig.clip_b = rig.sys.build_clip(rig.skeleton, b).value();
    return rig;
}

} // namespace

TEST_CASE("Animation evaluate matches analytic skinning matrices", "[animation][anim]") {
    auto rig = make_rig();

    SECTION("clip A and clip B at t=0 are the bind pose") {
        for (const auto clip : {rig.clip_a, rig.clip_b}) {
            const BlendLayer layer{.clip = clip, .time_sec = 0.0f};
            auto pal = rig.sys.evaluate(rig.skeleton, std::span(&layer, 1));
            REQUIRE(pal.has_value());
            REQUIRE(pal->size() == 3);
            for (const auto& m : *pal) CHECK(near_mat(m, Mat4(1.0f)));
        }
    }

    SECTION("clip B at t=1 rotates upper_arm and forearm by 90 degrees about Z") {
        const BlendLayer layer{.clip = rig.clip_b, .time_sec = 1.0f};
        auto pal = rig.sys.evaluate(rig.skeleton, std::span(&layer, 1));
        REQUIRE(pal.has_value());
        CHECK(near_mat((*pal)[0], Mat4(1.0f)));
        CHECK(near_mat((*pal)[1], translate(1) * rot_z(90) * translate(-1)));
        CHECK(near_mat((*pal)[2], translate(1) * rot_z(90) * translate(1) * translate(-2)));
        // forearm tip (0,2,0) in bind pose maps to (-1,1,0) after rotating about the elbow pivot (0,1,0).
        const Vec4 tip = (*pal)[2] * Vec4(0, 2, 0, 1);
        CHECK(std::abs(tip.x + 1.0f) < kEps);
        CHECK(std::abs(tip.y - 1.0f) < kEps);
    }

    SECTION("50/50 two-layer blend yields a 45 degree rotation") {
        const std::array layers{BlendLayer{.clip = rig.clip_a, .time_sec = 0.0f, .weight = 0.5f},
                                BlendLayer{.clip = rig.clip_b, .time_sec = 1.0f, .weight = 0.5f}};
        auto pal = rig.sys.evaluate(rig.skeleton, layers);
        REQUIRE(pal.has_value());
        CHECK(near_mat((*pal)[1], translate(1) * rot_z(45) * translate(-1)));
        CHECK(near_mat((*pal)[2], translate(1) * rot_z(45) * translate(1) * translate(-2)));
    }

    SECTION("no active layer falls back to the bind pose") {
        auto pal = rig.sys.evaluate(rig.skeleton, {});
        REQUIRE(pal.has_value());
        for (const auto& m : *pal) CHECK(near_mat(m, Mat4(1.0f)));
    }
}

TEST_CASE("Animation glTF skeleton and validation", "[animation][anim]") {
    AnimationSystem sys;

    SECTION("non-identity inverse bind cancels the bind pose") {
        GltfSkinDesc skin;
        skin.joints = {
            {.name = "hips", .parent = -1, .translation = {1, 2, 3}},
            {.name = "spine", .parent = 0, .rotation = glm::angleAxis(0.5f, Vec3(0, 1, 0)), .scale = {2, 2, 2}},
        };
        const Mat4 hips = glm::translate(Mat4(1.0f), Vec3(1, 2, 3));
        const Mat4 spine = hips * glm::mat4_cast(skin.joints[1].rotation) *
                           glm::scale(Mat4(1.0f), Vec3(2.0f));
        skin.inverse_bind_matrices = {glm::inverse(hips), glm::inverse(spine)};
        auto sk = sys.build_skeleton_from_gltf(skin);
        REQUIRE(sk.has_value());
        auto clip = sys.build_clip(*sk, {.name = "idle", .duration_sec = 2.0f});
        REQUIRE(clip.has_value());
        const BlendLayer layer{.clip = *clip, .time_sec = 0.7f};
        auto pal = sys.evaluate(*sk, std::span(&layer, 1));
        REQUIRE(pal.has_value());
        for (const auto& m : *pal) CHECK(near_mat(m, Mat4(1.0f)));
    }

    SECTION("invalid parent index, self parent and cycles are rejected") {
        for (const auto& parents : {std::vector<i32>{-1, 5}, std::vector<i32>{-1, 1}, std::vector<i32>{1, 0},
                                    std::vector<i32>{-2, 0}}) {
            SkeletonDesc d;
            for (usize i = 0; i < parents.size(); ++i) d.joints.push_back({.name = "j", .parent = parents[i]});
            auto r = sys.build_skeleton(d);
            REQUIRE_FALSE(r.has_value());
            CHECK(r.error().code == ErrorCode::InvalidArgument);
        }
        SkeletonDesc bad_ibm;
        bad_ibm.joints = {{.name = "r", .parent = -1}};
        bad_ibm.inverse_bind = {Mat4(1.0f), Mat4(1.0f)};
        CHECK_FALSE(sys.build_skeleton(bad_ibm).has_value());
        CHECK_FALSE(sys.build_skeleton({}).has_value());
    }
}

TEST_CASE("Animation sync_from_ecs advances, loops and pauses", "[animation][anim]") {
    AnimationSystem sys;
    auto sk = sys.build_skeleton(arm_skeleton()).value();
    REQUIRE(sys.build_clip(sk, {.name = "walk", .duration_sec = 2.0f}).has_value());

    ecs::World world;
    auto looping = world.raw().entity().set<ecs::AnimationPlayer>({.clip = "walk", .speed = 2.0f, .time_sec = 1.5f});
    auto once = world.raw().entity().set<ecs::AnimationPlayer>(
        {.clip = "walk", .speed = 1.0f, .time_sec = 1.5f, .looping = false});
    auto paused = world.raw().entity().set<ecs::AnimationPlayer>(
        {.clip = "walk", .time_sec = 0.25f, .playing = false});

    REQUIRE(sys.sync_from_ecs(world, 0.5f).has_value());
    CHECK(std::abs(looping.get<ecs::AnimationPlayer>().time_sec - 0.5f) < kEps); // 1.5 + 1.0 wraps at 2.0
    CHECK(std::abs(once.get<ecs::AnimationPlayer>().time_sec - 2.0f) < kEps);    // clamped at the end
    CHECK(std::abs(paused.get<ecs::AnimationPlayer>().time_sec - 0.25f) < kEps);

    auto neg = sys.sync_from_ecs(world, -0.1f);
    REQUIRE_FALSE(neg.has_value());
    CHECK(neg.error().code == ErrorCode::InvalidArgument);
}

TEST_CASE("Animation rejects NaN keyframes and foreign-skeleton clips", "[animation][anim][validation]") {
    auto rig = make_rig();
    const f32 nan = std::numeric_limits<f32>::quiet_NaN();
    const f32 inf = std::numeric_limits<f32>::infinity();

    ClipDesc bad{.name = "bad", .duration_sec = 1.0f, .tracks = std::vector<JointTrack>(3)};
    bad.tracks[1].translations = {{nan, Vec3(0.0f)}, {0.5f, Vec3(1.0f)}};
    CHECK_FALSE(rig.sys.build_clip(rig.skeleton, bad).has_value());
    bad.tracks[1].translations = {{inf, Vec3(0.0f)}};
    CHECK_FALSE(rig.sys.build_clip(rig.skeleton, bad).has_value());
    bad.tracks[1].translations.clear();
    bad.tracks[1].rotations = {{0.0f, Quat(0, 0, 0, 0)}};
    CHECK_FALSE(rig.sys.build_clip(rig.skeleton, bad).has_value());

    // 다른 스켈레톤의 클립은 가중치 0이어도 InvalidArgument
    auto other = rig.sys.build_skeleton(arm_skeleton()).value();
    BlendLayer foreign{.clip = rig.clip_a, .time_sec = 0.0f, .weight = 1.0f};
    auto r = rig.sys.evaluate(other, std::span<const BlendLayer>(&foreign, 1));
    REQUIRE_FALSE(r.has_value());
    CHECK(r.error().code == ErrorCode::InvalidArgument);
    foreign.weight = 0.0f;
    CHECK_FALSE(rig.sys.evaluate(other, std::span<const BlendLayer>(&foreign, 1)).has_value());

    BlendLayer nan_layer{.clip = rig.clip_a, .time_sec = nan, .weight = 1.0f};
    CHECK_FALSE(rig.sys.evaluate(rig.skeleton, std::span<const BlendLayer>(&nan_layer, 1)).has_value());
}
