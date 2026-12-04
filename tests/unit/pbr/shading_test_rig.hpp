#pragma once
// ECR-G09 test rig shared by test_pbr_decal.cpp and test_pbr_layering.cpp: a headless Vulkan
// device, a PBR pipeline (standard or Reversed-Z), G-Buffer targets and a cube mesh used for the
// ground slab, props and walls.

#include "pbr_test_helpers.hpp"

#include "yunreal/ecs/transform_math.hpp"

#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <memory>
#include <optional>
#include <vector>

namespace yr::pbr_test {

struct ShadingRig {
    static constexpr u32 kWidth = 128;
    static constexpr u32 kHeight = 128;

    std::unique_ptr<rhi::IRhiDevice> device;
    render::PbrPipeline pbr;
    GbufferTargetBundle bundle{};
    UploadedMesh cube{};
    std::unique_ptr<rhi::IRhiCommandList> cmd;
    bool reversed_z = false;
    bool pbr_gtao = false;

    explicit ShadingRig(bool reversed, bool gtao = false) : reversed_z(reversed), pbr_gtao(gtao) {
        auto dev = rhi::create_rhi_device({
            .backend = rhi::BackendKind::Vulkan,
            .headless = true,
            .enable_validation = true,
        });
        REQUIRE(dev.has_value());
        device = std::move(*dev);
        REQUIRE(pbr.initialize(*device, {
                                            .shadow_map_resolution = 256,
                                            .ibl_env_size = 16,
                                            .enable_gtao = gtao,
                                            .enable_csm = false,
                                            .reversed_z = reversed,
                                        })
                    .has_value());
        bundle = GbufferTargetBundle::create(*device, kWidth, kHeight);
        cube = upload_mesh(*device, asset::create_procedural_cube(1.0f));
        auto c = device->create_command_list();
        REQUIRE(c.has_value());
        cmd = std::move(*c);
    }

    ~ShadingRig() {
        if (device) {
            device->wait_idle();
            cube.destroy(*device);
            bundle.destroy(*device);
            pbr.destroy(*device);
        }
    }
    ShadingRig(const ShadingRig&) = delete;
    ShadingRig& operator=(const ShadingRig&) = delete;

    [[nodiscard]] render::PbrCameraData camera(Vec3 eye, Vec3 target, f32 fov_deg = 60.0f) const {
        const Vec3 fwd = glm::normalize(target - eye);
        const Vec3 up = std::abs(fwd.y) > 0.999f ? Vec3(0.0f, 0.0f, -1.0f) : Vec3(0.0f, 1.0f, 0.0f);
        const Mat4 view = glm::lookAtRH(eye, target, up);
        const f32 aspect = static_cast<f32>(kWidth) / static_cast<f32>(kHeight);
        const Mat4 proj = reversed_z ? ecs::perspective_reversed_z(glm::radians(fov_deg), aspect, 0.1f, 200.0f)
                                     : glm::perspectiveRH_ZO(glm::radians(fov_deg), aspect, 0.1f, 200.0f);
        const Mat4 vp = proj * view;
        return render::PbrCameraData{
            .view_proj = to_array(vp),
            .inv_view_proj = to_array(glm::inverse(vp)),
            .view = to_array(view),
            .proj = to_array(proj),
            .prev_view_proj = to_array(vp),
            .position = {eye.x, eye.y, eye.z},
            .near_plane = 0.1f,
            .far_plane = 200.0f,
            .width = kWidth,
            .height = kHeight,
        };
    }

    /// A cube draw scaled/translated to `center`/`size` with `mat`.
    [[nodiscard]] render::PbrDrawItem box(Vec3 center, Vec3 size, const render::PbrMaterialData& mat) const {
        const Mat4 m = glm::scale(glm::translate(Mat4(1.0f), center), size);
        return render::PbrDrawItem{
            .model_matrix = to_array(m),
            .prev_model_matrix = to_array(m),
            .vertex_buffer = cube.vb,
            .index_buffer = cube.ib,
            .index_count = cube.index_count,
            .material = mat,
        };
    }

    /// Ground slab whose top face is y = 0.
    [[nodiscard]] render::PbrDrawItem ground(const render::PbrMaterialData& mat) const {
        return box({0.0f, -0.1f, 0.0f}, {20.0f, 0.2f, 20.0f}, mat);
    }

    /// G-Buffer (+ decals when `with_decals`) for `draws`; waits for the GPU.
    void render_gbuffer(const render::PbrCameraData& cam, const std::vector<render::PbrDrawItem>& draws,
                        bool with_decals) {
        cmd->begin();
        REQUIRE(pbr.render_gbuffer(*device, *cmd, cam, draws, bundle.targets).has_value());
        if (with_decals) {
            REQUIRE(pbr.render_decals(*device, *cmd, cam, bundle.targets).has_value());
        }
        cmd->end();
        REQUIRE(device->submit(*cmd).has_value());
        device->wait_idle();
    }

    /// Full G-Buffer + (GTAO) + deferred lighting into bundle.hdr_lit.
    void render_lit(const render::PbrCameraData& cam, const std::vector<render::PbrDrawItem>& draws,
                    const render::PbrLightData& lights) {
        cmd->begin();
        auto ibl = pbr.bake_ibl(*device, *cmd, "sunset");
        REQUIRE(ibl.has_value());
        REQUIRE(pbr.render_gbuffer(*device, *cmd, cam, draws, bundle.targets).has_value());
        if (pbr_gtao) {
            REQUIRE(pbr.render_gtao(*device, *cmd, cam, bundle.targets.depth, bundle.targets.normal,
                                    bundle.targets.gtao)
                        .has_value());
        }
        const render::CsmCascadeData csm{};
        REQUIRE(pbr.render_deferred_lighting(*device, *cmd, cam, lights, bundle.targets, *ibl, csm, bundle.hdr_lit)
                    .has_value());
        cmd->end();
        REQUIRE(device->submit(*cmd).has_value());
        device->wait_idle();
    }

    [[nodiscard]] std::vector<u8> read(rhi::TextureHandle tex) const {
        auto rb = device->readback_texture(tex);
        REQUIRE(rb.has_value());
        return std::move(*rb);
    }

    /// Pixel of a world point under `cam` (nullopt behind the camera / off screen).
    [[nodiscard]] static std::optional<std::array<u32, 2>> pixel_of(const render::PbrCameraData& cam, Vec3 p) {
        Mat4 vp{};
        std::memcpy(glm::value_ptr(vp), cam.view_proj.data(), sizeof(f32) * 16);
        const glm::vec4 clip = vp * glm::vec4(p, 1.0f);
        if (clip.w <= 1e-4f) {
            return std::nullopt;
        }
        const f32 sx = (clip.x / clip.w * 0.5f + 0.5f) * static_cast<f32>(kWidth);
        const f32 sy = (0.5f - clip.y / clip.w * 0.5f) * static_cast<f32>(kHeight);
        if (sx < 0.0f || sy < 0.0f || sx >= static_cast<f32>(kWidth) || sy >= static_cast<f32>(kHeight)) {
            return std::nullopt;
        }
        return std::array<u32, 2>{static_cast<u32>(sx), static_cast<u32>(sy)};
    }

};

} // namespace yr::pbr_test
