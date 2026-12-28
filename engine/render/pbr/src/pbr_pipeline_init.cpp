#include "pbr_internal.hpp"
#include "pbr_shader_utils.hpp"

#include <algorithm>
#include <cstddef>
#include <string>
#include <string_view>
#include <tuple>
#include <vector>

namespace yr::render {

PbrPipeline::PbrPipeline() : impl_(std::make_unique<Impl>()) {}
PbrPipeline::~PbrPipeline() = default;
PbrPipeline::PbrPipeline(PbrPipeline&&) noexcept = default;
PbrPipeline& PbrPipeline::operator=(PbrPipeline&&) noexcept = default;

Result<void> PbrPipeline::initialize(rhi::IRhiDevice& device, const PbrPipelineDesc& desc) {
    if (!impl_) {
        impl_ = std::make_unique<Impl>();
    }
    if (impl_->initialized) {
        destroy(device);
    }

    impl_->desc = desc;
    impl_->desc.shadow_map_resolution = std::clamp(desc.shadow_map_resolution, 64u, 4096u);
    impl_->desc.ibl_env_size = std::clamp(desc.ibl_env_size, 32u, 1024u);

    auto shader_dir_res = pbr_detail::resolve_pbr_shader_dir();
    if (!shader_dir_res) {
        return std::unexpected(shader_dir_res.error());
    }
    const auto& shader_dir = *shader_dir_res;

    auto compiler_res = asset::create_slang_compiler();
    if (!compiler_res) {
        return std::unexpected(compiler_res.error());
    }
    auto& compiler = **compiler_res;

    auto fail_init = [&](const Error& err) -> Result<void> {
        destroy(device);
        return std::unexpected(err);
    };

    auto compile_into = [&](rhi::ShaderHandle& dst,
                            std::string_view file,
                            std::string_view entry,
                            rhi::ShaderStage stage,
                            std::string_view name) -> Result<void> {
        auto res = pbr_detail::compile_pbr_shader(device, compiler, shader_dir, file, entry, stage, name,
                                                  impl_->desc.reversed_z);
        if (!res) {
            return std::unexpected(res.error());
        }
        dst = *res;
        return {};
    };

    // 1. Compile all PBR Slang shaders
    if (auto r = compile_into(impl_->ibl_env_vs, "ibl_env.slang", "vs_main", rhi::ShaderStage::Vertex, "pbr_ibl_env_vs"); !r) return fail_init(r.error());
    if (auto r = compile_into(impl_->ibl_env_fs, "ibl_env.slang", "fs_main", rhi::ShaderStage::Fragment, "pbr_ibl_env_fs"); !r) return fail_init(r.error());
    if (auto r = compile_into(impl_->ibl_env_equirect_fs, "ibl_env.slang", "fs_equirect", rhi::ShaderStage::Fragment, "pbr_ibl_env_equirect_fs"); !r) return fail_init(r.error());
    if (auto r = compile_into(impl_->ibl_irradiance_vs, "ibl_irradiance.slang", "vs_main", rhi::ShaderStage::Vertex, "pbr_ibl_irr_vs"); !r) return fail_init(r.error());
    if (auto r = compile_into(impl_->ibl_irradiance_fs, "ibl_irradiance.slang", "fs_main", rhi::ShaderStage::Fragment, "pbr_ibl_irr_fs"); !r) return fail_init(r.error());
    if (auto r = compile_into(impl_->ibl_prefilter_vs, "ibl_prefilter.slang", "vs_main", rhi::ShaderStage::Vertex, "pbr_ibl_pre_vs"); !r) return fail_init(r.error());
    if (auto r = compile_into(impl_->ibl_prefilter_fs, "ibl_prefilter.slang", "fs_main", rhi::ShaderStage::Fragment, "pbr_ibl_pre_fs"); !r) return fail_init(r.error());
    if (auto r = compile_into(impl_->ibl_brdf_cs, "ibl_brdf_lut.slang", "cs_main", rhi::ShaderStage::Compute, "pbr_ibl_brdf_cs"); !r) return fail_init(r.error());
    if (auto r = compile_into(impl_->shadow_vs, "shadow_csm.slang", "vs_main", rhi::ShaderStage::Vertex, "pbr_shadow_vs"); !r) return fail_init(r.error());
    if (auto r = compile_into(impl_->shadow_fs, "shadow_csm.slang", "fs_main", rhi::ShaderStage::Fragment, "pbr_shadow_fs"); !r) return fail_init(r.error());
    if (auto r = compile_into(impl_->shadow_mask_vs, "shadow_csm.slang", "vs_mask", rhi::ShaderStage::Vertex, "pbr_shadow_mask_vs"); !r) return fail_init(r.error());
    if (auto r = compile_into(impl_->shadow_mask_fs, "shadow_csm.slang", "fs_mask", rhi::ShaderStage::Fragment, "pbr_shadow_mask_fs"); !r) return fail_init(r.error());
    if (auto r = compile_into(impl_->gbuffer_vs, "gbuffer.slang", "vs_main", rhi::ShaderStage::Vertex, "pbr_gbuffer_vs"); !r) return fail_init(r.error());
    if (auto r = compile_into(impl_->gbuffer_fs, "gbuffer.slang", "fs_main", rhi::ShaderStage::Fragment, "pbr_gbuffer_fs"); !r) return fail_init(r.error());
    if (auto r = compile_into(impl_->gbuffer_legacy_fs, "gbuffer.slang", "fs_main_legacy", rhi::ShaderStage::Fragment, "pbr_gbuffer_legacy_fs"); !r) return fail_init(r.error());
    if (auto r = compile_into(impl_->gbuffer_ext_fs, "gbuffer.slang", "fs_main_ext", rhi::ShaderStage::Fragment, "pbr_gbuffer_ext_fs"); !r) return fail_init(r.error());
    if (auto r = compile_into(impl_->gbuffer_ext_legacy_fs, "gbuffer.slang", "fs_main_ext_legacy", rhi::ShaderStage::Fragment, "pbr_gbuffer_ext_legacy_fs"); !r) return fail_init(r.error());
    if (auto r = compile_into(impl_->gbuffer_pdo_fs, "gbuffer.slang", "fs_main_ext_pdo", rhi::ShaderStage::Fragment, "pbr_gbuffer_pdo_fs"); !r) return fail_init(r.error());
    if (auto r = compile_into(impl_->gbuffer_pdo_legacy_fs, "gbuffer.slang", "fs_main_ext_pdo_legacy", rhi::ShaderStage::Fragment, "pbr_gbuffer_pdo_legacy_fs"); !r) return fail_init(r.error());
    // per_instance_variation: the same entry points compiled with YR_INSTANCE_VARIATION.
    const auto compile_variation = [&](rhi::ShaderHandle& dst, const char* entry, rhi::ShaderStage stage) -> Result<void> {
        auto res = pbr_detail::compile_pbr_shader(device, compiler, shader_dir, "gbuffer.slang", entry, stage,
                                                  std::string("pbr_gbuffer_var_") + entry, impl_->desc.reversed_z,
                                                  {"YR_INSTANCE_VARIATION"});
        if (!res) return std::unexpected(res.error());
        dst = *res;
        return {};
    };
    if (auto r = compile_variation(impl_->gbuffer_var_vs, "vs_main", rhi::ShaderStage::Vertex); !r) return fail_init(r.error());
    constexpr const char* kVarEntries[4] = {"fs_main", "fs_main_legacy", "fs_main_ext", "fs_main_ext_legacy"};
    for (usize i = 0; i < std::size(kVarEntries); ++i) {
        if (auto r = compile_variation(impl_->gbuffer_var_fs[i], kVarEntries[i], rhi::ShaderStage::Fragment); !r) return fail_init(r.error());
    }
    if (auto r = compile_into(impl_->transparent_vs, "transparent_forward.slang", "vs_main", rhi::ShaderStage::Vertex, "pbr_transparent_vs"); !r) return fail_init(r.error());
    if (auto r = compile_into(impl_->transparent_fs, "transparent_forward.slang", "fs_main", rhi::ShaderStage::Fragment, "pbr_transparent_fs"); !r) return fail_init(r.error());
    if (auto r = compile_into(impl_->gtao_cs, "gtao.slang", "cs_main", rhi::ShaderStage::Compute, "pbr_gtao_cs"); !r) return fail_init(r.error());
    if (auto r = compile_into(impl_->deferred_vs, "deferred_lighting.slang", "vs_main", rhi::ShaderStage::Vertex, "pbr_deferred_vs"); !r) return fail_init(r.error());
    if (auto r = compile_into(impl_->deferred_fs, "deferred_lighting.slang", "fs_main", rhi::ShaderStage::Fragment, "pbr_deferred_fs"); !r) return fail_init(r.error());

    // 2. Create graphics and compute pipelines
    {
        auto p = device.create_graphics_pipeline({
            .vertex_shader = impl_->ibl_env_vs,
            .fragment_shader = impl_->ibl_env_fs,
            .bindings = {{.set = 0, .binding = 0, .kind = rhi::BindingKind::ConstantBuffer}},
            .color_formats = {rhi::Format::RGBA16_FLOAT},
            .depth_format = rhi::Format::Unknown,
            .depth_test = false,
            .depth_write = false,
            .cull_back = false,
            .debug_name = "pbr_ibl_env_pso",
        });
        if (!p) return fail_init(p.error());
        impl_->ibl_env_pso = *p;
    }

    const std::vector<rhi::ResourceBindingDesc> ibl_conv_bindings = {
        {.set = 0, .binding = 0, .kind = rhi::BindingKind::ConstantBuffer},
        {.set = 0, .binding = 1, .is_texture = true, .kind = rhi::BindingKind::TextureSrv},
        {.set = 0, .binding = 2, .kind = rhi::BindingKind::Sampler},
    };
    {
        auto p = device.create_graphics_pipeline({
            .vertex_shader = impl_->ibl_irradiance_vs,
            .fragment_shader = impl_->ibl_irradiance_fs,
            .bindings = ibl_conv_bindings,
            .color_formats = {rhi::Format::RGBA16_FLOAT},
            .depth_format = rhi::Format::Unknown,
            .depth_test = false,
            .depth_write = false,
            .cull_back = false,
            .debug_name = "pbr_ibl_irradiance_pso",
        });
        if (!p) return fail_init(p.error());
        impl_->ibl_irradiance_pso = *p;
    }
    {
        auto p = device.create_graphics_pipeline({
            .vertex_shader = impl_->ibl_prefilter_vs,
            .fragment_shader = impl_->ibl_prefilter_fs,
            .bindings = ibl_conv_bindings,
            .color_formats = {rhi::Format::RGBA16_FLOAT},
            .depth_format = rhi::Format::Unknown,
            .depth_test = false,
            .depth_write = false,
            .cull_back = false,
            .debug_name = "pbr_ibl_prefilter_pso",
        });
        if (!p) return fail_init(p.error());
        impl_->ibl_prefilter_pso = *p;
    }
    {
        auto p = device.create_graphics_pipeline({
            .vertex_shader = impl_->ibl_env_vs,
            .fragment_shader = impl_->ibl_env_equirect_fs,
            .bindings = ibl_conv_bindings,
            .color_formats = {rhi::Format::RGBA16_FLOAT},
            .depth_format = rhi::Format::Unknown,
            .depth_test = false,
            .depth_write = false,
            .cull_back = false,
            .debug_name = "pbr_ibl_env_equirect_pso",
        });
        if (!p) return fail_init(p.error());
        impl_->ibl_env_equirect_pso = *p;
    }
    {
        auto cp = device.create_compute_pipeline({
            .compute_shader = impl_->ibl_brdf_cs,
            .bindings = {
                {.set = 0, .binding = 0, .kind = rhi::BindingKind::ConstantBuffer},
                {.set = 0, .binding = 1, .is_texture = true, .kind = rhi::BindingKind::TextureUav},
            },
            .debug_name = "pbr_ibl_brdf_pso",
        });
        if (!cp) return fail_init(cp.error());
        impl_->ibl_brdf_pso = *cp;
    }
    {
        auto p = device.create_graphics_pipeline({
            .vertex_shader = impl_->shadow_vs,
            .fragment_shader = impl_->shadow_fs,
            .vertex_attributes = {
                {.semantic_name = "POSITION",
                 .format = rhi::Format::RGB32_FLOAT,
                 .offset_bytes = static_cast<u32>(offsetof(asset::Vertex, position)),
                 .buffer_slot = 0},
            },
            .bindings = {
                {.set = 0, .binding = 0, .kind = rhi::BindingKind::ConstantBuffer},
                {.set = 0, .binding = 3, .kind = rhi::BindingKind::StorageBufferSrv},
            },
            .vertex_stride_bytes = sizeof(asset::Vertex),
            .color_formats = {},
            .depth_format = rhi::Format::D32_FLOAT,
            .depth_test = true,
            .depth_write = true,
            .cull_back = false,
            .debug_name = "pbr_shadow_csm_pso",
            .depth_compare = rhi::CompareOp::LessOrEqual,
            .depth_bias = 100,
            .slope_scaled_depth_bias = 1.5f,
        });
        if (!p) return fail_init(p.error());
        impl_->shadow_pso = *p;
    }
    {
        auto p = device.create_graphics_pipeline({
            .vertex_shader = impl_->shadow_mask_vs,
            .fragment_shader = impl_->shadow_mask_fs,
            .vertex_attributes = {
                {.semantic_name = "POSITION",
                 .format = rhi::Format::RGB32_FLOAT,
                 .offset_bytes = static_cast<u32>(offsetof(asset::Vertex, position)),
                 .buffer_slot = 0},
                {.semantic_name = "TEXCOORD",
                 .format = rhi::Format::RG32_FLOAT,
                 .offset_bytes = static_cast<u32>(offsetof(asset::Vertex, uv0)),
                 .buffer_slot = 0},
            },
            .bindings = {
                {.set = 0, .binding = 0, .kind = rhi::BindingKind::ConstantBuffer},
                {.set = 0, .binding = 1, .is_texture = true, .kind = rhi::BindingKind::TextureSrv},
                {.set = 0, .binding = 2, .is_texture = false, .kind = rhi::BindingKind::Sampler},
                {.set = 0, .binding = 3, .kind = rhi::BindingKind::StorageBufferSrv},
            },
            .vertex_stride_bytes = sizeof(asset::Vertex),
            .color_formats = {},
            .depth_format = rhi::Format::D32_FLOAT,
            .depth_test = true,
            .depth_write = true,
            .cull_back = false,
            .debug_name = "pbr_shadow_csm_mask_pso",
            .depth_compare = rhi::CompareOp::LessOrEqual,
            .depth_bias = 100,
            .slope_scaled_depth_bias = 1.5f,
        });
        if (!p) return fail_init(p.error());
        impl_->shadow_mask_pso = *p;
    }
    // Mesh vertex layout shared by the G-Buffer and transparent forward pipelines.
    const std::vector<rhi::VertexAttribute> mesh_attributes = {
        {.semantic_name = "POSITION",
         .format = rhi::Format::RGB32_FLOAT,
         .offset_bytes = static_cast<u32>(offsetof(asset::Vertex, position)),
         .buffer_slot = 0},
        {.semantic_name = "NORMAL",
         .format = rhi::Format::RGB32_FLOAT,
         .offset_bytes = static_cast<u32>(offsetof(asset::Vertex, normal)),
         .buffer_slot = 0},
        {.semantic_name = "TANGENT",
         .format = rhi::Format::RGBA32_FLOAT,
         .offset_bytes = static_cast<u32>(offsetof(asset::Vertex, tangent)),
         .buffer_slot = 0},
        {.semantic_name = "TEXCOORD",
         .format = rhi::Format::RG32_FLOAT,
         .offset_bytes = static_cast<u32>(offsetof(asset::Vertex, uv0)),
         .buffer_slot = 0},
    };
    std::vector<rhi::ResourceBindingDesc> gbuffer_bindings = {
        {.set = 0, .binding = 0, .kind = rhi::BindingKind::ConstantBuffer},
        {.set = 0, .binding = 1, .kind = rhi::BindingKind::ConstantBuffer},
        {.set = 0, .binding = 2, .is_texture = true, .kind = rhi::BindingKind::TextureSrv},
        {.set = 0, .binding = 3, .is_texture = true, .kind = rhi::BindingKind::TextureSrv},
        {.set = 0, .binding = 4, .is_texture = true, .kind = rhi::BindingKind::TextureSrv},
        {.set = 0, .binding = 5, .is_texture = true, .kind = rhi::BindingKind::TextureSrv},
        {.set = 0, .binding = 6, .kind = rhi::BindingKind::Sampler},
        {.set = 0, .binding = 7, .kind = rhi::BindingKind::StorageBufferSrv},
        {.set = 0, .binding = 8, .is_texture = true, .kind = rhi::BindingKind::TextureSrv},
        {.set = 0, .binding = 9, .is_texture = true, .kind = rhi::BindingKind::TextureSrv},
        {.set = 0, .binding = 10, .is_texture = true, .kind = rhi::BindingKind::TextureSrv},
    };
    // 2.5-B2 extended surface (gbuffer_surface.slang): height map 11, terrain under meshes 12-18, clamp sampler 19.
    for (u32 b = 11u; b <= 18u; ++b)
        gbuffer_bindings.push_back({.set = 0, .binding = b, .is_texture = true, .kind = rhi::BindingKind::TextureSrv});
    gbuffer_bindings.push_back({.set = 0, .binding = 19, .kind = rhi::BindingKind::Sampler});
    auto make_gbuffer_pso = [&](rhi::ShaderHandle fs, std::vector<rhi::Format> formats,
                                std::string_view name, rhi::ShaderHandle vs = {}) -> Result<rhi::PipelineHandle> {
        return device.create_graphics_pipeline({
            .vertex_shader = vs.is_valid() ? vs : impl_->gbuffer_vs,
            .fragment_shader = fs,
            .vertex_attributes = mesh_attributes,
            .bindings = gbuffer_bindings,
            .vertex_stride_bytes = sizeof(asset::Vertex),
            .color_formats = std::move(formats),
            .depth_format = rhi::Format::D32_FLOAT,
            .depth_test = true,
            .depth_write = true,
            .cull_back = false,
            .debug_name = std::string(name),
            .depth_compare = impl_->desc.reversed_z ? rhi::CompareOp::GreaterOrEqual : rhi::CompareOp::LessOrEqual,
        });
    };
    {
        const std::vector<rhi::Format> legacy_formats = {
            rhi::Format::RGBA8_UNORM, rhi::Format::RGBA16_FLOAT, rhi::Format::RGBA8_UNORM, rhi::Format::RG16_FLOAT};
        std::vector<rhi::Format> full = legacy_formats;
        full.push_back(rhi::Format::RGBA16_FLOAT); // gbuffer_emissive
        auto p = make_gbuffer_pso(impl_->gbuffer_fs, full, "pbr_gbuffer_pso");
        if (!p) return fail_init(p.error());
        impl_->gbuffer_pso = *p;
        auto lp = make_gbuffer_pso(impl_->gbuffer_legacy_fs, legacy_formats, "pbr_gbuffer_legacy_pso");
        if (!lp) return fail_init(lp.error());
        impl_->gbuffer_legacy_pso = *lp;
        for (usize i = 0; i < impl_->gbuffer_var_fs.size(); ++i) {
            auto v = make_gbuffer_pso(impl_->gbuffer_var_fs[i], (i % 2u) == 0u ? full : legacy_formats,
                                      "pbr_gbuffer_var_pso", impl_->gbuffer_var_vs);
            if (!v) return fail_init(v.error());
            impl_->gbuffer_var_pso[i] = *v;
        }
        const std::tuple<rhi::ShaderHandle, rhi::PipelineHandle*, const char*> ext[] = {
            {impl_->gbuffer_ext_fs, &impl_->gbuffer_ext_pso, "pbr_gbuffer_ext_pso"},
            {impl_->gbuffer_ext_legacy_fs, &impl_->gbuffer_ext_legacy_pso, "pbr_gbuffer_ext_legacy_pso"},
            {impl_->gbuffer_pdo_fs, &impl_->gbuffer_pdo_pso, "pbr_gbuffer_pdo_pso"},
            {impl_->gbuffer_pdo_legacy_fs, &impl_->gbuffer_pdo_legacy_pso, "pbr_gbuffer_pdo_legacy_pso"}};
        for (usize i = 0; i < std::size(ext); ++i) {
            auto e = make_gbuffer_pso(std::get<0>(ext[i]), (i % 2u) == 0u ? full : legacy_formats, std::get<2>(ext[i]));
            if (!e) return fail_init(e.error());
            *std::get<1>(ext[i]) = *e;
        }
    }
    {
        std::vector<rhi::ResourceBindingDesc> bindings = {
            {.set = 0, .binding = 0, .kind = rhi::BindingKind::ConstantBuffer},
            {.set = 0, .binding = 1, .kind = rhi::BindingKind::ConstantBuffer},
            {.set = 0, .binding = 6, .kind = rhi::BindingKind::Sampler},
            {.set = 0, .binding = 7, .kind = rhi::BindingKind::StorageBufferSrv},
            {.set = 0, .binding = 13, .kind = rhi::BindingKind::Sampler},
            {.set = 0, .binding = 14, .kind = rhi::BindingKind::Sampler},
        };
        for (u32 b : {2u, 3u, 4u, 5u, 8u, 9u, 10u, 11u, 12u}) {
            bindings.push_back({.set = 0, .binding = b, .is_texture = true, .kind = rhi::BindingKind::TextureSrv});
        }
        auto p = device.create_graphics_pipeline({
            .vertex_shader = impl_->transparent_vs,
            .fragment_shader = impl_->transparent_fs,
            .vertex_attributes = mesh_attributes,
            .bindings = std::move(bindings),
            .vertex_stride_bytes = sizeof(asset::Vertex),
            .color_formats = {rhi::Format::RGBA16_FLOAT},
            .depth_format = rhi::Format::Unknown, // depth tested in the shader against opaque depth
            .depth_test = false,
            .depth_write = false,
            .cull_back = false,
            .debug_name = "pbr_transparent_forward_pso",
            .blend_enable = true,
        });
        if (!p) return fail_init(p.error());
        impl_->transparent_pso = *p;
    }
    {
        auto cp = device.create_compute_pipeline({
            .compute_shader = impl_->gtao_cs,
            .bindings = {
                {.set = 0, .binding = 0, .kind = rhi::BindingKind::ConstantBuffer},
                {.set = 0, .binding = 1, .is_texture = true, .kind = rhi::BindingKind::TextureSrv},
                {.set = 0, .binding = 2, .is_texture = true, .kind = rhi::BindingKind::TextureSrv},
                {.set = 0, .binding = 3, .kind = rhi::BindingKind::Sampler},
                {.set = 0, .binding = 4, .is_texture = true, .kind = rhi::BindingKind::TextureUav},
            },
            .debug_name = "pbr_gtao_pso",
        });
        if (!cp) return fail_init(cp.error());
        impl_->gtao_pso = *cp;
    }
    {
        auto p = device.create_graphics_pipeline({
            .vertex_shader = impl_->deferred_vs,
            .fragment_shader = impl_->deferred_fs,
            .bindings = {
                {.set = 0, .binding = 0, .kind = rhi::BindingKind::ConstantBuffer},
                {.set = 0, .binding = 1, .is_texture = true, .kind = rhi::BindingKind::TextureSrv},
                {.set = 0, .binding = 2, .is_texture = true, .kind = rhi::BindingKind::TextureSrv},
                {.set = 0, .binding = 3, .is_texture = true, .kind = rhi::BindingKind::TextureSrv},
                {.set = 0, .binding = 4, .is_texture = true, .kind = rhi::BindingKind::TextureSrv},
                {.set = 0, .binding = 5, .is_texture = true, .kind = rhi::BindingKind::TextureSrv},
                {.set = 0, .binding = 6, .is_texture = true, .kind = rhi::BindingKind::TextureSrv},
                {.set = 0, .binding = 7, .is_texture = true, .kind = rhi::BindingKind::TextureSrv},
                {.set = 0, .binding = 8, .is_texture = true, .kind = rhi::BindingKind::TextureSrv},
                {.set = 0, .binding = 9, .is_texture = true, .kind = rhi::BindingKind::TextureSrv},
                {.set = 0, .binding = 10, .is_texture = true, .kind = rhi::BindingKind::TextureSrv},
                {.set = 0, .binding = 11, .kind = rhi::BindingKind::StorageBufferSrv},
                {.set = 0, .binding = 12, .kind = rhi::BindingKind::Sampler},
                {.set = 0, .binding = 13, .kind = rhi::BindingKind::Sampler},
                {.set = 0, .binding = 14, .kind = rhi::BindingKind::Sampler},
                {.set = 0, .binding = 15, .is_texture = true, .kind = rhi::BindingKind::TextureSrv},
                {.set = 0, .binding = 16, .kind = rhi::BindingKind::ConstantBuffer},
                {.set = 0, .binding = 17, .is_texture = true, .kind = rhi::BindingKind::TextureSrv},
                {.set = 0, .binding = 18, .kind = rhi::BindingKind::Sampler},
                {.set = 0, .binding = 19, .kind = rhi::BindingKind::ConstantBuffer},
                {.set = 0, .binding = 20, .is_texture = true, .kind = rhi::BindingKind::TextureSrv},
                {.set = 0, .binding = 21, .is_texture = true, .kind = rhi::BindingKind::TextureSrv},
                {.set = 0, .binding = 22, .is_texture = true, .kind = rhi::BindingKind::TextureSrv},
                {.set = 0, .binding = 23, .is_texture = true, .kind = rhi::BindingKind::TextureSrv},
            },
            .color_formats = {rhi::Format::RGBA16_FLOAT},
            .depth_format = rhi::Format::Unknown,
            .depth_test = false,
            .depth_write = false,
            .cull_back = false,
            .debug_name = "pbr_deferred_lighting_pso",
        });
        if (!p) return fail_init(p.error());
        impl_->deferred_pso = *p;
    }

    // 3. Create samplers, fallback textures, and dynamic upload arenas
    if (auto res = impl_->init_samplers_and_fallbacks(device); !res) {
        return fail_init(res.error());
    }
    if (auto res = impl_->init_terrain(device, compiler, shader_dir); !res) {
        return fail_init(res.error());
    }
    if (auto res = impl_->init_water(device, compiler, shader_dir); !res) {
        return fail_init(res.error());
    }
    if (auto res = impl_->init_decals(device, compiler, shader_dir); !res) {
        return fail_init(res.error());
    }
    if (auto res = impl_->init_light_shafts(device, compiler, shader_dir); !res) {
        return fail_init(res.error());
    }

    impl_->initialized = true;
    return {};
}

} // namespace yr::render
