// Item 202: G-Buffer / CSM pipelines for GPU-skinned characters and VAT crowds. Created on the
// first deformed draw; the static path never touches them (feature off = bit-identical).
#include "pbr_internal.hpp"
#include "pbr_shader_utils.hpp"

#include "yunreal/asset/shader_compiler.hpp"

#include <cstddef>

namespace yr::render {

namespace {

[[nodiscard]] std::vector<rhi::VertexAttribute> mesh_attributes() {
    const auto attr = [](const char* name, rhi::Format f, usize offset) {
        return rhi::VertexAttribute{.semantic_name = name, .format = f, .offset_bytes = static_cast<u32>(offset),
                                    .buffer_slot = 0};
    };
    return {attr("POSITION", rhi::Format::RGB32_FLOAT, offsetof(asset::Vertex, position)),
            attr("NORMAL", rhi::Format::RGB32_FLOAT, offsetof(asset::Vertex, normal)),
            attr("TANGENT", rhi::Format::RGBA32_FLOAT, offsetof(asset::Vertex, tangent)),
            attr("TEXCOORD", rhi::Format::RG32_FLOAT, offsetof(asset::Vertex, uv0))};
}

/// Same set as pbr_pipeline_init's G-Buffer bindings (0-19) plus the deform buffers.
[[nodiscard]] std::vector<rhi::ResourceBindingDesc> gbuffer_bindings(bool vat) {
    using K = rhi::BindingKind;
    std::vector<rhi::ResourceBindingDesc> b = {{.binding = 0, .kind = K::ConstantBuffer},
                                               {.binding = 1, .kind = K::ConstantBuffer},
                                               {.binding = 6, .kind = K::Sampler},
                                               {.binding = 7, .kind = K::StorageBufferSrv},
                                               {.binding = 19, .kind = K::Sampler},
                                               {.binding = 20, .kind = K::StorageBufferSrv}};
    for (const u32 t : {2u, 3u, 4u, 5u, 8u, 9u, 10u, 11u, 12u, 13u, 14u, 15u, 16u, 17u, 18u}) {
        b.push_back({.binding = t, .is_texture = true, .kind = K::TextureSrv});
    }
    if (vat) b.push_back({.binding = 21, .kind = K::StorageBufferSrv});
    return b;
}

[[nodiscard]] bool is_vat(const PbrDrawItem& d) noexcept {
    return d.deform.vat_frames.is_valid() && d.deform.vat_vertex_count > 0u && d.deform.vat_frame_count > 0u;
}

/// Per-instance (frame, previous frame) for VAT binding 21, in the instance arena (storage).
[[nodiscard]] Result<pbr_detail::BufferSlice> upload_vat_time(rhi::IRhiDevice& device,
                                                              pbr_detail::RingBufferArena& arena,
                                                              const PbrDrawItem& draw, u32 instance_count) {
    std::vector<std::array<f32, 4>> t((std::max)(instance_count, 1u), std::array<f32, 4>{0.0f, 0.0f, 0.0f, 0.0f});
    for (usize i = 0; i < t.size() && i < draw.deform.vat_time.size(); ++i) {
        t[i] = {draw.deform.vat_time[i][0], draw.deform.vat_time[i][1], 0.0f, 0.0f};
    }
    return arena.upload(device, std::span<const u8>(reinterpret_cast<const u8*>(t.data()), t.size() * 16u));
}

} // namespace

Result<void> PbrPipeline::Impl::ensure_deform_pipelines(rhi::IRhiDevice& device) {
    if (deform.attempted) {
        if (deform.error) return std::unexpected(*deform.error);
        return {};
    }
    deform.attempted = true;
    auto fail = [&](const Error& e) -> Result<void> {
        deform.error = e;
        return std::unexpected(e);
    };
    auto dir = pbr_detail::resolve_pbr_shader_dir();
    if (!dir) return fail(dir.error());
    auto compiler = asset::create_slang_compiler();
    if (!compiler) return fail(compiler.error());
    const auto compile = [&](const char* file, const char* entry, const char* name) -> Result<rhi::ShaderHandle> {
        auto s = pbr_detail::compile_pbr_shader(device, **compiler, *dir, file, entry, rhi::ShaderStage::Vertex, name,
                                                desc.reversed_z);
        if (s) deform.shaders.push_back(*s);
        return s;
    };
    auto skin_vs = compile("gbuffer_deform.slang", "vs_skinned", "pbr_gbuffer_skinned_vs");
    if (!skin_vs) return fail(skin_vs.error());
    auto vat_vs = compile("gbuffer_deform.slang", "vs_vat", "pbr_gbuffer_vat_vs");
    if (!vat_vs) return fail(vat_vs.error());
    auto vat_shadow_vs = compile("shadow_deform.slang", "vs_vat", "pbr_shadow_vat_vs");
    if (!vat_shadow_vs) return fail(vat_shadow_vs.error());

    const std::vector<rhi::Format> legacy = {rhi::Format::RGBA8_UNORM, rhi::Format::RGBA16_FLOAT,
                                             rhi::Format::RGBA8_UNORM, rhi::Format::RG16_FLOAT};
    std::vector<rhi::Format> full = legacy;
    full.push_back(rhi::Format::RGBA16_FLOAT);
    const auto make_pso = [&](rhi::ShaderHandle vs, rhi::ShaderHandle fs, bool vat, std::vector<rhi::Format> formats,
                                 const char* name, rhi::PipelineHandle& out) -> Result<void> {
        auto p = device.create_graphics_pipeline({
            .vertex_shader = vs,
            .fragment_shader = fs,
            .vertex_attributes = mesh_attributes(),
            .bindings = gbuffer_bindings(vat),
            .vertex_stride_bytes = sizeof(asset::Vertex),
            .color_formats = std::move(formats),
            .depth_format = rhi::Format::D32_FLOAT,
            .depth_test = true,
            .depth_write = true,
            .cull_back = false,
            .debug_name = name,
            .depth_compare = desc.reversed_z ? rhi::CompareOp::GreaterOrEqual : rhi::CompareOp::LessOrEqual,
        });
        if (!p) return std::unexpected(p.error());
        out = *p;
        return {};
    };
    if (auto r = make_pso(*skin_vs, gbuffer_fs, false, full, "pbr_gbuffer_skinned_pso", deform.skinned_pso); !r) {
        return fail(r.error());
    }
    if (auto r = make_pso(*skin_vs, gbuffer_legacy_fs, false, legacy, "pbr_gbuffer_skinned_legacy_pso",
                          deform.skinned_legacy_pso);
        !r) {
        return fail(r.error());
    }
    if (auto r = make_pso(*vat_vs, gbuffer_fs, true, full, "pbr_gbuffer_vat_pso", deform.vat_pso); !r) {
        return fail(r.error());
    }
    if (auto r = make_pso(*vat_vs, gbuffer_legacy_fs, true, legacy, "pbr_gbuffer_vat_legacy_pso", deform.vat_legacy_pso);
        !r) {
        return fail(r.error());
    }
    auto sp = device.create_graphics_pipeline({
        .vertex_shader = *vat_shadow_vs,
        .fragment_shader = shadow_fs,
        .vertex_attributes = {{.semantic_name = "POSITION",
                               .format = rhi::Format::RGB32_FLOAT,
                               .offset_bytes = static_cast<u32>(offsetof(asset::Vertex, position)),
                               .buffer_slot = 0}},
        .bindings = {{.binding = 0, .kind = rhi::BindingKind::ConstantBuffer},
                     {.binding = 3, .kind = rhi::BindingKind::StorageBufferSrv},
                     {.binding = 20, .kind = rhi::BindingKind::StorageBufferSrv},
                     {.binding = 21, .kind = rhi::BindingKind::StorageBufferSrv}},
        .vertex_stride_bytes = sizeof(asset::Vertex),
        .color_formats = {},
        .depth_format = rhi::Format::D32_FLOAT,
        .depth_test = true,
        .depth_write = true,
        .cull_back = false,
        .debug_name = "pbr_shadow_vat_pso",
        .depth_compare = rhi::CompareOp::LessOrEqual,
        .depth_bias = 100,
        .slope_scaled_depth_bias = 1.5f,
    });
    if (!sp) return fail(sp.error());
    deform.shadow_vat_pso = *sp;
    return {};
}

Result<rhi::PipelineHandle> PbrPipeline::Impl::bind_deform_gbuffer(rhi::IRhiDevice& device, rhi::IRhiCommandList& cmd,
                                                                   const PbrDrawItem& draw, u32 instance_count,
                                                                   bool emissive_target) {
    const bool vat = is_vat(draw);
    if (!vat && draw.deform.face_shade.is_valid()) return bind_face_gbuffer(device, cmd, draw, emissive_target);
    if (!vat && !draw.deform.prev_positions.is_valid()) return rhi::PipelineHandle{};
    if (auto r = ensure_deform_pipelines(device); !r) return std::unexpected(r.error());
    if (!vat) {
        cmd.set_storage_buffer(0, 20, draw.deform.prev_positions);
        return emissive_target ? deform.skinned_pso : deform.skinned_legacy_pso;
    }
    auto t = upload_vat_time(device, instance_arena, draw, instance_count);
    if (!t) return std::unexpected(t.error());
    cmd.set_storage_buffer(0, 20, draw.deform.vat_frames);
    cmd.set_storage_buffer(0, 21, t->buffer, t->offset_bytes, t->size_bytes);
    return emissive_target ? deform.vat_pso : deform.vat_legacy_pso;
}

Result<rhi::PipelineHandle> PbrPipeline::Impl::bind_deform_shadow(rhi::IRhiDevice& device, rhi::IRhiCommandList& cmd,
                                                                  const PbrDrawItem& draw, u32 instance_count) {
    if (!is_vat(draw)) {
        return draw.deform.face_shade.is_valid() ? bind_face_shadow(device, cmd, draw) : rhi::PipelineHandle{};
    }
    if (auto r = ensure_deform_pipelines(device); !r) return std::unexpected(r.error());
    auto t = upload_vat_time(device, instance_arena, draw, instance_count);
    if (!t) return std::unexpected(t.error());
    cmd.set_storage_buffer(0, 20, draw.deform.vat_frames);
    cmd.set_storage_buffer(0, 21, t->buffer, t->offset_bytes, t->size_bytes);
    return deform.shadow_vat_pso;
}

void PbrPipeline::Impl::destroy_deform(rhi::IRhiDevice& device) {
    for (auto* p : {&deform.skinned_pso, &deform.skinned_legacy_pso, &deform.vat_pso, &deform.vat_legacy_pso,
                    &deform.shadow_vat_pso}) {
        if (p->is_valid()) device.destroy_pipeline(*p);
        *p = {};
    }
    for (auto s : deform.shaders) device.destroy_shader(s);
    deform = {};
}

} // namespace yr::render
