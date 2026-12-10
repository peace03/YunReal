// P2: glTF skin -> ozz skeleton -> GPU linear blend skinning (compute) -> raster, compared with the
// CPU reference skinning of the same palette. Sample: samples/anim/walker.gltf
// (docs/experiments/exp_ff_p2_motion/make_walker.py).

#include "gif_writer.hpp"

#include "yunreal/animation/animation_system.hpp"
#include "yunreal/animation/gltf_rig.hpp"
#include "yunreal/asset/image_io.hpp"
#include "yunreal/render/skinned_mesh_renderer.hpp"
#include "yunreal/rhi/rhi_device.hpp"

#include <catch2/catch_test_macros.hpp>
#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <limits>
#include <string>

using namespace yr;
using namespace yr::animation;

namespace {

std::string walker_path() { return std::string(YR_SAMPLES_DIR) + "/anim/walker.gltf"; }

struct WalkerRig {
    GltfRig rig;
    AnimationSystem sys;
    SkeletonHandle skeleton;
    std::vector<ClipHandle> clips;
};

WalkerRig load_walker() {
    WalkerRig w;
    auto rig = load_gltf_rig(walker_path());
    REQUIRE(rig.has_value());
    w.rig = std::move(*rig);
    w.skeleton = w.sys.build_skeleton_from_gltf(w.rig.skin).value();
    for (const auto& c : w.rig.clips) w.clips.push_back(w.sys.build_clip(w.skeleton, c).value());
    return w;
}

render::SkinnedMeshGpuData gpu_data(const SkinnedMeshData& m) {
    return {.positions = m.positions, .normals = m.normals, .joints = m.joints, .weights = m.weights, .indices = m.indices};
}

Mat4 follow_camera(f32 root_z, u32 w, u32 h) {
    const Vec3 target(0.0f, 0.85f, root_z);
    const Mat4 view = glm::lookAtRH(target + Vec3(2.6f, 0.55f, 1.4f), target, Vec3(0, 1, 0));
    const Mat4 proj = glm::perspectiveRH_ZO(glm::radians(45.0f), static_cast<f32>(w) / static_cast<f32>(h), 0.05f, 60.0f);
    return proj * view;
}

} // namespace

TEST_CASE("P2 glTF rig import: skin hierarchy, inverse binds, clips and skinned mesh", "[animation][skin][p2]") {
    WalkerRig w = load_walker();
    const auto& joints = w.rig.skin.joints;
    REQUIRE(joints.size() == 19u);
    REQUIRE(w.rig.skin.inverse_bind_matrices.size() == 19u);
    CHECK(joints[0].name == "pelvis");
    CHECK(joints[0].parent == -1);
    const i32 shin = find_joint(joints, "shin_l");
    REQUIRE(shin >= 0);
    CHECK(joints[static_cast<usize>(shin)].parent == find_joint(joints, "thigh_l"));
    REQUIRE(w.rig.clips.size() == 2u);
    CHECK(w.rig.clips[0].name == "walk");
    CHECK(std::abs(w.rig.clips[0].duration_sec - 2.0f) < 1e-5f);
    CHECK(w.rig.clips[0].tracks[0].translations.size() == 61u);
    CHECK(w.rig.clips[0].tracks[static_cast<usize>(shin)].rotations.size() == 61u);
    CHECK(w.rig.ignored_channels == 0u);
    REQUIRE(w.rig.meshes.size() == 1u);
    CHECK(w.rig.meshes[0].positions.size() == 1891u);
    CHECK(w.rig.meshes[0].indices.size() == 3140u * 3u);

    // Planted left ankle at t = 0 (generator: x 0.10, height 0.08, z 0.3) through ozz sampling.
    auto pose = w.sys.sample_pose(w.skeleton, w.clips[0], 0.0f);
    REQUIRE(pose.has_value());
    const Vec3 ankle(pose->model[static_cast<usize>(find_joint(joints, "foot_l"))][3]);
    CHECK(glm::length(ankle - Vec3(0.10f, 0.08f, 0.3f)) < 2e-3f);
    // Bind pose palette = identity: model(rest) * inverse_bind.
    std::vector<Vec3> rest_skinned;
    std::vector<Mat4> identity(19, Mat4(1.0f));
    REQUIRE(skin_vertices_lbs(identity, w.rig.meshes[0], rest_skinned).has_value());
    CHECK(rest_skinned[10] == w.rig.meshes[0].positions[10]);
}

TEST_CASE("P2 GPU skinning matches CPU LBS and renders the walk", "[animation][skin][gpu][p2]") {
    auto dev = rhi::create_rhi_device({.headless = true, .enable_validation = true});
    if (!dev) {
        SKIP("Headless Vulkan unavailable: " << dev.error().message);
    }
    auto& device = **dev;
    WalkerRig w = load_walker();
    const SkinnedMeshData& mesh = w.rig.meshes[0];
    constexpr u32 kW = 360;
    constexpr u32 kH = 360;
    render::SkinnedMeshRenderer renderer;
    REQUIRE(renderer.initialize(device, gpu_data(mesh), 19, {.width = kW, .height = kH}).has_value());

    const char* evidence = std::getenv("YR_P2_EVIDENCE_DIR");
    std::vector<asset::ImageRgba8> frames;
    f32 worst = 0.0f;
    f64 skin_ms_total = 0.0;
    constexpr u32 kFrames = 30; // 2 s walk at 15 fps
    for (u32 f = 0; f < kFrames; ++f) {
        const f32 t = 2.0f * static_cast<f32>(f) / static_cast<f32>(kFrames);
        const BlendLayer layer{.clip = w.clips[0], .time_sec = t, .weight = 1.0f};
        auto palette = w.sys.evaluate(w.skeleton, std::span<const BlendLayer>(&layer, 1));
        REQUIRE(palette.has_value());
        const auto start = std::chrono::steady_clock::now();
        REQUIRE(renderer.skin(*palette).has_value());
        skin_ms_total += std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now() - start).count();
        auto gpu = renderer.read_skinned_positions();
        REQUIRE(gpu.has_value());
        std::vector<Vec3> cpu;
        REQUIRE(skin_vertices_lbs(*palette, mesh, cpu).has_value());
        REQUIRE(gpu->size() == cpu.size());
        for (usize i = 0; i < cpu.size(); ++i) worst = (std::max)(worst, glm::length((*gpu)[i] - cpu[i]));
        if (f % 5 == 0 || evidence) {
            const f32 root_z = Vec3((*palette)[0] * Vec4(0.0f, 0.85f, 0.0f, 1.0f)).z;
            auto img = renderer.render(follow_camera(root_z, kW, kH));
            REQUIRE(img.has_value());
            // The character covers part of the frame: some pixels differ from both corners.
            u32 lit = 0;
            for (usize p = 0; p < img->pixels.size(); p += 4) {
                const u8 r = img->pixels[p], g = img->pixels[p + 1], b = img->pixels[p + 2];
                lit += (r > b + 20 && g > b) ? 1u : 0u; // warm skin tone; sky and ground grey have b >= r
            }
            CHECK(lit > (kW * kH) / 100u);
            frames.push_back(std::move(*img));
        }
    }
    INFO("max |gpu - cpu| = " << worst << " m, mean skin+submit " << skin_ms_total / kFrames << " ms");
    CHECK(worst < 1e-4f);
    WARN("P2 GPU skinning: max |gpu - cpu| = " << worst << " m over " << kFrames << " frames x " << mesh.positions.size()
                                               << " vertices, mean skin dispatch+submit " << skin_ms_total / kFrames << " ms");
    if (evidence) {
        const std::string dir(evidence);
        std::filesystem::create_directories(dir);
        REQUIRE(cli::write_gif(dir + "/walker_gpu_skinning.gif", frames, 7).has_value());
        REQUIRE(asset::write_png_rgba8(dir + "/walker_gpu_skinning.png", frames[frames.size() / 3]).has_value());
    }
    renderer.destroy();
    CHECK(device.validation_error_count() == 0u);
}

TEST_CASE("P2 skin weights: NaN, negative and all-zero are rejected, other sums are normalized",
          "[animation][skin][p2]") {
    const f32 nan = std::numeric_limits<f32>::quiet_NaN();
    const f32 inf = std::numeric_limits<f32>::infinity();
    const auto rejects = [](Vec4 w) {
        const std::vector<Vec4> one{Vec4(0.25f), w};
        auto r = render::normalize_skin_weights(one);
        return !r.has_value() && r.error().message.find("vertex 1") != std::string::npos;
    };
    CHECK(rejects({nan, 0.5f, 0.5f, 0.0f}));
    CHECK(rejects({1.0f, inf, 0.0f, 0.0f}));
    CHECK(rejects({1.2f, -0.2f, 0.0f, 0.0f}));
    CHECK(rejects({0.0f, 0.0f, 0.0f, 0.0f}));
    CHECK(rejects({1e-8f, 0.0f, 0.0f, 0.0f}));
    CHECK(rejects({3e38f, 3e38f, 0.0f, 0.0f})); // the sum overflows to Inf

    const std::vector<Vec4> in{{2.0f, 1.0f, 1.0f, 0.0f}, {0.1f, 0.1f, 0.0f, 0.0f}, {1.0f, 0.0f, 0.0f, 0.0f}};
    auto out = render::normalize_skin_weights(in);
    REQUIRE(out.has_value());
    for (const Vec4& w : *out) CHECK(std::abs(w.x + w.y + w.z + w.w - 1.0f) < 1e-6f);
    CHECK(std::abs((*out)[0].x - 0.5f) < 1e-6f);
    CHECK(std::abs((*out)[1].y - 0.5f) < 1e-6f);
    CHECK((*out)[2] == Vec4(1.0f, 0.0f, 0.0f, 0.0f));

    // The renderer applies the same rule before anything reaches the GPU.
    auto dev = rhi::create_rhi_device({.headless = true, .enable_validation = true});
    if (!dev) {
        SKIP("Headless Vulkan unavailable: " << dev.error().message);
    }
    WalkerRig w = load_walker();
    for (const Vec4 bad : {Vec4(nan, 0.0f, 0.0f, 0.0f), Vec4(-1.0f, 2.0f, 0.0f, 0.0f), Vec4(0.0f)}) {
        render::SkinnedMeshGpuData data = gpu_data(w.rig.meshes[0]);
        data.weights[7] = bad;
        render::SkinnedMeshRenderer renderer;
        CHECK_FALSE(renderer.initialize(**dev, data, 19, {.width = 16, .height = 16}).has_value());
    }
    render::SkinnedMeshGpuData scaled = gpu_data(w.rig.meshes[0]);
    for (Vec4& wt : scaled.weights) wt *= 3.0f; // un-normalized but valid: accepted
    render::SkinnedMeshRenderer renderer;
    REQUIRE(renderer.initialize(**dev, scaled, 19, {.width = 16, .height = 16}).has_value());
    // With an identity palette the skinned position equals the rest position only if the GPU got
    // weights summing to 1 (un-normalized x3 weights would triple it).
    const std::vector<Mat4> identity(19, Mat4(1.0f));
    REQUIRE(renderer.skin(identity).has_value());
    auto skinned = renderer.read_skinned_positions();
    REQUIRE(skinned.has_value());
    f32 worst = 0.0f;
    for (usize i = 0; i < skinned->size(); ++i) worst = (std::max)(worst, glm::length((*skinned)[i] - scaled.positions[i]));
    CHECK(worst < 1e-5f);
}
