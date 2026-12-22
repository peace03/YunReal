// Item 225: G-Buffer / CSM pipelines of a character with an animated face (gbuffer_face.slang,
// shadow_face.slang). Created on the first draw that carries PbrDeformData::face_shade; every other
// draw keeps its pipelines and shaders.
#include "pbr_internal.hpp"
#include "pbr_shader_utils.hpp"

#include "yunreal/asset/shader_compiler.hpp"

#include <cstddef>

namespace yr::render {

Result<void> PbrPipeline::Impl::ensure_face_pipelines(rhi::IRhiDevice& device) {
    if (face_draw.attempted) {
        if (face_draw.error) return std::unexpected(*face_draw.error);
        return {};
    }
    face_draw.attempted = true;
    const auto fail = [&](const Error& e) -> Result<void> {
        face_draw.error = e;
        return std::unexpected(e);
    };
    auto dir = pbr_detail::resolve_pbr_shader_dir();
    if (!dir) return fail(dir.error());
    auto compiler = asset::create_slang_compiler();
    if (!compiler) return fail(compiler.error());
    const auto compile = [&](const char* file, const char* entry, rhi::ShaderStage stage,
                             const char* name) -> Result<rhi::ShaderHandle> {
        auto s = pbr_detail::compile_pbr_shader(device, **compiler, *dir, file, entry, stage, name, desc.reversed_z);
        if (s) face_draw.shaders.push_back(*s);
        return s;
    };
    auto vs = compile("gbuffer_face.slang", "vs_face", rhi::ShaderStage::Vertex, "pbr_gbuffer_face_vs");
    if (!vs) return fail(vs.error());
    auto fs = compile("gbuffer_face.slang", "fs_face", rhi::ShaderStage::Fragment, "pbr_gbuffer_face_fs");
    if (!fs) return fail(fs.error());
    auto legacy_fs = compile("gbuffer_face.slang", "fs_face_legacy", rhi::ShaderStage::Fragment, "pbr_gbuffer_face_legacy_fs");
    if (!legacy_fs) return fail(legacy_fs.error());
    auto caster_vs = compile("shadow_face.slang", "vs_face", rhi::ShaderStage::Vertex, "pbr_shadow_face_vs");
    if (!caster_vs) return fail(caster_vs.error());

    using K = rhi::BindingKind;
    std::vector<rhi::ResourceBindingDesc> bindings = {
        {.binding = 0, .kind = K::ConstantBuffer},    {.binding = 1, .kind = K::ConstantBuffer},
        {.binding = 6, .kind = K::Sampler},           {.binding = 7, .kind = K::StorageBufferSrv},
        {.binding = 19, .kind = K::Sampler},          {.binding = 20, .kind = K::StorageBufferSrv},
        {.binding = 22, .kind = K::StorageBufferSrv}};
    for (const u32 t : {2u, 3u, 4u, 5u, 8u, 9u, 10u, 11u, 12u, 13u, 14u, 15u, 16u, 17u, 18u}) {
        bindings.push_back({.binding = t, .is_texture = true, .kind = K::TextureSrv});
    }
    const auto attr = [](const char* name, rhi::Format f, usize offset) {
        return rhi::VertexAttribute{.semantic_name = name, .format = f, .offset_bytes = static_cast<u32>(offset), .buffer_slot = 0};
    };
    const std::vector<rhi::VertexAttribute> attributes = {
        attr("POSITION", rhi::Format::RGB32_FLOAT, offsetof(asset::Vertex, position)),
        attr("NORMAL", rhi::Format::RGB32_FLOAT, offsetof(asset::Vertex, normal)),
        attr("TANGENT", rhi::Format::RGBA32_FLOAT, offsetof(asset::Vertex, tangent)),
        attr("TEXCOORD", rhi::Format::RG32_FLOAT, offsetof(asset::Vertex, uv0))};
    for (const bool emissive : {true, false}) {
        std::vector<rhi::Format> formats = {rhi::Format::RGBA8_UNORM, rhi::Format::RGBA16_FLOAT, rhi::Format::RGBA8_UNORM,
                                            rhi::Format::RG16_FLOAT};
        if (emissive) formats.push_back(rhi::Format::RGBA16_FLOAT);
        auto p = device.create_graphics_pipeline({
            .vertex_shader = *vs,
            .fragment_shader = emissive ? *fs : *legacy_fs,
            .vertex_attributes = attributes,
            .bindings = bindings,
            .vertex_stride_bytes = sizeof(asset::Vertex),
            .color_formats = std::move(formats),
            .depth_format = rhi::Format::D32_FLOAT,
            .depth_test = true,
            .depth_write = true,
            .cull_back = false,
            .debug_name = emissive ? "pbr_gbuffer_face_pso" : "pbr_gbuffer_face_legacy_pso",
            .depth_compare = desc.reversed_z ? rhi::CompareOp::GreaterOrEqual : rhi::CompareOp::LessOrEqual,
        });
        if (!p) return fail(p.error());
        (emissive ? face_draw.gbuffer_pso : face_draw.gbuffer_legacy_pso) = *p;
    }
    auto sp = device.create_graphics_pipeline({
        .vertex_shader = *caster_vs,
        .fragment_shader = shadow_fs,
        .vertex_attributes = {attributes.front()},
        .bindings = {{.binding = 0, .kind = K::ConstantBuffer},
                     {.binding = 3, .kind = K::StorageBufferSrv},
                     {.binding = 22, .kind = K::StorageBufferSrv}},
        .vertex_stride_bytes = sizeof(asset::Vertex),
        .color_formats = {},
        .depth_format = rhi::Format::D32_FLOAT,
        .depth_test = true,
        .depth_write = true,
        .cull_back = false,
        .debug_name = "pbr_shadow_face_pso",
        .depth_compare = rhi::CompareOp::LessOrEqual,
        .depth_bias = 100,
        .slope_scaled_depth_bias = 1.5f,
    });
    if (!sp) return fail(sp.error());
    face_draw.shadow_pso = *sp;
    return {};
}

Result<rhi::PipelineHandle> PbrPipeline::Impl::bind_face_gbuffer(rhi::IRhiDevice& device, rhi::IRhiCommandList& cmd,
                                                                 const PbrDrawItem& draw, bool emissive_target) {
    if (!draw.deform.prev_positions.is_valid()) {
        return make_error(ErrorCode::InvalidArgument, "A face draw needs a previous position buffer.");
    }
    if (auto r = ensure_face_pipelines(device); !r) return std::unexpected(r.error());
    cmd.set_storage_buffer(0, 20, draw.deform.prev_positions);
    cmd.set_storage_buffer(0, 22, draw.deform.face_shade);
    return emissive_target ? face_draw.gbuffer_pso : face_draw.gbuffer_legacy_pso;
}

Result<rhi::PipelineHandle> PbrPipeline::Impl::bind_face_shadow(rhi::IRhiDevice& device, rhi::IRhiCommandList& cmd,
                                                                const PbrDrawItem& draw) {
    if (auto r = ensure_face_pipelines(device); !r) return std::unexpected(r.error());
    cmd.set_storage_buffer(0, 22, draw.deform.face_shade);
    return face_draw.shadow_pso;
}

void PbrPipeline::Impl::destroy_face(rhi::IRhiDevice& device) {
    for (auto p : {face_draw.gbuffer_pso, face_draw.gbuffer_legacy_pso, face_draw.shadow_pso}) {
        if (p.is_valid()) device.destroy_pipeline(p);
    }
    for (auto s : face_draw.shaders) device.destroy_shader(s);
    face_draw = {};
}

} // namespace yr::render
