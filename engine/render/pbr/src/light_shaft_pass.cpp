// Item 176 light shaft cards: unit boxes drawn by their far faces (front faces culled, no depth
// test) that ray-march a soft beam clipped at the opaque depth and add it to hdr_lit before TAA.
// No shafts = no pass (the runtime only registers it while the list is non-empty).
#include "pbr_internal.hpp"
#include "pbr_shader_utils.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <glm/gtc/type_ptr.hpp>

namespace yr::render {
namespace {

struct alignas(16) ShaftFrameConstantsGpu {
    std::array<f32, 16> view_proj{};
    std::array<f32, 16> inv_view_proj{};
    std::array<f32, 4> camera_pos{};
    std::array<f32, 4> inv_resolution{};
};
static_assert(sizeof(ShaftFrameConstantsGpu) == 160);

struct alignas(16) ShaftConstantsGpu {
    std::array<f32, 16> model{};
    std::array<f32, 16> inv_model{};
    std::array<f32, 4> radiance{};
    std::array<f32, 4> shape{};
    std::array<f32, 4> axis{};
};
static_assert(sizeof(ShaftConstantsGpu) == 176);

[[nodiscard]] Mat4 to_mat4(const std::array<f32, 16>& a) noexcept {
    Mat4 m(1.0f);
    std::memcpy(glm::value_ptr(m), a.data(), sizeof(f32) * 16u);
    return m;
}

[[nodiscard]] std::array<f32, 16> to_array(const Mat4& m) noexcept {
    std::array<f32, 16> a{};
    std::memcpy(a.data(), glm::value_ptr(m), sizeof(f32) * 16u);
    return a;
}

[[nodiscard]] f32 unit(f32 v) noexcept {
    return v > 0.0f ? (std::min)(v, 1.0f) : 0.0f;
}

} // namespace

Result<void> PbrPipeline::Impl::init_light_shafts(rhi::IRhiDevice& device, asset::IShaderCompiler& compiler,
                                                  const std::filesystem::path& shader_dir) {
    auto& s = shafts;
    auto vs = pbr_detail::compile_pbr_shader(device, compiler, shader_dir, "light_shaft.slang", "vs_main",
                                             rhi::ShaderStage::Vertex, "pbr_light_shaft_vs", desc.reversed_z);
    if (!vs) return std::unexpected(vs.error());
    s.vs = *vs;
    auto fs = pbr_detail::compile_pbr_shader(device, compiler, shader_dir, "light_shaft.slang", "fs_main",
                                             rhi::ShaderStage::Fragment, "pbr_light_shaft_fs", desc.reversed_z);
    if (!fs) return std::unexpected(fs.error());
    s.fs = *fs;
    auto pso = device.create_graphics_pipeline({
        .vertex_shader = s.vs,
        .fragment_shader = s.fs,
        .vertex_attributes = {{.semantic_name = "POSITION", .format = rhi::Format::RGB32_FLOAT}},
        .bindings = {
            {.set = 0, .binding = 0, .kind = rhi::BindingKind::ConstantBuffer},
            {.set = 0, .binding = 1, .kind = rhi::BindingKind::ConstantBuffer},
            {.set = 0, .binding = 2, .is_texture = true, .kind = rhi::BindingKind::TextureSrv},
        },
        .vertex_stride_bytes = sizeof(f32) * 3u,
        .color_formats = {rhi::Format::RGBA16_FLOAT},
        .depth_format = rhi::Format::Unknown,
        .depth_test = false,
        .depth_write = false,
        .cull_back = false,
        .debug_name = "pbr_light_shaft_pso",
        .blend_enable = true,
        .color_write_masks = {static_cast<u8>(rhi::kColorWriteR | rhi::kColorWriteG | rhi::kColorWriteB)},
        .cull_front = true,
        .blend_equation = rhi::BlendEquation::Additive,
    });
    if (!pso) return std::unexpected(pso.error());
    s.pso = *pso;
    return {};
}

void PbrPipeline::Impl::destroy_light_shafts(rhi::IRhiDevice& device) {
    auto& s = shafts;
    if (s.pso.is_valid()) device.destroy_pipeline(s.pso);
    for (rhi::ShaderHandle* sh : {&s.vs, &s.fs}) {
        if (sh->is_valid()) device.destroy_shader(*sh);
        *sh = {};
    }
    s.pso = {};
    s.list.clear();
}

void PbrPipeline::set_light_shafts(std::vector<PbrLightShaftData> list, f32 time_seconds) {
    if (!impl_) {
        return;
    }
    impl_->shafts.list = std::move(list);
    impl_->shafts.time_seconds = time_seconds;
}

bool PbrPipeline::has_light_shafts() const noexcept {
    return impl_ && !impl_->shafts.list.empty() && impl_->shafts.pso.is_valid() && impl_->decals.cube_vb.is_valid();
}

Result<void> PbrPipeline::render_light_shafts(rhi::IRhiDevice& device, rhi::IRhiCommandList& cmd_list,
                                              const PbrCameraData& camera, rhi::TextureHandle depth,
                                              rhi::TextureHandle hdr) {
    if (!impl_ || !impl_->initialized) {
        return make_error(ErrorCode::InvalidArgument, "PbrPipeline must be initialized before render_light_shafts.");
    }
    if (!has_light_shafts()) {
        return {};
    }
    if (!depth.is_valid() || !hdr.is_valid()) {
        return make_error(ErrorCode::InvalidArgument, "render_light_shafts needs depth and hdr textures.");
    }
    auto& s = impl_->shafts;
    const u32 width = (std::max)(camera.width, 1u);
    const u32 height = (std::max)(camera.height, 1u);
    // Time wrapped to keep float precision in the noise drift.
    const f32 t = std::fmod((std::max)(s.time_seconds, 0.0f), 4096.0f);
    const ShaftFrameConstantsGpu frame_const{
        .view_proj = camera.view_proj,
        .inv_view_proj = camera.inv_view_proj,
        .camera_pos = {camera.position[0], camera.position[1], camera.position[2], t},
        .inv_resolution = {1.0f / static_cast<f32>(width), 1.0f / static_cast<f32>(height), 0.0f, 0.0f},
    };
    auto frame_slice = impl_->ubo_arena.upload(device, pbr_detail::as_bytes(frame_const));
    if (!frame_slice) {
        return std::unexpected(frame_slice.error());
    }
    cmd_list.begin_render_pass({
        .color_targets = {hdr},
        .clear_colors = {{.should_clear = false}},
        .width = width,
        .height = height,
        .debug_name = "light_shafts",
    });
    cmd_list.set_pipeline(s.pso);
    cmd_list.set_uniform_buffer(0, 0, frame_slice->buffer, frame_slice->offset_bytes, frame_slice->size_bytes);
    cmd_list.set_texture(0, 2, depth);
    cmd_list.set_vertex_buffer(0, impl_->decals.cube_vb, 0);
    cmd_list.set_index_buffer(impl_->decals.cube_ib, 0, true);
    for (const PbrLightShaftData& shaft : s.list) {
        const Mat4 model = to_mat4(shaft.model);
        const f32 det = glm::determinant(model);
        const f32 peak = (std::max)({shaft.radiance[0], shaft.radiance[1], shaft.radiance[2]});
        if (!std::isfinite(det) || std::abs(det) < 1e-12f || !(peak > 0.0f)) {
            continue; // degenerate box or no light
        }
        Vec3 axis = Vec3(model * Vec4(0.0f, -1.0f, 0.0f, 0.0f));
        const f32 len = glm::length(axis);
        axis = len > 1e-6f ? axis / len : Vec3(0.0f, -1.0f, 0.0f);
        const ShaftConstantsGpu sc{
            .model = shaft.model,
            .inv_model = to_array(glm::inverse(model)),
            .radiance = {shaft.radiance[0], shaft.radiance[1], shaft.radiance[2], std::clamp(shaft.phase_g, 0.0f, 0.9f)},
            .shape = {unit(shaft.softness), unit(shaft.noise), (std::max)(shaft.near_fade_m, 0.0f),
                      static_cast<f32>(shaft.seed % 65536u)},
            .axis = {axis.x, axis.y, axis.z, 0.0f},
        };
        auto slice = impl_->ubo_arena.upload(device, pbr_detail::as_bytes(sc));
        if (!slice) {
            cmd_list.end_render_pass();
            return std::unexpected(slice.error());
        }
        cmd_list.set_uniform_buffer(0, 1, slice->buffer, slice->offset_bytes, slice->size_bytes);
        cmd_list.draw_indexed({.index_count = 36u, .instance_count = 1});
    }
    cmd_list.end_render_pass();
    return {};
}

} // namespace yr::render
