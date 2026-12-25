// Phase I-4: pipelines of draws with a PbrSurfaceFx (surface_fx.hpp). Created on the first such draw;
// a scene without one compiles, allocates and binds nothing here.
#include "pbr_internal.hpp"
#include "pbr_shader_utils.hpp"

#include "yunreal/asset/shader_compiler.hpp"

#include <cstddef>

namespace yr::render {

namespace {

using K = rhi::BindingKind;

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

[[nodiscard]] bool is_face(const PbrDrawItem& d) noexcept {
    return d.deform.face_shade.is_valid() && d.deform.prev_positions.is_valid();
}

} // namespace

Result<void> PbrPipeline::Impl::ensure_fx(rhi::IRhiDevice& device) {
    if (fx.attempted) {
        if (fx.error) return std::unexpected(*fx.error);
        return {};
    }
    fx.attempted = true;
    const auto fail = [&](const Error& e) -> Result<void> {
        fx.error = e;
        return std::unexpected(e);
    };
    auto dir = pbr_detail::resolve_pbr_shader_dir();
    if (!dir) return fail(dir.error());
    fx.shader_dir = *dir;
    auto compiler = asset::create_slang_compiler();
    if (!compiler) return fail(compiler.error());
    fx.compiler = std::move(*compiler);
    auto tex = device.create_texture({.width = 1, .height = 1, .format = rhi::Format::RGBA8_UNORM,
                                      .debug_name = "pbr_fx_no_fluid", .array_size = 2});
    if (!tex) return fail(tex.error());
    fx.no_fluid = *tex;
    constexpr std::array<u8, 4> kStill{0, 0, 128, 128};
    for (u32 s = 0; s < 2u; ++s) {
        if (auto r = device.upload_texture_slice(fx.no_fluid, kStill, 0, s); !r) return fail(r.error());
    }
    return {};
}

Result<rhi::PipelineHandle> PbrPipeline::Impl::fx_pipeline(rhi::IRhiDevice& device, FxVariant variant) {
    FxPipeline& p = fx.pipelines[static_cast<usize>(variant)];
    if (p.pso.is_valid()) return p.pso;
    if (p.error) return std::unexpected(*p.error);
    const auto fail = [&](const Error& e) -> Result<rhi::PipelineHandle> {
        p.error = e;
        return std::unexpected(e);
    };
    const auto compile = [&](const char* file, const char* entry, rhi::ShaderStage stage) -> Result<rhi::ShaderHandle> {
        auto s = pbr_detail::compile_pbr_shader(device, *fx.compiler, fx.shader_dir, file, entry, stage,
                                                std::string("pbr_fx_") + entry, desc.reversed_z);
        if (s) fx.shaders.push_back(*s);
        return s;
    };
    const auto depth_compare = desc.reversed_z ? rhi::CompareOp::GreaterOrEqual : rhi::CompareOp::LessOrEqual;
    Result<rhi::PipelineHandle> made = rhi::PipelineHandle{};
    if (variant == FxVariant::Shadow) {
        auto vs = compile("shadow_fx.slang", "vs_fx", rhi::ShaderStage::Vertex);
        if (!vs) return fail(vs.error());
        auto fs = compile("shadow_fx.slang", "fs_fx", rhi::ShaderStage::Fragment);
        if (!fs) return fail(fs.error());
        auto attributes = mesh_attributes();
        attributes.erase(attributes.begin() + 2); // no tangent
        made = device.create_graphics_pipeline({
            .vertex_shader = *vs,
            .fragment_shader = *fs,
            .vertex_attributes = std::move(attributes),
            .bindings = {{.binding = 0, .kind = K::ConstantBuffer},
                         {.binding = 1, .is_texture = true, .kind = K::TextureSrv},
                         {.binding = 2, .kind = K::Sampler},
                         {.binding = 3, .kind = K::StorageBufferSrv},
                         {.binding = 23, .kind = K::ConstantBuffer},
                         {.binding = 24, .is_texture = true, .kind = K::TextureSrv}},
            .vertex_stride_bytes = sizeof(asset::Vertex),
            .color_formats = {},
            .depth_format = rhi::Format::D32_FLOAT,
            .depth_test = true,
            .depth_write = true,
            .cull_back = false,
            .debug_name = "pbr_fx_shadow_pso",
            .depth_compare = rhi::CompareOp::LessOrEqual,
            .depth_bias = 100,
            .slope_scaled_depth_bias = 1.5f,
        });
    } else if (variant == FxVariant::Transparent) {
        auto fs = compile("transparent_fx.slang", "fs_fx", rhi::ShaderStage::Fragment);
        if (!fs) return fail(fs.error());
        std::vector<rhi::ResourceBindingDesc> b = {{.binding = 0, .kind = K::ConstantBuffer},
                                                   {.binding = 1, .kind = K::ConstantBuffer},
                                                   {.binding = 6, .kind = K::Sampler},
                                                   {.binding = 7, .kind = K::StorageBufferSrv},
                                                   {.binding = 13, .kind = K::Sampler},
                                                   {.binding = 14, .kind = K::Sampler},
                                                   {.binding = 23, .kind = K::ConstantBuffer}};
        for (const u32 t : {2u, 3u, 4u, 5u, 8u, 9u, 10u, 11u, 12u, 24u}) {
            b.push_back({.binding = t, .is_texture = true, .kind = K::TextureSrv});
        }
        made = device.create_graphics_pipeline({
            .vertex_shader = transparent_vs,
            .fragment_shader = *fs,
            .vertex_attributes = mesh_attributes(),
            .bindings = std::move(b),
            .vertex_stride_bytes = sizeof(asset::Vertex),
            .color_formats = {rhi::Format::RGBA16_FLOAT},
            .depth_format = rhi::Format::Unknown, // depth tested in the shader, like the base pipeline
            .depth_test = false,
            .depth_write = false,
            .cull_back = false,
            .debug_name = "pbr_fx_transparent_pso",
            .blend_enable = true,
        });
    } else {
        const bool skinned = variant == FxVariant::Skinned;
        const bool face = variant == FxVariant::Face;
        rhi::ShaderHandle vs = gbuffer_vs;
        if (skinned || face) {
            auto s = face ? compile("gbuffer_face.slang", "vs_face", rhi::ShaderStage::Vertex)
                          : compile("gbuffer_deform.slang", "vs_skinned", rhi::ShaderStage::Vertex);
            if (!s) return fail(s.error());
            vs = *s;
        }
        const char* entry = face                             ? "fs_fx_face"
                            : variant == FxVariant::Extended ? "fs_fx_ext"
                            : variant == FxVariant::PixelDepth ? "fs_fx_pdo"
                                                               : "fs_fx";
        auto fs = compile("gbuffer_fx.slang", entry, rhi::ShaderStage::Fragment);
        if (!fs) return fail(fs.error());
        std::vector<rhi::ResourceBindingDesc> b = {{.binding = 0, .kind = K::ConstantBuffer},
                                                   {.binding = 1, .kind = K::ConstantBuffer},
                                                   {.binding = 6, .kind = K::Sampler},
                                                   {.binding = 7, .kind = K::StorageBufferSrv},
                                                   {.binding = 19, .kind = K::Sampler},
                                                   {.binding = 23, .kind = K::ConstantBuffer}};
        for (const u32 t : {2u, 3u, 4u, 5u, 8u, 9u, 10u, 11u, 12u, 13u, 14u, 15u, 16u, 17u, 18u, 24u}) {
            b.push_back({.binding = t, .is_texture = true, .kind = K::TextureSrv});
        }
        if (skinned || face) b.push_back({.binding = 20, .kind = K::StorageBufferSrv});
        if (face) b.push_back({.binding = 22, .kind = K::StorageBufferSrv});
        made = device.create_graphics_pipeline({
            .vertex_shader = vs,
            .fragment_shader = *fs,
            .vertex_attributes = mesh_attributes(),
            .bindings = std::move(b),
            .vertex_stride_bytes = sizeof(asset::Vertex),
            .color_formats = {rhi::Format::RGBA8_UNORM, rhi::Format::RGBA16_FLOAT, rhi::Format::RGBA8_UNORM,
                              rhi::Format::RG16_FLOAT, rhi::Format::RGBA16_FLOAT},
            .depth_format = rhi::Format::D32_FLOAT,
            .depth_test = true,
            .depth_write = true,
            .cull_back = false,
            .debug_name = std::string("pbr_") + entry,
            .depth_compare = depth_compare,
        });
    }
    if (!made) return fail(made.error());
    p.pso = *made;
    return p.pso;
}

Result<void> PbrPipeline::Impl::bind_fx(rhi::IRhiDevice& device, rhi::IRhiCommandList& cmd, const PbrSurfaceFx& data) {
    auto slice = ubo_arena.upload(device, pbr_detail::as_bytes(data.constants));
    if (!slice) return std::unexpected(slice.error());
    cmd.set_uniform_buffer(0, 23, slice->buffer, slice->offset_bytes, slice->size_bytes);
    cmd.set_texture(0, 24, data.fluid.is_valid() ? data.fluid : fx.no_fluid);
    return {};
}

Result<rhi::PipelineHandle> PbrPipeline::Impl::bind_fx_gbuffer(rhi::IRhiDevice& device, rhi::IRhiCommandList& cmd,
                                                               const PbrDrawItem& draw, bool pixel_depth) {
    if (draw.deform.vat_frames.is_valid()) return rhi::PipelineHandle{}; // crowds keep their pipeline
    if (auto r = ensure_fx(device); !r) return std::unexpected(r.error());
    const FxVariant variant = is_face(draw)                             ? FxVariant::Face
                              : draw.deform.prev_positions.is_valid()   ? FxVariant::Skinned
                              : !draw.material.needs_surface_ext()      ? FxVariant::Base
                              : pixel_depth                             ? FxVariant::PixelDepth
                                                                        : FxVariant::Extended;
    auto pso = fx_pipeline(device, variant);
    if (!pso) return pso;
    if (auto r = bind_fx(device, cmd, *draw.material.fx); !r) return std::unexpected(r.error());
    if (draw.deform.prev_positions.is_valid()) cmd.set_storage_buffer(0, 20, draw.deform.prev_positions);
    if (is_face(draw)) cmd.set_storage_buffer(0, 22, draw.deform.face_shade);
    return pso;
}

Result<rhi::PipelineHandle> PbrPipeline::Impl::bind_fx_shadow(rhi::IRhiDevice& device, rhi::IRhiCommandList& cmd,
                                                              const PbrDrawItem& draw) {
    if (!draw.material.fx->cuts_shadow || draw.deform.vat_frames.is_valid()) return rhi::PipelineHandle{};
    if (auto r = ensure_fx(device); !r) return std::unexpected(r.error());
    auto pso = fx_pipeline(device, FxVariant::Shadow);
    if (!pso) return pso;
    if (auto r = bind_fx(device, cmd, *draw.material.fx); !r) return std::unexpected(r.error());
    return pso;
}

Result<rhi::PipelineHandle> PbrPipeline::Impl::bind_fx_transparent(rhi::IRhiDevice& device, rhi::IRhiCommandList& cmd,
                                                                   const PbrDrawItem& draw) {
    if (auto r = ensure_fx(device); !r) return std::unexpected(r.error());
    auto pso = fx_pipeline(device, FxVariant::Transparent);
    if (!pso) return pso;
    if (auto r = bind_fx(device, cmd, *draw.material.fx); !r) return std::unexpected(r.error());
    return pso;
}

void PbrPipeline::Impl::destroy_fx(rhi::IRhiDevice& device) {
    for (auto& p : fx.pipelines) {
        if (p.pso.is_valid()) device.destroy_pipeline(p.pso);
    }
    for (auto s : fx.shaders) device.destroy_shader(s);
    if (fx.no_fluid.is_valid()) device.destroy_texture(fx.no_fluid);
    fx = {};
}

} // namespace yr::render
