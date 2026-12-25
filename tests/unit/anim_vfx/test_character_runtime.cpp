// Item 202 (Phase D1-a): the conditioned MPFB2 character (samples/skyline42/characters) driven by
// CharacterAnimator - stride / orientation warping, distance matching, time warping, foot IK on
// slopes (two-bone vs FABRIK), URO cost - and skinned on the GPU by CharacterSkinning against the
// CPU reference. Metric lines start with D1AMETRIC (docs/experiments/phase_d1a/LOG.md).

#include "yunreal/animation/character_animator.hpp"
#include "yunreal/render/character_skinning.hpp"
#include "yunreal/rhi/rhi_device.hpp"

#include <catch2/catch_test_macros.hpp>
#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>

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

Mat4 root_matrix(const Vec3& p, f32 yaw) { return glm::rotate(glm::translate(Mat4(1.0f), p), yaw, Vec3(0, 1, 0)); }

/// Ground plane rising `slope_deg` along +Z through the origin.
GroundProbe slope_probe(f32 slope_deg) {
    const f32 g = std::tan(glm::radians(slope_deg));
    const Vec3 n = glm::normalize(Vec3(0.0f, 1.0f, -g));
    return [g, n](const Vec3& from, f32 max_dist) -> std::optional<GroundHit> {
        const f32 y = g * from.z;
        if (from.y < y || from.y - y > max_dist) return std::nullopt;
        return GroundHit{.point = {from.x, y, from.z}, .normal = n};
    };
}

struct WalkResult {
    f32 slide_max = 0.0f;   ///< worst horizontal drift of a planted foot (m)
    f32 penetration = 0.0f; ///< worst ankle depth below its bind height over the ground (m)
    f32 ik_error = 0.0f;
    f32 pelvis_drop = 0.0f;
    f64 update_us = 0.0;
};

/// Walks straight up a slope at `speed` for 4 s (60 Hz) and measures planted-foot drift inside the
/// walk clip's contact windows (trimmed by 2 frames at each end).
WalkResult walk(f32 speed, f32 slope_deg, FootIkSolver solver, AnimLod lod = {}) {
    auto asset = android();
    CharacterAnimator anim(asset);
    const GroundProbe probe = slope_probe(slope_deg);
    const f32 g = std::tan(glm::radians(slope_deg));
    const auto& contacts = asset->walk->contacts;
    constexpr f32 dt = 1.0f / 60.0f;
    WalkResult out;
    std::array<std::optional<Vec3>, 2> planted;
    f64 total_us = 0.0;
    u32 timed = 0;
    for (u32 f = 0; f < 240; ++f) {
        const f32 z = speed * dt * static_cast<f32>(f);
        const Mat4 root = root_matrix({0.0f, g * z, z}, 0.0f);
        const auto t0 = std::chrono::steady_clock::now();
        anim.update(dt, {.speed_mps = speed, .lod = lod, .solver = solver}, root, probe);
        total_us += std::chrono::duration<f64, std::micro>(std::chrono::steady_clock::now() - t0).count();
        ++timed;
        if (f < 60) continue; // past the idle -> walk fade
        const f32 t = anim.stats().clip_time;
        for (u32 i = 0; i < 2; ++i) {
            bool in_contact = false;
            for (const auto& w : contacts[i]) in_contact |= t >= w[0] + 2.0f * dt && t <= w[1] - 2.0f * dt;
            const Vec3 p = anim.foot_world(i, root);
            if (!in_contact) {
                planted[i].reset();
                continue;
            }
            if (!planted[i]) planted[i] = p;
            const Vec3 d = p - *planted[i];
            out.slide_max = (std::max)(out.slide_max, std::sqrt(d.x * d.x + d.z * d.z));
            const f32 ground = g * p.z + asset->crig.desc().ankle_height_m * std::sqrt(1.0f + g * g);
            out.penetration = (std::max)(out.penetration, ground - p.y);
        }
        out.ik_error = (std::max)(out.ik_error, anim.stats().ik_error_m);
        out.pelvis_drop = (std::min)(out.pelvis_drop, anim.stats().pelvis_drop_m);
    }
    out.update_us = total_us / timed;
    return out;
}

} // namespace

TEST_CASE("Character animator: stride warping keeps planted feet still across speeds", "[character][202]") {
    for (const f32 speed : {0.8f, 1.1743f, 1.5f}) {
        const WalkResult r = walk(speed, 0.0f, FootIkSolver::TwoBone);
        std::printf("D1AMETRIC walk_flat speed=%.2f slide_max_m=%.4f ik_err_m=%.4f update_us=%.1f\n", speed,
                    r.slide_max, r.ik_error, r.update_us);
        CHECK(r.slide_max < 0.02f);
        CHECK(r.ik_error < 0.005f);
    }
    // Without warping (far URO level) the clip plays at rate 1: off-speed walks slide.
    const WalkResult off = walk(1.5f, 0.0f, FootIkSolver::TwoBone, {.interval = 4, .foot_ik = false, .twist = false, .warping = false});
    std::printf("D1AMETRIC walk_flat_nowarp speed=1.50 slide_max_m=%.4f\n", off.slide_max);
    CHECK(off.slide_max > 0.05f);
}

TEST_CASE("Character animator: foot IK on 10 and 20 degree slopes, two-bone vs FABRIK", "[character][202]") {
    for (const f32 slope : {10.0f, 20.0f}) {
        for (const FootIkSolver solver : {FootIkSolver::TwoBone, FootIkSolver::Fabrik}) {
            const WalkResult r = walk(1.1743f, slope, solver);
            std::printf("D1AMETRIC walk_slope deg=%.0f solver=%s slide_max_m=%.4f penetration_m=%.4f ik_err_m=%.4f "
                        "pelvis_drop_m=%.3f update_us=%.1f\n",
                        slope, solver == FootIkSolver::TwoBone ? "two_bone" : "fabrik", r.slide_max, r.penetration,
                        r.ik_error, r.pelvis_drop, r.update_us);
            CHECK(r.slide_max < 0.03f);
            CHECK(r.penetration < 0.02f);
            CHECK(r.pelvis_drop < -0.01f);
            if (solver == FootIkSolver::TwoBone) CHECK(r.ik_error < 0.01f);
        }
    }
    // Without foot IK the downhill foot floats / the uphill foot sinks into a 10 degree slope.
    const WalkResult raw = walk(1.1743f, 10.0f, FootIkSolver::TwoBone, {.interval = 2, .foot_ik = false});
    std::printf("D1AMETRIC walk_slope_noik deg=10 penetration_m=%.4f\n", raw.penetration);
    CHECK(raw.penetration > 0.03f);
}

TEST_CASE("Character animator: orientation warping, distance matching and time warping", "[character][202]") {
    auto asset = android();
    const GroundProbe flat = slope_probe(0.0f);
    constexpr f32 dt = 1.0f / 60.0f;
    {
        // Travel turns 45 degrees right away; the body keeps facing forward: pelvis leans, clamped.
        CharacterAnimator anim(asset);
        for (u32 f = 0; f < 30; ++f) {
            anim.update(dt, {.speed_mps = 1.17f, .travel_yaw = glm::radians(45.0f), .facing_yaw = 0.0f},
                        root_matrix(Vec3(0.0f), 0.0f), flat);
        }
        CHECK(std::abs(anim.stats().lean_yaw - glm::radians(45.0f)) < 1e-3f);
        anim.update(dt, {.speed_mps = 1.17f, .travel_yaw = glm::radians(120.0f)}, root_matrix(Vec3(0.0f), 0.0f), flat);
        CHECK(std::abs(anim.stats().lean_yaw) <= glm::radians(60.0f) + 1e-4f);
    }
    {
        // Stop: the remaining distance picks the clip time (distance matching), ending planted.
        CharacterAnimator anim(asset);
        for (u32 f = 0; f < 60; ++f) anim.update(dt, {.speed_mps = 1.17f}, root_matrix(Vec3(0.0f), 0.0f), flat);
        const f32 total = asset->stop->distance_m.back();
        f32 remaining = total;
        f32 last_t = -1.0f;
        bool monotone = true;
        while (remaining > 0.0f) {
            remaining = (std::max)(0.0f, remaining - 0.4f * dt);
            anim.update(dt, {.stopping = true, .stop_remaining_m = remaining}, root_matrix(Vec3(0.0f), 0.0f), flat);
            monotone &= anim.stats().clip_time >= last_t;
            last_t = anim.stats().clip_time;
        }
        CHECK(anim.stats().state == LocoState::Stop);
        CHECK(monotone);
        CHECK(std::abs(last_t - asset->rig.clips[static_cast<usize>(asset->clip_stop)].duration_sec) < 0.05f);
    }
    {
        // Reach: the contact event lands on the gameplay moment (1.2 s away instead of the clip's 0.8 s).
        CharacterAnimator anim(asset);
        f32 game_t = 0.0f;
        f32 contact_at = -1.0f;
        while (game_t < 2.0f) {
            anim.update(dt, {.reach = true, .time_to_contact = (std::max)(0.0f, 1.2f - game_t)}, root_matrix(Vec3(0.0f), 0.0f), flat);
            game_t += dt;
            if (contact_at < 0.0f && anim.stats().clip_time >= asset->reach_contact_sec - 1e-4f) contact_at = game_t;
        }
        std::printf("D1AMETRIC reach_time_warp target_s=1.200 contact_s=%.3f\n", contact_at);
        CHECK(std::abs(contact_at - 1.2f) <= 2.0f * dt);
    }
}

TEST_CASE("Character animator: URO levels and update cost", "[character][202]") {
    struct Level {
        const char* name;
        AnimLod lod;
    };
    for (const Level& l : {Level{"full", select_anim_lod(400.0f)}, Level{"half", select_anim_lod(150.0f)},
                           Level{"quarter", select_anim_lod(50.0f)}}) {
        const WalkResult r = walk(1.3f, 10.0f, FootIkSolver::TwoBone, l.lod);
        // Per-frame cost amortised over the URO interval.
        std::printf("D1AMETRIC uro level=%s interval=%u update_us=%.1f per_frame_us=%.1f\n", l.name, l.lod.interval,
                    r.update_us, r.update_us / l.lod.interval);
    }
    CHECK(select_anim_lod(400.0f).interval == 1);
    CHECK(select_anim_lod(50.0f).interval == 4);
}

TEST_CASE("Character skinning: GPU LBS of the android matches the CPU reference", "[character][202][gpu]") {
    auto dev = rhi::create_rhi_device({.headless = true, .enable_validation = true});
    if (!dev) SKIP("Headless Vulkan unavailable: " << dev.error().message);
    auto& device = **dev;
    auto asset = android();
    const SkinnedMeshData& mesh = asset->rig.meshes[0];
    render::CharacterSkinning skin;
    REQUIRE(skin.initialize(device).has_value());
    auto mesh_id = skin.add_mesh({.positions = mesh.positions, .normals = mesh.normals, .joints = mesh.joints,
                                  .weights = mesh.weights, .indices = mesh.indices},
                                 asset->crig.joint_count());
    REQUIRE(mesh_id.has_value());
    auto inst = skin.add_instance(*mesh_id);
    REQUIRE(inst.has_value());
    CharacterAnimator anim(asset);
    const GroundProbe flat = slope_probe(0.0f);
    std::vector<Vec3> first_frame;
    f32 worst = 0.0f;
    for (u32 f = 0; f < 3; ++f) {
        anim.update(0.1f, {.speed_mps = 1.2f}, Mat4(1.0f), flat);
        REQUIRE(skin.set_palette(*inst, anim.palette()).has_value());
        CHECK(skin.view(*inst).prev_positions.is_valid() == (f > 0)); // no history on the first skin
        auto cmd = device.create_command_list();
        REQUIRE(cmd.has_value());
        (*cmd)->begin();
        REQUIRE(skin.record(**cmd).has_value());
        (*cmd)->end();
        REQUIRE(device.submit(**cmd).has_value());
        auto gpu = skin.read_positions(*inst);
        REQUIRE(gpu.has_value());
        std::vector<Vec3> cpu;
        REQUIRE(skin_vertices_lbs(anim.palette(), mesh, cpu).has_value());
        for (usize i = 0; i < cpu.size(); ++i) worst = (std::max)(worst, glm::length((*gpu)[i] - cpu[i]));
        if (f == 0) first_frame = *gpu;
    }
    std::printf("D1AMETRIC gpu_skin vertices=%zu joints=%u max_err_m=%.2e\n", mesh.positions.size(),
                asset->crig.joint_count(), worst);
    CHECK(worst < 1e-4f);
    CHECK(skin.stats().dispatches_last_record == 1u);
    CHECK(device.validation_error_count() == 0u);
    skin.remove_instance(*inst);
    skin.destroy();
}

TEST_CASE("Character skinning: CPU-deformed vertices replace the rest mesh for one frame (I-1b)", "[character][i1b][gpu]") {
    auto dev = rhi::create_rhi_device({.headless = true, .enable_validation = true});
    if (!dev) SKIP("Headless Vulkan unavailable: " << dev.error().message);
    auto& device = **dev;
    render::CharacterSkinning skin;
    REQUIRE(skin.initialize(device).has_value());
    const std::vector<Vec3> rest{{0, 0, 0}, {1, 0, 0}, {0, 1, 0}}, normals(3, Vec3(0, 0, 1));
    const std::vector<Vec4> tangents(3, Vec4(1, 0, 0, 1));
    auto mesh = skin.add_mesh({.positions = rest, .normals = normals, .joints = std::vector<std::array<u32, 4>>(3),
                               .weights = std::vector<Vec4>(3, Vec4(1, 0, 0, 0)), .indices = {0, 1, 2}},
                              1u);
    REQUIRE(mesh.has_value());
    auto inst = skin.add_instance(*mesh);
    REQUIRE(inst.has_value());
    CHECK_FALSE(skin.set_deformed_vertices(*inst, std::span(rest).first(2), normals, tangents));
    std::vector<Vec3> bad = rest;
    bad[1].x = NAN;
    CHECK_FALSE(skin.set_deformed_vertices(*inst, bad, normals, tangents));
    const auto record = [&] {
        auto cmd = device.create_command_list();
        REQUIRE(cmd.has_value());
        (*cmd)->begin();
        REQUIRE(skin.record(**cmd).has_value());
        (*cmd)->end();
        REQUIRE(device.submit(**cmd).has_value());
    };
    for (u32 f = 0; f < 3; ++f) {
        std::vector<Vec3> x = rest;
        for (Vec3& p : x) p += Vec3(0.25f, static_cast<f32>(f), -2.0f);
        REQUIRE(skin.set_deformed_vertices(*inst, x, normals, tangents).has_value());
        CHECK(skin.view(*inst).prev_positions.is_valid() == (f > 0));
        record();
        auto gpu = skin.read_positions(*inst);
        REQUIRE(gpu.has_value());
        for (usize i = 0; i < 3; ++i) CHECK(glm::length((*gpu)[i] - x[i]) < 1e-6f);
    }
    // The next palette frame reads the mesh's own rest vertices again.
    const Mat4 identity(1.0f);
    REQUIRE(skin.set_palette(*inst, std::span(&identity, 1)).has_value());
    record();
    auto gpu = skin.read_positions(*inst);
    REQUIRE(gpu.has_value());
    CHECK(glm::length((*gpu)[1] - rest[1]) < 1e-6f);
    CHECK(device.validation_error_count() == 0u);
    skin.destroy();
}
