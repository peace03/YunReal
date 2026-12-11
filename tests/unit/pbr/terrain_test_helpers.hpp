#pragma once

#include "pbr_test_helpers.hpp"

#include "yunreal/asset/shader_compiler.hpp"
#include "yunreal/ecs/transform_math.hpp"
#include "yunreal/render/terrain_clipmap.hpp"
#include "test_temp.hpp"

#include <algorithm>
#include <fstream>
#include <functional>
#include <string>

namespace yr::terrain_test {

struct HeightTexture {
    rhi::TextureHandle tex{};
    std::vector<f32> heights;
    f32 min_h = 0.0f;
    f32 max_h = 0.0f;
};

inline HeightTexture make_heights(rhi::IRhiDevice& device, u32 w, u32 d, f32 spacing,
                                  const std::function<f32(f32, f32)>& fn) {
    HeightTexture out;
    out.heights.resize(static_cast<usize>(w) * d);
    for (u32 z = 0; z < d; ++z) {
        for (u32 x = 0; x < w; ++x) {
            out.heights[static_cast<usize>(z) * w + x] = fn(static_cast<f32>(x) * spacing, static_cast<f32>(z) * spacing);
        }
    }
    const auto [mn, mx] = std::minmax_element(out.heights.begin(), out.heights.end());
    out.min_h = *mn;
    out.max_h = *mx;
    auto tex = device.create_texture({.width = w, .height = d, .format = rhi::Format::R32_FLOAT,
                                      .debug_name = "test_terrain_heights"});
    REQUIRE(tex.has_value());
    out.tex = *tex;
    REQUIRE(device.upload_texture(out.tex, std::span<const u8>(reinterpret_cast<const u8*>(out.heights.data()),
                                                               out.heights.size() * sizeof(f32)))
                .has_value());
    return out;
}

inline render::PbrTerrainData terrain_data(const HeightTexture& h, u32 w, u32 d, f32 spacing, Vec3 origin) {
    return render::PbrTerrainData{
        .heights = h.tex,
        .origin = {origin.x, origin.y, origin.z},
        .width = w,
        .depth = d,
        .sample_spacing_m = spacing,
        .min_height = h.min_h,
        .max_height = h.max_h,
    };
}

/// Reversed-Z camera (like the runtime) looking from `eye` at `target`.
inline render::PbrCameraData camera_at(Vec3 eye, Vec3 target, u32 width, u32 height, f32 fov_deg = 60.0f,
                                       f32 far_p = 4000.0f) {
    const Vec3 fwd = glm::normalize(target - eye);
    const Vec3 up = std::abs(fwd.y) > 0.999f ? Vec3(0.0f, 0.0f, -1.0f) : Vec3(0.0f, 1.0f, 0.0f);
    const Mat4 view = glm::lookAtRH(eye, target, up);
    const Mat4 proj = ecs::perspective_reversed_z(glm::radians(fov_deg), static_cast<f32>(width) / static_cast<f32>(height),
                                                  0.1f, far_p);
    const Mat4 vp = proj * view;
    return render::PbrCameraData{
        .view_proj = pbr_test::to_array(vp),
        .inv_view_proj = pbr_test::to_array(glm::inverse(vp)),
        .view = pbr_test::to_array(view),
        .proj = pbr_test::to_array(proj),
        .prev_view_proj = pbr_test::to_array(vp),
        .position = {eye.x, eye.y, eye.z},
        .near_plane = 0.1f,
        .far_plane = far_p,
        .width = width,
        .height = height,
    };
}

/// Copies a D32 depth target into an R32F texture with a tiny compute shader so tests can read
/// depth back (readback_texture rejects depth formats).
class DepthReader {
public:
    void init(rhi::IRhiDevice& device) {
        const auto dir = yr::test::unique_temp_path("yr_test_terrain_depth");
        std::filesystem::create_directories(dir);
        const auto src = dir / "depth_copy.slang";
        std::ofstream(src) << "[[vk::binding(0, 0)]] Texture2D<float> g_src;\n"
                              "[[vk::binding(1, 0)]] RWTexture2D<float> g_dst;\n"
                              "[shader(\"compute\")] [numthreads(8, 8, 1)]\n"
                              "void cs_main(uint3 id : SV_DispatchThreadID) {\n"
                              "    uint w, h; g_dst.GetDimensions(w, h);\n"
                              "    if (id.x < w && id.y < h) g_dst[id.xy] = g_src.Load(int3(id.xy, 0));\n"
                              "}\n";
        auto compiler = asset::create_slang_compiler();
        REQUIRE(compiler.has_value());
        const auto u8 = src.u8string();
        auto compiled = (*compiler)->compile({.source_path = std::string(reinterpret_cast<const char*>(u8.data()), u8.size()),
                                              .entry_point = "cs_main"});
        REQUIRE(compiled.has_value());
        auto cs = device.create_shader({.stage = rhi::ShaderStage::Compute, .spirv = compiled->bytecode,
                                        .entry_point = "main", .debug_name = "test_depth_copy_cs"});
        REQUIRE(cs.has_value());
        shader_ = *cs;
        auto pso = device.create_compute_pipeline({
            .compute_shader = shader_,
            .bindings = {{.set = 0, .binding = 0, .is_texture = true, .kind = rhi::BindingKind::TextureSrv},
                         {.set = 0, .binding = 1, .is_texture = true, .kind = rhi::BindingKind::TextureUav}},
            .debug_name = "test_depth_copy_pso",
        });
        REQUIRE(pso.has_value());
        pso_ = *pso;
    }

    /// Records the copy into `cmd` (call before cmd.end()); read() after submit.
    void record(rhi::IRhiDevice& device, rhi::IRhiCommandList& cmd, rhi::TextureHandle depth, u32 w, u32 h) {
        if (!out_.is_valid()) {
            auto t = device.create_texture({.width = w, .height = h, .format = rhi::Format::R32_FLOAT, .uav = true,
                                            .debug_name = "test_depth_copy_out"});
            REQUIRE(t.has_value());
            out_ = *t;
            w_ = w;
            h_ = h;
        }
        cmd.set_compute_pipeline(pso_);
        cmd.set_texture(0, 0, depth);
        cmd.set_storage_texture(0, 1, out_);
        cmd.dispatch((w + 7u) / 8u, (h + 7u) / 8u, 1u, "test_depth_copy");
    }

    std::vector<f32> read(rhi::IRhiDevice& device) {
        auto bytes = device.readback_texture(out_);
        REQUIRE(bytes.has_value());
        std::vector<f32> out(static_cast<usize>(w_) * h_);
        REQUIRE(bytes->size() == out.size() * sizeof(f32));
        std::memcpy(out.data(), bytes->data(), bytes->size());
        return out;
    }

    void destroy(rhi::IRhiDevice& device) {
        if (out_.is_valid()) device.destroy_texture(out_);
        if (pso_.is_valid()) device.destroy_compute_pipeline(pso_);
        if (shader_.is_valid()) device.destroy_shader(shader_);
        out_ = {};
        pso_ = {};
        shader_ = {};
    }

private:
    rhi::ShaderHandle shader_{};
    rhi::ComputePipelineHandle pso_{};
    rhi::TextureHandle out_{};
    u32 w_ = 0;
    u32 h_ = 0;
};

inline std::unique_ptr<rhi::IRhiDevice> make_device() {
    auto dev = rhi::create_rhi_device({.backend = rhi::BackendKind::Vulkan, .headless = true,
                                       .enable_validation = true, .enable_gpu_timestamps = true});
    if (!dev) {
        return nullptr;
    }
    return std::move(*dev);
}

/// Headless PBR pipeline + G-Buffer targets rendering one terrain.
struct TerrainRig {
    std::unique_ptr<rhi::IRhiDevice> device;
    render::PbrPipeline pbr;
    pbr_test::GbufferTargetBundle bundle{};
    rhi::TextureHandle emissive{};
    HeightTexture heights{};
    u32 width = 320;
    u32 height = 180;

    bool init(bool csm, u32 samples, f32 spacing, Vec3 origin, const std::function<f32(f32, f32)>& fn) {
        device = make_device();
        if (!device) {
            WARN("Skipping terrain GPU test: no Vulkan device");
            return false;
        }
        REQUIRE(pbr.initialize(*device, {.shadow_map_resolution = 1024, .ibl_env_size = 32, .enable_gtao = false,
                                         .enable_csm = csm, .reversed_z = true})
                    .has_value());
        bundle = pbr_test::GbufferTargetBundle::create(*device, width, height);
        auto em = device->create_texture({.width = width, .height = height, .format = rhi::Format::RGBA16_FLOAT,
                                          .render_target = true, .debug_name = "test_terrain_emissive"});
        REQUIRE(em.has_value());
        emissive = *em;
        bundle.targets.emissive = emissive;
        heights = make_heights(*device, samples, samples, spacing, fn);
        pbr.set_terrain(terrain_data(heights, samples, samples, spacing, origin));
        return true;
    }

    void gbuffer(const render::PbrCameraData& cam, DepthReader* depth = nullptr) {
        auto cmd = device->create_command_list();
        REQUIRE(cmd.has_value());
        (*cmd)->begin();
        REQUIRE(pbr.render_gbuffer(*device, **cmd, cam, {}, bundle.targets).has_value());
        if (depth) depth->record(*device, **cmd, bundle.targets.depth, width, height);
        (*cmd)->end();
        REQUIRE(device->submit(**cmd).has_value());
    }

    ~TerrainRig() {
        if (!device) return;
        device->wait_idle();
        pbr.destroy(*device);
        device->destroy_texture(heights.tex);
        device->destroy_texture(emissive);
        bundle.destroy(*device);
    }
};

} // namespace yr::terrain_test
