// Item 204 (Phase D1-b): shared motion scenes of the soft tissue tests and benches (android +
// animator / elbow flex / root shake). Header-only test support.
#pragma once

#include "yunreal/animation/character_animator.hpp"
#include "yunreal/animation/soft_tissue.hpp"

#include <catch2/catch_test_macros.hpp>
#include <glm/gtc/matrix_transform.hpp>

#include <cmath>
#include <memory>
#include <string>
#include <vector>

namespace soft_test {

using namespace yr;
using namespace yr::animation;

inline std::shared_ptr<const CharacterAsset> android() {
    static std::shared_ptr<const CharacterAsset> a = [] {
        auto r = load_character_asset(std::string(YR_SAMPLES_DIR) + "/skyline42/characters/skyline_android.character.json");
        REQUIRE(r.has_value());
        return *r;
    }();
    return a;
}

inline const std::vector<SoftTissueMesh>& android_regions() {
    static std::vector<SoftTissueMesh> regions = [] {
        auto a = android();
        auto descs = default_soft_tissue_regions(a->crig);
        REQUIRE(descs.has_value());
        std::vector<SoftTissueMesh> out;
        for (const auto& d : *descs) {
            auto m = build_soft_tissue(a->crig, a->rig.meshes[0], d);
            REQUIRE(m.has_value());
            out.push_back(std::move(*m));
        }
        return out;
    }();
    return regions;
}

inline Mat4 root_matrix(const Vec3& p, f32 yaw) { return glm::rotate(glm::translate(Mat4(1.0f), p), yaw, Vec3(0, 1, 0)); }

inline GroundProbe flat_probe() {
    return [](const Vec3& from, f32 max_dist) -> std::optional<GroundHit> {
        if (from.y < 0.0f || from.y > max_dist) return std::nullopt;
        return GroundHit{.point = {from.x, 0.0f, from.z}, .normal = {0.0f, 1.0f, 0.0f}};
    };
}

/// Idle clip pose with both elbows flexed by `deg` (the forearm subtree rotates about the elbow,
/// hinge = upper arm x forward), then the twist layer and the palette.
inline void flexed_palette(const CharacterAsset& a, f32 time, f32 deg, std::vector<Mat4>& palette) {
    const CharacterRig& r = a.crig;
    std::vector<JointPose> local(r.joint_count());
    std::vector<Mat4> model(r.joint_count());
    r.sample(a.rig.clips[static_cast<usize>(a.clip_idle)], time, local);
    r.local_to_model(local, model);
    for (const char* side : {"l", "r"}) {
        const i32 up = r.find(std::string("upperarm_") + side), lo = r.find(std::string("lowerarm_") + side);
        const Vec3 shoulder(model[static_cast<usize>(up)][3]), elbow(model[static_cast<usize>(lo)][3]);
        const Vec3 hinge = glm::normalize(glm::cross(elbow - shoulder, Vec3(0.0f, 0.0f, 1.0f)));
        const Mat4 rot = glm::translate(Mat4(1.0f), elbow) * glm::rotate(Mat4(1.0f), glm::radians(deg), hinge) *
                         glm::translate(Mat4(1.0f), -elbow);
        for (u32 j = 0; j < r.joint_count(); ++j) {
            for (i32 p = static_cast<i32>(j); p >= 0; p = r.parents()[static_cast<usize>(p)]) {
                if (p == lo) {
                    model[j] = rot * model[j];
                    break;
                }
            }
        }
    }
    r.apply_twist(model);
    palette.resize(r.joint_count());
    r.palette(model, palette);
}

} // namespace soft_test
