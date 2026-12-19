// ECR-G09 deferred decals: unit boxes blended into the G-Buffer between the G-Buffer and GTAO
// passes. Far faces only (front faces culled, no depth test) so a camera inside a box still sees
// its decal; write masks keep emissive (roughness_metallic.r), metallic (.b), translucency (.a),
// the albedo coverage flag and the normal's geometry flag untouched.
#include "pbr_internal.hpp"
#include "pbr_shader_utils.hpp"
#include "yunreal/core/log.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <glm/gtc/type_ptr.hpp>
#include <numbers>

namespace yr::render {

namespace {

struct alignas(16) DecalFrameConstantsGpu {
    std::array<f32, 16> view_proj{};
    std::array<f32, 16> inv_view_proj{};
    std::array<f32, 4> camera_pos{};
    std::array<f32, 4> inv_resolution{};
};
static_assert(sizeof(DecalFrameConstantsGpu) == 160);

struct alignas(16) DecalConstantsGpu {
    std::array<f32, 16> model{};
    std::array<f32, 16> inv_model{};
    std::array<f32, 4> color{};
    std::array<f32, 4> strengths{};
    std::array<f32, 4> fade{};
    std::array<f32, 4> flags{};
    std::array<f32, 4> proc{};    // item 176: x procedural kind, y pattern scale (m), z seed
    std::array<f32, 4> uv_rect{}; // item 176 trim sheet sub-rectangle
    std::array<f32, 4> stain{};   // ECR-G18: rgb stain albedo, a mix (0 = off)
};
static_assert(sizeof(DecalConstantsGpu) == 240);

/// Unit cube, outward faces wound clockwise: the RHI's front faces (rasterizer default), so
/// cull_front removes the faces toward the camera and keeps the far ones.
constexpr std::array<f32, 24> kCubeVertices = {
    -0.5f, -0.5f, -0.5f, 0.5f, -0.5f, -0.5f, 0.5f, 0.5f, -0.5f, -0.5f, 0.5f, -0.5f,
    -0.5f, -0.5f, 0.5f,  0.5f, -0.5f, 0.5f,  0.5f, 0.5f, 0.5f,  -0.5f, 0.5f, 0.5f,
};
constexpr std::array<u32, 36> kCubeIndices = {
    0, 2, 3, 0, 1, 2, // -Z
    4, 6, 5, 4, 7, 6, // +Z
    0, 7, 4, 0, 3, 7, // -X
    1, 6, 2, 1, 5, 6, // +X
    0, 5, 1, 0, 4, 5, // -Y
    3, 6, 7, 3, 2, 6, // +Y
};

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

} // namespace

Result<void> PbrPipeline::Impl::init_decals(rhi::IRhiDevice& device, asset::IShaderCompiler& compiler,
                                            const std::filesystem::path& shader_dir) {
    auto& d = decals;
    if (!device.capabilities().independent_blend_supported) {
        // Decals must leave roughness_metallic R/B/A untouched: without per-target write masks
        // the pass is disabled (render_decals becomes a no-op) instead of corrupting the G-Buffer.
        log_warn("PBR decals disabled: the device lacks independentBlend (per-target write masks).");
        return {};
    }
    auto vs = pbr_detail::compile_pbr_shader(device, compiler, shader_dir, "decal.slang", "vs_main",
                                             rhi::ShaderStage::Vertex, "pbr_decal_vs", desc.reversed_z);
    if (!vs) return std::unexpected(vs.error());
    d.vs = *vs;
    auto fs = pbr_detail::compile_pbr_shader(device, compiler, shader_dir, "decal.slang", "fs_main",
                                             rhi::ShaderStage::Fragment, "pbr_decal_fs", desc.reversed_z);
    if (!fs) return std::unexpected(fs.error());
    d.fs = *fs;

    auto pso = device.create_graphics_pipeline({
        .vertex_shader = d.vs,
        .fragment_shader = d.fs,
        .vertex_attributes = {{.semantic_name = "POSITION", .format = rhi::Format::RGB32_FLOAT}},
        .bindings = {
            {.set = 0, .binding = 0, .kind = rhi::BindingKind::ConstantBuffer},
            {.set = 0, .binding = 1, .kind = rhi::BindingKind::ConstantBuffer},
            {.set = 0, .binding = 2, .is_texture = true, .kind = rhi::BindingKind::TextureSrv},
            {.set = 0, .binding = 3, .is_texture = true, .kind = rhi::BindingKind::TextureSrv},
            {.set = 0, .binding = 4, .is_texture = true, .kind = rhi::BindingKind::TextureSrv},
            {.set = 0, .binding = 5, .kind = rhi::BindingKind::Sampler},
        },
        .vertex_stride_bytes = sizeof(f32) * 3u,
        .color_formats = {rhi::Format::RGBA8_UNORM, rhi::Format::RGBA16_FLOAT, rhi::Format::RGBA8_UNORM},
        .depth_format = rhi::Format::Unknown,
        .depth_test = false,
        .depth_write = false,
        .cull_back = false,
        .debug_name = "pbr_decal_pso",
        .blend_enable = true,
        .color_write_masks = {static_cast<u8>(rhi::kColorWriteR | rhi::kColorWriteG | rhi::kColorWriteB),
                              static_cast<u8>(rhi::kColorWriteR | rhi::kColorWriteG | rhi::kColorWriteB),
                              rhi::kColorWriteG},
        .cull_front = true,
    });
    if (!pso) return std::unexpected(pso.error());
    d.pso = *pso;

    auto vb = device.create_buffer({.size_bytes = sizeof(kCubeVertices), .vertex_buffer = true, .debug_name = "pbr_decal_cube_vb"});
    if (!vb) return std::unexpected(vb.error());
    d.cube_vb = *vb;
    auto ib = device.create_buffer({.size_bytes = sizeof(kCubeIndices), .index_buffer = true, .debug_name = "pbr_decal_cube_ib"});
    if (!ib) return std::unexpected(ib.error());
    d.cube_ib = *ib;
    if (auto r = device.upload_buffer(d.cube_vb, std::span<const u8>(reinterpret_cast<const u8*>(kCubeVertices.data()),
                                                                    sizeof(kCubeVertices)));
        !r) {
        return r;
    }
    return device.upload_buffer(d.cube_ib, std::span<const u8>(reinterpret_cast<const u8*>(kCubeIndices.data()),
                                                              sizeof(kCubeIndices)));
}

void PbrPipeline::Impl::destroy_decals(rhi::IRhiDevice& device) {
    auto& d = decals;
    if (d.pso.is_valid()) device.destroy_pipeline(d.pso);
    for (rhi::ShaderHandle* s : {&d.vs, &d.fs}) {
        if (s->is_valid()) device.destroy_shader(*s);
        *s = {};
    }
    for (rhi::BufferHandle* b : {&d.cube_vb, &d.cube_ib}) {
        if (b->is_valid()) device.destroy_buffer(*b);
        *b = {};
    }
    d.pso = {};
    d.list.clear();
    d.last_count = 0;
}

void PbrPipeline::set_decals(std::vector<PbrDecalData> decals) {
    if (!impl_) {
        return;
    }
    std::stable_sort(decals.begin(), decals.end(),
                     [](const PbrDecalData& a, const PbrDecalData& b) { return a.sort_order < b.sort_order; });
    impl_->decals.list = std::move(decals);
}

u32 PbrPipeline::last_decal_count() const noexcept {
    return impl_ ? impl_->decals.last_count : 0u;
}

Result<void> PbrPipeline::render_decals(rhi::IRhiDevice& device, rhi::IRhiCommandList& cmd_list,
                                        const PbrCameraData& camera, const PbrGbufferTargets& targets) {
    if (!impl_ || !impl_->initialized) {
        return make_error(ErrorCode::InvalidArgument, "PbrPipeline must be initialized before render_decals.");
    }
    auto& d = impl_->decals;
    d.last_count = 0;
    if (d.list.empty() || !d.pso.is_valid()) {
        return {};
    }
    if (!targets.albedo.is_valid() || !targets.normal.is_valid() || !targets.roughness_metallic.is_valid() ||
        !targets.depth.is_valid()) {
        return make_error(ErrorCode::InvalidArgument, "render_decals needs albedo, normal, roughness_metallic and depth.");
    }
    const u32 width = (std::max)(camera.width, 1u);
    const u32 height = (std::max)(camera.height, 1u);
    const DecalFrameConstantsGpu frame_const{
        .view_proj = camera.view_proj,
        .inv_view_proj = camera.inv_view_proj,
        .camera_pos = {camera.position[0], camera.position[1], camera.position[2], 1.0f},
        .inv_resolution = {1.0f / static_cast<f32>(width), 1.0f / static_cast<f32>(height), 0.0f, 0.0f},
    };
    auto frame_slice = impl_->ubo_arena.upload(device, pbr_detail::as_bytes(frame_const));
    if (!frame_slice) {
        return std::unexpected(frame_slice.error());
    }

    cmd_list.begin_render_pass({
        .color_targets = {targets.albedo, targets.normal, targets.roughness_metallic},
        .clear_colors = {{.should_clear = false}, {.should_clear = false}, {.should_clear = false}},
        .width = width,
        .height = height,
        .debug_name = "pbr_decals",
    });
    cmd_list.set_pipeline(d.pso);
    cmd_list.set_uniform_buffer(0, 0, frame_slice->buffer, frame_slice->offset_bytes, frame_slice->size_bytes);
    cmd_list.set_texture(0, 2, targets.depth);
    cmd_list.set_sampler(0, 5, impl_->linear_repeat_sampler);
    cmd_list.set_vertex_buffer(0, d.cube_vb, 0);
    cmd_list.set_index_buffer(d.cube_ib, 0, true);
    constexpr f32 kDegToRad = std::numbers::pi_v<f32> / 180.0f;
    for (const PbrDecalData& decal : d.list) {
        const Mat4 model = to_mat4(decal.model);
        const f32 det = glm::determinant(Mat4(model));
        if (!std::isfinite(det) || std::abs(det) < 1e-12f || decal.color[3] <= 0.0f) {
            continue; // degenerate box or fully transparent
        }
        const f32 angle = std::clamp(decal.angle_fade_deg, 1.0f, 90.0f);
        const DecalConstantsGpu dc{
            .model = decal.model,
            .inv_model = to_array(glm::inverse(model)),
            .color = decal.color,
            .strengths = {decal.albedo_strength, decal.normal_strength, decal.roughness, decal.roughness_strength},
            .fade = {std::cos(angle * kDegToRad), std::cos((std::max)(angle - 10.0f, 0.0f) * kDegToRad),
                     (std::max)(decal.fade_distance_m, 0.0f), 0.0f},
            .flags = {decal.albedo_tex.is_valid() ? 1.0f : 0.0f, decal.normal_tex.is_valid() ? 1.0f : 0.0f,
                      static_cast<f32>(pbr_detail::is_bc5(device, decal.normal_tex)), 0.0f},
            .proc = {static_cast<f32>(decal.kind), (std::max)(decal.pattern_scale_m, 0.01f),
                     static_cast<f32>(decal.seed % 65536u), 0.0f},
            .uv_rect = decal.uv_rect,
            .stain = {std::clamp(decal.stain_color[0], 0.0f, 1.0f), std::clamp(decal.stain_color[1], 0.0f, 1.0f),
                      std::clamp(decal.stain_color[2], 0.0f, 1.0f),
                      std::isfinite(decal.stain_mix) ? std::clamp(decal.stain_mix, 0.0f, 1.0f) : 0.0f},
        };
        auto slice = impl_->ubo_arena.upload(device, pbr_detail::as_bytes(dc));
        if (!slice) {
            cmd_list.end_render_pass();
            return std::unexpected(slice.error());
        }
        cmd_list.set_uniform_buffer(0, 1, slice->buffer, slice->offset_bytes, slice->size_bytes);
        cmd_list.set_texture(0, 3, decal.albedo_tex.is_valid() ? decal.albedo_tex : impl_->fallback_white_tex);
        cmd_list.set_texture(0, 4, decal.normal_tex.is_valid() ? decal.normal_tex : impl_->fallback_normal_tex);
        cmd_list.draw_indexed({.index_count = static_cast<u32>(kCubeIndices.size()), .instance_count = 1});
        ++d.last_count;
    }
    cmd_list.end_render_pass();
    return {};
}

} // namespace yr::render
