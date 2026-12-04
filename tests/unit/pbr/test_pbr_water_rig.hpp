#pragma once

// Headless rig for the ECR-G05/G06 water tests: a sync-validated device, a PBR pipeline in either
// depth convention, G-Buffer targets and an optional heightfield seabed (terrain clipmap).
#include "terrain_test_helpers.hpp"

#include "yunreal/ecs/transform_math.hpp"

#include <cstdlib>
#include <functional>
#include <memory>
#include <vector>

namespace yr::water_test {

inline std::unique_ptr<rhi::IRhiDevice> make_sync_device() {
#ifdef _WIN32
    _putenv_s("VK_KHRONOS_VALIDATION_VALIDATE_SYNC", "true");
#else
    setenv("VK_KHRONOS_VALIDATION_VALIDATE_SYNC", "true", 1);
#endif
    auto dev = rhi::create_rhi_device({.backend = rhi::BackendKind::Vulkan, .headless = true, .enable_validation = true});
    return dev ? std::move(*dev) : nullptr;
}

/// Camera at `eye` looking at `target` in either depth convention.
inline render::PbrCameraData camera(Vec3 eye, Vec3 target, u32 w, u32 h, bool reversed_z, f32 fov_deg = 40.0f,
                                    f32 far_p = 2000.0f) {
    const Vec3 fwd = glm::normalize(target - eye);
    const Vec3 up = std::abs(fwd.y) > 0.999f ? Vec3(0.0f, 0.0f, -1.0f) : Vec3(0.0f, 1.0f, 0.0f);
    const Mat4 view = glm::lookAtRH(eye, target, up);
    const f32 aspect = static_cast<f32>(w) / static_cast<f32>(h);
    const Mat4 proj = reversed_z ? ecs::perspective_reversed_z(glm::radians(fov_deg), aspect, 0.1f, far_p)
                                 : glm::perspectiveRH_ZO(glm::radians(fov_deg), aspect, 0.1f, far_p);
    const Mat4 vp = proj * view;
    return render::PbrCameraData{.view_proj = pbr_test::to_array(vp),
                                 .inv_view_proj = pbr_test::to_array(glm::inverse(vp)),
                                 .view = pbr_test::to_array(view),
                                 .proj = pbr_test::to_array(proj),
                                 .prev_view_proj = pbr_test::to_array(vp),
                                 .position = {eye.x, eye.y, eye.z},
                                 .near_plane = 0.1f,
                                 .far_plane = far_p,
                                 .width = w,
                                 .height = h};
}

/// World point on the plane y = `plane_y` seen through pixel (x, y) center.
inline Vec3 pixel_on_plane(const render::PbrCameraData& cam, u32 x, u32 y, f32 plane_y) {
    const Mat4 inv = glm::make_mat4(cam.inv_view_proj.data());
    const f32 nx = (static_cast<f32>(x) + 0.5f) / static_cast<f32>(cam.width) * 2.0f - 1.0f;
    const f32 ny = 1.0f - (static_cast<f32>(y) + 0.5f) / static_cast<f32>(cam.height) * 2.0f;
    const Vec4 a = inv * Vec4(nx, ny, 0.25f, 1.0f);
    const Vec4 b = inv * Vec4(nx, ny, 0.75f, 1.0f);
    const Vec3 pa = Vec3(a) / a.w;
    const Vec3 pb = Vec3(b) / b.w;
    const f32 s = (plane_y - pa.y) / (pb.y - pa.y);
    return pa + (pb - pa) * s;
}

struct Frame {
    std::vector<u8> hdr;
    std::vector<u8> albedo;
    std::vector<u8> rm;
    std::vector<f32> depth;
    u32 w = 0;
    [[nodiscard]] std::array<f32, 4> at(u32 x, u32 y) const { return pbr_test::read_rgba16f(hdr, w, x, y); }
    [[nodiscard]] std::array<u8, 4> albedo_at(u32 x, u32 y) const { return pbr_test::read_rgba8(albedo, w, x, y); }
    [[nodiscard]] std::array<u8, 4> rm_at(u32 x, u32 y) const { return pbr_test::read_rgba8(rm, w, x, y); }
    [[nodiscard]] f32 depth_at(u32 x, u32 y) const { return depth[static_cast<usize>(y) * w + x]; }
};

struct Rig {
    std::unique_ptr<rhi::IRhiDevice> device;
    render::PbrPipeline pbr;
    pbr_test::GbufferTargetBundle bundle{};
    rhi::TextureHandle emissive{};
    terrain_test::HeightTexture heights{};
    terrain_test::DepthReader depth_reader;
    render::IblResources ibl{};
    u32 width = 160;
    u32 height = 120;
    bool reversed_z = false;

    bool init(bool rz, u32 w = 160, u32 h = 120, bool bake_ibl = false) {
        reversed_z = rz;
        width = w;
        height = h;
        device = make_sync_device();
        if (!device) {
            WARN("Skipping water GPU test: no Vulkan device");
            return false;
        }
        REQUIRE(pbr.initialize(*device, {.shadow_map_resolution = 256, .ibl_env_size = 32, .enable_gtao = false,
                                         .enable_csm = false, .reversed_z = rz})
                    .has_value());
        create_targets(w, h);
        depth_reader.init(*device);
        if (bake_ibl) {
            auto cmd = device->create_command_list();
            REQUIRE(cmd.has_value());
            (*cmd)->begin();
            auto baked = pbr.bake_ibl(*device, **cmd, "procedural_day");
            REQUIRE(baked.has_value());
            ibl = *baked;
            (*cmd)->end();
            REQUIRE(device->submit(**cmd).has_value());
        }
        return true;
    }

    void create_targets(u32 w, u32 h) {
        bundle = pbr_test::GbufferTargetBundle::create(*device, w, h);
        auto em = device->create_texture({.width = w, .height = h, .format = rhi::Format::RGBA16_FLOAT,
                                          .render_target = true, .debug_name = "test_water_emissive"});
        REQUIRE(em.has_value());
        emissive = *em;
        bundle.targets.emissive = emissive;
    }

    /// Heightfield seabed: `fn(x, z)` meters, `samples`^2 at `spacing`, sample (0, 0) at `origin`.
    void seabed(u32 samples, f32 spacing, Vec3 origin, const std::function<f32(f32, f32)>& fn) {
        heights = terrain_test::make_heights(*device, samples, samples, spacing, fn);
        pbr.set_terrain(terrain_test::terrain_data(heights, samples, samples, spacing, origin));
    }

    /// G-Buffer -> deferred lighting -> water + transparent, then reads hdr_lit, albedo, rm, depth.
    /// `prelude` records first (e.g. the TLAS build the water "rt" reflection traces).
    Frame render(const render::PbrCameraData& cam, const render::PbrLightData& lights,
                 const std::vector<render::PbrDrawItem>& draws = {},
                 const std::function<void(rhi::IRhiCommandList&)>& prelude = {}) {
        auto cmd_ret = device->create_command_list();
        REQUIRE(cmd_ret.has_value());
        auto& cmd = **cmd_ret;
        cmd.begin();
        if (prelude) prelude(cmd);
        render::CsmCascadeData csm{};
        REQUIRE(pbr.render_gbuffer(*device, cmd, cam, draws, bundle.targets).has_value());
        REQUIRE(pbr.render_deferred_lighting(*device, cmd, cam, lights, bundle.targets, ibl, csm, bundle.hdr_lit)
                    .has_value());
        REQUIRE(pbr.render_transparent(*device, cmd, cam, lights, draws, ibl, bundle.targets.depth, bundle.hdr_lit)
                    .has_value());
        depth_reader.record(*device, cmd, bundle.targets.depth, width, height);
        cmd.end();
        REQUIRE(device->submit(cmd).has_value());
        device->wait_idle();
        Frame f{.w = width};
        auto hdr = device->readback_texture(bundle.hdr_lit);
        auto albedo = device->readback_texture(bundle.targets.albedo);
        auto rm = device->readback_texture(bundle.targets.roughness_metallic);
        REQUIRE(hdr.has_value());
        REQUIRE(albedo.has_value());
        REQUIRE(rm.has_value());
        f.hdr = std::move(*hdr);
        f.albedo = std::move(*albedo);
        f.rm = std::move(*rm);
        f.depth = depth_reader.read(*device);
        return f;
    }

    ~Rig() {
        if (!device) return;
        device->wait_idle();
        depth_reader.destroy(*device);
        pbr.destroy(*device);
        if (heights.tex.is_valid()) device->destroy_texture(heights.tex);
        for (auto t : {ibl.brdf_lut, ibl.prefilter_cubemap, ibl.irradiance_cubemap, ibl.env_cubemap}) {
            if (t.is_valid()) device->destroy_texture(t);
        }
        device->destroy_texture(emissive);
        bundle.destroy(*device);
    }
};

/// Calm, foam-free, caustics-free water for optics tests.
inline render::PbrWaterData calm_water() {
    return render::PbrWaterData{.wave_height_m = 0.0f,
                                .choppiness = 0.0f,
                                .edge_fade_m = 0.01f,
                                .shore_foam_depth_m = 0.0f,
                                .crest_foam_intensity = 0.0f,
                                .reflection_mode = render::WaterReflectionMode::Ibl,
                                .reflection_strength = 0.0f,
                                .caustics_intensity = 0.0f,
                                .wet_darken = 0.0f,
                                .wet_roughness_drop = 0.0f};
}

inline render::PbrLightData sun_light(f32 lux = 60000.0f) {
    render::PbrLightData lights{};
    lights.sun.intensity_lux = lux;
    lights.sun.cast_shadows = false;
    lights.sun_direction = {-0.45f, -0.8f, -0.35f};
    return lights;
}

} // namespace yr::water_test
