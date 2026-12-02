#include "pbr_test_helpers.hpp"

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <cmath>
#include <memory>
#include <string>
#include <vector>

using namespace yr::pbr_test;

namespace {

struct Batch {
    yr::render::PbrMaterialData material;
    std::vector<yr::Vec3> positions;
    yr::f32 scale = 0.3f;
};

[[nodiscard]] yr::Mat4 placement(const yr::Vec3& p, yr::f32 scale, yr::u32 frame) {
    // Each frame slides every instance along +x so prev_model differs per frame (motion vectors).
    return glm::translate(yr::Mat4(1.0f), p + yr::Vec3(0.05f * static_cast<yr::f32>(frame), 0.0f, 0.0f)) *
           glm::scale(yr::Mat4(1.0f), yr::Vec3(scale));
}

} // namespace

TEST_CASE("PbrPipeline GPU instancing matches per-instance draws in G-Buffer, motion and CSM shadows",
          "[pbr][instancing][csm][alpha][vulkan]") {
    auto dev_ret = yr::rhi::create_rhi_device({
        .backend = yr::rhi::BackendKind::Vulkan,
        .headless = true,
        .enable_validation = true,
        .enable_gpu_timestamps = true,
    });
    REQUIRE(dev_ret.has_value());
    auto& device = **dev_ret;

    constexpr yr::u32 kWidth = 96;
    constexpr yr::u32 kHeight = 96;
    constexpr yr::u32 kFrames = 4;
    yr::render::PbrPipeline pbr;
    REQUIRE(pbr.initialize(device, {.shadow_map_resolution = 512,
                                    .ibl_env_size = 32,
                                    .enable_gtao = false,
                                    .enable_csm = true})
                .has_value());
    const auto cube_asset = yr::asset::create_procedural_cube(1.0f);
    UploadedMesh cube = upload_mesh(device, cube_asset);

    auto make_alpha_tex = [&](yr::u8 alpha) {
        auto tex = device.create_texture({.format = yr::rhi::Format::RGBA8_UNORM,
                                          .debug_name = "instancing_mask_albedo"});
        REQUIRE(tex.has_value());
        const std::array<yr::u8, 4> texel = {255, 255, 255, alpha};
        REQUIRE(device.upload_texture(*tex, texel).has_value());
        return *tex;
    };
    const yr::rhi::TextureHandle kept_tex = make_alpha_tex(200);
    const yr::rhi::TextureHandle cut_tex = make_alpha_tex(40);

    // 8 opaque + 8 alpha-tested (kept) cubes on a 4x4 grid, and 8 floating alpha-tested cubes that
    // the mask removes entirely (from the surface and from the shadow) — 24 instances in total.
    std::vector<Batch> batches(3);
    batches[0].material = {.base_color_factor = {0.9f, 0.3f, 0.2f, 1.0f}};
    batches[1].material = {.base_color_factor = {0.2f, 0.8f, 0.3f, 1.0f},
                           .albedo_tex = kept_tex,
                           .alpha_cutoff = 0.5f};
    batches[2].material = {.base_color_factor = {0.2f, 0.3f, 0.9f, 1.0f},
                           .albedo_tex = cut_tex,
                           .alpha_cutoff = 0.5f};
    for (yr::u32 i = 0; i < 16u; ++i) {
        const yr::Vec3 p(-1.2f + 0.8f * static_cast<yr::f32>(i % 4u), 0.15f,
                         -1.0f + 0.65f * static_cast<yr::f32>(i / 4u));
        batches[i % 2u].positions.push_back(p);
        if (i < 8u) {
            batches[2].positions.push_back(p + yr::Vec3(0.2f, 1.1f, 0.0f));
        }
    }
    const yr::Mat4 ground = glm::translate(yr::Mat4(1.0f), yr::Vec3(0.0f, -0.1f, 0.0f)) *
                            glm::scale(yr::Mat4(1.0f), yr::Vec3(12.0f, 0.2f, 12.0f));
    const yr::render::PbrDrawItem ground_draw{.model_matrix = to_array(ground),
                                              .prev_model_matrix = to_array(ground),
                                              .vertex_buffer = cube.vb,
                                              .index_buffer = cube.ib,
                                              .index_count = cube.index_count,
                                              .material = {.base_color_factor = {0.75f, 0.75f, 0.75f, 1.0f}}};

    // instanced = one PbrDrawItem per batch; otherwise one single-instance draw per placement.
    auto build_draws = [&](yr::u32 frame, bool instanced) {
        std::vector<yr::render::PbrDrawItem> draws{ground_draw};
        for (const Batch& b : batches) {
            yr::render::PbrDrawItem batch_draw{.vertex_buffer = cube.vb,
                                               .index_buffer = cube.ib,
                                               .index_count = cube.index_count,
                                               .material = b.material};
            for (const yr::Vec3& p : b.positions) {
                const auto model = to_array(placement(p, b.scale, frame));
                const auto prev = to_array(placement(p, b.scale, frame == 0u ? 0u : frame - 1u));
                if (instanced) {
                    batch_draw.instances.push_back({.model = model, .prev_model = prev});
                } else {
                    yr::render::PbrDrawItem single = batch_draw;
                    single.model_matrix = model;
                    single.prev_model_matrix = prev;
                    draws.push_back(single);
                }
            }
            if (instanced) {
                draws.push_back(batch_draw);
            }
        }
        return draws;
    };

    const yr::render::PbrCameraData camera = make_test_camera(kWidth, kHeight);
    yr::render::PbrLightData lights{};
    lights.sun.intensity_lux = 120000.0f;
    lights.sun.cast_shadows = true;
    lights.sun_direction = {0.55f, -0.75f, 0.2f};

    auto record_frame = [&](yr::rhi::IRhiCommandList& list, const GbufferTargetBundle& bundle,
                            const std::vector<yr::render::PbrDrawItem>& draws) {
        yr::render::CsmCascadeData csm{};
        REQUIRE(pbr.render_shadow_cascades(device, list, camera, lights, draws, csm).has_value());
        REQUIRE(pbr.render_gbuffer(device, list, camera, draws, bundle.targets).has_value());
        REQUIRE(pbr.render_deferred_lighting(device, list, camera, lights, bundle.targets, {}, csm,
                                             bundle.hdr_lit)
                    .has_value());
    };

    // 1. Instanced frames back to back without waiting: frame N+1 records and uploads its
    //    instance buffer while frame N may still run on the GPU (two frames in flight).
    std::vector<GbufferTargetBundle> instanced(kFrames);
    std::vector<std::unique_ptr<yr::rhi::IRhiCommandList>> lists;
    for (yr::u32 f = 0; f < kFrames; ++f) {
        instanced[f] = GbufferTargetBundle::create(device, kWidth, kHeight);
        auto c = device.create_command_list();
        REQUIRE(c.has_value());
        lists.push_back(std::move(*c));
        auto& list = *lists.back();
        list.begin();
        const auto draws = build_draws(f, true);
        REQUIRE(draws.size() == 4u);
        record_frame(list, instanced[f], draws);
        list.end();
        REQUIRE(device.submit_async(list).has_value());
    }
    device.wait_idle();

    // The G-Buffer pass issues one draw per batch: ground + 3 batches instead of 1 + 24.
    yr::u64 gbuffer_draw_calls = 0;
    for (const auto& t : device.last_pass_timings()) {
        if (t.pass_name == "pbr_gbuffer") {
            gbuffer_draw_calls = t.draw_calls;
        }
    }
    CHECK(gbuffer_draw_calls == 4u);

    // 2. Reference: same frames as one draw per instance, compared byte for byte.
    GbufferTargetBundle reference = GbufferTargetBundle::create(device, kWidth, kHeight);
    for (yr::u32 f = 0; f < kFrames; ++f) {
        INFO("frame " << f);
        auto c = device.create_command_list();
        REQUIRE(c.has_value());
        auto& list = **c;
        list.begin();
        const auto draws = build_draws(f, false);
        REQUIRE(draws.size() == 25u);
        record_frame(list, reference, draws);
        list.end();
        REQUIRE(device.submit(list).has_value());

        auto ref_albedo = device.readback_texture(reference.targets.albedo);
        auto ref_velocity = device.readback_texture(reference.targets.velocity);
        auto ref_lit = device.readback_texture(reference.hdr_lit);
        auto inst_albedo = device.readback_texture(instanced[f].targets.albedo);
        auto inst_velocity = device.readback_texture(instanced[f].targets.velocity);
        auto inst_lit = device.readback_texture(instanced[f].hdr_lit);
        REQUIRE((ref_albedo && ref_velocity && ref_lit && inst_albedo && inst_velocity && inst_lit));
        CHECK((*inst_albedo == *ref_albedo)); // extra parens: no byte dump on failure
        CHECK((*inst_velocity == *ref_velocity));
        CHECK((*inst_lit == *ref_lit));

        // Every kept instance reaches the screen (opaque red, masked green); the cut batch never.
        yr::u32 red = 0, green = 0, blue = 0, moving = 0;
        for (yr::u32 y = 0; y < kHeight; ++y) {
            for (yr::u32 x = 0; x < kWidth; ++x) {
                const auto c8 = read_rgba8(*inst_albedo, kWidth, x, y);
                red += (c8[0] > 200 && c8[1] < 120) ? 1u : 0u;
                green += (c8[1] > 180 && c8[0] < 90) ? 1u : 0u;
                blue += (c8[2] > 200 && c8[0] < 90) ? 1u : 0u;
                const auto v = read_rg16f(*inst_velocity, kWidth, x, y);
                moving += (std::abs(v[0]) > 1e-4f) ? 1u : 0u;
            }
        }
        CHECK(red > 40u);
        CHECK(green > 40u);
        CHECK(blue == 0u);
        CHECK((f == 0u ? moving == 0u : moving > 40u));
    }
    CHECK(device.validation_error_count() == 0u);

    device.wait_idle();
    reference.destroy(device);
    for (auto& b : instanced) {
        b.destroy(device);
    }
    device.destroy_texture(cut_tex);
    device.destroy_texture(kept_tex);
    cube.destroy(device);
    pbr.destroy(device);
}
