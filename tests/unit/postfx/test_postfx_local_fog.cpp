// Local fog volumes (ecs::LocalFogVolume -> PostFxSettings::local_fog -> froxel inject).
#include <catch2/catch_test_macros.hpp>

#include "yunreal/ecs/scene_codec.hpp"
#include "yunreal/ecs/world.hpp"
#include "yunreal/render/postfx_passes.hpp"
#include "yunreal/rhi/rhi_device.hpp"

#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/packing.hpp>
#include <glm/gtc/type_ptr.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <span>
#include <string>
#include <vector>

namespace {

constexpr yr::u32 kW = 128;
constexpr yr::u32 kH = 72;

std::array<yr::f32, 16> to_array(const yr::Mat4& m) {
    std::array<yr::f32, 16> out{};
    std::memcpy(out.data(), glm::value_ptr(m), sizeof(out));
    return out;
}

// Camera at z = 6 looking down -Z at the origin, 60 deg vertical FOV.
yr::render::PbrCameraData make_camera() {
    const yr::Vec3 eye(0.0f, 2.0f, 6.0f);
    const yr::Mat4 view = glm::lookAtRH(eye, yr::Vec3(0.0f, 2.0f, 0.0f), yr::Vec3(0.0f, 1.0f, 0.0f));
    const yr::Mat4 proj = glm::perspectiveRH_ZO(glm::radians(60.0f), static_cast<yr::f32>(kW) / kH, 0.1f, 500.0f);
    const yr::Mat4 vp = proj * view;
    yr::render::PbrCameraData cam{};
    cam.view = to_array(view);
    cam.proj = to_array(proj);
    cam.view_proj = to_array(vp);
    cam.prev_view_proj = cam.view_proj;
    cam.inv_view_proj = to_array(glm::inverse(vp));
    cam.position = {eye.x, eye.y, eye.z};
    cam.near_plane = 0.1f;
    cam.far_plane = 500.0f;
    cam.width = kW;
    cam.height = kH;
    return cam;
}

yr::render::LocalFogInstance box_at_origin(yr::f32 size_m) {
    yr::render::LocalFogInstance inst{};
    inst.volume.density = 0.6f;
    inst.volume.noise_strength = 0.0f;
    inst.volume.edge_softness = 0.1f;
    inst.world = glm::scale(glm::translate(yr::Mat4(1.0f), yr::Vec3(0.0f, 2.0f, 0.0f)), yr::Vec3(size_m));
    return inst;
}

struct FogRig {
    yr::rhi::IRhiDevice& device;
    yr::render::PostFxPipeline postfx;
    yr::rhi::TextureHandle hdr{};
    yr::rhi::TextureHandle depth{};
    yr::rhi::TextureHandle shadow{};

    // Runs only the fog pass over a black, empty (far depth) frame; returns hdr_lit as RGB floats.
    std::vector<yr::f32> run(const yr::render::PostFxSettings& settings) {
        auto cmd_res = device.create_command_list();
        REQUIRE(cmd_res.has_value());
        auto& cmd = *cmd_res.value();
        cmd.begin();
        cmd.begin_render_pass({
            .color_targets = {hdr},
            .clear_colors = {yr::rhi::ClearColor{.rgba = {0.0f, 0.0f, 0.0f, 1.0f}, .should_clear = true}},
            .depth_target = depth,
            .clear_depth = true,
            .depth_clear_value = 1.0f,
            .width = kW,
            .height = kH,
            .debug_name = "ClearLocalFogInputs",
        });
        cmd.end_render_pass();
        yr::render::PostFxInputs inputs{};
        inputs.camera = make_camera();
        inputs.hdr_lit = hdr;
        inputs.depth = depth;
        inputs.shadow_cascades = shadow;
        REQUIRE(postfx.execute_volumetric_fog(device, cmd, settings, inputs).has_value());
        cmd.end();
        REQUIRE(device.submit(cmd).has_value());
        auto bytes = device.readback_texture(hdr);
        REQUIRE(bytes.has_value());
        REQUIRE(bytes->size() == static_cast<size_t>(kW) * kH * 8);
        std::vector<yr::f32> rgb(static_cast<size_t>(kW) * kH * 3);
        for (size_t i = 0; i < static_cast<size_t>(kW) * kH; ++i) {
            for (size_t c = 0; c < 3; ++c) {
                yr::u16 h = 0;
                std::memcpy(&h, bytes->data() + i * 8 + c * 2, 2);
                rgb[i * 3 + c] = glm::unpackHalf1x16(h);
            }
        }
        return rgb;
    }
};

yr::f32 luma_at(const std::vector<yr::f32>& rgb, yr::u32 x, yr::u32 y) {
    const size_t i = (static_cast<size_t>(y) * kW + x) * 3;
    return 0.2126f * rgb[i] + 0.7152f * rgb[i + 1] + 0.0722f * rgb[i + 2];
}

} // namespace

TEST_CASE("LocalFogVolume adds froxel fog only inside its box", "[postfx][vulkan][local_fog]") {
    auto dev_res = yr::rhi::create_rhi_device({
        .backend = yr::rhi::BackendKind::Vulkan,
        .headless = true,
        .enable_validation = true,
    });
    if (!dev_res) {
        WARN("Skipping local fog test: headless Vulkan device failed: " << dev_res.error().message);
        return;
    }
    auto& device = *dev_res.value();
    FogRig rig{.device = device};
    REQUIRE(rig.postfx.initialize(device, kW, kH).has_value());
    auto hdr = device.create_texture({.width = kW, .height = kH, .format = yr::rhi::Format::RGBA16_FLOAT,
                                      .render_target = true, .uav = true, .debug_name = "LocalFogHdr"});
    auto depth = device.create_texture({.width = kW, .height = kH, .format = yr::rhi::Format::D32_FLOAT,
                                        .render_target = true, .debug_name = "LocalFogDepth"});
    auto shadow = device.create_texture({.width = 32, .height = 32, .format = yr::rhi::Format::R32_FLOAT,
                                         .render_target = true, .debug_name = "LocalFogShadow", .array_size = 4});
    REQUIRE(hdr.has_value());
    REQUIRE(depth.has_value());
    REQUIRE(shadow.has_value());
    rig.hdr = *hdr;
    rig.depth = *depth;
    rig.shadow = *shadow;

    yr::render::PostFxSettings settings{};
    settings.sun_direction = {0.3f, 0.6f, -0.74f};
    settings.sky.sun_intensity = 20.0f;
    settings.volume.volumetric_fog_enabled = true;
    settings.volume.fog_density = 0.0f; // global fog off: only local volumes scatter
    settings.volume.fog_max_distance = 100.0f;

    const auto none = rig.run(settings);
    const yr::u32 cx = kW / 2;
    const yr::u32 cy = kH / 2;
    REQUIRE(luma_at(none, cx, cy) < 1e-4f);

    settings.local_fog = {box_at_origin(2.0f)};
    const auto boxed = rig.run(settings);
    const yr::f32 inside = luma_at(boxed, cx, cy);
    INFO("inside " << inside << ", edge " << luma_at(boxed, 2, cy));
    REQUIRE(inside > 0.01f);
    // The 2 m box at 6 m covers the centre of the view only; the left edge stays clear.
    REQUIRE(luma_at(boxed, 2, cy) < inside * 0.05f);

    SECTION("hidden, empty and out-of-range volumes add nothing") {
        auto hidden = box_at_origin(2.0f);
        hidden.volume.visible = false;
        auto empty = box_at_origin(2.0f);
        empty.volume.density = 0.0f;
        auto flat = box_at_origin(2.0f);
        flat.world = glm::scale(yr::Mat4(1.0f), yr::Vec3(2.0f, 0.0f, 2.0f)); // zero height
        auto far = box_at_origin(2.0f);
        far.world = glm::translate(yr::Mat4(1.0f), yr::Vec3(0.0f, 2.0f, -300.0f)); // past fog_max_distance
        settings.local_fog = {hidden, empty, flat, far};
        const auto off = rig.run(settings);
        REQUIRE(luma_at(off, cx, cy) < 1e-4f);
    }

    SECTION("albedo tints the scattering and density scales it") {
        auto red = box_at_origin(2.0f);
        red.volume.albedo = {1.0f, 0.1f, 0.1f};
        settings.local_fog = {red};
        const auto tinted = rig.run(settings);
        const size_t i = (static_cast<size_t>(cy) * kW + cx) * 3;
        REQUIRE(tinted[i] > tinted[i + 1] * 3.0f);

        auto thin = box_at_origin(2.0f);
        thin.volume.density = 0.06f;
        settings.local_fog = {thin};
        const auto thinner = rig.run(settings);
        REQUIRE(luma_at(thinner, cx, cy) < inside * 0.5f);
    }

    SECTION("a volume deep in the packed array still renders") {
        settings.local_fog.clear();
        for (int k = 0; k < 6; ++k) {
            auto v = box_at_origin(1.0f);
            v.world = glm::translate(yr::Mat4(1.0f), yr::Vec3(-1.5f + 0.6f * k, 2.0f, 9.0f)); // behind the camera
            settings.local_fog.push_back(v);
        }
        settings.local_fog.push_back(box_at_origin(2.0f)); // farther than all six: packed at index 6
        const auto deep = rig.run(settings);
        REQUIRE(luma_at(deep, cx, cy) > inside * 0.8f);
        auto smoke = box_at_origin(2.0f);
        smoke.volume.shape = "ellipsoid";
        smoke.volume.height_falloff = 0.2f;
        smoke.volume.noise_strength = 0.85f;
        smoke.volume.noise_scale_m = 0.7f;
        smoke.world = glm::scale(glm::rotate(glm::translate(yr::Mat4(1.0f), yr::Vec3(0.0f, 2.0f, 0.0f)),
                                             glm::radians(-12.0f), yr::Vec3(0.0f, 0.0f, 1.0f)),
                                 yr::Vec3(2.0f, 8.0f, 2.0f));
        settings.local_fog.back() = smoke;
        const auto plume = rig.run(settings);
        REQUIRE(luma_at(plume, cx, cy) > 1e-3f);
    }

    SECTION("a back-lit volume is sky-lit in proportion to the sun, not by a fixed dim ambient") {
        // Sun behind the camera: the phase function leaves little direct light, so what remains is the
        // ambient (sky) term. The sky's radiance is in sun_intensity units, so tripling the sun must
        // triple the whole volume; a fixed ambient constant would leave shaded smoke as a dark blob.
        settings.sun_direction = {0.3f, 0.6f, 0.74f};
        settings.local_fog = {box_at_origin(2.0f)};
        const yr::f32 dim = luma_at(rig.run(settings), cx, cy);
        settings.sky.sun_intensity = 60.0f;
        const yr::f32 bright = luma_at(rig.run(settings), cx, cy);
        INFO("back-lit luma at sun 20: " << dim << ", at sun 60: " << bright);
        REQUIRE(dim > 1e-3f);
        REQUIRE(bright > dim * 2.8f);
    }

    SECTION("sky-lit fog takes the dynamic sky's colour and brightness from the Sky-SH") {
        // A constant pink sky of radiance L projects to c00 = L * sqrt(4 pi) (other bands 0). Sky-lit
        // fog must then scatter about L * albedo * (1 - transmittance) toward the camera: pink, not the
        // fixed bluish ambient, and in the sky's own units (a dense box nearly reaches L).
        const std::array<yr::f32, 3> sky_l{2.0f, 1.0f, 0.6f};
        std::array<yr::f32, 48> sh{};
        for (int c = 0; c < 3; ++c) sh[static_cast<size_t>(c)] = sky_l[static_cast<size_t>(c)] * 3.5449077f;
        auto sh_buf = device.create_buffer({.size_bytes = sizeof(sh), .storage_buffer = true, .debug_name = "TestSkySh"});
        REQUIRE(sh_buf.has_value());
        REQUIRE(device.upload_buffer(*sh_buf, std::span<const yr::u8>(reinterpret_cast<const yr::u8*>(sh.data()),
                                                                     sizeof(sh))).has_value());
        settings.sun_direction = {0.3f, 0.6f, 0.74f}; // behind the camera: little direct light
        settings.local_fog = {box_at_origin(2.0f)};
        const auto legacy = rig.run(settings);
        settings.volume.fog_sky_ambient = 1.0f;
        const auto no_sky = rig.run(settings); // no dynamic sky: the fixed ambient stays
        settings.atmosphere.atmosphere = true;
        settings.atmosphere.dynamic_sky = true;
        settings.atmosphere.sky_sh = *sh_buf;
        const auto lit = rig.run(settings);
        settings.volume.fog_sky_ambient = 0.0f;
        const auto off = rig.run(settings); // the field at 0 ignores the Sky-SH
        const size_t i = (static_cast<size_t>(cy) * kW + cx) * 3;
        INFO("legacy " << legacy[i] << "," << legacy[i + 1] << "," << legacy[i + 2] << " sky-lit " << lit[i] << ","
                       << lit[i + 1] << "," << lit[i + 2]);
        REQUIRE(no_sky == legacy);
        REQUIRE(legacy[i + 2] > legacy[i] * 0.9f); // fixed ambient: bluish-white
        REQUIRE(lit[i] > lit[i + 2] * 2.5f);         // sky-lit: the sky's pink
        REQUIRE(lit[i] > 0.6f);                      // 2 m of density 0.6: about 0.85 * 0.7 * L
        REQUIRE(lit[i] < sky_l[0]);
        REQUIRE(lit[i] > legacy[i] * 4.0f);
        // Global height fog is sky-lit too.
        settings.volume.fog_sky_ambient = 1.0f;
        settings.local_fog.clear();
        settings.volume.fog_density = 0.05f;
        settings.volume.fog_height_falloff = 0.0f;
        const auto haze = rig.run(settings);
        REQUIRE(haze[i] > haze[i + 2] * 2.5f);
        settings.atmosphere = {};
        device.destroy_buffer(*sh_buf);
    }

    SECTION("smooth froxel reconstruction softens the volume edge and keeps the fog level") {
        settings.local_fog = {box_at_origin(2.0f)};
        const auto trilinear = rig.run(settings);
        settings.volume.fog_smooth_froxels = true;
        const auto smooth = rig.run(settings);
        settings.volume.fog_smooth_froxels = false;
        // The uniform box interior keeps its level; across the box edge the steepest step between
        // neighbouring pixels shrinks (the B-spline spreads it over more pixels).
        REQUIRE(std::abs(luma_at(smooth, cx, cy) - luma_at(trilinear, cx, cy)) < 0.1f * luma_at(trilinear, cx, cy));
        auto max_step = [&](const std::vector<yr::f32>& img) {
            yr::f32 m = 0.0f;
            for (yr::u32 x = 1; x < kW; ++x) m = std::max(m, std::abs(luma_at(img, x, cy) - luma_at(img, x - 1, cy)));
            return m;
        };
        INFO("steepest step trilinear " << max_step(trilinear) << ", smooth " << max_step(smooth));
        REQUIRE(smooth != trilinear);
        REQUIRE(max_step(smooth) < max_step(trilinear));
        REQUIRE(rig.run(settings) == trilinear);
    }

    SECTION("more volumes than the cap keep the nearest") {
        settings.local_fog.clear();
        for (int k = 0; k < 14; ++k) {
            auto v = box_at_origin(1.0f);
            v.world = glm::translate(yr::Mat4(1.0f), yr::Vec3(40.0f + 2.0f * k, 2.0f, -10.0f)); // off-screen
            settings.local_fog.push_back(v);
        }
        settings.local_fog.push_back(box_at_origin(2.0f)); // nearest: must survive the cap
        const auto capped = rig.run(settings);
        REQUIRE(luma_at(capped, cx, cy) > inside * 0.8f);
    }

    rig.postfx.destroy(device);
    device.destroy_texture(rig.hdr);
    device.destroy_texture(rig.depth);
    device.destroy_texture(rig.shadow);
}

TEST_CASE("LocalFogVolume round-trips through the scene codec", "[ecs][scene][local_fog]") {
    const std::string json = R"({"version":"1.0","entities":[{"id":"lake_mist","components":{
        "Transform":{"position":[1,0.5,2],"scale":[40,3,20]},
        "LocalFogVolume":{"shape":"ellipsoid","density":0.08,"albedo":[0.9,0.92,1.0],
                          "height_falloff":0.6,"noise_strength":0.7,"noise_scale_m":9,
                          "wind_mps":[0.4,0.05,0.1]}}}]})";
    yr::ecs::World world;
    REQUIRE(yr::ecs::load_scene_json(world, json).has_value());
    auto e = world.raw().lookup("lake_mist");
    REQUIRE(e.is_valid());
    REQUIRE(e.has<yr::ecs::LocalFogVolume>());
    const auto& fog = e.get<yr::ecs::LocalFogVolume>();
    REQUIRE(fog.shape == "ellipsoid");
    REQUIRE(fog.density == 0.08f);
    REQUIRE(fog.noise_scale_m == 9.0f);
    REQUIRE(fog.edge_softness == 0.3f); // default kept

    auto saved = yr::ecs::save_scene_json(world);
    REQUIRE(saved.has_value());
    REQUIRE(saved->find("LocalFogVolume") != std::string::npos);
    yr::ecs::World world2;
    REQUIRE(yr::ecs::load_scene_json(world2, *saved).has_value());
    REQUIRE(world2.raw().lookup("lake_mist").get<yr::ecs::LocalFogVolume>().height_falloff == 0.6f);
}
