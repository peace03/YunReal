// Phase I-1: pack:autorig output (`*.source.json`) through the Character Conditioner and ozz playback.
// Hidden: YR_I1_SOURCES=<a.source.json;...> and YR_I1_SHOTS=<dir> (docs/experiments/phase_i1/LOG.md).

#include "garment_shots.hpp"

#include "yunreal/animation/character_animator.hpp"
#include "yunreal/animation/character_conditioner.hpp"
#include "yunreal/animation/gltf_rig.hpp"
#include "yunreal/animation/ozz_pose.hpp"

#include <catch2/catch_test_macros.hpp>

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <sstream>

using namespace yr;
using namespace yr::animation;

TEST_CASE("Autorig: the skinned GLB of a non-humanoid loads as a rig", "[.][i1-autorig-glb]") {
    const char* path = std::getenv("YR_I1_GLB");
    if (!path) SKIP("YR_I1_GLB not set");
    auto rig = load_gltf_rig(path);
    if (!rig) std::printf("I1METRIC autorig_glb error=%s\n", rig.error().message.c_str());
    REQUIRE(rig.has_value());
    REQUIRE_FALSE(rig->meshes.empty());
    std::vector<Mat4> identity(rig->skin.joints.size(), Mat4(1.0f));
    std::vector<Vec3> skinned;
    REQUIRE(skin_vertices_lbs(identity, rig->meshes.front(), skinned));
    std::printf("I1METRIC autorig_glb joints=%zu vertices=%zu\n", identity.size(), skinned.size());
}

TEST_CASE("Autorig: conditioned UniRig characters walk on ozz", "[.][i1-autorig]") {
    const char* list = std::getenv("YR_I1_SOURCES");
    const char* out = std::getenv("YR_I1_SHOTS");
    if (!list || !out) SKIP("YR_I1_SOURCES / YR_I1_SHOTS not set");
    std::stringstream ss(list);
    for (std::string path; std::getline(ss, path, ';');) {
        if (path.empty()) continue;
        std::string name = std::filesystem::path(path).filename().string();
        name = name.substr(0, name.find('.'));
        const std::filesystem::path dir = std::filesystem::path(out) / (name + "_cond");
        std::filesystem::create_directories(dir);
        auto rep = condition_character({.source_path = path, .output_dir = dir.string(), .name = name});
        if (!rep) std::printf("I1METRIC autorig=%s condition_error=%s\n", name.c_str(), rep.error().message.c_str());
        REQUIRE(rep.has_value());
        std::printf("I1METRIC autorig=%s condition=%s\n", name.c_str(), to_json(*rep).c_str());

        auto a = load_character_asset(dir / (name + ".character.json"));
        REQUIRE(a.has_value());
        const CharacterRig& rig = (*a)->crig;
        auto data = OzzCharacterAnimations::create(rig, (*a)->rig.clips, {});
        REQUIRE(data.has_value());
        OzzPoseEvaluator ozz(*data);
        const ClipDesc& walk = (*a)->rig.clips[static_cast<usize>((*a)->clip_walk)];
        const usize n = rig.joint_count();
        std::vector<JointPose> scalar_local(n), ozz_local(n);
        std::vector<Mat4> scalar_model(n), ozz_model(n), palette(n);
        const u32 frames = static_cast<u32>(walk.duration_sec * 30.0f) + 1u;
        f32 worst = 0.0f;
        for (u32 f = 0; f < frames; ++f) {
            const f32 t = static_cast<f32>(f) / 30.0f;
            rig.sample(walk, t, scalar_local);
            rig.local_to_model(scalar_local, scalar_model);
            const OzzLayer layer{(*a)->clip_walk, t, 1.0f, nullptr};
            REQUIRE(ozz.evaluate({&layer, 1}, ozz_local, ozz_model));
            for (usize j = 0; j < n; ++j) {
                worst = std::max(worst, glm::length(Vec3(scalar_model[j][3]) - Vec3(ozz_model[j][3])));
            }
            if (f % ((frames - 1) / 4) != 0 || f == frames - 1) continue;
            rig.apply_twist(ozz_model);
            rig.palette(ozz_model, palette);
            std::vector<Vec3> skinned;
            REQUIRE(skin_vertices_lbs(palette, (*a)->rig.meshes.front(), skinned));
            const Vec3 hips(ozz_model[rig.pelvis()][3]); // the walk carries root motion: follow it
            const Vec3 at(hips.x, 0.95f, hips.z);
            e2shots::Image img(480, 800, at + Vec3(2.6f, 0.25f, 2.2f), at);
            img.mesh(skinned, (*a)->rig.meshes.front().indices, Vec3(0.62f, 0.64f, 0.68f), Mat4(1.0f));
            REQUIRE(img.write(std::string(out) + "/i1_autorig_" + name + "_f" + std::to_string(f) + "_side.ppm"));
        }
        std::printf("I1METRIC autorig=%s joints=%zu walk_frames=%u ozz_vs_scalar_max_m=%.7f\n", name.c_str(), n, frames,
                    static_cast<double>(worst));
        CHECK(worst < 2e-3f);
    }
}
